#ifndef IMX6_EDGE_GW_TELEMETRY_H_
#define IMX6_EDGE_GW_TELEMETRY_H_

#include <cstdint>
#include <ctime>

namespace gw {

// 传感器数据有效位掩码（允许单路传感器异常时其余数据继续上报）
enum TelemetryValidMask : uint32_t {
    TELEMETRY_VALID_NONE = 0u,
    TELEMETRY_VALID_AP3216C = 1u << 0,
    TELEMETRY_VALID_ICM20608 = 1u << 1,
    TELEMETRY_VALID_MODBUS = 1u << 2,
};

struct TelemetryFrame {
    uint64_t timestamp_ms;
    uint32_t seq;
    uint32_t valid_mask;

    // AP3216C (I2C)
    uint16_t ir;
    uint16_t als;
    uint16_t ps;

    // ICM-20608 (SPI, 已换算为工程单位)
    float accel_x_g;
    float accel_y_g;
    float accel_z_g;
    float gyro_x_dps;
    float gyro_y_dps;
    float gyro_z_dps;
    float temp_c;

    // 预留给 v0.4 Modbus RTU 南向采集
    float modbus_temp_c;
    float modbus_volt_v;
};

inline uint64_t now_epoch_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL +
           static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

}  // namespace gw

#endif  // IMX6_EDGE_GW_TELEMETRY_H_