#include "pluto_iio.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <sys/types.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

extern "C" {
struct iio_context;
struct iio_device;
struct iio_channel;
struct iio_buffer;
struct iio_scan_context;
struct iio_context_info;
}

namespace {

constexpr double RX_FULL_SCALE = 2048.0;    // 12-bit ADC, LSB aligned
constexpr double TX_FULL_SCALE = 32768.0;   // 12-bit DAC, MSB aligned
constexpr uint32_t REG_RX_VCO_LOCK = 0x247, REG_TX_VCO_LOCK = 0x287, VCO_LOCK_BIT = 0x02;

// ---------------------------------------------------------------- run-time bound libiio API
struct IioApi {
    bool ok = false;
    std::string error;
#define IIO_FN(ret, name, args) ret(*name) args = nullptr;
    IIO_FN(iio_scan_context*, iio_create_scan_context, (const char*, unsigned int))
    IIO_FN(void, iio_scan_context_destroy, (iio_scan_context*))
    IIO_FN(ssize_t, iio_scan_context_get_info_list, (iio_scan_context*, iio_context_info***))
    IIO_FN(void, iio_context_info_list_free, (iio_context_info**))
    IIO_FN(const char*, iio_context_info_get_description, (const iio_context_info*))
    IIO_FN(const char*, iio_context_info_get_uri, (const iio_context_info*))
    IIO_FN(iio_context*, iio_create_context_from_uri, (const char*))
    IIO_FN(void, iio_context_destroy, (iio_context*))
    IIO_FN(int, iio_context_set_timeout, (iio_context*, unsigned int))
    IIO_FN(const char*, iio_context_get_name, (const iio_context*))
    IIO_FN(unsigned int, iio_context_get_attrs_count, (const iio_context*))
    IIO_FN(int, iio_context_get_attr, (const iio_context*, unsigned int, const char**, const char**))
    IIO_FN(iio_device*, iio_context_find_device, (const iio_context*, const char*))
    IIO_FN(iio_channel*, iio_device_find_channel, (const iio_device*, const char*, bool))
    IIO_FN(unsigned int, iio_device_get_channels_count, (const iio_device*))
    IIO_FN(iio_channel*, iio_device_get_channel, (const iio_device*, unsigned int))
    IIO_FN(ssize_t, iio_device_attr_read, (const iio_device*, const char*, char*, size_t))
    IIO_FN(ssize_t, iio_device_debug_attr_write, (const iio_device*, const char*, const char*))
    IIO_FN(int, iio_device_reg_read, (iio_device*, uint32_t, uint32_t*))
    IIO_FN(int, iio_device_set_kernel_buffers_count, (const iio_device*, unsigned int))
    IIO_FN(const char*, iio_channel_get_id, (const iio_channel*))
    IIO_FN(bool, iio_channel_is_output, (const iio_channel*))
    IIO_FN(ssize_t, iio_channel_attr_read, (const iio_channel*, const char*, char*, size_t))
    IIO_FN(ssize_t, iio_channel_attr_write, (const iio_channel*, const char*, const char*))
    IIO_FN(void, iio_channel_enable, (iio_channel*))
    IIO_FN(iio_buffer*, iio_device_create_buffer, (const iio_device*, size_t, bool))
    IIO_FN(void, iio_buffer_destroy, (iio_buffer*))
    IIO_FN(ssize_t, iio_buffer_refill, (iio_buffer*))
    IIO_FN(ssize_t, iio_buffer_push, (iio_buffer*))
    IIO_FN(void*, iio_buffer_start, (const iio_buffer*))
    IIO_FN(void*, iio_buffer_end, (const iio_buffer*))
#undef IIO_FN
};

IioApi& api() {
    static IioApi a;
    static std::once_flag once;
    std::call_once(once, [] {
        IioApi& x = a;
#ifdef _WIN32
        HMODULE h = LoadLibraryA("libiio.dll");
        if (!h) h = LoadLibraryA("C:\\Program Files\\libiio\\libiio.dll");
        auto sym = [&](const char* n) { return reinterpret_cast<void*>(GetProcAddress(h, n)); };
#else
        void* h = dlopen("libiio.so.0", RTLD_NOW);
        if (!h) h = dlopen("libiio.so", RTLD_NOW);
        auto sym = [&](const char* n) { return dlsym(h, n); };
#endif
        if (!h) {
            x.error = "libiio not found (install the ADI libiio package, or run with --sim)";
            return;
        }
#define IIO_LOAD(name)                                              \
    x.name = reinterpret_cast<decltype(x.name)>(sym(#name));        \
    if (!x.name) {                                                  \
        x.error = std::string("libiio is missing symbol ") + #name; \
        return;                                                     \
    }
        IIO_LOAD(iio_create_scan_context) IIO_LOAD(iio_scan_context_destroy)
        IIO_LOAD(iio_scan_context_get_info_list) IIO_LOAD(iio_context_info_list_free)
        IIO_LOAD(iio_context_info_get_description) IIO_LOAD(iio_context_info_get_uri)
        IIO_LOAD(iio_create_context_from_uri) IIO_LOAD(iio_context_destroy) IIO_LOAD(iio_context_set_timeout)
        IIO_LOAD(iio_context_get_name) IIO_LOAD(iio_context_get_attrs_count) IIO_LOAD(iio_context_get_attr)
        IIO_LOAD(iio_context_find_device) IIO_LOAD(iio_device_find_channel)
        IIO_LOAD(iio_device_get_channels_count) IIO_LOAD(iio_device_get_channel) IIO_LOAD(iio_device_attr_read)
        IIO_LOAD(iio_device_debug_attr_write) IIO_LOAD(iio_device_reg_read)
        IIO_LOAD(iio_device_set_kernel_buffers_count) IIO_LOAD(iio_channel_get_id) IIO_LOAD(iio_channel_is_output)
        IIO_LOAD(iio_channel_attr_read) IIO_LOAD(iio_channel_attr_write) IIO_LOAD(iio_channel_enable)
        IIO_LOAD(iio_device_create_buffer) IIO_LOAD(iio_buffer_destroy) IIO_LOAD(iio_buffer_refill)
        IIO_LOAD(iio_buffer_push) IIO_LOAD(iio_buffer_start) IIO_LOAD(iio_buffer_end)
#undef IIO_LOAD
        x.ok = true;
    });
    return a;
}

IioApi& need_api() {
    IioApi& a = api();
    if (!a.ok) throw std::runtime_error(a.error);
    return a;
}

std::vector<double> parse_numbers(const std::string& s) {
    std::vector<double> out;
    const char* p = s.c_str();
    while (*p) {
        if ((*p >= '0' && *p <= '9') || *p == '-' || *p == '.') {
            char* end = nullptr;
            double v = std::strtod(p, &end);
            if (end != p) {
                out.push_back(v);
                p = end;
                continue;
            }
        }
        ++p;
    }
    return out;
}

double first_number(const std::string& s) {
    auto v = parse_numbers(s);
    return v.empty() ? NAN : v.front();
}

// ---------------------------------------------------------------- PlutoRadio
class PlutoRadio : public IRadio {
public:
    explicit PlutoRadio(const std::string& uri) : uri_(uri), A(need_api()) {
        ctx_ = A.iio_create_context_from_uri(uri.c_str());
        if (!ctx_) throw std::runtime_error("cannot open IIO context " + uri);
        A.iio_context_set_timeout(ctx_, 5000);
        phy_ = dev("ad9361-phy");
        rxdev_ = dev("cf-ad9361-lpc");
        txdev_ = dev("cf-ad9361-dds-core-lpc");
        rx_lo_ = chan(phy_, "altvoltage0", true);
        tx_lo_ = chan(phy_, "altvoltage1", true);
        rx_phy_ = chan(phy_, "voltage0", false);
        tx_phy_ = chan(phy_, "voltage0", true);
        rx_i_ = chan(rxdev_, "voltage0", false);
        rx_q_ = chan(rxdev_, "voltage1", false);
        tx_i_ = chan(txdev_, "voltage0", true);
        tx_q_ = chan(txdev_, "voltage1", true);
        disable_dds();
        set_tx_atten(TX_ATTEN_MIN);
    }

    ~PlutoRadio() override {
        try {
            tx_stop();
            rx_stream_close();
            set_loopback(0);
            set_tx_atten(TX_ATTEN_MIN);
        } catch (...) {
        }
        if (ctx_) A.iio_context_destroy(ctx_);
    }

    bool is_sim() const override { return false; }
    std::string uri() const override { return uri_; }

    DeviceInfo info() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        DeviceInfo d;
        d.uri = uri_;
        unsigned n = A.iio_context_get_attrs_count(ctx_);
        std::string usb_serial;
        for (unsigned i = 0; i < n; ++i) {
            const char *k = nullptr, *v = nullptr;
            if (A.iio_context_get_attr(ctx_, i, &k, &v) || !k || !v) continue;
            std::string key(k), val(v);
            if (key == "hw_serial") d.serial = val;
            else if (key == "usb,serial") usb_serial = val;
            else if (key == "hw_model") d.hw_model = val;
            else if (key == "hw_model_variant") d.hw_model_variant = val;
            else if (key == "fw_version") d.fw_version = val;
            else if (key == "ad9361-phy,model") d.phy_model = val;
            else if (key == "local,kernel") d.kernel = val;
        }
        if (d.serial.empty()) d.serial = usb_serial;
        d.backend = A.iio_context_get_name(ctx_);
        auto lo = lo_range();
        d.lo_min_hz = lo.first;
        d.lo_max_hz = lo.second;
        char buf[128];
        if (A.iio_device_attr_read(phy_, "xo_correction", buf, sizeof buf) > 0) d.xo_correction_hz = first_number(buf);
        d.mode = d.lo_max_hz > 3.9e9 ? "AD9364 (70 MHz-6 GHz)" : "AD9363 (325 MHz-3.8 GHz)";
        return d;
    }

    Temps temperatures() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        Temps t;
        if (iio_channel* c = A.iio_device_find_channel(phy_, "temp0", false)) {
            std::string v;
            if (try_read(c, "input", v)) t.ad9361_c = first_number(v) / 1000.0;
        }
        if (iio_device* x = A.iio_context_find_device(ctx_, "xadc")) {
            if (iio_channel* c = A.iio_device_find_channel(x, "temp0", false)) {
                std::string raw, off, scale;
                if (try_read(c, "raw", raw) && try_read(c, "offset", off) && try_read(c, "scale", scale))
                    t.zynq_c = (first_number(raw) + first_number(off)) * first_number(scale) / 1000.0;
            }
        }
        return t;
    }

    std::pair<double, double> lo_range() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        std::string v;
        if (try_read(rx_lo_, "frequency_available", v)) {
            auto n = parse_numbers(v);
            if (n.size() >= 3) return {n[0], n[2]};
            if (n.size() == 2) return {n[0], n[1]};
        }
        return {325e6, 3.8e9};
    }

    std::pair<double, double> rx_gain_range() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        std::string v;
        if (try_read(rx_phy_, "hardwaregain_available", v)) {
            auto n = parse_numbers(v);
            if (n.size() >= 3) return {n[0], n[2]};
        }
        return {0.0, 71.0};
    }

    double set_sample_rate(double fs) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        long long f = std::llround(fs);
        if (double(f) != cache_fs_) {
            write(rx_phy_, "sampling_frequency", std::to_string(f));
            A.iio_channel_attr_write(tx_phy_, "sampling_frequency", std::to_string(f).c_str());
            cache_fs_ = double(f);
        }
        return sample_rate();
    }

    double sample_rate() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        return first_number(read(rx_phy_, "sampling_frequency"));
    }

    void set_rf_bw(double bw) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        long long b = std::llround(bw);
        if (double(b) != cache_bw_) {
            write(rx_phy_, "rf_bandwidth", std::to_string(b));
            A.iio_channel_attr_write(tx_phy_, "rf_bandwidth", std::to_string(b).c_str());
            cache_bw_ = double(b);
        }
    }

    double set_rx_lo(double f) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        write(rx_lo_, "frequency", std::to_string(std::llround(f)));
        return first_number(read(rx_lo_, "frequency"));
    }

    double set_tx_lo(double f) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        write(tx_lo_, "frequency", std::to_string(std::llround(f)));
        return first_number(read(tx_lo_, "frequency"));
    }

    double set_rx_gain(double g, const std::string& mode) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        write(rx_phy_, "gain_control_mode", mode);
        if (mode == "manual") write(rx_phy_, "hardwaregain", std::to_string(std::lround(g)));
        return first_number(read(rx_phy_, "hardwaregain"));
    }

    double set_tx_atten(double a) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        a = std::max(TX_ATTEN_MIN, std::min(0.0, std::round(a * 4) / 4));
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.2f", a);
        write(tx_phy_, "hardwaregain", buf);
        return a;
    }

    std::pair<int, int> pll_lock() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        uint32_t rx = 0, tx = 0;
        if (A.iio_device_reg_read(phy_, REG_RX_VCO_LOCK, &rx) || A.iio_device_reg_read(phy_, REG_TX_VCO_LOCK, &tx))
            return {-1, -1};
        return {(rx & VCO_LOCK_BIT) ? 1 : 0, (tx & VCO_LOCK_BIT) ? 1 : 0};
    }

    void set_loopback(int mode) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        if (A.iio_device_debug_attr_write(phy_, "loopback", std::to_string(mode).c_str()) < 0)
            throw std::runtime_error("cannot write debug attribute 'loopback'");
    }

    std::vector<dsp::cf> rx_capture(size_t n) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        if (rxbuf_) throw std::runtime_error("RX stream is open (live view running?)");
        rx_enable();
        iio_buffer* b = A.iio_device_create_buffer(rxdev_, n, false);
        if (!b) throw std::runtime_error("cannot create RX buffer");
        std::vector<dsp::cf> out;
        ssize_t r = A.iio_buffer_refill(b);
        if (r >= 0) out = convert(b);
        A.iio_buffer_destroy(b);
        if (r < 0) throw std::runtime_error("RX refill failed (" + std::to_string(r) + ")");
        return out;
    }

    void rx_stream_open(size_t block) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        rx_stream_close();
        rx_enable();
        A.iio_device_set_kernel_buffers_count(rxdev_, 4);
        rxbuf_ = A.iio_device_create_buffer(rxdev_, block, false);
        if (!rxbuf_) throw std::runtime_error("cannot create RX stream buffer");
    }

    std::vector<dsp::cf> rx_stream_read() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        if (!rxbuf_) throw std::runtime_error("RX stream not open");
        ssize_t r = A.iio_buffer_refill(rxbuf_);
        if (r < 0) throw std::runtime_error("RX refill failed (" + std::to_string(r) + ")");
        return convert(rxbuf_);
    }

    void rx_stream_close() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        if (rxbuf_) A.iio_buffer_destroy(rxbuf_);
        rxbuf_ = nullptr;
    }

    void tx_start(const std::vector<dsp::cf>& iq) override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        tx_stop();
        disable_dds();
        A.iio_channel_enable(tx_i_);
        A.iio_channel_enable(tx_q_);
        txbuf_ = A.iio_device_create_buffer(txdev_, iq.size(), true);
        if (!txbuf_) throw std::runtime_error("cannot create TX buffer");
        auto* p = static_cast<int16_t*>(A.iio_buffer_start(txbuf_));
        auto* e = static_cast<int16_t*>(A.iio_buffer_end(txbuf_));
        size_t n = std::min(iq.size(), size_t(e - p) / 2);
        auto q = [](double v) { return int16_t(std::max(-32768.0, std::min(32767.0, std::round(v * TX_FULL_SCALE)))); };
        for (size_t i = 0; i < n; ++i) {
            p[2 * i] = q(iq[i].real());
            p[2 * i + 1] = q(iq[i].imag());
        }
        if (A.iio_buffer_push(txbuf_) < 0) throw std::runtime_error("TX push failed");
    }

    void tx_stop() override {
        std::lock_guard<std::recursive_mutex> lk(m_);
        if (txbuf_) A.iio_buffer_destroy(txbuf_);
        txbuf_ = nullptr;
    }

    bool tx_active() const override { return txbuf_ != nullptr; }

private:
    iio_device* dev(const char* name) {
        iio_device* d = A.iio_context_find_device(ctx_, name);
        if (!d) throw std::runtime_error(uri_ + ": device '" + name + "' not found - is this a Pluto?");
        return d;
    }
    iio_channel* chan(iio_device* d, const char* name, bool out) {
        iio_channel* c = A.iio_device_find_channel(d, name, out);
        if (!c) throw std::runtime_error(std::string("channel '") + name + "' not found");
        return c;
    }
    bool try_read(iio_channel* c, const char* attr, std::string& out) {
        char buf[512];
        ssize_t r = A.iio_channel_attr_read(c, attr, buf, sizeof buf);
        if (r < 0) return false;
        out.assign(buf);
        return true;
    }
    std::string read(iio_channel* c, const char* attr) {
        std::string v;
        if (!try_read(c, attr, v)) throw std::runtime_error(std::string("cannot read ") + attr);
        return v;
    }
    void write(iio_channel* c, const char* attr, const std::string& v) {
        if (A.iio_channel_attr_write(c, attr, v.c_str()) < 0)
            throw std::runtime_error(std::string("cannot write ") + attr + " = " + v);
    }
    void rx_enable() {
        A.iio_channel_enable(rx_i_);
        A.iio_channel_enable(rx_q_);
    }
    void disable_dds() {
        unsigned n = A.iio_device_get_channels_count(txdev_);
        for (unsigned i = 0; i < n; ++i) {
            iio_channel* c = A.iio_device_get_channel(txdev_, i);
            const char* id = A.iio_channel_get_id(c);
            if (A.iio_channel_is_output(c) && id && std::strncmp(id, "altvoltage", 10) == 0)
                A.iio_channel_attr_write(c, "raw", "0");
        }
    }
    static std::vector<dsp::cf> convert_raw(const int16_t* p, size_t n) {
        std::vector<dsp::cf> out(n);
        for (size_t i = 0; i < n; ++i)
            out[i] = dsp::cf(float(p[2 * i] / RX_FULL_SCALE), float(p[2 * i + 1] / RX_FULL_SCALE));
        return out;
    }
    std::vector<dsp::cf> convert(iio_buffer* b) {
        auto* p = static_cast<const int16_t*>(A.iio_buffer_start(b));
        auto* e = static_cast<const int16_t*>(A.iio_buffer_end(b));
        return convert_raw(p, size_t(e - p) / 2);
    }

    std::string uri_;
    IioApi& A;
    iio_context* ctx_ = nullptr;
    iio_device *phy_ = nullptr, *rxdev_ = nullptr, *txdev_ = nullptr;
    iio_channel *rx_lo_ = nullptr, *tx_lo_ = nullptr, *rx_phy_ = nullptr, *tx_phy_ = nullptr;
    iio_channel *rx_i_ = nullptr, *rx_q_ = nullptr, *tx_i_ = nullptr, *tx_q_ = nullptr;
    iio_buffer *rxbuf_ = nullptr, *txbuf_ = nullptr;
    double cache_fs_ = -1, cache_bw_ = -1;
    std::recursive_mutex m_;
};

}  // namespace

bool iio_available(std::string* err) {
    IioApi& a = api();
    if (!a.ok && err) *err = a.error;
    return a.ok;
}

std::vector<FoundDevice> iio_scan(std::string* err) {
    std::vector<FoundDevice> out;
    IioApi& a = api();
    if (!a.ok) {
        if (err) *err = a.error;
        return out;
    }
    iio_scan_context* sc = a.iio_create_scan_context(nullptr, 0);
    if (!sc) {
        if (err) *err = "cannot create scan context";
        return out;
    }
    iio_context_info** list = nullptr;
    ssize_t n = a.iio_scan_context_get_info_list(sc, &list);
    for (ssize_t i = 0; i < n; ++i) {
        std::string desc = a.iio_context_info_get_description(list[i]);
        std::string uri = a.iio_context_info_get_uri(list[i]);
        if (desc.find("PlutoSDR") == std::string::npos && desc.find("ADALM") == std::string::npos &&
            desc.find("Pluto") == std::string::npos)
            continue;
        FoundDevice d{uri, desc, ""};
        auto pos = desc.find("serial=");
        if (pos != std::string::npos) {
            size_t e = pos + 7;
            while (e < desc.size() && std::isalnum(static_cast<unsigned char>(desc[e]))) ++e;
            d.serial = desc.substr(pos + 7, e - pos - 7);
        }
        out.push_back(d);
    }
    if (list) a.iio_context_info_list_free(list);
    a.iio_scan_context_destroy(sc);
    std::sort(out.begin(), out.end(), [](auto& x, auto& y) { return x.uri < y.uri; });
    return out;
}

std::unique_ptr<IRadio> open_pluto(const std::string& uri) { return std::make_unique<PlutoRadio>(uri); }
