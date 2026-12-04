# SPDX-License-Identifier: GPL-3.0-or-later
"""Objective check for spike B (ARCHITECTURE §4.5).

make <dir>:     writes twotone.wav (44.1 kHz float, 1 kHz + 17 kHz at -9 dBFS each, 30 s)
analyse <dir>:  for every twotone_*.wav, measures how much energy is NOT at the expected tones
                (aliasing, imaging, phasiness), relative to the tones, in dB. Lower is cleaner.
"""
import re
import struct
import sys
from pathlib import Path

import numpy as np

RATE = 44100
TONES = (1000.0, 17000.0)


def write_float_wav(path: Path, samples: np.ndarray) -> None:
    data = samples.astype("<f4").tobytes()
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt "
    header += struct.pack("<IHHIIHH", 16, 3, 2, RATE, RATE * 8, 8, 32) + b"data" + struct.pack("<I", len(data))
    path.write_bytes(header + data)


def read_float_wav(path: Path) -> tuple[int, np.ndarray]:
    data = path.read_bytes()
    channels, rate = struct.unpack_from("<HI", data, 22)
    body = data.find(b"data") + 8
    return rate, np.frombuffer(data[body:], dtype="<f4").reshape(-1, channels)


def make(out: Path) -> None:
    t = np.arange(int(RATE * 30)) / RATE
    mono = sum(0.355 * np.sin(2 * np.pi * f * t) for f in TONES)
    write_float_wav(out / "twotone.wav", np.stack([mono, mono], axis=1))


def analyse(folder: Path) -> None:
    print(f"{'file':44} {'residual dB':>12}  (energy outside the expected tones, relative to them)")
    for path in sorted(folder.glob("twotone_*.wav")):
        rate, s = read_float_wav(path)
        m = re.search(r"_([0-9.]+)x_(.+)\.wav$", path.name)
        speed, method = float(m.group(1)), m.group(2)
        pitched = method.startswith("nightcore") or method == "original"
        expected = [f * speed if pitched else f for f in TONES]
        expected = [f for f in expected if f < rate / 2 - 500]  # above Nyquist must vanish
        x = s[:, 0].astype(np.float64)
        mid = x[len(x) // 4: len(x) // 4 + rate * 8]  # skip start/end transients
        spectrum = np.abs(np.fft.rfft(mid * np.blackman(len(mid)))) ** 2
        freqs = np.fft.rfftfreq(len(mid), 1 / rate)
        tone = np.zeros_like(spectrum, dtype=bool)
        for f in expected:
            tone |= np.abs(freqs - f) < 15.0
        band = freqs > 20.0
        residual = spectrum[band & ~tone].sum() / spectrum[tone].sum()
        print(f"{path.name:44} {10 * np.log10(residual):12.1f}")


if __name__ == "__main__":
    {"make": make, "analyse": analyse}[sys.argv[1]](Path(sys.argv[2]))
