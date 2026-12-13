#include "crash_handler.h"
#include "logger.h"
#include "watchdog_guard.h"

#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace {

void test_watchdog_health_gating() {
    std::atomic<uint64_t> collector_hb(0);
    std::atomic<uint64_t> business_hb(0);

    // 使用软件模式 + 80ms 喂狗周期做快速确定性测试
    gw::WatchdogGuard wdt("/dev/watchdog", 15, false, &collector_hb, &business_hb);
    assert(wdt.start(80));

    // 阶段 1：两个线程心跳正常推进 -> 应该持续喂狗且无 stall
    for (int i = 0; i < 4; ++i) {
        collector_hb.fetch_add(1);
        business_hb.fetch_add(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(90));
    }
    const uint64_t feeds_before_stall = wdt.feed_count();
    assert(feeds_before_stall >= 3);
    assert(wdt.stall_count() == 0);

    // 阶段 2：模拟 business_thread 死锁（只有 collector 心跳推进）-> 必须拒绝喂狗并记录 stall
    for (int i = 0; i < 3; ++i) {
        collector_hb.fetch_add(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(90));
    }
    assert(wdt.stall_count() >= 2);
    assert(wdt.feed_count() == feeds_before_stall);

    wdt.stop();
    std::cout << "[PASS] test_watchdog_health_gating (feeds=" << feeds_before_stall
              << ", stalls=" << wdt.stall_count() << ")\n";
}

void test_crash_handler_backtrace_dump() {
    const std::string crash_file = "/tmp/test_gw_crash_dump.log";
    std::remove(crash_file.c_str());

    const pid_t pid = ::fork();
    assert(pid >= 0);
    if (pid == 0) {
        // 子进程：安装崩溃处理器并故意触发 SIGSEGV
        gw::install_crash_handlers(crash_file);
        gw::trigger_intentional_segfault();
        _exit(0);
    }

    int status = 0;
    const pid_t waited = ::waitpid(pid, &status, 0);
    assert(waited == pid);
    assert(WIFSIGNALED(status));
    assert(WTERMSIG(status) == SIGSEGV);

    std::ifstream ifs(crash_file.c_str());
    assert(ifs.is_open());
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string content = oss.str();

    assert(content.find("SIGNAL=SIGSEGV") != std::string::npos);
    assert(content.find("FRAMES=") != std::string::npos);
    std::remove(crash_file.c_str());

    std::cout << "[PASS] test_crash_handler_backtrace_dump (caught SIGSEGV & dumped stack)\n";
}

}  // namespace

int main() {
    gw::Logger::instance().init("", gw::LogLevel::kWarn, false);
    test_watchdog_health_gating();
    test_crash_handler_backtrace_dump();
    gw::Logger::instance().shutdown();
    std::cout << "=== ALL RELIABILITY TESTS PASSED ===\n";
    return 0;
}