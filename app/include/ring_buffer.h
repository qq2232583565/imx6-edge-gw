#ifndef IMX6_EDGE_GW_RING_BUFFER_H_
#define IMX6_EDGE_GW_RING_BUFFER_H_

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace gw {

template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity, bool drop_oldest = true)
        : buf_(capacity == 0 ? 1 : capacity),
          capacity_(capacity == 0 ? 1 : capacity),
          head_(0),
          tail_(0),
          count_(0),
          dropped_count_(0),
          drop_oldest_(drop_oldest),
          stopped_(false) {}

    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;

    // 写入一帧：若队列已停止返回 false；若已满且开启 drop_oldest 则覆盖最旧帧
    bool push(const T& item) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_) {
            return false;
        }

        if (count_ == capacity_) {
            if (!drop_oldest_) {
                ++dropped_count_;
                return false;
            }
            buf_[tail_] = item;
            head_ = (head_ + 1) % capacity_;
            tail_ = (tail_ + 1) % capacity_;
            ++dropped_count_;
        } else {
            buf_[tail_] = item;
            tail_ = (tail_ + 1) % capacity_;
            ++count_;
        }

        // 先释放锁再通知消费者，减少消费者被唤醒后再次阻塞等锁的开销
        lock.unlock();
        not_empty_cv_.notify_one();
        return true;
    }

    // 阻塞读取一帧：timeout_ms < 0 无限等待，>= 0 超时等待；收到数据返回 true，超时或停止且空返回
    // false
    bool pop(T& out, int timeout_ms = -1) {
        std::unique_lock<std::mutex> lock(mutex_);
        auto has_data_or_stopped = [this]() { return count_ > 0 || stopped_; };

        if (timeout_ms < 0) {
            not_empty_cv_.wait(lock, has_data_or_stopped);
        } else {
            if (!not_empty_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                        has_data_or_stopped)) {
                return false;
            }
        }

        if (count_ == 0) {
            return false;  // stopped_ == true 且已排空
        }

        out = buf_[head_];
        head_ = (head_ + 1) % capacity_;
        --count_;
        return true;
    }

    // 优雅停止：唤醒全部阻塞等待的消费者线程
    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopped_ = true;
        }
        not_empty_cv_.notify_all();
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return count_;
    }

    size_t capacity() const {
        return capacity_;
    }

    uint64_t dropped_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return dropped_count_;
    }

    bool is_stopped() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return stopped_;
    }

private:
    std::vector<T> buf_;
    const size_t capacity_;
    size_t head_;
    size_t tail_;
    size_t count_;
    uint64_t dropped_count_;
    const bool drop_oldest_;
    bool stopped_;

    mutable std::mutex mutex_;
    std::condition_variable not_empty_cv_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_RING_BUFFER_H_