# SPDX-License-Identifier: GPL-3.0-or-later
"""Peak / true peak / RMS / clipping statistics for the float WAVs opus-stretch writes.

The true peak is measured independently of the player's limiter: 8x oversampling by FFT
zero-padding (the limiter itself uses a 4x polyphase filter).

Usage: python tools/spike_b/wavstats.py <dir> [glob]"""
import struct
import sys
from pathlib import Path

import numpy as np


def read_float_wav(path: Path) -> tuple[int, np.ndarray]:
    data = path.read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE"
    channels, rate = struct.unpack_from("<HI", data, 22)
    body = data.find(b"data") + 8
    samples = np.frombuffer(data[body:], dtype="<f4")
    return rate, samples.reshape(-1, channels)


def db(x: float) -> float:
    return 20 * np.log10(max(x, 1e-12))


def true_peak(channel: np.ndarray, factor: int = 8) -> float:
    x = channel.astype(np.float64)
    spectrum = np.fft.rfft(x)
    up = np.fft.irfft(spectrum, n=len(x) * factor) * factor
    edge = 64 * factor  # the FFT treats the excerpt as periodic: ignore the wrap-around seam
    return float(np.abs(up[edge:-edge]).max())


print(f"{'file':56} {'peak dB':>8} {'TP dBTP':>8} {'rms dB':>7} {'>1.0 %':>8} {'99.99% dB':>10}")
for path in sorted(Path(sys.argv[1]).glob(sys.argv[2] if len(sys.argv) > 2 else "*.wav")):
    rate, s = read_float_wav(path)
    a = np.abs(s)
    over = 100.0 * np.count_nonzero(a > 1.0) / a.size
    tp = max(true_peak(s[:, c]) for c in range(s.shape[1]))
    print(f"{path.name:56} {db(a.max()):8.2f} {db(tp):8.2f} {db(np.sqrt(np.mean(s ** 2))):7.2f} {over:8.4f} "
          f"{db(np.quantile(a, 0.9999)):10.2f}")
