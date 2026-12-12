#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#include "hal.h"
#include "logger.h"
#include "ring_buffer.h"
#include "rule_engine.h"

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
    std::cerr << "Usage: " << prog_name
              << " [--version|-v] [--mode] [--config <path>] [--duration <sec>] [--help|-h]\n";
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

}  // namespace

int main(int argc, char* argv[]) {
    std::string config_path;
    int duration_sec = 0;  // 0 表示 7x24 持续运行直到 Ctrl+C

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

    gw::Logger::instance().init(cfg.log_file, parse_log_level(cfg.log_level), true);

    GW_LOG_INFO("starting imx6-edge-gw v%s mode=%s arch=%s", GW_VERSION, build_mode_name(),
                arch_name());
    GW_LOG_INFO("thresholds: als_low=%u ps_high=%u accel_delta=%.2fg interval=%dms log=%s",
                cfg.als_low_threshold, cfg.ps_high_threshold, cfg.accel_delta_threshold_g,
                cfg.sample_interval_ms, cfg.log_file.c_str());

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

    auto apply_alarm = [&](bool led_on, bool beep_on) {
        std::lock_guard<std::mutex> lock(alarm_io_mutex);
        hal->set_alarm(led_on, beep_on);
    };

    // 线程 1：南向传感器采集生产者
    std::thread collector_thread([&]() {
        GW_LOG_INFO("collector_thread started (%dms interval)", cfg.sample_interval_ms);
        gw::TelemetryFrame frame;
        while (g_running.load()) {
            if (hal->read_sensors(frame)) {
                ring_buf.push(frame);
            } else {
                GW_LOG_WARN("read_sensors returned no valid data");
            }
            // 分小步休眠，确保收到 SIGINT 后 <= 20ms 立即响应退出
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

    // 线程 2：KEY0 按键中断事件监听（poll 阻塞休眠，空闲 CPU ~ 0%）
    std::thread event_thread([&]() {
        GW_LOG_INFO("event_thread started (waiting for KEY0 mute)");
        while (g_running.load()) {
            bool pressed = false;
            int ret = hal->wait_key_event(200, pressed);
            if (ret > 0 && pressed) {
                gw::AlarmDecision d = rule_engine.mute_alarm();
                apply_alarm(d.led_on, d.beep_on);
                GW_LOG_INFO("KEY0 PRESSED -> %s (led=%d beep=%d)", d.reason.c_str(),
                            d.led_on ? 1 : 0, d.beep_on ? 1 : 0);
            }
        }
        GW_LOG_INFO("event_thread exited");
    });

    // 线程 3：规则告警与业务调度消费者
    std::thread business_thread([&]() {
        GW_LOG_INFO("business_thread started");
        gw::TelemetryFrame frame;
        uint64_t processed = 0;
        while (true) {
            if (!ring_buf.pop(frame, 200)) {
                if (ring_buf.is_stopped()) {
                    break;  // 只有收到 stop() 且队列排空才真正退出
                }
                continue;  // 仅仅是 200ms 超时未等到下一帧，继续等待
            }
            ++processed;
            gw::AlarmDecision d = rule_engine.evaluate(frame);
            apply_alarm(d.led_on, d.beep_on);

            if (d.active && d.state_changed) {
                GW_LOG_WARN("ALARM TRIGGERED: %s | ALS=%u PS=%u Acc=(%.2f,%.2f,%.2f)g",
                            d.reason.c_str(), frame.als, frame.ps, frame.accel_x_g, frame.accel_y_g,
                            frame.accel_z_g);
            } else if (!d.active && d.state_changed) {
                GW_LOG_INFO("ALARM CLEARED: sensors back to normal (ALS=%u PS=%u)", frame.als,
                            frame.ps);
            }

            // 每 5 帧（1 秒）输出一条精简遥测心跳日志
            if (processed % 5 == 0) {
                GW_LOG_INFO(
                    "telemetry #%u mask=0x%x ALS=%u PS=%u Acc=(%.2f,%.2f,%.2f)g "
                    "T=%.1fC alarm=%d(muted=%d) rb=%zu drop=%llu",
                    frame.seq, frame.valid_mask, frame.als, frame.ps, frame.accel_x_g,
                    frame.accel_y_g, frame.accel_z_g, frame.temp_c, d.active ? 1 : 0,
                    d.muted ? 1 : 0, ring_buf.size(),
                    static_cast<unsigned long long>(ring_buf.dropped_count()));
            }
        }
        GW_LOG_INFO("business_thread exited (processed=%llu)",
                    static_cast<unsigned long long>(processed));
    });

    // 主线程等待退出信号或 --duration 到时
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

    hal->shutdown();
    GW_LOG_INFO("imx6-edge-gw exited cleanly");
    gw::Logger::instance().shutdown();
    return 0;
}