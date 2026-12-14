#include "ipc_server.h"

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "logger.h"

namespace gw {

namespace {

constexpr size_t kMaxClients = 4;
constexpr size_t kMaxClientTxBuf = 8192;
constexpr size_t kMaxClientRxBuf = 2048;

}  // namespace

IpcServer::IpcServer(const std::string& sock_path)
    : sock_path_(sock_path),
      listen_fd_(-1),
      wakeup_fd_(-1),
      running_(false),
      client_count_(0),
      has_new_bcast_(false) {}

IpcServer::~IpcServer() {
    stop();
}

void IpcServer::set_command_callback(CommandCallback cb) {
    cmd_cb_ = cb;
}

bool IpcServer::start() {
    if (running_.load()) {
        return true;
    }

    ::unlink(sock_path_.c_str());

    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        GW_LOG_ERROR("IpcServer socket() failed: %s", std::strerror(errno));
        return false;
    }

    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (sock_path_.size() >= sizeof(addr.sun_path)) {
        GW_LOG_ERROR("IpcServer path too long: %s", sock_path_.c_str());
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    std::strncpy(addr.sun_path, sock_path_.c_str(), sizeof(addr.sun_path) - 1);

    if (::bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        GW_LOG_ERROR("IpcServer bind(%s) failed: %s", sock_path_.c_str(), std::strerror(errno));
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    ::chmod(sock_path_.c_str(), 0666);

    if (::listen(listen_fd_, 4) < 0) {
        GW_LOG_ERROR("IpcServer listen() failed: %s", std::strerror(errno));
        ::close(listen_fd_);
        ::unlink(sock_path_.c_str());
        listen_fd_ = -1;
        return false;
    }

    wakeup_fd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeup_fd_ < 0) {
        GW_LOG_ERROR("IpcServer eventfd() failed: %s", std::strerror(errno));
        ::close(listen_fd_);
        ::unlink(sock_path_.c_str());
        listen_fd_ = -1;
        return false;
    }

    running_.store(true);
    worker_ = std::thread(&IpcServer::run_loop, this);
    GW_LOG_INFO("IpcServer listening on unix:%s", sock_path_.c_str());
    return true;
}

void IpcServer::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    wakeup();
    if (worker_.joinable()) {
        worker_.join();
    }
    for (size_t i = 0; i < clients_.size(); ++i) {
        ::close(clients_[i].fd);
    }
    clients_.clear();
    client_count_.store(0);

    if (wakeup_fd_ >= 0) {
        ::close(wakeup_fd_);
        wakeup_fd_ = -1;
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    ::unlink(sock_path_.c_str());
}

void IpcServer::wakeup() {
    if (wakeup_fd_ < 0) {
        return;
    }
    const uint64_t one = 1;
    const ssize_t n = ::write(wakeup_fd_, &one, sizeof(one));
    (void)n;
}

void IpcServer::drain_wakeup() {
    uint64_t val = 0;
    while (::read(wakeup_fd_, &val, sizeof(val)) > 0) {
    }
}

void IpcServer::broadcast(const std::string& line) {
    if (!running_.load() || client_count_.load() == 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(bcast_mutex_);
        latest_bcast_ = line;
        if (latest_bcast_.empty() || latest_bcast_.back() != '\n') {
            latest_bcast_.push_back('\n');
        }
        has_new_bcast_ = true;
    }
    wakeup();
}

void IpcServer::accept_clients() {
    while (true) {
        const int cfd = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            break;
        }
        if (clients_.size() >= kMaxClients) {
            ::close(cfd);
            continue;
        }
        ClientConn conn;
        conn.fd = cfd;
        clients_.push_back(conn);
        client_count_.store(clients_.size());
        GW_LOG_INFO("IpcServer UI client connected (fd=%d, total=%zu)", cfd, clients_.size());
    }
}

void IpcServer::handle_client_read(ClientConn& cli, bool& closed) {
    char buf[512];
    while (true) {
        const ssize_t n = ::recv(cli.fd, buf, sizeof(buf), 0);
        if (n > 0) {
            if (cli.rx_buf.size() + static_cast<size_t>(n) > kMaxClientRxBuf) {
                cli.rx_buf.clear();
            }
            cli.rx_buf.append(buf, static_cast<size_t>(n));
            while (true) {
                const size_t nl = cli.rx_buf.find('\n');
                if (nl == std::string::npos) {
                    break;
                }
                std::string cmd = cli.rx_buf.substr(0, nl);
                cli.rx_buf.erase(0, nl + 1);
                if (!cmd.empty() && cmd.back() == '\r') {
                    cmd.pop_back();
                }
                if (!cmd.empty() && cmd_cb_) {
                    const std::string reply = cmd_cb_(cmd);
                    if (!reply.empty() && cli.tx_buf.size() < kMaxClientTxBuf) {
                        cli.tx_buf.append("{\"ack\":\"" + reply + "\"}\n");
                    }
                }
            }
        } else if (n == 0) {
            closed = true;
            return;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            if (errno == EINTR) {
                continue;
            }
            closed = true;
            return;
        }
    }
}

void IpcServer::handle_client_write(ClientConn& cli, bool& closed) {
    while (!cli.tx_buf.empty()) {
        const ssize_t n = ::send(cli.fd, cli.tx_buf.data(), cli.tx_buf.size(), MSG_NOSIGNAL);
        if (n > 0) {
            cli.tx_buf.erase(0, static_cast<size_t>(n));
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            closed = true;
            return;
        }
    }
}

void IpcServer::run_loop() {
    while (running_.load()) {
        // 取出最新快照分发给所有已连接 UI 客户端（慢客户端超限时丢弃旧帧防积压）
        std::string msg;
        {
            std::lock_guard<std::mutex> lock(bcast_mutex_);
            if (has_new_bcast_) {
                msg.swap(latest_bcast_);
                has_new_bcast_ = false;
            }
        }
        if (!msg.empty()) {
            for (size_t i = 0; i < clients_.size(); ++i) {
                if (clients_[i].tx_buf.size() > kMaxClientTxBuf) {
                    clients_[i].tx_buf.clear();
                }
                clients_[i].tx_buf.append(msg);
            }
        }

        std::vector<struct pollfd> pfds;
        pfds.reserve(2 + clients_.size());

        struct pollfd p_wake;
        p_wake.fd = wakeup_fd_;
        p_wake.events = POLLIN;
        p_wake.revents = 0;
        pfds.push_back(p_wake);

        struct pollfd p_listen;
        p_listen.fd = listen_fd_;
        p_listen.events = POLLIN;
        p_listen.revents = 0;
        pfds.push_back(p_listen);

        for (size_t i = 0; i < clients_.size(); ++i) {
            struct pollfd pc;
            pc.fd = clients_[i].fd;
            pc.events = POLLIN | (clients_[i].tx_buf.empty() ? 0 : POLLOUT);
            pc.revents = 0;
            pfds.push_back(pc);
        }

        const int ret = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 200);
        if (ret <= 0) {
            continue;
        }

        if (pfds[0].revents & POLLIN) {
            drain_wakeup();
        }
        if (pfds[1].revents & POLLIN) {
            accept_clients();
        }

        // 处理已有客户端读写（注意只遍历 poll 前已存在的数量）
        const size_t polled_clients = pfds.size() - 2;
        for (size_t idx = polled_clients; idx > 0; --idx) {
            const size_t ci = idx - 1;
            const short rev = pfds[2 + ci].revents;
            bool closed = false;
            if (rev & (POLLERR | POLLHUP | POLLNVAL)) {
                closed = true;
            } else {
                if (rev & POLLIN) {
                    handle_client_read(clients_[ci], closed);
                }
                if (!closed && ((rev & POLLOUT) || !clients_[ci].tx_buf.empty())) {
                    handle_client_write(clients_[ci], closed);
                }
            }
            if (closed) {
                GW_LOG_INFO("IpcServer UI client disconnected (fd=%d)", clients_[ci].fd);
                ::close(clients_[ci].fd);
                clients_.erase(clients_.begin() + static_cast<std::ptrdiff_t>(ci));
                client_count_.store(clients_.size());
            }
        }
    }
}

}  // namespace gw