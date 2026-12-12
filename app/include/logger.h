#ifndef IMX6_EDGE_GW_LOGGER_H_
#define IMX6_EDGE_GW_LOGGER_H_

#include <cstddef>
#include <cstdio>
#include <mutex>
#include <string>

namespace gw {

enum class LogLevel {
    kDebug = 0,
    kInfo = 1,
    kWarn = 2,
    kError = 3,
};

class Logger {
public:
    static Logger& instance();

    // 初始化日志器：file_path 为空表示仅输出终端；默认单文件 5MB，最多保留 3 份历史
    bool init(const std::string& file_path, LogLevel min_level = LogLevel::kInfo,
              bool enable_console = true, size_t max_file_bytes = 5u * 1024u * 1024u,
              int max_backup_files = 3);

    void shutdown();
    void set_level(LogLevel min_level);
    LogLevel level() const;

    void log(LogLevel level, const char* file, int line, const char* fmt, ...)
        __attribute__((format(printf, 5, 6)));

private:
    Logger();
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void rotate_locked();
    static const char* level_to_str(LogLevel level);
    static const char* short_filename(const char* path);

    mutable std::mutex mutex_;
    std::string file_path_;
    std::FILE* fp_;
    LogLevel min_level_;
    bool enable_console_;
    size_t max_file_bytes_;
    int max_backup_files_;
    size_t current_size_;
};

}  // namespace gw

#define GW_LOG_DEBUG(fmt, ...) \
    ::gw::Logger::instance().log(::gw::LogLevel::kDebug, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define GW_LOG_INFO(fmt, ...) \
    ::gw::Logger::instance().log(::gw::LogLevel::kInfo, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define GW_LOG_WARN(fmt, ...) \
    ::gw::Logger::instance().log(::gw::LogLevel::kWarn, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define GW_LOG_ERROR(fmt, ...) \
    ::gw::Logger::instance().log(::gw::LogLevel::kError, __FILE__, __LINE__, fmt, ##__VA_ARGS__)

#endif  // IMX6_EDGE_GW_LOGGER_H_