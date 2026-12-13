#include "crash_handler.h"

#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <cstddef>
#include <cstring>

namespace gw {
namespace {

// 预分配静态缓冲区保存崩溃日志路径，避免信号处理函数中做任何堆内存分配
char g_crash_log_path[256] = "/tmp/imx6-edge-gw-crash.log";

void write_all_safe(int fd, const char* buf, size_t len) {
    size_t written = 0;
    while (written < len) {
        const ssize_t n = ::write(fd, buf + written, len - written);
        if (n <= 0) {
            break;
        }
        written += static_cast<size_t>(n);
    }
}

void write_cstr_safe(int fd, const char* s) {
    if (!s) {
        return;
    }
    size_t len = 0;
    while (s[len] != '\0') {
        ++len;
    }
    write_all_safe(fd, s, len);
}

void write_int_safe(int fd, int val) {
    char tmp[32];
    size_t pos = 0;
    unsigned int u = 0;
    if (val < 0) {
        tmp[pos++] = '-';
        u = static_cast<unsigned int>(-(val + 1)) + 1u;
    } else {
        u = static_cast<unsigned int>(val);
    }
    char rev[16];
    size_t rlen = 0;
    do {
        rev[rlen++] = static_cast<char>('0' + (u % 10u));
        u /= 10u;
    } while (u > 0 && rlen < sizeof(rev));

    while (rlen > 0) {
        tmp[pos++] = rev[--rlen];
    }
    write_all_safe(fd, tmp, pos);
}

const char* signal_name_safe(int sig) {
    switch (sig) {
        case SIGSEGV:
            return "SIGSEGV";
        case SIGABRT:
            return "SIGABRT";
        case SIGBUS:
            return "SIGBUS";
        case SIGFPE:
            return "SIGFPE";
        case SIGILL:
            return "SIGILL";
        default:
            return "UNKNOWN";
    }
}

void dump_crash_to_fd(int fd, int sig, void* const* frames, int num_frames) {
    write_cstr_safe(fd, "\n================ FATAL CRASH BACKTRACE ================\n");
    write_cstr_safe(fd, "SIGNAL=");
    write_cstr_safe(fd, signal_name_safe(sig));
    write_cstr_safe(fd, " (");
    write_int_safe(fd, sig);
    write_cstr_safe(fd, ") PID=");
    write_int_safe(fd, static_cast<int>(::getpid()));
    write_cstr_safe(fd, "\nFRAMES=");
    write_int_safe(fd, num_frames);
    write_cstr_safe(fd, "\n");
    if (num_frames > 0) {
        ::backtrace_symbols_fd(frames, num_frames, fd);
    }
    write_cstr_safe(fd,
                    "Hint: arm-linux-gnueabihf-addr2line -e build-arm/imx6-edge-gw -f -C <addr>\n");
    write_cstr_safe(fd, "=======================================================\n");
}

void fatal_signal_handler(int sig) {
    void* frames[32];
    const int num_frames = ::backtrace(frames, 32);

    // 1. 立即输出到 stderr（串口终端实时可见）
    dump_crash_to_fd(STDERR_FILENO, sig, frames, num_frames);

    // 2. 落盘到崩溃黑匣子文件（严禁 malloc / printf / mutex）
    const int fd = ::open(g_crash_log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        dump_crash_to_fd(fd, sig, frames, num_frames);
        ::fsync(fd);
        ::close(fd);
    }

    // 因设置了 SA_RESETHAND，再次 raise 将触发内核默认信号终止并保留准确退出码（如 139）
    ::raise(sig);
}

}  // namespace

void install_crash_handlers(const std::string& crash_log_path) {
    if (!crash_log_path.empty()) {
        std::strncpy(g_crash_log_path, crash_log_path.c_str(), sizeof(g_crash_log_path) - 1);
        g_crash_log_path[sizeof(g_crash_log_path) - 1] = '\0';
    }

    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = fatal_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;

    const int sigs[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
    for (size_t i = 0; i < sizeof(sigs) / sizeof(sigs[0]); ++i) {
        ::sigaction(sigs[i], &sa, nullptr);
    }
}

__attribute__((noinline)) void trigger_intentional_segfault() {
    volatile int* bad_ptr = nullptr;
    *bad_ptr = 0xDEAD;
}

}  // namespace gw