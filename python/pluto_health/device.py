"""ADALM-Pluto access through libiio (pylibiio). Mirrors cpp/src/pluto_iio.cpp.

Several Plutos all default to ip:192.168.2.1, so units are addressed by their
``usb:x.y.z`` URI and identified by serial number.
"""
from __future__ import annotations

import re
import threading
import time

import numpy as np

RX_FULL_SCALE = 2048.0     # 12-bit ADC, LSB-aligned in int16
TX_FULL_SCALE = 32768.0    # 12-bit DAC, MSB-aligned in int16
TX_ATTEN_MIN = -89.75

REG_RX_VCO_LOCK = 0x247    # AD9361 Rx synth: bit1 = VCO lock
REG_TX_VCO_LOCK = 0x287    # AD9361 Tx synth: bit1 = VCO lock
VCO_LOCK_BIT = 0x02


def _iio():
    import iio  # imported lazily so the simulator works without libiio
    return iio


def scan():
    """List attached Plutos as dicts {uri, description, serial}."""
    try:
        ctxs = _iio().scan_contexts()
    except Exception:
        return []
    out = []
    for uri, desc in ctxs.items():
        if not any(s in desc for s in ("PlutoSDR", "ADALM", "Pluto")):
            continue
        m = re.search(r"serial=([0-9A-Za-z]+)", desc)
        out.append({"uri": uri, "description": desc, "serial": m.group(1) if m else ""})
    return sorted(out, key=lambda d: d["uri"])


def _parse_range(text):
    nums = [float(x) for x in re.findall(r"-?\d+(?:\.\d+)?", text or "")]
    if len(nums) >= 3:
        return nums[0], nums[2]
    if len(nums) == 2:
        return nums[0], nums[1]
    return None


def _first_float(text):
    m = re.search(r"-?\d+(?:\.\d+)?", text or "")
    return float(m.group(0)) if m else float("nan")


class Pluto:
    """One ADALM-Pluto. All methods are thread-safe (one RLock per unit)."""

    is_sim = False

    def __init__(self, uri: str, timeout_ms: int = 5000):
        iio = _iio()
        self.uri = uri
        self.lock = threading.RLock()
        self.ctx = iio.Context(uri)
        try:
            self.ctx.set_timeout(timeout_ms)
        except Exception:
            pass
        self.phy = self._dev("ad9361-phy")
        self.rxdev = self._dev("cf-ad9361-lpc")
        self.txdev = self._dev("cf-ad9361-dds-core-lpc")
        self._rx_lo = self.phy.find_channel("altvoltage0", True)
        self._tx_lo = self.phy.find_channel("altvoltage1", True)
        self._rx_phy = self.phy.find_channel("voltage0", False)
        self._tx_phy = self.phy.find_channel("voltage0", True)
        self._rx_i = self.rxdev.find_channel("voltage0", False)
        self._rx_q = self.rxdev.find_channel("voltage1", False)
        self._tx_i = self.txdev.find_channel("voltage0", True)
        self._tx_q = self.txdev.find_channel("voltage1", True)
        self._rxbuf = None
        self._txbuf = None
        self._cache = {}
        self._disable_dds()
        self.set_tx_atten(TX_ATTEN_MIN)

    # ------------------------------------------------------------------ basics
    def _dev(self, name):
        d = self.ctx.find_device(name)
        if d is None:
            raise RuntimeError(f"{self.uri}: device '{name}' not found - is this a Pluto?")
        return d

    @staticmethod
    def _get(ch, attr):
        return ch.attrs[attr].value

    @staticmethod
    def _set(ch, attr, value):
        ch.attrs[attr].value = str(value)

    def _disable_dds(self):
        for ch in self.txdev.channels:
            if ch.output and ch.id.startswith("altvoltage") and "raw" in ch.attrs:
                try:
                    ch.attrs["raw"].value = "0"
                except Exception:
                    pass

    def close(self):
        with self.lock:
            try:
                self.tx_stop()
                self.rx_stream_close()
                self.set_loopback(0)
                self.set_tx_atten(TX_ATTEN_MIN)
            except Exception:
                pass
            self.ctx = None

    # ------------------------------------------------------------------ info
    def info(self) -> dict:
        with self.lock:
            a = dict(self.ctx.attrs)
            lo = self.lo_range()
            d = {
                "uri": self.uri,
                "serial": a.get("hw_serial") or a.get("usb,serial", ""),
                "hw_model": a.get("hw_model", ""),
                "hw_model_variant": a.get("hw_model_variant", ""),
                "fw_version": a.get("fw_version", ""),
                "phy_model": a.get("ad9361-phy,model", ""),
                "kernel": a.get("local,kernel", ""),
                "libiio_backend": self.ctx.name,
                "lo_min_hz": lo[0],
                "lo_max_hz": lo[1],
            }
            try:
                d["xo_correction_hz"] = float(self.phy.attrs["xo_correction"].value)
            except Exception:
                xo = a.get("ad9361-phy,xo_correction")
                d["xo_correction_hz"] = float(xo) if xo else None
            d["mode"] = "AD9364 (70 MHz-6 GHz)" if lo[1] > 3.9e9 else "AD9363 (325 MHz-3.8 GHz)"
            return d

    def temperatures(self) -> dict:
        out = {"ad9361_c": None, "zynq_c": None}
        with self.lock:
            try:
                ch = self.phy.find_channel("temp0", False)
                out["ad9361_c"] = float(self._get(ch, "input")) / 1000.0
            except Exception:
                pass
            try:
                x = self.ctx.find_device("xadc")
                ch = x.find_channel("temp0", False)
                raw = float(self._get(ch, "raw"))
                off = float(self._get(ch, "offset"))
                scale = float(self._get(ch, "scale"))
                out["zynq_c"] = (raw + off) * scale / 1000.0
            except Exception:
                pass
        return out

    def lo_range(self):
        with self.lock:
            try:
                r = _parse_range(self._get(self._rx_lo, "frequency_available"))
                if r:
                    return r
            except Exception:
                pass
            return (325e6, 3.8e9)

    def rx_gain_range(self):
        with self.lock:
            try:
                r = _parse_range(self._get(self._rx_phy, "hardwaregain_available"))
                if r:
                    return r
            except Exception:
                pass
            return (0.0, 71.0)

    # ------------------------------------------------------------------ settings
    def set_sample_rate(self, fs: float) -> float:
        with self.lock:
            fs = int(round(fs))
            if self._cache.get("fs") != fs:
                self._set(self._rx_phy, "sampling_frequency", fs)
                try:
                    self._set(self._tx_phy, "sampling_frequency", fs)
                except Exception:
                    pass
                self._cache["fs"] = fs
            return self.sample_rate()

    def sample_rate(self) -> float:
        with self.lock:
            return _first_float(self._get(self._rx_phy, "sampling_frequency"))

    def set_rf_bw(self, bw: float):
        with self.lock:
            bw = int(round(bw))
            if self._cache.get("bw") != bw:
                self._set(self._rx_phy, "rf_bandwidth", bw)
                try:
                    self._set(self._tx_phy, "rf_bandwidth", bw)
                except Exception:
                    pass
                self._cache["bw"] = bw

    def set_rx_lo(self, f: float) -> float:
        with self.lock:
            self._set(self._rx_lo, "frequency", int(round(f)))
            return self.rx_lo()

    def rx_lo(self) -> float:
        with self.lock:
            return _first_float(self._get(self._rx_lo, "frequency"))

    def set_tx_lo(self, f: float) -> float:
        with self.lock:
            self._set(self._tx_lo, "frequency", int(round(f)))
            return self.tx_lo()

    def tx_lo(self) -> float:
        with self.lock:
            return _first_float(self._get(self._tx_lo, "frequency"))

    def set_rx_gain(self, gain_db: float, mode: str = "manual") -> float:
        with self.lock:
            self._set(self._rx_phy, "gain_control_mode", mode)
            if mode == "manual":
                self._set(self._rx_phy, "hardwaregain", int(round(gain_db)))
            return self.rx_gain()

    def rx_gain(self) -> float:
        with self.lock:
            return _first_float(self._get(self._rx_phy, "hardwaregain"))

    def set_tx_atten(self, atten_db: float) -> float:
        """TX 'hardwaregain' in dB, 0 (max power) .. -89.75, 0.25 dB steps."""
        with self.lock:
            a = max(TX_ATTEN_MIN, min(0.0, round(atten_db * 4) / 4))
            self._set(self._tx_phy, "hardwaregain", f"{a:.2f}")
            return a

    def pll_lock(self):
        """(rx_locked, tx_locked) from AD9361 registers, None if not readable."""
        with self.lock:
            try:
                rx = bool(self.phy.reg_read(REG_RX_VCO_LOCK) & VCO_LOCK_BIT)
                tx = bool(self.phy.reg_read(REG_TX_VCO_LOCK) & VCO_LOCK_BIT)
                return rx, tx
            except Exception:
                return None, None

    def set_loopback(self, mode: int):
        """AD9361 BIST loopback: 0 off, 1 digital TX->RX inside the AD9361."""
        with self.lock:
            self.phy.debug_attrs["loopback"].value = str(int(mode))

    # ------------------------------------------------------------------ RX data
    def _rx_enable(self):
        self._rx_i.enabled = True
        self._rx_q.enabled = True

    @staticmethod
    def _to_iq(raw: bytes) -> np.ndarray:
        s = np.frombuffer(raw, dtype=np.int16).astype(np.float32)
        return (s[0::2] + 1j * s[1::2]).astype(np.complex64) / RX_FULL_SCALE

    def rx_capture(self, n: int) -> np.ndarray:
        """Fresh capture of n samples (new buffer, so no stale data after a retune)."""
        iio = _iio()
        with self.lock:
            if self._rxbuf is not None:
                raise RuntimeError("RX stream is open (live view running?)")
            self._rx_enable()
            buf = iio.Buffer(self.rxdev, int(n), False)
            try:
                buf.refill()
                raw = buf.read()
            finally:
                del buf
            return self._to_iq(raw)

    def rx_stream_open(self, block: int, kernel_buffers: int = 4):
        iio = _iio()
        with self.lock:
            self.rx_stream_close()
            self._rx_enable()
            try:
                self.rxdev.set_kernel_buffers_count(kernel_buffers)
            except Exception:
                pass
            self._rxbuf = iio.Buffer(self.rxdev, int(block), False)

    def rx_stream_read(self) -> np.ndarray:
        with self.lock:
            if self._rxbuf is None:
                raise RuntimeError("RX stream not open")
            self._rxbuf.refill()
            return self._to_iq(self._rxbuf.read())

    def rx_stream_close(self):
        with self.lock:
            self._rxbuf = None

    # ------------------------------------------------------------------ TX data
    def tx_start(self, iq: np.ndarray):
        """Transmit iq (normalised to 1.0 = full scale) as a cyclic buffer."""
        iio = _iio()
        with self.lock:
            self.tx_stop()
            self._disable_dds()
            self._tx_i.enabled = True
            self._tx_q.enabled = True
            data = np.empty(2 * len(iq), dtype=np.int16)
            data[0::2] = np.clip(np.round(np.real(iq) * TX_FULL_SCALE), -32768, 32767)
            data[1::2] = np.clip(np.round(np.imag(iq) * TX_FULL_SCALE), -32768, 32767)
            self._txbuf = iio.Buffer(self.txdev, len(iq), True)
            self._txbuf.write(bytearray(data.tobytes()))
            self._txbuf.push()

    def tx_stop(self):
        with self.lock:
            self._txbuf = None

    @property
    def tx_active(self) -> bool:
        return self._txbuf is not None
