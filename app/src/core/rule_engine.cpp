#include "rule_engine.h"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace gw {
namespace {

std::string trim(const std::string& s) {
    const size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "";
    }
    const size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

}  // namespace

bool load_gateway_config(const std::string& path, GatewayConfig& cfg) {
    std::ifstream ifs(path.c_str());
    if (!ifs.is_open()) {
        return false;
    }

    std::string line;
    while (std::getline(ifs, line)) {
        const size_t hash_pos = line.find('#');
        if (hash_pos != std::string::npos) {
            line = line.substr(0, hash_pos);
        }
        line = trim(line);
        if (line.empty()) {
            continue;
        }

        const size_t eq_pos = line.find('=');
        if (eq_pos == std::string::npos) {
            continue;
        }

        const std::string key = trim(line.substr(0, eq_pos));
        const std::string val = trim(line.substr(eq_pos + 1));

        if (key == "als_low_threshold") {
            int v = std::atoi(val.c_str());
            if (v >= 0 && v <= 65535) {
                cfg.als_low_threshold = static_cast<uint16_t>(v);
            }
        } else if (key == "ps_high_threshold") {
            int v = std::atoi(val.c_str());
            if (v >= 0 && v <= 65535) {
                cfg.ps_high_threshold = static_cast<uint16_t>(v);
            }
        } else if (key == "accel_delta_threshold_g") {
            float v = static_cast<float>(std::atof(val.c_str()));
            if (v > 0.05f && v < 16.0f) {
                cfg.accel_delta_threshold_g = v;
            }
        } else if (key == "modbus_temp_high_c") {
            float v = static_cast<float>(std::atof(val.c_str()));
            if (v > -40.0f && v < 300.0f) {
                cfg.modbus_temp_high_c = v;
            }
        } else if (key == "sample_interval_ms") {
            int v = std::atoi(val.c_str());
            if (v >= 20 && v <= 10000) {
                cfg.sample_interval_ms = v;
            }
        } else if (key == "log_file") {
            cfg.log_file = val;
        } else if (key == "log_level") {
            cfg.log_level = val;
        } else if (key == "server_host") {
            cfg.server_host = val;
        } else if (key == "server_port") {
            int v = std::atoi(val.c_str());
            if (v >= 0 && v <= 65535) {
                cfg.server_port = static_cast<uint16_t>(v);
            }
        } else if (key == "offline_db") {
            if (!val.empty()) {
                cfg.offline_db = val;
            }
        } else if (key == "offline_max_rows") {
            long v = std::atol(val.c_str());
            if (v > 0) {
                cfg.offline_max_rows = static_cast<size_t>(v);
            }
        } else if (key == "modbus_mode") {
            cfg.modbus_mode = val;
        } else if (key == "modbus_host") {
            cfg.modbus_host = val;
        } else if (key == "modbus_port") {
            int v = std::atoi(val.c_str());
            if (v > 0 && v <= 65535) {
                cfg.modbus_port = v;
            }
        } else if (key == "modbus_rtu_dev") {
            cfg.modbus_rtu_dev = val;
        } else if (key == "modbus_baud") {
            int v = std::atoi(val.c_str());
            if (v > 0) {
                cfg.modbus_baud = v;
            }
        } else if (key == "modbus_slave_id") {
            int v = std::atoi(val.c_str());
            if (v >= 1 && v <= 247) {
                cfg.modbus_slave_id = v;
            }
        } else if (key == "watchdog_enabled") {
            cfg.watchdog_enabled = (val == "1" || val == "true" || val == "yes" || val == "on");
        } else if (key == "watchdog_timeout_sec") {
            int v = std::atoi(val.c_str());
            if (v >= 5 && v <= 120) {
                cfg.watchdog_timeout_sec = v;
            }
        } else if (key == "crash_log_file") {
            if (!val.empty()) {
                cfg.crash_log_file = val;
            }
        }
    }
    return true;
}

RuleEngine::RuleEngine(const GatewayConfig& cfg) : cfg_(cfg), alarm_active_(false), muted_(false) {}

AlarmDecision RuleEngine::evaluate(const TelemetryFrame& frame) {
    std::lock_guard<std::mutex> lock(mutex_);

    bool triggered = false;
    std::ostringstream oss;

    if (frame.valid_mask & TELEMETRY_VALID_AP3216C) {
        if (frame.als < cfg_.als_low_threshold) {
            triggered = true;
            oss << "ALS_LOW(" << frame.als << "<" << cfg_.als_low_threshold << ") ";
        }
        if (frame.ps > cfg_.ps_high_threshold) {
            triggered = true;
            oss << "PS_NEAR(" << frame.ps << ">" << cfg_.ps_high_threshold << ") ";
        }
    }

    if (frame.valid_mask & TELEMETRY_VALID_ICM20608) {
        const float norm_g =
            std::sqrt(frame.accel_x_g * frame.accel_x_g + frame.accel_y_g * frame.accel_y_g +
                      frame.accel_z_g * frame.accel_z_g);
        const float delta_g = std::fabs(norm_g - 1.0f);
        if (delta_g > cfg_.accel_delta_threshold_g) {
            triggered = true;
            oss << "VIBRATION(delta=" << delta_g << "g) ";
        }
    }

    if (frame.valid_mask & TELEMETRY_VALID_MODBUS) {
        if (frame.modbus_temp_c > cfg_.modbus_temp_high_c) {
            triggered = true;
            oss << "PLC_OVERTEMP(" << frame.modbus_temp_c << ">" << cfg_.modbus_temp_high_c
                << "C) ";
        }
    }

    const bool prev_active = alarm_active_;
    alarm_active_ = triggered;
    if (!alarm_active_) {
        muted_ = false;
    }

    AlarmDecision d;
    d.active = alarm_active_;
    d.muted = muted_;
    d.led_on = alarm_active_;
    d.beep_on = alarm_active_ && !muted_;
    d.state_changed = (alarm_active_ != prev_active);
    d.reason = trim(oss.str());
    return d;
}

AlarmDecision RuleEngine::mute_alarm() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (alarm_active_) {
        muted_ = true;
    }

    AlarmDecision d;
    d.active = alarm_active_;
    d.muted = muted_;
    d.led_on = alarm_active_;
    d.beep_on = false;
    d.state_changed = alarm_active_;
    d.reason = alarm_active_ ? "MUTED_BY_KEY0" : "NO_ACTIVE_ALARM";
    return d;
}

void RuleEngine::update_config(const GatewayConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_ = cfg;
}

GatewayConfig RuleEngine::config() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_;
}

}  // namespace gw