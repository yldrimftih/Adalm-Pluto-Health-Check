#include "checks.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <thread>

#include "config.hpp"

namespace checks {

namespace {
constexpr int DLOOP_N = 12289;   // prime: sample drops of 2^k always show up as a phase jump
constexpr int DLOOP_K = 1229;    // tone = K/N * fs

double bn(const json& bench, const char* sec, const char* key, double dflt = 0) {
    return bench.contains(sec) ? cfg::num(bench[sec], key, dflt) : dflt;
}
std::vector<double> bv(const json& bench, const char* sec, const char* key) {
    std::vector<double> out;
    if (bench.contains(sec) && bench[sec].contains(key))
        for (auto& v : bench[sec][key]) out.push_back(v.get<double>());
    return out;
}
json jnum(double v) { return std::isfinite(v) ? json(v) : json(nullptr); }
double median(std::vector<double> v) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}
double flatness(const std::vector<double>& v) {
    if (v.size() < 2) return NAN;
    double m = median(v), out = 0;
    for (double x : v) out = std::max(out, std::abs(x - m));
    return out;
}
double vmin(const std::vector<double>& v) { return v.empty() ? NAN : *std::min_element(v.begin(), v.end()); }
double vmax(const std::vector<double>& v) { return v.empty() ? NAN : *std::max_element(v.begin(), v.end()); }
std::string f1(double v, int nd = 1) {
    if (!std::isfinite(v)) return "n/a";
    char b[32];
    std::snprintf(b, sizeof b, "%.*f", nd, v);
    return b;
}
double pick_freq(double want, double lo, double hi) { return std::min(std::max(want, lo), hi); }
double mv(const TestResult& r, const char* k) {
    if (!r.metrics.contains(k) || !r.metrics[k]["value"].is_number()) return NAN;
    return r.metrics[k]["value"].get<double>();
}

json tone_json(const Meas& m) {
    const auto& r = m.r;
    return json{{"freq_hz", r.freq_hz}, {"freq_err_hz", r.freq_err_hz}, {"inverted", r.inverted},
                {"tone_dbfs", r.tone_dbfs}, {"noise_dbfs_hz", r.noise_dbfs_hz},
                {"local_noise_dbfs_hz", r.local_noise_dbfs_hz}, {"snr_db", r.snr_db},
                {"image_rej_db", r.image_rej_db}, {"image_limited", r.image_limited}, {"dc_dbfs", r.dc_dbfs},
                {"dc_dbc", r.dc_dbc}, {"sfdr_db", r.has_spur ? json(r.sfdr_db) : json(nullptr)},
                {"spur_freq_hz", r.has_spur ? json(r.spur_freq_hz) : json(nullptr)},
                {"clip_frac", r.clip_frac}, {"clipped", r.clipped}};
}

void radio_defaults(TestContext& c) {
    c.dev->set_sample_rate(bn(c.bench, "radio", "sample_rate_hz", 2.5e6));
    c.dev->set_rf_bw(bn(c.bench, "radio", "rf_bandwidth_hz", 2e6));
}

double rx_conv_at(TestContext& c, double f, double gain) {
    if (!c.session || !c.session->contains("rx_conv")) return NAN;
    const json& rc = (*c.session)["rx_conv"];
    if (!rc.contains("table") || rc["table"].empty()) return NAN;
    return cfg::interp_loss(rc["table"], f) + (gain - rc["gain_db"].get<double>());
}

void sleep_s(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

std::string join_mhz(const std::vector<double>& f, size_t maxn = 12) {
    std::string s;
    for (size_t i = 0; i < f.size() && i < maxn; ++i) s += (i ? ", " : "") + f1(f[i] / 1e6, 0);
    return s;
}

// ======================================================================== tests: no cabling
void t_info(TestContext& c, TestResult& r) {
    DeviceInfo d = c.dev->info();
    json info = {{"uri", d.uri}, {"serial", d.serial}, {"hw_model", d.hw_model},
                 {"hw_model_variant", d.hw_model_variant}, {"fw_version", d.fw_version},
                 {"phy_model", d.phy_model}, {"kernel", d.kernel}, {"libiio_backend", d.backend},
                 {"lo_min_hz", d.lo_min_hz}, {"lo_max_hz", d.lo_max_hz},
                 {"xo_correction_hz", jnum(d.xo_correction_hz)}, {"mode", d.mode}};
    if (c.session) (*c.session)["info"] = info;
    r.metric("serial", d.serial);
    r.metric("fw_version", d.fw_version);
    r.metric("phy_model", d.phy_model);
    r.metric("lo_min_mhz", d.lo_min_hz / 1e6, "MHz");
    r.metric("lo_max_mhz", d.lo_max_hz / 1e6, "MHz");
    r.metric("xo_correction_hz", jnum(d.xo_correction_hz), "Hz");
    r.msg(d.hw_model + " | " + d.mode);
    r.headline = d.serial + "  fw " + d.fw_version + "  " + d.mode;
}

void t_temperature(TestContext& c, TestResult& r) {
    Temps t = c.dev->temperatures();
    r.metric("temp_ad9361_c", jnum(t.ad9361_c), "C", "temp_ad9361_c");
    r.metric("temp_zynq_c", jnum(t.zynq_c), "C", "temp_zynq_c");
    if (std::isnan(t.ad9361_c) && std::isnan(t.zynq_c)) r.msg("temperature sensors not readable", "warn");
    r.headline = "AD9361 " + f1(t.ad9361_c) + " C, Zynq " + f1(t.zynq_c) + " C";
}

void t_pll(TestContext& c, TestResult& r) {
    auto [lo_min, lo_max] = c.dev->lo_range();
    int npts = int(bn(c.bench, "pll", "points", 40));
    c.dev->set_tx_atten(TX_ATTEN_MIN);
    int unlocked = 0;
    double max_err = 0;
    bool readable = true;
    std::vector<double> bad_f;
    for (int i = 0; i < npts; ++i) {
        double f = npts > 1 ? lo_min + (lo_max - lo_min) * i / (npts - 1) : lo_min;
        c.check_abort();
        c.prog(double(i) / npts, "LO " + f1(f / 1e6) + " MHz");
        json pt = {{"freq_hz", f}};
        bool bad = false;
        try {
            double rx_rb = c.dev->set_rx_lo(f), tx_rb = c.dev->set_tx_lo(f);
            sleep_s(0.003);
            auto [rl, tl] = c.dev->pll_lock();
            double err = std::max(std::abs(rx_rb - f), std::abs(tx_rb - f));
            pt["rx_lock"] = rl < 0 ? json(nullptr) : json(rl == 1);
            pt["tx_lock"] = tl < 0 ? json(nullptr) : json(tl == 1);
            pt["readback_err_hz"] = err;
            if (rl < 0) readable = false;
            bad = rl == 0 || tl == 0 || err > 1000;
            max_err = std::max(max_err, err);
        } catch (std::exception& e) {
            pt["error"] = e.what();
            bad = true;
        }
        pt["status"] = bad ? "fail" : "pass";
        if (bad) {
            ++unlocked;
            bad_f.push_back(f);
        }
        r.points.push_back(pt);
    }
    r.metric("pll_unlocked", unlocked, "", "pll_unlocked_count");
    r.metric("lo_readback_err_max_hz", max_err, "Hz", "lo_readback_err_hz");
    if (!readable) r.msg("PLL lock registers not readable; judged on LO readback only", "warn");
    if (!bad_f.empty()) r.msg("unlocked at: " + join_mhz(bad_f) + " MHz", "fail");
    r.headline = std::to_string(npts - unlocked) + "/" + std::to_string(npts) + " LO points locked (" +
                 f1(lo_min / 1e6, 0) + "-" + f1(lo_max / 1e6, 0) + " MHz)";
}

void t_digital_loopback(TestContext& c, TestResult& r) {
    radio_defaults(c);
    double fs = c.dev->sample_rate();
    int n = int(bn(c.bench, "radio", "fft_size", 16384));
    double f = DLOOP_K * fs / DLOOP_N;
    c.dev->set_tx_atten(TX_ATTEN_MIN);
    try {
        c.dev->set_loopback(1);
    } catch (std::exception& e) {
        throw std::runtime_error(std::string("cannot enable AD9361 digital loopback: ") + e.what());
    }
    Meas m;
    try {
        c.dev->tx_start(dsp::tone(DLOOP_N, f, fs, 0.5));
        m = c.measure(f, 0, {}, 4 * fs / n, "digital loopback");
    } catch (...) {
        c.dev->tx_stop();
        c.dev->set_loopback(0);
        throw;
    }
    c.dev->tx_stop();
    c.dev->set_loopback(0);
    r.points.push_back(tone_json(m));
    r.metric("dloop_snr_db", m.r.snr_db, "dB", "dloop_snr_db");
    r.metric("dloop_freq_err_hz", m.r.freq_err_hz, "Hz", "dloop_freq_err_hz", true);
    r.metric("dloop_level_dbfs", m.r.tone_dbfs, "dBFS");
    r.metric("dloop_sfdr_db", m.r.has_spur ? json(m.r.sfdr_db) : json(nullptr), "dB");
    r.headline = "SNR " + f1(m.r.snr_db) + " dB, level " + f1(m.r.tone_dbfs) + " dBFS, SFDR " +
                 (m.r.has_spur ? f1(m.r.sfdr_db) : "n/a") + " dB";
}

void t_stream(TestContext& c, TestResult& r) {
    double req = bn(c.bench, "stream", "required_hz", 2.5e6), des = bn(c.bench, "stream", "desired_hz", 4e6);
    double dur = bn(c.bench, "stream", "duration_s", 3.0);
    size_t block = size_t(bn(c.bench, "stream", "block_samples", 65536));
    std::vector<double> rates = bv(c.bench, "stream", "rates_hz"), clean_rates;
    c.dev->set_tx_atten(TX_ATTEN_MIN);
    try {
        c.dev->set_loopback(1);
    } catch (std::exception& e) {
        throw std::runtime_error(std::string("cannot enable AD9361 digital loopback: ") + e.what());
    }
    auto restore = [&] {
        try {
            c.dev->set_loopback(0);
        } catch (...) {
        }
        radio_defaults(c);
    };
    try {
        for (size_t i = 0; i < rates.size(); ++i) {
            double rate = rates[i];
            c.check_abort();
            c.prog(double(i) / rates.size(), "streaming " + f1(rate / 1e6) + " MSPS");
            double fs = c.dev->set_sample_rate(rate);
            c.dev->set_rf_bw(std::min(0.8 * rate, 18e6));
            c.dev->tx_start(dsp::tone(DLOOP_N, DLOOP_K, DLOOP_N, 0.5));
            dsp::PhaseContinuity pc(DLOOP_K, DLOOP_N);
            long long samples = 0, blocks = 0;
            double level = 0, elapsed = 0;
            c.dev->rx_stream_open(block);
            try {
                auto first = c.dev->rx_stream_read();
                level = dsp::db10(dsp::mean_power(first.data(), first.size()));
                if (!first.empty()) pc.prime(first.back());
                auto t0 = std::chrono::steady_clock::now();
                for (;;) {
                    elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    if (elapsed >= dur) break;
                    c.check_abort();
                    auto z = c.dev->rx_stream_read();
                    pc.feed(z.data(), z.size());
                    samples += (long long)z.size();
                    ++blocks;
                }
                elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            } catch (...) {
                c.dev->rx_stream_close();
                c.dev->tx_stop();
                throw;
            }
            c.dev->rx_stream_close();
            c.dev->tx_stop();
            double ratio = elapsed > 0 ? samples / (fs * elapsed) : 0.0;
            bool tone_ok = level > -30.0 && pc.bad_fraction() < 0.01;
            bool clean = tone_ok && pc.events == 0 && ratio >= 0.98;
            if (clean) clean_rates.push_back(rate);
            std::string st = rate <= req ? (clean ? "pass" : "fail") : rate <= des ? (clean ? "pass" : "warn")
                                                                                   : (clean ? "pass" : "info");
            r.points.push_back({{"rate_hz", rate}, {"actual_fs_hz", fs}, {"blocks", blocks}, {"samples", samples},
                                {"elapsed_s", std::round(elapsed * 1000) / 1000}, {"throughput_ratio", ratio},
                                {"phase_jumps", pc.events}, {"bad_fraction", pc.bad_fraction()},
                                {"level_dbfs", level}, {"status", st}});
            if (!tone_ok)
                r.msg(f1(rate / 1e6) + " MSPS: loopback tone missing/unstable (" + f1(level) + " dBFS)",
                      st == "fail" ? "fail" : "warn");
            else if (!clean)
                r.msg(f1(rate / 1e6) + " MSPS: " + std::to_string(pc.events) + " drop events, throughput " +
                          f1(ratio * 100) + "%",
                      (st == "warn" || st == "fail") ? st : "info");
        }
    } catch (...) {
        restore();
        throw;
    }
    restore();
    double best = clean_rates.empty() ? 0.0 : vmax(clean_rates) / 1e6;
    r.metric("stream_max_clean_msps", best, "MSPS");
    r.headline = best > 0 ? "drop-free up to " + f1(best) + " MSPS" : "drops at every tested rate";
}

// ======================================================================== tests: generator -> RX
void t_rx_sweep(TestContext& c, TestResult& r) {
    c.require_gen();
    auto [lo_min, lo_max] = c.dev->lo_range();
    double gmax = bn(c.bench, "signal_generator", "max_freq_hz", 3e9);
    double off = bn(c.bench, "rx_sweep", "tone_offset_hz", 300e3);
    std::vector<double> freqs;
    for (double f : bv(c.bench, "rx_sweep", "freqs_hz"))
        if (f >= lo_min && f <= lo_max && f + off <= gmax) freqs.push_back(f);
    if (freqs.empty()) throw SkipEx("no sweep frequency inside both the Pluto LO range and the generator range");
    radio_defaults(c);
    double gain = c.dev->set_rx_gain(bn(c.bench, "rx_sweep", "gain_db", 30));
    double pin_req = bn(c.bench, "rx_sweep", "level_at_rx_dbm", -50);
    c.gen_output(false);
    try {
        for (size_t i = 0; i < freqs.size(); ++i) {
            double F = freqs[i];
            c.check_abort();
            c.prog(double(i) / freqs.size(), "RX " + f1(F / 1e6, 0) + " MHz");
            double lo = c.dev->set_rx_lo(F), frf = F + off;
            double pin = c.gen_set(frf, pin_req);
            if (!c.gen_on) c.gen_output(true);
            Meas m = c.measure(frf - lo, frf, {}, -1, "RX sweep " + f1(F / 1e6, 0) + " MHz");
            json pt = tone_json(m);
            pt["freq_hz"] = F;
            pt["lo_hz"] = lo;
            pt["rf_hz"] = frf;
            pt["pin_dbm"] = pin;
            pt["rx_gain_db"] = gain;
            pt["conv_db"] = m.r.tone_dbfs - pin;
            pt["ppm"] = -m.r.freq_err_hz / frf * 1e6;
            pt["status"] = (m.r.snr_db < 10 || m.r.inverted) ? "fail" : "pass";
            r.points.push_back(pt);
        }
    } catch (...) {
        c.gen_output(false);
        throw;
    }
    c.gen_output(false);

    std::vector<json> pts;
    std::vector<double> missing;
    bool inv = false, clip = false;
    for (auto& p : r.points) {
        if (p["status"] == "pass") pts.push_back(p);
        else missing.push_back(p["freq_hz"].get<double>());
        inv |= p["inverted"].get<bool>();
        clip |= p["clipped"].get<bool>();
    }
    if (pts.empty()) {
        r.msg("no tone received at any frequency - check generator output, cabling and loss table", "fail");
        r.headline = "no signal received";
        return;
    }
    if (inv) r.msg("spectrum inverted (I/Q swapped) at some frequencies", "fail");
    if (clip) r.msg("ADC clipping seen - lower level_at_rx_dbm or gain_db", "warn");
    if (!missing.empty()) r.msg("no/weak tone at " + join_mhz(missing) + " MHz", "fail");
    std::vector<double> ppms, snrs, imgs, convs, dcs;
    json table = json::array();
    for (auto& p : pts) {
        ppms.push_back(p["ppm"]);
        snrs.push_back(p["snr_db"]);
        if (!p["image_limited"].get<bool>()) imgs.push_back(p["image_rej_db"]);
        convs.push_back(p["conv_db"]);
        dcs.push_back(p["dc_dbfs"]);
        table.push_back({p["rf_hz"], p["conv_db"]});
    }
    double xo = median(ppms);
    r.metric("xo_ppm", xo, "ppm", "xo_ppm_abs", true);
    r.metric("xo_ppm_spread", vmax(ppms) - vmin(ppms), "ppm", "xo_ppm_spread");
    r.metric("rx_snr_min_db", vmin(snrs), "dB", "rx_snr_db", false, !c.ota());
    r.metric("rx_image_rej_min_db", jnum(vmin(imgs)), "dB", "rx_image_rej_db");
    r.metric("rx_conv_median_db", median(convs), "dB");
    r.metric("rx_flatness_db", jnum(flatness(convs)), "dB", "rx_flatness_db", false, !c.ota());
    r.metric("rx_dc_max_dbfs", vmax(dcs), "dBFS");
    if (c.session) {
        (*c.session)["rx_conv"] = {{"gain_db", gain}, {"table", table}};
        (*c.session)["xo_ppm"] = xo;
    }
    char b[256];
    std::snprintf(b, sizeof b, "XO %+.2f ppm, SNR >= %s dB, image >= %s dB, flatness %s dB", xo,
                  f1(vmin(snrs)).c_str(), f1(vmin(imgs)).c_str(), f1(flatness(convs)).c_str());
    r.headline = b;
}

void t_rx_gain_steps(TestContext& c, TestResult& r) {
    c.require_gen();
    double off = bn(c.bench, "rx_sweep", "tone_offset_hz", 300e3);
    auto [lo_min, lo_max] = c.dev->lo_range();
    double gmax_f = bn(c.bench, "signal_generator", "max_freq_hz", 3e9) - off;
    double F = pick_freq(bn(c.bench, "rx_gain_steps", "freq_hz", 1e9), lo_min, std::min(lo_max, gmax_f));
    auto [gmin, gmaxg] = c.dev->rx_gain_range();
    std::vector<double> gains;
    for (double g : bv(c.bench, "rx_gain_steps", "gains_db"))
        if (g >= gmin && g <= gmaxg) gains.push_back(g);
    if (gains.empty()) throw SkipEx("no gain step inside the RX gain range");
    double gref = bn(c.bench, "rx_gain_steps", "reference_gain_db", 30);
    if (std::find(gains.begin(), gains.end(), gref) == gains.end()) gref = gains[gains.size() / 2];
    double target = bn(c.bench, "rx_gain_steps", "target_dbfs", -20);
    double cap = bn(c.bench, "safety", "max_rx_input_dbm", -10);
    radio_defaults(c);
    double lo = c.dev->set_rx_lo(F), frf = F + off;
    try {
        c.dev->set_rx_gain(gref);
        double pin_ref = c.gen_set(frf, std::min(-50.0, cap));
        c.gen_output(true);
        Meas m = c.measure(frf - lo, frf, {}, -1, "gain ref");
        double conv_ref = m.r.tone_dbfs - pin_ref;
        for (size_t i = 0; i < gains.size(); ++i) {
            double g = gains[i];
            c.check_abort();
            c.prog(double(i) / gains.size(), "RX gain " + f1(g, 0) + " dB");
            c.dev->set_rx_gain(g);
            double pin = std::min(std::max(target - (conv_ref + g - gref), -110.0), cap);
            pin = c.gen_set(frf, pin);
            Meas mm = c.measure(frf - lo, frf, {}, -1, "gain " + f1(g, 0) + " dB");
            double conv = mm.r.tone_dbfs - pin, err = (conv - conv_ref) - (g - gref);
            r.points.push_back({{"gain_db", g}, {"pin_dbm", pin}, {"tone_dbfs", mm.r.tone_dbfs}, {"conv_db", conv},
                                {"step_err_db", err}, {"snr_db", mm.r.snr_db}, {"clipped", mm.r.clipped},
                                {"status", (mm.r.clipped || mm.r.snr_db < 20) ? "warn" : "pass"}});
        }
    } catch (...) {
        c.gen_output(false);
        throw;
    }
    c.gen_output(false);
    std::vector<double> errs, gx, cy;
    for (auto& p : r.points)
        if (p["status"] == "pass") {
            errs.push_back(std::abs(p["step_err_db"].get<double>()));
            gx.push_back(p["gain_db"]);
            cy.push_back(p["conv_db"]);
        }
    if (errs.size() < r.points.size()) r.msg("some gain points clipped or had low SNR (excluded from the error)", "warn");
    double worst_err = vmax(errs);
    r.metric("rx_gain_step_err_max_db", jnum(worst_err), "dB", "rx_gain_step_err_db");
    if (gx.size() >= 2) {   // least squares slope
        double mx = 0, my = 0;
        for (size_t i = 0; i < gx.size(); ++i) mx += gx[i], my += cy[i];
        mx /= gx.size();
        my /= gx.size();
        double sxy = 0, sxx = 0;
        for (size_t i = 0; i < gx.size(); ++i) sxy += (gx[i] - mx) * (cy[i] - my), sxx += (gx[i] - mx) * (gx[i] - mx);
        r.metric("rx_gain_slope_db_per_db", sxx > 0 ? sxy / sxx : NAN, "dB/dB");
    }
    r.metric("rx_gain_test_freq_mhz", F / 1e6, "MHz");
    r.headline = "max gain error " + f1(worst_err, 2) + " dB over " + f1(gains.front(), 0) + ".." +
                 f1(gains.back(), 0) + " dB at " + f1(F / 1e6, 0) + " MHz";
}

void t_rx_nf(TestContext& c, TestResult& r) {
    if (c.ota()) throw SkipEx("noise figure needs a conducted setup");
    c.require_gen();
    double off = bn(c.bench, "rx_sweep", "tone_offset_hz", 300e3);
    auto [lo_min, lo_max] = c.dev->lo_range();
    double gmax = bn(c.bench, "signal_generator", "max_freq_hz", 3e9);
    std::vector<double> freqs;
    for (double f : bv(c.bench, "rx_nf", "freqs_hz"))
        if (f >= lo_min && f <= lo_max && f + off <= gmax) freqs.push_back(f);
    if (freqs.empty()) throw SkipEx("no NF frequency inside the Pluto/generator range");
    radio_defaults(c);
    double gain = c.dev->set_rx_gain(std::min(bn(c.bench, "rx_nf", "gain_db", 70), c.dev->rx_gain_range().second));
    double level = bn(c.bench, "rx_nf", "level_at_rx_dbm", -95);
    std::vector<double> nfs;
    bool weak = false;
    try {
        for (size_t i = 0; i < freqs.size(); ++i) {
            double F = freqs[i];
            c.check_abort();
            c.prog(double(i) / freqs.size(), "NF " + f1(F / 1e6, 0) + " MHz");
            double lo = c.dev->set_rx_lo(F), frf = F + off;
            double pin = c.gen_set(frf, level);
            if (!c.gen_on) c.gen_output(true);
            Meas m = c.measure(frf - lo, frf, {}, -1, "NF " + f1(F / 1e6, 0) + " MHz");
            double nf = pin - m.r.tone_dbfs + m.r.local_noise_dbfs_hz - dsp::KT_DBM_HZ;
            double per_bin = m.r.tone_dbfs - (m.r.local_noise_dbfs_hz + 10 * std::log10(m.spec.fs / m.spec.n));
            std::string st = (m.r.clipped || per_bin < 15) ? "warn" : "pass";
            weak |= st != "pass";
            nfs.push_back(nf);
            r.points.push_back({{"freq_hz", F}, {"pin_dbm", pin}, {"rx_gain_db", gain}, {"tone_dbfs", m.r.tone_dbfs},
                                {"noise_dbfs_hz", m.r.local_noise_dbfs_hz}, {"nf_db", nf}, {"per_bin_snr_db", per_bin},
                                {"clipped", m.r.clipped}, {"status", st}});
        }
    } catch (...) {
        c.gen_output(false);
        throw;
    }
    c.gen_output(false);
    if (weak) r.msg("tone too weak or clipped at some points - adjust rx_nf.level_at_rx_dbm", "warn");
    r.metric("rx_nf_max_db", vmax(nfs), "dB", "rx_nf_db");
    r.metric("rx_nf_median_db", median(nfs), "dB");
    r.headline = "NF " + f1(vmin(nfs)) + ".." + f1(vmax(nfs)) + " dB at gain " + f1(gain, 0) + " dB";
}

// ======================================================================== tests: TX -> RX loopback
struct LoopCfg {
    double fs, atten, ft, d, amp;
    std::vector<dsp::cf> iq;
};

LoopCfg loop_setup(TestContext& c) {
    radio_defaults(c);
    LoopCfg L;
    L.fs = c.dev->sample_rate();
    L.atten = bn(c.bench, "tx_loopback", "tx_atten_db", -10);
    if (!c.ota()) L.atten = std::min(L.atten, bn(c.bench, "safety", "max_tx_atten_into_rx_db", -10));
    L.ft = bn(c.bench, "tx_loopback", "tone_offset_hz", 250e3);
    L.d = bn(c.bench, "tx_loopback", "rx_offset_hz", 500e3);
    L.amp = bn(c.bench, "tx_loopback", "amplitude", 0.5);
    L.iq = dsp::tone(dsp::periodic_tone_length(L.ft, L.fs), L.ft, L.fs, L.amp);
    return L;
}

Meas loop_measure(TestContext& c, double txlo, double rxlo, double ft, double& gain, const std::string& label) {
    double fs = c.dev->sample_rate();
    int n = int(bn(c.bench, "radio", "fft_size", 16384));
    auto [gmin, gmax] = c.dev->rx_gain_range();
    double f_exp = txlo + ft - rxlo, f_img = txlo - ft - rxlo, f_lo = txlo - rxlo;
    std::vector<double> extra = {f_img, f_lo, -f_img, -f_lo};
    Meas m;
    for (int i = 0; i < 5; ++i) {
        m = c.measure(f_exp, 0, extra, 4 * fs / n + 500, label);
        if (m.r.clipped && gain > gmin) {
            gain = c.dev->set_rx_gain(std::max(gmin, gain - 10));
            continue;
        }
        if (m.r.tone_dbfs < -50 && gain < gmax - 10) {
            gain = c.dev->set_rx_gain(std::min(gmax, gain + 10));
            continue;
        }
        break;
    }
    return m;
}

void t_tx_loopback(TestContext& c, TestResult& r) {
    LoopCfg L = loop_setup(c);
    auto [lo_min, lo_max] = c.dev->lo_range();
    std::vector<double> freqs;
    for (double f : bv(c.bench, "tx_loopback", "freqs_hz"))
        if (f >= lo_min && f <= lo_max && f + L.d >= lo_min && f + L.d <= lo_max) freqs.push_back(f);
    if (freqs.empty()) throw SkipEx("no loopback frequency inside the Pluto LO range");
    double gain = c.dev->set_rx_gain(bn(c.bench, "tx_loopback", "rx_gain_db", 10));
    auto cleanup = [&] {
        c.dev->tx_stop();
        c.dev->set_tx_atten(TX_ATTEN_MIN);
    };
    try {
        c.dev->set_tx_atten(L.atten);
        c.dev->tx_start(L.iq);
        for (size_t i = 0; i < freqs.size(); ++i) {
            double F = freqs[i];
            c.check_abort();
            c.prog(double(i) / freqs.size(), "TX loop " + f1(F / 1e6, 0) + " MHz");
            double txlo = c.dev->set_tx_lo(F), rxlo = c.dev->set_rx_lo(F + L.d);
            Meas m = loop_measure(c, txlo, rxlo, L.ft, gain, "TX loop " + f1(F / 1e6, 0) + " MHz");
            auto [img_db, img_lim] = dsp::relative_level_db(m.spec, txlo - L.ft - rxlo, m.r.p_tone, m.r.noise_bin);
            auto [lo_db, lo_lim] = dsp::relative_level_db(m.spec, txlo - rxlo, m.r.p_tone, m.r.noise_bin);
            json pt = {{"freq_hz", F}, {"tx_lo_hz", txlo}, {"rx_lo_hz", rxlo}, {"tx_atten_db", L.atten},
                       {"rx_gain_db", gain}, {"tone_dbfs", m.r.tone_dbfs}, {"level_norm_db", m.r.tone_dbfs - gain},
                       {"tx_image_rej_db", -img_db}, {"image_limited", img_lim}, {"tx_lo_leak_dbc", lo_db},
                       {"lo_limited", lo_lim}, {"freq_err_hz", m.r.freq_err_hz}, {"snr_db", m.r.snr_db},
                       {"clipped", m.r.clipped}};
            double conv = rx_conv_at(c, txlo + L.ft, gain);
            if (std::isfinite(conv)) pt["tx_dbm_est"] = m.r.tone_dbfs - conv + c.loss("tx_to_rx", txlo + L.ft);
            pt["status"] = m.r.snr_db < 10 ? "fail" : "pass";
            r.points.push_back(pt);
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
    std::vector<double> img, lol, ferr, lvl, est, dead;
    for (auto& p : r.points) {
        if (p["status"] != "pass") {
            dead.push_back(p["freq_hz"]);
            continue;
        }
        if (!p["image_limited"].get<bool>()) img.push_back(p["tx_image_rej_db"]);
        if (!p["lo_limited"].get<bool>()) lol.push_back(p["tx_lo_leak_dbc"]);
        ferr.push_back(std::abs(p["freq_err_hz"].get<double>()));
        lvl.push_back(p["level_norm_db"]);
        if (p.contains("tx_dbm_est")) est.push_back(p["tx_dbm_est"]);
    }
    if (lvl.empty()) {
        r.msg("no loopback tone received - check TX->attenuator->RX cabling", "fail");
        r.headline = "no loopback signal";
        return;
    }
    if (!dead.empty()) r.msg("no/weak loopback tone at " + join_mhz(dead) + " MHz", "fail");
    r.metric("tx_loop_image_rej_min_db", jnum(vmin(img)), "dB", "tx_loop_image_rej_db");
    r.metric("tx_loop_lo_leak_max_dbc", jnum(vmax(lol)), "dBc", "tx_loop_lo_leak_dbc");
    r.metric("tx_loop_freq_err_max_hz", vmax(ferr), "Hz", "tx_loop_freq_err_hz");
    r.metric("tx_loop_flatness_db", jnum(flatness(lvl)), "dB", "tx_loop_flatness_db", false, !c.ota());
    if (!est.empty()) r.metric("tx_power_est_median_dbm", median(est), "dBm");
    r.headline = "TX image >= " + f1(vmin(img)) + " dB, LO leak <= " + f1(vmax(lol)) + " dBc, flatness " +
                 f1(flatness(lvl)) + " dB";
}

void t_tx_atten_steps(TestContext& c, TestResult& r) {
    LoopCfg L = loop_setup(c);
    auto [lo_min, lo_max] = c.dev->lo_range();
    double F = pick_freq(bn(c.bench, "tx_atten_steps", "freq_hz", 1e9), lo_min, lo_max - L.d);
    std::vector<double> attens = bv(c.bench, "tx_atten_steps", "attens_db");
    std::sort(attens.rbegin(), attens.rend());
    if (!c.ota()) {
        double cap = bn(c.bench, "safety", "max_tx_atten_into_rx_db", -10);
        attens.erase(std::remove_if(attens.begin(), attens.end(), [&](double a) { return a > cap; }), attens.end());
    }
    if (attens.size() < 2) throw SkipEx("need at least two attenuation steps (check safety.max_tx_atten_into_rx_db)");
    auto [gmin, gmax] = c.dev->rx_gain_range();
    double fs = c.dev->sample_rate();
    int n = int(bn(c.bench, "radio", "fft_size", 16384));
    auto cleanup = [&] {
        c.dev->tx_stop();
        c.dev->set_tx_atten(TX_ATTEN_MIN);
    };
    try {
        double txlo = c.dev->set_tx_lo(F), rxlo = c.dev->set_rx_lo(F + L.d);
        c.dev->set_tx_atten(attens[0]);
        c.dev->tx_start(L.iq);
        double gain = c.dev->set_rx_gain(bn(c.bench, "tx_loopback", "rx_gain_db", 10));
        double target = bn(c.bench, "tx_atten_steps", "target_dbfs", -12);
        for (int i = 0; i < 4; ++i) {
            Meas m = loop_measure(c, txlo, rxlo, L.ft, gain, "atten ranging");
            double delta = target - m.r.tone_dbfs;
            if (std::abs(delta) < 4) break;
            gain = c.dev->set_rx_gain(std::min(std::max(gain + std::nearbyint(delta), gmin), gmax));
        }
        double ref = NAN;
        for (size_t i = 0; i < attens.size(); ++i) {
            double a = attens[i];
            c.check_abort();
            c.prog(double(i) / attens.size(), "TX atten " + f1(a, 0) + " dB");
            c.dev->set_tx_atten(a);
            Meas m = c.measure(txlo + L.ft - rxlo, 0, {txlo - L.ft - rxlo, txlo - rxlo}, 4 * fs / n + 500,
                               "TX atten " + f1(a, 0) + " dB");
            if (std::isnan(ref)) ref = m.r.tone_dbfs;
            double delta = m.r.tone_dbfs - ref, err = delta - (a - attens[0]);
            r.points.push_back({{"atten_db", a}, {"tone_dbfs", m.r.tone_dbfs}, {"delta_db", delta},
                                {"step_err_db", err}, {"snr_db", m.r.snr_db}, {"clipped", m.r.clipped},
                                {"status", (m.r.clipped || m.r.snr_db < 20) ? "warn" : "pass"}});
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
    std::vector<double> errs;
    for (auto& p : r.points)
        if (p["status"] == "pass") errs.push_back(std::abs(p["step_err_db"].get<double>()));
    if (errs.size() < r.points.size()) r.msg("some steps clipped or had low SNR (excluded)", "warn");
    r.metric("tx_atten_step_err_max_db", jnum(vmax(errs)), "dB", "tx_atten_step_err_db");
    r.metric("tx_atten_test_freq_mhz", F / 1e6, "MHz");
    r.headline = "max atten error " + f1(vmax(errs), 2) + " dB over " + f1(attens.front(), 0) + ".." +
                 f1(attens.back(), 0) + " dB";
}

// ======================================================================== tests: TX -> analyzer
void t_tx_sa(TestContext& c, TestResult& r) {
    ISa& sa = c.require_sa();
    double sa_max = bn(c.bench, "spectrum_analyzer", "max_freq_hz", 3e9);
    double ref = bn(c.bench, "spectrum_analyzer", "ref_level_dbm", 10);
    auto [lo_min, lo_max] = c.dev->lo_range();
    double ft = bn(c.bench, "tx_sa", "tone_offset_hz", 250e3);
    std::vector<double> freqs;
    for (double f : bv(c.bench, "tx_sa", "freqs_hz"))
        if (f >= lo_min && f <= lo_max && f + ft <= sa_max) freqs.push_back(f);
    if (freqs.empty()) throw SkipEx("no TX frequency inside both the Pluto and analyzer ranges");
    radio_defaults(c);
    double fs = c.dev->sample_rate();
    double span = bn(c.bench, "tx_sa", "span_hz", 20e3), rbw = bn(c.bench, "tx_sa", "rbw_hz", 1e3);
    int harmonics = int(bn(c.bench, "tx_sa", "harmonics", 3));
    double settle = bn(c.bench, "radio", "settle_s", 0.15);
    auto cleanup = [&] {
        c.dev->tx_stop();
        c.dev->set_tx_atten(TX_ATTEN_MIN);
    };
    try {
        c.dev->set_tx_atten(bn(c.bench, "tx_sa", "tx_atten_db", 0));
        c.dev->tx_start(dsp::tone(dsp::periodic_tone_length(ft, fs), ft, fs, bn(c.bench, "tx_sa", "amplitude", 0.5)));
        for (size_t i = 0; i < freqs.size(); ++i) {
            double F = freqs[i];
            c.check_abort();
            c.prog(double(i) / freqs.size(), "TX->SA " + f1(F / 1e6, 0) + " MHz");
            double txlo = c.dev->set_tx_lo(F);
            sleep_s(settle);
            double ftone = txlo + ft, wide = 2 * 50e-6 * ftone, fc = ftone;
            if (wide > span) fc = sa.measure_peak(ftone, wide, std::max(rbw, wide / 200), ref).first;
            auto [fm, pm] = sa.measure_peak(fc, span, rbw, ref);
            double scale = fm / ftone;
            double tx_dbm = pm + c.loss("tx_to_sa", ftone);
            double pi = sa.measure_peak((txlo - ft) * scale, span, rbw, ref).second;
            double pl = sa.measure_peak(txlo * scale, span, rbw, ref).second;
            json pt = {{"freq_hz", F}, {"tx_lo_hz", txlo}, {"tone_freq_hz", fm}, {"tx_dbm", tx_dbm},
                       {"tx_image_rej_db", pm - pi}, {"tx_lo_leak_dbc", pl - pm}, {"ppm", (fm / ftone - 1.0) * 1e6}};
            double hmax = NAN;
            for (int h = 2; h <= harmonics; ++h) {
                double fh = h * fm;
                if (fh > sa_max) break;
                double ph = sa.measure_peak(fh, span * h, rbw, ref).second;
                double hd = (ph + c.loss("tx_to_sa", fh)) - tx_dbm;
                pt["h" + std::to_string(h) + "_dbc"] = hd;
                hmax = std::isnan(hmax) ? hd : std::max(hmax, hd);
            }
            pt["harmonic_max_dbc"] = jnum(hmax);
            r.points.push_back(pt);
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
    std::vector<double> pw, img, lo, hm, ppm;
    for (auto& p : r.points) {
        pw.push_back(p["tx_dbm"]);
        img.push_back(p["tx_image_rej_db"]);
        lo.push_back(p["tx_lo_leak_dbc"]);
        ppm.push_back(p["ppm"]);
        if (p["harmonic_max_dbc"].is_number()) hm.push_back(p["harmonic_max_dbc"]);
    }
    r.metric("tx_power_min_dbm", vmin(pw), "dBm", "tx_power_dbm", false, !c.ota());
    r.metric("tx_power_median_dbm", median(pw), "dBm");
    r.metric("tx_sa_image_rej_min_db", vmin(img), "dB", "tx_sa_image_rej_db");
    r.metric("tx_sa_lo_leak_max_dbc", vmax(lo), "dBc", "tx_sa_lo_leak_dbc");
    r.metric("tx_harmonic_max_dbc", jnum(vmax(hm)), "dBc", "tx_harmonic_dbc");
    double xo = median(ppm);
    r.metric("tx_xo_ppm", xo, "ppm", "xo_ppm_abs", true);
    char b[200];
    std::snprintf(b, sizeof b, "TX %s..%s dBm, image >= %s dB, XO %+.2f ppm", f1(vmin(pw)).c_str(),
                  f1(vmax(pw)).c_str(), f1(vmin(img)).c_str(), xo);
    r.headline = b;
}

std::string now_iso() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", &tm);
    return b;
}
}  // namespace

// ======================================================================== setups / registry
const std::vector<SetupInfo>& setups() {
    static const std::vector<SetupInfo> s = {
        {"none", "No RF cabling",
         "Nothing needs to be connected. Leave the generator output OFF. 50-ohm terminations on TX/RX are ideal but "
         "optional.",
         "Nothing needs to be connected."},
        {"gen_rx", "Signal generator -> Pluto RX",
         "Connect the SMBV100B RF output -> cable/attenuator (loss table 'gen_to_rx') -> Pluto RX port. Leave Pluto "
         "TX terminated or open.",
         "Antenna on the generator output and on the Pluto RX port. Keep spacing and orientation identical for every "
         "unit you test (results are relative)."},
        {"tx_rx", "Pluto TX -> attenuator -> Pluto RX (self loopback)",
         "Connect Pluto TX -> at least 30 dB attenuator (loss table 'tx_to_rx') -> Pluto RX of the SAME unit. Never "
         "connect TX straight to RX.",
         "Antennas on the Pluto TX and RX ports of the same unit, fixed geometry."},
        {"tx_sa", "Pluto TX -> spectrum analyzer",
         "Connect Pluto TX -> cable (loss table 'tx_to_sa') -> spectrum analyzer RF input.",
         "Antenna on Pluto TX and on the spectrum analyzer input, fixed geometry."},
    };
    return s;
}

const SetupInfo& setup_info(const std::string& id) {
    for (auto& s : setups())
        if (id == s.id) return s;
    return setups().front();
}

const std::vector<TestDef>& tests() {
    static const std::vector<TestDef> t = {
        {"info", "Device identity", "none", {}, t_info, "Serial, firmware, AD9363/AD9364 mode, LO range, XO correction."},
        {"temperature", "Temperatures", "none", {}, t_temperature, "AD9361 and Zynq die temperatures."},
        {"pll", "LO PLL lock sweep", "none", {}, t_pll,
         "Tunes RX and TX LO across the whole range, checks VCO lock registers and readback."},
        {"digital_loopback", "Digital loopback (FPGA<->AD9361)", "none", {}, t_digital_loopback,
         "TX DMA tone looped inside the AD9361 back to RX DMA; checks data path SNR and frequency."},
        {"stream", "USB streaming integrity", "none", {}, t_stream,
         "Streams the loopback tone at several rates; counts phase jumps (dropped samples) and throughput."},
        {"rx_sweep", "RX frequency sweep", "gen_rx", {"gen"}, t_rx_sweep,
         "Generator CW at each frequency: conversion gain, XO ppm, SNR, image rejection, DC, SFDR."},
        {"rx_gain_steps", "RX gain linearity", "gen_rx", {"gen"}, t_rx_gain_steps,
         "Steps manual RX gain 0..70 dB with matched input level; checks gain step accuracy."},
        {"rx_nf", "RX noise figure", "gen_rx", {"gen"}, t_rx_nf,
         "Weak CW at max gain: NF = Pin - (tone - noise density) + 174 dB."},
        {"tx_loopback", "TX->RX loopback sweep", "tx_rx", {}, t_tx_loopback,
         "Own TX into own RX through an attenuator: TX image, LO leakage, level flatness, TX/RX synth agreement."},
        {"tx_atten_steps", "TX attenuator linearity", "tx_rx", {}, t_tx_atten_steps,
         "Steps TX attenuation with fixed RX gain; checks step accuracy."},
        {"tx_sa", "TX power & spurs (analyzer)", "tx_sa", {"sa"}, t_tx_sa,
         "Absolute TX power, image, LO leakage, harmonics and XO ppm measured on the spectrum analyzer."},
    };
    return t;
}

// ======================================================================== TestResult
std::string TestResult::metric(const std::string& name, json value, const std::string& unit,
                               const std::string& limit_key, bool abs_value, bool judged) {
    if (value.is_number_float() && !std::isfinite(value.get<double>())) value = nullptr;
    const json* lim = nullptr;
    if (!limit_key.empty() && limits && limits->contains(limit_key)) lim = &(*limits)[limit_key];
    std::string st = "info";
    if (judged && lim && value.is_number()) {
        double v = value.get<double>();
        st = cfg::judge(lim, abs_value ? std::abs(v) : v);
    }
    metrics[name] = {{"value", value}, {"unit", unit}, {"status", st}, {"limit", limit_key},
                     {"limit_text", cfg::limit_text(lim)}};
    return st;
}

void TestResult::msg(const std::string& text, const std::string& level) {
    messages.push_back({{"level", level}, {"text", text}});
    if (level == "warn" || level == "fail") forced.push_back(level);
}

void TestResult::finalize() {
    if (status == "skip" || status == "error" || status == "aborted") return;
    std::vector<std::string> st = forced;
    for (auto& [k, m] : metrics.items()) st.push_back(m["status"].get<std::string>());
    std::string w = cfg::worst(st, "pass");
    status = (w == "info" || w == "skip") ? "pass" : w;
}

json TestResult::to_json() const {
    return {{"id", id}, {"name", name}, {"setup", setup}, {"status", status}, {"headline", headline},
            {"duration_s", std::round(duration_s * 100) / 100}, {"metrics", metrics}, {"points", points},
            {"messages", messages}};
}

// ======================================================================== TestContext
void TestContext::check_abort() const {
    if (abort_flag && abort_flag->load()) throw AbortEx();
}

double TestContext::loss(const char* path, double f) const {
    const json& l = bench["losses_db"];
    return cfg::interp_loss(l.contains(path) ? l[path] : json(), f);
}

IGen& TestContext::require_gen() {
    if (!gen) throw SkipEx("signal generator not connected (Bench tab)");
    return *gen;
}

ISa& TestContext::require_sa() {
    if (!sa) throw SkipEx("spectrum analyzer not connected (Bench tab)");
    return *sa;
}

double TestContext::gen_set(double freq, double level_at_rx) {
    IGen& g = require_gen();
    double cap = bn(bench, "safety", "max_rx_input_dbm", -10);
    if (level_at_rx > cap) {
        logf("  safety: RX input request " + f1(level_at_rx) + " dBm clamped to " + f1(cap) + " dBm");
        level_at_rx = cap;
    }
    double l = loss("gen_to_rx", freq);
    double lvl = level_at_rx + l;
    double gmax = bn(bench, "signal_generator", "max_level_dbm", 10);
    if (lvl > gmax) {
        logf("  generator level " + f1(lvl) + " dBm limited to " + f1(gmax) + " dBm");
        lvl = gmax;
    }
    g.set_freq(freq);
    g.set_level(lvl);
    return lvl - l;
}

void TestContext::gen_output(bool on) {
    if (gen) {
        gen->output(on);
        gen_on = on;
    }
}

Meas TestContext::measure(double f_expected, double f_rf, const std::vector<double>& extra, double search_hz,
                          const std::string& label) {
    int n = int(bn(bench, "radio", "fft_size", 16384));
    int navg = int(bn(bench, "radio", "averages", 4));
    double fs = dev->sample_rate();
    sleep_s(bn(bench, "radio", "settle_s", 0.15));
    check_abort();
    auto x = dev->rx_capture(size_t(n) * navg);
    Meas m;
    m.spec = dsp::spectrum(x.data(), x.size(), fs, n, navg);
    if (search_hz < 0) search_hz = std::max(4 * fs / n, 40e-6 * std::abs(f_rf));
    m.r = dsp::analyze_tone(m.spec, f_expected, search_hz, extra);
    m.r.clip_frac = dsp::clip_fraction(x.data(), x.size());
    m.r.clipped = m.r.clip_frac > 1e-4;
    if (on_spectrum) on_spectrum(m.spec, label);
    return m;
}

// ======================================================================== runner
json run(TestContext& ctx, const std::vector<std::string>& ids, PromptFn prompt, ResultFn on_result,
         const std::string& tool) {
    std::string started = now_iso();
    json info;
    if (ctx.session && ctx.session->contains("info")) info = (*ctx.session)["info"];
    if (info.is_null()) {
        try {
            DeviceInfo d = ctx.dev->info();
            info = {{"uri", d.uri}, {"serial", d.serial}, {"hw_model", d.hw_model}, {"fw_version", d.fw_version},
                    {"phy_model", d.phy_model}, {"mode", d.mode}, {"lo_min_hz", d.lo_min_hz},
                    {"lo_max_hz", d.lo_max_hz}, {"xo_correction_hz", jnum(d.xo_correction_hz)}};
        } catch (std::exception& e) {
            info = {{"uri", ctx.dev->uri()}, {"serial", "unknown"}, {"error", e.what()}};
        }
        if (ctx.session) (*ctx.session)["info"] = info;
    }
    std::string mode = ctx.bench.value("mode", "conducted");
    json results = json::array();
    std::vector<std::string> statuses;
    bool aborted = false;
    auto safe_state = [&] {
        try { ctx.gen_output(false); } catch (...) {}
        try { ctx.dev->tx_stop(); } catch (...) {}
        try { ctx.dev->rx_stream_close(); } catch (...) {}
        try { ctx.dev->set_tx_atten(TX_ATTEN_MIN); } catch (...) {}
    };
    for (auto& su : setups()) {
        if (aborted) break;
        std::vector<const TestDef*> group;
        for (auto& id : ids)
            for (auto& t : tests())
                if (id == t.id && std::string(t.setup) == su.id) group.push_back(&t);
        if (group.empty()) continue;
        std::string answer = "ok";
        if (std::string(su.id) != "none" && prompt) answer = prompt(su.id, mode == "ota" ? su.ota : su.conducted);
        if (answer == "abort") {
            aborted = true;
            break;
        }
        for (const TestDef* td : group) {
            TestResult r;
            r.id = td->id;
            r.name = td->name;
            r.setup = td->setup;
            r.limits = &ctx.limits;
            if (answer == "skip") {
                r.status = "skip";
                r.msg("setup skipped by operator");
            } else {
                ctx.logf(std::string("== ") + td->name);
                ctx.prog(0, td->name);
                auto t0 = std::chrono::steady_clock::now();
                try {
                    ctx.check_abort();
                    td->fn(ctx, r);
                    r.finalize();
                } catch (SkipEx& e) {
                    r.status = "skip";
                    r.msg(e.what());
                } catch (AbortEx&) {
                    r.status = "aborted";
                    r.msg("aborted by operator");
                    aborted = true;
                } catch (std::exception& e) {
                    r.status = "error";
                    r.msg(std::string("exception: ") + e.what(), "fail");
                }
                safe_state();
                r.duration_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                std::string up = r.status;
                std::transform(up.begin(), up.end(), up.begin(), ::toupper);
                ctx.logf("   -> " + up + "  " + r.headline);
            }
            json j = r.to_json();
            results.push_back(j);
            statuses.push_back(r.status);
            if (on_result) on_result(j);
            if (aborted) break;
        }
    }
    json gen_idn = ctx.gen ? json(ctx.gen->idn()) : json(nullptr);
    json sa_idn = ctx.sa ? json(ctx.sa->idn()) : json(nullptr);
    return {{"schema", cfg::SCHEMA}, {"tool", tool}, {"tool_version", cfg::TOOL_VERSION}, {"started", started},
            {"finished", now_iso()}, {"device", info},
            {"bench", {{"mode", mode}, {"generator", gen_idn}, {"analyzer", sa_idn},
                       {"losses_db", ctx.bench["losses_db"]}, {"radio", ctx.bench["radio"]}}},
            {"tests", results}, {"overall", cfg::worst(statuses, "skip")}, {"aborted", aborted}};
}

std::string report_markdown(const json& rep) {
    auto up = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), ::toupper);
        return s;
    };
    const json& d = rep["device"];
    auto gs = [](const json& j, const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : ""; };
    std::string s = "# Pluto health check - " + gs(d, "serial") + "\n\n";
    s += "* Overall: **" + up(rep["overall"].get<std::string>()) + "**\n";
    s += "* Started: " + rep["started"].get<std::string>() + "  (tool: " + rep["tool"].get<std::string>() + " " +
         rep["tool_version"].get<std::string>() + ")\n";
    s += "* Model: " + gs(d, "hw_model") + "  | firmware " + gs(d, "fw_version") + " | " + gs(d, "mode") + "\n";
    s += "* URI: " + gs(d, "uri") + "\n";
    s += "* Bench: mode " + rep["bench"]["mode"].get<std::string>() + ", generator " + rep["bench"]["generator"].dump() +
         ", analyzer " + rep["bench"]["analyzer"].dump() + "\n\n";
    s += "| Test | Status | Summary |\n|---|---|---|\n";
    for (auto& t : rep["tests"])
        s += "| " + t["name"].get<std::string>() + " | " + up(t["status"].get<std::string>()) + " | " +
             t["headline"].get<std::string>() + " |\n";
    for (auto& t : rep["tests"]) {
        s += "\n## " + t["name"].get<std::string>() + " - " + up(t["status"].get<std::string>()) + "\n\n";
        for (auto& [k, m] : t["metrics"].items()) {
            std::string v = m["value"].is_number_float() ? f1(m["value"].get<double>(), 3)
                            : m["value"].is_string()     ? m["value"].get<std::string>()
                                                         : m["value"].dump();
            std::string lim = m["limit_text"].get<std::string>();
            s += "* " + k + ": " + v + " " + m["unit"].get<std::string>() + " - " + m["status"].get<std::string>() +
                 (lim.empty() ? "" : " (" + lim + ")") + "\n";
        }
        for (auto& msg : t["messages"])
            s += "* [" + msg["level"].get<std::string>() + "] " + msg["text"].get<std::string>() + "\n";
    }
    return s;
}

std::string save_report(const json& rep) {
    std::string serial = rep["device"].value("serial", "unknown");
    if (serial.empty()) serial = "unknown";
    for (auto& ch : serial)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '.' || ch == '-')) ch = '_';
    if (serial.size() > 64) serial.resize(64);
    std::string ts = rep["started"].get<std::string>();
    ts.erase(std::remove_if(ts.begin(), ts.end(), [](char ch) { return ch == '-' || ch == ':'; }), ts.end());
    std::replace(ts.begin(), ts.end(), 'T', '_');
    auto base = cfg::results_dir() / serial / (ts + "_" + rep["tool"].get<std::string>());
    auto jp = base;
    jp += ".json";
    auto mp = base;
    mp += ".md";
    cfg::save_json(jp, rep);
    std::ofstream(mp, std::ios::binary) << report_markdown(rep);
    return jp.string();
}

}  // namespace checks
