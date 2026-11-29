"""Live tab: spectrum, waterfall, constellation and manual TX / generator control."""
from __future__ import annotations

import threading

import numpy as np
import pyqtgraph as pg
from PyQt5.QtCore import Qt, QThread, pyqtSignal
from PyQt5.QtWidgets import (QCheckBox, QComboBox, QDoubleSpinBox, QFormLayout, QGroupBox, QHBoxLayout,
                             QLabel, QMessageBox, QPushButton, QScrollArea, QSpinBox, QSplitter,
                             QVBoxLayout, QWidget)

from .. import dsp
from .common import decimate_max

WATERFALL_ROWS = 200
WATERFALL_COLS = 1024


class LiveWorker(QThread):
    frame = pyqtSignal(object)
    failed = pyqtSignal(str)

    def __init__(self, dev, fft, avg):
        super().__init__()
        self.dev = dev
        self.fft = fft
        self.avg = avg
        self._stop = threading.Event()

    def stop(self):
        self._stop.set()

    def run(self):
        n = self.fft * self.avg
        try:
            self.dev.rx_stream_open(n)
            try:
                while not self._stop.is_set():
                    z = self.dev.rx_stream_read()
                    fs = self.dev.sample_rate()
                    spec = dsp.spectrum(z, fs, self.fft, self.avg)
                    db = spec.db()
                    k = int(np.argmax(db))
                    self.frame.emit({"fs": fs, "db": db, "iq": z[:2048], "peak_f": spec.freq_of(k),
                                     "peak_db": float(db[k]), "rms_dbfs": dsp.db10(float(np.mean(np.abs(z) ** 2))),
                                     "clip": dsp.clip_fraction(z)})
            finally:
                self.dev.rx_stream_close()
        except Exception as e:
            self.failed.emit(str(e))


def _dspin(lo, hi, val, dec=3, step=1.0, suffix=""):
    s = QDoubleSpinBox()
    s.setRange(lo, hi)
    s.setDecimals(dec)
    s.setSingleStep(step)
    s.setValue(val)
    if suffix:
        s.setSuffix(suffix)
    s.setKeyboardTracking(False)
    return s


class LiveTab(QWidget):
    def __init__(self, app):
        super().__init__()
        self.app = app
        self.worker = None
        self.lo = 1000e6
        self.wf = np.full((WATERFALL_ROWS, WATERFALL_COLS), -140.0, dtype=np.float32)
        self.avg_db = None

        root = QHBoxLayout(self)
        ctl = QWidget()
        cl = QVBoxLayout(ctl)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(ctl)
        scroll.setFixedWidth(330)
        root.addWidget(scroll)

        # ---------------- RX
        rx = QGroupBox("Receiver")
        f = QFormLayout(rx)
        self.rx_lo = _dspin(70, 6000, 1000.0, 3, 1.0, " MHz")
        self.fs = _dspin(2.084, 61.44, 2.5, 3, 0.5, " MSPS")
        self.bw = _dspin(0.2, 56, 2.0, 3, 0.5, " MHz")
        self.gain_mode = QComboBox()
        self.gain_mode.addItems(["manual", "slow_attack", "fast_attack", "hybrid"])
        self.gain = QSpinBox()
        self.gain.setRange(-3, 73)
        self.gain.setValue(30)
        self.gain.setSuffix(" dB")
        self.fft = QComboBox()
        self.fft.addItems(["1024", "2048", "4096", "8192", "16384", "32768"])
        self.fft.setCurrentText("8192")
        self.avg = QSpinBox()
        self.avg.setRange(1, 16)
        self.avg.setValue(2)
        for lbl, w in (("RX LO", self.rx_lo), ("Sample rate", self.fs), ("RF bandwidth", self.bw),
                       ("Gain mode", self.gain_mode), ("Gain", self.gain), ("FFT size", self.fft),
                       ("Averages", self.avg)):
            f.addRow(lbl, w)
        self.start_btn = QPushButton("Start")
        self.start_btn.setCheckable(True)
        self.start_btn.toggled.connect(self._start_stop)
        f.addRow(self.start_btn)
        self.readout = QLabel("-")
        self.readout.setWordWrap(True)
        f.addRow(self.readout)
        cl.addWidget(rx)
        for w in (self.rx_lo, self.fs, self.bw, self.gain):
            w.valueChanged.connect(self._apply_rx)
        self.gain_mode.currentTextChanged.connect(self._apply_rx)
        self.fft.currentTextChanged.connect(self._restart)
        self.avg.valueChanged.connect(self._restart)

        # ---------------- TX
        tx = QGroupBox("Transmitter (CW tone)")
        f = QFormLayout(tx)
        self.tx_on = QCheckBox("Transmit tone")
        self.tx_lo = _dspin(70, 6000, 1000.0, 3, 1.0, " MHz")
        self.tx_off = _dspin(-1000, 1000, 250.0, 1, 10, " kHz")
        self.tx_amp = _dspin(-40, 0, -6.0, 1, 1, " dBFS")
        self.tx_att = _dspin(-89.75, 0, -20.0, 2, 1, " dB")
        for lbl, w in (("", self.tx_on), ("TX LO", self.tx_lo), ("Tone offset", self.tx_off),
                       ("Digital level", self.tx_amp), ("TX gain (atten)", self.tx_att)):
            f.addRow(lbl, w)
        warn = QLabel("Never connect TX directly to RX: use >= 30 dB attenuation.")
        warn.setWordWrap(True)
        warn.setStyleSheet("color: #c62828; font-size: 9pt")
        f.addRow(warn)
        cl.addWidget(tx)
        self.tx_on.toggled.connect(self._apply_tx)
        for w in (self.tx_lo, self.tx_off, self.tx_amp, self.tx_att):
            w.valueChanged.connect(self._apply_tx)

        # ---------------- generator
        gen = QGroupBox("Signal generator")
        f = QFormLayout(gen)
        self.gen_f = _dspin(0.01, 6000, 1000.3, 4, 1, " MHz")
        self.gen_l = _dspin(-140, 20, -60, 1, 1, " dBm")
        self.gen_on = QCheckBox("RF output on")
        self.gen_lbl = QLabel("not connected (Bench tab)")
        for lbl, w in (("Frequency", self.gen_f), ("Level", self.gen_l), ("", self.gen_on), ("", self.gen_lbl)):
            f.addRow(lbl, w)
        self.gen_f.valueChanged.connect(self._apply_gen)
        self.gen_l.valueChanged.connect(self._apply_gen)
        self.gen_on.toggled.connect(self._apply_gen)
        cl.addWidget(gen)
        self.gen_box = gen

        if app.sim:
            sb = QGroupBox("Simulator cabling")
            sl = QVBoxLayout(sb)
            self.sim_setup = QComboBox()
            self.sim_setup.addItems(["none", "gen_rx", "tx_rx", "tx_sa"])
            self.sim_setup.currentTextChanged.connect(lambda s: setattr(app.world, "setup", s))
            sl.addWidget(self.sim_setup)
            cl.addWidget(sb)
        cl.addStretch(1)

        # ---------------- plots
        split = QSplitter(Qt.Vertical)
        self.spec_plot = pg.PlotWidget(title="Spectrum")
        self.spec_plot.setLabel("bottom", "Frequency [MHz]")
        self.spec_plot.setLabel("left", "dBFS (per bin)")
        self.spec_plot.showGrid(x=True, y=True, alpha=0.3)
        self.spec_plot.setYRange(-140, 0)
        self.spec_curve = self.spec_plot.plot(pen=pg.mkPen("#ffd54f", width=1))
        self.peak_text = pg.TextItem(anchor=(0, 1), color="#ffffff")
        self.spec_plot.addItem(self.peak_text)
        split.addWidget(self.spec_plot)

        self.wf_plot = pg.PlotWidget(title="Waterfall")
        self.wf_img = pg.ImageItem()
        self.wf_img.setLookupTable(pg.colormap.get("viridis").getLookupTable(nPts=256))
        self.wf_plot.addItem(self.wf_img)
        self.wf_plot.setLabel("bottom", "Frequency [MHz]")
        self.wf_plot.hideAxis("left")
        split.addWidget(self.wf_plot)

        bottom = QSplitter(Qt.Horizontal)
        self.iq_plot = pg.PlotWidget(title="Constellation (auto-scaled)")
        self.iq_plot.setAspectLocked(True)
        self.iq_plot.enableAutoRange()
        self.iq_scatter = pg.ScatterPlotItem(size=2, pen=None, brush=pg.mkBrush(100, 200, 255, 120))
        self.iq_plot.addItem(self.iq_scatter)
        self.t_plot = pg.PlotWidget(title="Time (I / Q)")
        self.t_i = self.t_plot.plot(pen=pg.mkPen("#4fc3f7"))
        self.t_q = self.t_plot.plot(pen=pg.mkPen("#ff8a65"))
        self.t_plot.setYRange(-1, 1)
        bottom.addWidget(self.iq_plot)
        bottom.addWidget(self.t_plot)
        split.addWidget(bottom)
        split.setSizes([400, 250, 220])
        root.addWidget(split, 1)

        app.current_changed.connect(self._device_changed)
        app.instruments_changed.connect(self._instr_changed)
        app.busy_changed.connect(self._busy)
        self._instr_changed()

    # ------------------------------------------------------------------ control
    def _busy(self, busy):
        if busy:
            self.stop()
        self.setEnabled(not busy)

    def _device_changed(self):
        self.stop()
        dev = self.app.dev
        if dev is not None:
            lo_min, lo_max = dev.lo_range()
            for w in (self.rx_lo, self.tx_lo):
                w.setRange(lo_min / 1e6, lo_max / 1e6)

    def _instr_changed(self):
        g = self.app.gen
        self.gen_lbl.setText(g.idn()[:40] if g is not None else "not connected (Bench tab)")
        for w in (self.gen_f, self.gen_l, self.gen_on):
            w.setEnabled(g is not None)

    def _start_stop(self, on):
        if on:
            self.start()
        else:
            self.stop()

    def start(self):
        dev = self.app.dev
        if dev is None:
            QMessageBox.information(self, "Live", "Connect a Pluto first.")
            self.start_btn.setChecked(False)
            return
        try:
            self._apply_rx()
        except Exception as e:
            QMessageBox.warning(self, "Live", str(e))
            self.start_btn.setChecked(False)
            return
        self.avg_db = None
        self.worker = LiveWorker(dev, int(self.fft.currentText()), self.avg.value())
        self.worker.frame.connect(self._frame)
        self.worker.failed.connect(self._failed)
        self.worker.start()
        self.start_btn.setText("Stop")

    def stop(self):
        if self.worker is not None:
            self.worker.stop()
            self.worker.wait(3000)
            self.worker = None
        if self.start_btn.isChecked():
            self.start_btn.blockSignals(True)
            self.start_btn.setChecked(False)
            self.start_btn.blockSignals(False)
        self.start_btn.setText("Start")

    def _restart(self):
        if self.worker is not None:
            self.stop()
            self.start_btn.setChecked(True)

    def _failed(self, msg):
        self.stop()
        QMessageBox.warning(self, "Live view stopped", msg)

    def _apply_rx(self):
        dev = self.app.dev
        if dev is None:
            return
        try:
            dev.set_sample_rate(self.fs.value() * 1e6)
            dev.set_rf_bw(self.bw.value() * 1e6)
            self.lo = dev.set_rx_lo(self.rx_lo.value() * 1e6)
            dev.set_rx_gain(self.gain.value(), self.gain_mode.currentText())
            self.gain.setEnabled(self.gain_mode.currentText() == "manual")
        except Exception as e:
            self.readout.setText(f"<span style='color:#c62828'>{e}</span>")

    def _apply_tx(self):
        dev = self.app.dev
        if dev is None:
            return
        try:
            if not self.tx_on.isChecked():
                dev.tx_stop()
                dev.set_tx_atten(-89.75)
                return
            fs = dev.sample_rate()
            f = self.tx_off.value() * 1e3
            n = dsp.periodic_tone_length(abs(f), fs) if f else 8192
            dev.set_tx_lo(self.tx_lo.value() * 1e6)
            dev.set_tx_atten(self.tx_att.value())
            dev.tx_start(dsp.tone(n, f, fs, 10 ** (self.tx_amp.value() / 20)))
        except Exception as e:
            self.readout.setText(f"<span style='color:#c62828'>TX: {e}</span>")

    def _apply_gen(self):
        g = self.app.gen
        if g is None:
            return
        try:
            g.set_freq(self.gen_f.value() * 1e6)
            g.set_level(self.gen_l.value())
            g.output(self.gen_on.isChecked())
        except Exception as e:
            self.gen_lbl.setText(f"error: {e}")

    # ------------------------------------------------------------------ display
    def _frame(self, fr):
        db = fr["db"]
        if self.avg_db is None or len(self.avg_db) != len(db):
            self.avg_db = db
        else:
            self.avg_db = 0.5 * self.avg_db + 0.5 * db
        fs = fr["fs"]
        n = len(db)
        x = (self.lo + (np.arange(n) - n // 2) * fs / n) / 1e6
        self.spec_curve.setData(x, self.avg_db)
        pk_mhz = (self.lo + fr["peak_f"]) / 1e6
        self.peak_text.setText(f"peak {pk_mhz:.6f} MHz  {fr['peak_db']:.1f} dBFS")
        self.peak_text.setPos(pk_mhz, fr["peak_db"])
        row = decimate_max(db, WATERFALL_COLS)
        if len(row) < WATERFALL_COLS:
            row = np.interp(np.linspace(0, len(row) - 1, WATERFALL_COLS), np.arange(len(row)), row)
        self.wf = np.roll(self.wf, 1, axis=0)
        self.wf[0] = row
        self.wf_img.setImage(self.wf.T, autoLevels=False, levels=(-130, -20))
        self.wf_img.setRect(pg.QtCore.QRectF(x[0], 0, x[-1] - x[0], WATERFALL_ROWS))
        self.wf_plot.setXRange(x[0], x[-1], padding=0)
        iq = fr["iq"]
        self.iq_scatter.setData(iq.real[:1024], iq.imag[:1024])
        self.t_i.setData(iq.real[:512])
        self.t_q.setData(iq.imag[:512])
        clip = " <b style='color:#c62828'>CLIPPING</b>" if fr["clip"] > 1e-4 else ""
        self.readout.setText(f"Peak {pk_mhz:.6f} MHz, {fr['peak_db']:.1f} dBFS<br>"
                             f"RMS {fr['rms_dbfs']:.1f} dBFS{clip}")
