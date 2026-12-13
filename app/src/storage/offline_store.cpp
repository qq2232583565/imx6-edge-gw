#include "offline_store.h"

#include <sqlite3.h>

#include <cstdio>

namespace gw {

OfflineStore::OfflineStore()
    : db_(nullptr),
      stmt_insert_(nullptr),
      stmt_fetch_(nullptr),
      stmt_delete_one_(nullptr),
      stmt_evict_oldest_(nullptr),
      max_rows_(50000),
      row_count_(0),
      evicted_count_(0) {}

OfflineStore::~OfflineStore() {
    close();
}

bool OfflineStore::exec_sql(const char* sql) {
    char* err_msg = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err_msg);
    if (rc != SQLITE_OK) {
        std::fprintf(stderr, "[OfflineStore] SQL error (%d): %s | sql=%s\n", rc,
                     err_msg ? err_msg : sqlite3_errmsg(db_), sql);
        if (err_msg) {
            sqlite3_free(err_msg);
        }
        return false;
    }
    return true;
}

bool OfflineStore::prepare_statements() {
    const char* kSqlInsert =
        "INSERT INTO offline_frames (cmd, created_ms, payload) VALUES (?1, ?2, ?3);";
    const char* kSqlFetch =
        "SELECT id, cmd, created_ms, payload FROM offline_frames ORDER BY id ASC LIMIT ?1;";
    const char* kSqlDeleteOne = "DELETE FROM offline_frames WHERE id = ?1;";
    const char* kSqlEvictOldest =
        "DELETE FROM offline_frames WHERE id IN "
        "(SELECT id FROM offline_frames ORDER BY id ASC LIMIT ?1);";

    if (sqlite3_prepare_v2(db_, kSqlInsert, -1, &stmt_insert_, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(db_, kSqlFetch, -1, &stmt_fetch_, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(db_, kSqlDeleteOne, -1, &stmt_delete_one_, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(db_, kSqlEvictOldest, -1, &stmt_evict_oldest_, nullptr) != SQLITE_OK) {
        std::fprintf(stderr, "[OfflineStore] prepare_v2 failed: %s\n", sqlite3_errmsg(db_));
        finalize_statements();
        return false;
    }
    return true;
}

void OfflineStore::finalize_statements() {
    if (stmt_insert_) {
        sqlite3_finalize(stmt_insert_);
        stmt_insert_ = nullptr;
    }
    if (stmt_fetch_) {
        sqlite3_finalize(stmt_fetch_);
        stmt_fetch_ = nullptr;
    }
    if (stmt_delete_one_) {
        sqlite3_finalize(stmt_delete_one_);
        stmt_delete_one_ = nullptr;
    }
    if (stmt_evict_oldest_) {
        sqlite3_finalize(stmt_evict_oldest_);
        stmt_evict_oldest_ = nullptr;
    }
}

size_t OfflineStore::query_row_count_locked() {
    sqlite3_stmt* stmt = nullptr;
    size_t total = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM offline_frames;", -1, &stmt, nullptr) ==
        SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const sqlite3_int64 val = sqlite3_column_int64(stmt, 0);
            if (val > 0) {
                total = static_cast<size_t>(val);
            }
        }
        sqlite3_finalize(stmt);
    }
    return total;
}

bool OfflineStore::open(const std::string& db_path, size_t max_rows) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        finalize_statements();
        sqlite3_close(db_);
        db_ = nullptr;
    }

    max_rows_ = (max_rows > 0) ? max_rows : 1;
    evicted_count_ = 0;

    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(db_path.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
        std::fprintf(stderr, "[OfflineStore] open(%s) failed: %s\n", db_path.c_str(),
                     db_ ? sqlite3_errmsg(db_) : "out of memory");
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    sqlite3_busy_timeout(db_, 3000);

    // 关键嵌入式调优：WAL 并发读写 + NORMAL 降低 eMMC 擦写放大 + 临时表放内存
    if (!exec_sql("PRAGMA journal_mode=WAL;") || !exec_sql("PRAGMA synchronous=NORMAL;") ||
        !exec_sql("PRAGMA temp_store=MEMORY;")) {
        sqlite3_close(db_);
        db_ = nullptr;
        return false;
    }

    const char* kCreateTable =
        "CREATE TABLE IF NOT EXISTS offline_frames ("
        "  id          INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  cmd         INTEGER NOT NULL,"
        "  created_ms  INTEGER NOT NULL,"
        "  payload     TEXT NOT NULL"
        ");";

    if (!exec_sql(kCreateTable) || !prepare_statements()) {
        sqlite3_close(db_);
        db_ = nullptr;
        return false;
    }

    row_count_ = query_row_count_locked();
    return true;
}

void OfflineStore::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) {
        return;
    }
    finalize_statements();
    const int rc = sqlite3_close(db_);
    if (rc != SQLITE_OK) {
        std::fprintf(stderr, "[OfflineStore] sqlite3_close warning (%d): %s\n", rc,
                     sqlite3_errmsg(db_));
    }
    db_ = nullptr;
    row_count_ = 0;
}

bool OfflineStore::is_open() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_ != nullptr;
}

bool OfflineStore::push(uint8_t cmd, uint64_t created_ms, const std::string& payload) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || !stmt_insert_ || !stmt_evict_oldest_) {
        return false;
    }

    const bool need_evict = (row_count_ >= max_rows_);
    if (need_evict) {
        if (!exec_sql("BEGIN IMMEDIATE;")) {
            return false;
        }
        const size_t to_evict = (row_count_ - max_rows_) + 1;
        sqlite3_reset(stmt_evict_oldest_);
        sqlite3_clear_bindings(stmt_evict_oldest_);
        sqlite3_bind_int64(stmt_evict_oldest_, 1, static_cast<sqlite3_int64>(to_evict));

        const int rc_evict = sqlite3_step(stmt_evict_oldest_);
        sqlite3_reset(stmt_evict_oldest_);
        if (rc_evict != SQLITE_DONE) {
            exec_sql("ROLLBACK;");
            return false;
        }
        const int deleted = sqlite3_changes(db_);
        if (deleted > 0) {
            const size_t del_cnt = static_cast<size_t>(deleted);
            row_count_ = (row_count_ > del_cnt) ? (row_count_ - del_cnt) : 0;
            evicted_count_ += del_cnt;
        }
    }

    sqlite3_reset(stmt_insert_);
    sqlite3_clear_bindings(stmt_insert_);
    sqlite3_bind_int(stmt_insert_, 1, static_cast<int>(cmd));
    sqlite3_bind_int64(stmt_insert_, 2, static_cast<sqlite3_int64>(created_ms));
    sqlite3_bind_text(stmt_insert_, 3, payload.c_str(), static_cast<int>(payload.size()),
                      SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt_insert_);
    sqlite3_reset(stmt_insert_);
    if (rc != SQLITE_DONE) {
        if (need_evict) {
            exec_sql("ROLLBACK;");
            row_count_ = query_row_count_locked();
        }
        return false;
    }

    if (need_evict) {
        if (!exec_sql("COMMIT;")) {
            exec_sql("ROLLBACK;");
            row_count_ = query_row_count_locked();
            return false;
        }
    }

    ++row_count_;
    return true;
}

std::vector<CachedRecord> OfflineStore::fetch_oldest(size_t limit) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CachedRecord> out;
    if (!db_ || !stmt_fetch_ || limit == 0) {
        return out;
    }

    out.reserve(limit);
    sqlite3_reset(stmt_fetch_);
    sqlite3_clear_bindings(stmt_fetch_);
    sqlite3_bind_int64(stmt_fetch_, 1, static_cast<sqlite3_int64>(limit));

    while (sqlite3_step(stmt_fetch_) == SQLITE_ROW) {
        CachedRecord rec;
        rec.id = static_cast<int64_t>(sqlite3_column_int64(stmt_fetch_, 0));
        rec.cmd = static_cast<uint8_t>(sqlite3_column_int(stmt_fetch_, 1));
        rec.created_ms = static_cast<uint64_t>(sqlite3_column_int64(stmt_fetch_, 2));

        const unsigned char* text = sqlite3_column_text(stmt_fetch_, 3);
        const int bytes = sqlite3_column_bytes(stmt_fetch_, 3);
        if (text && bytes > 0) {
            rec.payload.assign(reinterpret_cast<const char*>(text), static_cast<size_t>(bytes));
        }
        out.push_back(rec);
    }

    sqlite3_reset(stmt_fetch_);
    return out;
}

bool OfflineStore::remove_by_id(int64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || !stmt_delete_one_) {
        return false;
    }

    sqlite3_reset(stmt_delete_one_);
    sqlite3_clear_bindings(stmt_delete_one_);
    sqlite3_bind_int64(stmt_delete_one_, 1, static_cast<sqlite3_int64>(id));

    const int rc = sqlite3_step(stmt_delete_one_);
    sqlite3_reset(stmt_delete_one_);
    if (rc != SQLITE_DONE) {
        return false;
    }

    const int deleted = sqlite3_changes(db_);
    if (deleted > 0) {
        const size_t del_cnt = static_cast<size_t>(deleted);
        row_count_ = (row_count_ > del_cnt) ? (row_count_ - del_cnt) : 0;
        return true;
    }
    return false;
}

size_t OfflineStore::remove_batch(const std::vector<int64_t>& ids) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || !stmt_delete_one_ || ids.empty()) {
        return 0;
    }

    if (!exec_sql("BEGIN IMMEDIATE;")) {
        return 0;
    }

    size_t total_deleted = 0;
    for (size_t i = 0; i < ids.size(); ++i) {
        sqlite3_reset(stmt_delete_one_);
        sqlite3_clear_bindings(stmt_delete_one_);
        sqlite3_bind_int64(stmt_delete_one_, 1, static_cast<sqlite3_int64>(ids[i]));
        if (sqlite3_step(stmt_delete_one_) != SQLITE_DONE) {
            sqlite3_reset(stmt_delete_one_);
            exec_sql("ROLLBACK;");
            row_count_ = query_row_count_locked();
            return 0;
        }
        const int changed = sqlite3_changes(db_);
        if (changed > 0) {
            total_deleted += static_cast<size_t>(changed);
        }
    }
    sqlite3_reset(stmt_delete_one_);

    if (!exec_sql("COMMIT;")) {
        exec_sql("ROLLBACK;");
        row_count_ = query_row_count_locked();
        return 0;
    }

    row_count_ = (row_count_ > total_deleted) ? (row_count_ - total_deleted) : 0;
    return total_deleted;
}

bool OfflineStore::checkpoint() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) {
        return false;
    }
    int log_frames = 0;
    int ckpt_frames = 0;
    const int rc = sqlite3_wal_checkpoint_v2(db_, nullptr, SQLITE_CHECKPOINT_PASSIVE, &log_frames,
                                             &ckpt_frames);
    return rc == SQLITE_OK;
}

std::string OfflineStore::journal_mode() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) {
        return "";
    }
    sqlite3_stmt* stmt = nullptr;
    std::string mode;
    if (sqlite3_prepare_v2(db_, "PRAGMA journal_mode;", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* text = sqlite3_column_text(stmt, 0);
            if (text) {
                mode = reinterpret_cast<const char*>(text);
            }
        }
        sqlite3_finalize(stmt);
    }
    return mode;
}

size_t OfflineStore::count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return row_count_;
}

uint64_t OfflineStore::evicted_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return evicted_count_;
}

}  // namespace gw