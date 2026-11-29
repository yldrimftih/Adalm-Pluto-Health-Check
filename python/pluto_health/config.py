"""Shared configuration: bench/limits JSON files, loss tables and verdict logic.

Both the Python and the C++ app read the same files in ``config/`` and write the
same result schema into ``results/``.
"""
from __future__ import annotations

import copy
import json
import math
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
CONFIG_DIR = REPO_ROOT / "config"
RESULTS_DIR = REPO_ROOT / "results"
BENCH_FILE = CONFIG_DIR / "bench.json"
LIMITS_FILE = CONFIG_DIR / "limits.json"

SCHEMA = "pluto-health/1"
TOOL_VERSION = "1.0.0"

# Severity order used to combine statuses ("info"/"skip" never make a verdict worse).
STATUS_RANK = {"skip": 0, "info": 0, "pass": 1, "warn": 2, "fail": 3, "error": 4}


def worst(statuses, default="pass"):
    out = None
    for s in statuses:
        if out is None or STATUS_RANK.get(s, 0) > STATUS_RANK.get(out, 0):
            out = s
    if out is None or out in ("info", "skip"):
        return default if out is None else out
    return out


DEFAULT_BENCH = {
    "mode": "conducted",
    "signal_generator": {"enabled": True, "profile": "rs_smbv100b", "address": "192.168.1.100",
                         "port": 5025, "max_freq_hz": 3.0e9, "max_level_dbm": 10.0},
    "spectrum_analyzer": {"enabled": False, "profile": "generic", "address": "192.168.1.101",
                          "port": 5025, "max_freq_hz": 3.0e9, "ref_level_dbm": 10.0, "commands": {}},
    "losses_db": {"gen_to_rx": [[100e6, 30.0], [6e9, 30.0]],
                  "tx_to_rx": [[100e6, 30.0], [6e9, 30.0]],
                  "tx_to_sa": [[100e6, 0.5], [6e9, 1.5]]},
    "safety": {"max_rx_input_dbm": -10.0, "max_tx_atten_into_rx_db": -10.0},
    "radio": {"sample_rate_hz": 2.5e6, "rf_bandwidth_hz": 2.0e6, "fft_size": 16384,
              "averages": 4, "settle_s": 0.15},
    "pll": {"points": 40},
    "stream": {"rates_hz": [2.5e6, 4.0e6, 6.0e6], "required_hz": 2.5e6, "desired_hz": 4.0e6,
               "duration_s": 3.0, "block_samples": 65536},
    "rx_sweep": {"freqs_hz": [100e6, 200e6, 350e6, 500e6, 750e6, 1000e6, 1250e6, 1500e6, 1750e6,
                              2000e6, 2250e6, 2500e6, 2750e6, 2990e6],
                 "tone_offset_hz": 300e3, "level_at_rx_dbm": -50.0, "gain_db": 30},
    "rx_gain_steps": {"freq_hz": 1000e6, "gains_db": [0, 10, 20, 30, 40, 50, 60, 70],
                      "reference_gain_db": 30, "target_dbfs": -20.0},
    "rx_nf": {"freqs_hz": [433e6, 915e6, 1575e6, 2450e6], "gain_db": 70, "level_at_rx_dbm": -95.0},
    "tx_loopback": {"freqs_hz": [100e6, 350e6, 750e6, 1250e6, 1750e6, 2250e6, 2750e6, 3300e6,
                                 3700e6, 4500e6, 5500e6, 5800e6],
                    "tone_offset_hz": 250e3, "rx_offset_hz": 500e3, "tx_atten_db": -10.0,
                    "rx_gain_db": 10, "amplitude": 0.5},
    "tx_atten_steps": {"freq_hz": 1000e6, "attens_db": [-10, -15, -20, -25, -30, -35, -40],
                       "target_dbfs": -12.0},
    "tx_sa": {"freqs_hz": [100e6, 350e6, 750e6, 1250e6, 1750e6, 2250e6, 2750e6, 2990e6],
              "tone_offset_hz": 250e3, "tx_atten_db": 0.0, "amplitude": 0.5, "span_hz": 20e3,
              "rbw_hz": 1e3, "harmonics": 3},
}


def _deep_merge(base, over):
    out = copy.deepcopy(base)
    for k, v in (over or {}).items():
        if isinstance(v, dict) and isinstance(out.get(k), dict):
            out[k] = _deep_merge(out[k], v)
        else:
            out[k] = copy.deepcopy(v)
    return out


def load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def save_json(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2, default=_json_default)
        f.write("\n")


def _json_default(o):
    # numpy scalars / arrays end up here
    if hasattr(o, "item"):
        return o.item()
    if hasattr(o, "tolist"):
        return o.tolist()
    raise TypeError(f"not JSON serialisable: {type(o)}")


def load_bench(path=BENCH_FILE):
    try:
        data = load_json(path)
    except FileNotFoundError:
        data = {}
    return _deep_merge(DEFAULT_BENCH, data)


def load_limits(path=LIMITS_FILE):
    try:
        data = load_json(path)
    except FileNotFoundError:
        data = {}
    return {k: v for k, v in data.items() if not k.startswith("_")}


def interp_loss(table, freq_hz):
    """Path loss (dB) at freq_hz from a scalar or a [[freq, loss], ...] table."""
    if table is None:
        return 0.0
    if isinstance(table, (int, float)):
        return float(table)
    pts = sorted((float(f), float(l)) for f, l in table)
    if not pts:
        return 0.0
    if freq_hz <= pts[0][0]:
        return pts[0][1]
    if freq_hz >= pts[-1][0]:
        return pts[-1][1]
    for (f0, l0), (f1, l1) in zip(pts, pts[1:]):
        if f0 <= freq_hz <= f1:
            if f1 <= f0:
                return l0
            return l0 + (l1 - l0) * (freq_hz - f0) / (f1 - f0)
    return pts[-1][1]


def judge(limit, value):
    """Return pass/warn/fail for value against a limit dict, or info if no limit."""
    if limit is None or value is None:
        return "info"
    try:
        v = float(value)
    except (TypeError, ValueError):
        return "info"
    if math.isnan(v):
        return "info"
    if "fail_above" in limit and v > limit["fail_above"]:
        return "fail"
    if "fail_below" in limit and v < limit["fail_below"]:
        return "fail"
    if "warn_above" in limit and v > limit["warn_above"]:
        return "warn"
    if "warn_below" in limit and v < limit["warn_below"]:
        return "warn"
    return "pass"


def limit_text(limit):
    if not limit:
        return ""
    parts = []
    for key, sym in (("warn_above", "warn >"), ("fail_above", "fail >"),
                     ("warn_below", "warn <"), ("fail_below", "fail <")):
        if key in limit:
            parts.append(f"{sym} {limit[key]:g}")
    return ", ".join(parts)
