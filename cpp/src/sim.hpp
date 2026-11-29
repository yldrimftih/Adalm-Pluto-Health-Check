// Simulated Plutos + instruments (--sim). Same unit models as python/pluto_health/sim.py.
#pragma once
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <vector>

#include "radio.hpp"

class SimRadio;

struct SimWorld {
    nlohmann::json bench;          // losses are read from here
    std::string setup = "none";    // none | gen_rx | tx_rx | tx_sa | gen_sa
    double gen_freq = 1e9, gen_level = -130;
    bool gen_on = false;
    SimRadio* active_dut = nullptr;
    std::recursive_mutex m;
    double loss(const char* path, double f);
};

std::vector<FoundDevice> sim_scan();
std::unique_ptr<IRadio> open_sim(SimWorld* world, const std::string& uri);
std::unique_ptr<IGen> make_sim_gen(SimWorld* world);
std::unique_ptr<ISa> make_sim_sa(SimWorld* world);
