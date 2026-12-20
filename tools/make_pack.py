#!/usr/bin/env python3
"""Turn a LINEn.BIN-format file into a Yuna clip pack (.YPK) by adding the manifest (src/ypack.h).

    make_pack.py IN.BIN OUT.YPK --id SNARIEL_BAND --title "With Snariel" --version 1 \
                 [--when any|all --models SNARIEL[,DROME]] [--weight 30] [--subs LINES.TXT]

IN.BIN is made by build_pack.py LINES_DIR --one IN.BIN: record 0 = 'YLN1' index, then 232-sector records (frame + sound).
--when/--models: the pack only plays while those modules are on the band bus (any one / all of them).
--weight: % of her beats that come from this pack while it plays (1-100).
--subs: subtitles for the pack's lines, one line per spoken line, same format as LINES.TXT.
Copy OUT.YPK to the card's root, next to LINE1.BIN. File names must be 8.3 (e.g. SNARIEL1.YPK).
"""
import argparse, re, struct, sys

REC0 = 115200
MAN_OFF, TEXT_OFF, MAN_LEN = 4096, 8192, 232
REC_BYTES = 232 * 512
MODEL_RE = re.compile(r"[ -~]{1,8}")


def die(m):
    sys.exit("error: " + m)


def ascii_field(s, n, what):
    b = s.encode("ascii", "strict") if s else b""
    if len(b) > n or any(c < 0x20 or c > 0x7E for c in b):
        die(f"{what} must be printable ASCII, at most {n} characters")
    return b.ljust(n, b"\0")


def build(data, a):
    if len(data) < REC_BYTES or len(data) % REC_BYTES:
        die(f"input is {len(data)} bytes; expected a whole number of {REC_BYTES}-byte records")
    magic, cnt = struct.unpack_from("<II", data)
    if magic != 0x314E4C59:
        die("input has no YLN1 index in record 0 (is it a LINEn.BIN?)")
    if not 0 < cnt or 8 + 8 * cnt > MAN_OFF:
        die(f"index holds {cnt} lines; a pack can hold at most {(MAN_OFF - 8) // 8}")
    nrec = len(data) // REC_BYTES
    for k in range(cnt):
        st, n = struct.unpack_from("<II", data, 8 + 8 * k)
        if not st or not n or st + n > nrec:
            die(f"line {k + 1} points outside the file")
    if any(data[MAN_OFF:REC0]):
        die("record 0 is not empty after the index (already a pack?)")
    models = [m for m in (a.models or "").split(",") if m]
    cond = {"always": 0, "any": 1, "all": 2}[a.when]
    if cond and not models:
        die("--when any/all needs --models")
    if len(models) > 4 or any(not MODEL_RE.fullmatch(m) for m in models):
        die("--models: up to 4 names, each 1-8 printable characters (e.g. SNARIEL)")
    if not 1 <= a.weight <= 100:
        die("--weight must be 1-100")
    if not a.id:
        die("--id is required")
    text = b""
    if a.subs:
        text = open(a.subs, "rb").read()
        if len(text) > REC0 - TEXT_OFF:
            die(f"subtitles are {len(text)} bytes; at most {REC0 - TEXT_OFF}")
    m = bytearray(MAN_LEN)
    struct.pack_into("<IHH", m, 0, 0x314D5059, 1, MAN_LEN)
    m[8:20] = ascii_field(a.id, 12, "--id")
    struct.pack_into("<I", m, 20, a.version)
    m[24:32] = ascii_field("YUNA", 8, "product")
    m[32], m[33], m[34], m[35] = 1, cond, len(models), a.weight
    for i, name in enumerate(models):
        m[36 + 8 * i:44 + 8 * i] = ascii_field(name, 8, "model")
    m[68:92] = ascii_field(a.title, 24, "--title")
    struct.pack_into("<III", m, 92, 0, TEXT_OFF if text else 0, len(text))
    out = bytearray(data)
    out[MAN_OFF:MAN_OFF + MAN_LEN] = m
    if text:
        out[TEXT_OFF:TEXT_OFF + len(text)] = text
    return bytes(out), cnt


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("inp"); p.add_argument("out")
    p.add_argument("--id", required=True); p.add_argument("--title", default="")
    p.add_argument("--version", type=int, default=1)
    p.add_argument("--when", choices=["always", "any", "all"], default="always")
    p.add_argument("--models", default=""); p.add_argument("--weight", type=int, default=20)
    p.add_argument("--subs")
    a = p.parse_args()
    if not re.fullmatch(r"[A-Z0-9_]{1,8}\.YPK", a.out.rsplit("/", 1)[-1].upper()):
        die("output name must be 8.3 and end in .YPK, e.g. SNARIEL1.YPK")
    out, cnt = build(open(a.inp, "rb").read(), a)
    open(a.out, "wb").write(out)
    print(f"{a.out}: pack {a.id} v{a.version}, {cnt} lines, {a.when}{(' ' + a.models) if a.models else ''}, weight {a.weight}%")


if __name__ == "__main__":
    main()
