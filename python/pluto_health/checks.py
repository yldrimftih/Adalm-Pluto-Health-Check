"""The health-check test suite and its runner. Mirrors cpp/src/checks.cpp.

Tests are grouped by the cabling they need (``setup``). The runner executes the
groups in SETUP_ORDER and asks the operator to re-cable between groups.
"""
from __future__ import annotations

import datetime as _dt
import math
import re
import statistics
import threading
import time
import traceback
from dataclasses import dataclass
from typing import Callable

import numpy as np

from . import config, dsp
from .config import judge, worst

TX_ATTEN_MIN = -89.75
DLOOP_N = 12289          # prime length -> drops of 2^k samples always show as a phase jump
DLOOP_K = 1229           # tone = K/N * fs (integer number of periods per buffer)

SETUPS = {
    "none": {
        "title": "No RF cabling",
        "conducted": "Nothing needs to be connected. Leave the generator output OFF. "
                     "50-ohm terminations on TX/RX are ideal but optional.",
        "ota": "Nothing needs to be connected.",
    },
    "gen_rx": {
        "title": "Signal generator -> Pluto RX",
        "conducted": "Connect the SMBV100B RF output -> cable/attenuator (loss table 'gen_to_rx') "
                     "-> Pluto RX port. Leave Pluto TX terminated or open.",
        "ota": "Antenna on the generator output and on the Pluto RX port. Keep spacing and "
               "orientation identical for every unit you test (results are relative).",
    },
    "tx_rx": {
        "title": "Pluto TX -> attenuator -> Pluto RX (self loopback)",
        "conducted": "Connect Pluto TX -> at least 30 dB attenuator (loss table 'tx_to_rx') -> "
                     "Pluto RX of the SAME unit. Never connect TX straight to RX.",
        "ota": "Antennas on the Pluto TX and RX ports of the same unit, fixed geometry.",
    },
    "tx_sa": {
        "title": "Pluto TX -> spectrum analyzer",
        "conducted": "Connect Pluto TX -> cable (loss table 'tx_to_sa') -> spectrum analyzer RF input.",
        "ota": "Antenna on Pluto TX and on the spectrum analyzer input, fixed geometry.",
    },
}
SETUP_ORDER = ["none", "gen_rx", "tx_rx", "tx_sa"]


class Abort(Exception):
    pass


class Skip(Exception):
    pass


# --------------------------------------------------------------------------- results
class TestResult:
    def __init__(self, tdef, limits):
        self.id = tdef.id
        self.name = tdef.name
        self.setup = tdef.setup
        self.limits = limits
        self.status = None
        self.metrics = {}
        self.points = []
        self.messages = []
        self.headline = ""
        self.duration_s = 0.0
        self._forced = []

    def metric(self, name, value, unit="", limit_key=None, abs_value=False, judged=True):
        if isinstance(value, (np.floating, np.integer)):
            value = value.item()
        if isinstance(value, float) and math.isnan(value):
            value = None
        lim = self.limits.get(limit_key) if limit_key else None
        st = "info"
        if judged and lim is not None and value is not None:
            st = judge(lim, abs(value) if abs_value else value)
        self.metrics[name] = {"value": value, "unit": unit, "status": st,
                              "limit": limit_key or "", "limit_text": config.limit_text(lim)}
        return st

    def msg(self, text, level="info"):
        self.messages.append({"level": level, "text": text})
        if level in ("warn", "fail"):
            self._forced.append(level)

    def finalize(self):
        if self.status in ("skip", "error", "aborted"):
            return
        st = worst([m["status"] for m in self.metrics.values()] + self._forced)
        self.status = "pass" if st in ("info", "skip") else st

    def to_dict(self):
        return {"id": self.id, "name": self.name, "setup": self.setup, "status": self.status,
                "headline": self.headline, "duration_s": round(self.duration_s, 2),
                "metrics": self.metrics, "points": self.points, "messages": self.messages}


# --------------------------------------------------------------------------- context
class TestContext:
    def __init__(self, dev, gen, sa, bench, limits, session=None, log=print,
                 progress=None, on_spectrum=None, abort_event=None):
        self.dev = dev
        self.gen = gen
        self.sa = sa
        self.bench = bench
        self.limits = limits
        self.session = session if session is not None else {}
        self._log = log
        self._progress = progress
        self.on_spectrum = on_spectrum
        self.abort_event = abort_event or threading.Event()
        self.gen_on = False

    @property
    def ota(self):
        return self.bench.get("mode") == "ota"

    def log(self, text):
        if self._log:
            self._log(text)

    def progress(self, frac, text=""):
        if self._progress:
            self._progress(frac, text)

    def check_abort(self):
        if self.abort_event.is_set():
            raise Abort()

    def loss(self, path, f):
        return config.interp_loss(self.bench["losses_db"].get(path), f)

    def require_gen(self):
        if self.gen is None:
            raise Skip("signal generator not connected (Bench tab)")
        return self.gen

    def require_sa(self):
        if self.sa is None:
            raise Skip("spectrum analyzer not connected (Bench tab)")
        return self.sa

    def gen_set(self, freq, level_at_rx):
        """Tune the generator so level_at_rx dBm arrives at the Pluto RX port (safety-clamped)."""
        gen = self.require_gen()
        cap = float(self.bench["safety"]["max_rx_input_dbm"])
        if level_at_rx > cap:
            self.log(f"  safety: RX input request {level_at_rx:.1f} dBm clamped to {cap:.1f} dBm")
            level_at_rx = cap
        loss = self.loss("gen_to_rx", freq)
        lvl = level_at_rx + loss
        gmax = float(self.bench["signal_generator"].get("max_level_dbm", 10.0))
        if lvl > gmax:
            self.log(f"  generator level {lvl:.1f} dBm limited to {gmax:.1f} dBm")
            lvl = gmax
        gen.set_freq(freq)
        gen.set_level(lvl)
        return lvl - loss

    def gen_output(self, on):
        if self.gen is not None:
            self.gen.output(on)
            self.gen_on = on

    def measure(self, f_expected, f_rf=0.0, extra=(), search_hz=None, label=""):
        r = self.bench["radio"]
        n = int(r["fft_size"])
        navg = int(r["averages"])
        fs = self.dev.sample_rate()
        time.sleep(float(r["settle_s"]))
        self.check_abort()
        x = self.dev.rx_capture(n * navg)
        spec = dsp.spectrum(x, fs, n, navg)
        if search_hz is None:
            search_hz = max(4 * fs / n, 40e-6 * abs(f_rf))
        m = dsp.analyze_tone(spec, f_expected, search_hz, extra)
        m["clip_frac"] = dsp.clip_fraction(x)
        m["clipped"] = m["clip_frac"] > 1e-4
        m["spec"] = spec
        if self.on_spectrum:
            self.on_spectrum(spec, label)
        return m


@dataclass
class TestDef:
    id: str
    name: str
    setup: str
    needs: tuple
    fn: Callable
    description: str


# --------------------------------------------------------------------------- helpers
def _radio_defaults(ctx):
    r = ctx.bench["radio"]
    ctx.dev.set_sample_rate(r["sample_rate_hz"])
    ctx.dev.set_rf_bw(r["rf_bandwidth_hz"])


def _pick_freq(want, lo, hi):
    return min(max(want, lo), hi)


def _rx_conv_at(ctx, f, gain):
    rc = ctx.session.get("rx_conv")
    if not rc or not rc.get("table"):
        return None
    return config.interp_loss(rc["table"], f) + (gain - rc["gain_db"])


def _flatness(values):
    v = [x for x in values if x is not None]
    if len(v) < 2:
        return None
    med = statistics.median(v)
    return max(abs(x - med) for x in v)


def _fmt(v, nd=1):
    return "n/a" if v is None else f"{v:.{nd}f}"


def _pt_clean(m):
    """Measurement dict -> JSON friendly subset (drop the spectrum)."""
    return {k: v for k, v in m.items() if k not in ("spec", "p_tone", "noise_bin")}


# --------------------------------------------------------------------------- tests: no cabling
def t_info(ctx, res):
    info = ctx.dev.info()
    ctx.session["info"] = info
    res.metric("serial", info.get("serial"))
    res.metric("fw_version", info.get("fw_version"))
    res.metric("phy_model", info.get("phy_model"))
    res.metric("lo_min_mhz", info["lo_min_hz"] / 1e6, "MHz")
    res.metric("lo_max_mhz", info["lo_max_hz"] / 1e6, "MHz")
    res.metric("xo_correction_hz", info.get("xo_correction_hz"), "Hz")
    res.msg(f"{info.get('hw_model', '')} | {info.get('mode', '')}")
    res.headline = f"{info.get('serial', '?')}  fw {info.get('fw_version', '?')}  {info.get('mode', '')}"


def t_temperature(ctx, res):
    t = ctx.dev.temperatures()
    res.metric("temp_ad9361_c", t.get("ad9361_c"), "C", "temp_ad9361_c")
    res.metric("temp_zynq_c", t.get("zynq_c"), "C", "temp_zynq_c")
    if t.get("ad9361_c") is None and t.get("zynq_c") is None:
        res.msg("temperature sensors not readable", "warn")
    res.headline = f"AD9361 {_fmt(t.get('ad9361_c'))} C, Zynq {_fmt(t.get('zynq_c'))} C"


def t_pll(ctx, res):
    dev = ctx.dev
    lo_min, lo_max = dev.lo_range()
    npts = int(ctx.bench["pll"]["points"])
    freqs = [float(f) for f in np.linspace(lo_min, lo_max, npts)]
    dev.set_tx_atten(TX_ATTEN_MIN)
    unlocked, max_err, readable = 0, 0.0, True
    for i, f in enumerate(freqs):
        ctx.check_abort()
        ctx.progress(i / len(freqs), f"LO {f / 1e6:.1f} MHz")
        pt = {"freq_hz": f}
        try:
            rx_rb = dev.set_rx_lo(f)
            tx_rb = dev.set_tx_lo(f)
            time.sleep(0.003)
            rl, tl = dev.pll_lock()
            err = max(abs(rx_rb - f), abs(tx_rb - f))
            pt.update(rx_lock=rl, tx_lock=tl, readback_err_hz=err)
            if rl is None:
                readable = False
            bad = rl is False or tl is False or err > 1000
            max_err = max(max_err, err)
        except Exception as e:  # a failing LO write is an unlocked point
            pt["error"] = str(e)
            bad = True
        pt["status"] = "fail" if bad else "pass"
        unlocked += int(bad)
        res.points.append(pt)
    res.metric("pll_unlocked", unlocked, "", "pll_unlocked_count")
    res.metric("lo_readback_err_max_hz", max_err, "Hz", "lo_readback_err_hz")
    if not readable:
        res.msg("PLL lock registers not readable; judged on LO readback only", "warn")
    bad_f = [p["freq_hz"] / 1e6 for p in res.points if p["status"] == "fail"]
    if bad_f:
        res.msg("unlocked at: " + ", ".join(f"{f:.0f}" for f in bad_f[:12]) + " MHz", "fail")
    res.headline = f"{npts - unlocked}/{npts} LO points locked ({lo_min / 1e6:.0f}-{lo_max / 1e6:.0f} MHz)"


def t_digital_loopback(ctx, res):
    dev = ctx.dev
    _radio_defaults(ctx)
    fs = dev.sample_rate()
    n = int(ctx.bench["radio"]["fft_size"])
    f = DLOOP_K * fs / DLOOP_N
    dev.set_tx_atten(TX_ATTEN_MIN)
    try:
        dev.set_loopback(1)
    except Exception as e:
        raise RuntimeError(f"cannot enable AD9361 digital loopback (debug attr 'loopback'): {e}")
    try:
        dev.tx_start(dsp.tone(DLOOP_N, f, fs, 0.5))
        m = ctx.measure(f, 0.0, search_hz=4 * fs / n, label="digital loopback")
    finally:
        dev.tx_stop()
        dev.set_loopback(0)
    res.points.append(_pt_clean(m))
    res.metric("dloop_snr_db", m["snr_db"], "dB", "dloop_snr_db")
    res.metric("dloop_freq_err_hz", m["freq_err_hz"], "Hz", "dloop_freq_err_hz", abs_value=True)
    res.metric("dloop_level_dbfs", m["tone_dbfs"], "dBFS")
    res.metric("dloop_sfdr_db", m["sfdr_db"], "dB")
    res.headline = f"SNR {m['snr_db']:.1f} dB, level {m['tone_dbfs']:.1f} dBFS, SFDR {_fmt(m['sfdr_db'])} dB"


def t_stream(ctx, res):
    dev = ctx.dev
    cfg = ctx.bench["stream"]
    req, des = float(cfg["required_hz"]), float(cfg["desired_hz"])
    clean_rates = []
    dev.set_tx_atten(TX_ATTEN_MIN)
    try:
        dev.set_loopback(1)
    except Exception as e:
        raise RuntimeError(f"cannot enable AD9361 digital loopback: {e}")
    try:
        rates = [float(r) for r in cfg["rates_hz"]]
        for i, rate in enumerate(rates):
            ctx.check_abort()
            ctx.progress(i / len(rates), f"streaming {rate / 1e6:.1f} MSPS")
            fs = dev.set_sample_rate(rate)
            dev.set_rf_bw(min(0.8 * rate, 18e6))
            dev.tx_start(dsp.tone(DLOOP_N, DLOOP_K, DLOOP_N, 0.5))
            pc = dsp.PhaseContinuity(DLOOP_K, DLOOP_N)
            dev.rx_stream_open(int(cfg["block_samples"]))
            try:
                first = dev.rx_stream_read()
                level = dsp.db10(float(np.mean(np.abs(first) ** 2)))
                pc.last = first[-1]
                samples, blocks = 0, 0
                t0 = time.perf_counter()
                while time.perf_counter() - t0 < float(cfg["duration_s"]):
                    ctx.check_abort()
                    z = dev.rx_stream_read()
                    pc.feed(z)
                    samples += len(z)
                    blocks += 1
                elapsed = time.perf_counter() - t0
            finally:
                dev.rx_stream_close()
                dev.tx_stop()
            ratio = samples / (fs * elapsed) if elapsed > 0 else 0.0
            tone_ok = level > -30.0 and pc.bad_fraction < 0.01
            clean = tone_ok and pc.events == 0 and ratio >= 0.98
            if clean:
                clean_rates.append(rate)
            if rate <= req:
                st = "pass" if clean else "fail"
            elif rate <= des:
                st = "pass" if clean else "warn"
            else:
                st = "pass" if clean else "info"
            res.points.append({"rate_hz": rate, "actual_fs_hz": fs, "blocks": blocks, "samples": samples,
                               "elapsed_s": round(elapsed, 3), "throughput_ratio": round(ratio, 4),
                               "phase_jumps": pc.events, "bad_fraction": pc.bad_fraction,
                               "level_dbfs": level, "status": st})
            if not tone_ok:
                res.msg(f"{rate / 1e6:.1f} MSPS: loopback tone missing/unstable ({level:.1f} dBFS)",
                        "fail" if st == "fail" else "warn")
            elif not clean:
                txt = f"{rate / 1e6:.1f} MSPS: {pc.events} drop events, throughput {ratio * 100:.1f}%"
                res.msg(txt, st if st in ("warn", "fail") else "info")
    finally:
        try:
            dev.set_loopback(0)
        finally:
            _radio_defaults(ctx)
    best = max(clean_rates) / 1e6 if clean_rates else 0.0
    res.metric("stream_max_clean_msps", best, "MSPS")
    res.headline = f"drop-free up to {best:.1f} MSPS" if best else "drops at every tested rate"


# --------------------------------------------------------------------------- tests: generator -> RX
def t_rx_sweep(ctx, res):
    dev = ctx.dev
    gen = ctx.require_gen()
    cfg = ctx.bench["rx_sweep"]
    lo_min, lo_max = dev.lo_range()
    gmax = float(ctx.bench["signal_generator"]["max_freq_hz"])
    off = float(cfg["tone_offset_hz"])
    freqs = [float(f) for f in cfg["freqs_hz"] if lo_min <= f <= lo_max and f + off <= gmax]
    if not freqs:
        raise Skip("no sweep frequency inside both the Pluto LO range and the generator range")
    _radio_defaults(ctx)
    gain = dev.set_rx_gain(cfg["gain_db"])
    pin_req = float(cfg["level_at_rx_dbm"])
    ctx.gen_output(False)
    try:
        for i, F in enumerate(freqs):
            ctx.check_abort()
            ctx.progress(i / len(freqs), f"RX {F / 1e6:.0f} MHz")
            lo = dev.set_rx_lo(F)
            frf = F + off
            pin = ctx.gen_set(frf, pin_req)
            if not ctx.gen_on:
                ctx.gen_output(True)
            m = ctx.measure(frf - lo, frf, label=f"RX sweep {F / 1e6:.0f} MHz")
            pt = _pt_clean(m)
            pt.update(freq_hz=F, lo_hz=lo, rf_hz=frf, pin_dbm=pin, rx_gain_db=gain,
                      conv_db=m["tone_dbfs"] - pin, ppm=-m["freq_err_hz"] / frf * 1e6)
            pt["status"] = "fail" if m["snr_db"] < 10 or m["inverted"] else "pass"
            res.points.append(pt)
    finally:
        ctx.gen_output(False)

    pts = [p for p in res.points if p["status"] == "pass"]
    if not pts:
        res.msg("no tone received at any frequency - check generator output, cabling and loss table", "fail")
        res.headline = "no signal received"
        return
    if any(p["inverted"] for p in res.points):
        res.msg("spectrum inverted (I/Q swapped) at some frequencies", "fail")
    if any(p["clipped"] for p in res.points):
        res.msg("ADC clipping seen - lower level_at_rx_dbm or gain_db", "warn")
    missing = [p["freq_hz"] / 1e6 for p in res.points if p["status"] != "pass"]
    if missing:
        res.msg("no/weak tone at " + ", ".join(f"{f:.0f}" for f in missing) + " MHz", "fail")
    ppms = [p["ppm"] for p in pts]
    xo = statistics.median(ppms)
    res.metric("xo_ppm", xo, "ppm", "xo_ppm_abs", abs_value=True)
    res.metric("xo_ppm_spread", max(ppms) - min(ppms), "ppm", "xo_ppm_spread")
    res.metric("rx_snr_min_db", min(p["snr_db"] for p in pts), "dB", "rx_snr_db", judged=not ctx.ota)
    img = [p["image_rej_db"] for p in pts if not p["image_limited"]]
    res.metric("rx_image_rej_min_db", min(img) if img else None, "dB", "rx_image_rej_db")
    convs = [p["conv_db"] for p in pts]
    res.metric("rx_conv_median_db", statistics.median(convs), "dB")
    res.metric("rx_flatness_db", _flatness(convs), "dB", "rx_flatness_db", judged=not ctx.ota)
    res.metric("rx_dc_max_dbfs", max(p["dc_dbfs"] for p in pts), "dBFS")
    ctx.session["rx_conv"] = {"gain_db": gain, "table": [[p["rf_hz"], p["conv_db"]] for p in pts]}
    ctx.session["xo_ppm"] = xo
    res.headline = (f"XO {xo:+.2f} ppm, SNR >= {res.metrics['rx_snr_min_db']['value']:.1f} dB, "
                    f"image >= {_fmt(res.metrics['rx_image_rej_min_db']['value'])} dB, "
                    f"flatness {_fmt(res.metrics['rx_flatness_db']['value'])} dB")


def t_rx_gain_steps(ctx, res):
    dev = ctx.dev
    ctx.require_gen()
    cfg = ctx.bench["rx_gain_steps"]
    off = float(ctx.bench["rx_sweep"]["tone_offset_hz"])
    lo_min, lo_max = dev.lo_range()
    gmax_f = float(ctx.bench["signal_generator"]["max_freq_hz"]) - off
    F = _pick_freq(float(cfg["freq_hz"]), lo_min, min(lo_max, gmax_f))
    gmin, gmaxg = dev.rx_gain_range()
    gains = [g for g in cfg["gains_db"] if gmin <= g <= gmaxg]
    gref = cfg["reference_gain_db"] if cfg["reference_gain_db"] in gains else gains[len(gains) // 2]
    target = float(cfg["target_dbfs"])
    cap = float(ctx.bench["safety"]["max_rx_input_dbm"])
    _radio_defaults(ctx)
    lo = dev.set_rx_lo(F)
    frf = F + off
    try:
        dev.set_rx_gain(gref)
        pin_ref = ctx.gen_set(frf, min(-50.0, cap))
        ctx.gen_output(True)
        m = ctx.measure(frf - lo, frf, label=f"gain ref {gref} dB")
        conv_ref = m["tone_dbfs"] - pin_ref
        for i, g in enumerate(gains):
            ctx.check_abort()
            ctx.progress(i / len(gains), f"RX gain {g} dB")
            dev.set_rx_gain(g)
            pin = min(max(target - (conv_ref + g - gref), -110.0), cap)
            pin = ctx.gen_set(frf, pin)
            m = ctx.measure(frf - lo, frf, label=f"gain {g} dB")
            conv = m["tone_dbfs"] - pin
            err = (conv - conv_ref) - (g - gref)
            res.points.append({"gain_db": g, "pin_dbm": pin, "tone_dbfs": m["tone_dbfs"], "conv_db": conv,
                               "step_err_db": err, "snr_db": m["snr_db"], "clipped": m["clipped"],
                               "status": "warn" if m["clipped"] or m["snr_db"] < 20 else "pass"})
    finally:
        ctx.gen_output(False)
    good = [p for p in res.points if p["status"] == "pass"]
    if len(good) < len(res.points):
        res.msg("some gain points clipped or had low SNR (excluded from the error)", "warn")
    worst_err = max((abs(p["step_err_db"]) for p in good), default=None)
    res.metric("rx_gain_step_err_max_db", worst_err, "dB", "rx_gain_step_err_db")
    if len(good) >= 2:
        slope = float(np.polyfit([p["gain_db"] for p in good], [p["conv_db"] for p in good], 1)[0])
        res.metric("rx_gain_slope_db_per_db", slope, "dB/dB")
    res.metric("rx_gain_test_freq_mhz", F / 1e6, "MHz")
    res.headline = f"max gain error {_fmt(worst_err, 2)} dB over {gains[0]}..{gains[-1]} dB at {F / 1e6:.0f} MHz"


def t_rx_nf(ctx, res):
    if ctx.ota:
        raise Skip("noise figure needs a conducted setup")
    dev = ctx.dev
    ctx.require_gen()
    cfg = ctx.bench["rx_nf"]
    off = float(ctx.bench["rx_sweep"]["tone_offset_hz"])
    lo_min, lo_max = dev.lo_range()
    gmax = float(ctx.bench["signal_generator"]["max_freq_hz"])
    freqs = [float(f) for f in cfg["freqs_hz"] if lo_min <= f <= lo_max and f + off <= gmax]
    if not freqs:
        raise Skip("no NF frequency inside the Pluto/generator range")
    _radio_defaults(ctx)
    gain = dev.set_rx_gain(min(cfg["gain_db"], dev.rx_gain_range()[1]))
    try:
        for i, F in enumerate(freqs):
            ctx.check_abort()
            ctx.progress(i / len(freqs), f"NF {F / 1e6:.0f} MHz")
            lo = dev.set_rx_lo(F)
            frf = F + off
            pin = ctx.gen_set(frf, float(cfg["level_at_rx_dbm"]))
            if not ctx.gen_on:
                ctx.gen_output(True)
            m = ctx.measure(frf - lo, frf, label=f"NF {F / 1e6:.0f} MHz")
            nf = pin - m["tone_dbfs"] + m["local_noise_dbfs_hz"] - dsp.KT_DBM_HZ
            per_bin_snr = m["tone_dbfs"] - (m["local_noise_dbfs_hz"] + 10 * math.log10(m["spec"].fs / m["spec"].n))
            st = "pass"
            if m["clipped"]:
                st = "warn"
            if per_bin_snr < 15:
                st = "warn"
            res.points.append({"freq_hz": F, "pin_dbm": pin, "rx_gain_db": gain, "tone_dbfs": m["tone_dbfs"],
                               "noise_dbfs_hz": m["local_noise_dbfs_hz"], "nf_db": nf,
                               "per_bin_snr_db": per_bin_snr, "clipped": m["clipped"], "status": st})
    finally:
        ctx.gen_output(False)
    if any(p["status"] != "pass" for p in res.points):
        res.msg("tone too weak or clipped at some points - adjust rx_nf.level_at_rx_dbm", "warn")
    nfs = [p["nf_db"] for p in res.points]
    res.metric("rx_nf_max_db", max(nfs), "dB", "rx_nf_db")
    res.metric("rx_nf_median_db", statistics.median(nfs), "dB")
    res.headline = f"NF {min(nfs):.1f}..{max(nfs):.1f} dB at gain {gain:.0f} dB"


# --------------------------------------------------------------------------- tests: TX -> RX loopback
def _tx_loop_setup(ctx):
    dev = ctx.dev
    cfg = ctx.bench["tx_loopback"]
    _radio_defaults(ctx)
    fs = dev.sample_rate()
    atten = float(cfg["tx_atten_db"])
    if not ctx.ota:
        atten = min(atten, float(ctx.bench["safety"]["max_tx_atten_into_rx_db"]))
    ft = float(cfg["tone_offset_hz"])
    n = dsp.periodic_tone_length(ft, fs)
    return cfg, fs, atten, ft, dsp.tone(n, ft, fs, float(cfg["amplitude"]))


def _loop_measure(ctx, txlo, rxlo, ft, gain, label):
    """Measure the looped-back tone, auto-ranging the RX gain. Returns (m, gain)."""
    dev = ctx.dev
    fs = dev.sample_rate()
    n = int(ctx.bench["radio"]["fft_size"])
    gmin, gmax = dev.rx_gain_range()
    f_exp = txlo + ft - rxlo
    f_img = txlo - ft - rxlo
    f_lo = txlo - rxlo
    extra = [f_img, f_lo, -f_img, -f_lo]
    m = None
    for _ in range(5):
        m = ctx.measure(f_exp, 0.0, extra, search_hz=4 * fs / n + 500, label=label)
        if m["clipped"] and gain > gmin:
            gain = dev.set_rx_gain(max(gmin, gain - 10))
            continue
        if m["tone_dbfs"] < -50 and gain < gmax - 10:
            gain = dev.set_rx_gain(min(gmax, gain + 10))
            continue
        break
    return m, gain, f_img, f_lo


def t_tx_loopback(ctx, res):
    dev = ctx.dev
    cfg, fs, atten, ft, iq = _tx_loop_setup(ctx)
    lo_min, lo_max = dev.lo_range()
    d = float(cfg["rx_offset_hz"])
    freqs = [float(f) for f in cfg["freqs_hz"] if lo_min <= f <= lo_max and lo_min <= f + d <= lo_max]
    if not freqs:
        raise Skip("no loopback frequency inside the Pluto LO range")
    gain = dev.set_rx_gain(cfg["rx_gain_db"])
    try:
        dev.set_tx_atten(atten)
        dev.tx_start(iq)
        for i, F in enumerate(freqs):
            ctx.check_abort()
            ctx.progress(i / len(freqs), f"TX loop {F / 1e6:.0f} MHz")
            txlo = dev.set_tx_lo(F)
            rxlo = dev.set_rx_lo(F + d)
            m, gain, f_img, f_lo = _loop_measure(ctx, txlo, rxlo, ft, gain, f"TX loop {F / 1e6:.0f} MHz")
            spec = m["spec"]
            img_db, img_lim = dsp.relative_level_db(spec, f_img, m["p_tone"], m["noise_bin"])
            lo_db, lo_lim = dsp.relative_level_db(spec, f_lo, m["p_tone"], m["noise_bin"])
            pt = {"freq_hz": F, "tx_lo_hz": txlo, "rx_lo_hz": rxlo, "tx_atten_db": atten, "rx_gain_db": gain,
                  "tone_dbfs": m["tone_dbfs"], "level_norm_db": m["tone_dbfs"] - gain,
                  "tx_image_rej_db": -img_db, "image_limited": img_lim,
                  "tx_lo_leak_dbc": lo_db, "lo_limited": lo_lim,
                  "freq_err_hz": m["freq_err_hz"], "snr_db": m["snr_db"], "clipped": m["clipped"]}
            conv = _rx_conv_at(ctx, txlo + ft, gain)
            if conv is not None:
                pt["tx_dbm_est"] = m["tone_dbfs"] - conv + ctx.loss("tx_to_rx", txlo + ft)
            pt["status"] = "fail" if m["snr_db"] < 10 else "pass"
            res.points.append(pt)
    finally:
        dev.tx_stop()
        dev.set_tx_atten(TX_ATTEN_MIN)
    pts = [p for p in res.points if p["status"] == "pass"]
    if not pts:
        res.msg("no loopback tone received - check TX->attenuator->RX cabling", "fail")
        res.headline = "no loopback signal"
        return
    dead = [p["freq_hz"] / 1e6 for p in res.points if p["status"] != "pass"]
    if dead:
        res.msg("no/weak loopback tone at " + ", ".join(f"{f:.0f}" for f in dead) + " MHz", "fail")
    img = [p["tx_image_rej_db"] for p in pts if not p["image_limited"]]
    lol = [p["tx_lo_leak_dbc"] for p in pts if not p["lo_limited"]]
    res.metric("tx_loop_image_rej_min_db", min(img) if img else None, "dB", "tx_loop_image_rej_db")
    res.metric("tx_loop_lo_leak_max_dbc", max(lol) if lol else None, "dBc", "tx_loop_lo_leak_dbc")
    res.metric("tx_loop_freq_err_max_hz", max(abs(p["freq_err_hz"]) for p in pts), "Hz", "tx_loop_freq_err_hz")
    res.metric("tx_loop_flatness_db", _flatness([p["level_norm_db"] for p in pts]), "dB",
               "tx_loop_flatness_db", judged=not ctx.ota)
    est = [p["tx_dbm_est"] for p in pts if "tx_dbm_est" in p]
    if est:
        res.metric("tx_power_est_median_dbm", statistics.median(est), "dBm")
    res.headline = (f"TX image >= {_fmt(res.metrics['tx_loop_image_rej_min_db']['value'])} dB, "
                    f"LO leak <= {_fmt(res.metrics['tx_loop_lo_leak_max_dbc']['value'])} dBc, "
                    f"flatness {_fmt(res.metrics['tx_loop_flatness_db']['value'])} dB")


def t_tx_atten_steps(ctx, res):
    dev = ctx.dev
    cfg, fs, _, ft, iq = _tx_loop_setup(ctx)
    scfg = ctx.bench["tx_atten_steps"]
    d = float(cfg["rx_offset_hz"])
    lo_min, lo_max = dev.lo_range()
    F = _pick_freq(float(scfg["freq_hz"]), lo_min, lo_max - d)
    attens = sorted((float(a) for a in scfg["attens_db"]), reverse=True)
    if not ctx.ota:
        cap = float(ctx.bench["safety"]["max_tx_atten_into_rx_db"])
        attens = [a for a in attens if a <= cap]
    if len(attens) < 2:
        raise Skip("need at least two attenuation steps (check safety.max_tx_atten_into_rx_db)")
    gmin, gmax = dev.rx_gain_range()
    try:
        txlo = dev.set_tx_lo(F)
        rxlo = dev.set_rx_lo(F + d)
        dev.set_tx_atten(attens[0])
        dev.tx_start(iq)
        gain = dev.set_rx_gain(cfg["rx_gain_db"])
        target = float(scfg["target_dbfs"])
        for _ in range(4):   # bring the strongest step to ~target dBFS
            m, gain, _, _ = _loop_measure(ctx, txlo, rxlo, ft, gain, "atten ranging")
            delta = target - m["tone_dbfs"]
            if abs(delta) < 4:
                break
            gain = dev.set_rx_gain(min(max(gain + round(delta), gmin), gmax))
        ref = None
        for i, a in enumerate(attens):
            ctx.check_abort()
            ctx.progress(i / len(attens), f"TX atten {a:.0f} dB")
            dev.set_tx_atten(a)
            m = ctx.measure(txlo + ft - rxlo, 0.0, [txlo - ft - rxlo, txlo - rxlo],
                            search_hz=4 * fs / int(ctx.bench["radio"]["fft_size"]) + 500,
                            label=f"TX atten {a:.0f} dB")
            if ref is None:
                ref = m["tone_dbfs"]
            delta = m["tone_dbfs"] - ref
            err = delta - (a - attens[0])
            res.points.append({"atten_db": a, "tone_dbfs": m["tone_dbfs"], "delta_db": delta, "step_err_db": err,
                               "snr_db": m["snr_db"], "clipped": m["clipped"],
                               "status": "warn" if m["clipped"] or m["snr_db"] < 20 else "pass"})
    finally:
        dev.tx_stop()
        dev.set_tx_atten(TX_ATTEN_MIN)
    good = [p for p in res.points if p["status"] == "pass"]
    if len(good) < len(res.points):
        res.msg("some steps clipped or had low SNR (excluded)", "warn")
    worst_err = max((abs(p["step_err_db"]) for p in good), default=None)
    res.metric("tx_atten_step_err_max_db", worst_err, "dB", "tx_atten_step_err_db")
    res.metric("tx_atten_test_freq_mhz", F / 1e6, "MHz")
    res.headline = f"max atten error {_fmt(worst_err, 2)} dB over {attens[0]:.0f}..{attens[-1]:.0f} dB"


# --------------------------------------------------------------------------- tests: TX -> spectrum analyser
def t_tx_sa(ctx, res):
    dev = ctx.dev
    sa = ctx.require_sa()
    cfg = ctx.bench["tx_sa"]
    sa_max = float(ctx.bench["spectrum_analyzer"]["max_freq_hz"])
    ref = float(ctx.bench["spectrum_analyzer"].get("ref_level_dbm", 10.0))
    lo_min, lo_max = dev.lo_range()
    ft = float(cfg["tone_offset_hz"])
    freqs = [float(f) for f in cfg["freqs_hz"] if lo_min <= f <= lo_max and f + ft <= sa_max]
    if not freqs:
        raise Skip("no TX frequency inside both the Pluto and analyzer ranges")
    _radio_defaults(ctx)
    fs = dev.sample_rate()
    n = dsp.periodic_tone_length(ft, fs)
    span, rbw = float(cfg["span_hz"]), float(cfg["rbw_hz"])
    try:
        dev.set_tx_atten(float(cfg["tx_atten_db"]))
        dev.tx_start(dsp.tone(n, ft, fs, float(cfg["amplitude"])))
        for i, F in enumerate(freqs):
            ctx.check_abort()
            ctx.progress(i / len(freqs), f"TX->SA {F / 1e6:.0f} MHz")
            txlo = dev.set_tx_lo(F)
            time.sleep(float(ctx.bench["radio"]["settle_s"]))
            ftone = txlo + ft
            # coarse search wide enough for +-50 ppm XO error, then a narrow sweep on the peak
            wide = 2 * 50e-6 * ftone
            fc = ftone
            if wide > span:
                fc, _ = sa.measure_peak(ftone, wide, max(rbw, wide / 200), ref)
            fm, pm = sa.measure_peak(fc, span, rbw, ref)
            scale = fm / ftone
            tx_dbm = pm + ctx.loss("tx_to_sa", ftone)
            _, pi = sa.measure_peak((txlo - ft) * scale, span, rbw, ref)
            _, pl = sa.measure_peak(txlo * scale, span, rbw, ref)
            pt = {"freq_hz": F, "tx_lo_hz": txlo, "tone_freq_hz": fm, "tx_dbm": tx_dbm,
                  "tx_image_rej_db": pm - pi, "tx_lo_leak_dbc": pl - pm,
                  "ppm": (fm / ftone - 1.0) * 1e6}
            hmax = None
            for h in range(2, int(cfg["harmonics"]) + 1):
                fh = h * fm
                if fh > sa_max:
                    break
                _, ph = sa.measure_peak(fh, span * h, rbw, ref)
                hd = (ph + ctx.loss("tx_to_sa", fh)) - tx_dbm
                pt[f"h{h}_dbc"] = hd
                hmax = hd if hmax is None else max(hmax, hd)
            pt["harmonic_max_dbc"] = hmax
            res.points.append(pt)
    finally:
        dev.tx_stop()
        dev.set_tx_atten(TX_ATTEN_MIN)
    pts = res.points
    res.metric("tx_power_min_dbm", min(p["tx_dbm"] for p in pts), "dBm", "tx_power_dbm", judged=not ctx.ota)
    res.metric("tx_power_median_dbm", statistics.median(p["tx_dbm"] for p in pts), "dBm")
    res.metric("tx_sa_image_rej_min_db", min(p["tx_image_rej_db"] for p in pts), "dB", "tx_sa_image_rej_db")
    res.metric("tx_sa_lo_leak_max_dbc", max(p["tx_lo_leak_dbc"] for p in pts), "dBc", "tx_sa_lo_leak_dbc")
    hm = [p["harmonic_max_dbc"] for p in pts if p["harmonic_max_dbc"] is not None]
    res.metric("tx_harmonic_max_dbc", max(hm) if hm else None, "dBc", "tx_harmonic_dbc")
    ppm = statistics.median(p["ppm"] for p in pts)
    res.metric("tx_xo_ppm", ppm, "ppm", "xo_ppm_abs", abs_value=True)
    res.headline = (f"TX {res.metrics['tx_power_min_dbm']['value']:.1f}..{max(p['tx_dbm'] for p in pts):.1f} dBm, "
                    f"image >= {res.metrics['tx_sa_image_rej_min_db']['value']:.1f} dB, XO {ppm:+.2f} ppm")


# --------------------------------------------------------------------------- registry
TESTS = [
    TestDef("info", "Device identity", "none", (), t_info,
            "Serial, firmware, AD9363/AD9364 mode, LO range, XO correction."),
    TestDef("temperature", "Temperatures", "none", (), t_temperature,
            "AD9361 and Zynq die temperatures."),
    TestDef("pll", "LO PLL lock sweep", "none", (), t_pll,
            "Tunes RX and TX LO across the whole range, checks VCO lock registers and readback."),
    TestDef("digital_loopback", "Digital loopback (FPGA<->AD9361)", "none", (), t_digital_loopback,
            "TX DMA tone looped inside the AD9361 back to RX DMA; checks data path SNR and frequency."),
    TestDef("stream", "USB streaming integrity", "none", (), t_stream,
            "Streams the loopback tone at several rates; counts phase jumps (dropped samples) and throughput."),
    TestDef("rx_sweep", "RX frequency sweep", "gen_rx", ("gen",), t_rx_sweep,
            "Generator CW at each frequency: conversion gain, XO ppm, SNR, image rejection, DC, SFDR."),
    TestDef("rx_gain_steps", "RX gain linearity", "gen_rx", ("gen",), t_rx_gain_steps,
            "Steps manual RX gain 0..70 dB with matched input level; checks gain step accuracy."),
    TestDef("rx_nf", "RX noise figure", "gen_rx", ("gen",), t_rx_nf,
            "Weak CW at max gain: NF = Pin - (tone - noise density) + 174 dB."),
    TestDef("tx_loopback", "TX->RX loopback sweep", "tx_rx", (), t_tx_loopback,
            "Own TX into own RX through an attenuator: TX image, LO leakage, level flatness, TX/RX synth agreement."),
    TestDef("tx_atten_steps", "TX attenuator linearity", "tx_rx", (), t_tx_atten_steps,
            "Steps TX attenuation with fixed RX gain; checks step accuracy."),
    TestDef("tx_sa", "TX power & spurs (analyzer)", "tx_sa", ("sa",), t_tx_sa,
            "Absolute TX power, image, LO leakage, harmonics and XO ppm measured on the spectrum analyzer."),
]
TEST_BY_ID = {t.id: t for t in TESTS}


# --------------------------------------------------------------------------- runner
class Runner:
    """Runs tests in setup order. prompt_setup(setup_id, text) -> 'ok' | 'skip' | 'abort'."""

    def __init__(self, ctx: TestContext, prompt_setup=None, on_result=None):
        self.ctx = ctx
        self.prompt_setup = prompt_setup
        self.on_result = on_result

    def run(self, test_ids):
        ctx = self.ctx
        started = _dt.datetime.now()
        info = ctx.session.get("info")
        if info is None:
            try:
                info = ctx.dev.info()
            except Exception as e:
                info = {"uri": getattr(ctx.dev, "uri", "?"), "serial": "unknown", "error": str(e)}
            ctx.session["info"] = info
        selected = [TEST_BY_ID[t] for t in test_ids if t in TEST_BY_ID]
        results = []
        aborted = False
        mode = ctx.bench.get("mode", "conducted")
        for setup in SETUP_ORDER:
            group = [t for t in selected if t.setup == setup]
            if not group or aborted:
                continue
            answer = "ok"
            if setup != "none" and self.prompt_setup:
                answer = self.prompt_setup(setup, SETUPS[setup][mode if mode in ("conducted", "ota") else "conducted"])
            if answer == "abort":
                aborted = True
                continue
            for tdef in group:
                res = TestResult(tdef, ctx.limits)
                if answer == "skip":
                    res.status = "skip"
                    res.msg("setup skipped by operator")
                    results.append(res)
                    self._emit(res)
                    continue
                ctx.log(f"== {tdef.name}")
                ctx.progress(0.0, tdef.name)
                t0 = time.perf_counter()
                try:
                    ctx.check_abort()
                    tdef.fn(ctx, res)
                    res.finalize()
                except Skip as e:
                    res.status = "skip"
                    res.msg(str(e))
                except Abort:
                    res.status = "aborted"
                    res.msg("aborted by operator")
                    aborted = True
                except Exception as e:
                    res.status = "error"
                    res.msg(f"{type(e).__name__}: {e}", "fail")
                    ctx.log(traceback.format_exc())
                finally:
                    self._safe_state()
                res.duration_s = time.perf_counter() - t0
                ctx.log(f"   -> {res.status.upper()}  {res.headline}")
                results.append(res)
                self._emit(res)
                if aborted:
                    break
        finished = _dt.datetime.now()
        report = {
            "schema": config.SCHEMA,
            "tool": "python",
            "tool_version": config.TOOL_VERSION,
            "started": started.isoformat(timespec="seconds"),
            "finished": finished.isoformat(timespec="seconds"),
            "device": info,
            "bench": self._bench_summary(),
            "tests": [r.to_dict() for r in results],
            "overall": worst([r.status for r in results], default="skip"),
            "aborted": aborted,
        }
        return report

    def _emit(self, res):
        if self.on_result:
            self.on_result(res.to_dict())

    def _safe_state(self):
        ctx = self.ctx
        for fn in (lambda: ctx.gen_output(False), ctx.dev.tx_stop, ctx.dev.rx_stream_close,
                   lambda: ctx.dev.set_tx_atten(TX_ATTEN_MIN)):
            try:
                fn()
            except Exception:
                pass

    def _bench_summary(self):
        b = self.ctx.bench
        gen_idn = self.ctx.gen.idn() if self.ctx.gen is not None else None
        sa_idn = self.ctx.sa.idn() if self.ctx.sa is not None else None
        return {"mode": b.get("mode"), "generator": gen_idn, "analyzer": sa_idn,
                "losses_db": b.get("losses_db"), "radio": b.get("radio")}


# --------------------------------------------------------------------------- reports
def _safe_name(s):
    return re.sub(r"[^0-9A-Za-z_.-]+", "_", s or "unknown")[:64]


def save_report(report, results_dir=None):
    results_dir = config.RESULTS_DIR if results_dir is None else results_dir
    serial = _safe_name(report["device"].get("serial"))
    ts = report["started"].replace("-", "").replace(":", "").replace("T", "_")
    base = results_dir / serial / f"{ts}_{report['tool']}"
    config.save_json(base.with_suffix(".json"), report)
    base.with_suffix(".md").write_text(report_markdown(report), encoding="utf-8")
    return base.with_suffix(".json")


def report_markdown(report):
    d = report["device"]
    lines = [f"# Pluto health check - {d.get('serial', '?')}", "",
             f"* Overall: **{report['overall'].upper()}**",
             f"* Started: {report['started']}  (tool: {report['tool']} {report['tool_version']})",
             f"* Model: {d.get('hw_model', '')}  | firmware {d.get('fw_version', '')} | {d.get('mode', '')}",
             f"* URI: {d.get('uri', '')}",
             f"* Bench: mode {report['bench'].get('mode')}, generator {report['bench'].get('generator')}, "
             f"analyzer {report['bench'].get('analyzer')}", "",
             "| Test | Status | Summary |", "|---|---|---|"]
    for t in report["tests"]:
        lines.append(f"| {t['name']} | {t['status'].upper()} | {t['headline']} |")
    for t in report["tests"]:
        lines += ["", f"## {t['name']} - {t['status'].upper()}", ""]
        for k, m in t["metrics"].items():
            v = m["value"]
            vs = f"{v:.3f}" if isinstance(v, float) else str(v)
            lim = f" ({m['limit_text']})" if m.get("limit_text") else ""
            lines.append(f"* {k}: {vs} {m['unit']} - {m['status']}{lim}")
        for msg in t["messages"]:
            lines.append(f"* [{msg['level']}] {msg['text']}")
    return "\n".join(lines) + "\n"
