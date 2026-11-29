"""Measurement DSP. The C++ app (cpp/src/dsp.cpp) implements exactly the same maths.

Conventions
-----------
* IQ samples are complex, normalised so that |x| = 1 is digital full scale
  (Pluto RX: int16 / 2048, TX: int16 / 32768).
* ``Spectrum.p`` is the averaged power spectrum, fft-shifted (DC at index n/2),
  normalised by (sum(w))^2 so that a bin-centred tone of amplitude A reads A^2.
* Power of a spectral component = (sum of the +-LOBE_HALF bins around its peak
  minus the expected noise in those bins) / ENBW.
* Noise statistics use bins with |f| <= BAND_FRACTION * fs/2, excluding
  +-GUARD bins around the tone, its image, DC and any extra frequencies.
* SFDR uses the single strongest bin (minus noise) at least SPUR_GUARD_HZ away
  from the tone, image, DC and extra frequencies.
"""
from __future__ import annotations

import math

import numpy as np

BH4 = (0.35875, 0.48829, 0.14128, 0.01168)   # 4-term Blackman-Harris
LOBE_HALF = 6                                 # bins each side summed for a component
GUARD = LOBE_HALF + 2                         # bins each side excluded from noise
BAND_FRACTION = 0.8                           # fraction of fs used for noise/SNR
LOCAL_NOISE_HZ = 100e3                        # +-span around the tone for local noise
SPUR_GUARD_HZ = 10e3                          # spur search keeps this far from known components
KT_DBM_HZ = -173.98                           # thermal noise at 290 K
TINY = 1e-30

_window_cache: dict[int, np.ndarray] = {}


def blackman_harris(n: int) -> np.ndarray:
    w = _window_cache.get(n)
    if w is None:
        k = np.arange(n)
        a0, a1, a2, a3 = BH4
        w = (a0 - a1 * np.cos(2 * np.pi * k / n) + a2 * np.cos(4 * np.pi * k / n)
             - a3 * np.cos(6 * np.pi * k / n))
        _window_cache[n] = w
    return w


def db10(x: float) -> float:
    return 10.0 * math.log10(max(float(x), TINY))


class Spectrum:
    __slots__ = ("p", "fs", "n", "enbw")

    def __init__(self, p, fs, n, enbw):
        self.p = p
        self.fs = float(fs)
        self.n = int(n)
        self.enbw = float(enbw)

    def freqs(self) -> np.ndarray:
        return (np.arange(self.n) - self.n // 2) * self.fs / self.n

    def bin_of(self, f: float) -> int:
        k = int(round(f * self.n / self.fs)) + self.n // 2
        return min(max(k, 0), self.n - 1)

    def freq_of(self, k: float) -> float:
        return (k - self.n // 2) * self.fs / self.n

    def db(self) -> np.ndarray:
        return 10.0 * np.log10(np.maximum(self.p, TINY))


def spectrum(x, fs: float, nfft: int, navg: int | None = None) -> Spectrum:
    x = np.asarray(x)
    nseg = len(x) // nfft
    if navg:
        nseg = min(nseg, int(navg))
    if nseg < 1:
        raise ValueError(f"need at least {nfft} samples, got {len(x)}")
    w = blackman_harris(nfft)
    segs = x[: nseg * nfft].reshape(nseg, nfft) * w
    X = np.fft.fft(segs, axis=1)
    p = np.mean(X.real ** 2 + X.imag ** 2, axis=0) / (np.sum(w) ** 2)
    p = np.fft.fftshift(p)
    enbw = nfft * np.sum(w * w) / np.sum(w) ** 2
    return Spectrum(p, fs, nfft, enbw)


def tone(n: int, f: float, fs: float, amp: float = 0.5, phase: float = 0.0) -> np.ndarray:
    k = np.arange(n)
    return amp * np.exp(1j * (2 * np.pi * f / fs * k + phase))


def periodic_tone_length(f: float, fs: float, minimum: int = 8192, maximum: int = 65536) -> int:
    """Buffer length holding an integer number of tone periods (seamless cyclic TX)."""
    from fractions import Fraction
    fr = Fraction(int(round(f)), int(round(fs)))
    period = fr.denominator
    if period > maximum:
        return maximum
    return period * max(1, math.ceil(minimum / period))


# --------------------------------------------------------------------------- helpers
def _peak_near(spec: Spectrum, f: float, half_bins: int) -> int:
    k0 = spec.bin_of(f)
    lo = max(0, k0 - half_bins)
    hi = min(spec.n - 1, k0 + half_bins)
    return lo + int(np.argmax(spec.p[lo:hi + 1]))


def _lobe_sum(spec: Spectrum, k: int):
    lo = max(0, k - LOBE_HALF)
    hi = min(spec.n - 1, k + LOBE_HALF)
    return float(np.sum(spec.p[lo:hi + 1])), hi - lo + 1


def _interp_freq(spec: Spectrum, k: int) -> float:
    d = 0.0
    if 0 < k < spec.n - 1:
        a = db10(spec.p[k - 1])
        b = db10(spec.p[k])
        c = db10(spec.p[k + 1])
        den = a - 2 * b + c
        if den != 0:
            d = 0.5 * (a - c) / den
        d = min(max(d, -0.5), 0.5)
    return spec.freq_of(k + d)


def noise_mask(spec: Spectrum, exclude_freqs, guard_bins: int = GUARD) -> np.ndarray:
    f = spec.freqs()
    m = np.abs(f) <= BAND_FRACTION * spec.fs / 2
    for fx in exclude_freqs:
        k = spec.bin_of(fx)
        m[max(0, k - guard_bins):min(spec.n, k + guard_bins + 1)] = False
    return m


def component_power(spec: Spectrum, f: float, noise_bin: float, search_bins: int = 2):
    """(power, noise_limited, peak_bin) of the component nearest to f."""
    k = _peak_near(spec, f, search_bins)
    s, cnt = _lobe_sum(spec, k)
    pw = (s - cnt * noise_bin) / spec.enbw
    floor = 2.0 * noise_bin / spec.enbw
    if pw < floor:
        return floor, True, k
    return pw, False, k


def analyze_tone(spec: Spectrum, f_expected: float, search_hz: float, extra_freqs=()):
    """Measure the tone near f_expected plus image, DC, noise, SNR and SFDR."""
    binhz = spec.fs / spec.n
    half = max(2, int(math.ceil(search_hz / binhz)))
    k_pos = _peak_near(spec, f_expected, half)
    k_neg = _peak_near(spec, -f_expected, half)
    inverted = bool(spec.p[k_neg] > 4.0 * spec.p[k_pos])
    k = k_neg if inverted else k_pos
    f_meas = _interp_freq(spec, k)
    f_img = -f_meas
    extra = [float(x) for x in extra_freqs]
    mask = noise_mask(spec, [f_meas, f_img, 0.0] + extra)
    noise_bin = float(np.mean(spec.p[mask])) if mask.any() else TINY

    # local noise next to the tone (used for noise figure)
    freqs = spec.freqs()
    local = (np.abs(freqs - f_meas) <= LOCAL_NOISE_HZ) & mask
    local_bin = float(np.mean(spec.p[local])) if local.sum() >= 16 else noise_bin

    s, cnt = _lobe_sum(spec, k)
    p_tone = max((s - cnt * noise_bin) / spec.enbw, TINY)
    p_img, img_lim, _ = component_power(spec, f_img, noise_bin)
    p_dc, dc_lim, _ = component_power(spec, 0.0, noise_bin)

    # SFDR: strongest single bin at least SPUR_GUARD_HZ away from every known component
    # (keeps the tone's own skirt / close-in phase noise out of the spur search).
    spur_db, spur_f = None, None
    smask = noise_mask(spec, [f_meas, f_img, 0.0] + extra,
                       guard_bins=max(GUARD, int(math.ceil(SPUR_GUARD_HZ / binhz))))
    if smask.any():
        idx = np.flatnonzero(smask)
        ks = int(idx[np.argmax(spec.p[idx])])
        p_spur = max(spec.p[ks] - noise_bin, 2.0 * noise_bin / spec.enbw)
        spur_db = db10(p_tone / p_spur)
        spur_f = spec.freq_of(ks)

    to_density = spec.n / (spec.enbw * spec.fs)       # per-bin power -> power per Hz
    noise_band = noise_bin * spec.n / spec.enbw * BAND_FRACTION
    true_freq = -f_meas if inverted else f_meas
    return {
        "freq_hz": true_freq,
        "freq_err_hz": true_freq - f_expected,
        "inverted": inverted,
        "tone_dbfs": db10(p_tone),
        "p_tone": p_tone,
        "noise_bin": noise_bin,
        "noise_dbfs_hz": db10(noise_bin * to_density),
        "local_noise_dbfs_hz": db10(local_bin * to_density),
        "snr_db": db10(p_tone / max(noise_band, TINY)),
        "image_rej_db": db10(p_tone / p_img),
        "image_limited": img_lim,
        "dc_dbfs": db10(p_dc),
        "dc_dbc": db10(p_dc / p_tone),
        "sfdr_db": spur_db,
        "spur_freq_hz": spur_f,
    }


def relative_level_db(spec: Spectrum, f: float, p_ref: float, noise_bin: float, search_bins: int = 2):
    """Level of the component at f relative to p_ref in dB (negative = below), and noise-limited flag."""
    p, lim, _ = component_power(spec, f, noise_bin, search_bins)
    return db10(p / max(p_ref, TINY)), lim


def clip_fraction(x) -> float:
    a = np.maximum(np.abs(np.real(x)), np.abs(np.imag(x)))
    return float(np.mean(a >= 0.98))


class PhaseContinuity:
    """Counts sample drops in a stream carrying a single clean tone at frequency f."""

    def __init__(self, f: float, fs: float, thresh_rad: float = 0.3):
        self.step = 2 * np.pi * f / fs
        self.thresh = thresh_rad
        self.last = None
        self.events = 0
        self.bad = 0
        self.samples = 0

    def feed(self, z: np.ndarray):
        if len(z) == 0:
            return
        if self.last is not None:
            z2 = np.concatenate(([self.last], z))
        else:
            z2 = z
        d = np.angle(z2[1:] * np.conj(z2[:-1])) - self.step
        d = (d + np.pi) % (2 * np.pi) - np.pi
        bad = np.abs(d) > self.thresh
        if bad.any():
            prev = np.concatenate(([False], bad[:-1]))
            self.events += int(np.count_nonzero(bad & ~prev))
            self.bad += int(np.count_nonzero(bad))
        self.samples += len(d)
        self.last = z[-1]

    @property
    def bad_fraction(self) -> float:
        return self.bad / self.samples if self.samples else 0.0
