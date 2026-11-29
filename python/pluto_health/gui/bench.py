"""Bench tab: instruments, measurement mode, path-loss tables and path-loss calibration."""
from __future__ import annotations

import os
import threading

from PyQt5.QtCore import QThread, pyqtSignal
from PyQt5.QtWidgets import (QCheckBox, QComboBox, QDoubleSpinBox, QFormLayout, QGridLayout, QGroupBox,
                             QHBoxLayout, QLabel, QLineEdit, QMessageBox, QPlainTextEdit, QPushButton,
                             QSpinBox, QVBoxLayout, QWidget)

from .. import config
from ..instruments import GEN_PROFILES, SA_PROFILES

LOSS_PATHS = [("gen_to_rx", "Generator -> Pluto RX"), ("tx_to_rx", "Pluto TX -> Pluto RX (loopback pad)"),
              ("tx_to_sa", "Pluto TX -> analyzer")]


def table_to_text(tbl):
    if isinstance(tbl, (int, float)):
        return f"0 {tbl}"
    return "\n".join(f"{f / 1e6:g} {l:g}" for f, l in tbl or [])


def text_to_table(text):
    out = []
    for line in text.splitlines():
        parts = line.replace(",", " ").split()
        if len(parts) >= 2:
            out.append([float(parts[0]) * 1e6, float(parts[1])])
    return sorted(out)


class LossCalWorker(QThread):
    point = pyqtSignal(float, float)
    finished_ok = pyqtSignal(object)
    failed = pyqtSignal(str)

    def __init__(self, gen, sa, freqs, level):
        super().__init__()
        self.gen, self.sa, self.freqs, self.level = gen, sa, freqs, level
        self.stop = threading.Event()

    def run(self):
        table = []
        try:
            self.gen.set_level(self.level)
            self.gen.output(True)
            for f in self.freqs:
                if self.stop.is_set():
                    break
                self.gen.set_freq(f)
                fm, pm = self.sa.measure_peak(f, 50e3, 1e3)
                loss = self.level - pm
                table.append([f, round(loss, 2)])
                self.point.emit(f, loss)
            self.finished_ok.emit(table)
        except Exception as e:
            self.failed.emit(str(e))
        finally:
            try:
                self.gen.output(False)
            except Exception:
                pass


class BenchTab(QWidget):
    def __init__(self, app):
        super().__init__()
        self.app = app
        self.cal_worker = None
        b = app.bench
        root = QGridLayout(self)

        # ---------------- mode
        mode = QGroupBox("Measurement mode")
        ml = QFormLayout(mode)
        self.mode = QComboBox()
        self.mode.addItems(["conducted", "ota"])
        self.mode.setCurrentText(b.get("mode", "conducted"))
        ml.addRow("Mode", self.mode)
        lbl = QLabel("conducted: cables + attenuators, absolute numbers are judged.\n"
                     "ota: antennas; absolute levels / NF are not judged, compare units against each other "
                     "with identical geometry.")
        lbl.setWordWrap(True)
        lbl.setStyleSheet("color: gray")
        ml.addRow(lbl)
        root.addWidget(mode, 0, 0)

        # ---------------- generator
        g = b["signal_generator"]
        gen = QGroupBox("Signal generator (SCPI)")
        gl = QFormLayout(gen)
        self.g_en = QCheckBox("enabled")
        self.g_en.setChecked(bool(g.get("enabled", True)))
        self.g_prof = QComboBox()
        self.g_prof.addItems(list(GEN_PROFILES))
        self.g_prof.setCurrentText(g.get("profile", "rs_smbv100b"))
        self.g_addr = QLineEdit(g.get("address", ""))
        self.g_addr.setToolTip("IP address (raw SCPI socket) or a VISA resource string")
        self.g_port = QSpinBox()
        self.g_port.setRange(1, 65535)
        self.g_port.setValue(int(g.get("port", 5025)))
        self.g_fmax = QDoubleSpinBox()
        self.g_fmax.setRange(1, 100000)
        self.g_fmax.setSuffix(" MHz")
        self.g_fmax.setValue(g.get("max_freq_hz", 3e9) / 1e6)
        self.g_lmax = QDoubleSpinBox()
        self.g_lmax.setRange(-140, 30)
        self.g_lmax.setSuffix(" dBm")
        self.g_lmax.setValue(g.get("max_level_dbm", 10))
        for l, w in (("", self.g_en), ("Profile", self.g_prof), ("Address", self.g_addr), ("Port", self.g_port),
                     ("Max frequency", self.g_fmax), ("Max level", self.g_lmax)):
            gl.addRow(l, w)
        row = QHBoxLayout()
        bt = QPushButton("Connect")
        bt.clicked.connect(self.connect_gen)
        row.addWidget(bt)
        bt = QPushButton("Disconnect")
        bt.clicked.connect(app.disconnect_gen)
        row.addWidget(bt)
        gl.addRow(row)
        self.g_status = QLabel("not connected")
        self.g_status.setWordWrap(True)
        gl.addRow(self.g_status)
        root.addWidget(gen, 1, 0)

        # ---------------- analyzer
        s = b["spectrum_analyzer"]
        sa = QGroupBox("Spectrum analyzer (SCPI)")
        sl = QFormLayout(sa)
        self.s_en = QCheckBox("enabled")
        self.s_en.setChecked(bool(s.get("enabled", False)))
        self.s_prof = QComboBox()
        self.s_prof.addItems(list(SA_PROFILES))
        self.s_prof.setCurrentText(s.get("profile", "generic"))
        self.s_addr = QLineEdit(s.get("address", ""))
        self.s_port = QSpinBox()
        self.s_port.setRange(1, 65535)
        self.s_port.setValue(int(s.get("port", 5025)))
        self.s_fmax = QDoubleSpinBox()
        self.s_fmax.setRange(1, 100000)
        self.s_fmax.setSuffix(" MHz")
        self.s_fmax.setValue(s.get("max_freq_hz", 3e9) / 1e6)
        self.s_ref = QDoubleSpinBox()
        self.s_ref.setRange(-80, 40)
        self.s_ref.setSuffix(" dBm")
        self.s_ref.setValue(s.get("ref_level_dbm", 10))
        for l, w in (("", self.s_en), ("Profile", self.s_prof), ("Address", self.s_addr), ("Port", self.s_port),
                     ("Max frequency", self.s_fmax), ("Ref level", self.s_ref)):
            sl.addRow(l, w)
        row = QHBoxLayout()
        bt = QPushButton("Connect")
        bt.clicked.connect(self.connect_sa)
        row.addWidget(bt)
        bt = QPushButton("Disconnect")
        bt.clicked.connect(app.disconnect_sa)
        row.addWidget(bt)
        sl.addRow(row)
        self.s_status = QLabel("not connected")
        self.s_status.setWordWrap(True)
        sl.addRow(self.s_status)
        note = QLabel("Other analyzers: override any SCPI template in bench.json -> spectrum_analyzer.commands.")
        note.setWordWrap(True)
        note.setStyleSheet("color: gray")
        sl.addRow(note)
        root.addWidget(sa, 2, 0)

        # ---------------- losses
        lb = QGroupBox("Path loss tables  (one 'MHz  dB' pair per line, interpolated)")
        ll = QGridLayout(lb)
        self.loss_edits = {}
        for i, (key, title) in enumerate(LOSS_PATHS):
            ll.addWidget(QLabel(title), 0, i)
            e = QPlainTextEdit(table_to_text(b["losses_db"].get(key)))
            self.loss_edits[key] = e
            ll.addWidget(e, 1, i)
        root.addWidget(lb, 0, 1, 2, 1)

        # ---------------- loss calibration
        cb = QGroupBox("Measure a path loss:  generator -> path under test -> analyzer")
        cl = QFormLayout(cb)
        self.cal_path = QComboBox()
        for key, title in LOSS_PATHS:
            self.cal_path.addItem(title, key)
        self.cal_freqs = QLineEdit("100 350 750 1000 1500 2000 2500 2990")
        self.cal_level = QDoubleSpinBox()
        self.cal_level.setRange(-60, 10)
        self.cal_level.setValue(-10)
        self.cal_level.setSuffix(" dBm")
        self.cal_btn = QPushButton("Measure")
        self.cal_btn.clicked.connect(self.run_cal)
        self.cal_out = QLabel("")
        self.cal_out.setWordWrap(True)
        cl.addRow("Fill table", self.cal_path)
        cl.addRow("Frequencies [MHz]", self.cal_freqs)
        cl.addRow("Generator level", self.cal_level)
        cl.addRow(self.cal_btn)
        cl.addRow(self.cal_out)
        root.addWidget(cb, 2, 1)

        # ---------------- save
        row = QHBoxLayout()
        bt = QPushButton("Apply && save bench.json")
        bt.setStyleSheet("font-weight: bold; padding: 6px")
        bt.clicked.connect(self.save)
        row.addWidget(bt)
        bt = QPushButton("Reload limits.json")
        bt.clicked.connect(self.reload_limits)
        row.addWidget(bt)
        bt = QPushButton("Open config folder")
        bt.clicked.connect(lambda: os.startfile(str(config.CONFIG_DIR)))
        row.addWidget(bt)
        row.addStretch(1)
        root.addLayout(row, 3, 0, 1, 2)
        root.setColumnStretch(1, 1)
        app.instruments_changed.connect(self._instr_changed)

    # ------------------------------------------------------------------ apply
    def apply(self):
        b = self.app.bench
        b["mode"] = self.mode.currentText()
        g = b["signal_generator"]
        g.update(enabled=self.g_en.isChecked(), profile=self.g_prof.currentText(), address=self.g_addr.text().strip(),
                 port=self.g_port.value(), max_freq_hz=self.g_fmax.value() * 1e6, max_level_dbm=self.g_lmax.value())
        s = b["spectrum_analyzer"]
        s.update(enabled=self.s_en.isChecked(), profile=self.s_prof.currentText(), address=self.s_addr.text().strip(),
                 port=self.s_port.value(), max_freq_hz=self.s_fmax.value() * 1e6, ref_level_dbm=self.s_ref.value())
        for key, e in self.loss_edits.items():
            b["losses_db"][key] = text_to_table(e.toPlainText())

    def save(self):
        try:
            self.apply()
            config.save_json(config.BENCH_FILE, self.app.bench)
            self.app.log.emit(f"saved {config.BENCH_FILE}")
            QMessageBox.information(self, "Bench", f"Saved {config.BENCH_FILE}")
        except Exception as e:
            QMessageBox.critical(self, "Bench", str(e))

    def reload_limits(self):
        self.app.limits.clear()
        self.app.limits.update(config.load_limits())
        self.app.log.emit(f"reloaded {config.LIMITS_FILE}")

    def connect_gen(self):
        self.apply()
        try:
            self.g_status.setText(self.app.connect_gen())
        except Exception as e:
            self.g_status.setText(f"<span style='color:#c62828'>{e}</span>")

    def connect_sa(self):
        self.apply()
        try:
            self.s_status.setText(self.app.connect_sa())
        except Exception as e:
            self.s_status.setText(f"<span style='color:#c62828'>{e}</span>")

    def _instr_changed(self):
        self.g_status.setText(self.app.gen.idn() if self.app.gen is not None else "not connected")
        self.s_status.setText(self.app.sa.idn() if self.app.sa is not None else "not connected")

    # ------------------------------------------------------------------ path-loss calibration
    def run_cal(self):
        if self.app.gen is None or self.app.sa is None:
            QMessageBox.information(self, "Path loss", "Connect both the generator and the analyzer first.")
            return
        try:
            freqs = [float(x) * 1e6 for x in self.cal_freqs.text().replace(",", " ").split()]
        except ValueError:
            QMessageBox.warning(self, "Path loss", "Frequencies must be numbers in MHz.")
            return
        r = QMessageBox.question(self, "Path loss",
                                 f"Connect: generator -> [{self.cal_path.currentText()}] -> analyzer input.\n\n"
                                 f"The generator will output {self.cal_level.value():.1f} dBm. Continue?")
        if r != QMessageBox.Yes:
            return
        if self.app.world is not None:
            self.app.world.setup = "gen_sa"
        self.cal_btn.setEnabled(False)
        self.cal_out.setText("measuring...")
        self.cal_worker = LossCalWorker(self.app.gen, self.app.sa, freqs, self.cal_level.value())
        self.cal_worker.point.connect(lambda f, l: self.cal_out.setText(f"{f / 1e6:.1f} MHz: {l:.2f} dB"))
        self.cal_worker.finished_ok.connect(self._cal_done)
        self.cal_worker.failed.connect(self._cal_failed)
        self.cal_worker.start()

    def _cal_done(self, table):
        self.cal_btn.setEnabled(True)
        key = self.cal_path.currentData()
        self.loss_edits[key].setPlainText(table_to_text(table))
        self.cal_out.setText(f"filled '{key}' with {len(table)} points - press 'Apply & save' to keep it")

    def _cal_failed(self, msg):
        self.cal_btn.setEnabled(True)
        self.cal_out.setText(f"<span style='color:#c62828'>{msg}</span>")
