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

stderr reports the video timing the core announces (59.94 Hz NTSC / 50 Hz PAL).
