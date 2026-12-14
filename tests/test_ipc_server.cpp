#include "ipc_server.h"
#include "logger.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

int connect_unix(const std::string& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    const int rc = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    assert(rc == 0);
    return fd;
}

}  // namespace

int main() {
    gw::Logger::instance().init("", gw::LogLevel::kWarn, false);
    const std::string sock_path = "/tmp/test_gw_ipc_unit.sock";

    gw::IpcServer srv(sock_path);
    std::mutex cmd_mtx;
    std::vector<std::string> rx_cmds;
    srv.set_command_callback([&](const std::string& cmd) -> std::string {
        std::lock_guard<std::mutex> lock(cmd_mtx);
        rx_cmds.push_back(cmd);
        return "OK";
    });
    assert(srv.start());

    // 1. 客户端连接并测试双向通信（广播状态 + 粘包指令）
    int c1 = connect_unix(sock_path);
    for (int i = 0; i < 50 && srv.client_count() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(srv.client_count() == 1);

    srv.broadcast("{\"als\":250,\"alarm\":0}");
    char rbuf[256];
    const ssize_t n = ::recv(c1, rbuf, sizeof(rbuf) - 1, 0);
    assert(n > 0);
    rbuf[n] = '\0';
    assert(std::string(rbuf).find("\"als\":250") != std::string::npos);

    const char* sticky_cmds = "mute\nled=1\nals_low=120\n";
    assert(::send(c1, sticky_cmds, std::strlen(sticky_cmds), 0) > 0);

    for (int i = 0; i < 50; ++i) {
        {
            std::lock_guard<std::mutex> lock(cmd_mtx);
            if (rx_cmds.size() >= 3) {
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    {
        std::lock_guard<std::mutex> lock(cmd_mtx);
        assert(rx_cmds.size() == 3);
        assert(rx_cmds[0] == "mute");
        assert(rx_cmds[1] == "led=1");
        assert(rx_cmds[2] == "als_low=120");
    }

    // 2. 模拟 UI 客户端突然断开，验证服务端不崩且接受新 UI 重连
    ::close(c1);
    for (int i = 0; i < 50 && srv.client_count() != 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(srv.client_count() == 0);

    int c2 = connect_unix(sock_path);
    for (int i = 0; i < 50 && srv.client_count() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(srv.client_count() == 1);
    ::close(c2);

    srv.stop();
    gw::Logger::instance().shutdown();
    std::cout << "[PASS] test_ipc_server (broadcast + sticky commands + reconnect)\n";
    std::cout << "=== ALL IPC SERVER TESTS PASSED ===\n";
    return 0;
}