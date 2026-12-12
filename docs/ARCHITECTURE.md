# Architecture

## Hardware budget

| Resource | Dreamcast | How UTDC fits |
|---|---|---|
| Main RAM | 16 MB | data.win without textures/audio (~16 MB on disc → ~10.6 MB parsed), rooms loaded lazily, bytecode deflated per script (5.0 MB → 1.2 MB + 1 MB cache), string constants shared instead of copied |
| VRAM | 8 MB | 640×480 double buffer + 640 KB vertex buffers; ~5.4 MB left for a texture-page LRU cache |
| Sound RAM | 2 MB | 3 music streams × 2 × 16 KB buffers; ~1.2 MB LRU cache of ADPCM sound effects |
| CPU | SH-4 200 MHz | float reals (`USE_FLOAT_REALS`), no int64 RValues, 30 fps game logic ≈ 2 ms/frame |

## Disc layout (GD-ROM, high-density area from LBA 45000)

```
IP.BIN        boot sector (makeip), 16 sectors
1ST_READ.BIN  runner (unscrambled; GD-ROM boot)
DATA.WIN      data.win minus TXTR/AUDO payloads
TEXTURES.BIN  repacked texture pages (common/utdc_formats.h)
AUDIO.BIN     ADPCM music streams, then all sound effects together at the end (next to DATA.WIN)
UTDC.CFG      title / debug options
INPUT.JSN     (test builds only) scripted input
```

KallistiOS normally mounts the low-density track only; `toolchain/patches/`
makes `fs_iso9660` read the high-density area's TOC first when the drive reports a
GD-ROM (CD-Rs use the normal TOC; the drive isn't asked for a high-density area a CD
doesn't have). A second patch turns off GD-ROM DMA streams for file reads: a stream
covers the rest of the file and stays open, every read of another file aborts it
with an untimed wait for the drive, and the BIOS font is locked while it is open.
The runner reads several files from two threads, so reads use plain multi-sector
DMA commands instead, and failed reads are retried (CD-Rs). `kos-abort-to-menu`
makes a crash return to the BIOS menu when the exit path asks for it (KallistiOS
otherwise returns into the BIOS boot code: black screen, lid ignored).
KallistiOS is pinned to one commit in
`toolchain/build-toolchain.sh`.

## CD-R layouts (`.cdi`, DiscJuggler 3.5; same as cdi4dc / BootDreams)

Both are two-session discs with Mode 2 Form 1 data tracks and a scrambled
1ST_READ.BIN (the BIOS unscrambles it when booting a CD). The BIOS boots from the
last session: IP.BIN in its first 16 sectors, the ISO9660 volume descriptor at +16.

```
Audio/Data  session 1: audio track, 302 sectors (silence)
            session 2: data track at LBA 11702: IP.BIN + whole ISO volume (built for 11702)
Data/Data   session 1: data track at LBA 0: IP.BIN + whole ISO volume (built for LBA 0)
            session 2: boot header track at LBA (track 1 length + 11400), 300 sectors:
                       copies of ISO sectors 0-17 (IP.BIN, PVD, terminator); the PVD's
                       root directory points back into session 1
```

11400 = lead-out (6750) + next lead-in (4500) + pregap (150). The volume is laid
out for one start LBA, so an image can't be converted from one layout to the
other: it has to be built for it.

## Runner (runner/src/dreamcast)

- **main.c** – boot, loading screen (BIOS font glyphs copied to RAM at boot: the
  ROM can't be read while the GD-ROM uses the G1 bus), a monitor thread (lid open
  returns to the menu at any time; a stall of 20 s writes the stuck stage on
  screen; it also draws `runner/assets/dreamcast/vmu_lcd.png` on every VMU screen,
  at once on plug-in and every 5 s), controller→keyboard mapping,
  50/60 Hz video mode (PAL consoles start at 50 Hz and offer 60 Hz at boot; VGA is
  60 Hz), vblank-locked frame pacing (`refresh / room_speed` vblanks per frame:
  2 at 60 Hz, 1-2-2 at 50 Hz, remainder carried over), stats.
- **dc_renderer.c** – implements Butterscotch's `RendererVtable` on the PVR:
  everything goes to the translucent list with auto-sort disabled so polygons
  composite in GameMaker draw order; vertices go straight to the TA with
  `pvr_prim`. Texture pages are loaded on first use (one sector-aligned read,
  LZ4 block decode into RAM, 32-bit stores into VRAM) and evicted LRU, never
  evicting pages used by the current or previous frame. At each room change,
  main.c passes the sprites (first 16 frames) and backgrounds used by the room's
  instances, objects and tiles to `DcRenderer_prefetch`, which loads their pages
  in disc order, reading pages less than 48 KB apart in one read (up to
  256 KB), within 3/4 of the texture pool; a "Loading..." note is drawn on the
  displayed framebuffer if it takes over 120 ms.
- **dc_file_system.c** – GameMaker files live in RAM; any change is packed
  (deflate) into one VMU file and written by a background thread. The save icon
  comes from `runner/assets/dreamcast/save_icon.png` (32x32, black background);
  `runner/tools/gen_vmu_art.py` regenerates `vmu_art.h` from both images.
- **audio/dreamcast/dc_audio_system.c** – sound effects via the KOS sfx
  manager (AICA ADPCM, per-channel volume/pitch updates; about 300 KB of
  dialogue/menu/battle sounds are loaded at boot and never evicted). Music:
  an I/O thread reads each stream ahead into a 128 KB ring (~3 s at 44.1 kHz
  stereo ADPCM) in 32 KB reads; a feeder thread runs `snd_stream_poll` from the
  ring and never touches the disc, so a slow read can't make the AICA buffer
  loop. If the ring runs dry the callback outputs silence. Seeks and stops
  don't wait for the disc (a stopped stream with a read in flight is freed by
  the I/O thread).
- **bytecode_cache.c** – after `VM_create` patches the bytecode, every script
  is deflated separately and the blob is freed; `VM_executeCode` acquires a
  decompressed, pinned copy (LRU, 1 MB).

## Builder (builder/src)

- **datawin.c** – minimal chunk reader; writes the stripped DATA.WIN.
- **textures.c** – skyline packer, binary vs. soft alpha split (ARGB1555 vs
  ARGB4444), PVR twiddling, LZ4-HC 32 KB blocks.
- **audio.c** – WAV/OGG decode, polyphase resampler, AICA ADPCM encoder,
  stream keys so `audio_create_stream("music/x.ogg")` and `mus_x.ogg` match.
- **disc.c** – ISO 9660 writer with Mode-1 raw sectors (EDC/ECC) and the GDI
  track layout.
- **win_main.c** – the three-step wizard; **cli_main.c** – command line.

## CD-R padding (`--pad 700|650`)

The Dreamcast drive reads CD-Rs at constant angular velocity (about 2.3x faster
at the outer edge than at the hub). With padding, `files_for_cdr` in disc.c adds
`0DUMMY.DAT` (zeros; it sorts first, so it gets the lowest LBAs) sized so that the
last track ends 2250 sectors (last session's lead-out) + 8192 sectors (16 MB
margin) before the disc's capacity (LBA 359849 for 80 min, 332849 for 74 min).
AUDIO.BIN follows, then DATA.WIN, TEXTURES.BIN and 1ST_READ.BIN at the edge.
Applies to the .cdi and the burn kit; GD-ROM (.gdi) images are not padded.
