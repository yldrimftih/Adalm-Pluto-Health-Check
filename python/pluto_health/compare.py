"""Fleet comparison: merge the latest result of every test per unit and rank units.

Reads every results/<serial>/*.json written by either app (Python or C++).
"""
from __future__ import annotations

import statistics
from pathlib import Path

from . import config

# (test id, metric, column label)
COLUMNS = [
    ("temperature", "temp_ad9361_c", "AD9361 C"),
    ("pll", "pll_unlocked", "PLL unlocks"),
    ("digital_loopback", "dloop_snr_db", "DigLoop SNR"),
    ("stream", "stream_max_clean_msps", "Clean MSPS"),
    ("rx_sweep", "xo_ppm", "XO ppm"),
    ("rx_sweep", "rx_conv_median_db", "RX conv dB"),
    ("rx_sweep", "rx_snr_min_db", "RX SNR min"),
    ("rx_sweep", "rx_image_rej_min_db", "RX image"),
    ("rx_gain_steps", "rx_gain_step_err_max_db", "Gain err"),
    ("rx_nf", "rx_nf_max_db", "NF max"),
    ("tx_loopback", "tx_loop_image_rej_min_db", "TX image"),
    ("tx_loopback", "tx_loop_lo_leak_max_dbc", "TX LO leak"),
    ("tx_atten_steps", "tx_atten_step_err_max_db", "Atten err"),
    ("tx_sa", "tx_power_median_dbm", "TX dBm (SA)"),
    ("tx_sa", "tx_xo_ppm", "TX XO ppm"),
]

# (test id, x key, y key, label, use for fleet deviation)
CURVES = [
    ("rx_sweep", "freq_hz", "conv_db", "RX conversion gain [dB]", True),
    ("rx_sweep", "freq_hz", "snr_db", "RX SNR [dB]", False),
    ("rx_sweep", "freq_hz", "image_rej_db", "RX image rejection [dB]", False),
    ("rx_sweep", "freq_hz", "ppm", "XO error from RX [ppm]", False),
    ("rx_nf", "freq_hz", "nf_db", "RX noise figure [dB]", False),
    ("tx_loopback", "freq_hz", "level_norm_db", "TX->RX loop level, gain-normalised [dB]", True),
    ("tx_loopback", "freq_hz", "tx_image_rej_db", "TX image rejection (loop) [dB]", False),
    ("tx_loopback", "freq_hz", "tx_lo_leak_dbc", "TX LO leakage (loop) [dBc]", False),
    ("tx_sa", "freq_hz", "tx_dbm", "TX power (analyzer) [dBm]", True),
]


def load_reports(results_dir=None):
    results_dir = Path(results_dir or config.RESULTS_DIR)
    out = []
    for p in sorted(results_dir.glob("*/*.json")):
        try:
            r = config.load_json(p)
        except Exception:
            continue
        if r.get("schema") != config.SCHEMA:
            continue
        r["_path"] = str(p)
        out.append(r)
    return out


def merge_units(reports):
    """{serial: {"device": ..., "tests": {test_id: test_dict + _started}}} (latest per test)."""
    units = {}
    for r in sorted(reports, key=lambda r: r.get("started", "")):
        serial = r.get("device", {}).get("serial") or "unknown"
        u = units.setdefault(serial, {"device": r.get("device", {}), "tests": {}, "mode": r.get("bench", {}).get("mode")})
        u["device"] = r.get("device", u["device"])
        for t in r.get("tests", []):
            if t.get("status") in ("skip", "aborted"):
                continue
            t = dict(t)
            t["_started"] = r.get("started", "")
            t["_tool"] = r.get("tool", "")
            u["tests"][t["id"]] = t
    for u in units.values():
        u["overall"] = config.worst([t["status"] for t in u["tests"].values()], default="skip")
    return units


def curve(unit, test_id, xkey, ykey):
    t = unit["tests"].get(test_id)
    if not t:
        return [], []
    pts = [p for p in t.get("points", []) if p.get(xkey) is not None and p.get(ykey) is not None]
    pts.sort(key=lambda p: p[xkey])
    return [p[xkey] for p in pts], [p[ykey] for p in pts]


def fleet_deviation(units, limits):
    """{serial: {curve_label: (max_abs_dev_db, status)}} for curves flagged for fleet comparison."""
    out = {s: {} for s in units}
    lim = limits.get("fleet_dev_db")
    for test_id, xk, yk, label, use in CURVES:
        if not use:
            continue
        by_x = {}
        per_unit = {}
        for s, u in units.items():
            xs, ys = curve(u, test_id, xk, yk)
            per_unit[s] = dict(zip((round(x) for x in xs), ys))
            for x, y in per_unit[s].items():
                by_x.setdefault(x, []).append(y)
        med = {x: statistics.median(v) for x, v in by_x.items() if len(v) >= 3}
        if not med:
            continue
        for s, pts in per_unit.items():
            devs = [abs(y - med[x]) for x, y in pts.items() if x in med]
            if devs:
                d = max(devs)
                out[s][label] = (d, config.judge(lim, d))
    return out
