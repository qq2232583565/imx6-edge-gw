#include "watchdog_guard.h"

#include <fcntl.h>
#include <linux/watchdog.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

#include "logger.h"

namespace gw {

WatchdogGuard::WatchdogGuard(const std::string& dev_path, int timeout_sec, bool hardware_mode,
                             const std::atomic<uint64_t>* collector_hb,
                             const std::atomic<uint64_t>* business_hb)
    : dev_path_(dev_path),
      requested_timeout_sec_(timeout_sec > 2 ? timeout_sec : 15),
      actual_timeout_sec_(requested_timeout_sec_),
      hardware_mode_(hardware_mode),
      feed_interval_ms_(3000),
      wdt_fd_(-1),
      collector_hb_(collector_hb),
      business_hb_(business_hb),
      running_(false),
      feed_count_(0),
      stall_count_(0) {}

WatchdogGuard::~WatchdogGuard() {
    stop();
}

void WatchdogGuard::close_magic() {
    if (wdt_fd_ < 0) {
        return;
    }
    // 写入 Magic Close 字符 'V'，在 nowayout=0 下优雅停止用户态看门狗而不触发板子误重启
    const char magic = 'V';
    const ssize_t n = ::write(wdt_fd_, &magic, 1);
    (void)n;
    ::close(wdt_fd_);
    wdt_fd_ = -1;
    GW_LOG_INFO("hardware watchdog %s disarmed via Magic Close ('V')", dev_path_.c_str());
}

bool WatchdogGuard::start(int feed_interval_ms) {
    if (running_.load()) {
        return true;
    }
    feed_interval_ms_ = (feed_interval_ms >= 50) ? feed_interval_ms : 50;

    if (hardware_mode_) {
        wdt_fd_ = ::open(dev_path_.c_str(), O_RDWR | O_CLOEXEC);
        if (wdt_fd_ < 0) {
            GW_LOG_WARN("open(%s) failed (%s), falling back to software watchdog monitor",
                        dev_path_.c_str(), std::strerror(errno));
        } else {
            int timeout = requested_timeout_sec_;
            if (::ioctl(wdt_fd_, WDIOC_SETTIMEOUT, &timeout) == 0) {
                actual_timeout_sec_ = timeout;
            } else {
                ::ioctl(wdt_fd_, WDIOC_GETTIMEOUT, &actual_timeout_sec_);
            }
            // 启动瞬间先喂一次狗
            ::ioctl(wdt_fd_, WDIOC_KEEPALIVE, 0);
            GW_LOG_INFO("hardware watchdog %s armed: timeout=%ds feed_interval=%dms",
                        dev_path_.c_str(), actual_timeout_sec_, feed_interval_ms_);
        }
    } else {
        GW_LOG_INFO("software watchdog monitor started (feed_interval=%dms)", feed_interval_ms_);
    }

    running_.store(true);
    worker_ = std::thread(&WatchdogGuard::run_loop, this);
    return true;
}

void WatchdogGuard::stop() {
    if (!running_.exchange(false)) {
        close_magic();
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    close_magic();
}

void WatchdogGuard::run_loop() {
    uint64_t prev_collector = collector_hb_ ? collector_hb_->load() : 0;
    uint64_t prev_business = business_hb_ ? business_hb_->load() : 0;

    while (running_.load()) {
        int slept = 0;
        while (running_.load() && slept < feed_interval_ms_) {
            const int step = (feed_interval_ms_ - slept > 50) ? 50 : (feed_interval_ms_ - slept);
            std::this_thread::sleep_for(std::chrono::milliseconds(step));
            slept += step;
        }
        if (!running_.load()) {
            break;
        }

        const uint64_t cur_collector = collector_hb_ ? collector_hb_->load() : (prev_collector + 1);
        const uint64_t cur_business = business_hb_ ? business_hb_->load() : (prev_business + 1);

        const bool collector_alive = (cur_collector != prev_collector);
        const bool business_alive = (cur_business != prev_business);
        prev_collector = cur_collector;
        prev_business = cur_business;

        if (collector_alive && business_alive) {
            if (wdt_fd_ >= 0) {
                if (::ioctl(wdt_fd_, WDIOC_KEEPALIVE, 0) < 0) {
                    GW_LOG_ERROR("WDIOC_KEEPALIVE failed: %s", std::strerror(errno));
                }
            }
            const uint64_t n = ++feed_count_;
            if (n % 10 == 0) {
                GW_LOG_DEBUG("watchdog fed #%llu (collector_hb=%llu, business_hb=%llu)",
                             static_cast<unsigned long long>(n),
                             static_cast<unsigned long long>(cur_collector),
                             static_cast<unsigned long long>(cur_business));
            }
        } else {
            const uint64_t s = ++stall_count_;
            GW_LOG_ERROR(
                "THREAD HEARTBEAT STALLED (#%llu): collector=%s business=%s -> REFUSING to feed "
                "watchdog!",
                static_cast<unsigned long long>(s), collector_alive ? "OK" : "FROZEN",
                business_alive ? "OK" : "FROZEN");
        }
    }
}

}  // namespace gw