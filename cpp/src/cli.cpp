// Headless runner: pluto_health_cli [--sim] [--uri URI] [--tests a,b|all] [--yes] [--list]
#include <cstdio>
#include <iostream>
#include <memory>
#include <sstream>

#include "checks.hpp"
#include "config.hpp"
#include "pluto_iio.hpp"
#include "scpi.hpp"
#include "sim.hpp"

int main(int argc, char** argv) {
    bool sim = false, yes = false, list = false, no_gen = false, no_sa = false;
    std::string uri, tests = "all";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sim") sim = true;
        else if (a == "--yes") yes = true;
        else if (a == "--list") list = true;
        else if (a == "--no-gen") no_gen = true;
        else if (a == "--no-sa") no_sa = true;
        else if (a == "--uri" && i + 1 < argc) uri = argv[++i];
        else if (a == "--tests" && i + 1 < argc) tests = argv[++i];
        else if (a == "--root" && i + 1 < argc) cfg::set_repo_root(argv[++i]);
        else {
            std::printf("usage: %s [--sim] [--uri URI] [--tests ids|all] [--yes] [--no-gen] [--no-sa] [--list] [--root DIR]\n", argv[0]);
            return 2;
        }
    }
    if (!cfg::locate_root_from(cfg::fs::current_path())) cfg::locate_root_from(cfg::fs::path(argv[0]).parent_path());
    auto bench = cfg::load_bench();
    auto limits = cfg::load_limits();
    SimWorld world;
    world.bench = bench;
    std::string err;
    auto found = sim ? sim_scan() : iio_scan(&err);
    if (list) {
        for (auto& d : found) std::printf("%-24s %-20s %s\n", d.uri.c_str(), d.serial.c_str(), d.description.c_str());
        for (auto& t : checks::tests()) std::printf("  %-18s [%-6s] %s\n", t.id, t.setup, t.name);
        if (!err.empty()) std::printf("(%s)\n", err.c_str());
        return 0;
    }
    if (uri.empty()) {
        if (found.empty()) {
            std::printf("no Pluto found %s(use --sim to try the simulator)\n", err.empty() ? "" : ("- " + err + " ").c_str());
            return 2;
        }
        uri = found.front().uri;
    }
    std::unique_ptr<IRadio> dev;
    try {
        dev = sim ? open_sim(&world, uri) : open_pluto(uri);
    } catch (std::exception& e) {
        std::printf("cannot open %s: %s\n", uri.c_str(), e.what());
        return 2;
    }
    std::unique_ptr<IGen> gen;
    std::unique_ptr<ISa> sa;
    if (!no_gen && bench["signal_generator"].value("enabled", true)) {
        try {
            gen = sim ? make_sim_gen(&world) : make_scpi_gen(bench["signal_generator"]);
            std::printf("generator: %s\n", gen->idn().c_str());
        } catch (std::exception& e) {
            std::printf("generator not available: %s\n", e.what());
        }
    }
    if (!no_sa && (sim || bench["spectrum_analyzer"].value("enabled", false))) {
        try {
            sa = sim ? make_sim_sa(&world) : make_scpi_sa(bench["spectrum_analyzer"]);
            std::printf("analyzer: %s\n", sa->idn().c_str());
        } catch (std::exception& e) {
            std::printf("analyzer not available: %s\n", e.what());
        }
    }
    std::vector<std::string> ids;
    if (tests == "all")
        for (auto& t : checks::tests()) ids.push_back(t.id);
    else {
        std::stringstream ss(tests);
        std::string id;
        while (std::getline(ss, id, ',')) ids.push_back(id);
    }
    nlohmann::json session = nlohmann::json::object();
    std::atomic<bool> abort_flag{false};
    checks::TestContext ctx;
    ctx.dev = dev.get();
    ctx.gen = gen.get();
    ctx.sa = sa.get();
    ctx.bench = bench;
    ctx.limits = limits;
    ctx.session = &session;
    ctx.abort_flag = &abort_flag;
    ctx.log = [](const std::string& s) { std::printf("\n%s", s.c_str()); };
    ctx.progress = [](double f, const std::string& s) { std::printf("\r   %5.1f%%  %-40s", f * 100, s.c_str()); std::fflush(stdout); };
    auto prompt = [&](const std::string& setup, const std::string& text) -> std::string {
        std::printf("\n\n### SETUP: %s\n    %s\n", checks::setup_info(setup).title, text.c_str());
        {
            std::lock_guard<std::recursive_mutex> l(world.m);
            world.setup = setup;
        }
        if (yes) return "ok";
        std::printf("    [Enter]=continue, s=skip group, a=abort: ");
        std::string line;
        std::getline(std::cin, line);
        return line == "s" ? "skip" : line == "a" ? "abort" : "ok";
    };
    auto report = checks::run(ctx, ids, prompt, nullptr, "cpp");
    std::string path = checks::save_report(report);
    std::string ov = report["overall"];
    std::printf("\n\nOVERALL: %s   report: %s\n", ov.c_str(), path.c_str());
    gen.reset();
    sa.reset();
    dev.reset();
    return (ov == "pass" || ov == "warn") ? 0 : 1;
}
