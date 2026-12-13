#ifndef IMX6_EDGE_GW_OFFLINE_STORE_H_
#define IMX6_EDGE_GW_OFFLINE_STORE_H_

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace gw {

struct CachedRecord {
    int64_t id;
    uint8_t cmd;
    uint64_t created_ms;
    std::string payload;
};

class OfflineStore {
public:
    OfflineStore();
    ~OfflineStore();

    OfflineStore(const OfflineStore&) = delete;
    OfflineStore& operator=(const OfflineStore&) = delete;

    // 打开或创建数据库，开启 WAL 模式并准备预编译语句
    bool open(const std::string& db_path, size_t max_rows = 50000);
    void close();
    bool is_open() const;

    // 写入一条待补传帧；达到 max_rows 上限时自动 FIFO 淘汰最旧记录
    bool push(uint8_t cmd, uint64_t created_ms, const std::string& payload);

    // 按 id 升序（严格 FIFO）取出最旧的最多 limit 条记录
    std::vector<CachedRecord> fetch_oldest(size_t limit);

    // 删除单条已确认 ACK 的记录
    bool remove_by_id(int64_t id);

    // 在单个事务内批量删除多条已确认 ACK 的记录，返回实际删除条数
    size_t remove_batch(const std::vector<int64_t>& ids);

    // 手动触发一次被动 WAL Checkpoint，回收 WAL 日志体积
    bool checkpoint();

    // 查询当前生效的 journal_mode（主要用于自检和单元测试）
    std::string journal_mode();

    size_t count() const;
    uint64_t evicted_count() const;

private:
    bool exec_sql(const char* sql);
    bool prepare_statements();
    void finalize_statements();
    size_t query_row_count_locked();

    mutable std::mutex mutex_;
    sqlite3* db_;
    sqlite3_stmt* stmt_insert_;
    sqlite3_stmt* stmt_fetch_;
    sqlite3_stmt* stmt_delete_one_;
    sqlite3_stmt* stmt_evict_oldest_;

    size_t max_rows_;
    size_t row_count_;
    uint64_t evicted_count_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_OFFLINE_STORE_H_