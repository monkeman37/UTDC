/* Command-line front end: utdc-builder <game folder> <output.gdi>
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "build.h"
#include "win_crash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void on_log(void* u, const char* line) { (void)u; printf("%s\n", line); fflush(stdout); }
static void on_progress(void* u, double f, const char* s) {
    (void)u;
    static int last = -1;
    int pct = (int)(f * 100);
    if (pct != last) { printf("[%3d%%] %s\n", pct, s); fflush(stdout); last = pct; }
}

int main(int argc, char** argv) {
    win_crash_install();
    if (argc < 3) {
        fprintf(stderr, "UTDC builder %s\nusage: %s <Undertale folder> <output.gdi|output.cdi> [--data-data] [--burn-kit] [--msinfo LBA] [--pad 700|650] [--music-rate HZ] [--sfx-rate HZ] [--overlay] [--log] [--test-inputs FILE] [--exit-frame N] [--cfg KEY=VALUE]\n", UTDC_VERSION, argv[0]);
        return 2;
    }
    BuildOptions o = {0};
    o.gameDir = argv[1];
    o.outPath = argv[2];
    o.format = DISC_FORMAT_GDI;
    {   /* .cdi: CD-R image for burning */
        size_t l = strlen(o.outPath);
        if (l > 4 && (!strcmp(o.outPath + l - 4, ".cdi") || !strcmp(o.outPath + l - 4, ".CDI"))) o.format = DISC_FORMAT_CDI;
    }
    int dataData = 0;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--overlay")) { o.overlay = 1; continue; }
        if (!strcmp(argv[i], "--log")) { o.log = 1; continue; }
        if (!strcmp(argv[i], "--burn-kit")) { o.burnKit = 1; continue; }
        if (!strcmp(argv[i], "--data-data")) { dataData = 1; continue; }
        if (!strcmp(argv[i], "--audio-data")) { dataData = 0; continue; }
        if (i + 1 >= argc) break;
        if (!strcmp(argv[i], "--music-rate")) o.musicRate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sfx-rate")) o.sfxRate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--test-inputs")) o.testInputs = argv[++i];
        else if (!strcmp(argv[i], "--msinfo")) o.msinfo = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--pad")) {
            o.padMb = atoi(argv[++i]);
            if (o.padMb != 700 && o.padMb != 650) { fprintf(stderr, "--pad takes the CD-R size in MB: 700 or 650\n"); return 2; }
        }
        else if (!strcmp(argv[i], "--exit-frame")) o.exitFrame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cfg") && o.extraCfgCount < 16) o.extraCfg[o.extraCfgCount++] = argv[++i];
    }
    if (dataData) {
        if (o.format != DISC_FORMAT_CDI) { fprintf(stderr, "--data-data needs an output name ending in .cdi\n"); return 2; }
        o.format = DISC_FORMAT_CDI_DATA_DATA;
    }
    if (o.padMb && o.format == DISC_FORMAT_GDI) fprintf(stderr, "note: --pad only applies to .cdi images; ignored\n");
    if (o.format == DISC_FORMAT_GDI) o.padMb = 0;
    BuildContext ctx = {0};
    ctx.log = on_log; ctx.progress = on_progress;
    int rc = utdc_build(&ctx, &o);
    if (rc == 0) printf("Build finished.\n");
    return rc ? 1 : 0;
}
