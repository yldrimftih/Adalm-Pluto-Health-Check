// SCPI instruments over a raw TCP socket (port 5025). Mirrors python/pluto_health/instruments.py.
#pragma once
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "radio.hpp"

class ScpiSocket {
public:
    ScpiSocket(const std::string& host, int port, int timeout_ms = 10000);
    ~ScpiSocket();
    void write(const std::string& cmd);
    std::string read_line();
    std::string query(const std::string& cmd);

private:
    std::uintptr_t sock_;
    std::string buf_;
};

std::vector<std::string> gen_profiles();
std::vector<std::string> sa_profiles();

// cfg = bench["signal_generator"] / bench["spectrum_analyzer"]; connect on construction (throws)
std::unique_ptr<IGen> make_scpi_gen(const nlohmann::json& cfg);
std::unique_ptr<ISa> make_scpi_sa(const nlohmann::json& cfg);
