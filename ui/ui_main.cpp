#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "fb_evdev_hal.h"
#include "lv_tick_custom.h"
#include "lvgl.h"

extern "C" uint32_t gw_lv_tick_get(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

namespace {

std::atomic<bool> g_ui_running(true);

void on_ui_signal(int sig) {
    (void)sig;
    g_ui_running.store(false);
}

struct GatewayState {
    int als = 0;
    int ps = 0;
    int ir = 0;
    double ax = 0.0;
    double ay = 0.0;
    double az = 0.0;
    double temp = 0.0;
    double m_temp = 0.0;
    double m_volt = 0.0;
    int als_thr = 80;
    int ps_thr = 200;
    int alarm = 0;
    int muted = 0;
    int net = 0;
    int db = 0;
    int mask = 0;
    int led_ov = -1;
    std::string reason;
};

bool json_get_double(const std::string& json, const char* key, double& out) {
    std::string pat = std::string("\"") + key + "\":";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) {
        return false;
    }
    pos += pat.size();
    char* end = nullptr;
    double val = std::strtod(json.c_str() + pos, &end);
    if (end == json.c_str() + pos) {
        return false;
    }
    out = val;
    return true;
}

bool json_get_int(const std::string& json, const char* key, int& out) {
    double v = 0.0;
    if (!json_get_double(json, key, v)) {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool json_get_string(const std::string& json, const char* key, std::string& out) {
    std::string pat = std::string("\"") + key + "\":\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) {
        return false;
    }
    pos += pat.size();
    size_t end = json.find('"', pos);
    if (end == std::string::npos) {
        return false;
    }
    out = json.substr(pos, end - pos);
    return true;
}

class IpcClient {
public:
    explicit IpcClient(const std::string& path) : path_(path), fd_(-1), last_try_ms_(0) {}
    ~IpcClient() {
        disconnect();
    }

    bool connected() const {
        return fd_ >= 0;
    }

    void poll(GatewayState& st, bool& got_update) {
        got_update = false;
        if (fd_ < 0) {
            const uint32_t now = gw_lv_tick_get();
            if (now - last_try_ms_ >= 500u) {
                last_try_ms_ = now;
                try_connect();
            }
            return;
        }

        char buf[1024];
        while (true) {
            const ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
            if (n > 0) {
                rx_buf_.append(buf, static_cast<size_t>(n));
                if (rx_buf_.size() > 8192) {
                    rx_buf_.clear();
                }
                while (true) {
                    const size_t nl = rx_buf_.find('\n');
                    if (nl == std::string::npos) {
                        break;
                    }
                    std::string line = rx_buf_.substr(0, nl);
                    rx_buf_.erase(0, nl + 1);
                    if (parse_status(line, st)) {
                        got_update = true;
                    }
                }
            } else if (n == 0) {
                disconnect();
                return;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return;
                }
                disconnect();
                return;
            }
        }
    }

    void send_cmd(const std::string& cmd) {
        if (fd_ < 0) {
            return;
        }
        std::string msg = cmd + "\n";
        const ssize_t n = ::send(fd_, msg.data(), msg.size(), MSG_NOSIGNAL);
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            disconnect();
        }
    }

    void force_disconnect() {
        disconnect();
    }

private:
    void try_connect() {
        const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return;
        }
        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, path_.c_str(), sizeof(addr.sun_path) - 1);
        if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
            fd_ = fd;
            rx_buf_.clear();
        } else {
            ::close(fd);
        }
    }

    void disconnect() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        rx_buf_.clear();
    }

    bool parse_status(const std::string& line, GatewayState& st) {
        int als = 0;
        if (!json_get_int(line, "als", als)) {
            return false;
        }
        st.als = als;
        json_get_int(line, "ps", st.ps);
        json_get_int(line, "ir", st.ir);
        json_get_double(line, "ax", st.ax);
        json_get_double(line, "ay", st.ay);
        json_get_double(line, "az", st.az);
        json_get_double(line, "temp", st.temp);
        json_get_double(line, "m_temp", st.m_temp);
        json_get_double(line, "m_volt", st.m_volt);
        json_get_int(line, "als_thr", st.als_thr);
        json_get_int(line, "ps_thr", st.ps_thr);
        json_get_int(line, "alarm", st.alarm);
        json_get_int(line, "muted", st.muted);
        json_get_int(line, "net", st.net);
        json_get_int(line, "db", st.db);
        json_get_int(line, "mask", st.mask);
        json_get_int(line, "led_ov", st.led_ov);
        json_get_string(line, "reason", st.reason);
        return true;
    }

    std::string path_;
    int fd_;
    uint32_t last_try_ms_;
    std::string rx_buf_;
};

struct DashboardWidgets {
    IpcClient* ipc = nullptr;
    GatewayState* state = nullptr;
    bool starting_hint = false;

    lv_obj_t* pill_gw = nullptr;
    lv_obj_t* lbl_gw = nullptr;
    lv_obj_t* pill_net = nullptr;
    lv_obj_t* lbl_net = nullptr;
    lv_obj_t* lbl_db = nullptr;

    lv_obj_t* banner = nullptr;
    lv_obj_t* lbl_banner = nullptr;

    lv_obj_t* lbl_als_val = nullptr;
    lv_obj_t* lbl_ps_ir = nullptr;
    lv_obj_t* bar_als = nullptr;
    lv_obj_t* lbl_als_thr = nullptr;

    lv_obj_t* lbl_acc = nullptr;
    lv_obj_t* lbl_board_temp = nullptr;
    lv_obj_t* lbl_mask = nullptr;

    lv_obj_t* lbl_plc_temp = nullptr;
    lv_obj_t* lbl_plc_volt = nullptr;
    lv_obj_t* lbl_plc_stat = nullptr;

    lv_obj_t* chart = nullptr;
    lv_chart_series_t* ser_als = nullptr;
};

lv_obj_t* make_card(lv_obj_t* parent, int x, int y, int w, int h, const char* title) {
    lv_obj_t* card = lv_obj_create(parent);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x334155), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_set_style_pad_all(card, 10, 0);

    lv_obj_t* t = lv_label_create(card);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    return card;
}

lv_obj_t* make_action_btn(lv_obj_t* parent, int x, int y, int w, int h, const char* text,
                          uint32_t hex_color, lv_event_cb_t cb, void* user_data) {
    lv_obj_t* btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(hex_color), 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t* lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_center(lbl);
    return btn;
}

void on_exit_click(lv_event_t* e) {
    (void)e;
    g_ui_running.store(false);
}

void on_start_click(lv_event_t* e) {
    auto* w = static_cast<DashboardWidgets*>(lv_event_get_user_data(e));
    w->starting_hint = true;
    lv_obj_set_style_bg_color(w->pill_gw, lv_color_hex(0xD97706), 0);
    lv_label_set_text(w->lbl_gw, "STARTING");
    lv_obj_set_style_bg_color(w->banner, lv_color_hex(0x92400E), 0);
    lv_label_set_text(w->lbl_banner, "LOADING DRIVERS & STARTING COLLECTION...");
    int rc = std::system("/opt/edgegw/gw_ctl.sh start >/dev/null 2>&1 &");
    (void)rc;
}

void on_stop_click(lv_event_t* e) {
    auto* w = static_cast<DashboardWidgets*>(lv_event_get_user_data(e));
    w->starting_hint = false;
    w->ipc->force_disconnect();
    int rc = std::system("/opt/edgegw/gw_ctl.sh stop >/dev/null 2>&1 &");
    (void)rc;
    lv_obj_set_style_bg_color(w->pill_gw, lv_color_hex(0x475569), 0);
    lv_label_set_text(w->lbl_gw, "STOPPED");
    lv_obj_set_style_bg_color(w->pill_net, lv_color_hex(0x475569), 0);
    lv_label_set_text(w->lbl_net, "NET: OFF");
    lv_obj_set_style_bg_color(w->banner, lv_color_hex(0x334155), 0);
    lv_label_set_text(w->lbl_banner, "STOPPED - TAP [START] TO BEGIN COLLECTION");
}

void on_mute_click(lv_event_t* e) {
    auto* w = static_cast<DashboardWidgets*>(lv_event_get_user_data(e));
    w->ipc->send_cmd("mute");
}

void on_led_cycle_click(lv_event_t* e) {
    auto* w = static_cast<DashboardWidgets*>(lv_event_get_user_data(e));
    // 循环切换：AUTO(-1) -> ON(1) -> OFF(0) -> AUTO(-1)
    if (w->state->led_ov < 0) {
        w->ipc->send_cmd("led=1");
    } else if (w->state->led_ov == 1) {
        w->ipc->send_cmd("led=0");
    } else {
        w->ipc->send_cmd("led=auto");
    }
}

void on_thr_dec_click(lv_event_t* e) {
    auto* w = static_cast<DashboardWidgets*>(lv_event_get_user_data(e));
    int next = w->state->als_thr - 20;
    if (next < 0)
        next = 0;
    w->ipc->send_cmd("als_low=" + std::to_string(next));
}

void on_thr_inc_click(lv_event_t* e) {
    auto* w = static_cast<DashboardWidgets*>(lv_event_get_user_data(e));
    int next = w->state->als_thr + 20;
    if (next > 1000)
        next = 1000;
    w->ipc->send_cmd("als_low=" + std::to_string(next));
}

void build_dashboard(DashboardWidgets& w) {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // 1. 顶部状态栏 (800x48)
    lv_obj_t* top = lv_obj_create(scr);
    lv_obj_set_pos(top, 0, 0);
    lv_obj_set_size(top, 800, 48);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(top, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_radius(top, 0, 0);
    lv_obj_set_style_pad_all(top, 0, 0);

    lv_obj_t* title = lv_label_create(top);
    lv_label_set_text(title, "IMX6-EDGE-GW  v1.0");
    lv_obj_set_style_text_color(title, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_pos(title, 14, 12);

    w.pill_gw = lv_obj_create(top);
    lv_obj_set_pos(w.pill_gw, 255, 9);
    lv_obj_set_size(w.pill_gw, 130, 30);
    lv_obj_clear_flag(w.pill_gw, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(w.pill_gw, lv_color_hex(0x475569), 0);
    lv_obj_set_style_border_width(w.pill_gw, 0, 0);
    lv_obj_set_style_radius(w.pill_gw, 15, 0);
    lv_obj_set_style_pad_all(w.pill_gw, 0, 0);
    w.lbl_gw = lv_label_create(w.pill_gw);
    lv_label_set_text(w.lbl_gw, "STOPPED");
    lv_obj_set_style_text_color(w.lbl_gw, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(w.lbl_gw, &lv_font_montserrat_14, 0);
    lv_obj_center(w.lbl_gw);

    w.pill_net = lv_obj_create(top);
    lv_obj_set_pos(w.pill_net, 396, 9);
    lv_obj_set_size(w.pill_net, 140, 30);
    lv_obj_clear_flag(w.pill_net, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(w.pill_net, lv_color_hex(0x475569), 0);
    lv_obj_set_style_border_width(w.pill_net, 0, 0);
    lv_obj_set_style_radius(w.pill_net, 15, 0);
    lv_obj_set_style_pad_all(w.pill_net, 0, 0);
    w.lbl_net = lv_label_create(w.pill_net);
    lv_label_set_text(w.lbl_net, "NET: OFF");
    lv_obj_set_style_text_color(w.lbl_net, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(w.lbl_net, &lv_font_montserrat_14, 0);
    lv_obj_center(w.lbl_net);

    w.lbl_db = lv_label_create(top);
    lv_label_set_text(w.lbl_db, "SQLite: 0");
    lv_obj_set_style_text_color(w.lbl_db, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(w.lbl_db, &lv_font_montserrat_16, 0);
    lv_obj_set_pos(w.lbl_db, 552, 14);

    make_action_btn(top, 704, 7, 84, 34, "EXIT", 0x64748B, on_exit_click, &w);

    // 2. 状态/告警横幅 (776x38)
    w.banner = lv_obj_create(scr);
    lv_obj_set_pos(w.banner, 12, 58);
    lv_obj_set_size(w.banner, 776, 38);
    lv_obj_clear_flag(w.banner, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x334155), 0);
    lv_obj_set_style_border_width(w.banner, 0, 0);
    lv_obj_set_style_radius(w.banner, 8, 0);
    lv_obj_set_style_pad_all(w.banner, 0, 0);
    w.lbl_banner = lv_label_create(w.banner);
    lv_label_set_text(w.lbl_banner, "STANDBY - TAP [START] TO BEGIN COLLECTION");
    lv_obj_set_style_text_color(w.lbl_banner, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(w.lbl_banner, &lv_font_montserrat_16, 0);
    lv_obj_center(w.lbl_banner);

    // 3. 卡片 1：AP3216C 光照/接近传感器 (I2C1)
    lv_obj_t* c1 = make_card(scr, 12, 106, 382, 142, "AP3216C OPTICAL (I2C1 0x1E)");
    w.lbl_als_val = lv_label_create(c1);
    lv_label_set_text(w.lbl_als_val, "ALS: ---");
    lv_obj_set_style_text_color(w.lbl_als_val, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_text_font(w.lbl_als_val, &lv_font_montserrat_28, 0);
    lv_obj_set_pos(w.lbl_als_val, 0, 24);

    w.lbl_ps_ir = lv_label_create(c1);
    lv_label_set_text(w.lbl_ps_ir, "PS: ---   IR: ---");
    lv_obj_set_style_text_color(w.lbl_ps_ir, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(w.lbl_ps_ir, &lv_font_montserrat_16, 0);
    lv_obj_set_pos(w.lbl_ps_ir, 0, 62);

    w.bar_als = lv_bar_create(c1);
    lv_obj_set_size(w.bar_als, 358, 14);
    lv_obj_set_pos(w.bar_als, 0, 88);
    lv_bar_set_range(w.bar_als, 0, 1000);
    lv_obj_set_style_bg_color(w.bar_als, lv_color_hex(0x0F172A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(w.bar_als, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);

    w.lbl_als_thr = lv_label_create(c1);
    lv_label_set_text(w.lbl_als_thr, "Alarm Threshold: ALS < 80");
    lv_obj_set_style_text_color(w.lbl_als_thr, lv_color_hex(0xF59E0B), 0);
    lv_obj_set_style_text_font(w.lbl_als_thr, &lv_font_montserrat_14, 0);
    lv_obj_set_pos(w.lbl_als_thr, 0, 106);

    // 4. 卡片 2：ICM-20608 六轴 IMU (ECSPI3)
    lv_obj_t* c2 = make_card(scr, 406, 106, 382, 142, "ICM-20608 6-AXIS IMU (ECSPI3)");
    w.lbl_acc = lv_label_create(c2);
    lv_label_set_text(w.lbl_acc, "X: +0.00g\nY: +0.00g   Z: +0.00g");
    lv_obj_set_style_text_color(w.lbl_acc, lv_color_hex(0x34D399), 0);
    lv_obj_set_style_text_font(w.lbl_acc, &lv_font_montserrat_20, 0);
    lv_obj_set_pos(w.lbl_acc, 0, 26);

    w.lbl_board_temp = lv_label_create(c2);
    lv_label_set_text(w.lbl_board_temp, "Board Temp: --.- C");
    lv_obj_set_style_text_color(w.lbl_board_temp, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(w.lbl_board_temp, &lv_font_montserrat_16, 0);
    lv_obj_set_pos(w.lbl_board_temp, 0, 82);

    w.lbl_mask = lv_label_create(c2);
    lv_label_set_text(w.lbl_mask, "Bus Mask: 0x0");
    lv_obj_set_style_text_color(w.lbl_mask, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(w.lbl_mask, &lv_font_montserrat_14, 0);
    lv_obj_set_pos(w.lbl_mask, 0, 106);

    // 5. 卡片 3：Modbus PLC 南向采集
    lv_obj_t* c3 = make_card(scr, 12, 258, 382, 142, "SOUTHBOUND MODBUS PLC (libmodbus)");
    w.lbl_plc_temp = lv_label_create(c3);
    lv_label_set_text(w.lbl_plc_temp, "PLC: --.- C");
    lv_obj_set_style_text_color(w.lbl_plc_temp, lv_color_hex(0xFBBF24), 0);
    lv_obj_set_style_text_font(w.lbl_plc_temp, &lv_font_montserrat_28, 0);
    lv_obj_set_pos(w.lbl_plc_temp, 0, 28);

    w.lbl_plc_volt = lv_label_create(c3);
    lv_label_set_text(w.lbl_plc_volt, "Voltage: ---.- V");
    lv_obj_set_style_text_color(w.lbl_plc_volt, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(w.lbl_plc_volt, &lv_font_montserrat_20, 0);
    lv_obj_set_pos(w.lbl_plc_volt, 0, 68);

    w.lbl_plc_stat = lv_label_create(c3);
    lv_label_set_text(w.lbl_plc_stat, "Link: OFFLINE (Fault Isolated)");
    lv_obj_set_style_text_color(w.lbl_plc_stat, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(w.lbl_plc_stat, &lv_font_montserrat_14, 0);
    lv_obj_set_pos(w.lbl_plc_stat, 0, 104);

    // 6. 卡片 4：实时光照波形曲线
    lv_obj_t* c4 = make_card(scr, 406, 258, 382, 142, "REAL-TIME ALS WAVEFORM (5Hz)");
    w.chart = lv_chart_create(c4);
    lv_obj_set_pos(w.chart, 0, 24);
    lv_obj_set_size(w.chart, 358, 96);
    lv_chart_set_type(w.chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(w.chart, 40);
    lv_chart_set_range(w.chart, LV_CHART_AXIS_PRIMARY_Y, 0, 600);
    lv_chart_set_update_mode(w.chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_bg_color(w.chart, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_border_color(w.chart, lv_color_hex(0x334155), 0);
    lv_obj_set_style_size(w.chart, 0, LV_PART_INDICATOR);
    w.ser_als = lv_chart_add_series(w.chart, lv_color_hex(0x38BDF8), LV_CHART_AXIS_PRIMARY_Y);

    // 7. 底部触摸控制栏：START / STOP（开始与结束采集）+ 消音 + LED 切换 + 调阈值
    const int btn_y = 414;
    const int btn_h = 54;
    make_action_btn(scr, 12, btn_y, 124, btn_h, "START", 0x059669, on_start_click, &w);
    make_action_btn(scr, 146, btn_y, 124, btn_h, "STOP", 0xDC2626, on_stop_click, &w);
    make_action_btn(scr, 280, btn_y, 120, btn_h, "MUTE", 0xD97706, on_mute_click, &w);
    make_action_btn(scr, 410, btn_y, 124, btn_h, "LED MODE", 0x2563EB, on_led_cycle_click, &w);
    make_action_btn(scr, 544, btn_y, 118, btn_h, "THR -20", 0x0F766E, on_thr_dec_click, &w);
    make_action_btn(scr, 672, btn_y, 116, btn_h, "THR +20", 0x0F766E, on_thr_inc_click, &w);
}

void refresh_widgets(DashboardWidgets& w, bool ipc_ok) {
    const GatewayState& s = *(w.state);
    if (!ipc_ok) {
        if (w.starting_hint) {
            return;
        }
        lv_obj_set_style_bg_color(w.pill_gw, lv_color_hex(0x475569), 0);
        lv_label_set_text(w.lbl_gw, "STOPPED");
        lv_obj_set_style_bg_color(w.pill_net, lv_color_hex(0x475569), 0);
        lv_label_set_text(w.lbl_net, "NET: OFF");
        lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x334155), 0);
        lv_label_set_text(w.lbl_banner, "STANDBY - TAP [START] TO BEGIN COLLECTION");
        return;
    }

    w.starting_hint = false;
    lv_obj_set_style_bg_color(w.pill_gw, lv_color_hex(0x059669), 0);
    lv_label_set_text(w.lbl_gw, "RUNNING");

    lv_obj_set_style_bg_color(w.pill_net, lv_color_hex(s.net ? 0x059669 : 0xDC2626), 0);
    lv_label_set_text(w.lbl_net, s.net ? "NET: ONLINE" : "NET: OFFLINE");
    lv_label_set_text_fmt(w.lbl_db, "SQLite: %d", s.db);

    if (s.alarm) {
        lv_obj_set_style_bg_color(w.banner, lv_color_hex(s.muted ? 0xB45309 : 0xDC2626), 0);
        lv_label_set_text_fmt(w.lbl_banner, "%s: %s", s.muted ? "ALARM (MUTED)" : "ALARM ACTIVE",
                              s.reason.empty() ? "THRESHOLD EXCEEDED" : s.reason.c_str());
    } else {
        lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x065F46), 0);
        lv_label_set_text(w.lbl_banner, "COLLECTING (5Hz) - TAP [STOP] TO PAUSE");
    }

    lv_label_set_text_fmt(w.lbl_als_val, "ALS: %d", s.als);
    lv_label_set_text_fmt(w.lbl_ps_ir, "PS: %d   IR: %d", s.ps, s.ir);
    lv_bar_set_value(w.bar_als, (s.als > 1000) ? 1000 : s.als, LV_ANIM_OFF);
    lv_label_set_text_fmt(w.lbl_als_thr, "Alarm Threshold: ALS < %d  (LED=%s)", s.als_thr,
                          (s.led_ov < 0) ? "AUTO" : (s.led_ov ? "ON" : "OFF"));

    char buf[96];
    std::snprintf(buf, sizeof(buf), "X: %+.2fg\nY: %+.2fg   Z: %+.2fg", s.ax, s.ay, s.az);
    lv_label_set_text(w.lbl_acc, buf);
    std::snprintf(buf, sizeof(buf), "Board Temp: %.1f C", s.temp);
    lv_label_set_text(w.lbl_board_temp, buf);
    lv_label_set_text_fmt(w.lbl_mask, "Bus Mask: 0x%x (I2C=%d SPI=%d MB=%d)", s.mask,
                          (s.mask & 1) ? 1 : 0, (s.mask & 2) ? 1 : 0, (s.mask & 4) ? 1 : 0);

    if (s.mask & 4) {
        std::snprintf(buf, sizeof(buf), "PLC: %.1f C", s.m_temp);
        lv_label_set_text(w.lbl_plc_temp, buf);
        std::snprintf(buf, sizeof(buf), "Voltage: %.1f V", s.m_volt);
        lv_label_set_text(w.lbl_plc_volt, buf);
        lv_obj_set_style_text_color(w.lbl_plc_stat, lv_color_hex(0x34D399), 0);
        lv_label_set_text(w.lbl_plc_stat, "Link: ONLINE (Modbus Active)");
    } else {
        lv_label_set_text(w.lbl_plc_temp, "PLC: --.- C");
        lv_label_set_text(w.lbl_plc_volt, "Voltage: ---.- V");
        lv_obj_set_style_text_color(w.lbl_plc_stat, lv_color_hex(0x94A3B8), 0);
        lv_label_set_text(w.lbl_plc_stat, "Link: OFFLINE (Fault Isolated)");
    }

    const int32_t chart_val = (s.als > 600) ? 600 : s.als;
    lv_chart_set_next_value(w.chart, w.ser_als, static_cast<lv_coord_t>(chart_val));
}

}  // namespace

int main() {
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, on_ui_signal);
    std::signal(SIGTERM, on_ui_signal);

    lv_init();
    gw_ui::FbEvdevHal fb_hal;
    if (!fb_hal.init()) {
        return 1;
    }

    IpcClient ipc("/tmp/imx6-edge-gw.sock");
    GatewayState state;
    DashboardWidgets widgets;
    widgets.ipc = &ipc;
    widgets.state = &state;
    build_dashboard(widgets);

    bool prev_connected = false;
    while (g_ui_running.load()) {
        bool updated = false;
        ipc.poll(state, updated);
        const bool now_connected = ipc.connected();
        if (updated || now_connected != prev_connected) {
            refresh_widgets(widgets, now_connected);
            prev_connected = now_connected;
        }
        lv_timer_handler();
        usleep(10000);
    }

    fb_hal.shutdown();
    return 0;
}