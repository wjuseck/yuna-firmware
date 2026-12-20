#!/usr/bin/env python3
"""Build Yuna's spoken-line files (LINE1.BIN, LINE2.BIN, LINE3.BIN) from a folder of numbered videos.

    build_pack.py LINES_DIR OUT_DIR [--idle IDLE.BIN] [--per-file 200] [--fit crop|pad] [--loudnorm]
    build_pack.py LINES_DIR --one OUT.BIN [--idle IDLE.BIN] ...          (one file, for make_pack.py)

LINES_DIR holds one video per line, named by its line number: 1.mp4, 2.mov, 17.mp4 ... Each line's sound comes
from its video, or from a sound file of the same number next to it (17.wav, 17.m4a ...), which wins if both exist.
Missing numbers are left as gaps in LINE1-3.BIN (not in a pack, which must be numbered 1, 2, 3 ... without gaps): the firmware skips them and every other line keeps its number, so the subtitles
in LINES.TXT stay right. If LINES_DIR has a LINES.TXT (one line of text per spoken line: "N<TAB>text"), it is copied
to OUT_DIR as the subtitles.

Lines 1-200 go in LINE1.BIN, 201-400 in LINE2.BIN, 401-600 in LINE3.BIN (--per-file changes the split; keep the
default so a missing file can't shift the numbering). The firmware plays up to 600 lines. A FAT32 file can't pass
4 GB, about 200 lines of 5-6 s each, so the tool stops if a file would.

Each line is played as: 7 silent frames glitching in from her resting face (--idle), the line at 30 fps with its
sound, then 7 silent frames glitching back out, after the sound has ended so the last word is never cut. Without
--idle the lines cut straight in and out.

File format (docs/CARD.md): records of frame + 1,600 samples of 48 kHz sound. Record 0 is the index: 'YLN1',
the number of lines, then the first record and number of records of each line (0, 0 for a gap).

Needs ffmpeg and numpy.
"""
import argparse
import os
import re
import shutil
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import yunaclip as yc  # noqa: E402

VIDEO_EXT = {".mp4", ".mov", ".m4v", ".mkv", ".webm", ".avi"}
SOUND_EXT = {".wav", ".m4a", ".mp3", ".aif", ".aiff", ".flac", ".ogg"}
MAX_LINES = 600
INDEX_MAX = (4096 - 8) // 8    # index entries that fit before a pack manifest (make_pack.py puts it at byte 4096)


def scan(d):
    vids, snds = {}, {}
    for fn in os.listdir(d):
        stem, ext = os.path.splitext(fn)
        if not re.fullmatch(r"\d+", stem):
            continue
        n = int(stem)
        if ext.lower() in VIDEO_EXT:
            vids[n] = os.path.join(d, fn)
        elif ext.lower() in SOUND_EXT:
            snds[n] = os.path.join(d, fn)
    if not vids:
        yc.die(f"no numbered videos (1.mp4, 2.mp4, ...) in {d}")
    if 0 in vids:
        yc.die("line numbers start at 1 (found 0.*)")
    return vids, snds


def one_line(video, sound, idle, fit, loudnorm):
    fr = yc.decode_video(video, 30, fit)
    au = yc.decode_audio(sound or video, loudnorm=loudnorm)
    if len(au) == 0:
        print(f"  note: {os.path.basename(video)} has no sound")
    fr, au = yc.fit_sound(fr, au)
    if idle is None:
        return fr, au
    gi, go = yc.glitch(idle, fr[0], seed=21), yc.glitch(fr[-1], idle, seed=22)
    silent = np.zeros(yc.GLITCH_FRAMES * yc.SPF, np.int16)
    return np.concatenate([gi, fr, go]), np.concatenate([silent, au, silent])


def build_file(path, numbers, vids, snds, idle, fit, loudnorm):
    """numbers: the line numbers this file covers, in order (gaps included). Returns (lines, records)."""
    if len(numbers) > INDEX_MAX:
        yc.die(f"at most {INDEX_MAX} lines per file")
    idx, rec = [], 1
    with open(path, "wb") as f:
        f.write(bytes(yc.REC_BYTES))                      # index record, written at the end
        for k, n in enumerate(numbers):
            if n not in vids:
                idx.append((0, 0))
                continue
            fr, au = one_line(vids[n], snds.get(n), idle, fit, loudnorm)
            if (rec + len(fr)) * yc.REC_BYTES > yc.FAT32_MAX:
                f.close()
                os.remove(path)
                yc.die(f"{os.path.basename(path)} would pass FAT32's 4 GB limit at line {n}: use --per-file with "
                       "a smaller number, or shorter lines")
            yc.write_records(f, fr, au)
            idx.append((rec, len(fr)))
            rec += len(fr)
            print(f"  line {n}: {len(fr)} frames ({len(fr) / 30:.1f} s)", flush=True)
        hdr = np.zeros(yc.REC_BYTES // 4, "<u4")
        hdr[0] = 0x314E4C59                                # 'YLN1'
        hdr[1] = len(idx)
        for i, (st, cnt) in enumerate(idx):
            hdr[2 + 2 * i], hdr[3 + 2 * i] = st, cnt
        f.seek(0)
        f.write(hdr.tobytes())
    return sum(1 for s, _ in idx if s), rec


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("lines_dir")
    p.add_argument("out_dir", nargs="?")
    p.add_argument("--one", metavar="OUT.BIN", help="write all the lines into one file (input for make_pack.py)")
    p.add_argument("--idle", help="IDLE.BIN, for the glitch in and out of each line")
    p.add_argument("--per-file", type=int, default=200)
    p.add_argument("--fit", choices=["crop", "pad"], default="crop")
    p.add_argument("--loudnorm", action="store_true", help="level every line to -16 LUFS")
    a = p.parse_args()
    if bool(a.out_dir) == bool(a.one):
        p.error("give either OUT_DIR or --one OUT.BIN")
    vids, snds = scan(a.lines_dir)
    idle = yc.read_first_frame(a.idle) if a.idle else None
    top = max(vids)
    if a.one:
        gaps = [n for n in range(1, top + 1) if n not in vids]
        if gaps:   # a pack numbers its lines by position, so a gap would shift every later line's subtitle
            yc.die(f"a pack can't have gaps; missing line(s) {', '.join(map(str, gaps[:10]))}")
        print(f"{a.one}: lines 1-{top}")
        n, rec = build_file(a.one, list(range(1, top + 1)), vids, snds, idle, a.fit, a.loudnorm)
        print(f"{a.one}: {n} lines, {rec * yc.REC_BYTES / 1e9:.2f} GB")
        return
    if top > MAX_LINES:
        yc.die(f"the firmware plays lines 1-{MAX_LINES}; found line {top}")
    if top > 3 * a.per_file:
        yc.die(f"{top} lines don't fit in LINE1-3.BIN at {a.per_file} per file")
    os.makedirs(a.out_dir, exist_ok=True)
    for part in range(3):
        lo, hi = part * a.per_file + 1, min(top, (part + 1) * a.per_file)
        if lo > top:
            break
        path = os.path.join(a.out_dir, f"LINE{part + 1}.BIN")
        print(f"LINE{part + 1}.BIN: lines {lo}-{hi}")
        n, rec = build_file(path, list(range(lo, hi + 1)), vids, snds, idle, a.fit, a.loudnorm)
        print(f"LINE{part + 1}.BIN: {n} lines, {rec * yc.REC_BYTES / 1e9:.2f} GB")
    txt = next((os.path.join(a.lines_dir, f) for f in os.listdir(a.lines_dir) if f.upper() == "LINES.TXT"), None)
    if txt:
        shutil.copyfile(txt, os.path.join(a.out_dir, "LINES.TXT"))
        print("LINES.TXT copied (subtitles)")
    print(f"Done. Copy the files in {a.out_dir} to the card's root, one at a time, onto a card with free space "
          "in one piece (a freshly formatted card is safest).")


if __name__ == "__main__":
    main()
