#include "logger.h"

#include <cstdarg>
#include <cstring>
#include <ctime>
#include <sys/syscall.h>
#include <unistd.h>

namespace gw {

Logger& Logger::instance() {
    static Logger g_logger;
    return g_logger;
}

Logger::Logger()
    : fp_(nullptr),
      min_level_(LogLevel::kInfo),
      enable_console_(true),
      max_file_bytes_(5u * 1024u * 1024u),
      max_backup_files_(3),
      current_size_(0) {}

Logger::~Logger() {
    shutdown();
}

bool Logger::init(const std::string& file_path, LogLevel min_level, bool enable_console,
                  size_t max_file_bytes, int max_backup_files) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (fp_ != nullptr) {
        std::fflush(fp_);
        std::fclose(fp_);
        fp_ = nullptr;
    }

    file_path_ = file_path;
    min_level_ = min_level;
    enable_console_ = enable_console;
    max_file_bytes_ = (max_file_bytes == 0) ? (5u * 1024u * 1024u) : max_file_bytes;
    max_backup_files_ = (max_backup_files < 0) ? 0 : max_backup_files;
    current_size_ = 0;

    if (!file_path_.empty()) {
        fp_ = std::fopen(file_path_.c_str(), "ab");
        if (fp_ == nullptr) {
            return false;
        }
        if (std::fseek(fp_, 0, SEEK_END) == 0) {
            long pos = std::ftell(fp_);
            if (pos > 0) {
                current_size_ = static_cast<size_t>(pos);
            }
        }
    }
    return true;
}

void Logger::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (fp_ != nullptr) {
        std::fflush(fp_);
        std::fclose(fp_);
        fp_ = nullptr;
    }
    current_size_ = 0;
}

void Logger::set_level(LogLevel min_level) {
    std::lock_guard<std::mutex> lock(mutex_);
    min_level_ = min_level;
}

LogLevel Logger::level() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return min_level_;
}

const char* Logger::level_to_str(LogLevel level) {
    switch (level) {
        case LogLevel::kDebug:
            return "DEBUG";
        case LogLevel::kInfo:
            return "INFO";
        case LogLevel::kWarn:
            return "WARN";
        case LogLevel::kError:
            return "ERROR";
    }
    return "UNK";
}

const char* Logger::short_filename(const char* path) {
    if (path == nullptr) {
        return "unknown";
    }
    const char* slash = std::strrchr(path, '/');
    return (slash != nullptr) ? (slash + 1) : path;
}

void Logger::rotate_locked() {
    if (fp_ == nullptr || file_path_.empty()) {
        return;
    }

    std::fflush(fp_);
    std::fclose(fp_);
    fp_ = nullptr;

    if (max_backup_files_ == 0) {
        fp_ = std::fopen(file_path_.c_str(), "wb");
        current_size_ = 0;
        return;
    }

    // 删除最老备份 base.N，并将 base.(i-1) 依次重命名为 base.i
    const std::string oldest = file_path_ + "." + std::to_string(max_backup_files_);
    std::remove(oldest.c_str());

    for (int i = max_backup_files_ - 1; i >= 1; --i) {
        const std::string src = file_path_ + "." + std::to_string(i);
        const std::string dst = file_path_ + "." + std::to_string(i + 1);
        std::rename(src.c_str(), dst.c_str());
    }

    const std::string first_backup = file_path_ + ".1";
    std::rename(file_path_.c_str(), first_backup.c_str());

    fp_ = std::fopen(file_path_.c_str(), "wb");
    current_size_ = 0;
}

void Logger::log(LogLevel level, const char* file, int line, const char* fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm_now;
    localtime_r(&ts.tv_sec, &tm_now);

    const long tid = static_cast<long>(syscall(SYS_gettid));

    char msg_buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg_buf, sizeof(msg_buf), fmt, args);
    va_end(args);

    char line_buf[1280];
    int total = std::snprintf(line_buf, sizeof(line_buf),
                              "%04d-%02d-%02d %02d:%02d:%02d.%03ld [%-5s] [tid=%ld] [%s:%d] %s\n",
                              tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                              tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, ts.tv_nsec / 1000000L,
                              level_to_str(level), tid, short_filename(file), line, msg_buf);

    if (total <= 0) {
        return;
    }
    const size_t write_len = (static_cast<size_t>(total) < sizeof(line_buf))
                                 ? static_cast<size_t>(total)
                                 : (sizeof(line_buf) - 1);

    std::lock_guard<std::mutex> lock(mutex_);
    if (level < min_level_) {
        return;
    }

    if (enable_console_) {
        std::FILE* out = (level >= LogLevel::kWarn) ? stderr : stdout;
        std::fwrite(line_buf, 1, write_len, out);
        std::fflush(out);
    }

    if (fp_ != nullptr) {
        if (current_size_ + write_len > max_file_bytes_) {
            rotate_locked();
        }
        if (fp_ != nullptr) {
            std::fwrite(line_buf, 1, write_len, fp_);
            current_size_ += write_len;
            if (level >= LogLevel::kWarn) {
                std::fflush(fp_);
            }
        }
    }
}

}  // namespace gw