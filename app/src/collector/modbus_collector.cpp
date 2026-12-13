#include "modbus_collector.h"

#include <modbus/modbus.h>

#include <cerrno>
#include <chrono>

#include "logger.h"

namespace gw {

namespace {

constexpr uint64_t kStaleTimeoutMs = 5000;
constexpr int kReconnectDelayMs = 3000;

}  // namespace

ModbusCollector::ModbusCollector(const ModbusConfig& cfg)
    : cfg_(cfg), running_(false), last_ok_ms_(0) {}

ModbusCollector::~ModbusCollector() {
    stop();
}

uint64_t ModbusCollector::steady_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void ModbusCollector::sleep_interruptible(int total_ms) {
    int slept = 0;
    while (running_.load() && slept < total_ms) {
        const int step = (total_ms - slept > 50) ? 50 : (total_ms - slept);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        slept += step;
    }
}

bool ModbusCollector::start() {
    if (cfg_.mode == "off" || cfg_.mode.empty()) {
        GW_LOG_INFO("ModbusCollector disabled (modbus_mode=off)");
        return true;
    }
    if (cfg_.mode != "tcp" && cfg_.mode != "rtu") {
        GW_LOG_WARN("unknown modbus_mode='%s', collector disabled", cfg_.mode.c_str());
        return false;
    }
    if (running_.load()) {
        return true;
    }
    running_.store(true);
    worker_ = std::thread(&ModbusCollector::run_loop, this);
    return true;
}

void ModbusCollector::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

ModbusSnapshot ModbusCollector::latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    ModbusSnapshot out = snap_;
    if (out.valid && (steady_now_ms() - last_ok_ms_ > kStaleTimeoutMs)) {
        out.valid = false;
    }
    return out;
}

void ModbusCollector::run_loop() {
    GW_LOG_INFO("modbus_thread started (mode=%s slave=%d poll=%dms)", cfg_.mode.c_str(),
                cfg_.slave_id, cfg_.poll_interval_ms);

    modbus_t* ctx = nullptr;
    bool connected = false;

    while (running_.load()) {
        if (!connected) {
            if (ctx) {
                modbus_close(ctx);
                modbus_free(ctx);
                ctx = nullptr;
            }

            if (cfg_.mode == "tcp") {
                ctx = modbus_new_tcp(cfg_.host.c_str(), cfg_.port);
            } else {
                ctx = modbus_new_rtu(cfg_.rtu_dev.c_str(), cfg_.rtu_baud, 'N', 8, 1);
            }

            if (!ctx) {
                GW_LOG_ERROR("modbus_new_%s failed: %s", cfg_.mode.c_str(), modbus_strerror(errno));
                sleep_interruptible(kReconnectDelayMs);
                continue;
            }

            modbus_set_slave(ctx, cfg_.slave_id);
            modbus_set_response_timeout(ctx, 0, 500000);  // 500ms 应答超时防挂死

            if (modbus_connect(ctx) == -1) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    ++snap_.err_count;
                }
                GW_LOG_WARN("Modbus(%s) connect failed: %s, retry in %dms", cfg_.mode.c_str(),
                            modbus_strerror(errno), kReconnectDelayMs);
                modbus_free(ctx);
                ctx = nullptr;
                sleep_interruptible(kReconnectDelayMs);
                continue;
            }

            connected = true;
            if (cfg_.mode == "tcp") {
                GW_LOG_INFO("Modbus TCP connected to %s:%d (slave=%d)", cfg_.host.c_str(),
                            cfg_.port, cfg_.slave_id);
            } else {
                GW_LOG_INFO("Modbus RTU opened %s (%d 8N1, slave=%d)", cfg_.rtu_dev.c_str(),
                            cfg_.rtu_baud, cfg_.slave_id);
            }
        }

        // 功能码 0x03：读取保持寄存器 0..1（Reg0=温度*10, Reg1=电压*10）
        uint16_t regs[2] = {0, 0};
        const int rc = modbus_read_registers(ctx, 0, 2, regs);
        if (rc == 2) {
            const float temp_c = static_cast<int16_t>(regs[0]) / 10.0f;
            const float volt_v = static_cast<float>(regs[1]) / 10.0f;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                snap_.valid = true;
                snap_.temp_c = temp_c;
                snap_.volt_v = volt_v;
                ++snap_.ok_count;
                last_ok_ms_ = steady_now_ms();
            }
        } else {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                ++snap_.err_count;
            }
            GW_LOG_WARN("Modbus read_registers failed: %s, reconnecting in %dms",
                        modbus_strerror(errno), kReconnectDelayMs);
            connected = false;
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = nullptr;
            sleep_interruptible(kReconnectDelayMs);
            continue;
        }

        sleep_interruptible(cfg_.poll_interval_ms);
    }

    if (ctx) {
        modbus_close(ctx);
        modbus_free(ctx);
    }
    GW_LOG_INFO("modbus_thread exited");
}

}  // namespace gw