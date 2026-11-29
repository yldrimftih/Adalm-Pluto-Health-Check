"""SCPI instruments over raw TCP (port 5025), optionally via PyVISA.

* Signal generator: R&S SMBV100B profile (works for most R&S SMx) + generic SCPI.
* Spectrum analyser: command templates per profile; override any template in
  bench.json -> spectrum_analyzer.commands.
Mirrors cpp/src/scpi.cpp.
"""
from __future__ import annotations

import socket
import time

GEN_PROFILES = {
    "rs_smbv100b": {
        "init": ["*CLS", ":SOUR1:FREQ:MODE CW", ":SOUR1:POW:MODE CW", ":SOUR1:IQ:STAT OFF"],
        "freq": ":SOUR1:FREQ:CW {hz:.3f}",
        "level": ":SOUR1:POW:LEV:IMM:AMPL {dbm:.2f}",
        "out_on": ":OUTP1:STAT ON",
        "out_off": ":OUTP1:STAT OFF",
    },
    "generic": {
        "init": ["*CLS"],
        "freq": ":FREQ {hz:.3f}",
        "level": ":POW {dbm:.2f}",
        "out_on": ":OUTP ON",
        "out_off": ":OUTP OFF",
    },
}

SA_PROFILES = {
    "generic": {
        "init": ["*CLS", ":INIT:CONT OFF", ":CALC:MARK1:STAT ON"],
        "center": ":SENS:FREQ:CENT {hz:.3f}",
        "span": ":SENS:FREQ:SPAN {hz:.3f}",
        "rbw": ":SENS:BWID:RES {hz:.3f}",
        "ref": ":DISP:WIND:TRAC:Y:RLEV {dbm:.2f}",
        "sweep": ":INIT:IMM;*OPC?",
        "peak": ":CALC:MARK1:MAX",
        "mark_x": ":CALC:MARK1:X?",
        "mark_y": ":CALC:MARK1:Y?",
        "cleanup": [":INIT:CONT ON"],
    },
}
SA_PROFILES["rs_fsx"] = dict(SA_PROFILES["generic"])
SA_PROFILES["keysight_x"] = dict(SA_PROFILES["generic"], init=["*CLS", ":INIT:CONT OFF", ":CALC:MARK1:MODE POS"])


class ScpiError(RuntimeError):
    pass


class TcpTransport:
    def __init__(self, host: str, port: int = 5025, timeout: float = 10.0):
        self.sock = socket.create_connection((host, int(port)), timeout=timeout)
        self.sock.settimeout(timeout)
        self._buf = b""

    def write(self, cmd: str):
        self.sock.sendall(cmd.encode("ascii") + b"\n")

    def read(self) -> str:
        while b"\n" not in self._buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ScpiError("connection closed by instrument")
            self._buf += chunk
        line, self._buf = self._buf.split(b"\n", 1)
        return line.decode("ascii", "replace").strip()

    def query(self, cmd: str) -> str:
        self.write(cmd)
        return self.read()

    def close(self):
        try:
            self.sock.close()
        except Exception:
            pass


class VisaTransport:
    def __init__(self, resource: str, timeout: float = 10.0):
        import pyvisa
        self.rm = pyvisa.ResourceManager()
        self.inst = self.rm.open_resource(resource)
        self.inst.timeout = int(timeout * 1000)
        self.inst.read_termination = "\n"
        self.inst.write_termination = "\n"

    def write(self, cmd):
        self.inst.write(cmd)

    def query(self, cmd):
        return self.inst.query(cmd).strip()

    def close(self):
        try:
            self.inst.close()
        except Exception:
            pass


def open_transport(address: str, port: int = 5025, timeout: float = 10.0):
    """'192.168.1.10' (raw socket) or a VISA resource string such as 'TCPIP::x::hislip0::INSTR'."""
    if "::" in address:
        return VisaTransport(address, timeout)
    host, _, p = address.partition(":")
    return TcpTransport(host, int(p) if p else int(port), timeout)


class _ScpiInstrument:
    def __init__(self, cfg: dict):
        self.cfg = cfg
        self.t = None
        self._idn = ""

    def connect(self):
        self.close()
        self.t = open_transport(self.cfg["address"], self.cfg.get("port", 5025))
        self._idn = self.t.query("*IDN?")
        return self._idn

    def idn(self):
        return self._idn

    def write(self, cmd):
        if self.t is None:
            raise ScpiError("instrument not connected")
        self.t.write(cmd)

    def query(self, cmd):
        if self.t is None:
            raise ScpiError("instrument not connected")
        return self.t.query(cmd)

    def opc(self):
        self.query("*OPC?")

    def drain_errors(self, limit=20):
        errs = []
        for _ in range(limit):
            try:
                e = self.query(":SYST:ERR?")
            except Exception:
                break
            if e.startswith("0") or e.startswith("+0"):
                break
            errs.append(e)
        return errs

    def close(self):
        if self.t is not None:
            self.t.close()
            self.t = None


class SignalGenerator(_ScpiInstrument):
    def __init__(self, cfg: dict):
        super().__init__(cfg)
        self.cmd = dict(GEN_PROFILES.get(cfg.get("profile", "generic"), GEN_PROFILES["generic"]))
        self.max_level = float(cfg.get("max_level_dbm", 10.0))
        self.max_freq = float(cfg.get("max_freq_hz", 3e9))

    def connect(self):
        idn = super().connect()
        for c in self.cmd["init"]:
            self.write(c)
        self.drain_errors()   # some init commands are optional on some models
        self.output(False)
        return idn

    def set_freq(self, hz: float):
        if hz > self.max_freq:
            raise ScpiError(f"{hz / 1e6:.3f} MHz above generator limit {self.max_freq / 1e6:.0f} MHz")
        self.write(self.cmd["freq"].format(hz=hz))
        self.opc()

    def set_level(self, dbm: float):
        if dbm > self.max_level:
            raise ScpiError(f"level {dbm:.1f} dBm above configured max {self.max_level:.1f} dBm")
        self.write(self.cmd["level"].format(dbm=dbm))
        self.opc()

    def output(self, on: bool):
        self.write(self.cmd["out_on"] if on else self.cmd["out_off"])
        self.opc()

    def close(self):
        try:
            if self.t is not None:
                self.output(False)
        except Exception:
            pass
        super().close()


class SpectrumAnalyzer(_ScpiInstrument):
    def __init__(self, cfg: dict):
        super().__init__(cfg)
        cmd = dict(SA_PROFILES.get(cfg.get("profile", "generic"), SA_PROFILES["generic"]))
        cmd.update(cfg.get("commands") or {})
        self.cmd = cmd
        self.max_freq = float(cfg.get("max_freq_hz", 3e9))

    def connect(self):
        idn = super().connect()
        for c in self.cmd["init"]:
            self.write(c)
        self.drain_errors()
        return idn

    def measure_peak(self, center, span, rbw, ref_level=None):
        """Single sweep, peak search, return (marker_freq_hz, marker_level_dbm)."""
        c = self.cmd
        if ref_level is None:
            ref_level = self.cfg.get("ref_level_dbm", 10.0)
        self.write(c["ref"].format(dbm=ref_level))
        self.write(c["center"].format(hz=center))
        self.write(c["span"].format(hz=span))
        self.write(c["rbw"].format(hz=rbw))
        if c["sweep"].rstrip().endswith("?"):
            self.query(c["sweep"])
        else:
            self.write(c["sweep"])
            time.sleep(0.2)
        self.write(c["peak"])
        x = float(self.query(c["mark_x"]))
        y = float(self.query(c["mark_y"]))
        return x, y

    def close(self):
        try:
            if self.t is not None:
                for cmd in self.cmd.get("cleanup", []):
                    self.write(cmd)
        except Exception:
            pass
        super().close()
