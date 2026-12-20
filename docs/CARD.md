# Yuna's microSD card

Everything Yuna shows and says comes from files in the root of her microSD card. The firmware finds them by name, so
you can replace any of them with your own (see "Make your own clips" in the README). Any file can be left out: she
skips what isn't there.

## The card

- **FAT32**, not exFAT. Cards up to 32 GB format as FAT32 on any computer; bigger cards need a FAT32 formatter.
- Files go in the **root**, with short **8.3 names** (`GLANCE.BIN`, not `my glance clip.bin`).
- Each file must be stored in **at most 96 pieces** (768 for `LINE1.BIN` to `LINE3.BIN`). A file copied onto a freshly
  formatted card, or a card with plenty of free space, is in one piece. If a file is refused at power-on with
  "file in > 96 pieces", reformat the card and copy the files again, one at a time.
- FAT32 can't hold a file over 4 GB, which is why the spoken lines are split over three files.
- The `._NAME` files a Mac leaves next to everything it copies are ignored, as are folders and other files.
- Over USB-C her card appears on your computer as a drive (USB drive mode, see the manual), so you can change files
  without taking the card out. Eject the drive to give the card back to her.

The serial console (115200 baud on her USB port) lists every clip she found at power-on, with its frame count and
whether it was refused and why. Press `h` for the list of console keys.

## Formats

| | |
|---|---|
| **Frame** | 240 x 240 pixels, RGB565, each pixel **high byte first**, rows top to bottom: 115,200 bytes |
| **Clip without sound** | frames back to back, nothing else (frame count = file size / 115,200) |
| **Record** (clips with sound) | a frame, then 1,600 samples of sound (48 kHz mono, signed 16-bit, little-endian, 3,200 bytes), then 384 zero bytes: 232 sectors, 118,784 bytes. Records play at 30 fps, so each one holds exactly one frame's worth of sound, and the sound is the clock |
| **Line index** | record 0 of `LINE1.BIN` to `LINE3.BIN` and of packs: little-endian u32s `'YLN1'` (0x314E4C59), the number of lines, then for each line its first record and its number of records (0, 0 = no line in that slot) |

The frame rate of a file is set by its name (below), not stored in the file.

## The files

### Her face at rest

| File | fps | Sound | Plays |
|---|---|---|---|
| `IDLE.BIN` | 30 | no | her resting face in CHAT and SHH, looped from frame 0 |
| `REEL.BIN` | 30 | yes | the resting face if there is no `IDLE.BIN` |

### Behaviour clips (CHAT and SHH)

All 23 fps, no sound. Each starts and ends with 7 frames that glitch in from and back out to frame 0 of `IDLE.BIN`,
so the cut from the idle loop is clean.

| File | Plays |
|---|---|
| `BOOT.BIN` | once at power-on (she leans in) |
| `NOTICE.BIN` | as one of her CHAT beats: an eye close-up instead of a spoken line, about as often as any one line |
| `GLANCE.BIN` | when a cable goes into one of her jacks while she is idle, at most once a minute (a cable into OUT in CHAT gets a spoken hello instead) |
| `STARTLE.BIN` | when the case is knocked while she is idle, at most every 30 s (never during a PERF dance) |
| `YAWN.BIN` | once, after 30 minutes without a touch |
| `DROWSY.BIN` | after 35 minutes without a touch. **Loops from frame 7**, after its glitch-in |
| `SLEEP.BIN` | after 40 minutes without a touch. **Loops from frame 7**, after its glitch-in |
| `WAKE.BIN` | when something wakes her from drowsy or asleep: a jack, a knob, a button, the lever or her voice |

### PERF (dancing)

| File | fps | Plays |
|---|---|---|
| `GLnn.BIN`, `GRnn.BIN`, `GFnn.BIN`, `GEnn.BIN` | 23 | dance segments, nn = 01 to 99, up to 32 in all |
| `SING.BIN` | 23 | one long dance loop, only if there are no segments |

The letter says what the segment shows: **L** and **R** her side, facing left or right; **F** a front shot; **E** a
front shot with eye contact. She picks a segment at random each time one ends. Side and front shots alternate, so
she only turns from left to right across a front shot; about one front in four is an eye-contact shot, never one of
the last two used, and no segment plays twice in a row. With CLOCK patched, the dance speed follows the tempo and each segment is steered to end on a
beat, where the next one starts; each GATE flashes the screen magenta.

### Spoken lines

| File | fps | Sound | Holds |
|---|---|---|---|
| `LINE1.BIN` | 30 | yes | lines 1 to 200 |
| `LINE2.BIN` | 30 | yes | lines 201 to 400 |
| `LINE3.BIN` | 30 | yes | lines 401 to 600 |
| `LINES.TXT` | | | the subtitles (screen mode 2) |

In CHAT she says a random line every 31 to 60 seconds (never one of the last 25); with CLOCK patched she waits for
the next clock pulse after that. Each line has 7 silent glitch-in frames, the line, then 7 silent glitch-out frames after its sound
has ended. A line's number is fixed by its file and slot, so a missing or damaged file leaves a gap rather than
shifting the later lines and their subtitles.

`LINES.TXT` has one spoken line per text line: `N<TAB>text` (or `N:text`) gives the line's number, a line without a
number takes the next one, and lines starting with `#` are comments. Curly quotes, dashes and ellipses become plain
ASCII; other characters outside ASCII are dropped.

### Line packs

`*.YPK` (up to 8): extra spoken lines in the same format as `LINE1.BIN`, with a manifest in record 0 (`src/ypack.h`)
that says when the pack plays (always, or only while given band mates are on the band bus), what share of her beats
it takes, and optionally its subtitles. Make one with `tools/build_pack.py --one` and then `tools/make_pack.py`.

### Firmware update

`YUNA.UPD`: a signed firmware update. At power-on she installs it if it is signed by Living Music Machines and newer
than what she runs, then keeps it on the card (an older or equal one is ignored). See the manual.

## Making your own

`tools/make_clip.py` turns any video into a face clip, and `tools/build_pack.py` turns a folder of numbered videos
into spoken-line files. Both need Python 3 with numpy, and ffmpeg. They read the frame rate and sound from the file
name you give, add the glitch transitions from `IDLE.BIN` (`--idle`), and can turn a clip back into an mp4 to check it
(`make_clip.py --preview`). Run either with `--help` for the details.

The clips and recorded lines on Yuna's own card are not under the firmware's MIT license. Clips you make are yours.
