#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "crash_handler.h"
#include "hal.h"
#include "ipc_server.h"
#include "logger.h"
#include "modbus_collector.h"
#include "offline_store.h"
#include "ring_buffer.h"
#include "rule_engine.h"
#include "tcp_client.h"
#include "watchdog_guard.h"

#ifndef GW_VERSION
#define GW_VERSION "0.0.0-unknown"
#endif

#ifndef GW_ENABLE_MOCK
#define GW_ENABLE_MOCK 0
#endif

namespace {

std::atomic<bool> g_running(true);

void handle_signal(int sig) {
    (void)sig;
    g_running.store(false);
}

uint64_t steady_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void print_usage(const char* prog_name) {
    std::cerr << "Usage: " << prog_name << " [--version|-v] [--mode] [--config <path>]"
              << " [--server <ip>] [--port <num>] [--db <path>] [--duration <sec>]"
              << " [--watchdog|--no-watchdog] [--test-crash] [--help|-h]\n";
}

const char* build_mode_name() {
#if GW_ENABLE_MOCK
    return "x86-mock";
#else
    return "imx6ull-hw";
#endif
}

const char* arch_name() {
#if defined(__arm__)
    return "ARM (32-bit)";
#elif defined(__x86_64__)
    return "x86_64";
#else
    return "unknown-arch";
#endif
}

gw::LogLevel parse_log_level(const std::string& level_str) {
    if (level_str == "DEBUG") {
        return gw::LogLevel::kDebug;
    }
    if (level_str == "WARN") {
        return gw::LogLevel::kWarn;
    }
    if (level_str == "ERROR") {
        return gw::LogLevel::kError;
    }
    return gw::LogLevel::kInfo;
}

std::string format_telemetry_json(uint64_t rid, const gw::TelemetryFrame& f,
                                  const gw::AlarmDecision& d) {
    char buf[352];
    std::snprintf(buf, sizeof(buf),
                  "{\"rid\":%llu,\"seq\":%u,\"ts\":%llu,\"mask\":%u,\"als\":%u,\"ps\":%u,"
                  "\"ir\":%u,\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,\"temp\":%.1f,"
                  "\"m_temp\":%.1f,\"m_volt\":%.1f,\"alarm\":%d,\"muted\":%d}",
                  static_cast<unsigned long long>(rid), f.seq,
                  static_cast<unsigned long long>(f.timestamp_ms), f.valid_mask, f.als, f.ps, f.ir,
                  f.accel_x_g, f.accel_y_g, f.accel_z_g, f.temp_c, f.modbus_temp_c, f.modbus_volt_v,
                  d.active ? 1 : 0, d.muted ? 1 : 0);
    return std::string(buf);
}

std::string format_ipc_status_json(const gw::TelemetryFrame& f, const gw::AlarmDecision& d,
                                   const gw::GatewayConfig& cur_cfg, bool online, size_t db_pending,
                                   int led_ov, int beep_ov) {
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "{\"als\":%u,\"ps\":%u,\"ir\":%u,\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,"
                  "\"temp\":%.1f,\"m_temp\":%.1f,\"m_volt\":%.1f,\"als_thr\":%u,\"ps_thr\":%u,"
                  "\"alarm\":%d,\"muted\":%d,\"reason\":\"%s\",\"net\":%d,\"db\":%zu,"
                  "\"mask\":%u,\"led_ov\":%d,\"beep_ov\":%d}",
                  f.als, f.ps, f.ir, f.accel_x_g, f.accel_y_g, f.accel_z_g, f.temp_c,
                  f.modbus_temp_c, f.modbus_volt_v, cur_cfg.als_low_threshold,
                  cur_cfg.ps_high_threshold, d.active ? 1 : 0, d.muted ? 1 : 0, d.reason.c_str(),
                  online ? 1 : 0, db_pending, f.valid_mask, led_ov, beep_ov);
    return std::string(buf);
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string config_path;
    std::string cli_server;
    std::string cli_db;
    int cli_port = -1;
    int cli_wdt = -1;
    int duration_sec = 0;
    bool test_crash = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "--version" || arg == "-v") {
            std::cout << "imx6-edge-gw v" << GW_VERSION << "\n";
            return 0;
        }
        if (arg == "--mode") {
            std::cout << build_mode_name() << "\n";
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--watchdog") {
            cli_wdt = 1;
            continue;
        }
        if (arg == "--no-watchdog") {
            cli_wdt = 0;
            continue;
        }
        if (arg == "--test-crash") {
            test_crash = true;
            continue;
        }
        if (arg == "--config" && i + 1 < argc) {
            config_path = argv[++i];
            continue;
        }
        if (arg == "--server" && i + 1 < argc) {
            cli_server = argv[++i];
            continue;
        }
        if (arg == "--port" && i + 1 < argc) {
            cli_port = std::atoi(argv[++i]);
            continue;
        }
        if (arg == "--db" && i + 1 < argc) {
            cli_db = argv[++i];
            continue;
        }
        if (arg == "--duration" && i + 1 < argc) {
            duration_sec = std::atoi(argv[++i]);
            if (duration_sec < 0) {
                std::cerr << "Error: --duration must be >= 0\n";
                return 1;
            }
            continue;
        }
        std::cerr << "Error: unknown or incomplete argument '" << arg << "'\n";
        print_usage(argv[0]);
        return 1;
    }

    gw::GatewayConfig cfg;
    if (!config_path.empty()) {
        if (!gw::load_gateway_config(config_path, cfg)) {
            std::cerr << "[WARN] failed to load config '" << config_path << "', using defaults\n";
        }
    }
    if (!cli_server.empty()) {
        cfg.server_host = cli_server;
    }
    if (cli_port >= 0 && cli_port <= 65535) {
        cfg.server_port = static_cast<uint16_t>(cli_port);
    }
    if (!cli_db.empty()) {
        cfg.offline_db = cli_db;
    }
    if (cli_wdt >= 0) {
        cfg.watchdog_enabled = (cli_wdt != 0);
    }

    gw::install_crash_handlers(cfg.crash_log_file);
    if (test_crash) {
        std::cerr << "[TEST] triggering intentional SIGSEGV, crash log -> " << cfg.crash_log_file
                  << "\n";
        gw::trigger_intentional_segfault();
        return 0;
    }

    gw::Logger::instance().init(cfg.log_file, parse_log_level(cfg.log_level), true);

    GW_LOG_INFO("starting imx6-edge-gw v%s mode=%s arch=%s", GW_VERSION, build_mode_name(),
                arch_name());
    GW_LOG_INFO(
        "config: als_low=%u ps_high=%u plc_temp=%.1fC interval=%dms server=%s:%u modbus=%s wdt=%s",
        cfg.als_low_threshold, cfg.ps_high_threshold, cfg.modbus_temp_high_c,
        cfg.sample_interval_ms, cfg.server_host.c_str(), cfg.server_port, cfg.modbus_mode.c_str(),
        cfg.watchdog_enabled ? "ON" : "OFF");

    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::unique_ptr<gw::IHal> hal = gw::create_hal();
    if (!hal->init()) {
        GW_LOG_ERROR("HAL init failed (check drivers with load_drivers.sh)");
        gw::Logger::instance().shutdown();
        return 1;
    }

    gw::OfflineStore offline_store;
    if (!offline_store.open(cfg.offline_db, cfg.offline_max_rows)) {
        GW_LOG_ERROR("OfflineStore open(%s) failed", cfg.offline_db.c_str());
        hal->shutdown();
        gw::Logger::instance().shutdown();
        return 1;
    }
    GW_LOG_INFO("OfflineStore opened: %s (mode=%s, pending=%zu)", cfg.offline_db.c_str(),
                offline_store.journal_mode().c_str(), offline_store.count());

    gw::ModbusConfig mb_cfg;
    mb_cfg.mode = cfg.modbus_mode;
    mb_cfg.host = cfg.modbus_host;
    mb_cfg.port = cfg.modbus_port;
    mb_cfg.rtu_dev = cfg.modbus_rtu_dev;
    mb_cfg.rtu_baud = cfg.modbus_baud;
    mb_cfg.slave_id = cfg.modbus_slave_id;
    mb_cfg.poll_interval_ms = 1000;
    gw::ModbusCollector modbus_collector(mb_cfg);
    modbus_collector.start();

    gw::RingBuffer<gw::TelemetryFrame> ring_buf(256, true);
    gw::RuleEngine rule_engine(cfg);
    std::mutex alarm_io_mutex;

    std::mutex sync_mutex;
    std::unordered_map<uint16_t, int64_t> in_flight;
    std::vector<int64_t> acked_ids;
    uint64_t batch_sent_ms = 0;

    std::atomic<uint64_t> collector_hb(0);
    std::atomic<uint64_t> business_hb(0);

    std::atomic<int> remote_led_override(-1);
    std::atomic<int> remote_beep_override(-1);

    auto apply_alarm = [&](bool auto_led, bool auto_beep) {
        const int led_ov = remote_led_override.load();
        const int beep_ov = remote_beep_override.load();
        const bool final_led = (led_ov >= 0) ? (led_ov != 0) : auto_led;
        const bool final_beep = (beep_ov >= 0) ? (beep_ov != 0) : auto_beep;
        std::lock_guard<std::mutex> lock(alarm_io_mutex);
        hal->set_alarm(final_led, final_beep);
    };

    // 统一控制分发器：同时服务北向远程 TCP 指令与本地 LVGL 触摸屏 IPC 指令
    auto dispatch_control = [&](const std::string& payload) -> std::string {
        if (payload == "mute") {
            remote_beep_override.store(-1);
            gw::AlarmDecision d = rule_engine.mute_alarm();
            apply_alarm(d.led_on, d.beep_on);
            GW_LOG_INFO("CTRL MUTE -> %s (led=%d beep=%d)", d.reason.c_str(), d.led_on ? 1 : 0,
                        d.beep_on ? 1 : 0);
            return "OK";
        }
        const size_t eq = payload.find('=');
        if (eq == std::string::npos) {
            return "ERR:bad_format";
        }
        const std::string key = payload.substr(0, eq);
        const std::string val = payload.substr(eq + 1);
        if (key == "led") {
            if (val == "1") {
                remote_led_override.store(1);
            } else if (val == "0") {
                remote_led_override.store(0);
            } else if (val == "auto") {
                remote_led_override.store(-1);
            } else {
                return "ERR:bad_led_val";
            }
            apply_alarm(false, false);
            return "OK";
        }
        if (key == "beep") {
            if (val == "1") {
                remote_beep_override.store(1);
            } else if (val == "0") {
                remote_beep_override.store(0);
            } else if (val == "auto") {
                remote_beep_override.store(-1);
            } else {
                return "ERR:bad_beep_val";
            }
            apply_alarm(false, false);
            return "OK";
        }
        if (key == "als_low") {
            int v = std::atoi(val.c_str());
            if (v >= 0 && v <= 65535) {
                gw::GatewayConfig cur = rule_engine.config();
                cur.als_low_threshold = static_cast<uint16_t>(v);
                rule_engine.update_config(cur);
                GW_LOG_INFO("updated als_low_threshold=%u", cur.als_low_threshold);
                return "OK";
            }
            return "ERR:range";
        }
        if (key == "ps_high") {
            int v = std::atoi(val.c_str());
            if (v >= 0 && v <= 65535) {
                gw::GatewayConfig cur = rule_engine.config();
                cur.ps_high_threshold = static_cast<uint16_t>(v);
                rule_engine.update_config(cur);
                GW_LOG_INFO("updated ps_high_threshold=%u", cur.ps_high_threshold);
                return "OK";
            }
            return "ERR:range";
        }
        return "ERR:unknown_cmd";
    };

    // 本地 Unix Domain Socket IPC 服务端（供板载 LVGL 触摸屏 UI 进程解耦连接）
    gw::IpcServer ipc_server("/tmp/imx6-edge-gw.sock");
    ipc_server.set_command_callback(dispatch_control);
    ipc_server.start();

    std::unique_ptr<gw::EpollTcpClient> tcp_client;
    if (cfg.server_port > 0) {
        tcp_client.reset(new gw::EpollTcpClient(cfg.server_host, cfg.server_port));
        tcp_client->set_ack_callback([&](uint8_t orig_cmd, uint16_t seq) {
            if (orig_cmd == gw::kCmdTelemetry || orig_cmd == gw::kCmdAlarm) {
                std::lock_guard<std::mutex> lock(sync_mutex);
                auto it = in_flight.find(seq);
                if (it != in_flight.end()) {
                    acked_ids.push_back(it->second);
                    in_flight.erase(it);
                }
            }
            GW_LOG_DEBUG("RX ACK orig_cmd=0x%02x seq=%u", orig_cmd, seq);
        });
        tcp_client->set_remote_ctrl_callback([&](uint16_t seq, const std::string& payload) {
            const std::string reply = dispatch_control(payload);
            tcp_client->send_frame(static_cast<uint8_t>(gw::kCmdRemoteCtrl | gw::kProtoAckFlag),
                                   seq, reply);
        });
        tcp_client->start();
    }

    auto pump_offline_sync = [&]() {
        if (!tcp_client) {
            return;
        }

        std::vector<int64_t> to_delete;
        {
            std::lock_guard<std::mutex> lock(sync_mutex);
            to_delete.swap(acked_ids);
        }
        if (!to_delete.empty()) {
            offline_store.remove_batch(to_delete);
        }

        if (!tcp_client->is_connected()) {
            std::lock_guard<std::mutex> lock(sync_mutex);
            if (!in_flight.empty()) {
                in_flight.clear();
            }
            return;
        }

        {
            std::lock_guard<std::mutex> lock(sync_mutex);
            if (!in_flight.empty()) {
                if (steady_now_ms() - batch_sent_ms > 5000) {
                    GW_LOG_WARN("ACK timeout for %zu in-flight frames, retrying from SQLite",
                                in_flight.size());
                    in_flight.clear();
                } else {
                    return;
                }
            }
        }

        const size_t pending = offline_store.count();
        if (pending == 0) {
            return;
        }

        constexpr size_t kResumeBatchSize = 16;
        auto batch = offline_store.fetch_oldest(kResumeBatchSize);
        if (batch.empty()) {
            return;
        }

        if (batch.size() > 1) {
            GW_LOG_INFO("resuming %zu cached frames from SQLite (total_pending=%zu)", batch.size(),
                        pending);
        }

        const uint64_t now_ms = steady_now_ms();
        for (size_t i = 0; i < batch.size(); ++i) {
            const uint16_t seq = tcp_client->next_seq();
            {
                std::lock_guard<std::mutex> lock(sync_mutex);
                in_flight[seq] = batch[i].id;
                batch_sent_ms = now_ms;
            }
            if (!tcp_client->send_frame(batch[i].cmd, seq, batch[i].payload)) {
                std::lock_guard<std::mutex> lock(sync_mutex);
                in_flight.erase(seq);
                break;
            }
        }
    };

    std::thread collector_thread([&]() {
        GW_LOG_INFO("collector_thread started (%dms interval)", cfg.sample_interval_ms);
        gw::TelemetryFrame frame;
        while (g_running.load()) {
            const bool local_ok = hal->read_sensors(frame);
            const gw::ModbusSnapshot mb = modbus_collector.latest();
            if (mb.valid) {
                frame.modbus_temp_c = mb.temp_c;
                frame.modbus_volt_v = mb.volt_v;
                frame.valid_mask |= gw::TELEMETRY_VALID_MODBUS;
            } else {
                frame.modbus_temp_c = 0.0f;
                frame.modbus_volt_v = 0.0f;
            }
            if (local_ok || mb.valid) {
                ring_buf.push(frame);
            } else {
                GW_LOG_WARN("read_sensors returned no valid data");
            }
            collector_hb.fetch_add(1);
            int slept = 0;
            while (g_running.load() && slept < cfg.sample_interval_ms) {
                const int step =
                    (cfg.sample_interval_ms - slept > 20) ? 20 : (cfg.sample_interval_ms - slept);
                std::this_thread::sleep_for(std::chrono::milliseconds(step));
                slept += step;
            }
        }
        GW_LOG_INFO("collector_thread exited");
    });

    std::thread event_thread([&]() {
        GW_LOG_INFO("event_thread started (waiting for KEY0 mute)");
        while (g_running.load()) {
            bool pressed = false;
            int ret = hal->wait_key_event(200, pressed);
            if (ret > 0 && pressed) {
                remote_beep_override.store(-1);
                gw::AlarmDecision d = rule_engine.mute_alarm();
                apply_alarm(d.led_on, d.beep_on);
                GW_LOG_INFO("KEY0 PRESSED -> %s (led=%d beep=%d)", d.reason.c_str(),
                            d.led_on ? 1 : 0, d.beep_on ? 1 : 0);
            }
        }
        GW_LOG_INFO("event_thread exited");
    });

    std::thread business_thread([&]() {
        GW_LOG_INFO("business_thread started");
        gw::TelemetryFrame frame;
        uint64_t processed = 0;
        uint64_t report_id = 0;
        while (true) {
            if (!ring_buf.pop(frame, 200)) {
                pump_offline_sync();
                business_hb.fetch_add(1);
                if (ring_buf.is_stopped()) {
                    break;
                }
                continue;
            }
            ++processed;
            business_hb.fetch_add(1);
            gw::AlarmDecision d = rule_engine.evaluate(frame);
            apply_alarm(d.led_on, d.beep_on);

            if (d.active && d.state_changed) {
                GW_LOG_WARN("ALARM TRIGGERED: %s | ALS=%u PS=%u PLC=(%.1fC,%.1fV)",
                            d.reason.c_str(), frame.als, frame.ps, frame.modbus_temp_c,
                            frame.modbus_volt_v);
                if (tcp_client) {
                    offline_store.push(gw::kCmdAlarm, frame.timestamp_ms, d.reason);
                }
            } else if (!d.active && d.state_changed) {
                GW_LOG_INFO("ALARM CLEARED: sensors back to normal (ALS=%u PS=%u PLC=%.1fC)",
                            frame.als, frame.ps, frame.modbus_temp_c);
            }

            const bool online = tcp_client && tcp_client->is_connected();

            // 有本地 UI 客户端连接时，以 5Hz 推送实时状态快照（无 UI 连接时 0 开销）
            if (ipc_server.client_count() > 0) {
                ipc_server.broadcast(format_ipc_status_json(
                    frame, d, rule_engine.config(), online, offline_store.count(),
                    remote_led_override.load(), remote_beep_override.load()));
            }

            if (processed % 5 == 0) {
                if (tcp_client) {
                    ++report_id;
                    offline_store.push(gw::kCmdTelemetry, frame.timestamp_ms,
                                       format_telemetry_json(report_id, frame, d));
                }
                pump_offline_sync();

                GW_LOG_INFO(
                    "telemetry rid=%llu mask=0x%x ALS=%u PS=%u T=%.1fC PLC=(%.1fC,%.1fV) "
                    "alarm=%d net=%s db=%zu",
                    static_cast<unsigned long long>(report_id), frame.valid_mask, frame.als,
                    frame.ps, frame.temp_c, frame.modbus_temp_c, frame.modbus_volt_v,
                    d.active ? 1 : 0, online ? "ONLINE" : "OFFLINE", offline_store.count());
            } else {
                pump_offline_sync();
            }
        }
        GW_LOG_INFO("business_thread exited (processed=%llu)",
                    static_cast<unsigned long long>(processed));
    });

    std::unique_ptr<gw::WatchdogGuard> watchdog;
    if (cfg.watchdog_enabled) {
        const bool hw_wdt = (GW_ENABLE_MOCK == 0);
        watchdog.reset(new gw::WatchdogGuard("/dev/watchdog", cfg.watchdog_timeout_sec, hw_wdt,
                                             &collector_hb, &business_hb));
        watchdog->start(3000);
    }

    const auto start_tp = std::chrono::steady_clock::now();
    while (g_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (duration_sec > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::now() - start_tp)
                               .count();
            if (elapsed >= duration_sec) {
                GW_LOG_INFO("duration %ds reached, stopping gracefully", duration_sec);
                g_running.store(false);
            }
        }
    }

    GW_LOG_INFO("shutdown signal received, joining worker threads...");
    if (watchdog) {
        watchdog->stop();
    }
    ring_buf.stop();
    modbus_collector.stop();
    collector_thread.join();
    event_thread.join();
    business_thread.join();
    ipc_server.stop();
    if (tcp_client) {
        tcp_client->stop();
    }

    if (!acked_ids.empty()) {
        offline_store.remove_batch(acked_ids);
        acked_ids.clear();
    }
    GW_LOG_INFO("OfflineStore closing (remaining_pending=%zu, evicted=%llu)", offline_store.count(),
                static_cast<unsigned long long>(offline_store.evicted_count()));
    offline_store.checkpoint();
    offline_store.close();

    hal->shutdown();
    GW_LOG_INFO("imx6-edge-gw exited cleanly");
    gw::Logger::instance().shutdown();
    return 0;
}