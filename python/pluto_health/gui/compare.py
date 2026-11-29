"""Compare tab: every unit side by side (latest result per test), fleet deviation, overlay plots."""
from __future__ import annotations

import os

import pyqtgraph as pg
from PyQt5.QtCore import Qt
from PyQt5.QtWidgets import (QAbstractItemView, QComboBox, QHBoxLayout, QHeaderView, QLabel, QPushButton,
                             QSplitter, QTableWidget, QTableWidgetItem, QVBoxLayout, QWidget)

from .. import compare, config
from .common import fmt_value, status_color, status_tint

UNIT_COLORS = ["#ffd54f", "#4fc3f7", "#81c784", "#ff8a65", "#ba68c8", "#f06292", "#aed581", "#90a4ae",
               "#fff176", "#4dd0e1"]


class CompareTab(QWidget):
    def __init__(self, app):
        super().__init__()
        self.app = app
        self.units = {}
        lay = QVBoxLayout(self)
        row = QHBoxLayout()
        bt = QPushButton("Refresh")
        bt.clicked.connect(self.refresh)
        row.addWidget(bt)
        bt = QPushButton("Open results folder")
        bt.clicked.connect(lambda: os.startfile(str(config.RESULTS_DIR)))
        row.addWidget(bt)
        self.summary = QLabel("")
        row.addWidget(self.summary, 1)
        lay.addLayout(row)

        split = QSplitter(Qt.Vertical)
        self.table = QTableWidget(0, 0)
        self.table.setEditTriggers(QAbstractItemView.NoEditTriggers)
        self.table.setSelectionBehavior(QAbstractItemView.SelectRows)
        split.addWidget(self.table)

        pw = QWidget()
        pl = QVBoxLayout(pw)
        pl.setContentsMargins(0, 0, 0, 0)
        self.curve_sel = QComboBox()
        for c in compare.CURVES:
            self.curve_sel.addItem(c[3], c)
        self.curve_sel.currentIndexChanged.connect(self.plot_curves)
        pl.addWidget(self.curve_sel)
        self.plot = pg.PlotWidget()
        self.plot.addLegend()
        self.plot.showGrid(x=True, y=True, alpha=0.3)
        self.plot.setLabel("bottom", "Frequency [MHz]")
        pl.addWidget(self.plot)
        split.addWidget(pw)
        split.setSizes([300, 400])
        lay.addWidget(split)
        self.refresh()

    def refresh(self):
        self.units = compare.merge_units(compare.load_reports())
        devs = compare.fleet_deviation(self.units, self.app.limits)
        dev_labels = [c[3] for c in compare.CURVES if c[4]]
        headers = ["Unit", "Overall", "Last run"] + [c[2] for c in compare.COLUMNS] + \
                  [f"vs fleet: {l.split('[')[0].strip()}" for l in dev_labels]
        self.table.setColumnCount(len(headers))
        self.table.setHorizontalHeaderLabels(headers)
        self.table.setRowCount(len(self.units))
        for r, (serial, u) in enumerate(sorted(self.units.items())):
            last = max((t["_started"] for t in u["tests"].values()), default="")
            cells = [(serial, None), (u["overall"].upper(), u["overall"]), (last.replace("T", " "), None)]
            for tid, met, _ in compare.COLUMNS:
                t = u["tests"].get(tid)
                m = t["metrics"].get(met) if t else None
                cells.append((fmt_value(m["value"]) if m else "", m["status"] if m else None))
            for lbl in dev_labels:
                d = devs.get(serial, {}).get(lbl)
                cells.append((f"{d[0]:.1f} dB" if d else "", d[1] if d else None))
            for c, (txt, st) in enumerate(cells):
                it = QTableWidgetItem(txt)
                if st:
                    it.setBackground(status_tint(st))
                    if c == 1:
                        it.setForeground(status_color(st))
                if c == 0:
                    it.setToolTip(u["device"].get("hw_model", ""))
                self.table.setItem(r, c, it)
        self.table.resizeColumnsToContents()
        self.table.horizontalHeader().setSectionResizeMode(QHeaderView.Interactive)
        n_bad = sum(1 for u in self.units.values() if u["overall"] in ("fail", "error"))
        self.summary.setText(f"{len(self.units)} units, {n_bad} failing.  Fleet deviation needs >= 3 units "
                             f"measured at the same frequencies (same bench mode).")
        self.plot_curves()

    def plot_curves(self):
        self.plot.clear()
        c = self.curve_sel.currentData()
        if not c:
            return
        tid, xk, yk, label, _ = c
        self.plot.setLabel("left", label)
        for i, (serial, u) in enumerate(sorted(self.units.items())):
            xs, ys = compare.curve(u, tid, xk, yk)
            if not xs:
                continue
            col = UNIT_COLORS[i % len(UNIT_COLORS)]
            self.plot.plot([x / 1e6 for x in xs], ys, pen=pg.mkPen(col, width=2), symbol="o", symbolSize=5,
                           symbolBrush=col, name=serial)
