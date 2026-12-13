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
    int sample_interval_ms;  // 采样周期（默认 200ms = 5Hz）
    std::string log_file;
    std::string log_level;
    std::string server_host;  // 北向 TCP 服务端 IP（默认 192.168.5.12）
    uint16_t server_port;     // 北向 TCP 端口（默认 9000，设为 0 禁用网络）
    std::string offline_db;   // SQLite3 WAL 离线缓存数据库路径
    size_t offline_max_rows;  // 离线缓存最大条数上限（默认 50000）

    GatewayConfig()
        : als_low_threshold(80),
          ps_high_threshold(200),
          accel_delta_threshold_g(0.50f),
          sample_interval_ms(200),
          log_file("/tmp/imx6-edge-gw.log"),
          log_level("INFO"),
          server_host("192.168.5.12"),
          server_port(9000),
          offline_db("/tmp/imx6-edge-gw-cache.db"),
          offline_max_rows(50000) {}
};

// 从轻量 key=value 配置文件加载参数（允许 # 注释与空行）
bool load_gateway_config(const std::string& path, GatewayConfig& cfg);

struct AlarmDecision {
    bool active;         // 当前是否存在越限
    bool muted;          // 是否已被按键消音
    bool led_on;         // 目标 LED 状态
    bool beep_on;        // 目标蜂鸣器状态
    bool state_changed;  // 与上一帧相比告警状态是否发生切换
    std::string reason;  // 触发原因描述
};

class RuleEngine {
public:
    explicit RuleEngine(const GatewayConfig& cfg);

    // 评估一帧遥测数据并返回声光目标状态
    AlarmDecision evaluate(const TelemetryFrame& frame);

    // 按键消音：若当前处于告警态则立即静默蜂鸣器（LED 保持亮起提示仍越限）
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