#ifndef IMX6_EDGE_GW_RULE_ENGINE_H_
#define IMX6_EDGE_GW_RULE_ENGINE_H_

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

#include "telemetry.h"

namespace gw {

struct GatewayConfig {
    uint16_t als_low_threshold;  // 光照低于该值触发告警（默认 80）
    uint16_t ps_high_threshold;  // 接近高于该值触发告警（默认 200）
    float accel_delta_threshold_g;  // |合加速度 - 1.0g| 超过该值触发震动告警（默认 0.50g）
    float modbus_temp_high_c;  // Modbus PLC 温度高于该值触发高温告警（默认 60.0C）
    int sample_interval_ms;    // 采样周期（默认 200ms = 5Hz）
    std::string log_file;
    std::string log_level;
    std::string server_host;  // 北向 TCP 服务端 IP（默认 192.168.5.12）
    uint16_t server_port;     // 北向 TCP 端口（默认 9000，设为 0 禁用网络）
    std::string offline_db;   // SQLite3 WAL 离线缓存数据库路径
    size_t offline_max_rows;  // 离线缓存最大条数上限（默认 50000）

    // 南向 Modbus 工业总线配置（支持 off / tcp / rtu）
    std::string modbus_mode;
    std::string modbus_host;
    int modbus_port;
    std::string modbus_rtu_dev;
    int modbus_baud;
    int modbus_slave_id;

    // 可靠性：硬件看门狗与崩溃堆栈日志
    bool watchdog_enabled;
    int watchdog_timeout_sec;
    std::string crash_log_file;

    GatewayConfig()
        : als_low_threshold(80),
          ps_high_threshold(200),
          accel_delta_threshold_g(0.50f),
          modbus_temp_high_c(60.0f),
          sample_interval_ms(200),
          log_file("/tmp/imx6-edge-gw.log"),
          log_level("INFO"),
          server_host("192.168.5.12"),
          server_port(9000),
          offline_db("/tmp/imx6-edge-gw-cache.db"),
          offline_max_rows(50000),
          modbus_mode("off"),
          modbus_host("192.168.5.12"),
          modbus_port(1502),
          modbus_rtu_dev("/dev/ttymxc2"),
          modbus_baud(9600),
          modbus_slave_id(1),
          watchdog_enabled(false),
          watchdog_timeout_sec(15),
          crash_log_file("/tmp/imx6-edge-gw-crash.log") {}
};

bool load_gateway_config(const std::string& path, GatewayConfig& cfg);

struct AlarmDecision {
    bool active;
    bool muted;
    bool led_on;
    bool beep_on;
    bool state_changed;
    std::string reason;
};

class RuleEngine {
public:
    explicit RuleEngine(const GatewayConfig& cfg);

    AlarmDecision evaluate(const TelemetryFrame& frame);
    AlarmDecision mute_alarm();

    void update_config(const GatewayConfig& cfg);
    GatewayConfig config() const;

private:
    mutable std::mutex mutex_;
    GatewayConfig cfg_;
    bool alarm_active_;
    bool muted_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_RULE_ENGINE_H_