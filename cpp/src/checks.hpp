// Health-check test suite + runner. Same tests, limits and JSON schema as python/pluto_health/checks.py.
#pragma once
#include <atomic>
#include <functional>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "dsp.hpp"
#include "radio.hpp"

namespace checks {

using json = nlohmann::json;

struct SetupInfo {
    const char* id;
    const char* title;
    const char* conducted;
    const char* ota;
};
const std::vector<SetupInfo>& setups();
const SetupInfo& setup_info(const std::string& id);

struct SkipEx : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct AbortEx : std::runtime_error {
    AbortEx() : std::runtime_error("aborted") {}
};

class TestResult {
public:
    std::string id, name, setup, status, headline;
    double duration_s = 0;
    json metrics = json::object();
    json points = json::array();
    json messages = json::array();
    const json* limits = nullptr;
    std::vector<std::string> forced;

    std::string metric(const std::string& name, json value, const std::string& unit = "",
                       const std::string& limit_key = "", bool abs_value = false, bool judged = true);
    void msg(const std::string& text, const std::string& level = "info");
    void finalize();
    json to_json() const;
};

struct Meas {
    dsp::ToneResult r;
    dsp::Spectrum spec;
};

struct TestContext {
    IRadio* dev = nullptr;
    IGen* gen = nullptr;
    ISa* sa = nullptr;
    json bench;
    json limits;
    json* session = nullptr;   // per-unit memory across runs (info, rx_conv, xo_ppm)
    std::function<void(const std::string&)> log;
    std::function<void(double, const std::string&)> progress;
    std::function<void(const dsp::Spectrum&, const std::string&)> on_spectrum;
    std::atomic<bool>* abort_flag = nullptr;
    bool gen_on = false;

    bool ota() const { return bench.value("mode", "conducted") == "ota"; }
    void check_abort() const;
    double loss(const char* path, double f) const;
    IGen& require_gen();
    ISa& require_sa();
    double gen_set(double freq, double level_at_rx);
    void gen_output(bool on);
    Meas measure(double f_expected, double f_rf = 0, const std::vector<double>& extra = {}, double search_hz = -1,
                 const std::string& label = "");
    void logf(const std::string& s) const {
        if (log) log(s);
    }
    void prog(double f, const std::string& s) const {
        if (progress) progress(f, s);
    }
};

struct TestDef {
    const char* id;
    const char* name;
    const char* setup;
    std::vector<std::string> needs;
    void (*fn)(TestContext&, TestResult&);
    const char* description;
};
const std::vector<TestDef>& tests();

// prompt(setup_id, text) -> "ok" | "skip" | "abort"
using PromptFn = std::function<std::string(const std::string&, const std::string&)>;
using ResultFn = std::function<void(const json&)>;

json run(TestContext& ctx, const std::vector<std::string>& ids, PromptFn prompt, ResultFn on_result,
         const std::string& tool = "cpp");
std::string save_report(const json& report);   // returns path of the .json file
std::string report_markdown(const json& report);

}  // namespace checks
