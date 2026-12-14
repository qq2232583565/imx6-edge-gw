#ifndef IMX6_EDGE_GW_IPC_SERVER_H_
#define IMX6_EDGE_GW_IPC_SERVER_H_

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gw {

// 基于 Linux Unix Domain Socket (AF_UNIX) 的本地 IPC 服务端：
// - 向本地 UI 客户端（如 LVGL 触摸屏 APP）实时广播 JSON 状态行
// - 接收本地 UI 发来的按行分隔控制指令（如 mute / led=1 / als_low=200）
class IpcServer {
public:
    using CommandCallback = std::function<std::string(const std::string& cmd_line)>;

    explicit IpcServer(const std::string& sock_path);
    ~IpcServer();

    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    void set_command_callback(CommandCallback cb);

    bool start();
    void stop();

    // 非阻塞向所有已连接本地 UI 广播一行状态（自动补 '\n'）
    void broadcast(const std::string& line);

    size_t client_count() const {
        return client_count_.load();
    }

private:
    struct ClientConn {
        int fd;
        std::string rx_buf;
        std::string tx_buf;
    };

    void run_loop();
    void wakeup();
    void drain_wakeup();
    void accept_clients();
    void handle_client_read(ClientConn& cli, bool& closed);
    void handle_client_write(ClientConn& cli, bool& closed);

    std::string sock_path_;
    int listen_fd_;
    int wakeup_fd_;
    std::atomic<bool> running_;
    std::atomic<size_t> client_count_;
    std::thread worker_;

    CommandCallback cmd_cb_;

    std::mutex bcast_mutex_;
    std::string latest_bcast_;
    bool has_new_bcast_;

    std::vector<ClientConn> clients_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_IPC_SERVER_H_