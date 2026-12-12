#include "logger.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

bool file_exists(const std::string& path) {
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp != nullptr) {
        std::fclose(fp);
        return true;
    }
    return false;
}

void cleanup_files(const std::string& base) {
    std::remove(base.c_str());
    for (int i = 1; i <= 6; ++i) {
        std::remove((base + "." + std::to_string(i)).c_str());
    }
}

std::string read_all(const std::string& path) {
    std::ifstream ifs(path.c_str());
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return content;
}

void test_level_filtering() {
    const std::string base = "/tmp/gw_test_level.log";
    cleanup_files(base);

    assert(gw::Logger::instance().init(base, gw::LogLevel::kWarn, false, 4096, 2));
    GW_LOG_DEBUG("debug_should_not_appear");
    GW_LOG_INFO("info_should_not_appear");
    GW_LOG_WARN("warn_must_appear val=%d", 42);
    GW_LOG_ERROR("error_must_appear msg=%s", "boom");
    gw::Logger::instance().shutdown();

    const std::string text = read_all(base);
    assert(text.find("debug_should_not_appear") == std::string::npos);
    assert(text.find("info_should_not_appear") == std::string::npos);
    assert(text.find("warn_must_appear val=42") != std::string::npos);
    assert(text.find("error_must_appear msg=boom") != std::string::npos);

    cleanup_files(base);
    std::cout << "[PASS] test_level_filtering\n";
}

void test_rotation_and_max_backups() {
    const std::string base = "/tmp/gw_test_rotate.log";
    cleanup_files(base);

    // 刻意设小单文件上限 1024 字节、最多保留 3 份，快速触发多轮轮转
    assert(gw::Logger::instance().init(base, gw::LogLevel::kInfo, false, 1024, 3));
    for (int i = 0; i < 120; ++i) {
        GW_LOG_INFO("rotation_test_payload_index=%04d_padding_0123456789", i);
    }
    gw::Logger::instance().shutdown();

    assert(file_exists(base));
    assert(file_exists(base + ".1"));
    assert(file_exists(base + ".2"));
    assert(file_exists(base + ".3"));
    assert(!file_exists(base + ".4"));  // 绝不能超过 max_backup_files=3！

    cleanup_files(base);
    std::cout << "[PASS] test_rotation_and_max_backups\n";
}

void test_multithread_no_interleaving() {
    const std::string base = "/tmp/gw_test_mt.log";
    cleanup_files(base);

    assert(gw::Logger::instance().init(base, gw::LogLevel::kInfo, false, 1024 * 1024, 2));

    const int kThreads = 4;
    const int kPerThread = 500;
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([t]() {
            for (int i = 0; i < kPerThread; ++i) {
                GW_LOG_INFO("MT_BEGIN worker=%d seq=%d MT_END", t, i);
            }
        });
    }
    for (size_t i = 0; i < workers.size(); ++i) {
        workers[i].join();
    }
    gw::Logger::instance().shutdown();

    std::ifstream ifs(base.c_str());
    std::string line;
    int line_count = 0;
    while (std::getline(ifs, line)) {
        // 每行必须完整包含开始与结束标记，证明无多线程穿插乱码
        assert(line.find("MT_BEGIN ") != std::string::npos);
        assert(line.find(" MT_END") != std::string::npos);
        ++line_count;
    }
    assert(line_count == kThreads * kPerThread);

    cleanup_files(base);
    std::cout << "[PASS] test_multithread_no_interleaving (lines=" << line_count << ")\n";
}

}  // namespace

int main() {
    test_level_filtering();
    test_rotation_and_max_backups();
    test_multithread_no_interleaving();
    std::cout << "=== ALL LOGGER TESTS PASSED ===\n";
    return 0;
}