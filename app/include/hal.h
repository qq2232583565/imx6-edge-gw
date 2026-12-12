#ifndef IMX6_EDGE_GW_HAL_H_
#define IMX6_EDGE_GW_HAL_H_

#include <memory>

#include "telemetry.h"

namespace gw {

class IHal {
public:
    virtual ~IHal() {}

    virtual bool init() = 0;
    virtual void shutdown() = 0;

    // 读取本地传感器数据并填充 out 及 valid_mask
    virtual bool read_sensors(TelemetryFrame& out) = 0;

    // 控制板载声光告警（LED 与蜂鸣器）
    virtual bool set_alarm(bool led_on, bool beep_on) = 0;

    // 阻塞等待按键事件：返回 1=收到事件, 0=超时无事件, -1=出错
    virtual int wait_key_event(int timeout_ms, bool& pressed) = 0;

    virtual const char* backend_name() const = 0;
};

// 工厂函数：由 CMake 根据 ENABLE_MOCK 链接 hal_mock.cpp 或 hal_imx6.cpp
std::unique_ptr<IHal> create_hal();

}  // namespace gw

#endif  // IMX6_EDGE_GW_HAL_H_