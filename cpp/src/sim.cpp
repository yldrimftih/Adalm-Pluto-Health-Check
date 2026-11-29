#include "sim.hpp"

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <thread>

#include "config.hpp"

namespace {
constexpr double PI = 3.14159265358979323846;
constexpr double SIM_EXTRA_LOSS_DB = 0.2;

struct Dip { bool on; double fc, w, depth; };
struct Unit {
    const char* serial;
    double xo_ppm, gain_off, nf, rx_img, tx_dbm, tx_img, tx_lo;
    Dip dip;
    double unlock_above;   // 0 = never
    double max_clean_rate;
    const char* phy;
    double lo_min, lo_max, temp;
};

const Unit UNITS[] = {
    {"SIM0001-GOOD", 2.1, 0.0, 4.5, 52.0, 1.0, 42.0, -42.0, {false, 0, 0, 0}, 0, 6.5e6, "ad9363a", 325e6, 3.8e9, 41.0},
    {"SIM0002-GOOD", -4.8, -0.8, 5.0, 49.0, 0.2, 40.0, -39.0, {false, 0, 0, 0}, 0, 6.5e6, "ad9364", 70e6, 6.0e9, 44.0},
    {"SIM0003-WEAK", 13.5, -2.0, 11.5, 33.0, -7.0, 27.0, -24.0, {true, 2.4e9, 250e6, 12.0}, 3.72e9, 3.5e6, "ad9363a",
     325e6, 3.8e9, 58.0},
};
constexpr int NUM_UNITS = 3;
}  // namespace

double SimWorld::loss(const char* path, double f) {
    const auto& l = bench["losses_db"];
    return cfg::interp_loss(l.contains(path) ? l[path] : nlohmann::json(), f) + SIM_EXTRA_LOSS_DB;
}

std::vector<FoundDevice> sim_scan() {
    std::vector<FoundDevice> out;
    for (int i = 0; i < NUM_UNITS; ++i)
        out.push_back({"sim:" + std::to_string(i), std::string("Simulated PlutoSDR ") + UNITS[i].serial, UNITS[i].serial});
    return out;
}

class SimRadio : public IRadio {
public:
    SimRadio(SimWorld* w, const std::string& uri) : w_(w), uri_(uri) {
        index_ = std::stoi(uri.substr(uri.find(':') + 1));
        if (index_ < 0 || index_ >= NUM_UNITS) throw std::runtime_error("no such simulated unit: " + uri);
        p_ = UNITS[index_];
        rng_.seed(100 + index_);
    }

    bool is_sim() const override { return true; }
    std::string uri() const override { return uri_; }

    DeviceInfo info() override {
        DeviceInfo d;
        d.uri = uri_;
        d.serial = p_.serial;
        d.hw_model = "Analog Devices PlutoSDR Rev.C (Z7010-AD9363A) [SIMULATED]";
        d.hw_model_variant = "0";
        d.fw_version = "v0.38-sim";
        d.phy_model = p_.phy;
        d.kernel = "sim";
        d.backend = "sim";
        d.lo_min_hz = p_.lo_min;
        d.lo_max_hz = p_.lo_max;
        d.xo_correction_hz = 40e6;
        d.mode = p_.lo_max > 3.9e9 ? "AD9364 (70 MHz-6 GHz)" : "AD9363 (325 MHz-3.8 GHz)";
        return d;
    }

    Temps temperatures() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        double rise = tx_iq_.empty() ? 0.0 : 4.0;
        std::normal_distribution<double> nd(0, 0.2);
        return {p_.temp + rise + nd(rng_), p_.temp + 7 + rise + nd(rng_)};
    }

    std::pair<double, double> lo_range() override { return {p_.lo_min, p_.lo_max}; }
    std::pair<double, double> rx_gain_range() override { return {-3.0, 71.0}; }
    double set_sample_rate(double fs) override { return fs_ = double(std::llround(fs)); }
    double sample_rate() override { return fs_; }
    void set_rf_bw(double bw) override { bw_ = bw; }

    double check_lo(double f) {
        if (f < p_.lo_min || f > p_.lo_max) throw std::runtime_error("LO outside range");
        return std::round(f / 2.0) * 2.0;
    }
    double set_rx_lo(double f) override { return rx_lo_ = check_lo(f); }
    double set_tx_lo(double f) override { return tx_lo_ = check_lo(f); }
    double set_rx_gain(double g, const std::string& mode) override {
        if (mode == "manual") gain_ = std::min(std::max(std::round(g), -3.0), 71.0);
        return gain_;
    }
    double set_tx_atten(double a) override { return atten_ = std::max(TX_ATTEN_MIN, std::min(0.0, std::round(a * 4) / 4)); }
    std::pair<int, int> pll_lock() override {
        double ua = p_.unlock_above;
        return {(ua > 0 && rx_lo_ > ua) ? 0 : 1, (ua > 0 && tx_lo_ > ua) ? 0 : 1};
    }
    void set_loopback(int mode) override { loopback_ = mode; }

    // dBFS minus dBm at the RX port for the current gain
    double conv(double f) const {
        double c = gain_ - 10.0 + p_.gain_off - 1.0 * f / 1e9 + 0.4 * std::sin(gain_ / 9.0);
        if (p_.dip.on) c -= p_.dip.depth * std::exp(-std::pow((f - p_.dip.fc) / p_.dip.w, 2));
        return c;
    }
    double nf(double f) const { return p_.nf + 0.4 * f / 1e9 + std::max(0.0, 55.0 - gain_) * 0.3; }

    std::vector<std::pair<double, double>> tx_components() {
        std::lock_guard<std::recursive_mutex> lk(m_);
        std::vector<std::pair<double, double>> c;
        if (tx_iq_.empty()) return c;
        double e = p_.xo_ppm * 1e-6, F = tx_lo_, ft = tx_f_;
        double base = p_.tx_dbm + 20 * std::log10(std::max(tx_amp_, 1e-9) / 0.5) + atten_ * 1.01 - 1.2 * F / 1e9;
        if (p_.dip.on) base -= 0.5 * p_.dip.depth * std::exp(-std::pow((F - p_.dip.fc) / p_.dip.w, 2));
        c.push_back({(F + ft) * (1 + e), base});
        c.push_back({(F - ft) * (1 + e), base - p_.tx_img});
        c.push_back({F * (1 + e), base + p_.tx_lo});
        for (int h = 2; h <= 3; ++h) c.push_back({h * (F + ft) * (1 + e), base - 30.0 - 10.0 * (h - 2)});
        return c;
    }

    std::vector<dsp::cf> synth(size_t n, size_t extra = 0) {
        std::lock_guard<std::recursive_mutex> lk(m_);
        std::normal_distribution<double> nd(0, 1);
        std::vector<std::complex<double>> x(n);
        const double t0 = double(t_index_);
        t_index_ += n + extra;
        if (loopback_ == 1) {
            double s = std::pow(10.0, -80 / 20.0) / std::sqrt(2.0);
            for (size_t i = 0; i < n; ++i) {
                std::complex<double> v(0, 0);
                if (!tx_iq_.empty()) {
                    auto& t = tx_iq_[(tx_pos_ + i) % tx_iq_.size()];
                    v = {t.real(), t.imag()};
                }
                x[i] = v + std::complex<double>(nd(rng_) * s, nd(rng_) * s);
            }
            if (!tx_iq_.empty()) tx_pos_ = (tx_pos_ + n + extra) % tx_iq_.size();
        } else {
            double e = p_.xo_ppm * 1e-6, lo = rx_lo_;
            double n_dbfs_hz = dsp::KT_DBM_HZ + nf(lo) + conv(lo);
            double sigma = std::sqrt(std::pow(10.0, n_dbfs_hz / 10) * fs_ + std::pow(10.0, -145 / 10.0) * fs_) / std::sqrt(2.0);
            for (size_t i = 0; i < n; ++i) x[i] = {nd(rng_) * sigma, nd(rng_) * sigma};
            std::vector<std::pair<double, double>> src;
            {
                std::lock_guard<std::recursive_mutex> wl(w_->m);
                if (w_->setup == "gen_rx" && w_->gen_on)
                    src.push_back({w_->gen_freq, w_->gen_level - w_->loss("gen_to_rx", w_->gen_freq)});
                if (w_->setup == "tx_rx" && !tx_iq_.empty())
                    for (auto& [f, p] : tx_components()) src.push_back({f, p - w_->loss("tx_to_rx", f)});
            }
            for (auto& [frf, pdbm] : src) {
                double fbb = frf / (1 + e) - lo;
                if (std::abs(fbb) > 0.45 * fs_) continue;
                double amp = std::pow(10.0, (pdbm + conv(frf)) / 20);
                double img = amp * std::pow(10.0, -p_.rx_img / 20);
                double w = 2 * PI * fbb / fs_;
                for (size_t i = 0; i < n; ++i) {
                    double ph = w * (t0 + double(i));
                    x[i] += amp * std::polar(1.0, ph + 0.3) + img * std::polar(1.0, -(ph + 1.1));
                }
            }
            double dc = std::pow(10.0, -58 / 20.0);
            for (auto& v : x) v += dc;
        }
        std::vector<dsp::cf> out(n);
        auto q = [](double v) { return std::max(-2048.0, std::min(2047.0, std::round(v * 2048))) / 2048.0; };
        for (size_t i = 0; i < n; ++i) out[i] = dsp::cf(float(q(x[i].real())), float(q(x[i].imag())));
        return out;
    }

    std::vector<dsp::cf> rx_capture(size_t n) override { return synth(n); }

    void rx_stream_open(size_t block) override {
        block_ = block;
        have_deadline_ = false;
    }

    std::vector<dsp::cf> rx_stream_read() override {
        size_t n = block_ ? block_ : 16384, drop = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(m_);
            std::uniform_real_distribution<double> u(0, 1);
            if (fs_ > p_.max_clean_rate && u(rng_) < 0.3) drop = std::uniform_int_distribution<size_t>(1000, 19999)(rng_);
        }
        auto now = std::chrono::steady_clock::now();
        if (!have_deadline_) {
            deadline_ = now;
            have_deadline_ = true;
        }
        deadline_ += std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(double(n + drop) / fs_));
        std::this_thread::sleep_until(deadline_);
        return synth(n, drop);
    }

    void rx_stream_close() override { block_ = 0; }

    void tx_start(const std::vector<dsp::cf>& iq) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        tx_iq_ = iq;
        tx_pos_ = 0;
        // dominant tone: correlate against the FFT peak (simple DFT on a power-of-two prefix is overkill;
        // estimate frequency from the average phase step, amplitude from RMS)
        std::complex<double> acc(0, 0);
        double pw = 0;
        for (size_t i = 0; i < iq.size(); ++i) {
            std::complex<double> a(iq[i].real(), iq[i].imag());
            pw += std::norm(a);
            if (i) {
                std::complex<double> b(iq[i - 1].real(), iq[i - 1].imag());
                acc += a * std::conj(b);
            }
        }
        tx_f_ = std::arg(acc) / (2 * PI) * fs_;
        tx_amp_ = std::sqrt(pw / std::max<size_t>(1, iq.size()));
        std::lock_guard<std::recursive_mutex> wl(w_->m);
        w_->active_dut = this;
    }

    void tx_stop() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        tx_iq_.clear();
    }

    bool tx_active() const override { return !tx_iq_.empty(); }

    ~SimRadio() override {
        std::lock_guard<std::recursive_mutex> wl(w_->m);
        if (w_->active_dut == this) w_->active_dut = nullptr;
    }

private:
    SimWorld* w_;
    std::string uri_;
    int index_ = 0;
    Unit p_{};
    std::mt19937_64 rng_;
    std::recursive_mutex m_;
    double fs_ = 2.5e6, bw_ = 2e6, rx_lo_ = 1e9, tx_lo_ = 1e9, gain_ = 30, atten_ = TX_ATTEN_MIN;
    int loopback_ = 0;
    std::vector<dsp::cf> tx_iq_;
    double tx_f_ = 0, tx_amp_ = 0;
    size_t tx_pos_ = 0, t_index_ = 0, block_ = 0;
    bool have_deadline_ = false;
    std::chrono::steady_clock::time_point deadline_;
};

std::unique_ptr<IRadio> open_sim(SimWorld* world, const std::string& uri) {
    return std::make_unique<SimRadio>(world, uri);
}

namespace {
class SimGen : public IGen {
public:
    explicit SimGen(SimWorld* w) : w_(w) {}
    std::string idn() override { return "Rohde&Schwarz,SMBV100B,SIM-000000,5.00.000 (simulated)"; }
    void set_freq(double hz) override { std::lock_guard<std::recursive_mutex> l(w_->m); w_->gen_freq = hz; }
    void set_level(double dbm) override { std::lock_guard<std::recursive_mutex> l(w_->m); w_->gen_level = dbm; }
    void output(bool on) override { std::lock_guard<std::recursive_mutex> l(w_->m); w_->gen_on = on; }

private:
    SimWorld* w_;
};

class SimSa : public ISa {
public:
    explicit SimSa(SimWorld* w) : w_(w), rng_(7) {}
    std::string idn() override { return "Simulated,SpectrumAnalyzer,SIM-1,1.0"; }
    std::pair<double, double> measure_peak(double center, double span, double rbw, double) override {
        std::vector<std::pair<double, double>> comps;
        SimRadio* dut = nullptr;
        std::string setup;
        {
            std::lock_guard<std::recursive_mutex> l(w_->m);   // copy state, never hold both locks
            setup = w_->setup;
            dut = w_->active_dut;
            if (setup == "gen_sa" && w_->gen_on) comps.push_back({w_->gen_freq, w_->gen_level - 30.0 - SIM_EXTRA_LOSS_DB});
        }
        if (setup == "tx_sa" && dut)
            for (auto& [f, p] : dut->tx_components()) comps.push_back({f, p - w_->loss("tx_to_sa", f)});
        std::normal_distribution<double> nd(0, 1);
        double floor = -100.0 + 10 * std::log10(std::max(rbw, 1.0) / 1e3);
        std::pair<double, double> best{center, floor + nd(rng_)};
        for (auto& [f, p] : comps)
            if (std::abs(f - center) <= span / 2 && p > best.second) {
                double step = span / 1000.0;
                best = {std::round(f / step) * step, p + 0.05 * nd(rng_)};
            }
        return best;
    }

private:
    SimWorld* w_;
    std::mt19937_64 rng_;
};
}  // namespace

std::unique_ptr<IGen> make_sim_gen(SimWorld* world) { return std::make_unique<SimGen>(world); }
std::unique_ptr<ISa> make_sim_sa(SimWorld* world) { return std::make_unique<SimSa>(world); }
