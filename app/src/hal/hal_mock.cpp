#include "hal.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <unistd.h>

namespace gw {
namespace {

class HalMock : public IHal {
public:
    HalMock() : initialized_(false), seq_(0), led_on_(false), beep_on_(false) {}
    ~HalMock() override {
        shutdown();
    }

    bool init() override {
        initialized_ = true;
        seq_ = 0;
        std::cout << "[HAL-MOCK] initialized (simulated AP3216C/ICM20608/GPIO/KEY)\n";
        return true;
    }

    void shutdown() override {
        if (!initialized_) {
            return;
        }
        set_alarm(false, false);
        initialized_ = false;
        std::cout << "[HAL-MOCK] shutdown cleanly\n";
    }

    bool read_sensors(TelemetryFrame& out) override {
        if (!initialized_) {
            return false;
        }
        std::memset(&out, 0, sizeof(out));
        out.timestamp_ms = now_epoch_ms();
        out.seq = ++seq_;
        out.valid_mask = TELEMETRY_VALID_AP3216C | TELEMETRY_VALID_ICM20608;

        // 每第 4 帧模拟一次“光照骤降 + 物体靠近”，方便在 x86 上测试越限告警逻辑
        const bool spike = (seq_ % 4 == 0);
        out.ir = spike ? 180 : 12;
        out.als = spike ? 15 : static_cast<uint16_t>(300 + (seq_ % 20));
        out.ps = spike ? 650 : 50;

        out.accel_x_g = 0.02f;
        out.accel_y_g = 0.01f;
        out.accel_z_g = spike ? 1.85f : 1.00f;
        out.gyro_x_dps = 0.5f;
        out.gyro_y_dps = -0.3f;
        out.gyro_z_dps = 0.1f;
        out.temp_c = 26.5f + 0.1f * static_cast<float>(seq_ % 5);
        return true;
    }

    bool set_alarm(bool led_on, bool beep_on) override {
        if (!initialized_) {
            return false;
        }
        if (led_on != led_on_ || beep_on != beep_on_) {
            led_on_ = led_on;
            beep_on_ = beep_on;
            std::cout << "[HAL-MOCK] alarm -> led=" << (led_on_ ? 1 : 0)
                      << " beep=" << (beep_on_ ? 1 : 0) << "\n";
        }
        return true;
    }

    int wait_key_event(int timeout_ms, bool& pressed) override {
        (void)pressed;
        if (timeout_ms > 0) {
            usleep(static_cast<useconds_t>(timeout_ms) * 1000u);
        }
        return 0;  // Mock 默认无按键超时返回
    }

    const char* backend_name() const override {
        return "x86-mock";
    }

private:
    bool initialized_;
    uint32_t seq_;
    bool led_on_;
    bool beep_on_;
};

}  // namespace

std::unique_ptr<IHal> create_hal() {
    return std::unique_ptr<IHal>(new HalMock());
}

}  // namespace gw