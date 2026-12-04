# SPDX-License-Identifier: GPL-3.0-or-later
"""How much does a polyphase true-peak detector under-read? (the Limiter's detector, §4.5)

For sines from 1 kHz to 20 kHz at 44.1 kHz, random phases, compares the detector's estimate
(max of |samples| and the interpolated points, Blackman-windowed sinc like Limiter.cpp) with
the true amplitude. Prints the worst under-read in dB per configuration.

Usage: python tools/spike_b/tpdetector.py
"""
import numpy as np

RATE = 44100


def coefficients(oversampling: int, taps: int) -> np.ndarray:
    half = taps / 2
    rows = []
    for p in range(1, oversampling):
        t = p / oversampling - (np.arange(taps) - (taps // 2 - 1))
        pt = np.pi * t
        sinc = np.where(t == 0, 1.0, np.sin(pt) / np.where(pt == 0, 1, pt))
        window = 0.42 + 0.5 * np.cos(pt / half) + 0.08 * np.cos(2 * pt / half)
        row = sinc * window * (np.abs(t) < half)
        rows.append(row / row.sum())
    return np.array(rows)


def burst(t: np.ndarray, hz: float, phase: float, centre: float, cycles: float) -> np.ndarray:
    """A short Hann-windowed tone burst: one dominant peak, like a transient in music."""
    span = cycles / hz
    w = np.where(np.abs(t - centre) < span / 2, 0.5 + 0.5 * np.cos(2 * np.pi * (t - centre) / span), 0.0)
    return w * np.sin(2 * np.pi * hz * (t - centre) + phase)


def worst_underread(oversampling: int, taps: int, top_hz: float) -> float:
    c = coefficients(oversampling, taps)
    rng = np.random.default_rng(1)
    n = 512
    t = np.arange(n) / RATE
    worst = 0.0
    for hz in np.linspace(1000, top_hz, 40):
        for _ in range(40):
            phase, centre = rng.uniform(0, 2 * np.pi), (n / 2 + rng.uniform(0, 1)) / RATE
            x = burst(t, hz, phase, centre, 6)
            # True peak = peak of the band-limited reconstruction of these samples (the burst sits
            # in silence, so the FFT's periodic extension is harmless).
            truth = np.abs(np.fft.irfft(np.fft.rfft(x), n=n * 64) * 64).max()
            frames = np.lib.stride_tricks.sliding_window_view(x, taps)
            estimate = max(np.abs(frames @ c.T).max(), np.abs(x).max())
            worst = min(worst, 20 * np.log10(estimate / truth))
    return -worst


print(f"{'detector':16} {'<= 16 kHz':>10} {'<= 18 kHz':>10} {'<= 20 kHz':>10}   (worst under-read, dB)")
for oversampling, taps in [(4, 12), (4, 32), (8, 12), (8, 24), (8, 32), (8, 48)]:
    cells = [worst_underread(oversampling, taps, top) for top in (16000, 18000, 20000)]
    print(f"{oversampling}x, {taps:2} taps   " + " ".join(f"{v:10.2f}" for v in cells))
