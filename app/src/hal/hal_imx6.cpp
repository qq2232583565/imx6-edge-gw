#include "hal.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace gw {
namespace {

struct Ap3216cRaw {
    uint16_t ir;
    uint16_t als;
    uint16_t ps;
};

struct Icm20608Raw {
    int16_t accel_x;
    int16_t accel_y;
    int16_t accel_z;
    int16_t temp;
    int16_t gyro_x;
    int16_t gyro_y;
    int16_t gyro_z;
};

class HalImx6 : public IHal {
public:
    HalImx6()
        : fd_ap3216c_(-1),
          fd_icm20608_(-1),
          fd_alarm_(-1),
          fd_key_(-1),
          seq_(0),
          led_on_(false),
          beep_on_(false) {}

    ~HalImx6() override {
        shutdown();
    }

    bool init() override {
        fd_ap3216c_ = open("/dev/gw_ap3216c", O_RDONLY);
        fd_icm20608_ = open("/dev/gw_icm20608", O_RDONLY);
        fd_alarm_ = open("/dev/gpio_alarm", O_RDWR);
        fd_key_ = open_key_input_by_name("gw_key_input");

        if (fd_ap3216c_ < 0) {
            std::cerr << "[HAL-IMX6] warn: open /dev/gw_ap3216c failed: " << std::strerror(errno)
                      << "\n";
        }
        if (fd_icm20608_ < 0) {
            std::cerr << "[HAL-IMX6] warn: open /dev/gw_icm20608 failed: " << std::strerror(errno)
                      << "\n";
        }
        if (fd_alarm_ < 0) {
            std::cerr << "[HAL-IMX6] warn: open /dev/gpio_alarm failed: " << std::strerror(errno)
                      << "\n";
        }
        if (fd_key_ < 0) {
            std::cerr << "[HAL-IMX6] warn: input device 'gw_key_input' not found\n";
        }

        // 只要至少有一个传感器或执行器成功打开即允许运行（降级容错）
        if (fd_ap3216c_ < 0 && fd_icm20608_ < 0 && fd_alarm_ < 0 && fd_key_ < 0) {
            std::cerr << "[HAL-IMX6] error: no gateway drivers loaded (run load_drivers.sh)\n";
            return false;
        }

        set_alarm(false, false);
        return true;
    }

    void shutdown() override {
        if (fd_alarm_ >= 0) {
            write_alarm_cmd("all 0");
            close(fd_alarm_);
            fd_alarm_ = -1;
        }
        if (fd_ap3216c_ >= 0) {
            close(fd_ap3216c_);
            fd_ap3216c_ = -1;
        }
        if (fd_icm20608_ >= 0) {
            close(fd_icm20608_);
            fd_icm20608_ = -1;
        }
        if (fd_key_ >= 0) {
            close(fd_key_);
            fd_key_ = -1;
        }
    }

    bool read_sensors(TelemetryFrame& out) override {
        std::memset(&out, 0, sizeof(out));
        out.timestamp_ms = now_epoch_ms();
        out.seq = ++seq_;
        out.valid_mask = TELEMETRY_VALID_NONE;

        if (fd_ap3216c_ >= 0) {
            Ap3216cRaw raw;
            if (read(fd_ap3216c_, &raw, sizeof(raw)) == static_cast<ssize_t>(sizeof(raw))) {
                out.ir = raw.ir;
                out.als = raw.als;
                out.ps = raw.ps;
                out.valid_mask |= TELEMETRY_VALID_AP3216C;
            }
        }

        if (fd_icm20608_ >= 0) {
            Icm20608Raw raw;
            if (read(fd_icm20608_, &raw, sizeof(raw)) == static_cast<ssize_t>(sizeof(raw))) {
                out.accel_x_g = static_cast<float>(raw.accel_x) / 2048.0f;
                out.accel_y_g = static_cast<float>(raw.accel_y) / 2048.0f;
                out.accel_z_g = static_cast<float>(raw.accel_z) / 2048.0f;
                out.gyro_x_dps = static_cast<float>(raw.gyro_x) / 16.4f;
                out.gyro_y_dps = static_cast<float>(raw.gyro_y) / 16.4f;
                out.gyro_z_dps = static_cast<float>(raw.gyro_z) / 16.4f;
                out.temp_c = (static_cast<float>(raw.temp) - 25.0f) / 326.8f + 25.0f;
                out.valid_mask |= TELEMETRY_VALID_ICM20608;
            }
        }

        return out.valid_mask != TELEMETRY_VALID_NONE;
    }

    bool set_alarm(bool led_on, bool beep_on) override {
        if (fd_alarm_ < 0) {
            return false;
        }
        bool ok = true;
        if (!led_on && !beep_on) {
            ok = write_alarm_cmd("all 0");
        } else {
            ok = write_alarm_cmd(led_on ? "led 1" : "led 0") &&
                 write_alarm_cmd(beep_on ? "beep 1" : "beep 0");
        }
        if (ok) {
            led_on_ = led_on;
            beep_on_ = beep_on;
        }
        return ok;
    }

    int wait_key_event(int timeout_ms, bool& pressed) override {
        if (fd_key_ < 0) {
            if (timeout_ms > 0) {
                usleep(static_cast<useconds_t>(timeout_ms) * 1000u);
            }
            return 0;
        }

        struct pollfd pfd;
        pfd.fd = fd_key_;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int ret = poll(&pfd, 1, timeout_ms);
        if (ret <= 0) {
            return (ret < 0 && errno == EINTR) ? 0 : ret;
        }

        if (pfd.revents & POLLIN) {
            struct input_event ev;
            ssize_t n = read(fd_key_, &ev, sizeof(ev));
            if (n == static_cast<ssize_t>(sizeof(ev)) && ev.type == EV_KEY) {
                pressed = (ev.value != 0);
                return 1;
            }
        }
        return 0;
    }

    const char* backend_name() const override {
        return "imx6ull-hw";
    }

private:
    bool write_alarm_cmd(const char* cmd) {
        const size_t len = std::strlen(cmd);
        return write(fd_alarm_, cmd, len) == static_cast<ssize_t>(len);
    }

    // 自动扫描 /dev/input/event0~15 按名称查找 gw_key_input，杜绝硬编码 event2
    static int open_key_input_by_name(const char* target_name) {
        char path[32];
        char name[128];
        for (int i = 0; i < 16; ++i) {
            std::snprintf(path, sizeof(path), "/dev/input/event%d", i);
            int fd = open(path, O_RDONLY);
            if (fd < 0) {
                continue;
            }
            std::memset(name, 0, sizeof(name));
            if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0 &&
                std::strcmp(name, target_name) == 0) {
                std::cout << "[HAL-IMX6] bound key input: " << path << " (" << name << ")\n";
                return fd;
            }
            close(fd);
        }
        return -1;
    }

    int fd_ap3216c_;
    int fd_icm20608_;
    int fd_alarm_;
    int fd_key_;
    uint32_t seq_;
    bool led_on_;
    bool beep_on_;
};

}  // namespace

std::unique_ptr<IHal> create_hal() {
    return std::unique_ptr<IHal>(new HalImx6());
}

}  // namespace gw