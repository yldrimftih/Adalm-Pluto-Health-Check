"""Simulated Plutos, signal generator and spectrum analyser (``--sim``).

Lets you exercise every test and the whole GUI without hardware. Three units are
modelled: two healthy ones and one with a weak RX/TX, a gain dip at 2.4 GHz, a
PLL that does not lock at the top of the band and USB drops above 3.5 MSPS.
Mirrors cpp/src/sim.cpp.
"""
from __future__ import annotations

import math
import threading
import time

import numpy as np

from . import config
from .dsp import KT_DBM_HZ

UNITS = [
    dict(serial="SIM0001-GOOD", xo_ppm=2.1, gain_off=0.0, nf=4.5, rx_img=52.0, tx_dbm=1.0,
         tx_img=42.0, tx_lo=-42.0, dip=None, unlock_above=None, max_clean_rate=6.5e6,
         phy="ad9363a", lo=(325e6, 3.8e9), temp=41.0),
    dict(serial="SIM0002-GOOD", xo_ppm=-4.8, gain_off=-0.8, nf=5.0, rx_img=49.0, tx_dbm=0.2,
         tx_img=40.0, tx_lo=-39.0, dip=None, unlock_above=None, max_clean_rate=6.5e6,
         phy="ad9364", lo=(70e6, 6.0e9), temp=44.0),
    dict(serial="SIM0003-WEAK", xo_ppm=13.5, gain_off=-2.0, nf=11.5, rx_img=33.0, tx_dbm=-7.0,
         tx_img=27.0, tx_lo=-24.0, dip=(2.4e9, 250e6, 12.0), unlock_above=3.72e9,
         max_clean_rate=3.5e6, phy="ad9363a", lo=(325e6, 3.8e9), temp=58.0),
]

SIM_EXTRA_LOSS_DB = 0.2   # "true" path loss = bench table + this


def scan():
    return [{"uri": f"sim:{i}", "description": f"Simulated PlutoSDR {u['serial']}",
             "serial": u["serial"]} for i, u in enumerate(UNITS)]


class SimWorld:
    """Shared state: which cabling setup is in place and what the generator does."""

    def __init__(self, bench=None):
        self.bench = bench or config.load_bench()
        self.setup = "none"
        self.gen = {"freq": 1e9, "level": -130.0, "on": False}
        self.active_dut = None
        self.rng = np.random.default_rng(1234)
        self.lock = threading.RLock()

    def loss(self, path, f):
        return config.interp_loss(self.bench["losses_db"].get(path), f) + SIM_EXTRA_LOSS_DB


class SimPluto:
    is_sim = True

    def __init__(self, world: SimWorld, uri: str):
        self.world = world
        self.uri = uri
        self.index = int(uri.split(":")[1])
        self.p = UNITS[self.index]
        self.lock = threading.RLock()
        self.fs = 2.5e6
        self.bw = 2.0e6
        self._rx_lo = 1e9
        self._tx_lo = 1e9
        self.gain = 30.0
        self.gain_mode = "manual"
        self.atten = -89.75
        self.loopback = 0
        self.tx_iq = None
        self.tx_tone = None          # (freq, amplitude) of the dominant TX tone
        self.tx_pos = 0
        self.t_index = 0
        self.stream_block = None
        self._deadline = None
        self.rng = np.random.default_rng(100 + self.index)

    # ------------------------------------------------------------------ info
    def info(self):
        lo = self.p["lo"]
        return {"uri": self.uri, "serial": self.p["serial"],
                "hw_model": "Analog Devices PlutoSDR Rev.C (Z7010-AD9363A) [SIMULATED]",
                "hw_model_variant": "0", "fw_version": "v0.38-sim", "phy_model": self.p["phy"],
                "kernel": "sim", "libiio_backend": "sim", "lo_min_hz": lo[0], "lo_max_hz": lo[1],
                "xo_correction_hz": 40e6,
                "mode": "AD9364 (70 MHz-6 GHz)" if lo[1] > 3.9e9 else "AD9363 (325 MHz-3.8 GHz)"}

    def temperatures(self):
        rise = 4.0 if self.tx_iq is not None else 0.0
        return {"ad9361_c": self.p["temp"] + rise + float(self.rng.normal(0, 0.2)),
                "zynq_c": self.p["temp"] + 7 + rise + float(self.rng.normal(0, 0.2))}

    def lo_range(self):
        return self.p["lo"]

    def rx_gain_range(self):
        return (-3.0, 71.0)

    def close(self):
        self.tx_stop()

    # ------------------------------------------------------------------ settings
    def set_sample_rate(self, fs):
        self.fs = float(int(round(fs)))
        return self.fs

    def sample_rate(self):
        return self.fs

    def set_rf_bw(self, bw):
        self.bw = float(bw)

    def _check_lo(self, f):
        lo = self.p["lo"]
        if not (lo[0] <= f <= lo[1]):
            raise ValueError(f"LO {f / 1e6:.3f} MHz outside {lo[0] / 1e6:.0f}-{lo[1] / 1e6:.0f} MHz")
        return float(round(f / 2.0) * 2.0)

    def set_rx_lo(self, f):
        self._rx_lo = self._check_lo(f)
        return self._rx_lo

    def rx_lo(self):
        return self._rx_lo

    def set_tx_lo(self, f):
        self._tx_lo = self._check_lo(f)
        return self._tx_lo

    def tx_lo(self):
        return self._tx_lo

    def set_rx_gain(self, gain_db, mode="manual"):
        self.gain_mode = mode
        if mode == "manual":
            self.gain = float(min(max(round(gain_db), -3), 71))
        return self.gain

    def rx_gain(self):
        return self.gain

    def set_tx_atten(self, atten_db):
        self.atten = max(-89.75, min(0.0, round(atten_db * 4) / 4))
        return self.atten

    def pll_lock(self):
        ua = self.p["unlock_above"]
        rx = not (ua and self._rx_lo > ua)
        tx = not (ua and self._tx_lo > ua)
        return rx, tx

    def set_loopback(self, mode):
        self.loopback = int(mode)

    # ------------------------------------------------------------------ models
    def _conv(self, f):
        """dBFS minus dBm at the RX port, at the current gain."""
        c = self.gain - 10.0 + self.p["gain_off"] - 1.0 * f / 1e9 + 0.4 * math.sin(self.gain / 9.0)
        if self.p["dip"]:
            fc, w, depth = self.p["dip"]
            c -= depth * math.exp(-((f - fc) / w) ** 2)
        return c

    def _nf(self, f):
        return self.p["nf"] + 0.4 * f / 1e9 + max(0.0, 55.0 - self.gain) * 0.3

    def tx_components(self):
        """[(rf_freq_hz, dBm at TX port)] for the current TX state."""
        if self.tx_iq is None or self.tx_tone is None:
            return []
        e = self.p["xo_ppm"] * 1e-6
        ft, amp = self.tx_tone
        F = self._tx_lo
        base = (self.p["tx_dbm"] + 20 * math.log10(max(amp, 1e-9) / 0.5) + self.atten * 1.01
                - 1.2 * F / 1e9)
        if self.p["dip"]:
            fc, w, depth = self.p["dip"]
            base -= 0.5 * depth * math.exp(-((F - fc) / w) ** 2)
        comps = [((F + ft) * (1 + e), base),
                 ((F - ft) * (1 + e), base - self.p["tx_img"]),
                 (F * (1 + e), base + self.p["tx_lo"])]
        for h in (2, 3):
            comps.append((h * (F + ft) * (1 + e), base - 30.0 - 10.0 * (h - 2)))
        return comps

    def _synth(self, n, advance_extra=0):
        fs = self.fs
        k = np.arange(n) + self.t_index
        self.t_index += n + advance_extra
        if self.loopback == 1:
            if self.tx_iq is not None:
                idx = (self.tx_pos + np.arange(n)) % len(self.tx_iq)
                x = self.tx_iq[idx].copy()
                self.tx_pos = (self.tx_pos + n + advance_extra) % len(self.tx_iq)
            else:
                x = np.zeros(n, complex)
            x += (self.rng.normal(0, 1, n) + 1j * self.rng.normal(0, 1, n)) * 10 ** (-80 / 20) / math.sqrt(2)
        else:
            e = self.p["xo_ppm"] * 1e-6
            lo = self._rx_lo
            conv_lo = self._conv(lo)
            n_dbfs_hz = KT_DBM_HZ + self._nf(lo) + conv_lo
            sigma = math.sqrt(10 ** (n_dbfs_hz / 10) * fs + 10 ** (-145 / 10) * fs)
            x = (self.rng.normal(0, 1, n) + 1j * self.rng.normal(0, 1, n)) * sigma / math.sqrt(2)
            sources = []
            w = self.world
            if w.setup == "gen_rx" and w.gen["on"]:
                sources.append((w.gen["freq"], w.gen["level"] - w.loss("gen_to_rx", w.gen["freq"])))
            if w.setup == "tx_rx" and self.tx_iq is not None:
                for f, p in self.tx_components():
                    sources.append((f, p - w.loss("tx_to_rx", f)))
            for frf, pdbm in sources:
                fbb = frf / (1 + e) - lo
                if abs(fbb) > 0.45 * fs:
                    continue
                amp = 10 ** ((pdbm + self._conv(frf)) / 20)
                ph = 2 * np.pi * fbb / fs * k
                x += amp * np.exp(1j * (ph + 0.3))
                x += amp * 10 ** (-self.p["rx_img"] / 20) * np.exp(-1j * (ph + 1.1))
            x += 10 ** (-58 / 20)
        q = np.clip(np.round(x.real * 2048), -2048, 2047) + 1j * np.clip(np.round(x.imag * 2048), -2048, 2047)
        return (q / 2048.0).astype(np.complex64)

    # ------------------------------------------------------------------ data
    def rx_capture(self, n):
        with self.lock:
            return self._synth(int(n))

    def rx_stream_open(self, block, kernel_buffers=4):
        self.stream_block = int(block)
        self._deadline = None

    def rx_stream_read(self):
        with self.lock:
            n = self.stream_block or 16384
            drop = 0
            if self.fs > self.p["max_clean_rate"] and self.rng.random() < 0.3:
                drop = int(self.rng.integers(1000, 20000))
            now = time.perf_counter()
            if self._deadline is None:
                self._deadline = now
            self._deadline += (n + drop) / self.fs
            wait = self._deadline - time.perf_counter()
            if wait > 0:
                time.sleep(wait)
            return self._synth(n, drop)

    def rx_stream_close(self):
        self.stream_block = None

    def tx_start(self, iq):
        with self.lock:
            self.tx_iq = np.asarray(iq, dtype=np.complex128)
            spec = np.fft.fft(self.tx_iq)
            kk = int(np.argmax(np.abs(spec)))
            n = len(self.tx_iq)
            f = (kk if kk < n // 2 else kk - n) * self.fs / n
            self.tx_tone = (f, float(np.abs(spec[kk]) / n))
            self.tx_pos = 0
            self.world.active_dut = self

    def tx_stop(self):
        with self.lock:
            self.tx_iq = None
            self.tx_tone = None

    @property
    def tx_active(self):
        return self.tx_iq is not None


class SimGen:
    is_sim = True

    def __init__(self, world: SimWorld, cfg=None):
        self.world = world
        self.cfg = cfg or {}

    def connect(self):
        return self.idn()

    def idn(self):
        return "Rohde&Schwarz,SMBV100B,SIM-000000,5.00.000 (simulated)"

    def set_freq(self, hz):
        self.world.gen["freq"] = float(hz)

    def set_level(self, dbm):
        self.world.gen["level"] = float(dbm)

    def output(self, on):
        self.world.gen["on"] = bool(on)

    def close(self):
        self.output(False)


class SimSA:
    is_sim = True

    def __init__(self, world: SimWorld, cfg=None):
        self.world = world
        self.cfg = cfg or {}
        self.rng = np.random.default_rng(7)

    def connect(self):
        return self.idn()

    def idn(self):
        return "Simulated,SpectrumAnalyzer,SIM-1,1.0"

    def measure_peak(self, center, span, rbw, ref_level=None):
        w = self.world
        comps = []
        if w.setup == "tx_sa" and w.active_dut is not None:
            comps = [(f, p - w.loss("tx_to_sa", f)) for f, p in w.active_dut.tx_components()]
        if w.setup == "gen_sa" and w.gen["on"]:
            comps = [(w.gen["freq"], w.gen["level"] - 30.0 - SIM_EXTRA_LOSS_DB)]
        floor = -100.0 + 10 * math.log10(max(rbw, 1.0) / 1e3)
        best = (center, floor + float(self.rng.normal(0, 1.0)))
        for f, p in comps:
            if abs(f - center) <= span / 2 and p > best[1]:
                step = span / 1000.0
                best = (round(f / step) * step, p + float(self.rng.normal(0, 0.05)))
        return best

    def close(self):
        pass
