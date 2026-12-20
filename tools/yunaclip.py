"""Shared helpers for Yuna's card files: video in, 240x240 RGB565 frames out (and sound for the speaking clips).

The formats (see docs/CARD.md):
  frame   240 x 240 pixels, RGB565, each pixel high byte first, rows top to bottom: 115,200 bytes
  record  a frame + 1,600 samples of 48 kHz mono sound (signed 16-bit, little-endian) + 384 zero bytes = 232 sectors
          (118,784 bytes). Clips with sound are records at 30 fps, so 1,600 samples is exactly one frame's worth.

Needs ffmpeg on the PATH and numpy (pip install numpy).
"""
import shutil
import subprocess
import sys

import numpy as np

N = 240
FRAME_BYTES = N * N * 2                 # 115,200
SECTOR = 512
REC_SECTORS = 232
REC_BYTES = REC_SECTORS * SECTOR        # 118,784
SPF = 1600                              # samples per frame: 48,000 / 30
RATE = 48000
PAD = bytes(REC_BYTES - FRAME_BYTES - SPF * 2)
GLITCH_FRAMES = 7                       # the firmware loops DROWSY/SLEEP from frame 7, after their glitch-in
FAT32_MAX = 4 * 1024 ** 3 - 1


def die(msg):
    sys.exit("error: " + msg)


def need_ffmpeg():
    if not shutil.which("ffmpeg"):
        die("ffmpeg not found. Install it (macOS: brew install ffmpeg) and try again.")


def _vf(fps, fit):
    if fit == "pad":   # whole picture, black bars
        geo = f"scale={N}:{N}:force_original_aspect_ratio=decrease:flags=lanczos,pad={N}:{N}:(ow-iw)/2:(oh-ih)/2"
    else:              # fill the screen, crop the long side
        geo = f"crop='min(iw,ih)':'min(iw,ih)',scale={N}:{N}:flags=lanczos"
    return f"{geo},fps={fps}"


def _trim(start, end):
    a = []
    if start is not None:
        a += ["-ss", str(start)]
    if end is not None:
        a += ["-to", str(end)]
    return a


def decode_video(path, fps, fit="crop", start=None, end=None):
    """All frames of a video as an (n, 240, 240, 3) uint8 array, cropped (or padded) to square at `fps`."""
    need_ffmpeg()
    cmd = ["ffmpeg", "-v", "error", *_trim(start, end), "-i", path, "-an", "-vf", _vf(fps, fit),
           "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
    r = subprocess.run(cmd, capture_output=True)
    if r.returncode:
        die(f"ffmpeg could not read {path}:\n{r.stderr.decode(errors='replace').strip()}")
    fr = np.frombuffer(r.stdout, np.uint8)
    if fr.size == 0:
        die(f"no video frames in {path}")
    return fr.reshape(-1, N, N, 3)


def decode_audio(path, start=None, end=None, loudnorm=False):
    """The sound of a file (video or audio) as 48 kHz mono int16. Empty if it has no sound."""
    need_ffmpeg()
    af = ["-af", "loudnorm=I=-16:TP=-1.5:LRA=11"] if loudnorm else []
    cmd = ["ffmpeg", "-v", "error", *_trim(start, end), "-i", path, "-vn", *af, "-ac", "1", "-ar", str(RATE),
           "-f", "s16le", "-"]
    r = subprocess.run(cmd, capture_output=True)
    if r.returncode:
        err = r.stderr.decode(errors="replace")
        if "does not contain any stream" in err or "matches no streams" in err:
            return np.zeros(0, np.int16)
        die(f"ffmpeg could not read the sound of {path}:\n{err.strip()}")
    return np.frombuffer(r.stdout, "<i2")


def to565(rgb):
    """(..., 3) uint8 RGB -> (..., 2) uint8, RGB565 high byte first (the screen's wire order)."""
    r = (rgb[..., 0].astype(np.uint16) >> 3) << 11
    g = (rgb[..., 1].astype(np.uint16) >> 2) << 5
    b = rgb[..., 2].astype(np.uint16) >> 3
    v = r | g | b
    return np.stack([(v >> 8).astype(np.uint8), (v & 0xFF).astype(np.uint8)], -1)


def from565(b2):
    """(..., 2) uint8 high-byte-first RGB565 -> (..., 3) uint8 RGB."""
    v = (b2[..., 0].astype(np.uint16) << 8) | b2[..., 1]
    return np.stack([((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31], -1).astype(np.uint8)


def read_first_frame(path, has_sound=False):
    """Frame 0 of a card clip (e.g. IDLE.BIN) as RGB, for glitch transitions from and to her resting face."""
    with open(path, "rb") as f:
        raw = f.read(FRAME_BYTES)
    if len(raw) < FRAME_BYTES:
        die(f"{path} is shorter than one frame")
    return from565(np.frombuffer(raw, np.uint8).reshape(N, N, 2))


def glitch(a, b, n=GLITCH_FRAMES, seed=1):
    """n frames that tear from picture a into picture b: sideways-shifted row bands with a red/blue split, strongest
    in the middle, where the picture switches from a to b. Only the frames' own pixels are used (no flashes)."""
    rng = np.random.default_rng(seed)
    out = []
    for i in range(n):
        t = (i + 1) / (n + 1)
        amt = 1.0 - abs(2.0 * t - 1.0)                          # 0 -> 1 -> 0
        src = (a if t < 0.5 else b).copy()
        bands = 2 + int(amt * 10)
        for _ in range(bands):
            h = int(rng.integers(2, 4 + int(amt * 30)))
            y0 = int(rng.integers(0, N - h))
            dx = int(rng.integers(3, 4 + int(amt * 50))) * (1 if rng.random() < 0.5 else -1)
            band = np.roll(src[y0:y0 + h], dx, axis=1)
            if amt > 0.35 and rng.random() < 0.5:               # red from one side, blue from the other
                s = 1 + int(amt * 6)
                band = band.copy()
                band[..., 0] = np.roll(band[..., 0], s, axis=1)
                band[..., 2] = np.roll(band[..., 2], -s, axis=1)
            src[y0:y0 + h] = band
        out.append(src)
    return np.stack(out)


def write_frames(path, frames):
    """A clip without sound: frames back to back."""
    with open(path, "wb") as f:
        for fr in frames:
            f.write(to565(fr).tobytes())
    return len(frames) * FRAME_BYTES


def pad_audio(au, n_frames):
    need = n_frames * SPF
    if len(au) >= need:
        return au[:need]
    return np.concatenate([au, np.zeros(need - len(au), np.int16)])


def write_records(f, frames, au):
    """Append records (frame + its 1,600 samples + pad) to an open file. len(au) must be len(frames) * 1,600."""
    for i, fr in enumerate(frames):
        f.write(to565(fr).tobytes())
        f.write(au[i * SPF:(i + 1) * SPF].astype("<i2").tobytes())
        f.write(PAD)


def fit_sound(frames, au):
    """Make picture and sound the same length: hold the last frame while the sound finishes, pad silence after."""
    n = max(len(frames), (len(au) + SPF - 1) // SPF)
    if len(frames) < n:
        frames = np.concatenate([frames, np.repeat(frames[-1:], n - len(frames), 0)])
    return frames, pad_audio(au, n)
