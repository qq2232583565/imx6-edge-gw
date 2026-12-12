#include "ring_buffer.h"
#include "telemetry.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

namespace {

void test_empty_timeout() {
    gw::RingBuffer<int> rb(4);
    int val = -1;
    assert(!rb.pop(val, 20));
    assert(val == -1);
    assert(rb.size() == 0);
    std::cout << "[PASS] test_empty_timeout\n";
}

void test_fifo_and_wraparound() {
    gw::RingBuffer<int> rb(4);
    for (int round = 0; round < 20; ++round) {
        assert(rb.push(round * 10 + 1));
        assert(rb.push(round * 10 + 2));
        assert(rb.push(round * 10 + 3));
        assert(rb.size() == 3);

        int v = 0;
        assert(rb.pop(v, 50) && v == round * 10 + 1);
        assert(rb.pop(v, 50) && v == round * 10 + 2);
        assert(rb.pop(v, 50) && v == round * 10 + 3);
        assert(rb.size() == 0);
    }
    assert(rb.dropped_count() == 0);
    std::cout << "[PASS] test_fifo_and_wraparound\n";
}

void test_drop_oldest_policy() {
    gw::RingBuffer<int> rb(3, true);
    for (int i = 1; i <= 5; ++i) {
        assert(rb.push(i));
    }
    assert(rb.size() == 3);
    assert(rb.dropped_count() == 2);

    int v = 0;
    assert(rb.pop(v, 50) && v == 3);
    assert(rb.pop(v, 50) && v == 4);
    assert(rb.pop(v, 50) && v == 5);
    assert(rb.size() == 0);
    std::cout << "[PASS] test_drop_oldest_policy\n";
}

void test_reject_new_policy() {
    gw::RingBuffer<int> rb(2, false);
    assert(rb.push(10));
    assert(rb.push(20));
    assert(!rb.push(30));  // 满队列应拒绝
    assert(rb.dropped_count() == 1);

    int v = 0;
    assert(rb.pop(v, 50) && v == 10);
    assert(rb.pop(v, 50) && v == 20);
    std::cout << "[PASS] test_reject_new_policy\n";
}

void test_stop_wakes_blocked_consumer() {
    gw::RingBuffer<int> rb(4);
    std::atomic<bool> woke_up(false);

    std::thread consumer([&]() {
        int v = 0;
        bool ok = rb.pop(v, -1);  // 无限阻塞等待
        assert(!ok);
        woke_up.store(true);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    assert(!woke_up.load());
    rb.stop();
    consumer.join();
    assert(woke_up.load());
    assert(!rb.push(99));  // 停止后禁止写入
    std::cout << "[PASS] test_stop_wakes_blocked_consumer\n";
}

void test_concurrent_stress_100k() {
    const int kProducers = 4;
    const int kPerProducer = 25000;
    const int kTotalItems = kProducers * kPerProducer;  // 100,000 帧
    const int kConsumers = 2;

    gw::RingBuffer<gw::TelemetryFrame> rb(256, false);
    std::atomic<uint64_t> produced_sum(0);
    std::atomic<uint64_t> consumed_sum(0);
    std::atomic<int> consumed_cnt(0);

    std::vector<std::thread> consumers;
    for (int c = 0; c < kConsumers; ++c) {
        consumers.emplace_back([&]() {
            gw::TelemetryFrame f;
            while (rb.pop(f, 100)) {
                consumed_sum.fetch_add(f.seq, std::memory_order_relaxed);
                consumed_cnt.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&, p]() {
            for (int i = 1; i <= kPerProducer; ++i) {
                gw::TelemetryFrame f;
                f.seq = static_cast<uint32_t>(p * kPerProducer + i);
                f.als = static_cast<uint16_t>(i & 0xFFFF);
                while (!rb.push(f)) {
                    std::this_thread::yield();
                }
                produced_sum.fetch_add(f.seq, std::memory_order_relaxed);
            }
        });
    }

    for (size_t i = 0; i < producers.size(); ++i) {
        producers[i].join();
    }
    rb.stop();  // 生产者全部结束后通知消费者排空退出
    for (size_t i = 0; i < consumers.size(); ++i) {
        consumers[i].join();
    }

    assert(consumed_cnt.load() == kTotalItems);
    assert(consumed_sum.load() == produced_sum.load());
    std::cout << "[PASS] test_concurrent_stress_100k (items=" << consumed_cnt.load()
              << ", checksum=" << consumed_sum.load() << ")\n";
}

}  // namespace

int main() {
    test_empty_timeout();
    test_fifo_and_wraparound();
    test_drop_oldest_policy();
    test_reject_new_policy();
    test_stop_wakes_blocked_consumer();
    test_concurrent_stress_100k();
    std::cout << "=== ALL RINGBUFFER TESTS PASSED ===\n";
    return 0;
}