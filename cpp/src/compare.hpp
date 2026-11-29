// Fleet comparison - same logic as python/pluto_health/compare.py.
#pragma once
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace compare {

using json = nlohmann::json;

struct Column { const char* test; const char* metric; const char* label; };
struct Curve { const char* test; const char* x; const char* y; const char* label; bool fleet; };
const std::vector<Column>& columns();
const std::vector<Curve>& curves();

struct Unit {
    json device;
    std::map<std::string, json> tests;   // latest non-skipped result per test id (+ "_started", "_tool")
    std::string overall;
    std::string last_run;
};

std::map<std::string, Unit> load_units();   // reads results/*/*.json
std::pair<std::vector<double>, std::vector<double>> curve(const Unit& u, const Curve& c);
// serial -> curve label -> (max |deviation from fleet median| dB, status)
std::map<std::string, std::map<std::string, std::pair<double, std::string>>> fleet_deviation(
    const std::map<std::string, Unit>& units, const json& limits);

}  // namespace compare
