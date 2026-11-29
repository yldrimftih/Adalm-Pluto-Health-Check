#include "compare.hpp"

#include <algorithm>
#include <cmath>

#include "config.hpp"

namespace compare {

const std::vector<Column>& columns() {
    static const std::vector<Column> c = {
        {"temperature", "temp_ad9361_c", "AD9361 C"},
        {"pll", "pll_unlocked", "PLL unlocks"},
        {"digital_loopback", "dloop_snr_db", "DigLoop SNR"},
        {"stream", "stream_max_clean_msps", "Clean MSPS"},
        {"rx_sweep", "xo_ppm", "XO ppm"},
        {"rx_sweep", "rx_conv_median_db", "RX conv dB"},
        {"rx_sweep", "rx_snr_min_db", "RX SNR min"},
        {"rx_sweep", "rx_image_rej_min_db", "RX image"},
        {"rx_gain_steps", "rx_gain_step_err_max_db", "Gain err"},
        {"rx_nf", "rx_nf_max_db", "NF max"},
        {"tx_loopback", "tx_loop_image_rej_min_db", "TX image"},
        {"tx_loopback", "tx_loop_lo_leak_max_dbc", "TX LO leak"},
        {"tx_atten_steps", "tx_atten_step_err_max_db", "Atten err"},
        {"tx_sa", "tx_power_median_dbm", "TX dBm (SA)"},
        {"tx_sa", "tx_xo_ppm", "TX XO ppm"},
    };
    return c;
}

const std::vector<Curve>& curves() {
    static const std::vector<Curve> c = {
        {"rx_sweep", "freq_hz", "conv_db", "RX conversion gain [dB]", true},
        {"rx_sweep", "freq_hz", "snr_db", "RX SNR [dB]", false},
        {"rx_sweep", "freq_hz", "image_rej_db", "RX image rejection [dB]", false},
        {"rx_sweep", "freq_hz", "ppm", "XO error from RX [ppm]", false},
        {"rx_nf", "freq_hz", "nf_db", "RX noise figure [dB]", false},
        {"tx_loopback", "freq_hz", "level_norm_db", "TX->RX loop level, gain-normalised [dB]", true},
        {"tx_loopback", "freq_hz", "tx_image_rej_db", "TX image rejection (loop) [dB]", false},
        {"tx_loopback", "freq_hz", "tx_lo_leak_dbc", "TX LO leakage (loop) [dBc]", false},
        {"tx_sa", "freq_hz", "tx_dbm", "TX power (analyzer) [dBm]", true},
    };
    return c;
}

std::map<std::string, Unit> load_units() {
    std::vector<json> reps;
    std::error_code ec;
    auto root = cfg::results_dir();
    if (cfg::fs::exists(root, ec))
        for (auto& d : cfg::fs::directory_iterator(root, ec)) {
            if (!d.is_directory()) continue;
            for (auto& f : cfg::fs::directory_iterator(d.path(), ec)) {
                if (f.path().extension() != ".json") continue;
                try {
                    json r = cfg::load_json(f.path());
                    if (r.value("schema", "") == cfg::SCHEMA) reps.push_back(std::move(r));
                } catch (...) {
                }
            }
        }
    std::sort(reps.begin(), reps.end(),
              [](const json& a, const json& b) { return a.value("started", "") < b.value("started", ""); });
    std::map<std::string, Unit> units;
    for (auto& r : reps) {
        std::string serial = r["device"].value("serial", "");
        if (serial.empty()) serial = "unknown";
        Unit& u = units[serial];
        u.device = r["device"];
        for (auto& t : r["tests"]) {
            std::string st = t.value("status", "");
            if (st == "skip" || st == "aborted") continue;
            json tt = t;
            tt["_started"] = r.value("started", "");
            tt["_tool"] = r.value("tool", "");
            u.tests[t["id"].get<std::string>()] = tt;
        }
    }
    for (auto& [s, u] : units) {
        std::vector<std::string> st;
        for (auto& [id, t] : u.tests) {
            st.push_back(t["status"].get<std::string>());
            u.last_run = std::max(u.last_run, t["_started"].get<std::string>());
        }
        u.overall = cfg::worst(st, "skip");
    }
    return units;
}

std::pair<std::vector<double>, std::vector<double>> curve(const Unit& u, const Curve& c) {
    std::vector<std::pair<double, double>> pts;
    auto it = u.tests.find(c.test);
    if (it != u.tests.end())
        for (auto& p : it->second["points"])
            if (p.contains(c.x) && p.contains(c.y) && p[c.x].is_number() && p[c.y].is_number())
                pts.push_back({p[c.x].get<double>(), p[c.y].get<double>()});
    std::sort(pts.begin(), pts.end());
    std::pair<std::vector<double>, std::vector<double>> out;
    for (auto& [x, y] : pts) {
        out.first.push_back(x);
        out.second.push_back(y);
    }
    return out;
}

std::map<std::string, std::map<std::string, std::pair<double, std::string>>> fleet_deviation(
    const std::map<std::string, Unit>& units, const json& limits) {
    std::map<std::string, std::map<std::string, std::pair<double, std::string>>> out;
    const json* lim = limits.contains("fleet_dev_db") ? &limits["fleet_dev_db"] : nullptr;
    for (auto& c : curves()) {
        if (!c.fleet) continue;
        std::map<long long, std::vector<double>> by_x;
        std::map<std::string, std::map<long long, double>> per;
        for (auto& [s, u] : units) {
            auto [xs, ys] = curve(u, c);
            for (size_t i = 0; i < xs.size(); ++i) {
                long long x = std::llround(xs[i]);
                per[s][x] = ys[i];
                by_x[x].push_back(ys[i]);
            }
        }
        std::map<long long, double> med;
        for (auto& [x, v] : by_x)
            if (v.size() >= 3) {
                std::sort(v.begin(), v.end());
                size_t n = v.size();
                med[x] = n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
            }
        if (med.empty()) continue;
        for (auto& [s, pts] : per) {
            double d = -1;
            for (auto& [x, y] : pts)
                if (med.count(x)) d = std::max(d, std::abs(y - med[x]));
            if (d >= 0) out[s][c.label] = {d, cfg::judge(lim, d)};
        }
    }
    return out;
}

}  // namespace compare
