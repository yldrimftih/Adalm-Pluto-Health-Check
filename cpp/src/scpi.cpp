#include "scpi.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
#define CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
#define INVALID_SOCKET (-1)
#define CLOSESOCK close
#endif

namespace {
using json = nlohmann::json;

void net_init() {
#ifdef _WIN32
    static bool done = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)done;
#endif
}

std::string fmt(const std::string& tpl, const char* key, double v, const char* f) {
    std::string out = tpl;
    std::string ph = std::string("{") + key + "}";
    auto pos = out.find(ph);
    if (pos == std::string::npos) return out;
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return out.replace(pos, ph.size(), buf);
}

// command templates use {hz} / {dbm} like the Python profiles (".3f" / ".2f" formatting is implied)
std::map<std::string, json> GEN = {
    {"rs_smbv100b", json{{"init", {"*CLS", ":SOUR1:FREQ:MODE CW", ":SOUR1:POW:MODE CW", ":SOUR1:IQ:STAT OFF"}},
                         {"freq", ":SOUR1:FREQ:CW {hz}"}, {"level", ":SOUR1:POW:LEV:IMM:AMPL {dbm}"},
                         {"out_on", ":OUTP1:STAT ON"}, {"out_off", ":OUTP1:STAT OFF"}}},
    {"generic", json{{"init", json::array({"*CLS"})}, {"freq", ":FREQ {hz}"}, {"level", ":POW {dbm}"},
                     {"out_on", ":OUTP ON"}, {"out_off", ":OUTP OFF"}}},
};

json sa_generic() {
    return json{{"init", {"*CLS", ":INIT:CONT OFF", ":CALC:MARK1:STAT ON"}},
                {"center", ":SENS:FREQ:CENT {hz}"}, {"span", ":SENS:FREQ:SPAN {hz}"},
                {"rbw", ":SENS:BWID:RES {hz}"}, {"ref", ":DISP:WIND:TRAC:Y:RLEV {dbm}"},
                {"sweep", ":INIT:IMM;*OPC?"}, {"peak", ":CALC:MARK1:MAX"},
                {"mark_x", ":CALC:MARK1:X?"}, {"mark_y", ":CALC:MARK1:Y?"}, {"cleanup", json::array({":INIT:CONT ON"})}};
}

std::map<std::string, json> SA = {
    {"generic", sa_generic()},
    {"rs_fsx", sa_generic()},
    {"keysight_x", [] {
         json j = sa_generic();
         j["init"] = {"*CLS", ":INIT:CONT OFF", ":CALC:MARK1:MODE POS"};
         return j;
     }()},
};

// Python templates may contain format specs ({hz:.3f}); normalise to {hz}/{dbm}.
std::string norm_tpl(std::string s) {
    for (const char* k : {"hz", "dbm"}) {
        std::string open = std::string("{") + k + ":";
        size_t p;
        while ((p = s.find(open)) != std::string::npos) {
            size_t e = s.find('}', p);
            if (e == std::string::npos) break;
            s.replace(p, e - p + 1, std::string("{") + k + "}");
        }
    }
    return s;
}

class Instrument {
public:
    explicit Instrument(const json& cfg) {
        std::string addr = cfg.value("address", "");
        int port = cfg.value("port", 5025);
        if (addr.find("::") != std::string::npos)
            throw std::runtime_error("VISA resource strings are only supported by the Python app; use an IP address");
        auto c = addr.find(':');
        if (c != std::string::npos) {
            port = std::stoi(addr.substr(c + 1));
            addr = addr.substr(0, c);
        }
        s_ = std::make_unique<ScpiSocket>(addr, port);
        idn_ = s_->query("*IDN?");
    }
    void w(const std::string& c) { s_->write(c); }
    std::string q(const std::string& c) { return s_->query(c); }
    void opc() { q("*OPC?"); }
    void drain() {
        for (int i = 0; i < 20; ++i) {
            std::string e;
            try {
                e = q(":SYST:ERR?");
            } catch (...) {
                return;
            }
            if (e.rfind("0", 0) == 0 || e.rfind("+0", 0) == 0) return;
        }
    }
    std::string idn_;
    std::unique_ptr<ScpiSocket> s_;
};

class ScpiGen : public IGen {
public:
    explicit ScpiGen(const json& cfg) : inst_(cfg) {
        std::string prof = cfg.value("profile", "generic");
        cmd_ = GEN.count(prof) ? GEN[prof] : GEN["generic"];
        max_level_ = cfg.value("max_level_dbm", 10.0);
        max_freq_ = cfg.value("max_freq_hz", 3e9);
        for (auto& c : cmd_["init"]) inst_.w(c.get<std::string>());
        inst_.drain();
        output(false);
    }
    ~ScpiGen() override {
        try {
            output(false);
        } catch (...) {
        }
    }
    std::string idn() override { return inst_.idn_; }
    void set_freq(double hz) override {
        if (hz > max_freq_) throw std::runtime_error("frequency above generator limit");
        inst_.w(fmt(cmd_["freq"].get<std::string>(), "hz", hz, "%.3f"));
        inst_.opc();
    }
    void set_level(double dbm) override {
        if (dbm > max_level_) throw std::runtime_error("level above configured generator maximum");
        inst_.w(fmt(cmd_["level"].get<std::string>(), "dbm", dbm, "%.2f"));
        inst_.opc();
    }
    void output(bool on) override {
        inst_.w(cmd_[on ? "out_on" : "out_off"].get<std::string>());
        inst_.opc();
    }

private:
    Instrument inst_;
    json cmd_;
    double max_level_, max_freq_;
};

class ScpiSa : public ISa {
public:
    explicit ScpiSa(const json& cfg) : inst_(cfg) {
        std::string prof = cfg.value("profile", "generic");
        cmd_ = SA.count(prof) ? SA[prof] : SA["generic"];
        if (cfg.contains("commands") && cfg["commands"].is_object())
            for (auto& [k, v] : cfg["commands"].items()) cmd_[k] = v;
        for (auto& [k, v] : cmd_.items())
            if (v.is_string()) v = norm_tpl(v.get<std::string>());
        for (auto& c : cmd_["init"]) inst_.w(c.get<std::string>());
        inst_.drain();
    }
    ~ScpiSa() override {
        try {
            for (auto& c : cmd_["cleanup"]) inst_.w(c.get<std::string>());
        } catch (...) {
        }
    }
    std::string idn() override { return inst_.idn_; }
    std::pair<double, double> measure_peak(double center, double span, double rbw, double ref) override {
        inst_.w(fmt(cmd_["ref"].get<std::string>(), "dbm", ref, "%.2f"));
        inst_.w(fmt(cmd_["center"].get<std::string>(), "hz", center, "%.3f"));
        inst_.w(fmt(cmd_["span"].get<std::string>(), "hz", span, "%.3f"));
        inst_.w(fmt(cmd_["rbw"].get<std::string>(), "hz", rbw, "%.3f"));
        std::string sw = cmd_["sweep"].get<std::string>();
        if (!sw.empty() && sw.back() == '?') inst_.q(sw);
        else {
            inst_.w(sw);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        inst_.w(cmd_["peak"].get<std::string>());
        double x = std::stod(inst_.q(cmd_["mark_x"].get<std::string>()));
        double y = std::stod(inst_.q(cmd_["mark_y"].get<std::string>()));
        return {x, y};
    }

private:
    Instrument inst_;
    json cmd_;
};
}  // namespace

// ---------------------------------------------------------------- socket
ScpiSocket::ScpiSocket(const std::string& host, int port, int timeout_ms) {
    net_init();
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        throw std::runtime_error("cannot resolve " + host);
    sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(res);
        throw std::runtime_error("socket() failed");
    }
    // non-blocking connect with a 3 s timeout
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
#endif
    connect(s, res->ai_addr, int(res->ai_addrlen));
    freeaddrinfo(res);
    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(s, &wf);
    timeval tv{3, 0};
    int r = select(int(s) + 1, nullptr, &wf, nullptr, &tv);
    int err = 0;
    socklen_t len = sizeof err;
    if (r <= 0 || getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) != 0 || err != 0) {
        CLOSESOCK(s);
        throw std::runtime_error("cannot connect to " + host + ":" + std::to_string(port));
    }
#ifdef _WIN32
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    DWORD to = DWORD(timeout_ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof to);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof to);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) & ~O_NONBLOCK);
    timeval t2{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t2, sizeof t2);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t2, sizeof t2);
#endif
    sock_ = std::uintptr_t(s);
}

ScpiSocket::~ScpiSocket() { CLOSESOCK(sock_t(sock_)); }

void ScpiSocket::write(const std::string& cmd) {
    std::string line = cmd + "\n";
    size_t off = 0;
    while (off < line.size()) {
        int n = send(sock_t(sock_), line.data() + off, int(line.size() - off), 0);
        if (n <= 0) throw std::runtime_error("SCPI send failed");
        off += size_t(n);
    }
}

std::string ScpiSocket::read_line() {
    for (;;) {
        auto p = buf_.find('\n');
        if (p != std::string::npos) {
            std::string line = buf_.substr(0, p);
            buf_.erase(0, p + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            return line;
        }
        char tmp[4096];
        int n = recv(sock_t(sock_), tmp, sizeof tmp, 0);
        if (n <= 0) throw std::runtime_error("SCPI read timeout / connection closed");
        buf_.append(tmp, size_t(n));
    }
}

std::string ScpiSocket::query(const std::string& cmd) {
    write(cmd);
    return read_line();
}

std::vector<std::string> gen_profiles() {
    std::vector<std::string> v;
    for (auto& [k, _] : GEN) v.push_back(k);
    return v;
}

std::vector<std::string> sa_profiles() {
    std::vector<std::string> v;
    for (auto& [k, _] : SA) v.push_back(k);
    return v;
}

std::unique_ptr<IGen> make_scpi_gen(const json& cfg) { return std::make_unique<ScpiGen>(cfg); }
std::unique_ptr<ISa> make_scpi_sa(const json& cfg) { return std::make_unique<ScpiSa>(cfg); }
