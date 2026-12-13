#include "offline_store.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* kTestDb = "/tmp/test_gw_offline_store.db";

void cleanup_db_files(const std::string& path) {
    std::remove(path.c_str());
    std::remove((path + "-wal").c_str());
    std::remove((path + "-shm").c_str());
}

void test_wal_mode_enabled() {
    cleanup_db_files(kTestDb);
    gw::OfflineStore store;
    assert(store.open(kTestDb, 100));
    assert(store.is_open());
    const std::string mode = store.journal_mode();
    assert(mode == "wal" || mode == "WAL");
    store.close();
    assert(!store.is_open());
    std::cout << "[PASS] test_wal_mode_enabled (mode=" << mode << ")\n";
}

void test_fifo_push_fetch_and_remove() {
    cleanup_db_files(kTestDb);
    gw::OfflineStore store;
    assert(store.open(kTestDb, 100));

    for (int i = 1; i <= 5; ++i) {
        const uint8_t cmd = (i % 2 == 0) ? 0x03 : 0x02;
        const std::string payload = "{\"seq\":" + std::to_string(i) + "}";
        assert(store.push(cmd, static_cast<uint64_t>(1000 + i), payload));
    }
    assert(store.count() == 5);

    auto batch = store.fetch_oldest(3);
    assert(batch.size() == 3);
    assert(batch[0].payload == "{\"seq\":1}" && batch[0].cmd == 0x02);
    assert(batch[1].payload == "{\"seq\":2}" && batch[1].cmd == 0x03);
    assert(batch[2].payload == "{\"seq\":3}" && batch[2].cmd == 0x02);

    assert(store.remove_by_id(batch[0].id));
    assert(store.count() == 4);

    std::vector<int64_t> del_ids = {batch[1].id, batch[2].id};
    assert(store.remove_batch(del_ids) == 2);
    assert(store.count() == 2);

    auto rest = store.fetch_oldest(10);
    assert(rest.size() == 2);
    assert(rest[0].payload == "{\"seq\":4}");
    assert(rest[1].payload == "{\"seq\":5}");

    store.close();
    std::cout << "[PASS] test_fifo_push_fetch_and_remove\n";
}

void test_capacity_cap_fifo_eviction() {
    cleanup_db_files(kTestDb);
    gw::OfflineStore store;
    assert(store.open(kTestDb, 5));

    for (int i = 1; i <= 12; ++i) {
        assert(store.push(0x02, static_cast<uint64_t>(2000 + i), "frame-" + std::to_string(i)));
    }

    assert(store.count() == 5);
    assert(store.evicted_count() == 7);

    auto remain = store.fetch_oldest(10);
    assert(remain.size() == 5);
    assert(remain[0].payload == "frame-8");
    assert(remain[4].payload == "frame-12");

    store.close();
    std::cout << "[PASS] test_capacity_cap_fifo_eviction (evicted=7, oldest=frame-8)\n";
}

void test_persistence_across_reopen() {
    cleanup_db_files(kTestDb);
    {
        gw::OfflineStore store;
        assert(store.open(kTestDb, 50));
        assert(store.push(0x02, 1733300001, "{\"als\":120}"));
        assert(store.push(0x03, 1733300002, "ALS_LOW(10<80)"));
        assert(store.push(0x02, 1733300003, "{\"als\":210}"));
        assert(store.checkpoint());
        store.close();
    }

    // 模拟进程重启后重新打开同一个数据库文件
    {
        gw::OfflineStore store;
        assert(store.open(kTestDb, 50));
        assert(store.count() == 3);
        auto rows = store.fetch_oldest(10);
        assert(rows.size() == 3);
        assert(rows[0].payload == "{\"als\":120}");
        assert(rows[1].cmd == 0x03 && rows[1].payload == "ALS_LOW(10<80)");
        assert(rows[2].payload == "{\"als\":210}");
        store.close();
    }
    std::cout << "[PASS] test_persistence_across_reopen\n";
}

void test_batch_transaction_delete() {
    cleanup_db_files(kTestDb);
    gw::OfflineStore store;
    assert(store.open(kTestDb, 1000));

    for (int i = 0; i < 300; ++i) {
        assert(store.push(0x02, static_cast<uint64_t>(3000 + i), "bulk-" + std::to_string(i)));
    }
    assert(store.count() == 300);

    size_t drained = 0;
    while (true) {
        auto batch = store.fetch_oldest(50);
        if (batch.empty()) {
            break;
        }
        std::vector<int64_t> ids;
        ids.reserve(batch.size());
        for (size_t i = 0; i < batch.size(); ++i) {
            ids.push_back(batch[i].id);
        }
        drained += store.remove_batch(ids);
    }
    assert(drained == 300);
    assert(store.count() == 0);
    store.close();
    std::cout << "[PASS] test_batch_transaction_delete (drained=300)\n";
}

void test_multithread_producer_consumer() {
    cleanup_db_files(kTestDb);
    gw::OfflineStore store;
    assert(store.open(kTestDb, 2000));

    constexpr int kPerProducer = 100;
    std::atomic<int> producers_done(0);
    std::atomic<int> consumed(0);

    auto producer = [&](int pid) {
        for (int i = 0; i < kPerProducer; ++i) {
            assert(store.push(0x02, static_cast<uint64_t>(pid * 1000 + i),
                              "p" + std::to_string(pid) + "-" + std::to_string(i)));
        }
        producers_done.fetch_add(1);
    };

    std::thread p1(producer, 1);
    std::thread p2(producer, 2);

    std::thread consumer([&]() {
        while (producers_done.load() < 2 || store.count() > 0) {
            auto batch = store.fetch_oldest(20);
            if (batch.empty()) {
                std::this_thread::yield();
                continue;
            }
            std::vector<int64_t> ids;
            ids.reserve(batch.size());
            for (size_t i = 0; i < batch.size(); ++i) {
                ids.push_back(batch[i].id);
            }
            consumed.fetch_add(static_cast<int>(store.remove_batch(ids)));
        }
    });

    p1.join();
    p2.join();
    consumer.join();

    assert(consumed.load() == kPerProducer * 2);
    assert(store.count() == 0);
    store.close();
    cleanup_db_files(kTestDb);
    std::cout << "[PASS] test_multithread_producer_consumer (consumed=" << consumed.load() << ")\n";
}

}  // namespace

int main() {
    test_wal_mode_enabled();
    test_fifo_push_fetch_and_remove();
    test_capacity_cap_fifo_eviction();
    test_persistence_across_reopen();
    test_batch_transaction_delete();
    test_multithread_producer_consumer();
    std::cout << "=== ALL OFFLINE STORE TESTS PASSED ===\n";
    return 0;
}