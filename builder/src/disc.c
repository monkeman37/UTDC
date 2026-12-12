/* Disc image writer: ISO9660 filesystem + GD-ROM (.gdi) layout.
 *
 * A Dreamcast GD-ROM has a low-density area (tracks 1-2) and a
 * high-density area starting at LBA 45000 (track 3). The boot sector
 * (IP.BIN, 16 sectors) sits at the very start of track 3, followed by the
 * ISO9660 volume whose extents are absolute LBAs (45000 + n).
 *
 * Data tracks are written as raw 2352-byte Mode 1 sectors (sync, header,
 * EDC, ECC) so every emulator and GDEMU accepts them.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SECTOR 2048
#define RAW 2352

/* ---------------- Mode 1 EDC/ECC ---------------- */
static uint8_t ecc_f_lut[256], ecc_b_lut[256];
static uint32_t edc_lut[256];
static void ecc_init(void) {
    static int done = 0;
    if (done) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t j = (i << 1) ^ (i & 0x80 ? 0x11D : 0);
        ecc_f_lut[i] = (uint8_t)j;
        ecc_b_lut[i ^ j] = (uint8_t)i;
        uint32_t edc = i;
        for (j = 0; j < 8; j++) edc = (edc >> 1) ^ (edc & 1 ? 0xD8018001u : 0);
        edc_lut[i] = edc;
    }
    done = 1;
}
static uint32_t edc_compute(const uint8_t* src, size_t n) {
    uint32_t edc = 0;
    while (n--) edc = (edc >> 8) ^ edc_lut[(edc ^ (*src++)) & 0xFF];
    return edc;
}
static void ecc_block(const uint8_t* src, uint32_t majorCount, uint32_t minorCount, uint32_t majorMult, uint32_t minorInc, uint8_t* dest) {
    uint32_t size = majorCount * minorCount;
    for (uint32_t major = 0; major < majorCount; major++) {
        uint32_t index = (major >> 1) * majorMult + (major & 1);
        uint8_t a = 0, b = 0;
        for (uint32_t minor = 0; minor < minorCount; minor++) {
            uint8_t t = src[index];
            index += minorInc;
            if (index >= size) index -= size;
            a ^= t; b ^= t;
            a = ecc_f_lut[a];
        }
        a = ecc_b_lut[ecc_f_lut[a] ^ b];
        dest[major] = a;
        dest[major + majorCount] = a ^ b;
    }
}
static void lba_to_msf(uint32_t lba, uint8_t* m, uint8_t* s, uint8_t* f) {
    lba += 150;
    *m = (uint8_t)(lba / (75 * 60)); *s = (uint8_t)((lba / 75) % 60); *f = (uint8_t)(lba % 75);
}
static uint8_t bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

static void make_raw_sector(uint8_t* out, const uint8_t* data, uint32_t lba) {
    ecc_init();
    static const uint8_t sync[12] = {0,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0};
    memcpy(out, sync, 12);
    uint8_t m, s, f; lba_to_msf(lba, &m, &s, &f);
    out[12] = bcd(m); out[13] = bcd(s); out[14] = bcd(f); out[15] = 1;
    memcpy(out + 16, data, SECTOR);
    uint32_t edc = edc_compute(out, 16 + SECTOR);
    out[2064] = (uint8_t)edc; out[2065] = (uint8_t)(edc >> 8); out[2066] = (uint8_t)(edc >> 16); out[2067] = (uint8_t)(edc >> 24);
    memset(out + 2068, 0, 8);
    ecc_block(out + 12, 86, 24, 2, 86, out + 2076);   /* P */
    ecc_block(out + 12, 52, 43, 86, 88, out + 2248);  /* Q */
}

/* ---------------- Mode 2 (CD-ROM XA) sectors for CD-R images ----------------
 * A self-booting CD-R data track is Mode 2 Form 1. Images store the 2336 bytes after the sync
 * and header: 8 byte subheader, 2048 bytes of data, EDC, P and Q parity. The header is
 * excluded from the parity in Mode 2 (taken as zeros). */
#define M2 2336
static void make_m2f1_sector(uint8_t* out, const uint8_t* data) {
    ecc_init();
    uint8_t raw[RAW];
    memset(raw, 0, 16);                       /* header counts as zero for the parity */
    static const uint8_t sub[8] = { 0, 0, 0x08, 0, 0, 0, 0x08, 0 };   /* submode: data */
    memcpy(raw + 16, sub, 8);
    memcpy(raw + 24, data, SECTOR);
    uint32_t edc = edc_compute(raw + 16, 8 + SECTOR);
    raw[2072] = (uint8_t)edc; raw[2073] = (uint8_t)(edc >> 8); raw[2074] = (uint8_t)(edc >> 16); raw[2075] = (uint8_t)(edc >> 24);
    ecc_block(raw + 12, 86, 24, 2, 86, raw + 2076);   /* P */
    ecc_block(raw + 12, 52, 43, 86, 88, raw + 2248);  /* Q */
    memcpy(out, raw + 16, M2);
}
/* An empty Mode 2 Form 2 sector: used for the pregap and the run-out of the data track. */
static void make_m2f2_empty(uint8_t* out) {
    ecc_init();
    memset(out, 0, M2);
    static const uint8_t sub[8] = { 0, 0, 0x20, 0, 0, 0, 0x20, 0 };   /* submode: form 2 */
    memcpy(out, sub, 8);
    uint32_t edc = edc_compute(out, M2 - 4);
    out[M2 - 4] = (uint8_t)edc; out[M2 - 3] = (uint8_t)(edc >> 8); out[M2 - 2] = (uint8_t)(edc >> 16); out[M2 - 1] = (uint8_t)(edc >> 24);
}

/* ---------------- track writer ---------------- */
enum { TRK_ISO = 0, TRK_MODE1_RAW = 1, TRK_MODE2_2336 = 2, TRK_MEM = 3 };
typedef struct {
    FILE* f;
    uint32_t lba;      /* absolute LBA of next sector */
    int raw;           /* TRK_* sector format */
    uint64_t bytes;
    int headOnly;      /* write_iso: stop after the system area and volume descriptors (18 sectors) */
    uint8_t* mem;      /* TRK_MEM: 2048-byte sectors go here (memSectors at most) */
    uint32_t memSectors;
} Track;

static int track_put(Track* t, const uint8_t* data) {
    if (t->raw == TRK_MODE1_RAW) {
        uint8_t rs[RAW];
        make_raw_sector(rs, data, t->lba);
        if (fwrite(rs, 1, RAW, t->f) != RAW) return -1;
        t->bytes += RAW;
    } else if (t->raw == TRK_MODE2_2336) {
        uint8_t ms[M2];
        make_m2f1_sector(ms, data);
        if (fwrite(ms, 1, M2, t->f) != M2) return -1;
        t->bytes += M2;
    } else if (t->raw == TRK_MEM) {
        if (t->bytes / SECTOR >= t->memSectors) return -1;
        memcpy(t->mem + t->bytes, data, SECTOR);
        t->bytes += SECTOR;
    } else {
        if (fwrite(data, 1, SECTOR, t->f) != SECTOR) return -1;
        t->bytes += SECTOR;
    }
    t->lba++;
    return 0;
}

/* ---------------- ISO9660 ---------------- */
static void both16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void both32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
    p[4] = (uint8_t)(v >> 24); p[5] = (uint8_t)(v >> 16); p[6] = (uint8_t)(v >> 8); p[7] = (uint8_t)v;
}
static void le32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void be32(uint8_t* p, uint32_t v) { p[3] = (uint8_t)v; p[2] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v >> 16); p[0] = (uint8_t)(v >> 24); }
static void padstr(uint8_t* p, const char* s, int n) { int l = (int)strlen(s); for (int i = 0; i < n; i++) p[i] = (uint8_t)(i < l ? s[i] : ' '); }

/* One timestamp per run, so the copies of the volume descriptors (Data/Data boot header) match. */
static time_t build_time(void) {
    static time_t t0 = 0;
    if (!t0) t0 = time(NULL);
    return t0;
}
static void dir_date(uint8_t* p) {
    time_t now = build_time();
    struct tm* t = gmtime(&now);
    p[0] = (uint8_t)(t->tm_year); p[1] = (uint8_t)(t->tm_mon + 1); p[2] = (uint8_t)t->tm_mday;
    p[3] = (uint8_t)t->tm_hour; p[4] = (uint8_t)t->tm_min; p[5] = (uint8_t)t->tm_sec; p[6] = 0;
}
static void vol_date(uint8_t* p) {
    time_t now = build_time();
    struct tm* t = gmtime(&now);
    char b[20];
    snprintf(b, sizeof b, "%04d%02d%02d%02d%02d%02d00", t->tm_year + 1900, t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec);
    memcpy(p, b, 16); p[16] = 0;
}

static int dir_record(uint8_t* p, const char* name, int nameLen, uint32_t lba, uint32_t size, int isDir) {
    int len = 33 + nameLen;
    if (len & 1) len++;
    memset(p, 0, (size_t)len);
    p[0] = (uint8_t)len;
    both32(p + 2, lba);
    both32(p + 10, size);
    dir_date(p + 18);
    p[25] = isDir ? 2 : 0;
    both16(p + 28, 1);
    p[32] = (uint8_t)nameLen;
    memcpy(p + 33, name, (size_t)nameLen);
    return len;
}

typedef struct { const DiscFile* df; uint32_t size; uint32_t lba; char isoName[40]; } IsoEntry;

static int cmp_iso(const void* a, const void* b) { return strcmp(((const IsoEntry*)a)->isoName, ((const IsoEntry*)b)->isoName); }

static uint32_t file_size(const DiscFile* df) {
    if (df->mem) return df->memSize;
    if (df->zeroSize) return df->zeroSize;
    FILE* f = fopen(df->srcPath, "rb");
    if (!f) return 0xFFFFFFFFu;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return (uint32_t)n;
}

/* Writes a complete ISO9660 volume into track t whose first sector has absolute LBA t->lba.
 * bootArea (may be NULL) fills the 16-sector system area. */
static int write_iso(BuildContext* ctx, Track* t, const uint8_t* bootArea, size_t bootSize,
                     const DiscFile* files, int fileCount, const char* volName, int minSectors, double progBase, double progSpan) {
    uint32_t base = t->lba;
    IsoEntry* ents = (IsoEntry*)calloc((size_t)fileCount + 1, sizeof(IsoEntry));
    for (int i = 0; i < fileCount; i++) {
        ents[i].df = &files[i];
        snprintf(ents[i].isoName, sizeof ents[i].isoName, "%s;1", files[i].isoName);
        ents[i].size = file_size(&files[i]);
        if (ents[i].size == 0xFFFFFFFFu) { build_log(ctx, "error: cannot read %s", files[i].srcPath); free(ents); return -1; }
    }
    qsort(ents, (size_t)fileCount, sizeof(IsoEntry), cmp_iso);

    /* root directory size */
    uint32_t dirBytes = 34 + 34;
    for (int i = 0; i < fileCount; i++) {
        int l = 33 + (int)strlen(ents[i].isoName); if (l & 1) l++;
        if ((dirBytes % SECTOR) + (uint32_t)l > SECTOR) dirBytes = (dirBytes / SECTOR + 1) * SECTOR;
        dirBytes += (uint32_t)l;
    }
    uint32_t dirSectors = (dirBytes + SECTOR - 1) / SECTOR;
    uint32_t rel = 16 + 2 + 2;             /* system area, PVD, terminator, 2 path tables */
    uint32_t rootLba = base + rel;
    rel += dirSectors;
    /* 1ST_READ.BIN last (outermost) is tradition; order otherwise by name */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < fileCount; i++) {
            int isBoot = !strcmp(ents[i].isoName, "1ST_READ.BIN;1");
            if (isBoot != pass) continue;
            ents[i].lba = base + rel;
            rel += (ents[i].size + SECTOR - 1) / SECTOR;
            if (ents[i].size == 0) rel += 0;
        }
    uint32_t total = rel;
    if (total < (uint32_t)minSectors) total = (uint32_t)minSectors;

    uint8_t sec[SECTOR];
    /* system area */
    for (int i = 0; i < 16; i++) {
        memset(sec, 0, SECTOR);
        if (bootArea && (size_t)i * SECTOR < bootSize) {
            size_t n = bootSize - (size_t)i * SECTOR; if (n > SECTOR) n = SECTOR;
            memcpy(sec, bootArea + (size_t)i * SECTOR, n);
        }
        if (track_put(t, sec)) goto ioerr;
    }
    /* PVD */
    memset(sec, 0, SECTOR);
    sec[0] = 1; memcpy(sec + 1, "CD001", 5); sec[6] = 1;
    padstr(sec + 8, "", 32);
    padstr(sec + 40, volName, 32);
    both32(sec + 80, base + total);
    both16(sec + 120, 1); both16(sec + 124, 1); both16(sec + 128, SECTOR);
    both32(sec + 132, 10);                 /* path table size: one root entry */
    le32(sec + 140, base + 18); le32(sec + 144, 0);
    be32(sec + 148, base + 19); be32(sec + 152, 0);
    dir_record(sec + 156, "\0", 1, rootLba, dirSectors * SECTOR, 1);
    padstr(sec + 190, "", 128); padstr(sec + 318, "UTDC", 128); padstr(sec + 446, "UTDC BUILDER", 128); padstr(sec + 574, "UTDC", 128);
    padstr(sec + 702, "", 37); padstr(sec + 739, "", 37); padstr(sec + 776, "", 37);
    vol_date(sec + 813); vol_date(sec + 830);
    memset(sec + 847, '0', 16); sec[863] = 0; memset(sec + 864, '0', 16); sec[880] = 0;
    sec[881] = 1;
    if (track_put(t, sec)) goto ioerr;
    /* terminator */
    memset(sec, 0, SECTOR); sec[0] = 255; memcpy(sec + 1, "CD001", 5); sec[6] = 1;
    if (track_put(t, sec)) goto ioerr;
    if (t->headOnly) { free(ents); return 0; }
    /* path tables */
    memset(sec, 0, SECTOR); sec[0] = 1; le32(sec + 2, rootLba); sec[6] = 1; sec[7] = 0;
    if (track_put(t, sec)) goto ioerr;
    memset(sec, 0, SECTOR); sec[0] = 1; be32(sec + 2, rootLba); sec[6] = 0; sec[7] = 1;
    if (track_put(t, sec)) goto ioerr;
    /* root dir */
    {
        uint8_t* dir = (uint8_t*)calloc(dirSectors, SECTOR);
        uint32_t p = 0;
        p += (uint32_t)dir_record(dir + p, "\0", 1, rootLba, dirSectors * SECTOR, 1);
        p += (uint32_t)dir_record(dir + p, "\1", 1, rootLba, dirSectors * SECTOR, 1);
        for (int i = 0; i < fileCount; i++) {
            int l = 33 + (int)strlen(ents[i].isoName); if (l & 1) l++;
            if ((p % SECTOR) + (uint32_t)l > SECTOR) p = (p / SECTOR + 1) * SECTOR;
            p += (uint32_t)dir_record(dir + p, ents[i].isoName, (int)strlen(ents[i].isoName), ents[i].lba, ents[i].size, 0);
        }
        for (uint32_t s = 0; s < dirSectors; s++) if (track_put(t, dir + (size_t)s * SECTOR)) { free(dir); goto ioerr; }
        free(dir);
    }
    /* file data, in LBA order */
    uint64_t written = 0, toWrite = 0;
    for (int i = 0; i < fileCount; i++) toWrite += ents[i].size;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < fileCount; i++) {
            int isBoot = !strcmp(ents[i].isoName, "1ST_READ.BIN;1");
            if (isBoot != pass) continue;
            if (t->lba != ents[i].lba) { build_log(ctx, "internal error: LBA mismatch"); free(ents); return -1; }
            const DiscFile* df = ents[i].df;
            FILE* src = NULL;
            if (!df->mem && !df->zeroSize) { src = fopen(df->srcPath, "rb"); if (!src) goto ioerr; }
            uint32_t left = ents[i].size, off = 0;
            while (left > 0) {
                memset(sec, 0, SECTOR);
                uint32_t n = left > SECTOR ? SECTOR : left;
                if (df->mem) memcpy(sec, df->mem + off, n);
                else if (src && fread(sec, 1, n, src) != n) { fclose(src); goto ioerr; }
                if (track_put(t, sec)) { if (src) fclose(src); goto ioerr; }
                left -= n; off += n; written += n;
                if ((off & 0xFFFFF) == 0) {
                    if (build_cancelled(ctx)) { if (src) fclose(src); free(ents); return -1; }
                    build_progress(ctx, progBase + progSpan * (double)written / (toWrite ? toWrite : 1), "Writing disc image (%s)", df->isoName);
                }
            }
            if (src) fclose(src);
        }
    memset(sec, 0, SECTOR);
    while (t->lba < base + total) if (track_put(t, sec)) goto ioerr;
    free(ents);
    return 0;
ioerr:
    build_log(ctx, "error: I/O error while writing disc image");
    free(ents);
    return -1;
}

static void path_join_dir(char* out, size_t outLen, const char* filePath, const char* name) {
    const char* slash = NULL;
    for (const char* c = filePath; *c; c++) if (*c == '/' || *c == '\\') slash = c;
    if (slash) snprintf(out, outLen, "%.*s/%s", (int)(slash - filePath), filePath, name);
    else snprintf(out, outLen, "%s", name);
}

static int write_gdi(BuildContext* ctx, const char* outPath, const uint8_t* ip, size_t ipSize,
                     const DiscFile* files, int fileCount, const char* volName) {
    char p1[1024], p2[1024], p3[1024];
    path_join_dir(p1, sizeof p1, outPath, "track01.bin");
    path_join_dir(p2, sizeof p2, outPath, "track02.raw");
    path_join_dir(p3, sizeof p3, outPath, "track03.bin");

    /* Track 1: small low-density data track with a readme */
    static const char readme[] =
        "This disc image was generated by the UTDC builder from a legally owned copy of the game.\r\n"
        "Do not distribute it.\r\n";
    DiscFile rd = { "README.TXT", NULL, (const uint8_t*)readme, (uint32_t)(sizeof(readme) - 1) };
    Track t = {0};
    t.raw = TRK_MODE1_RAW; t.lba = 0;
    t.f = fopen(p1, "wb");
    if (!t.f) { build_log(ctx, "error: cannot create %s", p1); return -1; }
    if (write_iso(ctx, &t, NULL, 0, &rd, 1, volName, 300, 0.85, 0.0)) { fclose(t.f); return -1; }
    fclose(t.f);
    uint32_t t1len = t.lba;

    /* Track 2: audio silence (4 s) */
    FILE* f = fopen(p2, "wb");
    if (!f) { build_log(ctx, "error: cannot create %s", p2); return -1; }
    uint8_t zero[RAW]; memset(zero, 0, RAW);
    for (int i = 0; i < 300; i++) fwrite(zero, 1, RAW, f);
    fclose(f);
    uint32_t t2lba = t1len + 150;

    /* Track 3: high-density area with IP.BIN + game files */
    t.raw = TRK_MODE1_RAW; t.lba = 45000; t.bytes = 0;
    t.f = fopen(p3, "wb");
    if (!t.f) { build_log(ctx, "error: cannot create %s", p3); return -1; }
    if (write_iso(ctx, &t, ip, ipSize, files, fileCount, volName, 0, 0.85, 0.14)) { fclose(t.f); return -1; }
    fclose(t.f);
    ctx->stats.discBytes = t.bytes;

    f = fopen(outPath, "wb");
    if (!f) { build_log(ctx, "error: cannot create %s", outPath); return -1; }
    fprintf(f, "3\n1 0 4 2352 track01.bin 0\n2 %u 0 2352 track02.raw 0\n3 45000 4 2352 track03.bin 0\n", t2lba);
    fclose(f);
    build_log(ctx, "Wrote %s (+ track01.bin, track02.raw, track03.bin: %.1f MB)", outPath, t.bytes / 1048576.0);
    return 0;
}

/* ================= CD-R (self-boot) images =================
 *
 * A Dreamcast boots a CD-R through the MIL-CD path: the disc has two sessions, an audio track in
 * the first and a Mode 2 Form 1 data track in the second. The data track starts at the LBA the
 * drive reports as the start of the second session; after a 4 second audio track written
 * track-at-once that is LBA 11702 on every drive, so the ISO9660 volume (and IP.BIN in its
 * system area) is built for that address. When the BIOS boots a CD-R it unscrambles
 * 1ST_READ.BIN while loading it, so the file has to be stored scrambled. */

/* Data/Data CD-R (DATA_DATA): session 1 holds the whole ISO9660 volume, built for LBA 0, in one
 * Mode 2 Form 1 track; session 2 holds a 300-sector "boot header" track with only IP.BIN and the
 * volume descriptors (copies of ISO sectors 0-17). The BIOS boots from the last session: it reads
 * IP.BIN there and the volume descriptor's root directory, whose extents point back into session 1.
 * Same layout as cdi4dc -d / BootDreams "Data/Data". The header track starts after the first
 * session's track, its lead-out (6750), the next lead-in (4500) and a 150-sector pregap. */
#define CDR_SESSION_GAP  11400
#define CDR_HEADER_LEN   300      /* sectors in the Data/Data boot header track, before its run-out */

#define CDR_DATA_LBA     11702
#define CDR_AUDIO_LEN    302      /* sectors in the audio track (300 + 2 run-out), as burned */
#define CDR_PREGAP       150
#define CDR_MIN_TRACK    302

/* The boot loader's scrambling, applied in reverse: the file is cut into chunks of 2 MB, then
   ever smaller powers of two down to 32 bytes; inside a chunk, 32-byte slices are permuted by a
   small LCG seeded with the file size. */
typedef struct { uint32_t seed; } ScrRng;
static uint32_t scr_next(ScrRng* r) { r->seed = (r->seed * 2109u + 9273u) & 0x7fffu; return (r->seed + 0xc000u) & 0xffffu; }
static uint8_t* scramble_boot(const uint8_t* src, uint32_t size) {
    uint8_t* dst = (uint8_t*)malloc(size ? size : 1);
    int32_t* idx = (int32_t*)malloc(sizeof(int32_t) * (2048 * 1024 / 32));
    if (!dst || !idx) { free(dst); free(idx); return NULL; }
    ScrRng rng = { size & 0xffffu };
    uint32_t in = 0, out = 0, left = size;
    for (uint32_t chunk = 2048 * 1024; chunk >= 32; chunk >>= 1) {
        while (left >= chunk) {
            int32_t n = (int32_t)(chunk / 32);
            for (int32_t i = 0; i < n; i++) idx[i] = i;
            for (int32_t i = n - 1; i >= 0; i--) {
                int32_t x = (int32_t)((scr_next(&rng) * (uint32_t)i) >> 16);
                int32_t t = idx[i]; idx[i] = idx[x]; idx[x] = t;
                /* slice idx[i] of the chunk is stored next */
                memcpy(dst + out, src + in + (size_t)32 * idx[i], 32);
                out += 32;
            }
            in += chunk; left -= chunk;
        }
    }
    if (left) memcpy(dst + out, src + in, left);
    free(idx);
    return dst;
}

/* Replaces 1ST_READ.BIN in the file list with its scrambled copy (caller frees *owned). */
/* Sectors write_iso uses for these files (system area, descriptors, path tables, root directory,
   file data). */
static uint32_t iso_sectors(const DiscFile* files, int fileCount) {
    uint32_t dirBytes = 34 + 34, data = 0;
    for (int i = 0; i < fileCount; i++) {
        int l = 33 + (int)strlen(files[i].isoName) + 2; if (l & 1) l++;
        if ((dirBytes % SECTOR) + (uint32_t)l > SECTOR) dirBytes = (dirBytes / SECTOR + 1) * SECTOR;
        dirBytes += (uint32_t)l;
        data += (file_size(&files[i]) + SECTOR - 1) / SECTOR;
    }
    return 16 + 2 + 2 + (dirBytes + SECTOR - 1) / SECTOR + data;
}

/* ---- CD-R padding ----
 * The Dreamcast drive spins at a constant angular velocity: the outer edge of a disc passes the
 * laser about twice as fast as the inner edge, so data there reads faster and a seek between two
 * files crosses fewer tracks. A zero-filled file whose name sorts first (0DUMMY.DAT) takes the
 * inner part of the disc; AUDIO.BIN comes next and DATA.WIN, TEXTURES.BIN and 1ST_READ.BIN end
 * up at the very edge. The disc is filled up to its capacity minus the last session's lead-out
 * and a 16 MB margin (the last millimetres of cheap or 80-minute CD-Rs read least reliably). */
#define CDR_LAST_LEADOUT 2250       /* lead-out of a second session: 30 s */
#define CDR_PAD_MARGIN   8192       /* 16 MB */
static uint32_t cdr_capacity(int padMb) { return padMb >= 700 ? 359849u : 332849u; }   /* 80 / 74 min */

static DiscFile* files_for_cdr_base(BuildContext* ctx, const DiscFile* files, int fileCount, uint8_t** owned) {
    *owned = NULL;
    DiscFile* list = (DiscFile*)malloc(sizeof(DiscFile) * (size_t)(fileCount + 1));
    if (!list) return NULL;
    memcpy(list, files, sizeof(DiscFile) * (size_t)fileCount);
    for (int i = 0; i < fileCount; i++) {
        if (strcmp(list[i].isoName, "1ST_READ.BIN")) continue;
        if (!list[i].mem) { build_log(ctx, "internal error: boot file must be in memory"); free(list); return NULL; }
        *owned = scramble_boot(list[i].mem, list[i].memSize);
        if (!*owned) { free(list); return NULL; }
        list[i].mem = *owned;
    }
    return list;
}

static DiscFile* files_for_cdr(BuildContext* ctx, const DiscFile* files, int fileCount, uint8_t** owned,
                               int dataData, uint32_t dataLba, int padMb, int* countOut) {
    DiscFile* list = files_for_cdr_base(ctx, files, fileCount, owned);
    *countOut = fileCount;
    if (!list || !padMb) return list;
    DiscFile dummy = { "0DUMMY.DAT", NULL, NULL, 0, 1 };
    list[fileCount] = dummy;
    uint32_t iso = iso_sectors(list, fileCount + 1);                /* with a 1-sector dummy */
    if (iso < CDR_MIN_TRACK - 2) iso = CDR_MIN_TRACK - 2;
    uint32_t dataLen = iso + 2;                                        /* + run-out */
    uint32_t end = dataData ? dataLen + CDR_SESSION_GAP + CDR_HEADER_LEN + 2 : dataLba + dataLen;
    uint32_t limit = cdr_capacity(padMb) - CDR_LAST_LEADOUT - CDR_PAD_MARGIN;
    if (end + 1024 > limit) {
        build_log(ctx, "Padding: the game already fills a %d MB CD-R, no padding added", padMb);
        return list;
    }
    uint32_t padSectors = limit - end + 1;
    list[fileCount].zeroSize = padSectors * SECTOR;
    *countOut = fileCount + 1;
    build_log(ctx, "Padding: %.0f MB padding file (0DUMMY.DAT) first; the game data fills the outer part of a %d MB CD-R",
              padSectors * (double)SECTOR / 1048576.0, padMb);
    return list;
}

/* --- DiscJuggler (.cdi, version 3.5) image ---
 * Track data comes first, each track stored with its pregap: the audio track as 2352-byte
 * sectors, the data track as 2336-byte Mode 2 sectors. The track/session descriptors follow at
 * the end of the file; its last 4 bytes give the descriptor size. This is the same layout the
 * usual Dreamcast self-boot tools write, which DiscJuggler, ImgBurn, Alcohol and the emulators
 * all read. */
typedef struct { uint8_t* p; size_t n, cap; } Buf;
static void b_put(Buf* b, const void* d, size_t n) {
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 256; b->p = (uint8_t*)realloc(b->p, b->cap); }
    memcpy(b->p + b->n, d, n); b->n += n;
}
static void b_zero(Buf* b, size_t n) { uint8_t z[64] = {0}; while (n) { size_t k = n > 64 ? 64 : n; b_put(b, z, k); n -= k; } }
static void b_u8(Buf* b, uint32_t v) { uint8_t x = (uint8_t)v; b_put(b, &x, 1); }
static void b_u16(Buf* b, uint32_t v) { uint8_t x[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; b_put(b, x, 2); }
static void b_u32(Buf* b, uint32_t v) { uint8_t x[4]; le32(x, v); b_put(b, x, 4); }
static void b_ff(Buf* b, size_t n) { while (n--) b_u8(b, 0xff); }

/* Common start of every descriptor: two track marks, an image-file name and the fields
   DiscJuggler 4 adds before the track geometry. */
static void cdi_desc_start(Buf* b, const char* imageName) {
    static const uint8_t mark[10] = { 0, 0, 1, 0, 0, 0, 0xff, 0xff, 0xff, 0xff };
    b_put(b, mark, 10); b_put(b, mark, 10);
    b_u16(b, 0x00ab); b_u16(b, 0x0210);
    size_t nl = strlen(imageName); if (nl > 255) nl = 255;
    b_u8(b, (uint32_t)nl); b_put(b, imageName, nl);
    b_zero(b, 11); b_u32(b, 2);            /* medium: CD-R */
    b_zero(b, 4); b_u32(b, 0x80000000u);  /* extended (DiscJuggler 4) fields follow */
    b_u32(b, 360000);                     /* medium capacity in sectors: 80 min */
    b_u32(b, 0x00980000u);
}

/* Track geometry and parameters (195 bytes incl. the session trailer bytes that follow). */
typedef struct {
    uint32_t pregap, length, mode, session, startLba, sectorSizeCode, trackType;
} CdiTrack;
static void cdi_track(Buf* b, const CdiTrack* t) {
    uint32_t total = t->pregap + t->length;
    b_u16(b, 2);
    b_u32(b, t->pregap);
    b_u32(b, t->length);
    b_zero(b, 6);
    b_u32(b, t->mode);                    /* 0 audio, 2 Mode 2 */
    b_zero(b, 4); b_u32(b, t->session); b_zero(b, 4);
    b_u32(b, t->startLba);
    b_u32(b, total);
    b_zero(b, 16);
    b_u32(b, t->sectorSizeCode);          /* 0: 2048, 1: 2336, 2: 2352 */
    b_u32(b, t->trackType);               /* 0 audio, 4 data */
    b_u8(b, 0); b_u32(b, total);          /* total again (unaligned) */
    b_zero(b, 0x5a - 0x45);
    b_ff(b, 8);
    b_u32(b, 1); b_u32(b, 0x80); b_u32(b, 2); b_u32(b, 0x10);   /* audio parameters: 2 ch, 16 bit */
    b_u16(b, 44100);                      /* sample rate */
    b_zero(b, 0xa0 - 0x74);
    b_ff(b, 4);
    b_zero(b, 0xb0 - 0xa4);
}

/* Track descriptor trailers (the 19 bytes after the geometry). A data track ends with its mode
   and start LBA; a session that is not the last one ends with the next session's track count. */
static void cdi_trailer_audio(Buf* b) { b_zero(b, 13); }
static void cdi_trailer_data(Buf* b, uint32_t startLba) { b_u32(b, 2); b_zero(b, 4); b_u32(b, startLba); b_zero(b, 1); }
static void cdi_next_session(Buf* b, uint32_t tracks) { b_u16(b, tracks); b_u32(b, 0); }

/* dataData = 0: session 1 audio (302 sectors), session 2 data at CDR_DATA_LBA, dataLen sectors.
   dataData = 1: session 1 data at LBA 0, dataLen sectors; session 2 boot header at hdrLba. */
static int cdi_write_trailer(FILE* f, const char* imageName, const char* volName, int dataData,
                             uint32_t dataLen, uint32_t hdrLba) {
    Buf b = {0};
    b_u16(&b, 2);                       /* sessions */
    b_u16(&b, 1);                       /* tracks in session 1 */
    b_u32(&b, 0);
    uint32_t endLba;
    if (!dataData) {
        /* session 1: audio track */
        cdi_desc_start(&b, imageName);
        CdiTrack a = { CDR_PREGAP, CDR_AUDIO_LEN, 0, 0, 0, 2, 0 };
        cdi_track(&b, &a);
        cdi_trailer_audio(&b); cdi_next_session(&b, 1);
        /* session 2: data track */
        cdi_desc_start(&b, imageName);
        CdiTrack d = { CDR_PREGAP, dataLen, 2, 1, CDR_DATA_LBA, 1, 4 };
        cdi_track(&b, &d);
        cdi_trailer_data(&b, CDR_DATA_LBA); b_zero(&b, 6);
        endLba = CDR_DATA_LBA + dataLen;
    } else {
        /* session 1: the game data track */
        cdi_desc_start(&b, imageName);
        CdiTrack d = { CDR_PREGAP, dataLen, 2, 0, 0, 1, 4 };
        cdi_track(&b, &d);
        cdi_trailer_data(&b, 0); cdi_next_session(&b, 1);
        /* session 2: boot header track */
        cdi_desc_start(&b, imageName);
        CdiTrack h = { CDR_PREGAP, CDR_HEADER_LEN + 2, 2, 1, hdrLba, 1, 4 };
        cdi_track(&b, &h);
        cdi_trailer_data(&b, hdrLba); b_zero(&b, 6);
        endLba = hdrLba + CDR_HEADER_LEN + 2;
    }
    /* disc descriptor */
    cdi_desc_start(&b, imageName);
    b_u32(&b, endLba + CDR_PREGAP);     /* total sectors used (as DiscJuggler/cdi4dc count it) */
    size_t vl = strlen(volName); if (vl > 255) vl = 255;
    b_u8(&b, (uint32_t)vl); b_put(&b, volName, vl);
    {
        uint8_t tail[42] = {0};
        tail[1] = 1; tail[5] = 1;
        le32(tail + 0x26, 0x80000006u);  /* image version 3.5 */
        b_put(&b, tail, sizeof tail);
    }
    b_u32(&b, (uint32_t)(b.n + 4));     /* descriptor size: header is at file size - this */
    int ok = fwrite(b.p, 1, b.n, f) == b.n;
    free(b.p);
    return ok ? 0 : -1;
}

static const char* base_name(const char* p) {
    const char* s = p;
    for (const char* c = p; *c; c++) if (*c == '/' || *c == '\\') s = c + 1;
    return s;
}

/* Writes the Data/Data boot header track: sectors 0-17 of the session-1 volume, padded with zeros
   to CDR_HEADER_LEN sectors. */
static int write_header_track(Track* t, const uint8_t* head18) {
    uint8_t sec[SECTOR];
    for (int i = 0; i < CDR_HEADER_LEN; i++) {
        if (i < 18) memcpy(sec, head18 + (size_t)i * SECTOR, SECTOR); else memset(sec, 0, SECTOR);
        if (track_put(t, sec)) return -1;
    }
    return 0;
}

/* Builds the first 18 sectors (system area with IP.BIN, PVD, terminator) of the volume that
   write_iso lays out for these files at baseLba. The PVD holds the volume size and the root
   directory's LBA, which depend on the file list, so this is the same layout as the data track. */
static int iso_head_in_memory(BuildContext* ctx, const uint8_t* ip, size_t ipSize, const DiscFile* files, int fileCount,
                              const char* volName, uint32_t baseLba, uint8_t* out18) {
    Track t = {0};
    t.raw = TRK_MEM; t.lba = baseLba; t.headOnly = 1; t.mem = out18; t.memSectors = 18;
    if (write_iso(ctx, &t, ip, ipSize, files, fileCount, volName, CDR_MIN_TRACK - 2, 0.85, 0.0) || t.bytes != 18 * SECTOR) {
        build_log(ctx, "error: could not prepare the boot header");
        return -1;
    }
    return 0;
}

static int write_cdi(BuildContext* ctx, const char* outPath, int dataData, const uint8_t* ip, size_t ipSize,
                     const DiscFile* files, int fileCount, const char* volName, int padMb) {
    uint8_t* scr = NULL;
    DiscFile* list = files_for_cdr(ctx, files, fileCount, &scr, dataData, dataData ? 0 : CDR_DATA_LBA, padMb, &fileCount);
    if (!list) return -1;
    FILE* f = fopen(outPath, "wb");
    if (!f) { build_log(ctx, "error: cannot create %s", outPath); free(list); free(scr); return -1; }
    int rc = -1;
    uint8_t sec[M2];
    uint8_t* head18 = NULL;
    uint32_t dataLen = 0, hdrLba = 0, dataLba = dataData ? 0 : CDR_DATA_LBA;
    if (!dataData) {
        /* session 1: silent audio track, stored with its 2 s pregap */
        uint8_t zero[RAW]; memset(zero, 0, RAW);
        for (int i = 0; i < CDR_PREGAP + CDR_AUDIO_LEN; i++) if (fwrite(zero, 1, RAW, f) != RAW) goto ioerr;
    }
    /* the game data track (session 2 for Audio/Data, session 1 for Data/Data): pregap, ISO, run-out */
    make_m2f2_empty(sec);
    for (int i = 0; i < CDR_PREGAP; i++) if (fwrite(sec, 1, M2, f) != M2) goto ioerr;
    {
        Track t = {0};
        t.f = f; t.raw = TRK_MODE2_2336; t.lba = dataLba;
        if (write_iso(ctx, &t, ip, ipSize, list, fileCount, volName, CDR_MIN_TRACK - 2, 0.85, dataData ? 0.13 : 0.14)) goto out;
        make_m2f2_empty(sec);
        for (int i = 0; i < 2; i++) { if (fwrite(sec, 1, M2, f) != M2) goto ioerr; t.lba++; }
        dataLen = t.lba - dataLba;
    }
    if (dataData) {
        /* session 2: pregap + boot header track (IP.BIN and the session-1 volume descriptors) */
        hdrLba = dataLen + CDR_SESSION_GAP;
        head18 = (uint8_t*)malloc(18 * SECTOR);
        if (!head18 || iso_head_in_memory(ctx, ip, ipSize, list, fileCount, volName, 0, head18)) goto out;
        make_m2f2_empty(sec);
        for (int i = 0; i < CDR_PREGAP; i++) if (fwrite(sec, 1, M2, f) != M2) goto ioerr;
        Track h = {0};
        h.f = f; h.raw = TRK_MODE2_2336; h.lba = hdrLba;
        if (write_header_track(&h, head18)) goto ioerr;
        make_m2f2_empty(sec);
        for (int i = 0; i < 2; i++) if (fwrite(sec, 1, M2, f) != M2) goto ioerr;
    }
    uint64_t discBytes = (uint64_t)dataLen * SECTOR;
    uint32_t endLba = dataData ? hdrLba + CDR_HEADER_LEN + 2 : CDR_DATA_LBA + dataLen;
    if (endLba + CDR_PREGAP > 359849u) {
        build_log(ctx, "error: the game data (%.0f MB) does not fit on an 80 minute CD-R", discBytes / 1048576.0);
        goto out;
    }
    if (cdi_write_trailer(f, base_name(outPath), volName, dataData, dataLen, hdrLba)) goto ioerr;
    ctx->stats.discBytes = discBytes;
    if (dataData)
        build_log(ctx, "Wrote %s (CD-R image, Data/Data: game data in session 1, boot header at LBA %u; %.1f MB, fits on a %s CD-R)",
                  outPath, hdrLba, discBytes / 1048576.0, padMb == 650 ? "650 MB / 74 min" : "700 MB / 80 min");
    else
        build_log(ctx, "Wrote %s (CD-R image, Audio/Data, %.1f MB of data; fits on a %s CD-R)", outPath, discBytes / 1048576.0,
                  padMb == 650 ? "650 MB / 74 min" : "700 MB / 80 min");
    rc = 0;
    goto out;
ioerr:
    build_log(ctx, "error: I/O error while writing %s", outPath);
out:
    if (fclose(f) && rc == 0) { build_log(ctx, "error: I/O error while writing %s", outPath); rc = -1; }
    free(list); free(scr); free(head18);
    return rc;
}

/* --- burning kit for macOS / Linux (cdrecord) ---
 * audio.raw (4 s of silence) and data.iso (2048-byte sectors, built for the second session's
 * start LBA), plus a script that burns both sessions. */
static const char kBurnScript[] =
"#!/bin/sh\n"
"# Burns UNDERTALE for Dreamcast to a CD-R as a self-booting disc (macOS and Linux).\n"
"# Needs cdrecord: macOS: brew install cdrtools   Debian/Ubuntu: sudo apt install wodim\n"
"# Usage: sh burn-cdr.sh [device]   (Linux default /dev/sr0, macOS default IODVDServices)\n"
"set -e\n"
"cd \"$(dirname \"$0\")\"\n"
"MSINFO_EXPECTED=\"0,%u\"\n"
"SPEED=\"${SPEED:-4}\"\n"
"if command -v cdrecord >/dev/null 2>&1; then CDR=cdrecord\n"
"elif command -v wodim >/dev/null 2>&1; then CDR=wodim\n"
"else\n"
"  echo \"cdrecord was not found.\"\n"
"  echo \"  macOS:  install Homebrew (https://brew.sh), then: brew install cdrtools\"\n"
"  echo \"  Linux:  sudo apt install wodim   (or your distribution's cdrtools/cdrkit package)\"\n"
"  exit 1\n"
"fi\n"
"OS=$(uname -s)\n"
"if [ -n \"$1\" ]; then DEV=\"$1\"; elif [ \"$OS\" = Darwin ]; then DEV=IODVDServices; else DEV=/dev/sr0; fi\n"
"SUDO=\"\"; if [ \"$(id -u)\" != 0 ]; then SUDO=sudo; fi\n"
"unmount_disc() {\n"
"  # macOS mounts the disc between the two sessions; cdrecord needs it unmounted\n"
"  if [ \"$OS\" = Darwin ]; then\n"
"    for d in $(diskutil list | awk '/CD_partition_scheme|CD_DA|cddafs/ {print $NF}' | grep '^disk' | sort -u); do diskutil unmountDisk \"$d\" >/dev/null 2>&1 || true; done\n"
"  fi\n"
"}\n"
"echo \"Insert a blank CD-R (good quality, 700 MB / 80 min). Burning at ${SPEED}x on $DEV with $CDR.\"\n"
"echo \"Step 1/2: audio session\"\n"
"unmount_disc\n"
"$SUDO $CDR dev=\"$DEV\" speed=\"$SPEED\" -tao -multi -audio audio.raw\n"
"sleep 5\n"
"unmount_disc\n"
"MSINFO=$($SUDO $CDR dev=\"$DEV\" -msinfo | tail -n 1 | tr -d ' \\r')\n"
"if [ \"$MSINFO\" != \"$MSINFO_EXPECTED\" ]; then\n"
"  echo \"This drive reports the second session at $MSINFO, but data.iso was built for $MSINFO_EXPECTED.\"\n"
"  echo \"Rebuild the burning files for this drive with the command-line builder:\"\n"
"  echo \"  utdc-builder-cli <Undertale folder> UNDERTALE.cdi --burn-kit --msinfo ${MSINFO#*,}\"\n"
"  echo \"then run this script again with a new CD-R.\"\n"
"  exit 1\n"
"fi\n"
"echo \"Step 2/2: data session\"\n"
"unmount_disc\n"
"$SUDO $CDR dev=\"$DEV\" speed=\"$SPEED\" -tao -xa data.iso\n"
"echo \"Done. The disc boots on Dreamcast consoles that support CD-R (MIL-CD), most made before late 2000.\"\n";

/* Data/Data kit: data.iso (the whole volume, built for LBA 0) is burned as the first session and
 * header.iso (IP.BIN + volume descriptors) as the second. The header's contents don't depend on
 * where the drive starts the second session, so no msinfo check is needed. */
static const char kBurnScriptDD[] =
"#!/bin/sh\n"
"# Burns UNDERTALE for Dreamcast to a CD-R as a self-booting Data/Data disc (macOS and Linux).\n"
"# Needs cdrecord: macOS: brew install cdrtools   Debian/Ubuntu: sudo apt install wodim\n"
"# Usage: sh burn-cdr.sh [device]   (Linux default /dev/sr0, macOS default IODVDServices)\n"
"set -e\n"
"cd \"$(dirname \"$0\")\"\n"
"SPEED=\"${SPEED:-4}\"\n"
"if command -v cdrecord >/dev/null 2>&1; then CDR=cdrecord\n"
"elif command -v wodim >/dev/null 2>&1; then CDR=wodim\n"
"else\n"
"  echo \"cdrecord was not found.\"\n"
"  echo \"  macOS:  install Homebrew (https://brew.sh), then: brew install cdrtools\"\n"
"  echo \"  Linux:  sudo apt install wodim   (or your distribution's cdrtools/cdrkit package)\"\n"
"  exit 1\n"
"fi\n"
"OS=$(uname -s)\n"
"if [ -n \"$1\" ]; then DEV=\"$1\"; elif [ \"$OS\" = Darwin ]; then DEV=IODVDServices; else DEV=/dev/sr0; fi\n"
"SUDO=\"\"; if [ \"$(id -u)\" != 0 ]; then SUDO=sudo; fi\n"
"unmount_disc() {\n"
"  # macOS mounts the disc between the two sessions; cdrecord needs it unmounted\n"
"  if [ \"$OS\" = Darwin ]; then\n"
"    for d in $(diskutil list | awk '/CD_partition_scheme|CD_DA|cddafs/ {print $NF}' | grep '^disk' | sort -u); do diskutil unmountDisk \"$d\" >/dev/null 2>&1 || true; done\n"
"  fi\n"
"}\n"
"echo \"Insert a blank CD-R (good quality, 700 MB / 80 min). Burning at ${SPEED}x on $DEV with $CDR.\"\n"
"echo \"Step 1/2: game data session\"\n"
"unmount_disc\n"
"$SUDO $CDR dev=\"$DEV\" speed=\"$SPEED\" -tao -multi -xa data.iso\n"
"sleep 5\n"
"unmount_disc\n"
"echo \"Step 2/2: boot session\"\n"
"$SUDO $CDR dev=\"$DEV\" speed=\"$SPEED\" -tao -xa header.iso\n"
"echo \"Done. The disc boots on Dreamcast consoles that support CD-R (MIL-CD).\"\n";

#ifdef _WIN32
#include <direct.h>
#define MKDIR_IMPL(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR_IMPL(p) mkdir(p, 0755)
#endif

static int write_burn_kit(BuildContext* ctx, const char* outPath, int dataData, uint32_t dataLba, const uint8_t* ip, size_t ipSize,
                          const DiscFile* files, int fileCount, const char* volName, int padMb) {
    char dir[1024], p[1100];
    path_join_dir(dir, sizeof dir, outPath, "burn-kit");
    MKDIR_IMPL(dir);
    uint8_t* scr = NULL;
    if (dataData) dataLba = 0;
    DiscFile* list = files_for_cdr(ctx, files, fileCount, &scr, dataData, dataLba, padMb, &fileCount);
    if (!list) return -1;
    int rc = -1;
    FILE* f;
    uint8_t* head18 = NULL;
    if (!dataData) {
        snprintf(p, sizeof p, "%s/audio.raw", dir);
        if (!(f = fopen(p, "wb"))) goto cant;
        { uint8_t z[RAW]; memset(z, 0, RAW); for (int i = 0; i < 300; i++) fwrite(z, 1, RAW, f); }
        if (fclose(f)) goto cant;
    } else {
        snprintf(p, sizeof p, "%s/audio.raw", dir);
        remove(p);                                  /* left over from an Audio/Data kit */
    }
    snprintf(p, sizeof p, "%s/data.iso", dir);
    if (!(f = fopen(p, "wb"))) goto cant;
    {
        Track t = {0};
        t.f = f; t.raw = TRK_ISO; t.lba = dataLba;
        if (write_iso(ctx, &t, ip, ipSize, list, fileCount, volName, CDR_MIN_TRACK - 2, 0.99, 0.0)) { fclose(f); goto out; }
    }
    if (fclose(f)) goto cant;
    if (dataData) {
        head18 = (uint8_t*)malloc(18 * SECTOR);
        if (!head18 || iso_head_in_memory(ctx, ip, ipSize, list, fileCount, volName, 0, head18)) goto out;
        snprintf(p, sizeof p, "%s/header.iso", dir);
        if (!(f = fopen(p, "wb"))) goto cant;
        Track h = {0};
        h.f = f; h.raw = TRK_ISO; h.lba = 0;
        if (write_header_track(&h, head18)) { fclose(f); goto cant; }
        if (fclose(f)) goto cant;
    } else {
        snprintf(p, sizeof p, "%s/header.iso", dir);
        remove(p);
    }
    snprintf(p, sizeof p, "%s/burn-cdr.sh", dir);
    if (!(f = fopen(p, "wb"))) goto cant;
    if (dataData) fputs(kBurnScriptDD, f); else fprintf(f, kBurnScript, dataLba);
    if (fclose(f)) goto cant;
    snprintf(p, sizeof p, "%s/README.txt", dir);
    if ((f = fopen(p, "wb"))) {
        fprintf(f,
            "Burning UNDERTALE for Dreamcast on macOS or Linux\r\n"
            "=================================================\r\n\r\n"
            "1. Copy this burn-kit folder to the Mac or Linux PC with the CD burner.\r\n"
            "2. Install cdrecord:\r\n"
            "     macOS: install Homebrew from https://brew.sh, then run:  brew install cdrtools\r\n"
            "     Linux: sudo apt install wodim   (or your distribution's cdrtools/cdrkit)\r\n"
            "3. Open a terminal in this folder and run:  sh burn-cdr.sh\r\n");
        if (dataData)
            fprintf(f,
            "   It burns two sessions: the game data (data.iso), then a small boot session (header.iso).\r\n");
        else
            fprintf(f,
            "   It burns two sessions: a short silent audio track, then the game data.\r\n");
        fprintf(f,
            "   Optional: SPEED=8 sh burn-cdr.sh  (default 4x; slow burns read best on a Dreamcast)\r\n"
            "   Linux with several drives:  sh burn-cdr.sh /dev/sr1\r\n\r\n");
        if (!dataData)
            fprintf(f,
            "data.iso is built for a second session starting at LBA %u. The script checks what your drive\r\n"
            "reports after the first session and stops if it differs, before writing any game data.\r\n\r\n", dataLba);
        fprintf(f, "Generated from your own copy of the game. Do not distribute.\r\n");
        fclose(f);
    }
    build_log(ctx, dataData ? "Wrote %s (data.iso, header.iso, burn-cdr.sh for burning a Data/Data disc on macOS/Linux)"
                            : "Wrote %s (audio.raw, data.iso, burn-cdr.sh for burning on macOS/Linux)", dir);
    rc = 0;
    goto out;
cant:
    build_log(ctx, "error: cannot write %s", p);
out:
    free(list); free(scr); free(head18);
    return rc;
}

int disc_write(BuildContext* ctx, DiscFormat fmt, const char* outPath,
               const uint8_t* ipBin, size_t ipSize,
               const DiscFile* files, int fileCount, const char* volumeName, int padMb) {
    if (fmt == DISC_FORMAT_GDI) return write_gdi(ctx, outPath, ipBin, ipSize, files, fileCount, volumeName);
    if (fmt == DISC_FORMAT_CDI) return write_cdi(ctx, outPath, 0, ipBin, ipSize, files, fileCount, volumeName, padMb);
    if (fmt == DISC_FORMAT_CDI_DATA_DATA) return write_cdi(ctx, outPath, 1, ipBin, ipSize, files, fileCount, volumeName, padMb);
    build_log(ctx, "error: unknown disc format");
    return -1;
}

int disc_write_burn_kit(BuildContext* ctx, DiscFormat fmt, const char* outPath, uint32_t msinfo,
                        const uint8_t* ipBin, size_t ipSize,
                        const DiscFile* files, int fileCount, const char* volumeName, int padMb) {
    return write_burn_kit(ctx, outPath, fmt == DISC_FORMAT_CDI_DATA_DATA, msinfo ? msinfo : CDR_DATA_LBA,
                          ipBin, ipSize, files, fileCount, volumeName, padMb);
}
