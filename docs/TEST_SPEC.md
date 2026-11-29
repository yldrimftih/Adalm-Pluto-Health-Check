# Test specification

This is the contract between the two implementations (`python/pluto_health/*` and `cpp/src/*`).
Both read `config/bench.json` and `config/limits.json` and write the same result schema, so
results from either app can be compared side by side.

## 1. Measurement DSP (`dsp.py` / `dsp.cpp`)

| Item | Definition |
|---|---|
| Sample scaling | complex, `1.0` = digital full scale. RX: `int16 / 2048` (12-bit ADC, LSB aligned). TX: `int16 / 32768` (12-bit DAC, MSB aligned). |
| Window | 4-term Blackman-Harris (`0.35875, 0.48829, 0.14128, 0.01168`), periodic. ENBW = N·Σw²/(Σw)² ≈ 2.004 bins. |
| Spectrum | `averages` non-overlapping segments of `fft_size`, power-averaged, normalised by (Σw)², fft-shifted (DC at index N/2). A bin-centred tone of amplitude A reads A². |
| Component power | sum of ±6 bins around the peak, minus 13 × mean noise per bin, divided by ENBW. Values below 2·noise/ENBW are reported as that floor and flagged *noise-limited*. |
| Noise | mean bin power over \|f\| ≤ 0.4·fs, excluding ±8 bins around the tone, its image, DC and any extra frequencies. Density: `noise_bin · N / (ENBW · fs)` → dBFS/Hz. |
| Local noise | the same, restricted to ±100 kHz around the tone (used for NF). |
| SNR | tone power / (noise density × 0.8·fs). |
| Tone frequency | peak bin + parabolic interpolation on dB values. |
| Spectral inversion | if the mirror window (−f) holds > 4× the power of the expected window, the result is flagged *inverted*. |
| SFDR | strongest single bin (minus noise) at least 10 kHz from the tone, image, DC and extra frequencies. |
| Clipping | fraction of samples with max(\|I\|,\|Q\|) ≥ 0.98; "clipped" if > 1e-4. |
| Drops | stream of a clean tone with phase step 2π·K/N (K = 1229, N = 12289, N prime); a sample whose phase step deviates by more than 0.3 rad counts as a jump event. |

## 2. Cabling setups

| Setup | Conducted | OTA |
|---|---|---|
| `none` | nothing connected (terminations optional) | – |
| `gen_rx` | SMBV100B → cable/attenuator (`losses_db.gen_to_rx`) → Pluto RX | antennas, fixed geometry |
| `tx_rx` | Pluto TX → **≥ 30 dB attenuator** (`losses_db.tx_to_rx`) → same Pluto RX | antennas on TX and RX |
| `tx_sa` | Pluto TX → cable (`losses_db.tx_to_sa`) → analyzer | antennas |

The runner runs groups in this order and prompts the operator before each group (except `none`).

Safety rules built into the code:

- The generator level is clamped so that at most `safety.max_rx_input_dbm` (default −10 dBm) reaches the RX port. The generator's `max_level_dbm` is enforced too.
- In conducted mode the TX attenuation into the RX is never above `safety.max_tx_atten_into_rx_db` (default −10 dB).
- The TX output is set to −89.75 dB and the generator output is switched off after every test, including on errors and aborts.

## 3. Tests

| id | Setup | Method | Judged metrics (limit key) |
|---|---|---|---|
| `info` | none | context attributes, LO range (`frequency_available`), `xo_correction` | – |
| `temperature` | none | AD9361 `temp0`, Zynq XADC `temp0` | `temp_ad9361_c`, `temp_zynq_c` |
| `pll` | none | `pll.points` LO values over the full range; RX and TX LO set + readback, AD9361 regs 0x247/0x287 bit 1 (VCO lock) | `pll_unlocked_count`, `lo_readback_err_hz` |
| `digital_loopback` | none | debug attr `loopback=1` (TX→RX inside AD9361), DMA tone K/N·fs at −6 dBFS | `dloop_snr_db`, `dloop_freq_err_hz` |
| `stream` | none | loopback tone streamed at each `stream.rates_hz` for `duration_s`; phase-jump events + throughput ratio (samples ÷ fs·elapsed ≥ 0.98) | FAIL if not clean at ≤ `required_hz`, WARN at ≤ `desired_hz` |
| `rx_sweep` | gen_rx | CW at LO + 300 kHz, −50 dBm at RX, 30 dB gain. XO ppm = −(f_meas − f_exp)/f_rf. conv = tone dBFS − Pin. | `xo_ppm_abs`, `xo_ppm_spread`, `rx_snr_db`*, `rx_image_rej_db`, `rx_flatness_db`* |
| `rx_gain_steps` | gen_rx | gains 0..70 dB, input level chosen so the tone sits near −20 dBFS; error = Δconv − Δgain vs 30 dB | `rx_gain_step_err_db` |
| `rx_nf` | gen_rx | −95 dBm at 70 dB gain: NF = Pin − tone_dBFS + local_noise_dBFS/Hz + 173.98 (conducted only) | `rx_nf_db` |
| `tx_loopback` | tx_rx | TX tone +250 kHz, RX LO = TX LO + 500 kHz (tone −250 k, TX image −750 k, TX LO −500 k, all clear of RX DC/image); auto-ranged RX gain | `tx_loop_image_rej_db`, `tx_loop_lo_leak_dbc`, `tx_loop_freq_err_hz`, `tx_loop_flatness_db`* |
| `tx_atten_steps` | tx_rx | atten −10..−40 dB, fixed RX gain (strongest step ≈ −12 dBFS) | `tx_atten_step_err_db` |
| `tx_sa` | tx_sa | coarse sweep (±50 ppm span) then 20 kHz span / 1 kHz RBW peak on tone, image, LO, harmonics | `tx_power_dbm`*, `tx_sa_image_rej_db`, `tx_sa_lo_leak_dbc`, `tx_harmonic_dbc`, `xo_ppm_abs` |

\* not judged in OTA mode (absolute levels depend on antenna geometry).

A test's status is the worst of its judged metrics and its warn/fail messages. Tests with only
informational metrics pass when they complete. `skip` means "not run" (missing instrument,
operator skipped the setup, out of range); `error` means an exception.

## 4. Fleet comparison

For each unit, the Compare view takes the latest non-skipped result of every test (from any run
and either app). For the curves *RX conversion gain*, *TX→RX loop level* and *TX power (SA)*, it
computes the median across units at each frequency (needs at least 3 units). Each unit's largest
deviation from that median is judged with `fleet_dev_db`. This is usually the clearest
"which one is not like the others" signal.

## 5. Result file schema (`pluto-health/1`)

`results/<serial>/<YYYYmmdd_HHMMSS>_<python|cpp>.json` (and a `.md` summary next to it):

```json
{
  "schema": "pluto-health/1", "tool": "python", "tool_version": "1.0.0",
  "started": "2026-11-27T21:21:08", "finished": "...",
  "device": {"uri": "usb:1.5.5", "serial": "...", "hw_model": "...", "fw_version": "v0.38",
             "phy_model": "ad9363a", "mode": "AD9363 (325 MHz-3.8 GHz)", "lo_min_hz": 3.25e8, "lo_max_hz": 3.8e9},
  "bench": {"mode": "conducted", "generator": "*IDN? string", "analyzer": null, "losses_db": {}, "radio": {}},
  "tests": [
    {"id": "rx_sweep", "name": "RX frequency sweep", "setup": "gen_rx", "status": "pass",
     "headline": "XO +2.10 ppm, ...", "duration_s": 2.0,
     "metrics": {"xo_ppm": {"value": 2.1, "unit": "ppm", "status": "pass", "limit": "xo_ppm_abs",
                            "limit_text": "warn > 10, fail > 25"}},
     "points": [{"freq_hz": 1e9, "conv_db": 18.1, "snr_db": 45.0, "...": "..."}],
     "messages": [{"level": "warn", "text": "..."}]}
  ],
  "overall": "pass", "aborted": false
}
```
