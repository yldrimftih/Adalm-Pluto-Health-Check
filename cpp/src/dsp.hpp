// Measurement DSP - identical maths to python/pluto_health/dsp.py (see that file for conventions).
#pragma once
#include <complex>
#include <cstddef>
#include <utility>
#include <vector>

namespace dsp {

using cf = std::complex<float>;

constexpr double BH4[4] = {0.35875, 0.48829, 0.14128, 0.01168};
constexpr int LOBE_HALF = 6;
constexpr int GUARD = LOBE_HALF + 2;
constexpr double BAND_FRACTION = 0.8;
constexpr double LOCAL_NOISE_HZ = 100e3;
constexpr double SPUR_GUARD_HZ = 10e3;
constexpr double KT_DBM_HZ = -173.98;
constexpr double TINY = 1e-30;

double db10(double x);

struct Spectrum {
    std::vector<double> p;   // fft-shifted, normalised power
    double fs = 1.0;
    int n = 0;
    double enbw = 1.0;
    double freq_of(double k) const { return (k - n / 2) * fs / n; }
    int bin_of(double f) const;
    std::vector<double> db() const;
};

Spectrum spectrum(const cf* x, size_t len, double fs, int nfft, int navg);

struct ToneResult {
    double freq_hz = 0, freq_err_hz = 0;
    bool inverted = false;
    double tone_dbfs = 0, p_tone = 0, noise_bin = 0;
    double noise_dbfs_hz = 0, local_noise_dbfs_hz = 0, snr_db = 0;
    double image_rej_db = 0;
    bool image_limited = false;
    double dc_dbfs = 0, dc_dbc = 0;
    bool has_spur = false;
    double sfdr_db = 0, spur_freq_hz = 0;
    double clip_frac = 0;
    bool clipped = false;
};

ToneResult analyze_tone(const Spectrum& s, double f_expected, double search_hz,
                        const std::vector<double>& extra = {});
// level of the component at f relative to p_ref [dB], and whether it is noise limited
std::pair<double, bool> relative_level_db(const Spectrum& s, double f, double p_ref, double noise_bin,
                                          int search_bins = 2);

std::vector<cf> tone(int n, double f, double fs, double amp, double phase = 0.0);
int periodic_tone_length(double f, double fs, int minimum = 8192, int maximum = 65536);
double clip_fraction(const cf* x, size_t n);
double mean_power(const cf* x, size_t n);

class PhaseContinuity {
public:
    PhaseContinuity(double f, double fs, double thresh_rad = 0.3);
    void prime(cf last) { last_ = last; has_last_ = true; }
    void feed(const cf* z, size_t n);
    long long events = 0, bad = 0, samples = 0;
    double bad_fraction() const { return samples ? double(bad) / double(samples) : 0.0; }

private:
    double step_, thresh_;
    bool has_last_ = false;
    cf last_{};
};

}  // namespace dsp
