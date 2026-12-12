#include "tcp_client.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include "logger.h"

namespace gw {
namespace {

constexpr size_t kMaxTxQueueFrames = 256u;
constexpr uint64_t kHeartbeatIntervalMs = 5000ULL;
constexpr uint64_t kHeartbeatTimeoutMs = 15000ULL;
constexpr int kBackoffMinSec = 1;
constexpr int kBackoffMaxSec = 30;

}  // namespace

EpollTcpClient::EpollTcpClient(const std::string& host, uint16_t port)
    : host_(host),
      port_(port),
      epfd_(-1),
      wakeup_fd_(-1),
      sock_fd_(-1),
      running_(false),
      state_(State::kDisconnected),
      seq_counter_(0),
      next_reconnect_ms_(0),
      backoff_sec_(kBackoffMinSec),
      last_rx_ms_(0),
      last_hb_tx_ms_(0),
      tx_offset_(0) {}

EpollTcpClient::~EpollTcpClient() {
    stop();
}

void EpollTcpClient::set_ack_callback(AckCallback cb) {
    ack_cb_ = cb;
}

void EpollTcpClient::set_remote_ctrl_callback(RemoteCtrlCallback cb) {
    ctrl_cb_ = cb;
}

uint64_t EpollTcpClient::steady_now_ms() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

bool EpollTcpClient::start() {
    if (running_.load()) {
        return true;
    }

    epfd_ = epoll_create1(EPOLL_CLOEXEC);
    if (epfd_ < 0) {
        GW_LOG_ERROR("epoll_create1 failed: %s", std::strerror(errno));
        return false;
    }

    wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeup_fd_ < 0) {
        GW_LOG_ERROR("eventfd failed: %s", std::strerror(errno));
        close(epfd_);
        epfd_ = -1;
        return false;
    }

    struct epoll_event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = wakeup_fd_;
    if (epoll_ctl(epfd_, EPOLL_CTL_ADD, wakeup_fd_, &ev) < 0) {
        GW_LOG_ERROR("epoll_ctl add wakeup_fd failed: %s", std::strerror(errno));
        close(wakeup_fd_);
        close(epfd_);
        wakeup_fd_ = -1;
        epfd_ = -1;
        return false;
    }

    running_.store(true);
    next_reconnect_ms_ = 0;  // 启动后立即尝试首次建连
    backoff_sec_ = kBackoffMinSec;
    net_thread_ = std::thread(&EpollTcpClient::run_loop, this);
    return true;
}

void EpollTcpClient::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    signal_wakeup();
    if (net_thread_.joinable()) {
        net_thread_.join();
    }
    close_socket("client shutdown");
    if (wakeup_fd_ >= 0) {
        close(wakeup_fd_);
        wakeup_fd_ = -1;
    }
    if (epfd_ >= 0) {
        close(epfd_);
        epfd_ = -1;
    }
}

void EpollTcpClient::signal_wakeup() {
    if (wakeup_fd_ < 0) {
        return;
    }
    const uint64_t one = 1;
    ssize_t n = write(wakeup_fd_, &one, sizeof(one));
    (void)n;
}

void EpollTcpClient::drain_wakeup_fd() {
    uint64_t val = 0;
    while (read(wakeup_fd_, &val, sizeof(val)) > 0) {
    }
}

bool EpollTcpClient::send_frame(uint8_t cmd, uint16_t seq, const std::string& payload) {
    if (!running_.load() || state_.load() != State::kConnected) {
        return false;
    }

    std::vector<uint8_t> encoded;
    if (!encode_frame(cmd, seq, payload, encoded)) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        if (tx_queue_.size() >= kMaxTxQueueFrames) {
            GW_LOG_WARN("tx_queue full (%zu), dropping frame seq=%u", tx_queue_.size(), seq);
            return false;
        }
        tx_queue_.push_back(encoded);
    }

    signal_wakeup();
    return true;
}

void EpollTcpClient::update_epoll_events(bool want_write) {
    if (sock_fd_ < 0 || epfd_ < 0) {
        return;
    }
    struct epoll_event ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.data.fd = sock_fd_;
    ev.events = EPOLLIN | EPOLLRDHUP | EPOLLERR;
    if (want_write) {
        ev.events |= EPOLLOUT;
    }
    epoll_ctl(epfd_, EPOLL_CTL_MOD, sock_fd_, &ev);
}

void EpollTcpClient::close_socket(const char* reason) {
    if (sock_fd_ >= 0) {
        if (epfd_ >= 0) {
            epoll_ctl(epfd_, EPOLL_CTL_DEL, sock_fd_, nullptr);
        }
        close(sock_fd_);
        sock_fd_ = -1;
    }

    const State prev = state_.exchange(State::kDisconnected);
    parser_.reset();

    {
        std::lock_guard<std::mutex> lock(tx_mutex_);
        tx_queue_.clear();
        tx_offset_ = 0;
    }

    if (prev != State::kDisconnected && running_.load()) {
        next_reconnect_ms_ = steady_now_ms() + static_cast<uint64_t>(backoff_sec_) * 1000ULL;
        GW_LOG_WARN("TCP disconnected (%s), retry in %ds", reason, backoff_sec_);
        backoff_sec_ = (backoff_sec_ * 2 > kBackoffMaxSec) ? kBackoffMaxSec : (backoff_sec_ * 2);
    }
}

void EpollTcpClient::begin_connect() {
    sock_fd_ = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (sock_fd_ < 0) {
        GW_LOG_ERROR("socket() failed: %s", std::strerror(errno));
        next_reconnect_ms_ = steady_now_ms() + static_cast<uint64_t>(backoff_sec_) * 1000ULL;
        return;
    }

    int flag = 1;
    setsockopt(sock_fd_, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    if (inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
        GW_LOG_ERROR("invalid server IP: %s", host_.c_str());
        close(sock_fd_);
        sock_fd_ = -1;
        next_reconnect_ms_ = steady_now_ms() + 10000ULL;
        return;
    }

    int ret = connect(sock_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    if (ret == 0) {
        // 本机回环可能同步立刻建连成功
        struct epoll_event ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.data.fd = sock_fd_;
        ev.events = EPOLLIN | EPOLLRDHUP | EPOLLERR;
        epoll_ctl(epfd_, EPOLL_CTL_ADD, sock_fd_, &ev);

        state_.store(State::kConnected);
        backoff_sec_ = kBackoffMinSec;
        last_rx_ms_ = steady_now_ms();
        last_hb_tx_ms_ = last_rx_ms_;
        GW_LOG_INFO("TCP connected immediately to %s:%u", host_.c_str(), port_);
        return;
    }

    if (errno == EINPROGRESS) {
        struct epoll_event ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.data.fd = sock_fd_;
        ev.events = EPOLLOUT | EPOLLRDHUP | EPOLLERR;
        epoll_ctl(epfd_, EPOLL_CTL_ADD, sock_fd_, &ev);

        state_.store(State::kConnecting);
        GW_LOG_INFO("TCP connecting to %s:%u ...", host_.c_str(), port_);
        return;
    }

    GW_LOG_WARN("connect(%s:%u) failed immediately: %s", host_.c_str(), port_,
                std::strerror(errno));
    state_.store(State::kConnecting);
    close_socket("connect failed");
}

void EpollTcpClient::handle_connect_event() {
    int so_err = 0;
    socklen_t len = sizeof(so_err);
    if (getsockopt(sock_fd_, SOL_SOCKET, SO_ERROR, &so_err, &len) < 0 || so_err != 0) {
        GW_LOG_WARN("non-blocking connect failed: %s",
                    (so_err != 0) ? std::strerror(so_err) : std::strerror(errno));
        close_socket("connect error");
        return;
    }

    state_.store(State::kConnected);
    backoff_sec_ = kBackoffMinSec;  // 建连成功，指数退避复位回 1s
    last_rx_ms_ = steady_now_ms();
    last_hb_tx_ms_ = last_rx_ms_;
    update_epoll_events(false);
    GW_LOG_INFO("TCP connected to %s:%u (backoff reset to 1s)", host_.c_str(), port_);
}

void EpollTcpClient::handle_read() {
    uint8_t buf[2048];
    std::vector<ProtoFrame> frames;

    while (true) {
        ssize_t n = recv(sock_fd_, buf, sizeof(buf), 0);
        if (n > 0) {
            last_rx_ms_ = steady_now_ms();
            parser_.feed(buf, static_cast<size_t>(n), frames);
        } else if (n == 0) {
            close_socket("peer closed");
            return;
        } else {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            close_socket(std::strerror(errno));
            return;
        }
    }

    if (!frames.empty()) {
        process_rx_frames(frames);
    }
}

void EpollTcpClient::process_rx_frames(const std::vector<ProtoFrame>& frames) {
    for (size_t i = 0; i < frames.size(); ++i) {
        const ProtoFrame& f = frames[i];
        if (f.cmd & kProtoAckFlag) {
            const uint8_t orig_cmd = static_cast<uint8_t>(f.cmd & ~kProtoAckFlag);
            if (ack_cb_) {
                ack_cb_(orig_cmd, f.seq);
            }
        } else if (f.cmd == kCmdRemoteCtrl) {
            GW_LOG_INFO("RX remote ctrl seq=%u payload='%s'", f.seq, f.payload_str().c_str());
            if (ctrl_cb_) {
                ctrl_cb_(f.seq, f.payload_str());
            }
        } else if (f.cmd == kCmdHeartbeat) {
            send_frame(static_cast<uint8_t>(kCmdHeartbeat | kProtoAckFlag), f.seq, "PONG");
        }
    }
}

void EpollTcpClient::handle_write() {
    std::lock_guard<std::mutex> lock(tx_mutex_);

    while (!tx_queue_.empty()) {
        const std::vector<uint8_t>& pkt = tx_queue_.front();
        const size_t remaining = pkt.size() - tx_offset_;
        ssize_t n = send(sock_fd_, pkt.data() + tx_offset_, remaining, MSG_NOSIGNAL);
        if (n > 0) {
            tx_offset_ += static_cast<size_t>(n);
            if (tx_offset_ >= pkt.size()) {
                tx_queue_.pop_front();
                tx_offset_ = 0;
            }
        } else {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 内核发送缓冲满，保持 EPOLLOUT 等待可写通知
                update_epoll_events(true);
                return;
            }
            // 解锁后由外部关闭（注意这里不能持 tx_mutex_ 调 close_socket 以免自死锁）
            break;
        }
    }

    if (tx_queue_.empty()) {
        // 关键：发空后立刻取消 EPOLLOUT，防止水平触发空转占满 CPU！
        update_epoll_events(false);
    }
}

void EpollTcpClient::run_loop() {
    GW_LOG_INFO("net_thread started (target=%s:%u)", host_.c_str(), port_);
    struct epoll_event events[8];

    while (running_.load()) {
        const uint64_t now = steady_now_ms();

        // 1. 断线重连状态机
        if (state_.load() == State::kDisconnected && now >= next_reconnect_ms_) {
            begin_connect();
        }

        // 2. 在线心跳保活与死链超时检测
        if (state_.load() == State::kConnected) {
            if (now - last_rx_ms_ >= kHeartbeatTimeoutMs) {
                close_socket("heartbeat timeout");
            } else if (now - last_hb_tx_ms_ >= kHeartbeatIntervalMs) {
                last_hb_tx_ms_ = now;
                send_frame(kCmdHeartbeat, next_seq(), "PING");
            }
        }

        int nfds = epoll_wait(epfd_, events, 8, 200);
        if (nfds < 0) {
            if (errno == EINTR) {
                continue;
            }
            GW_LOG_ERROR("epoll_wait failed: %s", std::strerror(errno));
            break;
        }

        for (int i = 0; i < nfds; ++i) {
            const int fd = events[i].data.fd;
            const uint32_t ev_mask = events[i].events;

            if (fd == wakeup_fd_) {
                drain_wakeup_fd();
                if (state_.load() == State::kConnected) {
                    handle_write();
                }
                continue;
            }

            if (fd == sock_fd_) {
                if (state_.load() == State::kConnecting) {
                    handle_connect_event();
                    continue;
                }
                if (ev_mask & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
                    close_socket("epoll err/hup");
                    continue;
                }
                if (ev_mask & EPOLLIN) {
                    handle_read();
                }
                if (sock_fd_ >= 0 && (ev_mask & EPOLLOUT)) {
                    handle_write();
                }
            }
        }
    }

    GW_LOG_INFO("net_thread exited");
}

}  // namespace gw