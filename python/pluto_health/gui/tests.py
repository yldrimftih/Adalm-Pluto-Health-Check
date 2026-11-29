"""Tests tab: pick tests, run them with cabling prompts, inspect results."""
from __future__ import annotations

import threading

import numpy as np
import pyqtgraph as pg
from PyQt5.QtCore import Qt, QThread, pyqtSignal
from PyQt5.QtWidgets import (QAbstractItemView, QHBoxLayout, QHeaderView, QLabel, QLineEdit, QMessageBox,
                             QPlainTextEdit, QProgressBar, QPushButton, QSplitter, QTableWidget,
                             QTableWidgetItem, QTabWidget, QTreeWidget, QTreeWidgetItem, QVBoxLayout, QWidget)

from .. import checks
from .common import STATUS_COLORS, decimate_max, fmt_value, status_color, status_tint

# which point fields to plot per test: (x key, x label, [y keys])
PLOTS = {
    "pll": ("freq_hz", "LO [MHz]", ["readback_err_hz"]),
    "stream": ("rate_hz", "Rate [MSPS]", ["throughput_ratio", "phase_jumps"]),
    "rx_sweep": ("freq_hz", "Frequency [MHz]", ["conv_db", "snr_db", "image_rej_db", "ppm"]),
    "rx_gain_steps": ("gain_db", "Gain setting [dB]", ["step_err_db", "conv_db"]),
    "rx_nf": ("freq_hz", "Frequency [MHz]", ["nf_db"]),
    "tx_loopback": ("freq_hz", "Frequency [MHz]", ["level_norm_db", "tx_image_rej_db", "tx_lo_leak_dbc"]),
    "tx_atten_steps": ("atten_db", "TX atten [dB]", ["step_err_db", "delta_db"]),
    "tx_sa": ("freq_hz", "Frequency [MHz]", ["tx_dbm", "tx_image_rej_db", "tx_lo_leak_dbc", "harmonic_max_dbc"]),
}
PEN_COLORS = ["#ffd54f", "#4fc3f7", "#81c784", "#ff8a65", "#ba68c8"]


class TestWorker(QThread):
    log = pyqtSignal(str)
    progress = pyqtSignal(float, str)
    result = pyqtSignal(object)
    spectrum = pyqtSignal(object, object, str)
    need_setup = pyqtSignal(str, str)
    done = pyqtSignal(object, str)

    def __init__(self, app, ids):
        super().__init__()
        self.app = app
        self.ids = ids
        self.abort_event = threading.Event()
        self._answer = None
        self._answered = threading.Event()

    def answer(self, a):
        self._answer = a
        self._answered.set()

    def _prompt(self, setup, text):
        self._answered.clear()
        self.need_setup.emit(setup, text)
        while not self._answered.wait(0.2):
            if self.abort_event.is_set():
                return "abort"
        return self._answer

    def _spec(self, spec, label):
        db = decimate_max(spec.db(), 4096)
        f = np.linspace(-spec.fs / 2, spec.fs / 2, len(db)) / 1e3
        self.spectrum.emit(f, db, label)

    def run(self):
        app = self.app
        ctx = checks.TestContext(app.dev, app.gen, app.sa, app.bench, app.limits, session=app.session,
                                 log=self.log.emit, progress=lambda fr, t: self.progress.emit(fr, t),
                                 on_spectrum=self._spec, abort_event=self.abort_event)
        try:
            report = checks.Runner(ctx, self._prompt, on_result=self.result.emit).run(self.ids)
            path = checks.save_report(report)
            self.done.emit(report, str(path))
        except Exception as e:
            self.log.emit(f"runner failed: {e}")
            self.done.emit(None, "")


class TestsTab(QWidget):
    def __init__(self, app):
        super().__init__()
        self.app = app
        self.worker = None
        self.results = []

        root = QHBoxLayout(self)
        left = QWidget()
        ll = QVBoxLayout(left)
        self.tree = QTreeWidget()
        self.tree.setHeaderLabels(["Test", "Needs"])
        self.items = {}
        for setup in checks.SETUP_ORDER:
            parent = QTreeWidgetItem([checks.SETUPS[setup]["title"], ""])
            parent.setFlags(parent.flags() | Qt.ItemIsAutoTristate | Qt.ItemIsUserCheckable)
            parent.setCheckState(0, Qt.Checked)
            self.tree.addTopLevelItem(parent)
            for t in checks.TESTS:
                if t.setup != setup:
                    continue
                it = QTreeWidgetItem([t.name, ", ".join(t.needs)])
                it.setFlags(it.flags() | Qt.ItemIsUserCheckable)
                it.setCheckState(0, Qt.Checked)
                it.setToolTip(0, t.description)
                it.setData(0, Qt.UserRole, t.id)
                parent.addChild(it)
                self.items[t.id] = it
            parent.setExpanded(True)
        self.tree.header().setStretchLastSection(False)
        self.tree.header().setSectionResizeMode(0, QHeaderView.Stretch)
        self.tree.header().setSectionResizeMode(1, QHeaderView.ResizeToContents)
        ll.addWidget(self.tree, 1)
        self.note = QLineEdit()
        self.note.setPlaceholderText("unit label / note (optional)")
        ll.addWidget(self.note)
        row = QHBoxLayout()
        self.run_btn = QPushButton("Run selected")
        self.run_btn.clicked.connect(self.run)
        self.run_btn.setStyleSheet("font-weight: bold; padding: 6px")
        self.abort_btn = QPushButton("Abort")
        self.abort_btn.setEnabled(False)
        self.abort_btn.clicked.connect(self.abort)
        row.addWidget(self.run_btn)
        row.addWidget(self.abort_btn)
        ll.addLayout(row)
        self.overall = QLabel("")
        self.overall.setAlignment(Qt.AlignCenter)
        self.overall.setStyleSheet("font-size: 16pt; font-weight: bold; padding: 8px")
        ll.addWidget(self.overall)
        self.saved = QLabel("")
        self.saved.setWordWrap(True)
        self.saved.setTextInteractionFlags(Qt.TextSelectableByMouse)
        ll.addWidget(self.saved)
        left.setFixedWidth(330)
        root.addWidget(left)

        right = QSplitter(Qt.Vertical)
        top = QWidget()
        tl = QVBoxLayout(top)
        tl.setContentsMargins(0, 0, 0, 0)
        self.progress = QProgressBar()
        self.progress.setRange(0, 1000)
        self.step = QLabel("idle")
        tl.addWidget(self.progress)
        tl.addWidget(self.step)
        self.table = QTableWidget(0, 4)
        self.table.setHorizontalHeaderLabels(["Test", "Status", "Summary", "Time [s]"])
        self.table.horizontalHeader().setSectionResizeMode(2, QHeaderView.Stretch)
        self.table.setSelectionBehavior(QAbstractItemView.SelectRows)
        self.table.setEditTriggers(QAbstractItemView.NoEditTriggers)
        self.table.itemSelectionChanged.connect(self._show_detail)
        tl.addWidget(self.table)
        right.addWidget(top)

        self.detail_tabs = QTabWidget()
        self.metric_table = QTableWidget(0, 5)
        self.metric_table.setHorizontalHeaderLabels(["Metric", "Value", "Unit", "Status", "Limit"])
        self.metric_table.horizontalHeader().setSectionResizeMode(4, QHeaderView.Stretch)
        self.metric_table.setEditTriggers(QAbstractItemView.NoEditTriggers)
        self.msgs = QPlainTextEdit()
        self.msgs.setReadOnly(True)
        mw = QSplitter(Qt.Vertical)
        mw.addWidget(self.metric_table)
        mw.addWidget(self.msgs)
        self.detail_tabs.addTab(mw, "Metrics")
        self.point_plot = pg.PlotWidget()
        self.point_plot.addLegend()
        self.point_plot.showGrid(x=True, y=True, alpha=0.3)
        self.detail_tabs.addTab(self.point_plot, "Plot")
        self.mon_plot = pg.PlotWidget(title="Last capture")
        self.mon_plot.setLabel("bottom", "Baseband frequency [kHz]")
        self.mon_plot.setLabel("left", "dBFS")
        self.mon_plot.showGrid(x=True, y=True, alpha=0.3)
        self.mon_curve = self.mon_plot.plot(pen=pg.mkPen("#ffd54f"))
        self.detail_tabs.addTab(self.mon_plot, "Monitor")
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(5000)
        self.detail_tabs.addTab(self.log, "Log")
        right.addWidget(self.detail_tabs)
        right.setSizes([300, 400])
        root.addWidget(right, 1)
        app.log.connect(self.log.appendPlainText)

    # ------------------------------------------------------------------ run
    def selected_ids(self):
        return [tid for tid, it in self.items.items() if it.checkState(0) == Qt.Checked]

    def run(self):
        if self.app.dev is None:
            QMessageBox.information(self, "Run", "Connect a Pluto first (left panel).")
            return
        ids = self.selected_ids()
        if not ids:
            return
        needs = {n for t in checks.TESTS if t.id in ids for n in t.needs}
        missing = [n for n, inst in (("gen", self.app.gen), ("sa", self.app.sa)) if n in needs and inst is None]
        if missing:
            names = {"gen": "signal generator", "sa": "spectrum analyzer"}
            r = QMessageBox.question(self, "Instruments", "Not connected: " + ", ".join(names[m] for m in missing)
                                     + ".\nTests needing them will be skipped. Continue?")
            if r != QMessageBox.Yes:
                return
        self.results = []
        self.table.setRowCount(0)
        self.overall.setText("RUNNING")
        self.overall.setStyleSheet("font-size: 16pt; font-weight: bold; padding: 8px; color: #1565c0")
        self.saved.setText("")
        self.app.set_busy(True)
        self.run_btn.setEnabled(False)
        self.abort_btn.setEnabled(True)
        self.log.appendPlainText(f"===== run on {self.app.current}: {', '.join(ids)}")
        self.worker = TestWorker(self.app, ids)
        self.worker.log.connect(self.log.appendPlainText)
        self.worker.progress.connect(self._progress)
        self.worker.result.connect(self._result)
        self.worker.spectrum.connect(self._spectrum)
        self.worker.need_setup.connect(self._need_setup)
        self.worker.done.connect(self._done)
        self.worker.start()

    def abort(self):
        if self.worker is not None:
            self.worker.abort_event.set()
            self.step.setText("aborting...")

    def _progress(self, frac, text):
        self.progress.setValue(int(frac * 1000))
        self.step.setText(text)

    def _spectrum(self, f, db, label):
        self.mon_curve.setData(f, db)
        self.mon_plot.setTitle(f"Last capture: {label}")

    def _need_setup(self, setup, text):
        box = QMessageBox(self)
        box.setWindowTitle("Change cabling")
        box.setIcon(QMessageBox.Information)
        box.setText(f"<b>{checks.SETUPS[setup]['title']}</b>")
        box.setInformativeText(text)
        cont = box.addButton("Continue", QMessageBox.AcceptRole)
        skip = box.addButton("Skip these tests", QMessageBox.RejectRole)
        ab = box.addButton("Abort run", QMessageBox.DestructiveRole)
        box.exec_()
        clicked = box.clickedButton()
        ans = "ok" if clicked is cont else "skip" if clicked is skip else "abort"
        if ans == "ok" and self.app.world is not None:
            self.app.world.setup = setup
        _ = ab
        self.worker.answer(ans)

    def _result(self, r):
        self.results.append(r)
        row = self.table.rowCount()
        self.table.insertRow(row)
        cells = [r["name"], (r["status"] or "").upper(), r.get("headline", ""), f"{r['duration_s']:.1f}"]
        for c, txt in enumerate(cells):
            it = QTableWidgetItem(txt)
            it.setBackground(status_tint(r["status"]))
            if c == 1:
                it.setForeground(status_color(r["status"]))
                f = it.font()
                f.setBold(True)
                it.setFont(f)
            self.table.setItem(row, c, it)
        self.table.resizeColumnToContents(0)
        self.table.selectRow(row)

    def _done(self, report, path):
        self.app.set_busy(False)
        self.run_btn.setEnabled(True)
        self.abort_btn.setEnabled(False)
        self.progress.setValue(1000)
        self.step.setText("done")
        if report is None:
            self.overall.setText("ERROR")
            return
        if self.note.text().strip() and path:
            from .. import config
            report["note"] = self.note.text().strip()
            config.save_json(path, report)
        ov = report["overall"]
        self.overall.setText(ov.upper() + (" (aborted)" if report.get("aborted") else ""))
        self.overall.setStyleSheet(f"font-size: 16pt; font-weight: bold; padding: 8px; color: white; "
                                   f"background: {STATUS_COLORS.get(ov, '#546e7a')}")
        self.saved.setText(f"Saved: {path}")
        self.log.appendPlainText(f"===== overall {ov.upper()}  saved {path}")

    # ------------------------------------------------------------------ detail
    def _show_detail(self):
        rows = self.table.selectionModel().selectedRows()
        if not rows:
            return
        r = self.results[rows[0].row()]
        mets = r["metrics"]
        self.metric_table.setRowCount(len(mets))
        for i, (k, m) in enumerate(mets.items()):
            vals = [k, fmt_value(m["value"]), m["unit"], m["status"], m.get("limit_text", "")]
            for c, v in enumerate(vals):
                it = QTableWidgetItem(str(v))
                if c == 3:
                    it.setForeground(status_color(m["status"]))
                self.metric_table.setItem(i, c, it)
        self.metric_table.resizeColumnsToContents()
        self.msgs.setPlainText("\n".join(f"[{m['level']}] {m['text']}" for m in r["messages"]))
        self._plot_points(r)

    def _plot_points(self, r):
        self.point_plot.clear()
        spec = PLOTS.get(r["id"])
        pts = r.get("points") or []
        if not spec or not pts:
            self.point_plot.setTitle("no plot for this test")
            return
        xk, xl, yks = spec
        self.point_plot.setTitle(r["name"])
        self.point_plot.setLabel("bottom", xl)
        scale = 1e6 if xk in ("freq_hz", "rate_hz") else 1.0
        for i, yk in enumerate(yks):
            xy = [(p[xk] / scale, p[yk]) for p in pts if p.get(yk) is not None and p.get(xk) is not None]
            if not xy:
                continue
            x, y = zip(*xy)
            self.point_plot.plot(x, y, pen=pg.mkPen(PEN_COLORS[i % 5], width=2), symbol="o", symbolSize=6,
                                 symbolBrush=PEN_COLORS[i % 5], name=yk)
