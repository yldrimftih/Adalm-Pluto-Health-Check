// Radio / instrument interfaces shared by the libiio driver and the simulator.
#pragma once
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "dsp.hpp"

struct DeviceInfo {
    std::string uri, serial, hw_model, hw_model_variant, fw_version, phy_model, kernel, backend, mode;
    double lo_min_hz = 325e6, lo_max_hz = 3.8e9;
    double xo_correction_hz = NAN;
};

struct Temps {
    double ad9361_c = NAN, zynq_c = NAN;
};

struct FoundDevice {
    std::string uri, description, serial;
};

constexpr double TX_ATTEN_MIN = -89.75;

class IRadio {
public:
    virtual ~IRadio() = default;
    virtual bool is_sim() const = 0;
    virtual std::string uri() const = 0;
    virtual DeviceInfo info() = 0;
    virtual Temps temperatures() = 0;
    virtual std::pair<double, double> lo_range() = 0;
    virtual std::pair<double, double> rx_gain_range() = 0;
    virtual double set_sample_rate(double fs) = 0;
    virtual double sample_rate() = 0;
    virtual void set_rf_bw(double bw) = 0;
    virtual double set_rx_lo(double f) = 0;
    virtual double set_tx_lo(double f) = 0;
    virtual double set_rx_gain(double gain_db, const std::string& mode = "manual") = 0;
    virtual double set_tx_atten(double atten_db) = 0;
    // 1 = locked, 0 = unlocked, -1 = unknown
    virtual std::pair<int, int> pll_lock() = 0;
    virtual void set_loopback(int mode) = 0;
    virtual std::vector<dsp::cf> rx_capture(size_t n) = 0;
    virtual void rx_stream_open(size_t block) = 0;
    virtual std::vector<dsp::cf> rx_stream_read() = 0;
    virtual void rx_stream_close() = 0;
    virtual void tx_start(const std::vector<dsp::cf>& iq) = 0;
    virtual void tx_stop() = 0;
    virtual bool tx_active() const = 0;
};

class IGen {
public:
    virtual ~IGen() = default;
    virtual std::string idn() = 0;
    virtual void set_freq(double hz) = 0;
    virtual void set_level(double dbm) = 0;
    virtual void output(bool on) = 0;
};

class ISa {
public:
    virtual ~ISa() = default;
    virtual std::string idn() = 0;
    // single sweep + peak search -> (marker freq Hz, marker level dBm)
    virtual std::pair<double, double> measure_peak(double center, double span, double rbw, double ref_level) = 0;
};
