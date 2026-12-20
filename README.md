# Yuna firmware

Firmware for **Yuna**, a 12HP Eurorack voice module with a face, by Living Music Machines.
Manual: https://livingmusicmachines.com/manuals/yuna

Runs on Yuna's STM32H743 board: bare ST HAL, TinyUSB and DaisySP, no RTOS.

## Build
Needs `arm-none-eabi-gcc` (Arm GNU Toolchain), `make`, `git` and Python 3.

```
./fetch_ext.sh      # third-party sources, pinned (see EXT_VERSIONS.txt)
make                # -> build/yuna_voice.bin
```

## Install your own build
Your own builds install over USB-C with `dfu-util`, the same way as the manual's "Updating without the card"
steps (hold BOOT on the back while powering on, or send `b` over the USB serial port):

```
dfu-util -a 0 -s 0x08000000:leave -D build/yuna_voice.bin
```

Updates from the microSD card or USB drive mode (`YUNA.UPD`) only install files signed by Living Music Machines.
That keeps official updates and anything passed between modules over the band bus trustworthy. USB-C is always open,
so nothing stops you running your own firmware, and you can always go back to an official release the same way.

## Layout
- `src/app.h` lists the application files and what they share:
  `main.c` (power-on and main loop), `controls.c` (knobs, CV, SHH, glide and vibrato editing), `player.c` (face clips
  on the screen), `director.c` (what her face does in CHAT, SHH and PERF), `lines.c` (the spoken lines and line packs),
  `screen.c` (screen modes, subtitles, labels, the scope), `card.c` (the microSD card, updates, USB drive mode) and
  `console.c` (the USB serial console).
- The rest of `src/` are self-contained parts with their own headers: `voice.cpp` the sung voice, `face.c` clips on the
  card, `psync.c` PERF clock sync, `yupd.c`/`update.c` signed updates with rollback, `msc.c` USB drive mode,
  `ybus.c`/`bus.c` the band bus, `ypack.c` line packs, `ytext.c` text on frames, `periph.c` and `lcd.c` the hardware.
- `tests/` host tests (`make -C tests`, after `make`): simulators for the clock sync, line numbering, settings, update and
  bus logic, plus fuzzers.
- `tools/make_clip.py` turns a video into a face clip, `tools/build_pack.py` builds the spoken-line files,
  `tools/make_pack.py` turns spoken lines into a line pack, `tools/yuna_sign.py` creates and checks signed update files.
- `docs/CARD.md` every file on the card: what it's for, its format and when she plays it.
- `CHANGELOG.md` what changed in each version.

## Make your own clips
Her face is a set of video clips on her microSD card, found by file name (`docs/CARD.md` lists them all). Replace any
of them with your own. You need Python 3 with numpy (`pip install numpy`) and ffmpeg (macOS: `brew install ffmpeg`).

```
python3 tools/make_clip.py idle.mp4 IDLE.BIN                    # her resting face (30 fps, loops)
python3 tools/make_clip.py wave.mov GLANCE.BIN --idle IDLE.BIN  # a one-shot, with glitch cuts in and out of IDLE
python3 tools/make_clip.py dance.mp4 GF07.BIN                    # an extra PERF dance segment (front shot)
python3 tools/make_clip.py --preview GLANCE.BIN check.mp4        # look at it before it goes on the card
```

Any video works: it is cropped to the square screen (or `--fit pad` to keep the whole picture), scaled to 240 x 240
and set to the frame rate the name calls for. Copy the `.BIN` to the root of her card, or onto her drive in USB drive
mode: she reads the card again when it goes back in, or when you eject the drive.

Spoken lines come from a folder of numbered videos, `1.mp4`, `2.mp4` ..., each with its sound, plus an optional
`LINES.TXT` of subtitles:

```
python3 tools/build_pack.py my_lines/ out/ --idle IDLE.BIN      # -> LINE1.BIN (lines 1-200), LINE2.BIN ...
python3 tools/build_pack.py my_lines/ --one MINE.BIN --idle IDLE.BIN
python3 tools/make_pack.py MINE.BIN MINE.YPK --id MYLINES --title "My lines" --version 1 --weight 30
```

The first replaces her own lines; the other two make a pack that adds yours alongside hers (here 30% of her beats).

To change what she does with the clips (when lines play, how the dance picks segments, how long until she yawns),
see `src/director.c`, `src/player.c` and `src/lines.c`, then build and install as above.

## License
MIT (see `LICENSE`). Third-party code and its licenses: `THIRD_PARTY_NOTICES.md`.
The video clips and recorded lines on Yuna's card are not part of this repository and are not under the MIT license.
