#ifndef IMX6_EDGE_GW_WATCHDOG_GUARD_H_
#define IMX6_EDGE_GW_WATCHDOG_GUARD_H_

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace gw {

// 健康门控看门狗：仅当核心业务线程心跳均正常推进时才喂狗，防“假活死锁”
class WatchdogGuard {
public:
    WatchdogGuard(const std::string& dev_path, int timeout_sec, bool hardware_mode,
                  const std::atomic<uint64_t>* collector_hb,
                  const std::atomic<uint64_t>* business_hb);
    ~WatchdogGuard();

    WatchdogGuard(const WatchdogGuard&) = delete;
    WatchdogGuard& operator=(const WatchdogGuard&) = delete;

    bool start(int feed_interval_ms = 3000);
    void stop();

    uint64_t feed_count() const {
        return feed_count_.load();
    }
    uint64_t stall_count() const {
        return stall_count_.load();
    }
    int actual_timeout_sec() const {
        return actual_timeout_sec_;
    }
    bool hardware_active() const {
        return wdt_fd_ >= 0;
    }

private:
    void run_loop();
    void close_magic();

    std::string dev_path_;
    int requested_timeout_sec_;
    int actual_timeout_sec_;
    bool hardware_mode_;
    int feed_interval_ms_;
    int wdt_fd_;

    const std::atomic<uint64_t>* collector_hb_;
    const std::atomic<uint64_t>* business_hb_;

    std::atomic<bool> running_;
    std::atomic<uint64_t> feed_count_;
    std::atomic<uint64_t> stall_count_;
    std::thread worker_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_WATCHDOG_GUARD_H_