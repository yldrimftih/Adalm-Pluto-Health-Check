// ImGui front end: devices panel + Tests / Live / Bench / Compare / Log tabs.
#pragma once
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

#include "compare.hpp"
#include "radio.hpp"
#include "sim.hpp"

using json = nlohmann::json;

struct LiveFrame {
    std::vector<double> f_mhz, db;
    std::vector<float> i, q;
    double peak_mhz = 0, peak_db = 0, rms_dbfs = 0, clip = 0;
};

class App {
public:
    explicit App(bool sim, std::string demo_dir = "");
    ~App();
    void draw();                         // one UI frame
    bool want_screenshot(std::string& path);   // demo mode: frame should be captured to path
    bool want_quit() const { return quit_; }

private:
    // ---- panels
    void draw_devices();
    void draw_tests();
    void draw_live();
    void draw_bench();
    void draw_compare();
    void draw_log();
    void draw_prompt();
    void demo_tick();

    // ---- actions
    void log(const std::string& s);
    void scan();
    void connect_device(const std::string& uri);
    void disconnect_device(const std::string& uri);
    IRadio* dev();
    json& session();
    void connect_gen();
    void connect_sa();
    void start_tests();
    void start_live();
    void stop_live();
    void apply_rx();
    void apply_tx();
    void apply_gen();
    void load_bench_ui();
    void apply_bench_ui();
    void refresh_compare();
    void refresh_info(bool force);
    void upload_waterfall();
    void start_loss_cal();

    bool sim_;
    SimWorld world_;
    json bench_, limits_;

    // devices
    std::vector<FoundDevice> found_;
    std::map<std::string, std::unique_ptr<IRadio>> connected_;
    std::map<std::string, json> sessions_;
    std::string current_, selected_uri_, dev_error_;
    char manual_uri_[128] = "";
    std::string info_text_;
    double last_info_ = -1e9;

    // instruments
    std::unique_ptr<IGen> gen_;
    std::unique_ptr<ISa> sa_;
    std::string gen_status_ = "not connected", sa_status_ = "not connected";

    // log
    std::mutex log_m_;
    std::vector<std::string> log_;
    bool log_scroll_ = false;

    // tests
    std::map<std::string, bool> selected_;
    char note_[128] = "";
    std::thread test_thread_;
    std::atomic<bool> running_{false}, abort_{false};
    std::mutex res_m_;
    std::vector<json> results_;
    float prog_ = 0;
    std::string prog_text_ = "idle", overall_, saved_path_;
    std::vector<double> mon_f_, mon_db_;
    std::string mon_label_;
    int sel_result_ = -1;
    int detail_tab_ = 0;
    // cabling prompt (runner thread waits on cv)
    std::mutex prompt_m_;
    std::condition_variable prompt_cv_;
    bool prompt_pending_ = false;
    std::string prompt_setup_, prompt_text_, prompt_answer_;

    // live
    std::thread live_thread_;
    std::atomic<bool> live_run_{false};
    std::mutex live_m_;
    LiveFrame live_frame_;
    bool live_new_ = false;
    std::vector<double> avg_db_;
    std::string live_error_;
    double rx_lo_mhz_ = 1000, fs_msps_ = 2.5, bw_mhz_ = 2.0;
    int gain_db_ = 30, gain_mode_ = 0, fft_idx_ = 3, avg_n_ = 2;
    bool tx_on_ = false;
    double tx_lo_mhz_ = 1000, tx_off_khz_ = 250, tx_amp_dbfs_ = -6, tx_att_db_ = -20;
    double gen_mhz_ = 1000.3, gen_dbm_ = -60;
    bool gen_rf_ = false;
    int sim_setup_ = 0;
    static constexpr int WF_W = 1024, WF_H = 200;
    std::vector<uint32_t> wf_;
    unsigned int wf_tex_ = 0;
    double wf_x0_ = 0, wf_x1_ = 1;
    uint32_t lut_[256] = {};

    // bench UI buffers
    int mode_idx_ = 0;
    bool g_en_ = true, s_en_ = false;
    int g_prof_ = 0, s_prof_ = 0;
    char g_addr_[128] = "", s_addr_[128] = "";
    int g_port_ = 5025, s_port_ = 5025;
    double g_fmax_mhz_ = 3000, g_lmax_ = 10, s_fmax_mhz_ = 3000, s_ref_ = 10;
    char loss_txt_[3][2048] = {};
    int cal_path_ = 0;
    char cal_freqs_[256] = "100 350 750 1000 1500 2000 2500 2990";
    double cal_level_ = -10;
    std::thread cal_thread_;
    std::atomic<bool> cal_running_{false};
    std::string cal_status_;
    std::mutex cal_m_;
    json cal_table_;
    bool cal_done_ = false;
    std::string bench_status_;

    // compare
    std::map<std::string, compare::Unit> units_;
    std::map<std::string, std::map<std::string, std::pair<double, std::string>>> fleet_;
    int curve_idx_ = 0;

    // tabs / demo
    int force_tab_ = -1;
    std::string demo_dir_;
    int demo_state_ = 0, demo_frames_ = 0;
    double demo_t0_ = 0;
    std::string shot_path_;
    bool quit_ = false;
};
