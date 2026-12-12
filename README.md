# UTDC — UNDERTALE for the Sega Dreamcast

A Dreamcast port of UNDERTALE built on a GameMaker runner re-implementation
([Butterscotch](https://github.com/ButterscotchRunner/Butterscotch)) running on
[KallistiOS](https://github.com/KallistiOS/KallistiOS).

**This repository contains no game files.** You build the disc image yourself
from your own installed copy of UNDERTALE (Steam/GOG, PC version 1.0x with
`data.win`) using the included wizard.

## Building the ROM

You need your own copy of UNDERTALE (the PC version: the folder that contains
`data.win` and the `.ogg` music files). In Steam: right-click UNDERTALE →
*Manage* → *Browse local files*. Downloads are on the
[Releases page](https://github.com/monkeman37/UTDC/releases).

### Windows

1. Download `UTDC-Wizard.exe`.
2. Run it and pick your UNDERTALE folder.
3. Pick where to save `UNDERTALE.gdi`.
4. Choose what you'll play on: an emulator or GDEMU (`.gdi`), or a burned CD-R
   (`.cdi`, Audio/Data or Data/Data).
5. Press *Build* (about a minute).

Prefer the command line? Use `utdc-builder-cli.exe "C:\...\Undertale" out\UNDERTALE.gdi`
(or `out\UNDERTALE.cdi` for a CD-R image, plus `--data-data` for the Data/Data layout).

If the wizard closes right away with a short security notice, Windows' **Smart App
Control** or SmartScreen blocked it because the exe is new and unsigned. See
*Windows blocks the builder* below.

### Linux

1. Download `utdc-builder-cli-linux` (a static build, runs on any x86-64 distro).
2. Run:

   ```sh
   chmod +x utdc-builder-cli-linux
   ./utdc-builder-cli-linux ~/path/to/Undertale out/UNDERTALE.gdi
   ```

If you only have the native Linux release of UNDERTALE (`assets/game.unx`
instead of `data.win`), use the Windows files instead; in Steam you can get
them with *Properties → Compatibility → Force Proton*.

### macOS

There is no prebuilt macOS builder yet; compile the small builder yourself
(needs Xcode command line tools and CMake, e.g. `brew install cmake ninja`):

1. Download the source and `1ST_READ.BIN` + `IP.BIN` from the release into one folder, e.g. `~/utdc-payload`.
2. Build and run:

   ```sh
   cmake -S builder -B build -G Ninja -DUTDC_PAYLOAD_DIR=$HOME/utdc-payload
   ninja -C build
   ./build/utdc-builder-cli ~/path/to/Undertale out/UNDERTALE.gdi
   ```

The macOS build has not been tested yet.

### Playing it

You get `UNDERTALE.gdi` plus `track01.bin`, `track02.raw` and `track03.bin`
(~450 MB); keep them together. Open the `.gdi` in **Flycast** or **Redream**,
or copy the folder to a **GDEMU / MODE** SD card for a real Dreamcast.

### Burning a CD-R

Choose a CD-R option in the wizard, or give the command-line builder an output
name ending in `.cdi`. It writes `UNDERTALE.cdi` (~460 MB), a self-booting image.
There are two layouts; both boot the same game:

- **Audio/Data** (default): a short silent audio session, then the game data.
  The classic self-boot layout.
- **Data/Data** (wizard: *Burned CD-R, Data/Data*; command line: `--data-data`):
  the game data is the first session and a small boot session follows, the layout
  BootDreams/cdi4dc call Data/Data. Some burners and drives handle it better.

```sh
utdc-builder-cli ~/Undertale out/UNDERTALE.cdi --data-data
```

**Faster loading (padding):** the Dreamcast drive spins at a constant speed, so
the outer edge of a disc reads faster than the inside. With *Faster loading: put
the game on the outer edge* (on by default in the wizard; command line:
`--pad 700` or `--pad 650` for the CD-R size), the builder fills the disc with a
zero-filled `0DUMMY.DAT` placed first, so the game data ends up near the edge.
It leaves 16 MB free at the very end, where cheap CD-Rs read least reliably. The
image grows to the size of the CD-R (it compresses to almost nothing), and
burning takes longer. If a padded disc gives read errors on your console, build
without padding.

```sh
utdc-builder-cli ~/Undertale out/UNDERTALE.cdi --data-data --pad 700
```

Burn the `.cdi` exactly as the builder wrote it. **Don't convert an Audio/Data
image to Data/Data (or back) with another tool**: the game data is laid out for
the position it has on the disc (LBA 11702 in an Audio/Data image, LBA 0 in a
Data/Data image), and a converted image can't boot. Build the layout you want
instead.

- **Windows:** burn it with DiscJuggler, or with ImgBurn after installing ImgBurn's
  Padus CDI plugin (*Write image file to disc*). Use a good-quality 700 MB CD-R
  at 4x–8x.
- **macOS / Linux (optional):** tick *Also make files for burning on a Mac or
  Linux PC* (command line: `--burn-kit`). This adds a `burn-kit` folder with
  the files and a `burn-cdr.sh` script. Copy it to the Mac/Linux PC, install
  cdrecord (`brew install cdrtools` on macOS, `sudo apt install wodim` on
  Debian/Ubuntu) and run `sh burn-cdr.sh`. For Audio/Data it contains `audio.raw`
  and `data.iso` and checks that the drive put the second session where `data.iso`
  expects it (LBA 11702) before writing the game data; for a drive that reports
  another position, rebuild with `--burn-kit --msinfo <LBA>`. For Data/Data it
  contains `data.iso` and `header.iso`, which work wherever the drive starts the
  second session.

The console must support CD-R discs (MIL-CD). Most Dreamcasts do; Sega removed
MIL-CD from the last hardware revision, made from about late 2000, and no disc
layout (Data/Data included) boots on those. CD-RW discs generally don't work.

### PAL consoles (50 Hz)

On a European (PAL) Dreamcast with a SCART/RGB, composite or S-video cable the
game starts in 50 Hz, which every PAL TV shows. A screen at boot offers 60 Hz:
press **A** (or wait 10 seconds) for 50 Hz, or **Y** for 60 Hz, then **A** within
10 seconds to keep 60 Hz (if the TV can't show it, it switches back to 50 Hz by
itself). The game runs at its normal speed in both: at 50 Hz each game frame
is shown for 1, 2, 2 TV frames in turn, so it still runs at 30 game frames per
second. With a VGA cable the picture is always 60 Hz. NTSC consoles (USA,
Japan) and PAL-M consoles (Brazil) use 60 Hz.

### Windows blocks the builder

Windows 11's Smart App Control and SmartScreen block unsigned programs they
haven't seen before. The builders aren't code-signed, so every new version starts
with no reputation. If you see *Windows protected your PC*, choose *More info →
Run anyway*. Smart App Control gives no such option. It shows a brief notice
and the program just closes. You can check whether it's on under Windows Security →
*App & browser control* → *Smart App Control*. Alternatives: build on Linux, or
in WSL with `utdc-builder-cli-linux`. If the builder really crashes, it writes
`utdc-crash.txt` next to the exe. Please attach that file to a bug report.

## Controls

Matches the official console versions by button position:

| Dreamcast | Action |
|---|---|
| D-pad / analog stick | Move |
| A | Confirm |
| B | Cancel / hold to run |
| Y | Menu |
| X | Cancel (alternate) |
| L trigger | Confirm (alternate, as on console) |
| R trigger | Menu (alternate) |
| Start | Confirm / skip |
| A+B+X+Y+Start | Return to the Dreamcast BIOS |

A Dreamcast keyboard also works, with the same keys as the PC version
(Z/X/C, Enter, arrows), and can be used to type where the PC version expects
typing.

On-screen prompts (title screen, instruction screen, the in-game menu tutorial)
show Dreamcast buttons instead of keyboard keys. This is done by swapping
those text strings at load time (`runner/src/dreamcast/dc_text_patches.c`);
no game scripts are modified.

Saves go to the first VMU found (two alternating save files, ~2 blocks each, shown as "UNDERTALE DC"; the newest valid one is loaded, so switching off mid-save can't lose your previous save).
Writes happen in the background, so saving never stalls the game.

## What the wizard does

1. Reads `data.win` and the `.ogg` music next to it.
2. Cuts every sprite out of GameMaker's 2048×2048 texture pages and repacks
   them into small power-of-two, pre-twiddled ARGB1555/ARGB4444 pages
   (LZ4-compressed, sector-aligned) that the PowerVR2 can stream in and out
   of its ~5 MB of free VRAM, keeping each sprite's animation frames together.
   Photographic, many-coloured frames (Omega Flowey) become hardware VQ
   textures → `TEXTURES.BIN`.
3. Converts audio to AICA ADPCM at the original 44.1 kHz: sound effects in mono (long ones at the highest rate that fits the AICA 65,534-sample limit, or streamed), music in stereo
   streams → `AUDIO.BIN`.
4. Writes `data.win` without its texture/audio chunks → `DATA.WIN`, and
   copies `credits.txt` (the True Pacifist special-thanks names) if present.
5. Lays out a GD-ROM image (IP.BIN boot sector + ISO 9660 in the
   high-density area) with the Dreamcast runner as `1ST_READ.BIN`.

## Status

Tested in Flycast (dynarec, HLE BIOS): scripted play from boot through the
intro, naming screen, Ruins and the first battle, plus automated sweeps
through all 336 rooms and all 113 battle groups (see
[docs/TESTING.md](docs/TESTING.md)):

- **30 fps** in normal play (each frame held for two 60 Hz vblanks, or 1-2-2 at 50 Hz); short dips remain on
  some battle starts and while a killed monster turns to dust
- room changes ~30 ms, ≥1 MB RAM free, music/sound at the PC version's 44.1 kHz, VMU saves
- story events that close or restart the game, window shakes and clock-based events work

PAL (50 Hz) consoles and both CD-R layouts (Audio/Data, Data/Data) are tested in
Flycast with a European PAL console configuration.

Known gaps (see [docs/STATUS.md](docs/STATUS.md)): drawing into GameMaker
user surfaces (only the static on one fake-crash screen), and testing on real
hardware (including burned CD-Rs) and Redream.

## Building everything from source

Only needed for development. Linux or WSL:

```sh
toolchain/build-toolchain.sh          # SH-4 GCC 15 + KallistiOS (+ UTDC patch), ~1.5 h once
scripts/build-runner.sh               # -> runner/build-dc/1ST_READ.BIN, IP.BIN
cmake -S builder -B builder/build-linux -G Ninja && ninja -C builder/build-linux
cmake -S builder -B builder/build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake \
      && ninja -C builder/build-win   # -> UTDC-Wizard.exe (runner embedded)
```

GitHub Actions does all of this on every push (`.github/workflows/build.yml`).

## Repository layout

```
builder/      PC-side ROM builder: data.win reader, texture/audio converters,
              GD-ROM writer, Win32 wizard, CLI
common/       on-disc formats shared by builder and runner
runner/       Butterscotch + Dreamcast platform (src/dreamcast, src/audio/dreamcast)
scripts/      build-runner.sh
tests/        scripted-input smoke tests (make_inputs.py, *.txt), headless Flycast harness (lrharness/)
toolchain/    KallistiOS toolchain build script + KOS patch
docs/         architecture, testing, status
```

## Testing

See [docs/TESTING.md](docs/TESTING.md): the builder can embed an input script
(`--test-inputs`) and an on-screen timing overlay (`--overlay`); the runner
logs fps, memory, texture-cache and room transitions over the serial port,
which Flycast prints to its console.

## License

AGPL-3.0-or-later (inherited from Butterscotch). See [THIRD_PARTY.md](THIRD_PARTY.md).
UNDERTALE is © Toby Fox. This project is not affiliated with or endorsed by
him, Sega, or the Butterscotch/Project Sunshine authors. Don't distribute
the generated disc images.
