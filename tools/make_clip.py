#!/usr/bin/env python3
"""Turn a video into one of Yuna's face clips, ready to copy to the card's root (see docs/CARD.md).

    make_clip.py VIDEO OUT.BIN [--idle IDLE.BIN] [--fit crop|pad] [--start S] [--end S] [--loudnorm]
    make_clip.py --preview CLIP.BIN OUT.mp4        (also LINE1.BIN or a .YPK pack)

The output's file name says what the clip is, and sets its frame rate and whether it has sound, because the firmware
decides those by name:
    IDLE.BIN                      30 fps, no sound, loops         her resting face
    REEL.BIN                      30 fps, with sound              resting face if there is no IDLE.BIN
    SING.BIN                      23 fps, no sound                PERF, when there are no dance segments
    BOOT NOTICE GLANCE YAWN WAKE STARTLE .BIN   23 fps, one-shots (glitch in and out of IDLE)
    DROWSY.BIN SLEEP.BIN          23 fps, loops from frame 7 (after a 7-frame glitch-in from IDLE)
    GLnn GRnn GFnn GEnn .BIN      23 fps, PERF dance segments (nn = 01-99): L/R = facing left/right,
                                  F = front, E = front with eye contact
Spoken lines (LINE1-3.BIN) and line packs are made with build_pack.py.

--idle IDLE.BIN  adds the 7-frame glitch transitions from and back to her resting face that the one-shots and loops
                 use, so the cut from the idle loop is clean. Without it, DROWSY/SLEEP get 7 held first frames
                 instead (the firmware always loops them from frame 7).
--fit            crop (default) fills the square screen and cuts the long side; pad keeps the whole picture.
--start/--end    use only part of the video (seconds, or hh:mm:ss.xx).
--loudnorm       level the sound to -16 LUFS (REEL.BIN only), close to the lines on Yuna's card.
--preview        turn a clip back into an mp4, to check it before copying it to the card.

Needs ffmpeg and numpy.
"""
import argparse
import os
import re
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import yunaclip as yc  # noqa: E402

ONE_SHOTS = {"BOOT", "NOTICE", "GLANCE", "YAWN", "WAKE", "STARTLE"}
LOOPS = {"DROWSY", "SLEEP"}
GROOVE = re.compile(r"^G[LRFE]\d\d$")


def kind_of(name):
    """(fps, has_sound, role) for a card file name, or exit with a message."""
    stem, ext = os.path.splitext(os.path.basename(name).upper())
    if ext != ".BIN":
        yc.die(f"{name}: the output must be a .BIN file named for its role (see --help)")
    if stem == "IDLE":
        return 30, False, "loop"
    if stem == "REEL":
        return 30, True, "loop"
    if stem == "SING":
        return 23, False, "loop"
    if stem in ONE_SHOTS:
        return 23, False, "oneshot"
    if stem in LOOPS:
        return 23, False, "loop7"
    if GROOVE.match(stem):
        return 23, False, "groove"
    if re.match(r"^LINE\d$", stem):
        yc.die("spoken lines are made with build_pack.py, not make_clip.py")
    yc.die(f"{name}: the firmware doesn't know a clip by that name. Use one of IDLE, REEL, SING, "
           "BOOT, NOTICE, GLANCE, YAWN, WAKE, STARTLE, DROWSY, SLEEP, or GLnn/GRnn/GFnn/GEnn (e.g. GF07.BIN)")


def make(a):
    fps, sound, role = kind_of(a.out)
    fr = yc.decode_video(a.video, fps, a.fit, a.start, a.end)
    idle = yc.read_first_frame(a.idle) if a.idle else None
    if role == "oneshot" and idle is not None:
        fr = np.concatenate([yc.glitch(idle, fr[0], seed=11), fr, yc.glitch(fr[-1], idle, seed=12)])
    elif role == "loop7":
        lead = yc.glitch(idle, fr[0], seed=13) if idle is not None else np.repeat(fr[:1], yc.GLITCH_FRAMES, 0)
        if idle is None:
            print("note: no --idle given, so the first frame is held for 7 frames (the loop starts at frame 7)")
        fr = np.concatenate([lead, fr])
    if sound:
        au = yc.decode_audio(a.video, a.start, a.end, a.loudnorm)
        fr, au = yc.fit_sound(fr, au)
        with open(a.out, "wb") as f:
            yc.write_records(f, fr, au)
        size = len(fr) * yc.REC_BYTES
    else:
        size = yc.write_frames(a.out, fr)
    if size > yc.FAT32_MAX:
        os.remove(a.out)
        yc.die(f"the clip would be {size / 1e9:.1f} GB, over FAT32's 4 GB file limit: use a shorter video")
    secs = len(fr) / fps
    print(f"{a.out}: {len(fr)} frames at {fps} fps ({secs:.1f} s){' with sound' if sound else ''}, "
          f"{size / 1e6:.1f} MB. Copy it to the card's root.")


def preview(a):
    yc.need_ffmpeg()
    stem, ext = os.path.splitext(os.path.basename(a.preview[0]).upper())
    if ext == ".YPK" or re.match(r"^LINE\d$", stem):
        fps, sound = 30, True        # spoken lines: records with sound (record 0, the index, shows as a dark frame)
    else:
        fps, sound, _ = kind_of(a.preview[0])
    rec = yc.REC_BYTES if sound else yc.FRAME_BYTES
    size = os.path.getsize(a.preview[0])
    n = size // rec
    if not n:
        yc.die(f"{a.preview[0]} holds no whole frame")
    out = a.preview[1]
    tmp_v, tmp_a = out + ".video.tmp", out + ".audio.tmp"
    with open(a.preview[0], "rb") as f, open(tmp_v, "wb") as fv, open(tmp_a, "wb") as fa:
        for _ in range(n):
            r = f.read(rec)
            fv.write(yc.from565(np.frombuffer(r[:yc.FRAME_BYTES], np.uint8).reshape(yc.N, yc.N, 2)).tobytes())
            if sound:
                fa.write(r[yc.FRAME_BYTES:yc.FRAME_BYTES + yc.SPF * 2])
    cmd = ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{yc.N}x{yc.N}",
           "-r", str(fps), "-i", tmp_v]
    if sound:
        cmd += ["-f", "s16le", "-ar", str(yc.RATE), "-ac", "1", "-i", tmp_a, "-c:a", "aac"]
    cmd += ["-c:v", "libx264", "-pix_fmt", "yuv420p", "-preset", "veryfast", out]
    r = subprocess.run(cmd, capture_output=True)
    os.remove(tmp_v)
    os.remove(tmp_a)
    if r.returncode:
        yc.die(r.stderr.decode(errors="replace"))
    print(f"{out}: {n} frames at {fps} fps")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("video", nargs="?")
    p.add_argument("out", nargs="?")
    p.add_argument("--idle", help="IDLE.BIN, for glitch transitions from and to her resting face")
    p.add_argument("--fit", choices=["crop", "pad"], default="crop")
    p.add_argument("--start")
    p.add_argument("--end")
    p.add_argument("--loudnorm", action="store_true")
    p.add_argument("--preview", nargs=2, metavar=("CLIP.BIN", "OUT.mp4"))
    a = p.parse_args()
    if a.preview:
        return preview(a)
    if not a.video or not a.out:
        p.error("give a video and an output .BIN (or --preview CLIP.BIN OUT.mp4)")
    make(a)


if __name__ == "__main__":
    main()
