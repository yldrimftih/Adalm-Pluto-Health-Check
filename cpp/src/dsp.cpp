#include "dsp.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <numeric>
#include <stdexcept>

namespace dsp {

namespace {
constexpr double PI = 3.14159265358979323846;
using cd = std::complex<double>;

std::mutex g_cache_mtx;
std::map<int, std::vector<double>> g_windows;
std::map<int, std::vector<cd>> g_twiddles;

const std::vector<double>& window(int n) {
    std::lock_guard<std::mutex> lk(g_cache_mtx);
    auto it = g_windows.find(n);
    if (it != g_windows.end()) return it->second;
    std::vector<double> w(n);
    for (int k = 0; k < n; ++k)
        w[k] = BH4[0] - BH4[1] * std::cos(2 * PI * k / n) + BH4[2] * std::cos(4 * PI * k / n) -
               BH4[3] * std::cos(6 * PI * k / n);
    return g_windows.emplace(n, std::move(w)).first->second;
}

const std::vector<cd>& twiddles(int n) {
    std::lock_guard<std::mutex> lk(g_cache_mtx);
    auto it = g_twiddles.find(n);
    if (it != g_twiddles.end()) return it->second;
    std::vector<cd> t(n / 2);
    for (int k = 0; k < n / 2; ++k) t[k] = std::polar(1.0, -2 * PI * k / n);
    return g_twiddles.emplace(n, std::move(t)).first->second;
}

void fft(std::vector<cd>& a) {
    const size_t n = a.size();
    if (n == 0 || (n & (n - 1))) throw std::runtime_error("FFT size must be a power of two");
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    const auto& tw = twiddles(int(n));
    for (size_t len = 2; len <= n; len <<= 1) {
        const size_t half = len / 2, step = n / len;
        for (size_t i = 0; i < n; i += len)
            for (size_t j = 0; j < half; ++j) {
                cd u = a[i + j], v = a[i + j + half] * tw[j * step];
                a[i + j] = u + v;
                a[i + j + half] = u - v;
            }
    }
}

int peak_near(const Spectrum& s, double f, int half) {
    int k0 = s.bin_of(f);
    int lo = std::max(0, k0 - half), hi = std::min(s.n - 1, k0 + half);
    int best = lo;
    for (int k = lo; k <= hi; ++k)
        if (s.p[k] > s.p[best]) best = k;
    return best;
}

std::pair<double, int> lobe_sum(const Spectrum& s, int k) {
    int lo = std::max(0, k - LOBE_HALF), hi = std::min(s.n - 1, k + LOBE_HALF);
    double sum = 0;
    for (int i = lo; i <= hi; ++i) sum += s.p[i];
    return {sum, hi - lo + 1};
}

double interp_freq(const Spectrum& s, int k) {
    double d = 0;
    if (k > 0 && k < s.n - 1) {
        double a = db10(s.p[k - 1]), b = db10(s.p[k]), c = db10(s.p[k + 1]);
        double den = a - 2 * b + c;
        if (den != 0) d = 0.5 * (a - c) / den;
        d = std::min(std::max(d, -0.5), 0.5);
    }
    return s.freq_of(k + d);
}

std::vector<char> noise_mask(const Spectrum& s, const std::vector<double>& excl, int guard) {
    std::vector<char> m(s.n);
    for (int k = 0; k < s.n; ++k) m[k] = std::abs(s.freq_of(k)) <= BAND_FRACTION * s.fs / 2;
    for (double fx : excl) {
        int k = s.bin_of(fx);
        for (int i = std::max(0, k - guard); i < std::min(s.n, k + guard + 1); ++i) m[i] = 0;
    }
    return m;
}

struct Comp { double p; bool limited; int k; };

Comp component_power(const Spectrum& s, double f, double noise_bin, int search_bins) {
    int k = peak_near(s, f, search_bins);
    auto [sum, cnt] = lobe_sum(s, k);
    double pw = (sum - cnt * noise_bin) / s.enbw;
    double floor = 2.0 * noise_bin / s.enbw;
    if (pw < floor) return {floor, true, k};
    return {pw, false, k};
}
}  // namespace

double db10(double x) { return 10.0 * std::log10(std::max(x, TINY)); }

int Spectrum::bin_of(double f) const {
    // nearbyint = round-half-even, same as Python's round()
    int k = int(std::nearbyint(f * n / fs)) + n / 2;
    return std::min(std::max(k, 0), n - 1);
}

std::vector<double> Spectrum::db() const {
    std::vector<double> out(p.size());
    for (size_t i = 0; i < p.size(); ++i) out[i] = db10(p[i]);
    return out;
}

Spectrum spectrum(const cf* x, size_t len, double fs, int nfft, int navg) {
    int nseg = int(len / size_t(nfft));
    if (navg > 0) nseg = std::min(nseg, navg);
    if (nseg < 1) throw std::runtime_error("not enough samples for one FFT");
    const auto& w = window(nfft);
    double sw = std::accumulate(w.begin(), w.end(), 0.0);
    double sw2 = 0;
    for (double v : w) sw2 += v * v;
    std::vector<double> acc(nfft, 0.0);
    std::vector<cd> buf(nfft);
    for (int s = 0; s < nseg; ++s) {
        const cf* seg = x + size_t(s) * nfft;
        for (int k = 0; k < nfft; ++k) buf[k] = cd(seg[k].real(), seg[k].imag()) * w[k];
        fft(buf);
        for (int k = 0; k < nfft; ++k) acc[k] += std::norm(buf[k]);
    }
    Spectrum out;
    out.fs = fs;
    out.n = nfft;
    out.enbw = nfft * sw2 / (sw * sw);
    out.p.resize(nfft);
    const double norm = 1.0 / (nseg * sw * sw);
    for (int k = 0; k < nfft; ++k) out.p[(k + nfft / 2) % nfft] = acc[k] * norm;   // fftshift
    return out;
}

ToneResult analyze_tone(const Spectrum& s, double f_expected, double search_hz, const std::vector<double>& extra) {
    ToneResult r;
    const double binhz = s.fs / s.n;
    int half = std::max(2, int(std::ceil(search_hz / binhz)));
    int k_pos = peak_near(s, f_expected, half);
    int k_neg = peak_near(s, -f_expected, half);
    r.inverted = s.p[k_neg] > 4.0 * s.p[k_pos];
    int k = r.inverted ? k_neg : k_pos;
    double f_meas = interp_freq(s, k);
    double f_img = -f_meas;
    std::vector<double> excl = {f_meas, f_img, 0.0};
    excl.insert(excl.end(), extra.begin(), extra.end());
    auto mask = noise_mask(s, excl, GUARD);

    double nsum = 0, lsum = 0;
    long nc = 0, lc = 0;
    for (int i = 0; i < s.n; ++i) {
        if (!mask[i]) continue;
        nsum += s.p[i];
        ++nc;
        if (std::abs(s.freq_of(i) - f_meas) <= LOCAL_NOISE_HZ) {
            lsum += s.p[i];
            ++lc;
        }
    }
    double noise_bin = nc ? nsum / nc : TINY;
    double local_bin = lc >= 16 ? lsum / lc : noise_bin;

    auto [ts, tc] = lobe_sum(s, k);
    double p_tone = std::max((ts - tc * noise_bin) / s.enbw, TINY);
    Comp img = component_power(s, f_img, noise_bin, 2);
    Comp dc = component_power(s, 0.0, noise_bin, 2);

    int sguard = std::max(GUARD, int(std::ceil(SPUR_GUARD_HZ / binhz)));
    auto smask = noise_mask(s, excl, sguard);
    int ks = -1;
    for (int i = 0; i < s.n; ++i)
        if (smask[i] && (ks < 0 || s.p[i] > s.p[ks])) ks = i;
    if (ks >= 0) {
        double p_spur = std::max(s.p[ks] - noise_bin, 2.0 * noise_bin / s.enbw);
        r.has_spur = true;
        r.sfdr_db = db10(p_tone / p_spur);
        r.spur_freq_hz = s.freq_of(ks);
    }

    const double to_density = s.n / (s.enbw * s.fs);
    const double noise_band = noise_bin * s.n / s.enbw * BAND_FRACTION;
    double true_freq = r.inverted ? -f_meas : f_meas;
    r.freq_hz = true_freq;
    r.freq_err_hz = true_freq - f_expected;
    r.tone_dbfs = db10(p_tone);
    r.p_tone = p_tone;
    r.noise_bin = noise_bin;
    r.noise_dbfs_hz = db10(noise_bin * to_density);
    r.local_noise_dbfs_hz = db10(local_bin * to_density);
    r.snr_db = db10(p_tone / std::max(noise_band, TINY));
    r.image_rej_db = db10(p_tone / img.p);
    r.image_limited = img.limited;
    r.dc_dbfs = db10(dc.p);
    r.dc_dbc = db10(dc.p / p_tone);
    return r;
}

std::pair<double, bool> relative_level_db(const Spectrum& s, double f, double p_ref, double noise_bin, int search_bins) {
    Comp c = component_power(s, f, noise_bin, search_bins);
    return {db10(c.p / std::max(p_ref, TINY)), c.limited};
}

std::vector<cf> tone(int n, double f, double fs, double amp, double phase) {
    std::vector<cf> out(n);
    for (int k = 0; k < n; ++k) {
        double ph = 2 * PI * f / fs * k + phase;
        out[k] = cf(float(amp * std::cos(ph)), float(amp * std::sin(ph)));
    }
    return out;
}

int periodic_tone_length(double f, double fs, int minimum, int maximum) {
    long long fi = std::llabs((long long)std::llround(f)), fsi = (long long)std::llround(fs);
    long long g = std::gcd(fi, fsi);
    long long period = g ? fsi / g : fsi;
    if (period > maximum) return maximum;
    long long mult = std::max<long long>(1, (minimum + period - 1) / period);
    return int(period * mult);
}

double clip_fraction(const cf* x, size_t n) {
    if (!n) return 0;
    size_t c = 0;
    for (size_t i = 0; i < n; ++i)
        if (std::max(std::abs(x[i].real()), std::abs(x[i].imag())) >= 0.98f) ++c;
    return double(c) / double(n);
}

double mean_power(const cf* x, size_t n) {
    if (!n) return 0;
    double s = 0;
    for (size_t i = 0; i < n; ++i) s += std::norm(std::complex<double>(x[i].real(), x[i].imag()));
    return s / n;
}

PhaseContinuity::PhaseContinuity(double f, double fs, double thresh) : step_(2 * PI * f / fs), thresh_(thresh) {}

void PhaseContinuity::feed(const cf* z, size_t n) {
    if (!n) return;
    bool prev = false;   // like the Python version, run detection restarts per block
    for (size_t i = 0; i < n; ++i) {
        if (!has_last_) {
            last_ = z[i];
            has_last_ = true;
            continue;
        }
        std::complex<double> a(z[i].real(), z[i].imag()), b(last_.real(), last_.imag());
        double d = std::arg(a * std::conj(b)) - step_;
        d = d - 2 * PI * std::floor((d + PI) / (2 * PI));
        bool isbad = std::abs(d) > thresh_;
        if (isbad) {
            ++bad;
            if (!prev) ++events;
        }
        prev = isbad;
        ++samples;
        last_ = z[i];
    }
}

}  // namespace dsp
