# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds a blind listening set from opus-stretch outputs (spike B, ARCHITECTURE §4.5).

Usage: python tools/spike_b/listen.py <opus-stretch out dir> <listening dir>
Expects excerpts tagged "vocal" and "electronic" (opus-stretch --tag), at 0.75x and 1.5x.

Per song and speed: the original, the Nightcore version, and the three pitch-preserving
candidates under letters A/B/C (shuffled per group). Every file is matched to the original's RMS,
then one gain per song keeps every peak at or below -1 dBFS, so neither loudness nor clipping can
decide the comparison. The answer key goes to KEY.txt.
"""
import random
import struct
import sys
from pathlib import Path

import numpy as np

CANDIDATES = ["rubberband-r3", "rubberband-r3-short", "signalsmith-default"]
SPEEDS = ["0.75", "1.50"]
CEILING = 10 ** (-1 / 20)


def read(path: Path) -> tuple[int, np.ndarray]:
    data = path.read_bytes()
    channels, rate = struct.unpack_from("<HI", data, 22)
    body = data.find(b"data") + 8
    return rate, np.frombuffer(data[body:], dtype="<f4").reshape(-1, channels).astype(np.float64)


def write(path: Path, rate: int, s: np.ndarray) -> None:
    data = s.astype("<f4").tobytes()
    ch = s.shape[1]
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt "
    header += struct.pack("<IHHIIHH", 16, 3, ch, rate, rate * ch * 4, ch * 4, 32) + b"data" + struct.pack("<I", len(data))
    path.write_bytes(header + data)


def rms(s: np.ndarray) -> float:
    return float(np.sqrt(np.mean(s ** 2)))


src, dst = Path(sys.argv[1]), Path(sys.argv[2])
dst.mkdir(parents=True, exist_ok=True)
rng = random.Random()  # fresh shuffle on every run; only KEY.txt knows the letters
key = []
for song in ["vocal", "electronic"]:
    rate, original = read(src / f"{song}_1.00x_original.wav")
    target = rms(original)
    group = {"original": original}
    for speed in SPEEDS:
        group[f"{speed}x_nightcore"] = read(src / f"{song}_{speed}x_nightcore-soxr-vr.wav")[1]
        for c in CANDIDATES:
            group[f"{speed}x_{c}"] = read(src / f"{song}_{speed}x_{c}.wav")[1]
    matched = {name: s * (target / rms(s)) for name, s in group.items()}
    gain = min(1.0, CEILING / max(np.abs(s).max() for s in matched.values()))
    key.append(f"{song}: common gain {20 * np.log10(gain):.1f} dB after loudness matching")
    write(dst / f"{song}_0_original.wav", rate, matched["original"] * gain)
    for speed in SPEEDS:
        write(dst / f"{song}_{speed}x_nightcore.wav", rate, matched[f"{speed}x_nightcore"] * gain)
        letters = CANDIDATES[:]
        rng.shuffle(letters)
        for letter, c in zip("ABC", letters):
            write(dst / f"{song}_{speed}x_{letter}.wav", rate, matched[f"{speed}x_{c}"] * gain)
            key.append(f"{song} {speed}x {letter} = {c}")
(dst / "KEY.txt").write_text("\n".join(key) + "\n", encoding="utf-8")
print(f"wrote {len(list(dst.glob('*.wav')))} files to {dst}")
