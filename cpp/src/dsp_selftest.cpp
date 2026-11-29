// Same synthetic checks as python/tests/test_dsp.py.
#include <cmath>
#include <cstdio>
#include <random>

#include "dsp.hpp"

using dsp::cf;
static const double FS = 2.5e6, PI = 3.14159265358979323846;
static const int N = 16384, AVG = 4;
static int fails = 0;

static void check(bool ok, const char* what, double v) {
    std::printf("%s  %-40s %.4f\n", ok ? "ok  " : "FAIL", what, v);
    if (!ok) ++fails;
}

static std::vector<cf> make(double f, double amp_dbfs, double img_dbc, double dc_dbfs, double noise_dbfs_hz, int seed = 1) {
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> nd(0, 1);
    int n = N * AVG;
    double a = std::pow(10, amp_dbfs / 20), s = std::sqrt(std::pow(10, noise_dbfs_hz / 10) * FS / 2);
    std::vector<cf> x(n);
    for (int k = 0; k < n; ++k) {
        std::complex<double> v = a * std::polar(1.0, 2 * PI * f / FS * k);
        if (!std::isnan(img_dbc)) v += a * std::pow(10, -img_dbc / 20) * std::polar(1.0, -(2 * PI * f / FS * k + 0.7));
        if (!std::isnan(dc_dbfs)) v += std::pow(10, dc_dbfs / 20);
        v += std::complex<double>(nd(rng) * s, nd(rng) * s);
        x[k] = cf(float(v.real()), float(v.imag()));
    }
    return x;
}

int main() {
    {
        double f = 300e3 + 37.3;
        auto x = make(f, -20, 45, -60, -130);
        auto s = dsp::spectrum(x.data(), x.size(), FS, N, AVG);
        auto m = dsp::analyze_tone(s, 300e3, 5e3);
        check(std::abs(m.tone_dbfs + 20) < 0.1, "tone level -20 dBFS", m.tone_dbfs);
        check(std::abs(m.freq_hz - f) < 3, "tone frequency", m.freq_hz - f);
        check(std::abs(m.image_rej_db - 45) < 0.5, "image rejection 45 dB", m.image_rej_db);
        check(std::abs(m.dc_dbfs + 60) < 0.5, "DC -60 dBFS", m.dc_dbfs);
        check(std::abs(m.noise_dbfs_hz + 130) < 0.3, "noise -130 dBFS/Hz", m.noise_dbfs_hz);
        double snr_exp = -20 - (-130 + 10 * std::log10(0.8 * FS));
        check(std::abs(m.snr_db - snr_exp) < 0.3, "SNR", m.snr_db - snr_exp);
        check(!m.inverted, "not inverted", 0);
    }
    {
        auto x = make(-300e3, -20, NAN, NAN, -130);
        auto m = dsp::analyze_tone(dsp::spectrum(x.data(), x.size(), FS, N, AVG), 300e3, 5e3);
        check(m.inverted, "inversion detected", m.freq_hz);
    }
    {
        double conv = 65, nf = 5, pin = -95;
        auto x = make(300e3, pin + conv, NAN, NAN, dsp::KT_DBM_HZ + nf + conv);
        auto m = dsp::analyze_tone(dsp::spectrum(x.data(), x.size(), FS, N, AVG), 300e3, 5e3);
        double nfm = pin - m.tone_dbfs + m.local_noise_dbfs_hz - dsp::KT_DBM_HZ;
        check(std::abs(nfm - nf) < 0.5, "noise figure 5 dB", nfm);
    }
    {
        int n = 12289, k = 1229;
        auto z = dsp::tone(200000, k, n, 0.5);
        dsp::PhaseContinuity pc(k, n);
        pc.feed(z.data(), 65536);
        pc.feed(z.data() + 65536 + 4096, 131072 - 65536 - 4096);
        pc.feed(z.data() + 131072, z.size() - 131072);
        check(pc.events == 1, "one drop detected", double(pc.events));
    }
    check(dsp::periodic_tone_length(250e3, 2.5e6) % 10 == 0, "periodic tone length", dsp::periodic_tone_length(250e3, 2.5e6));
    std::printf(fails ? "%d DSP checks FAILED\n" : "all DSP checks passed\n", fails);
    return fails ? 1 : 0;
}
