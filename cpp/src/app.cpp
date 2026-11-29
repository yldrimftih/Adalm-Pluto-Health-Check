#include "app.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

#include "checks.hpp"
#include "config.hpp"
#include "dsp.hpp"
#include "pluto_iio.hpp"
#include "scpi.hpp"

namespace {
const char* GAIN_MODES[] = {"manual", "slow_attack", "fast_attack", "hybrid"};
const int FFT_SIZES[] = {1024, 2048, 4096, 8192, 16384, 32768};
const char* LOSS_KEYS[] = {"gen_to_rx", "tx_to_rx", "tx_to_sa"};
const char* LOSS_TITLES[] = {"Generator -> Pluto RX", "Pluto TX -> Pluto RX (pad)", "Pluto TX -> analyzer"};
const char* SIM_SETUPS[] = {"none", "gen_rx", "tx_rx", "tx_sa"};

struct PlotSpec { const char* test; const char* x; const char* xlabel; std::vector<const char*> ys; double xscale; };
const std::vector<PlotSpec> PLOTS = {
    {"pll", "freq_hz", "LO [MHz]", {"readback_err_hz"}, 1e6},
    {"stream", "rate_hz", "Rate [MSPS]", {"throughput_ratio", "phase_jumps"}, 1e6},
    {"rx_sweep", "freq_hz", "Frequency [MHz]", {"conv_db", "snr_db", "image_rej_db", "ppm"}, 1e6},
    {"rx_gain_steps", "gain_db", "Gain setting [dB]", {"step_err_db", "conv_db"}, 1},
    {"rx_nf", "freq_hz", "Frequency [MHz]", {"nf_db"}, 1e6},
    {"tx_loopback", "freq_hz", "Frequency [MHz]", {"level_norm_db", "tx_image_rej_db", "tx_lo_leak_dbc"}, 1e6},
    {"tx_atten_steps", "atten_db", "TX atten [dB]", {"step_err_db", "delta_db"}, 1},
    {"tx_sa", "freq_hz", "Frequency [MHz]", {"tx_dbm", "tx_image_rej_db", "tx_lo_leak_dbc", "harmonic_max_dbc"}, 1e6},
};

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ImVec4 status_col(const std::string& s) {
    if (s == "pass") return {0.30f, 0.78f, 0.36f, 1};
    if (s == "warn") return {0.98f, 0.70f, 0.12f, 1};
    if (s == "fail") return {0.90f, 0.25f, 0.25f, 1};
    if (s == "error") return {0.70f, 0.35f, 0.85f, 1};
    return {0.60f, 0.65f, 0.70f, 1};
}

ImU32 status_bg(const std::string& s) {
    ImVec4 c = status_col(s);
    c.w = (s == "pass" || s == "warn" || s == "fail" || s == "error") ? 0.22f : 0.0f;
    return ImGui::GetColorU32(c);
}

std::string upper(std::string s) {
    for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string fmt_val(const json& v, const std::string& unit = "") {
    char b[64];
    if (v.is_number_float()) std::snprintf(b, sizeof b, "%.2f", v.get<double>());
    else if (v.is_number()) std::snprintf(b, sizeof b, "%lld", v.get<long long>());
    else if (v.is_boolean()) std::snprintf(b, sizeof b, "%s", v.get<bool>() ? "yes" : "no");
    else if (v.is_string()) return v.get<std::string>() + (unit.empty() ? "" : " " + unit);
    else return "n/a";
    return std::string(b) + (unit.empty() ? "" : " " + unit);
}

std::string table_to_text(const json& t) {
    std::string s;
    if (t.is_number()) return "0 " + std::to_string(t.get<double>());
    for (auto& e : t) {
        char b[64];
        std::snprintf(b, sizeof b, "%g %g\n", e[0].get<double>() / 1e6, e[1].get<double>());
        s += b;
    }
    return s;
}

json text_to_table(const std::string& txt) {
    json out = json::array();
    std::stringstream ss(txt);
    std::string line;
    while (std::getline(ss, line)) {
        for (auto& c : line)
            if (c == ',') c = ' ';
        std::stringstream ls(line);
        double f, l;
        if (ls >> f >> l) out.push_back({f * 1e6, l});
    }
    std::sort(out.begin(), out.end(), [](const json& a, const json& b) { return a[0].get<double>() < b[0].get<double>(); });
    return out;
}

bool big_status(const std::string& text, const std::string& st, float h = 44) {
    ImVec4 c = status_col(st);
    ImGui::PushStyleColor(ImGuiCol_Button, c);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, c);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, c);
    bool r = ImGui::Button(text.c_str(), ImVec2(-1, h));
    ImGui::PopStyleColor(3);
    return r;
}

void help_marker(const char* t) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t);
}
}  // namespace

// ============================================================================ lifecycle
App::App(bool sim, std::string demo_dir) : sim_(sim), demo_dir_(std::move(demo_dir)) {
    bench_ = cfg::load_bench();
    limits_ = cfg::load_limits();
    world_.bench = bench_;
    for (auto& t : checks::tests()) selected_[t.id] = true;
    load_bench_ui();
    for (int i = 0; i < 256; ++i) {
        ImVec4 c = ImPlot::SampleColormap(i / 255.0f, ImPlotColormap_Viridis);
        lut_[i] = 0xff000000u | (uint32_t(c.z * 255) << 16) | (uint32_t(c.y * 255) << 8) | uint32_t(c.x * 255);
    }
    wf_.assign(WF_W * WF_H, lut_[0]);
    glGenTextures(1, &wf_tex_);
    glBindTexture(GL_TEXTURE_2D, wf_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    upload_waterfall();
    log(std::string("ADALM-Pluto Health Check (C++) ") + cfg::TOOL_VERSION + (sim ? "  [SIMULATOR]" : ""));
    log("config: " + cfg::config_dir().string());
    scan();
    if (!found_.empty()) connect_device(found_.front().uri);
    if (sim_) {
        connect_gen();
        connect_sa();
    }
    refresh_compare();
}

App::~App() {
    abort_ = true;
    {
        std::lock_guard<std::mutex> lk(prompt_m_);
        prompt_pending_ = false;
    }
    prompt_cv_.notify_all();
    if (test_thread_.joinable()) test_thread_.join();
    stop_live();
    if (cal_thread_.joinable()) cal_thread_.join();
    gen_.reset();
    sa_.reset();
    connected_.clear();
    if (wf_tex_) glDeleteTextures(1, &wf_tex_);
}

void App::log(const std::string& s) {
    std::lock_guard<std::mutex> lk(log_m_);
    std::stringstream ss(s);
    std::string line;
    while (std::getline(ss, line))
        if (!line.empty()) log_.push_back(line);
    if (log_.size() > 5000) log_.erase(log_.begin(), log_.begin() + 1000);
    log_scroll_ = true;
}

IRadio* App::dev() {
    auto it = connected_.find(current_);
    return it == connected_.end() ? nullptr : it->second.get();
}

json& App::session() { return sessions_[current_]; }

void App::scan() {
    std::string err;
    found_ = sim_ ? sim_scan() : iio_scan(&err);
    if (!err.empty()) log("scan: " + err);
    if (found_.empty()) log("no Pluto found on USB (check drivers/cable, or enter a URI)");
}

void App::connect_device(const std::string& uri) {
    dev_error_.clear();
    if (!connected_.count(uri)) {
        try {
            connected_[uri] = sim_ ? open_sim(&world_, uri) : open_pluto(uri);
            log("connected " + uri);
        } catch (std::exception& e) {
            dev_error_ = e.what();
            log("connect " + uri + " failed: " + e.what());
            return;
        }
    }
    stop_live();
    current_ = uri;
    selected_uri_ = uri;
    auto [lo_min, lo_max] = connected_[uri]->lo_range();
    rx_lo_mhz_ = std::min(std::max(rx_lo_mhz_, lo_min / 1e6), lo_max / 1e6);
    refresh_info(true);
}

void App::disconnect_device(const std::string& uri) {
    if (running_) return;
    if (uri == current_) stop_live();
    connected_.erase(uri);
    log("disconnected " + uri);
    if (current_ == uri) current_ = connected_.empty() ? "" : connected_.begin()->first;
    refresh_info(true);
}

void App::connect_gen() {
    apply_bench_ui();
    gen_.reset();
    try {
        gen_ = sim_ ? make_sim_gen(&world_) : make_scpi_gen(bench_["signal_generator"]);
        gen_status_ = gen_->idn();
    } catch (std::exception& e) {
        gen_status_ = std::string("error: ") + e.what();
    }
}

void App::connect_sa() {
    apply_bench_ui();
    sa_.reset();
    try {
        sa_ = sim_ ? make_sim_sa(&world_) : make_scpi_sa(bench_["spectrum_analyzer"]);
        sa_status_ = sa_->idn();
    } catch (std::exception& e) {
        sa_status_ = std::string("error: ") + e.what();
    }
}

void App::refresh_info(bool force) {
    double t = now_s();
    if (!force && t - last_info_ < 5.0) return;
    last_info_ = t;
    IRadio* d = dev();
    if (!d) {
        info_text_ = "No unit connected.\n\nScan, then double-click a Pluto.";
        return;
    }
    if (running_ && !d->is_sim()) return;   // don't compete with a running test
    try {
        json& s = session();
        if (!s.contains("info")) {
            DeviceInfo i = d->info();
            s["info"] = {{"uri", i.uri}, {"serial", i.serial}, {"hw_model", i.hw_model}, {"fw_version", i.fw_version},
                         {"phy_model", i.phy_model}, {"mode", i.mode}, {"lo_min_hz", i.lo_min_hz},
                         {"lo_max_hz", i.lo_max_hz},
                         {"xo_correction_hz", std::isfinite(i.xo_correction_hz) ? json(i.xo_correction_hz) : json()}};
        }
        const json& i = s["info"];
        Temps tp = d->temperatures();
        char b[1024];
        std::snprintf(b, sizeof b,
                      "Serial:   %s\nURI:      %s\nModel:    %s\nFirmware: %s\nPHY:      %s -> %s\n"
                      "LO range: %.0f - %.0f MHz\nXO corr.: %s Hz\n\nAD9361:   %.1f C\nZynq:     %.1f C",
                      i.value("serial", "").c_str(), i.value("uri", "").c_str(), i.value("hw_model", "").c_str(),
                      i.value("fw_version", "").c_str(), i.value("phy_model", "").c_str(), i.value("mode", "").c_str(),
                      i.value("lo_min_hz", 0.0) / 1e6, i.value("lo_max_hz", 0.0) / 1e6,
                      fmt_val(i.value("xo_correction_hz", json())).c_str(), tp.ad9361_c, tp.zynq_c);
        info_text_ = b;
        if (!running_ && s.contains("xo_ppm")) {
            std::snprintf(b, sizeof b, "\nXO error: %+.2f ppm (RX sweep)", s["xo_ppm"].get<double>());
            info_text_ += b;
        }
    } catch (std::exception& e) {
        info_text_ = current_ + "\n\nerror: " + e.what();
    }
}

// ============================================================================ frame
void App::draw() {
    if (!running_ && test_thread_.joinable()) test_thread_.join();
    if (!cal_running_ && cal_thread_.joinable()) {
        cal_thread_.join();
        std::lock_guard<std::mutex> lk(cal_m_);
        if (cal_done_) {
            std::snprintf(loss_txt_[cal_path_], sizeof loss_txt_[cal_path_], "%s", table_to_text(cal_table_).c_str());
            cal_done_ = false;
        }
    }
    if (!demo_dir_.empty()) demo_tick();
    refresh_info(false);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::BeginChild("##devices", ImVec2(330, 0), ImGuiChildFlags_Border);
    draw_devices();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##mainarea", ImVec2(0, 0));
    if (ImGui::BeginTabBar("##tabs")) {
        const char* names[] = {"Tests", "Live", "Bench", "Compare units", "Log"};
        for (int t = 0; t < 5; ++t) {
            ImGuiTabItemFlags fl = (force_tab_ == t) ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(names[t], nullptr, fl)) {
                if (t != 1 && live_run_) stop_live();
                switch (t) {
                    case 0: draw_tests(); break;
                    case 1: draw_live(); break;
                    case 2: draw_bench(); break;
                    case 3: draw_compare(); break;
                    case 4: draw_log(); break;
                }
                ImGui::EndTabItem();
            }
        }
        force_tab_ = -1;
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    draw_prompt();
    ImGui::End();
}

// ============================================================================ devices panel
void App::draw_devices() {
    ImGui::TextDisabled("PLUTOS%s", sim_ ? "  (simulator)" : "");
    ImGui::BeginDisabled(running_);
    if (ImGui::Button("Scan USB")) scan();
    ImGui::SameLine();
    if (ImGui::Button("Connect") && !selected_uri_.empty()) connect_device(selected_uri_);
    ImGui::SameLine();
    if (ImGui::Button("Disconnect") && !selected_uri_.empty()) disconnect_device(selected_uri_);
    ImGui::BeginChild("##devlist", ImVec2(0, 150), ImGuiChildFlags_Border);
    std::vector<FoundDevice> entries = found_;
    for (auto& [u, _] : connected_)
        if (std::none_of(entries.begin(), entries.end(), [&](auto& d) { return d.uri == u; }))
            entries.push_back({u, "manual", ""});
    for (auto& d : entries) {
        bool conn = connected_.count(d.uri) > 0;
        std::string label = std::string(conn ? "[*] " : "[ ] ") + d.uri + "  " + d.serial + (d.uri == current_ ? "  <- active" : "");
        if (ImGui::Selectable(label.c_str(), selected_uri_ == d.uri, ImGuiSelectableFlags_AllowDoubleClick)) {
            selected_uri_ = d.uri;
            if (ImGui::IsMouseDoubleClicked(0)) connect_device(d.uri);
        }
        if (ImGui::IsItemHovered() && !d.description.empty()) ImGui::SetTooltip("%s", d.description.c_str());
    }
    ImGui::EndChild();
    ImGui::SetNextItemWidth(-60);
    ImGui::InputTextWithHint("##uri", "usb:1.5.5 or ip:192.168.2.1", manual_uri_, sizeof manual_uri_);
    ImGui::SameLine();
    if (ImGui::Button("Open") && manual_uri_[0]) connect_device(manual_uri_);
    ImGui::EndDisabled();
    if (!dev_error_.empty()) ImGui::TextColored(status_col("fail"), "%s", dev_error_.c_str());
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("Several Plutos share 192.168.2.1 - use the usb: URIs and label units by serial.");
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    ImGui::TextDisabled("ACTIVE UNIT");
    ImGui::TextUnformatted(info_text_.c_str());
    ImGui::Separator();
    ImGui::Text("Generator: %s", gen_ ? "connected" : "-");
    ImGui::Text("Analyzer:  %s", sa_ ? "connected" : "-");
    ImGui::Text("Mode:      %s", bench_.value("mode", "conducted").c_str());
}

// ============================================================================ tests tab
void App::start_tests() {
    if (running_ || !dev()) return;
    std::vector<std::string> ids;
    for (auto& t : checks::tests())
        if (selected_[t.id]) ids.push_back(t.id);
    if (ids.empty()) return;
    stop_live();
    apply_bench_ui();
    {
        std::lock_guard<std::mutex> lk(res_m_);
        results_.clear();
        overall_.clear();
        saved_path_.clear();
        prog_ = 0;
        prog_text_ = "starting";
    }
    sel_result_ = -1;
    abort_ = false;
    running_ = true;
    log("===== run on " + current_);
    std::string note = note_;
    test_thread_ = std::thread([this, ids, note] {
        checks::TestContext ctx;
        ctx.dev = dev();
        ctx.gen = gen_.get();
        ctx.sa = sa_.get();
        ctx.bench = bench_;
        ctx.limits = limits_;
        ctx.session = &session();
        ctx.abort_flag = &abort_;
        ctx.log = [this](const std::string& s) { log(s); };
        ctx.progress = [this](double f, const std::string& s) {
            std::lock_guard<std::mutex> lk(res_m_);
            prog_ = float(f);
            prog_text_ = s;
        };
        ctx.on_spectrum = [this](const dsp::Spectrum& sp, const std::string& label) {
            auto db = sp.db();
            const size_t out = 4096;
            size_t step = std::max<size_t>(1, db.size() / out);
            std::vector<double> f, y;
            for (size_t i = 0; i + step <= db.size(); i += step) {
                y.push_back(*std::max_element(db.begin() + long(i), db.begin() + long(i + step)));
                f.push_back(sp.freq_of(double(i) + step / 2.0) / 1e3);
            }
            std::lock_guard<std::mutex> lk(res_m_);
            mon_f_ = std::move(f);
            mon_db_ = std::move(y);
            mon_label_ = label;
        };
        auto prompt = [this](const std::string& setup, const std::string& text) -> std::string {
            std::unique_lock<std::mutex> lk(prompt_m_);
            prompt_setup_ = setup;
            prompt_text_ = text;
            prompt_answer_.clear();
            prompt_pending_ = true;
            prompt_cv_.wait(lk, [this] { return !prompt_pending_ || abort_; });
            if (abort_) return "abort";
            if (sim_ && prompt_answer_ == "ok") {
                std::lock_guard<std::recursive_mutex> wl(world_.m);
                world_.setup = setup;
            }
            return prompt_answer_;
        };
        json rep = checks::run(ctx, ids, prompt, [this](const json& r) {
            std::lock_guard<std::mutex> lk(res_m_);
            results_.push_back(r);
            sel_result_ = int(results_.size()) - 1;
        });
        if (!note.empty()) rep["note"] = note;
        std::string path;
        try {
            path = checks::save_report(rep);
        } catch (std::exception& e) {
            log(std::string("saving report failed: ") + e.what());
        }
        {
            std::lock_guard<std::mutex> lk(res_m_);
            overall_ = rep["overall"].get<std::string>() + (rep["aborted"].get<bool>() ? " (aborted)" : "");
            saved_path_ = path;
            prog_ = 1;
            prog_text_ = "done";
        }
        log("===== overall " + upper(rep["overall"].get<std::string>()) + "  saved " + path);
        running_ = false;
    });
}

void App::draw_prompt() {
    bool pending;
    {
        std::lock_guard<std::mutex> lk(prompt_m_);
        pending = prompt_pending_;
    }
    if (pending && !ImGui::IsPopupOpen("Change cabling")) ImGui::OpenPopup("Change cabling");
    ImGui::SetNextWindowSize(ImVec2(560, 0));
    if (ImGui::BeginPopupModal("Change cabling", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        std::string setup, text;
        {
            std::lock_guard<std::mutex> lk(prompt_m_);
            setup = prompt_setup_;
            text = prompt_text_;
        }
        ImGui::TextColored(ImVec4(0.5f, 0.8f, 1, 1), "%s", checks::setup_info(setup).title);
        ImGui::Separator();
        ImGui::PushTextWrapPos(540);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        std::string ans;
        if (ImGui::Button("Continue", ImVec2(160, 0))) ans = "ok";
        ImGui::SameLine();
        if (ImGui::Button("Skip these tests", ImVec2(160, 0))) ans = "skip";
        ImGui::SameLine();
        if (ImGui::Button("Abort run", ImVec2(160, 0))) ans = "abort";
        if (!demo_dir_.empty()) ans = "ok";
        if (!pending) ImGui::CloseCurrentPopup();
        if (!ans.empty()) {
            {
                std::lock_guard<std::mutex> lk(prompt_m_);
                prompt_answer_ = ans;
                prompt_pending_ = false;
            }
            prompt_cv_.notify_all();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void App::draw_tests() {
    ImGui::BeginChild("##testsel", ImVec2(340, 0), ImGuiChildFlags_Border);
    ImGui::BeginDisabled(running_);
    for (auto& su : checks::setups()) {
        ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        if (ImGui::TreeNode(su.title)) {
            for (auto& t : checks::tests()) {
                if (std::string(t.setup) != su.id) continue;
                ImGui::Checkbox(t.name, &selected_[t.id]);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t.description);
                if (!t.needs.empty()) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("[%s]", t.needs[0].c_str());
                }
            }
            ImGui::TreePop();
        }
    }
    if (ImGui::SmallButton("all"))
        for (auto& [k, v] : selected_) v = true;
    ImGui::SameLine();
    if (ImGui::SmallButton("none"))
        for (auto& [k, v] : selected_) v = false;
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##note", "unit label / note (optional)", note_, sizeof note_);
    if (ImGui::Button("Run selected", ImVec2(160, 34))) start_tests();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!running_);
    if (ImGui::Button("Abort", ImVec2(-1, 34))) {
        abort_ = true;
        prompt_cv_.notify_all();
    }
    ImGui::EndDisabled();
    std::string ov, saved;
    {
        std::lock_guard<std::mutex> lk(res_m_);
        ov = overall_;
        saved = saved_path_;
    }
    ImGui::Spacing();
    if (running_) big_status("RUNNING", "info");
    else if (!ov.empty()) big_status(upper(ov), ov.substr(0, ov.find(' ')));
    if (!saved.empty()) {
        ImGui::PushTextWrapPos();
        ImGui::TextDisabled("Saved: %s", saved.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("##testres", ImVec2(0, 0));
    std::vector<json> res;
    float prog;
    std::string ptext;
    {
        std::lock_guard<std::mutex> lk(res_m_);
        res = results_;
        prog = prog_;
        ptext = prog_text_;
    }
    ImGui::ProgressBar(prog, ImVec2(-1, 0), ptext.c_str());
    if (ImGui::BeginTable("##results", 4,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable,
                          ImVec2(0, 300))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Test", ImGuiTableColumnFlags_WidthFixed, 230);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 70);
        ImGui::TableSetupColumn("Summary", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 50);
        ImGui::TableHeadersRow();
        for (int i = 0; i < int(res.size()); ++i) {
            const json& r = res[i];
            std::string st = r["status"].get<std::string>();
            ImGui::TableNextRow();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, status_bg(st));
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(r["name"].get<std::string>().c_str(), sel_result_ == i,
                                  ImGuiSelectableFlags_SpanAllColumns))
                sel_result_ = i;
            ImGui::TableSetColumnIndex(1);
            ImGui::TextColored(status_col(st), "%s", upper(st).c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(r["headline"].get<std::string>().c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%.1f", r["duration_s"].get<double>());
        }
        ImGui::EndTable();
    }
    if (ImGui::BeginTabBar("##detail")) {
        const char* dn[] = {"Metrics", "Plot", "Monitor"};
        for (int t = 0; t < 3; ++t) {
            ImGuiTabItemFlags fl = 0;
            if (detail_tab_ >= 0 && detail_tab_ == t && force_tab_ == -2) fl = ImGuiTabItemFlags_SetSelected;
            if (!ImGui::BeginTabItem(dn[t], nullptr, fl)) continue;
            const json* r = (sel_result_ >= 0 && sel_result_ < int(res.size())) ? &res[sel_result_] : nullptr;
            if (t == 0 && r) {
                if (ImGui::BeginTable("##metrics", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg,
                                      ImVec2(0, 0))) {
                    ImGui::TableSetupColumn("Metric");
                    ImGui::TableSetupColumn("Value");
                    ImGui::TableSetupColumn("Unit");
                    ImGui::TableSetupColumn("Status");
                    ImGui::TableSetupColumn("Limit");
                    ImGui::TableHeadersRow();
                    for (auto& [k, m] : (*r)["metrics"].items()) {
                        std::string st = m["status"].get<std::string>();
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(k.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextUnformatted(fmt_val(m["value"]).c_str());
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextUnformatted(m["unit"].get<std::string>().c_str());
                        ImGui::TableSetColumnIndex(3);
                        ImGui::TextColored(status_col(st), "%s", st.c_str());
                        ImGui::TableSetColumnIndex(4);
                        ImGui::TextUnformatted(m["limit_text"].get<std::string>().c_str());
                    }
                    ImGui::EndTable();
                }
                for (auto& m : (*r)["messages"]) {
                    std::string lv = m["level"].get<std::string>();
                    ImGui::TextColored(status_col(lv == "info" ? "info" : lv), "[%s] %s", lv.c_str(),
                                       m["text"].get<std::string>().c_str());
                }
            } else if (t == 1 && r) {
                const PlotSpec* ps = nullptr;
                for (auto& p : PLOTS)
                    if ((*r)["id"] == p.test) ps = &p;
                if (ps && ImPlot::BeginPlot((*r)["name"].get<std::string>().c_str(), ImVec2(-1, -1))) {
                    ImPlot::SetupAxes(ps->xlabel, nullptr, ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                    for (auto* yk : ps->ys) {
                        std::vector<double> xs, ys;
                        for (auto& p : (*r)["points"])
                            if (p.contains(ps->x) && p.contains(yk) && p[ps->x].is_number() && p[yk].is_number()) {
                                xs.push_back(p[ps->x].get<double>() / ps->xscale);
                                ys.push_back(p[yk].get<double>());
                            }
                        if (xs.empty()) continue;
                        ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 3);
                        ImPlot::PlotLine(yk, xs.data(), ys.data(), int(xs.size()));
                    }
                    ImPlot::EndPlot();
                } else if (!ps) {
                    ImGui::TextDisabled("no plot for this test");
                }
            } else if (t == 2) {
                std::vector<double> f, y;
                std::string lbl;
                {
                    std::lock_guard<std::mutex> lk(res_m_);
                    f = mon_f_;
                    y = mon_db_;
                    lbl = mon_label_;
                }
                if (ImPlot::BeginPlot(("Last capture: " + lbl + "###mon").c_str(), ImVec2(-1, -1),
                                      ImPlotFlags_NoLegend)) {
                    ImPlot::SetupAxes("Baseband frequency [kHz]", "dBFS", ImPlotAxisFlags_AutoFit, 0);
                    ImPlot::SetupAxisLimits(ImAxis_Y1, -150, 0, ImPlotCond_Once);
                    if (!f.empty()) ImPlot::PlotLine("spectrum", f.data(), y.data(), int(f.size()));
                    ImPlot::EndPlot();
                }
            } else {
                ImGui::TextDisabled("select a test row");
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
}

// ============================================================================ live tab
void App::apply_rx() {
    IRadio* d = dev();
    if (!d) return;
    try {
        d->set_sample_rate(fs_msps_ * 1e6);
        d->set_rf_bw(bw_mhz_ * 1e6);
        rx_lo_mhz_ = d->set_rx_lo(rx_lo_mhz_ * 1e6) / 1e6;
        d->set_rx_gain(gain_db_, GAIN_MODES[gain_mode_]);
        live_error_.clear();
    } catch (std::exception& e) {
        live_error_ = e.what();
    }
}

void App::apply_tx() {
    IRadio* d = dev();
    if (!d) return;
    try {
        if (!tx_on_) {
            d->tx_stop();
            d->set_tx_atten(TX_ATTEN_MIN);
            return;
        }
        double fs = d->sample_rate(), f = tx_off_khz_ * 1e3;
        int n = f != 0 ? dsp::periodic_tone_length(std::abs(f), fs) : 8192;
        d->set_tx_lo(tx_lo_mhz_ * 1e6);
        d->set_tx_atten(tx_att_db_);
        d->tx_start(dsp::tone(n, f, fs, std::pow(10.0, tx_amp_dbfs_ / 20)));
    } catch (std::exception& e) {
        live_error_ = std::string("TX: ") + e.what();
    }
}

void App::apply_gen() {
    if (!gen_) return;
    try {
        gen_->set_freq(gen_mhz_ * 1e6);
        gen_->set_level(gen_dbm_);
        gen_->output(gen_rf_);
    } catch (std::exception& e) {
        gen_status_ = std::string("error: ") + e.what();
    }
}

void App::start_live() {
    IRadio* d = dev();
    if (!d || live_run_ || running_) return;
    apply_rx();
    avg_db_.clear();
    live_run_ = true;
    int fft = FFT_SIZES[fft_idx_], avg = avg_n_;
    live_thread_ = std::thread([this, d, fft, avg] {
        try {
            d->rx_stream_open(size_t(fft) * avg);
            while (live_run_) {
                auto z = d->rx_stream_read();
                double fs = d->sample_rate();
                auto sp = dsp::spectrum(z.data(), z.size(), fs, fft, avg);
                LiveFrame fr;
                fr.db = sp.db();
                fr.f_mhz.resize(fr.db.size());
                int pk = 0;
                for (int k = 0; k < sp.n; ++k) {
                    fr.f_mhz[k] = (rx_lo_mhz_ * 1e6 + sp.freq_of(k)) / 1e6;
                    if (fr.db[k] > fr.db[pk]) pk = k;
                }
                fr.peak_mhz = fr.f_mhz[pk];
                fr.peak_db = fr.db[pk];
                fr.rms_dbfs = dsp::db10(dsp::mean_power(z.data(), z.size()));
                fr.clip = dsp::clip_fraction(z.data(), z.size());
                size_t m = std::min<size_t>(z.size(), 2048);
                fr.i.resize(m);
                fr.q.resize(m);
                for (size_t k = 0; k < m; ++k) {
                    fr.i[k] = z[k].real();
                    fr.q[k] = z[k].imag();
                }
                std::lock_guard<std::mutex> lk(live_m_);
                live_frame_ = std::move(fr);
                live_new_ = true;
            }
            d->rx_stream_close();
        } catch (std::exception& e) {
            try {
                d->rx_stream_close();
            } catch (...) {
            }
            std::lock_guard<std::mutex> lk(live_m_);
            live_error_ = e.what();
            live_run_ = false;
        }
    });
}

void App::stop_live() {
    live_run_ = false;
    if (live_thread_.joinable()) live_thread_.join();
}

void App::upload_waterfall() {
    glBindTexture(GL_TEXTURE_2D, wf_tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, WF_W, WF_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, wf_.data());
}

void App::draw_live() {
    IRadio* d = dev();
    if (!live_run_ && live_thread_.joinable()) live_thread_.join();
    ImGui::BeginChild("##livectl", ImVec2(320, 0), ImGuiChildFlags_Border);
    ImGui::TextDisabled("RECEIVER");
    bool rx_changed = false;
    ImGui::PushItemWidth(150);
    rx_changed |= ImGui::InputDouble("RX LO [MHz]", &rx_lo_mhz_, 1, 10, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue);
    rx_changed |= ImGui::InputDouble("Rate [MSPS]", &fs_msps_, 0.5, 1, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue);
    rx_changed |= ImGui::InputDouble("RF BW [MHz]", &bw_mhz_, 0.5, 1, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue);
    rx_changed |= ImGui::Combo("Gain mode", &gain_mode_, GAIN_MODES, 4);
    ImGui::BeginDisabled(gain_mode_ != 0);
    rx_changed |= ImGui::SliderInt("Gain [dB]", &gain_db_, -3, 71);
    ImGui::EndDisabled();
    const char* fft_names[] = {"1024", "2048", "4096", "8192", "16384", "32768"};
    bool restart = ImGui::Combo("FFT size", &fft_idx_, fft_names, 6);
    restart |= ImGui::SliderInt("Averages", &avg_n_, 1, 16);
    ImGui::PopItemWidth();
    if (rx_changed && d) apply_rx();
    if (restart && live_run_) {
        stop_live();
        start_live();
    }
    ImGui::BeginDisabled(!d || running_);
    if (ImGui::Button(live_run_ ? "Stop" : "Start", ImVec2(-1, 30))) {
        if (live_run_) stop_live();
        else start_live();
    }
    ImGui::EndDisabled();
    LiveFrame fr;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> lk(live_m_);
        if (live_new_) {
            fr = live_frame_;
            fresh = true;
            live_new_ = false;
        }
    }
    static LiveFrame shown;
    if (fresh) {
        if (avg_db_.size() != fr.db.size()) avg_db_ = fr.db;
        else
            for (size_t k = 0; k < fr.db.size(); ++k) avg_db_[k] = 0.5 * avg_db_[k] + 0.5 * fr.db[k];
        // waterfall row (max-pool to WF_W columns)
        std::memmove(wf_.data() + WF_W, wf_.data(), sizeof(uint32_t) * WF_W * (WF_H - 1));
        size_t n = fr.db.size();
        for (int c = 0; c < WF_W; ++c) {
            size_t a = n * c / WF_W, b = std::max(a + 1, n * (c + 1) / WF_W);
            double v = -200;
            for (size_t k = a; k < b && k < n; ++k) v = std::max(v, fr.db[k]);
            int idx = int(std::clamp((v + 130.0) / 110.0, 0.0, 1.0) * 255);
            wf_[c] = lut_[idx];
        }
        upload_waterfall();
        if (!fr.f_mhz.empty()) {
            wf_x0_ = fr.f_mhz.front();
            wf_x1_ = fr.f_mhz.back();
        }
        shown = std::move(fr);
    }
    if (!shown.db.empty()) {
        ImGui::Text("Peak %.6f MHz  %.1f dBFS", shown.peak_mhz, shown.peak_db);
        ImGui::Text("RMS %.1f dBFS", shown.rms_dbfs);
        if (shown.clip > 1e-4) ImGui::TextColored(status_col("fail"), "CLIPPING");
    }
    if (!live_error_.empty()) {
        ImGui::PushTextWrapPos();
        ImGui::TextColored(status_col("fail"), "%s", live_error_.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::Separator();
    ImGui::TextDisabled("TRANSMITTER (CW tone)");
    bool tx_changed = ImGui::Checkbox("Transmit tone", &tx_on_);
    ImGui::PushItemWidth(150);
    tx_changed |= ImGui::InputDouble("TX LO [MHz]", &tx_lo_mhz_, 1, 10, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue);
    tx_changed |= ImGui::InputDouble("Offset [kHz]", &tx_off_khz_, 10, 100, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue);
    tx_changed |= ImGui::InputDouble("Level [dBFS]", &tx_amp_dbfs_, 1, 6, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue);
    tx_changed |= ImGui::InputDouble("TX gain [dB]", &tx_att_db_, 1, 10, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopItemWidth();
    tx_amp_dbfs_ = std::clamp(tx_amp_dbfs_, -40.0, 0.0);
    tx_att_db_ = std::clamp(tx_att_db_, TX_ATTEN_MIN, 0.0);
    if (tx_changed && d) apply_tx();
    ImGui::PushTextWrapPos();
    ImGui::TextColored(status_col("fail"), "Never connect TX directly to RX: use >= 30 dB attenuation.");
    ImGui::PopTextWrapPos();

    ImGui::Separator();
    ImGui::TextDisabled("SIGNAL GENERATOR");
    ImGui::BeginDisabled(!gen_);
    bool g_changed = false;
    ImGui::PushItemWidth(150);
    g_changed |= ImGui::InputDouble("Freq [MHz]", &gen_mhz_, 0.1, 10, "%.4f", ImGuiInputTextFlags_EnterReturnsTrue);
    g_changed |= ImGui::InputDouble("Level [dBm]", &gen_dbm_, 1, 10, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopItemWidth();
    g_changed |= ImGui::Checkbox("RF output on", &gen_rf_);
    ImGui::EndDisabled();
    if (g_changed) apply_gen();
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("%s", gen_status_.c_str());
    ImGui::PopTextWrapPos();
    if (sim_) {
        ImGui::Separator();
        ImGui::TextDisabled("SIMULATOR CABLING");
        if (ImGui::Combo("##simsetup", &sim_setup_, SIM_SETUPS, 4)) {
            std::lock_guard<std::recursive_mutex> wl(world_.m);
            world_.setup = SIM_SETUPS[sim_setup_];
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("##liveplots", ImVec2(0, 0));
    float h = ImGui::GetContentRegionAvail().y;
    if (ImPlot::BeginPlot("Spectrum", ImVec2(-1, h * 0.42f), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("Frequency [MHz]", "dBFS (per bin)", ImPlotAxisFlags_AutoFit, 0);
        ImPlot::SetupAxisLimits(ImAxis_Y1, -140, 0, ImPlotCond_Once);
        if (!avg_db_.empty() && avg_db_.size() == shown.f_mhz.size()) {
            ImPlot::SetNextLineStyle(ImVec4(1.0f, 0.84f, 0.31f, 1), 1.0f);
            ImPlot::PlotLine("spectrum", shown.f_mhz.data(), avg_db_.data(), int(avg_db_.size()));
            char b[64];
            std::snprintf(b, sizeof b, "peak %.6f MHz %.1f dBFS", shown.peak_mhz, shown.peak_db);
            ImPlot::PlotText(b, shown.peak_mhz, shown.peak_db + 6);
        }
        ImPlot::EndPlot();
    }
    if (ImPlot::BeginPlot("Waterfall", ImVec2(-1, h * 0.28f), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("Frequency [MHz]", nullptr, 0, ImPlotAxisFlags_NoTickLabels);
        ImPlot::SetupAxisLimits(ImAxis_X1, wf_x0_, wf_x1_, ImPlotCond_Always);
        ImPlot::SetupAxisLimits(ImAxis_Y1, 0, WF_H, ImPlotCond_Always);
        // texture row 0 = newest line; ImPlot maps uv (0,0) to the top edge, so newest is drawn on top
        ImPlot::PlotImage("wf", (ImTextureID)(intptr_t)wf_tex_, ImPlotPoint(wf_x0_, 0), ImPlotPoint(wf_x1_, WF_H));
        ImPlot::EndPlot();
    }
    float w = ImGui::GetContentRegionAvail().x;
    if (ImPlot::BeginPlot("Constellation", ImVec2(w * 0.4f, -1), ImPlotFlags_NoLegend | ImPlotFlags_Equal)) {
        ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        if (!shown.i.empty()) {
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 1.5f);
            ImPlot::PlotScatter("iq", shown.i.data(), shown.q.data(), int(std::min<size_t>(1024, shown.i.size())));
        }
        ImPlot::EndPlot();
    }
    ImGui::SameLine();
    if (ImPlot::BeginPlot("Time (I / Q)", ImVec2(-1, -1))) {
        ImPlot::SetupAxes("sample", nullptr, ImPlotAxisFlags_AutoFit, 0);
        ImPlot::SetupAxisLimits(ImAxis_Y1, -1, 1, ImPlotCond_Once);
        if (!shown.i.empty()) {
            int n = int(std::min<size_t>(512, shown.i.size()));
            ImPlot::PlotLine("I", shown.i.data(), n);
            ImPlot::PlotLine("Q", shown.q.data(), n);
        }
        ImPlot::EndPlot();
    }
    ImGui::EndChild();
}

// ============================================================================ bench tab
void App::load_bench_ui() {
    mode_idx_ = bench_.value("mode", "conducted") == "ota" ? 1 : 0;
    const json& g = bench_["signal_generator"];
    const json& s = bench_["spectrum_analyzer"];
    g_en_ = g.value("enabled", true);
    s_en_ = s.value("enabled", false);
    auto gp = gen_profiles(), sp = sa_profiles();
    g_prof_ = int(std::find(gp.begin(), gp.end(), g.value("profile", "generic")) - gp.begin());
    s_prof_ = int(std::find(sp.begin(), sp.end(), s.value("profile", "generic")) - sp.begin());
    if (g_prof_ >= int(gp.size())) g_prof_ = 0;
    if (s_prof_ >= int(sp.size())) s_prof_ = 0;
    std::snprintf(g_addr_, sizeof g_addr_, "%s", g.value("address", "").c_str());
    std::snprintf(s_addr_, sizeof s_addr_, "%s", s.value("address", "").c_str());
    g_port_ = g.value("port", 5025);
    s_port_ = s.value("port", 5025);
    g_fmax_mhz_ = g.value("max_freq_hz", 3e9) / 1e6;
    g_lmax_ = g.value("max_level_dbm", 10.0);
    s_fmax_mhz_ = s.value("max_freq_hz", 3e9) / 1e6;
    s_ref_ = s.value("ref_level_dbm", 10.0);
    for (int i = 0; i < 3; ++i)
        std::snprintf(loss_txt_[i], sizeof loss_txt_[i], "%s",
                      table_to_text(bench_["losses_db"].value(LOSS_KEYS[i], json::array())).c_str());
}

void App::apply_bench_ui() {
    bench_["mode"] = mode_idx_ ? "ota" : "conducted";
    auto gp = gen_profiles(), sp = sa_profiles();
    json& g = bench_["signal_generator"];
    g["enabled"] = g_en_;
    g["profile"] = gp[g_prof_];
    g["address"] = std::string(g_addr_);
    g["port"] = g_port_;
    g["max_freq_hz"] = g_fmax_mhz_ * 1e6;
    g["max_level_dbm"] = g_lmax_;
    json& s = bench_["spectrum_analyzer"];
    s["enabled"] = s_en_;
    s["profile"] = sp[s_prof_];
    s["address"] = std::string(s_addr_);
    s["port"] = s_port_;
    s["max_freq_hz"] = s_fmax_mhz_ * 1e6;
    s["ref_level_dbm"] = s_ref_;
    for (int i = 0; i < 3; ++i) bench_["losses_db"][LOSS_KEYS[i]] = text_to_table(loss_txt_[i]);
    std::lock_guard<std::recursive_mutex> wl(world_.m);
    world_.bench = bench_;
}

void App::start_loss_cal() {
    if (!gen_ || !sa_ || cal_running_) return;
    std::vector<double> freqs;
    std::stringstream ss(cal_freqs_);
    double f;
    while (ss >> f) freqs.push_back(f * 1e6);
    if (freqs.empty()) return;
    if (sim_) {
        std::lock_guard<std::recursive_mutex> wl(world_.m);
        world_.setup = "gen_sa";
    }
    cal_running_ = true;
    cal_status_ = "measuring...";
    double level = cal_level_;
    cal_thread_ = std::thread([this, freqs, level] {
        json table = json::array();
        try {
            gen_->set_level(level);
            gen_->output(true);
            for (double fq : freqs) {
                gen_->set_freq(fq);
                auto [fm, pm] = sa_->measure_peak(fq, 50e3, 1e3, s_ref_);
                double loss = std::round((level - pm) * 100) / 100;
                table.push_back({fq, loss});
                char b[96];
                std::snprintf(b, sizeof b, "%.1f MHz: %.2f dB", fq / 1e6, loss);
                std::lock_guard<std::mutex> lk(cal_m_);
                cal_status_ = b;
            }
            gen_->output(false);
            std::lock_guard<std::mutex> lk(cal_m_);
            cal_table_ = table;
            cal_done_ = true;
            cal_status_ = "filled table with " + std::to_string(table.size()) + " points - press 'Apply & save'";
        } catch (std::exception& e) {
            try {
                gen_->output(false);
            } catch (...) {
            }
            std::lock_guard<std::mutex> lk(cal_m_);
            cal_status_ = std::string("error: ") + e.what();
        }
        cal_running_ = false;
    });
}

void App::draw_bench() {
    ImGui::BeginDisabled(running_);
    ImGui::BeginChild("##benchl", ImVec2(420, 0), ImGuiChildFlags_Border);
    ImGui::TextDisabled("MEASUREMENT MODE");
    const char* modes[] = {"conducted", "ota"};
    ImGui::SetNextItemWidth(200);
    ImGui::Combo("Mode", &mode_idx_, modes, 2);
    help_marker("conducted: cables + attenuators, absolute numbers are judged.\nota: antennas; absolute levels / NF "
                "are not judged - compare units with identical geometry.");
    ImGui::Separator();
    ImGui::TextDisabled("SIGNAL GENERATOR (SCPI, raw socket)");
    auto gp = gen_profiles(), sp = sa_profiles();
    ImGui::PushItemWidth(200);
    ImGui::Checkbox("enabled##g", &g_en_);
    if (ImGui::BeginCombo("Profile##g", gp[g_prof_].c_str())) {
        for (int i = 0; i < int(gp.size()); ++i)
            if (ImGui::Selectable(gp[i].c_str(), g_prof_ == i)) g_prof_ = i;
        ImGui::EndCombo();
    }
    ImGui::InputText("Address##g", g_addr_, sizeof g_addr_);
    ImGui::InputInt("Port##g", &g_port_, 0);
    ImGui::InputDouble("Max freq [MHz]##g", &g_fmax_mhz_, 0, 0, "%.1f");
    ImGui::InputDouble("Max level [dBm]##g", &g_lmax_, 0, 0, "%.1f");
    ImGui::PopItemWidth();
    if (ImGui::Button("Connect##g")) connect_gen();
    ImGui::SameLine();
    if (ImGui::Button("Disconnect##g")) {
        gen_.reset();
        gen_status_ = "not connected";
    }
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("%s", gen_status_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    ImGui::TextDisabled("SPECTRUM ANALYZER (SCPI, raw socket)");
    ImGui::PushItemWidth(200);
    ImGui::Checkbox("enabled##s", &s_en_);
    if (ImGui::BeginCombo("Profile##s", sp[s_prof_].c_str())) {
        for (int i = 0; i < int(sp.size()); ++i)
            if (ImGui::Selectable(sp[i].c_str(), s_prof_ == i)) s_prof_ = i;
        ImGui::EndCombo();
    }
    ImGui::InputText("Address##s", s_addr_, sizeof s_addr_);
    ImGui::InputInt("Port##s", &s_port_, 0);
    ImGui::InputDouble("Max freq [MHz]##s", &s_fmax_mhz_, 0, 0, "%.1f");
    ImGui::InputDouble("Ref level [dBm]##s", &s_ref_, 0, 0, "%.1f");
    ImGui::PopItemWidth();
    if (ImGui::Button("Connect##s")) connect_sa();
    ImGui::SameLine();
    if (ImGui::Button("Disconnect##s")) {
        sa_.reset();
        sa_status_ = "not connected";
    }
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("%s", sa_status_.c_str());
    ImGui::TextDisabled("Other analyzers: override SCPI templates in bench.json -> spectrum_analyzer.commands.");
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("##benchr", ImVec2(0, 0));
    ImGui::TextDisabled("PATH LOSS TABLES  (one 'MHz dB' pair per line, interpolated)");
    float w = (ImGui::GetContentRegionAvail().x - 16) / 3;
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(LOSS_TITLES[i]);
        ImGui::InputTextMultiline((std::string("##loss") + char('0' + i)).c_str(), loss_txt_[i], sizeof loss_txt_[i],
                                  ImVec2(w, 220));
        ImGui::EndGroup();
    }
    ImGui::Separator();
    ImGui::TextDisabled("MEASURE A PATH LOSS:  generator -> path under test -> analyzer");
    ImGui::SetNextItemWidth(300);
    ImGui::Combo("Fill table", &cal_path_, LOSS_TITLES, 3);
    ImGui::SetNextItemWidth(400);
    ImGui::InputText("Frequencies [MHz]", cal_freqs_, sizeof cal_freqs_);
    ImGui::SetNextItemWidth(150);
    ImGui::InputDouble("Generator level [dBm]", &cal_level_, 1, 5, "%.1f");
    ImGui::BeginDisabled(!gen_ || !sa_ || cal_running_);
    if (ImGui::Button("Measure")) start_loss_cal();
    ImGui::EndDisabled();
    {
        std::lock_guard<std::mutex> lk(cal_m_);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", (!gen_ || !sa_) ? "(connect generator and analyzer first)" : cal_status_.c_str());
    }
    ImGui::Separator();
    if (ImGui::Button("Apply & save bench.json", ImVec2(220, 32))) {
        try {
            apply_bench_ui();
            cfg::save_json(cfg::bench_file(), bench_);
            bench_status_ = "saved " + cfg::bench_file().string();
        } catch (std::exception& e) {
            bench_status_ = std::string("error: ") + e.what();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload limits.json", ImVec2(180, 32))) {
        limits_ = cfg::load_limits();
        bench_status_ = "reloaded " + cfg::limits_file().string();
    }
    ImGui::TextDisabled("%s", bench_status_.c_str());
    ImGui::TextDisabled("Config folder: %s", cfg::config_dir().string().c_str());
    ImGui::EndChild();
    ImGui::EndDisabled();
}

// ============================================================================ compare tab
void App::refresh_compare() {
    units_ = compare::load_units();
    fleet_ = compare::fleet_deviation(units_, limits_);
}

void App::draw_compare() {
    if (ImGui::Button("Refresh")) refresh_compare();
    ImGui::SameLine();
    int bad = 0;
    for (auto& [s, u] : units_) bad += (u.overall == "fail" || u.overall == "error");
    ImGui::TextDisabled("%d units, %d failing.  Fleet deviation needs >= 3 units at the same frequencies (same mode).",
                        int(units_.size()), bad);
    const auto& cols = compare::columns();
    std::vector<const compare::Curve*> fc;
    for (auto& c : compare::curves())
        if (c.fleet) fc.push_back(&c);
    int ncol = 3 + int(cols.size()) + int(fc.size());
    if (ImGui::BeginTable("##cmp", ncol,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_SizingFixedFit,
                          ImVec2(0, 240))) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn("Unit");
        ImGui::TableSetupColumn("Overall");
        ImGui::TableSetupColumn("Last run");
        for (auto& c : cols) ImGui::TableSetupColumn(c.label);
        std::vector<std::string> fl;
        for (auto* c : fc) {
            std::string l = c->label;
            fl.push_back("vs fleet: " + l.substr(0, l.find('[')));
        }
        for (auto& l : fl) ImGui::TableSetupColumn(l.c_str());
        ImGui::TableHeadersRow();
        for (auto& [serial, u] : units_) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(serial.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, status_bg(u.overall));
            ImGui::TextColored(status_col(u.overall), "%s", upper(u.overall).c_str());
            ImGui::TableSetColumnIndex(2);
            std::string lr = u.last_run;
            std::replace(lr.begin(), lr.end(), 'T', ' ');
            ImGui::TextUnformatted(lr.c_str());
            int ci = 3;
            for (auto& c : cols) {
                ImGui::TableSetColumnIndex(ci++);
                auto it = u.tests.find(c.test);
                if (it == u.tests.end() || !it->second["metrics"].contains(c.metric)) continue;
                const json& m = it->second["metrics"][c.metric];
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, status_bg(m["status"].get<std::string>()));
                ImGui::TextUnformatted(fmt_val(m["value"]).c_str());
            }
            for (auto* c : fc) {
                ImGui::TableSetColumnIndex(ci++);
                auto it = fleet_.find(serial);
                if (it == fleet_.end() || !it->second.count(c->label)) continue;
                auto [d, st] = it->second.at(c->label);
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, status_bg(st));
                ImGui::Text("%.1f dB", d);
            }
        }
        ImGui::EndTable();
    }
    const auto& cv = compare::curves();
    ImGui::SetNextItemWidth(420);
    if (ImGui::BeginCombo("Curve", cv[curve_idx_].label)) {
        for (int i = 0; i < int(cv.size()); ++i)
            if (ImGui::Selectable(cv[i].label, curve_idx_ == i)) curve_idx_ = i;
        ImGui::EndCombo();
    }
    if (ImPlot::BeginPlot("##cmpplot", ImVec2(-1, -1))) {
        ImPlot::SetupAxes("Frequency [MHz]", cv[curve_idx_].label, ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        for (auto& [serial, u] : units_) {
            auto [xs, ys] = compare::curve(u, cv[curve_idx_]);
            if (xs.empty()) continue;
            for (auto& x : xs) x /= 1e6;
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 3);
            ImPlot::PlotLine(serial.c_str(), xs.data(), ys.data(), int(xs.size()));
        }
        ImPlot::EndPlot();
    }
}

// ============================================================================ log tab
void App::draw_log() {
    if (ImGui::SmallButton("Clear")) {
        std::lock_guard<std::mutex> lk(log_m_);
        log_.clear();
    }
    ImGui::BeginChild("##logtxt", ImVec2(0, 0), ImGuiChildFlags_Border);
    std::lock_guard<std::mutex> lk(log_m_);
    for (auto& l : log_) ImGui::TextUnformatted(l.c_str());
    if (log_scroll_) {
        ImGui::SetScrollHereY(1.0f);
        log_scroll_ = false;
    }
    ImGui::EndChild();
}

// ============================================================================ demo / screenshots
bool App::want_screenshot(std::string& path) {
    if (shot_path_.empty()) return false;
    path = shot_path_;
    shot_path_.clear();
    return true;
}

void App::demo_tick() {
    ++demo_frames_;
    auto shot = [&](const char* name) { shot_path_ = demo_dir_ + "/" + name; };
    switch (demo_state_) {
        case 0:
            if (demo_frames_ > 5) {
                connect_device("sim:2");
                force_tab_ = 0;
                start_tests();
                demo_state_ = 1;
            }
            break;
        case 1:
            if (!running_ && !test_thread_.joinable()) {
                demo_state_ = 2;
                demo_frames_ = 0;
            }
            break;
        case 2:
            if (demo_frames_ == 10) shot("cpp_tests.bmp");
            if (demo_frames_ == 12) {
                std::lock_guard<std::mutex> lk(res_m_);
                for (int i = 0; i < int(results_.size()); ++i)
                    if (results_[i]["id"] == "rx_sweep") sel_result_ = i;
                detail_tab_ = 1;
                force_tab_ = -2;
            }
            if (demo_frames_ == 25) shot("cpp_tests_plot.bmp");
            if (demo_frames_ == 27) {
                force_tab_ = 1;
                {
                    std::lock_guard<std::recursive_mutex> wl(world_.m);
                    world_.setup = "gen_rx";
                }
                sim_setup_ = 1;
                gen_mhz_ = 1000.3;
                gen_dbm_ = -20;
                gen_rf_ = true;
                apply_gen();
                demo_t0_ = now_s();
                demo_state_ = 3;
            }
            break;
        case 3:
            force_tab_ = 1;
            if (!live_run_ && now_s() - demo_t0_ < 0.5) start_live();
            if (now_s() - demo_t0_ > 3.0) {
                shot("cpp_live.bmp");
                demo_state_ = 4;
                demo_frames_ = 0;
            }
            break;
        case 4:
            if (demo_frames_ == 2) {
                stop_live();
                refresh_compare();
                force_tab_ = 3;
            }
            if (demo_frames_ == 10) shot("cpp_compare.bmp");
            if (demo_frames_ == 12) force_tab_ = 2;
            if (demo_frames_ == 20) shot("cpp_bench.bmp");
            if (demo_frames_ == 24) quit_ = true;
            break;
    }
}
