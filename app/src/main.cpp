#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#include "hal.h"
#include "logger.h"
#include "ring_buffer.h"
#include "rule_engine.h"
#include "tcp_client.h"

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

void print_usage(const char* prog_name) {
    std::cerr << "Usage: " << prog_name << " [--version|-v] [--mode] [--config <path>]"
              << " [--server <ip>] [--port <num>] [--duration <sec>] [--help|-h]\n";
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

std::string format_telemetry_json(const gw::TelemetryFrame& f, const gw::AlarmDecision& d) {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "{\"seq\":%u,\"ts\":%llu,\"mask\":%u,\"als\":%u,\"ps\":%u,\"ir\":%u,"
                  "\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,\"temp\":%.1f,\"alarm\":%d,\"muted\":%d}",
                  f.seq, static_cast<unsigned long long>(f.timestamp_ms), f.valid_mask, f.als, f.ps,
                  f.ir, f.accel_x_g, f.accel_y_g, f.accel_z_g, f.temp_c, d.active ? 1 : 0,
                  d.muted ? 1 : 0);
    return std::string(buf);
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string config_path;
    std::string cli_server;
    int cli_port = -1;
    int duration_sec = 0;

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

    gw::Logger::instance().init(cfg.log_file, parse_log_level(cfg.log_level), true);

    GW_LOG_INFO("starting imx6-edge-gw v%s mode=%s arch=%s", GW_VERSION, build_mode_name(),
                arch_name());
    GW_LOG_INFO("thresholds: als_low=%u ps_high=%u accel_delta=%.2fg interval=%dms server=%s:%u",
                cfg.als_low_threshold, cfg.ps_high_threshold, cfg.accel_delta_threshold_g,
                cfg.sample_interval_ms, cfg.server_host.c_str(), cfg.server_port);

    // 关键：忽略 SIGPIPE，防止服务端突然断开时写 Socket 杀掉整个网关进程
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    std::unique_ptr<gw::IHal> hal = gw::create_hal();
    if (!hal->init()) {
        GW_LOG_ERROR("HAL init failed (check drivers with load_drivers.sh)");
        gw::Logger::instance().shutdown();
        return 1;
    }

    gw::RingBuffer<gw::TelemetryFrame> ring_buf(256, true);
    gw::RuleEngine rule_engine(cfg);
    std::mutex alarm_io_mutex;

    // 远程手动覆盖模式（-1=自动规则控制, 0=强制关, 1=强制开）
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

    // 线程 4：epoll 非阻塞 TCP 网络引擎
    std::unique_ptr<gw::EpollTcpClient> tcp_client;
    if (cfg.server_port > 0) {
        tcp_client.reset(new gw::EpollTcpClient(cfg.server_host, cfg.server_port));
        tcp_client->set_ack_callback([](uint8_t orig_cmd, uint16_t seq) {
            GW_LOG_DEBUG("RX ACK orig_cmd=0x%02x seq=%u", orig_cmd, seq);
        });
        tcp_client->set_remote_ctrl_callback([&](uint16_t seq, const std::string& payload) {
            std::string reply = "OK";
            const size_t eq = payload.find('=');
            if (eq == std::string::npos) {
                reply = "ERR:bad_format";
            } else {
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
                        reply = "ERR:bad_led_val";
                    }
                    apply_alarm(false, false);
                } else if (key == "beep") {
                    if (val == "1") {
                        remote_beep_override.store(1);
                    } else if (val == "0") {
                        remote_beep_override.store(0);
                    } else if (val == "auto") {
                        remote_beep_override.store(-1);
                    } else {
                        reply = "ERR:bad_beep_val";
                    }
                    apply_alarm(false, false);
                } else if (key == "als_low") {
                    int v = std::atoi(val.c_str());
                    if (v >= 0 && v <= 65535) {
                        gw::GatewayConfig cur = rule_engine.config();
                        cur.als_low_threshold = static_cast<uint16_t>(v);
                        rule_engine.update_config(cur);
                        GW_LOG_INFO("remote updated als_low_threshold=%u", cur.als_low_threshold);
                    } else {
                        reply = "ERR:range";
                    }
                } else if (key == "ps_high") {
                    int v = std::atoi(val.c_str());
                    if (v >= 0 && v <= 65535) {
                        gw::GatewayConfig cur = rule_engine.config();
                        cur.ps_high_threshold = static_cast<uint16_t>(v);
                        rule_engine.update_config(cur);
                        GW_LOG_INFO("remote updated ps_high_threshold=%u", cur.ps_high_threshold);
                    } else {
                        reply = "ERR:range";
                    }
                } else {
                    reply = "ERR:unknown_cmd";
                }
            }
            tcp_client->send_frame(static_cast<uint8_t>(gw::kCmdRemoteCtrl | gw::kProtoAckFlag),
                                   seq, reply);
        });
        tcp_client->start();
    }

    // 线程 1：采集生产者
    std::thread collector_thread([&]() {
        GW_LOG_INFO("collector_thread started (%dms interval)", cfg.sample_interval_ms);
        gw::TelemetryFrame frame;
        while (g_running.load()) {
            if (hal->read_sensors(frame)) {
                ring_buf.push(frame);
            } else {
                GW_LOG_WARN("read_sensors returned no valid data");
            }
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

    // 线程 2：KEY0 中断监听
    std::thread event_thread([&]() {
        GW_LOG_INFO("event_thread started (waiting for KEY0 mute)");
        while (g_running.load()) {
            bool pressed = false;
            int ret = hal->wait_key_event(200, pressed);
            if (ret > 0 && pressed) {
                remote_beep_override.store(-1);  // 按键消音优先级最高
                gw::AlarmDecision d = rule_engine.mute_alarm();
                apply_alarm(d.led_on, d.beep_on);
                GW_LOG_INFO("KEY0 PRESSED -> %s (led=%d beep=%d)", d.reason.c_str(),
                            d.led_on ? 1 : 0, d.beep_on ? 1 : 0);
            }
        }
        GW_LOG_INFO("event_thread exited");
    });

    // 线程 3：规则告警与北向网络上报调度
    std::thread business_thread([&]() {
        GW_LOG_INFO("business_thread started");
        gw::TelemetryFrame frame;
        uint64_t processed = 0;
        while (true) {
            if (!ring_buf.pop(frame, 200)) {
                if (ring_buf.is_stopped()) {
                    break;
                }
                continue;
            }
            ++processed;
            gw::AlarmDecision d = rule_engine.evaluate(frame);
            apply_alarm(d.led_on, d.beep_on);

            if (d.active && d.state_changed) {
                GW_LOG_WARN("ALARM TRIGGERED: %s | ALS=%u PS=%u Acc=(%.2f,%.2f,%.2f)g",
                            d.reason.c_str(), frame.als, frame.ps, frame.accel_x_g, frame.accel_y_g,
                            frame.accel_z_g);
                if (tcp_client) {
                    tcp_client->send_frame(gw::kCmdAlarm, tcp_client->next_seq(), d.reason);
                }
            } else if (!d.active && d.state_changed) {
                GW_LOG_INFO("ALARM CLEARED: sensors back to normal (ALS=%u PS=%u)", frame.als,
                            frame.ps);
            }

            // 每 5 帧（1 秒）上报一次遥测二进制帧并打印本地摘要
            if (processed % 5 == 0) {
                const bool online = tcp_client && tcp_client->is_connected();
                if (online) {
                    tcp_client->send_frame(gw::kCmdTelemetry, tcp_client->next_seq(),
                                           format_telemetry_json(frame, d));
                }
                GW_LOG_INFO(
                    "telemetry #%u ALS=%u PS=%u Acc=(%.2f,%.2f,%.2f)g T=%.1fC "
                    "alarm=%d(muted=%d) net=%s rb=%zu",
                    frame.seq, frame.als, frame.ps, frame.accel_x_g, frame.accel_y_g,
                    frame.accel_z_g, frame.temp_c, d.active ? 1 : 0, d.muted ? 1 : 0,
                    online ? "ONLINE" : "OFFLINE", ring_buf.size());
            }
        }
        GW_LOG_INFO("business_thread exited (processed=%llu)",
                    static_cast<unsigned long long>(processed));
    });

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
    ring_buf.stop();
    collector_thread.join();
    event_thread.join();
    business_thread.join();
    if (tcp_client) {
        tcp_client->stop();
    }

    hal->shutdown();
    GW_LOG_INFO("imx6-edge-gw exited cleanly");
    gw::Logger::instance().shutdown();
    return 0;
}