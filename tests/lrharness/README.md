# Headless Flycast harness

`lrharness.c` is a minimal libretro frontend for running a UTDC disc image in the
Flycast libretro core without a window: an EGL pbuffer with a desktop OpenGL core
context (Mesa's llvmpipe works), scripted pad presses, PPM screenshots and the
console's serial output (the runner's `dbglog`) on stdout.

## Build

1. Build the Flycast libretro core (`cmake -DLIBRETRO=ON ...`). For the serial log,
   make `SerialConsole` default to on in `shell/libretro/option.cpp`
   (`Option<bool> SerialConsole("", true);`); the libretro core otherwise has no
   option for it.
2. Build the harness against the libretro and EGL headers that come with Flycast:

```sh
gcc -O1 -o lrharness lrharness.c \
    -I$FLYCAST/core/deps/libretro-common/include \
    -I$FLYCAST/core/deps/SDL/src/video/khronos -ldl -lEGL
```

## Run

```sh
EGL_PLATFORM=surfaceless ./lrharness flycast_libretro.so UNDERTALE.cdi --frames 1500 \
    --opt flycast_hle_bios=enabled \
    --opt flycast_region=Europe --opt flycast_broadcast=PAL \
    --press 300:Y:6 --press 420:A:6 \
    --shot 1499:end.ppm > serial.log
python3 ppm2png.py end.ppm
```

- `--frames N`: emulated video frames (vblanks) to run.
- `--opt key=value`: Flycast core options (region, broadcast, cable type, ...).
- `--press F:BTN:LEN`: hold a Dreamcast button (A B X Y START UP DOWN LEFT RIGHT)
  from frame F for LEN frames.
- `--shot F:file.ppm`: save the picture of frame F.
- `--eject F`: open the disc tray at frame F.

## Behaving more like real hardware

Two test-only Flycast patches (not in Flycast itself) catch problems that its
HLE BIOS and memory emulation hide:

- **BIOS font lock** (`FC_STRICT_FONT=1`): in `core/reios/reios.cpp`, make
  FONTROM_LOCK return -1 while the GD-ROM HLE has a command in progress
  (`gd_hle_state.status` GDC_BUSY or GDC_CONTINUE), as the real BIOS does. This
  reproduces the 0.2.0 black-screen hang (text drawn with the ROM font while
  KallistiOS streams a file).
- **Drive seek time** (`FC_SLOW_DISC=1`): in `core/reios/gdrom_hle.cpp`
  (`GDROM_HLE_ReadDMA`), add 150 ms (30M SH-4 cycles) to every non-sequential DMA
  read; the HLE otherwise only models the transfer rate.
  `FC_SLOW_DISC=2` is closer to a CD-R in the Dreamcast's CAV drive: the radius
  is worked out from the LBA (25 mm at 0, 58 mm at 80 min), a sector takes
  1.1 ms x 58 / radius, a skip of up to 64 sectors forward is read through, and
  any other seek costs 80 ms plus 120 ms per 33 mm the laser moves (capped at
  1 s per command, the scheduler's limit). Use it to compare disc layouts,
  padding and prefetching between builds.
- **Command trace** (`FC_TRACE_GD=1`): print `GDCMD <code>` for every GD-ROM
  command and `GDABORT` for every abort to stdout, in order with the serial log
  (17 = DMA read, 28 = DMA stream).
- **Misaligned accesses** (`FC_ALIGNCHECK=1`): run the interpreter and wrap the
  16/32/64-bit read/write handlers in `core/hw/sh4/sh4_mem.cpp` to print the PC of
  every misaligned access (a real SH-4 raises an address error).

- **VMU screen** (`FC_LCD_DUMP=lcd.pgm`): in `core/hw/maple/maple_devs.cpp`
  (VMU `MFID_2_LCD` block write), write the decoded 48x32 image as a PGM
  (black = pixel on) and print `VMULCD write <n>`.

The harness reports one variable update after start-up, because the libretro
core only applies the expansion-slot options (VMU in A1) then; without it no VMU
is attached.

Set `FC_PCM=out.pcm` to record the core's audio (44.1 kHz stereo s16). 
`pcm_repeats.py` finds stretches where audio repeats exactly (a starved music
buffer looping) and `pcm_gaps.py` lists short dropouts inside loud passages.

stderr reports the video timing the core announces (59.94 Hz NTSC / 50 Hz PAL).
