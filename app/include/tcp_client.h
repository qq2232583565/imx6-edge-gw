#ifndef IMX6_EDGE_GW_TCP_CLIENT_H_
#define IMX6_EDGE_GW_TCP_CLIENT_H_

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "protocol.h"

namespace gw {

class EpollTcpClient {
public:
    using AckCallback = std::function<void(uint8_t orig_cmd, uint16_t seq)>;
    using RemoteCtrlCallback = std::function<void(uint16_t seq, const std::string& payload)>;

    EpollTcpClient(const std::string& host, uint16_t port);
    ~EpollTcpClient();

    EpollTcpClient(const EpollTcpClient&) = delete;
    EpollTcpClient& operator=(const EpollTcpClient&) = delete;

    void set_ack_callback(AckCallback cb);
    void set_remote_ctrl_callback(RemoteCtrlCallback cb);

    bool start();
    void stop();

    // 线程安全入队发送：若当前未连上或发送队列满返回 false（v0.4 将据此转存 SQLite）
    bool send_frame(uint8_t cmd, uint16_t seq, const std::string& payload);

    bool is_connected() const {
        return state_.load() == State::kConnected;
    }
    uint16_t next_seq() {
        return ++seq_counter_;
    }

private:
    enum class State {
        kDisconnected = 0,
        kConnecting = 1,
        kConnected = 2,
    };

    void run_loop();
    void begin_connect();
    void close_socket(const char* reason);
    void update_epoll_events(bool want_write);
    void handle_connect_event();
    void handle_read();
    void handle_write();
    void drain_wakeup_fd();
    void process_rx_frames(const std::vector<ProtoFrame>& frames);
    void signal_wakeup();
    static uint64_t steady_now_ms();

    std::string host_;
    uint16_t port_;

    int epfd_;
    int wakeup_fd_;
    int sock_fd_;

    std::atomic<bool> running_;
    std::atomic<State> state_;
    std::atomic<uint16_t> seq_counter_;

    uint64_t next_reconnect_ms_;
    int backoff_sec_;
    uint64_t last_rx_ms_;
    uint64_t last_hb_tx_ms_;

    ProtocolParser parser_;

    std::mutex tx_mutex_;
    std::deque<std::vector<uint8_t>> tx_queue_;
    size_t tx_offset_;

    AckCallback ack_cb_;
    RemoteCtrlCallback ctrl_cb_;
    std::thread net_thread_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_TCP_CLIENT_H_