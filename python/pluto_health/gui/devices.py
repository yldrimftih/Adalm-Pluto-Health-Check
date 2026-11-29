"""Left panel: scan / connect Plutos, show identity and temperatures."""
from __future__ import annotations

from PyQt5.QtCore import Qt, QTimer
from PyQt5.QtWidgets import (QGroupBox, QHBoxLayout, QLabel, QLineEdit, QListWidget, QListWidgetItem,
                             QMessageBox, QPlainTextEdit, QPushButton, QVBoxLayout, QWidget)


class DevicePanel(QWidget):
    def __init__(self, app):
        super().__init__()
        self.app = app
        lay = QVBoxLayout(self)

        box = QGroupBox("Plutos")
        b = QVBoxLayout(box)
        row = QHBoxLayout()
        self.scan_btn = QPushButton("Scan USB")
        self.scan_btn.clicked.connect(self.scan)
        row.addWidget(self.scan_btn)
        self.conn_btn = QPushButton("Connect")
        self.conn_btn.clicked.connect(self.connect_selected)
        row.addWidget(self.conn_btn)
        self.disc_btn = QPushButton("Disconnect")
        self.disc_btn.clicked.connect(self.disconnect_selected)
        row.addWidget(self.disc_btn)
        b.addLayout(row)
        self.list = QListWidget()
        self.list.itemDoubleClicked.connect(lambda _: self.connect_selected())
        b.addWidget(self.list)
        row = QHBoxLayout()
        self.uri_edit = QLineEdit()
        self.uri_edit.setPlaceholderText("manual URI, e.g. usb:1.5.5 or ip:192.168.2.1")
        row.addWidget(self.uri_edit)
        btn = QPushButton("Open")
        btn.clicked.connect(self.connect_manual)
        row.addWidget(btn)
        b.addLayout(row)
        hint = QLabel("Tip: several Plutos share 192.168.2.1, so use the usb: URIs. "
                      "Label each unit with the last digits of its serial.")
        hint.setWordWrap(True)
        hint.setStyleSheet("color: gray; font-size: 9pt")
        b.addWidget(hint)
        lay.addWidget(box)

        ibox = QGroupBox("Active unit")
        il = QVBoxLayout(ibox)
        self.info = QPlainTextEdit()
        self.info.setReadOnly(True)
        self.info.setMinimumHeight(220)
        il.addWidget(self.info)
        lay.addWidget(ibox, 1)

        app.devices_changed.connect(self.refresh_list)
        app.current_changed.connect(self.refresh_info)
        app.busy_changed.connect(self._busy)
        self.timer = QTimer(self)
        self.timer.timeout.connect(self.refresh_info)
        self.timer.start(5000)

    def _busy(self, busy):
        for w in (self.scan_btn, self.conn_btn, self.disc_btn, self.list):
            w.setEnabled(not busy)

    def scan(self):
        try:
            found = self.app.scan()
        except Exception as e:
            QMessageBox.warning(self, "Scan failed", str(e))
            return
        if not found:
            self.app.log.emit("no Pluto found on USB (check drivers / cable, or try a manual URI)")

    def refresh_list(self):
        cur = self.list.currentItem().data(Qt.UserRole) if self.list.currentItem() else None
        self.list.clear()
        uris = [d["uri"] for d in self.app.found]
        entries = list(self.app.found) + [{"uri": u, "serial": "", "description": "manual"}
                                         for u in self.app.connected if u not in uris]
        for d in entries:
            mark = "●" if d["uri"] in self.app.connected else "○"
            active = "  ◀ active" if d["uri"] == self.app.current else ""
            it = QListWidgetItem(f"{mark} {d['uri']}   {d.get('serial', '')}{active}")
            it.setData(Qt.UserRole, d["uri"])
            it.setToolTip(d.get("description", ""))
            self.list.addItem(it)
            if d["uri"] == cur:
                self.list.setCurrentItem(it)

    def _selected_uri(self):
        it = self.list.currentItem()
        return it.data(Qt.UserRole) if it else None

    def connect_selected(self):
        uri = self._selected_uri()
        if uri:
            self._connect(uri)

    def connect_manual(self):
        uri = self.uri_edit.text().strip()
        if uri:
            self._connect(uri)

    def _connect(self, uri):
        try:
            self.app.connect_device(uri)
        except Exception as e:
            QMessageBox.critical(self, "Connect failed", f"{uri}\n\n{e}")

    def disconnect_selected(self):
        uri = self._selected_uri() or self.app.current
        if uri:
            self.app.disconnect_device(uri)

    def refresh_info(self):
        dev = self.app.dev
        if dev is None:
            self.info.setPlainText("No unit connected.\n\nScan, then double-click a Pluto.")
            return
        if self.app.busy and not getattr(dev, "is_sim", False):
            return   # don't compete with a running test for the USB link
        try:
            info = self.app.session.get("info") or dev.info()
            self.app.session["info"] = info
            t = dev.temperatures()
        except Exception as e:
            self.info.setPlainText(f"{self.app.current}\n\nerror: {e}")
            return
        lines = [f"Serial:   {info.get('serial')}",
                 f"URI:      {info.get('uri')}",
                 f"Model:    {info.get('hw_model')}",
                 f"Firmware: {info.get('fw_version')}",
                 f"PHY:      {info.get('phy_model')}  -> {info.get('mode')}",
                 f"LO range: {info['lo_min_hz'] / 1e6:.0f} - {info['lo_max_hz'] / 1e6:.0f} MHz",
                 f"XO corr.: {info.get('xo_correction_hz')} Hz", ""]
        if t.get("ad9361_c") is not None:
            lines.append(f"AD9361:   {t['ad9361_c']:.1f} C")
        if t.get("zynq_c") is not None:
            lines.append(f"Zynq:     {t['zynq_c']:.1f} C")
        xo = self.app.session.get("xo_ppm")
        if xo is not None:
            lines.append(f"XO error: {xo:+.2f} ppm (from RX sweep)")
        self.info.setPlainText("\n".join(lines))
