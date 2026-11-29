"""DSP self-test with synthetic signals of known impairments.

Run:  python python/tests/test_dsp.py      (or pytest, if installed)
"""
import math
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pluto_health import dsp  # noqa: E402

FS = 2.5e6
N = 16384
AVG = 4


def make(f, amp_dbfs, img_dbc=None, dc_dbfs=None, noise_dbfs_hz=-130.0, seed=1, n=N * AVG):
    rng = np.random.default_rng(seed)
    k = np.arange(n)
    a = 10 ** (amp_dbfs / 20)
    x = a * np.exp(1j * 2 * np.pi * f / FS * k)
    if img_dbc is not None:
        x += a * 10 ** (-img_dbc / 20) * np.exp(-1j * (2 * np.pi * f / FS * k + 0.7))
    if dc_dbfs is not None:
        x += 10 ** (dc_dbfs / 20)
    sigma2 = 10 ** (noise_dbfs_hz / 10) * FS
    x += math.sqrt(sigma2 / 2) * (rng.normal(size=n) + 1j * rng.normal(size=n))
    return x


def test_tone_level_freq_image_dc_noise():
    f = 300e3 + 37.3          # deliberately off-bin
    x = make(f, -20.0, img_dbc=45.0, dc_dbfs=-60.0, noise_dbfs_hz=-130.0)
    spec = dsp.spectrum(x, FS, N, AVG)
    m = dsp.analyze_tone(spec, 300e3, 5e3)
    assert abs(m["tone_dbfs"] + 20.0) < 0.1, m["tone_dbfs"]
    assert abs(m["freq_hz"] - f) < 3.0, m["freq_hz"]
    assert abs(m["image_rej_db"] - 45.0) < 0.5, m["image_rej_db"]
    assert abs(m["dc_dbfs"] + 60.0) < 0.5, m["dc_dbfs"]
    assert abs(m["noise_dbfs_hz"] + 130.0) < 0.3, m["noise_dbfs_hz"]
    assert abs(m["local_noise_dbfs_hz"] + 130.0) < 0.5, m["local_noise_dbfs_hz"]
    snr_expected = -20.0 - (-130.0 + 10 * math.log10(0.8 * FS))
    assert abs(m["snr_db"] - snr_expected) < 0.3, (m["snr_db"], snr_expected)
    assert not m["inverted"]


def test_inverted_spectrum_detected():
    x = make(-300e3, -20.0)
    m = dsp.analyze_tone(dsp.spectrum(x, FS, N, AVG), 300e3, 5e3)
    assert m["inverted"]
    assert abs(m["freq_hz"] - 300e3) < 3.0


def test_noise_figure_formula():
    # tone at -95 dBm into a receiver with conv +65 dB and NF 5 dB
    conv, nf, pin = 65.0, 5.0, -95.0
    x = make(300e3, pin + conv, noise_dbfs_hz=dsp.KT_DBM_HZ + nf + conv)
    m = dsp.analyze_tone(dsp.spectrum(x, FS, N, AVG), 300e3, 5e3)
    nf_meas = pin - m["tone_dbfs"] + m["local_noise_dbfs_hz"] - dsp.KT_DBM_HZ
    assert abs(nf_meas - nf) < 0.5, nf_meas


def test_relative_level_and_floor():
    x = make(250e3, -10.0, noise_dbfs_hz=-140.0)
    k = np.arange(len(x))
    x += 10 ** (-50 / 20) * np.exp(1j * 2 * np.pi * (-500e3) / FS * k)   # "LO leak" at -40 dBc
    m = dsp.analyze_tone(dsp.spectrum(x, FS, N, AVG), 250e3, 5e3, [-500e3])
    spec = dsp.spectrum(x, FS, N, AVG)
    rel, lim = dsp.relative_level_db(spec, -500e3, m["p_tone"], m["noise_bin"])
    assert abs(rel + 40.0) < 0.3 and not lim, rel
    rel2, lim2 = dsp.relative_level_db(spec, -750e3, m["p_tone"], m["noise_bin"])
    assert lim2 and rel2 < -80, rel2


def test_phase_continuity_detects_drop():
    n, k = 12289, 1229
    z = dsp.tone(200000, k, n, 0.5)
    pc = dsp.PhaseContinuity(k, n)
    pc.feed(z[:65536])
    pc.feed(z[65536 + 4096:131072])         # drop 4096 samples at the boundary
    pc.feed(z[131072:])
    assert pc.events == 1, pc.events
    pc2 = dsp.PhaseContinuity(k, n)
    for i in range(0, len(z), 65536):
        pc2.feed(z[i:i + 65536])
    assert pc2.events == 0


def test_periodic_tone_length():
    n = dsp.periodic_tone_length(250e3, 2.5e6)
    assert n % 10 == 0 and n >= 8192


if __name__ == "__main__":
    fns = [v for k, v in sorted(globals().items()) if k.startswith("test_")]
    for fn in fns:
        fn()
        print(f"ok  {fn.__name__}")
    print(f"{len(fns)} DSP tests passed")
