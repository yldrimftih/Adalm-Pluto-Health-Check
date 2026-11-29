// Shared configuration (config/bench.json, config/limits.json) and verdict helpers.
#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace cfg {

using json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* SCHEMA = "pluto-health/1";
constexpr const char* TOOL_VERSION = "1.0.0";

// Repository root = first parent directory containing config/bench.json.
fs::path repo_root();
void set_repo_root(const fs::path& p);
bool locate_root_from(const fs::path& start);   // walk up from start looking for config/bench.json
fs::path config_dir();
fs::path results_dir();
fs::path bench_file();
fs::path limits_file();

json default_bench();
json load_bench();
json load_limits();
json load_json(const fs::path& p);
void save_json(const fs::path& p, const json& j);

double interp_loss(const json& table, double f);
std::string judge(const json* limit, double v);
std::string limit_text(const json* limit);
int status_rank(const std::string& s);
std::string worst(const std::vector<std::string>& statuses, const std::string& dflt = "pass");

double num(const json& j, const char* key, double dflt);   // tolerant numeric getter

}  // namespace cfg
