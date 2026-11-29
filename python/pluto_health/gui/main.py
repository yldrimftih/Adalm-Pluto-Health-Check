"""Main window."""
from __future__ import annotations

import sys

import pyqtgraph as pg
from PyQt5.QtCore import Qt
from PyQt5.QtWidgets import QApplication, QDockWidget, QLabel, QMainWindow, QTabWidget

from .. import __version__
from .bench import BenchTab
from .common import AppState
from .compare import CompareTab
from .devices import DevicePanel
from .live import LiveTab
from .tests import TestsTab


class MainWindow(QMainWindow):
    def __init__(self, app_state: AppState):
        super().__init__()
        self.app = app_state
        sim = " [SIMULATOR]" if app_state.sim else ""
        self.setWindowTitle(f"ADALM-Pluto Health Check {__version__} (Python){sim}")
        self.resize(1500, 950)

        dock = QDockWidget("Devices", self)
        dock.setFeatures(QDockWidget.DockWidgetMovable | QDockWidget.DockWidgetFloatable)
        self.devices = DevicePanel(app_state)
        dock.setWidget(self.devices)
        self.addDockWidget(Qt.LeftDockWidgetArea, dock)

        self.tabs = QTabWidget()
        self.tests = TestsTab(app_state)
        self.live = LiveTab(app_state)
        self.bench = BenchTab(app_state)
        self.compare = CompareTab(app_state)
        self.tabs.addTab(self.tests, "Tests")
        self.tabs.addTab(self.live, "Live")
        self.tabs.addTab(self.bench, "Bench")
        self.tabs.addTab(self.compare, "Compare units")
        self.tabs.currentChanged.connect(self._tab_changed)
        self.setCentralWidget(self.tabs)

        self.status = QLabel()
        self.statusBar().addPermanentWidget(self.status)
        app_state.instruments_changed.connect(self._update_status)
        app_state.current_changed.connect(self._update_status)
        app_state.log.connect(lambda s: self.statusBar().showMessage(s, 5000))
        self._update_status()

    def _tab_changed(self, idx):
        if self.tabs.widget(idx) is self.compare:
            self.compare.refresh()
        if self.tabs.widget(idx) is not self.live:
            self.live.stop()

    def _update_status(self):
        a = self.app
        self.status.setText(f"unit: {a.current or '-'}   |   generator: {'yes' if a.gen else 'no'}   |   "
                            f"analyzer: {'yes' if a.sa else 'no'}   |   mode: {a.bench.get('mode')}")

    def closeEvent(self, ev):
        self.live.stop()
        if self.tests.worker is not None and self.tests.worker.isRunning():
            self.tests.worker.abort_event.set()
            self.tests.worker.wait(10000)
        self.app.shutdown()
        super().closeEvent(ev)


def main(argv=None):
    import argparse
    ap = argparse.ArgumentParser(description="ADALM-Pluto health check GUI")
    ap.add_argument("--sim", action="store_true", help="simulated Plutos + instruments (no hardware)")
    ap.add_argument("--screenshot", help=argparse.SUPPRESS)
    args = ap.parse_args(argv)

    QApplication.setAttribute(Qt.AA_EnableHighDpiScaling, True)
    qapp = QApplication(sys.argv[:1])
    qapp.setStyle("Fusion")
    pg.setConfigOptions(antialias=True)
    state = AppState(args.sim)
    win = MainWindow(state)
    win.show()
    try:
        state.scan()
        if state.found:
            state.connect_device(state.found[0]["uri"])
        if args.sim:
            state.connect_gen()
            state.connect_sa()
            win.bench.g_status.setText(state.gen.idn())
            win.bench.s_status.setText(state.sa.idn())
    except Exception as e:
        state.log.emit(f"startup: {e}")
    if args.screenshot:
        from PyQt5.QtCore import QTimer
        QTimer.singleShot(1500, lambda: (win.grab().save(args.screenshot), qapp.quit()))
    return qapp.exec_()
