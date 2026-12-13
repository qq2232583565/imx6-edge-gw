#ifndef IMX6_EDGE_GW_CRASH_HANDLER_H_
#define IMX6_EDGE_GW_CRASH_HANDLER_H_

#include <string>

namespace gw {

// 注册异步信号安全的致命崩溃信号处理器（SIGSEGV/SIGABRT/SIGBUS/SIGFPE/SIGILL）
// 崩溃时将调用栈与符号地址落盘到 crash_log_path 并同步打印到 stderr
void install_crash_handlers(const std::string& crash_log_path);

// 受控自检用：主动触发一次空指针解引用 SIGSEGV，用于现场验证堆栈落盘与 addr2line 反解
void trigger_intentional_segfault();

}  // namespace gw

#endif  // IMX6_EDGE_GW_CRASH_HANDLER_H_