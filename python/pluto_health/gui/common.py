"""Shared GUI state and helpers."""
from __future__ import annotations

import numpy as np
from PyQt5.QtCore import QObject, pyqtSignal
from PyQt5.QtGui import QColor

from .. import checks, config, device, sim
from ..instruments import SignalGenerator, SpectrumAnalyzer

STATUS_COLORS = {
    "pass": "#2e7d32", "warn": "#e69500", "fail": "#c62828", "error": "#7b1fa2",
    "aborted": "#616161", "skip": "#757575", "info": "#546e7a", None: "#546e7a",
}
STATUS_TINT = {
    "pass": "#d7f0d8", "warn": "#ffefc2", "fail": "#f8d0d0", "error": "#ead1f2",
    "aborted": "#e0e0e0", "skip": "#ececec", "info": "#ffffff", None: "#ffffff",
}


def status_color(s):
    return QColor(STATUS_COLORS.get(s, "#546e7a"))


def status_tint(s):
    return QColor(STATUS_TINT.get(s, "#ffffff"))


def decimate_max(y, n_out=2048):
    """Max-pool a spectrum to at most n_out points (keeps narrow peaks visible)."""
    n = len(y)
    if n <= n_out:
        return np.asarray(y)
    f = int(np.ceil(n / n_out))
    pad = (-n) % f
    yy = np.concatenate([y, np.full(pad, y[-1])]) if pad else y
    return yy.reshape(-1, f).max(axis=1)


def fmt_value(v, unit=""):
    if v is None:
        return "n/a"
    if isinstance(v, bool):
        return "yes" if v else "no"
    if isinstance(v, float):
        return f"{v:.2f} {unit}".strip()
    return f"{v} {unit}".strip()


class AppState(QObject):
    devices_changed = pyqtSignal()
    current_changed = pyqtSignal()
    instruments_changed = pyqtSignal()
    busy_changed = pyqtSignal(bool)
    log = pyqtSignal(str)

    def __init__(self, use_sim: bool):
        super().__init__()
        self.sim = use_sim
        self.bench = config.load_bench()
        self.limits = config.load_limits()
        self.world = sim.SimWorld(self.bench) if use_sim else None
        self.found = []
        self.connected = {}
        self.sessions = {}
        self.current = None
        self.gen = None
        self.sa = None
        self.busy = False

    # ------------------------------------------------------------- devices
    def scan(self):
        self.found = sim.scan() if self.sim else device.scan()
        self.devices_changed.emit()
        return self.found

    def connect_device(self, uri):
        if uri not in self.connected:
            dev = sim.SimPluto(self.world, uri) if self.sim else device.Pluto(uri)
            self.connected[uri] = dev
            self.sessions.setdefault(uri, {})
            self.log.emit(f"connected {uri}")
        self.current = uri
        self.devices_changed.emit()
        self.current_changed.emit()

    def disconnect_device(self, uri):
        dev = self.connected.pop(uri, None)
        if dev is not None:
            try:
                dev.close()
            except Exception:
                pass
            self.log.emit(f"disconnected {uri}")
        if self.current == uri:
            self.current = next(iter(self.connected), None)
        self.devices_changed.emit()
        self.current_changed.emit()

    @property
    def dev(self):
        return self.connected.get(self.current)

    @property
    def session(self):
        return self.sessions.setdefault(self.current, {}) if self.current else {}

    def set_busy(self, busy):
        self.busy = busy
        self.busy_changed.emit(busy)

    # ------------------------------------------------------------- instruments
    def connect_gen(self):
        self.disconnect_gen()
        g = sim.SimGen(self.world) if self.sim else SignalGenerator(self.bench["signal_generator"])
        idn = g.connect()
        self.gen = g
        self.instruments_changed.emit()
        return idn

    def disconnect_gen(self):
        if self.gen is not None:
            try:
                self.gen.close()
            except Exception:
                pass
            self.gen = None
            self.instruments_changed.emit()

    def connect_sa(self):
        self.disconnect_sa()
        a = sim.SimSA(self.world) if self.sim else SpectrumAnalyzer(self.bench["spectrum_analyzer"])
        idn = a.connect()
        self.sa = a
        self.instruments_changed.emit()
        return idn

    def disconnect_sa(self):
        if self.sa is not None:
            try:
                self.sa.close()
            except Exception:
                pass
            self.sa = None
            self.instruments_changed.emit()

    def shutdown(self):
        self.disconnect_gen()
        self.disconnect_sa()
        for uri in list(self.connected):
            self.disconnect_device(uri)


SETUP_TITLES = {k: v["title"] for k, v in checks.SETUPS.items()}
