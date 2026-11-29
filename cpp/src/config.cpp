#include "config.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace cfg {

namespace {
fs::path g_root;

const char* DEFAULT_BENCH = R"JSON({
  "mode": "conducted",
  "signal_generator": {"enabled": true, "profile": "rs_smbv100b", "address": "192.168.1.100", "port": 5025,
                       "max_freq_hz": 3.0e9, "max_level_dbm": 10.0},
  "spectrum_analyzer": {"enabled": false, "profile": "generic", "address": "192.168.1.101", "port": 5025,
                        "max_freq_hz": 3.0e9, "ref_level_dbm": 10.0, "commands": {}},
  "losses_db": {"gen_to_rx": [[100e6, 30.0], [6e9, 30.0]], "tx_to_rx": [[100e6, 30.0], [6e9, 30.0]],
                "tx_to_sa": [[100e6, 0.5], [6e9, 1.5]]},
  "safety": {"max_rx_input_dbm": -10.0, "max_tx_atten_into_rx_db": -10.0},
  "radio": {"sample_rate_hz": 2.5e6, "rf_bandwidth_hz": 2.0e6, "fft_size": 16384, "averages": 4, "settle_s": 0.15},
  "pll": {"points": 40},
  "stream": {"rates_hz": [2.5e6, 4.0e6, 6.0e6], "required_hz": 2.5e6, "desired_hz": 4.0e6, "duration_s": 3.0,
             "block_samples": 65536},
  "rx_sweep": {"freqs_hz": [100e6, 200e6, 350e6, 500e6, 750e6, 1000e6, 1250e6, 1500e6, 1750e6, 2000e6, 2250e6,
                            2500e6, 2750e6, 2990e6],
               "tone_offset_hz": 300e3, "level_at_rx_dbm": -50.0, "gain_db": 30},
  "rx_gain_steps": {"freq_hz": 1000e6, "gains_db": [0, 10, 20, 30, 40, 50, 60, 70], "reference_gain_db": 30,
                    "target_dbfs": -20.0},
  "rx_nf": {"freqs_hz": [433e6, 915e6, 1575e6, 2450e6], "gain_db": 70, "level_at_rx_dbm": -95.0},
  "tx_loopback": {"freqs_hz": [100e6, 350e6, 750e6, 1250e6, 1750e6, 2250e6, 2750e6, 3300e6, 3700e6, 4500e6,
                               5500e6, 5800e6],
                  "tone_offset_hz": 250e3, "rx_offset_hz": 500e3, "tx_atten_db": -10.0, "rx_gain_db": 10,
                  "amplitude": 0.5},
  "tx_atten_steps": {"freq_hz": 1000e6, "attens_db": [-10, -15, -20, -25, -30, -35, -40], "target_dbfs": -12.0},
  "tx_sa": {"freqs_hz": [100e6, 350e6, 750e6, 1250e6, 1750e6, 2250e6, 2750e6, 2990e6], "tone_offset_hz": 250e3,
            "tx_atten_db": 0.0, "amplitude": 0.5, "span_hz": 20e3, "rbw_hz": 1e3, "harmonics": 3}
})JSON";

bool has_bench(const fs::path& d) {
    std::error_code ec;
    return fs::exists(d / "config" / "bench.json", ec);
}
}  // namespace

void set_repo_root(const fs::path& p) { g_root = p; }

bool locate_root_from(const fs::path& start) {
    std::error_code ec;
    for (fs::path d = fs::absolute(start, ec); !d.empty(); d = d.parent_path()) {
        if (has_bench(d)) {
            g_root = d;
            return true;
        }
        if (d == d.parent_path()) break;
    }
    return false;
}

fs::path repo_root() {
    if (!g_root.empty()) return g_root;
    std::error_code ec;
    for (fs::path d = fs::current_path(ec); !d.empty(); d = d.parent_path()) {
        if (has_bench(d)) return g_root = d;
        if (d == d.parent_path()) break;
    }
    return g_root = fs::current_path(ec);
}

fs::path config_dir() { return repo_root() / "config"; }
fs::path results_dir() { return repo_root() / "results"; }
fs::path bench_file() { return config_dir() / "bench.json"; }
fs::path limits_file() { return config_dir() / "limits.json"; }

json default_bench() { return json::parse(DEFAULT_BENCH); }

json load_json(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    std::stringstream ss;
    ss << f.rdbuf();
    return json::parse(ss.str());
}

void save_json(const fs::path& p, const json& j) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot write " + p.string());
    f << j.dump(2) << "\n";
}

json load_bench() {
    json b = default_bench();
    try {
        b.merge_patch(load_json(bench_file()));
    } catch (...) {
    }
    return b;
}

json load_limits() {
    json out = json::object();
    try {
        const json file = load_json(limits_file());   // keep alive: items() only references it
        for (auto& [k, v] : file.items())
            if (!k.empty() && k[0] != '_') out[k] = v;
    } catch (...) {
    }
    return out;
}

double interp_loss(const json& table, double f) {
    if (table.is_null()) return 0.0;
    if (table.is_number()) return table.get<double>();
    std::vector<std::pair<double, double>> pts;
    for (auto& e : table)
        if (e.is_array() && e.size() >= 2) pts.emplace_back(e[0].get<double>(), e[1].get<double>());
    if (pts.empty()) return 0.0;
    std::sort(pts.begin(), pts.end());
    if (f <= pts.front().first) return pts.front().second;
    if (f >= pts.back().first) return pts.back().second;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        auto [f0, l0] = pts[i];
        auto [f1, l1] = pts[i + 1];
        if (f0 <= f && f <= f1) return f1 <= f0 ? l0 : l0 + (l1 - l0) * (f - f0) / (f1 - f0);
    }
    return pts.back().second;
}

std::string judge(const json* lim, double v) {
    if (!lim || !lim->is_object() || std::isnan(v)) return "info";
    auto has = [&](const char* k) { return lim->contains(k) && (*lim)[k].is_number(); };
    if (has("fail_above") && v > (*lim)["fail_above"].get<double>()) return "fail";
    if (has("fail_below") && v < (*lim)["fail_below"].get<double>()) return "fail";
    if (has("warn_above") && v > (*lim)["warn_above"].get<double>()) return "warn";
    if (has("warn_below") && v < (*lim)["warn_below"].get<double>()) return "warn";
    return "pass";
}

std::string limit_text(const json* lim) {
    if (!lim || !lim->is_object()) return "";
    std::string out;
    const char* keys[4][2] = {{"warn_above", "warn >"}, {"fail_above", "fail >"},
                              {"warn_below", "warn <"}, {"fail_below", "fail <"}};
    for (auto& k : keys) {
        if (!lim->contains(k[0])) continue;
        char buf[64];
        std::snprintf(buf, sizeof buf, "%s %g", k[1], (*lim)[k[0]].get<double>());
        if (!out.empty()) out += ", ";
        out += buf;
    }
    return out;
}

int status_rank(const std::string& s) {
    if (s == "pass") return 1;
    if (s == "warn") return 2;
    if (s == "fail") return 3;
    if (s == "error") return 4;
    return 0;
}

std::string worst(const std::vector<std::string>& statuses, const std::string& dflt) {
    if (statuses.empty()) return dflt;
    std::string out = statuses.front();
    for (auto& s : statuses)
        if (status_rank(s) > status_rank(out)) out = s;
    return out;
}

double num(const json& j, const char* key, double dflt) {
    if (j.is_object() && j.contains(key) && j[key].is_number()) return j[key].get<double>();
    return dflt;
}

}  // namespace cfg
