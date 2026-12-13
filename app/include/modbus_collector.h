#ifndef IMX6_EDGE_GW_MODBUS_COLLECTOR_H_
#define IMX6_EDGE_GW_MODBUS_COLLECTOR_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace gw {

struct ModbusConfig {
    std::string mode;      // "off" | "tcp" | "rtu"
    std::string host;      // TCP 从站 IP（默认 192.168.5.12）
    int port;              // TCP 从站端口（默认 1502）
    std::string rtu_dev;   // RTU 串口设备（默认 /dev/ttymxc2）
    int rtu_baud;          // RTU 波特率（默认 9600）
    int slave_id;          // Modbus 从站地址（默认 1）
    int poll_interval_ms;  // 轮询周期（默认 1000ms）

    ModbusConfig()
        : mode("off"),
          host("192.168.5.12"),
          port(1502),
          rtu_dev("/dev/ttymxc2"),
          rtu_baud(9600),
          slave_id(1),
          poll_interval_ms(1000) {}
};

struct ModbusSnapshot {
    bool valid;
    float temp_c;
    float volt_v;
    uint64_t ok_count;
    uint64_t err_count;

    ModbusSnapshot() : valid(false), temp_c(0.0f), volt_v(0.0f), ok_count(0), err_count(0) {}
};

// 独立线程南向 Modbus 采集器（500ms 应答超时 + 断线退避重连，绝不阻塞本地 I2C/SPI）
class ModbusCollector {
public:
    explicit ModbusCollector(const ModbusConfig& cfg);
    ~ModbusCollector();

    ModbusCollector(const ModbusCollector&) = delete;
    ModbusCollector& operator=(const ModbusCollector&) = delete;

    bool start();
    void stop();

    // 线程安全获取最新快照（超过 5 秒未更新自动标记 valid=false）
    ModbusSnapshot latest() const;

private:
    void run_loop();
    void sleep_interruptible(int total_ms);
    static uint64_t steady_now_ms();

    ModbusConfig cfg_;
    std::atomic<bool> running_;
    std::thread worker_;

    mutable std::mutex mutex_;
    ModbusSnapshot snap_;
    uint64_t last_ok_ms_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_MODBUS_COLLECTOR_H_