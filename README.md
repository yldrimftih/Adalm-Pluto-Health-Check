# Adalm-Pluto-Health-Check

Find out which of your ADALM-Pluto units are solid. Two GUIs run the same test suite:

| | Python | C/C++ |
|---|---|---|
| GUI | PyQt5 + pyqtgraph | Dear ImGui + ImPlot (GLFW/OpenGL) |
| Radio access | libiio via `pylibiio` | libiio C API, loaded at run time |
| Instruments | SCPI raw socket (port 5025) or PyVISA | SCPI raw socket (port 5025) |
| Entry point | `python python/run_gui.py` | `cpp/build/pluto_health_gui.exe` |
| Headless | `python -m pluto_health.cli` | `cpp/build/pluto_health_cli.exe` |

Both apps read the same `config/bench.json` and `config/limits.json` and write the same JSON
reports into `results/<serial>/`. The **Compare units** tab in either app ranks the whole fleet,
whichever app produced the results. Measurement maths and the report schema are specified in
[docs/TEST_SPEC.md](docs/TEST_SPEC.md).

Both apps have a `--sim` mode with three simulated units (two good, one weak), a simulated SMBV100B
and a simulated analyzer, so you can try everything without hardware.

## What gets tested

| Group (cabling) | Test | Catches |
|---|---|---|
| **No cabling** | Device identity | firmware version, AD9363 vs AD9364 ("hacked" 70 MHz–6 GHz) mode, serial |
| | Temperatures | overheating AD9361 / Zynq |
| | LO PLL lock sweep | RX/TX synthesizer not locking somewhere in the band (VCO lock registers + readback) |
| | Digital loopback | broken FPGA ↔ AD9361 data interface or DMA (TX→RX looped inside the AD9361) |
| | USB streaming integrity | dropped samples or low throughput at 2.5 / 4 / 6 MSPS (bad USB, cable or unit) |
| **Generator → RX** | RX frequency sweep | dead or weak bands (conversion gain), XO error in ppm, SNR, IQ image rejection, DC offset, spurs |
| | RX gain linearity | broken gain stages or LNA (0–70 dB steps) |
| | RX noise figure | degraded LNA / front end |
| **TX → pad → RX** | TX→RX loopback sweep | dead TX bands, TX image (quadrature cal), LO leakage, TX/RX synth disagreement |
| | TX attenuator linearity | broken TX attenuator steps |
| **TX → analyzer** | TX power & spurs | absolute output power, image, LO leakage, harmonics, XO ppm on an independent instrument |

## Bench setup

```
 (1) no cabling              (2) generator -> RX                       (3) self loopback                 (4) TX -> analyzer
 +-------+                   +----------+   cable + pad   +-------+    +-------+                         +-------+  cable  +----+
 | Pluto |  USB              | SMBV100B |----[ 30 dB ]--->|RX     |    |  TX o-+--[ >= 30 dB ]--+      | Pluto |-------->| SA |
 +-------+                   +----------+  loss: gen_to_rx| Pluto |    |       |  loss: tx_to_rx |      |  TX   |tx_to_sa +----+
                                  ^ LAN                   +-------+    |  RX o-+<----------------+      +-------+
                                  |                                    +-------+
```

- **Never connect Pluto TX directly to Pluto RX.** Use at least 30 dB of attenuation. The code
  also limits TX power into RX to −10 dB attenuation or lower, and generator power at the RX port
  to −10 dBm or lower (`safety` in `bench.json`).
- Enter your real cable/attenuator losses in **Bench → Path loss tables**. With the SMBV100B and the
  analyzer both connected, **Measure a path loss** fills a table automatically: connect
  generator → path → analyzer and press *Measure*.
- **SMBV100B:** give it an IP address and put that address in Bench → Signal generator (profile
  `rs_smbv100b`, port 5025). No VISA installation is needed.
- **Spectrum analyzer:** profiles `generic`, `rs_fsx` and `keysight_x`. For other models (Rigol,
  Siglent, ...) override any SCPI template in `bench.json → spectrum_analyzer.commands`, for
  example `{"peak": ":CALC:MARK1:PEAK:MAX"}`.
- **Over the air:** set *Mode* to `ota`. Absolute levels and NF are no longer judged. Keep antenna
  spacing and orientation identical for every unit and rely on the Compare view. Only transmit
  where you are allowed to (low power, ISM bands, or better: shielded or cabled).

## Recommended workflow for a pile of Plutos

1. Plug in one Pluto at a time, or several. They all share 192.168.2.1, so the apps use the `usb:x.y.z`
   URIs and identify units by serial. Put a sticker with the last 4 serial digits on each unit.
2. Run the **No RF cabling** group on every unit. This takes about 15 s per unit and catches dead data
   paths, PLL problems and USB issues.
3. Cable **generator → RX** and run that group on each unit, then **TX → pad → RX**, then
   **TX → analyzer**. You can run one group across all units before re-cabling. The Compare view
   merges the latest result of each test per unit.
4. Open **Compare units**. Read the PASS/WARN/FAIL columns first. Then use *vs fleet* (the deviation
   from the median of all units, judged against `fleet_dev_db`). The overlay plot (*RX conversion
   gain*, *TX power*, ...) shows a weak band at a glance.
5. Limits in `config/limits.json` are conservative starting values. Once you know your two or three
   best units, tighten them and press *Reload limits.json*.

## Python app

Requirements: Python 3.9+, the [ADI libiio Windows installer](https://github.com/analogdevicesinc/libiio/releases)
(already present on this PC: `libiio.dll` 0.26) and the PlutoSDR USB drivers.

```powershell
python -m pip install -r python/requirements.txt
```

```powershell
python python/run_gui.py --sim
```

```powershell
python python/run_gui.py
```

Headless, for scripting or a quick check:

```powershell
cd python; python -m pluto_health.cli --list
```

```powershell
cd python; python -m pluto_health.cli --uri usb:1.5.5 --tests info,temperature,pll,digital_loopback,stream
```

DSP self-test: `python python/tests/test_dsp.py`

## C++ app

Requirements: CMake ≥ 3.20, a C++17 compiler (tested with MinGW-w64 g++ 13 from Strawberry Perl
plus Ninja), Git and internet access on the first configure (GLFW, ImGui, ImPlot and nlohmann/json
are fetched). libiio is loaded at run time from `libiio.dll`, so no libiio SDK is needed to build.

```powershell
cmake -S cpp -B cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```powershell
cmake --build cpp/build
```

```powershell
cpp/build/pluto_health_gui.exe --sim
```

Other targets: `cpp/build/pluto_health_cli.exe` (same options as the Python CLI) and
`cpp/build/dsp_selftest.exe`. Run from the repository folder, or pass `--root <repo>`, so the apps
find `config/`.

## Files

```
config/bench.json        instruments, path losses, frequencies, levels, safety limits
config/limits.json       pass / warn / fail thresholds
docs/TEST_SPEC.md        measurement definitions + report schema (contract between both apps)
python/pluto_health/     dsp, device (libiio), instruments (SCPI), sim, checks, compare, cli, gui/
python/tests/test_dsp.py DSP self-test
cpp/src/                 dsp, pluto_iio, scpi, sim, checks, compare, cli, app (ImGui), main
results/<serial>/        one .json + .md report per run
```

## Known limits

- The `digital_loopback` and `stream` tests need the AD9361 debug attribute `loopback`, which
  standard Pluto firmware provides. If it is missing, those tests report an error.
- PLL lock is read from AD9361 registers 0x247/0x287. If register access is unavailable, the test
  falls back to LO readback and says so.
- The streaming result also depends on your PC and USB port. Compare units on the same port.
- Simulated results (`SIM000x-*`) only demonstrate the tool. Delete them from `results/` before
  comparing real units.
