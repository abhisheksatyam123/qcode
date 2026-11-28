#include <qcode/core/perf.h>
#include <qcode/session/session_store.h>
#include "session_db_internal.h"

#include <uuid.h>
#include <climits>
#include <deque>
#include <unordered_map>
#include <cstdlib>
#include <random>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <thread>
#include <algorithm>
#include <iostream>
#include <filesystem>
#include <cctype>
#include <mutex>
#include <set>

#include <qcode/core/message.h>
#include <qcode/ui/chat_state.h>
#include <nlohmann/json.hpp>

// Newest message time for the outer `sessions` row: one index seek on
// idx_messages_session_created (min/max optimization).
#define LAST_MSG_TIME_SQL \
    "(SELECT MAX(created_at) FROM messages WHERE session_id = sessions.id)"

// Column list read by read_session_info_row(), in its column order.
#define SESSION_INFO_COLUMNS_SQL                                              \
    "sessions.id, sessions.title, COALESCE(sessions.workspace, ''), "          \
    "COALESCE(sessions.provider, ''), COALESCE(sessions.model, ''), "          \
    "COALESCE(" LAST_MSG_TIME_SQL ", sessions.created_at) AS last_active, "    \
    "(SELECT COUNT(*) FROM messages WHERE session_id = sessions.id), "         \
    "COALESCE(sessions.parent_session_id, ''), "                               \
    "COALESCE(sessions.agent_mode, ''), COALESCE(sessions.reasoning_mode, '')"

namespace qcode {
namespace session {

namespace {
// The newest message id this process has loaded or written for each session, per
// database file. An overwrite is allowed only if the database still ends at that
// id, which means no other process has written since this process last looked.
std::mutex g_seen_mutex;
std::unordered_map<std::string, long long> g_seen_last_id;

std::string seen_key(const std::string& session_id) {
    return get_db_path() + '\n' + session_id;
}
void remember_seen_last_id(const std::string& session_id, long long id) {
    std::lock_guard<std::mutex> lock(g_seen_mutex);
    g_seen_last_id[seen_key(session_id)] = id;
}
bool seen_last_id(const std::string& session_id, long long& out) {
    std::lock_guard<std::mutex> lock(g_seen_mutex);
    auto it = g_seen_last_id.find(seen_key(session_id));
    if (it == g_seen_last_id.end()) return false;
    out = it->second;
    return true;
}
long long last_message_id(sqlite3* db, const std::string& session_id) {
    long long id = 0;
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, "SELECT COALESCE(MAX(id), 0) FROM messages WHERE session_id = ?;", &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) id = sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
    }
    return id;
}
}  // namespace

class MessageWriterConnection final {
public:
    MessageWriterConnection() = default;

    ~MessageWriterConnection() {
        if (insert_) sqlite3_finalize(insert_);
        if (db_) sqlite3_close(db_);
    }

    MessageWriterConnection(const MessageWriterConnection&) = delete;
    MessageWriterConnection& operator=(const MessageWriterConnection&) = delete;

    // Returns false when the row could not be written now. A row that failed on
    // busy/locked stays queued and is retried, in order, before the next write.
    // Other failures (for example a constraint error) drop only that row.
    bool write(const std::string& session_id, const std::string& sender,
               const std::string& content, long long created_at) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string expected_path = get_db_path();
        if (db_ && current_path_ != expected_path) {
            if (insert_) { sqlite3_finalize(insert_); insert_ = nullptr; }
            sqlite3_close(db_);
            db_ = nullptr;
        }
        if (!db_) {
            std::string actual_path;
            db_ = open_database(actual_path);
            if (!db_) {
                enqueue_pending(session_id, sender, content, created_at);
                return false;
            }
            current_path_ = expected_path;
            // 10s (was 2s): parallel subagents writing large tool results
            // used to hit SQLITE_BUSY and silently DROP messages. Matches
            // the internal-db handle timeout (session_db_internal.h).
            sqlite3_busy_timeout(db_, 10000);
            constexpr auto kInsertSql =
                "INSERT INTO messages (session_id, sender, content, created_at) "
                "VALUES (?, ?, ?, ?);";
            if (!prepare_stmt(db_, kInsertSql, &insert_)) {
                sqlite3_close(db_);
                db_ = nullptr;
                enqueue_pending(session_id, sender, content, created_at);
                return false;
            }
        }
        if (!insert_) return false;
        enqueue_pending(session_id, sender, content, created_at);
        while (!pending_.empty()) {
            const int rc = insert_row(pending_.front());
            if (rc == SQLITE_DONE) {
                remember_seen_last_id(pending_.front().session_id,
                                      sqlite3_last_insert_rowid(db_));
                pending_.pop_front();
                continue;
            }
            if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) break;  // keep, retry later
            LOG_ERROR("SQLite: message insert dropped for session '{}' (sender '{}') rc={}: {}",
                      pending_.front().session_id, pending_.front().sender, rc,
                      sqlite3_errmsg(db_));
            pending_.pop_front();
        }
        if (!pending_.empty()) {
            LOG_ERROR("SQLite: {} message(s) still pending after busy retries", pending_.size());
            return false;
        }
        return true;
    }

private:
    struct PendingRow {
        std::string session_id;
        std::string sender;
        std::string content;
        long long created_at = 0;
    };
    // Bounded so a database that stays locked cannot grow memory without limit.
    static constexpr size_t kMaxPending = 512;

    void enqueue_pending(const std::string& session_id, const std::string& sender,
                         const std::string& content, long long created_at) {
        if (pending_.size() >= kMaxPending) {
            LOG_ERROR("SQLite: pending message queue full; dropping oldest row (session '{}')",
                      pending_.front().session_id);
            pending_.pop_front();
        }
        pending_.push_back(PendingRow{session_id, sender, content, created_at});
    }

    // Binds and steps one row. Returns the final sqlite3_step result.
    int insert_row(const PendingRow& row) {
        int rc = SQLITE_ERROR;
        for (int attempt = 0; attempt < 3; ++attempt) {
            sqlite3_reset(insert_);
            sqlite3_clear_bindings(insert_);
            sqlite3_bind_text(insert_, 1, row.session_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(insert_, 2, row.sender.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(insert_, 3, row.content.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(insert_, 4, row.created_at);
            rc = sqlite3_step(insert_);
            if (rc != SQLITE_BUSY && rc != SQLITE_LOCKED) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        sqlite3_reset(insert_);
        return rc;
    }

    sqlite3* db_ = nullptr;
    std::string current_path_;
    sqlite3_stmt* insert_ = nullptr;
    std::deque<PendingRow> pending_;
    std::mutex mutex_;
};

static std::string generate_uuid() {
    // Thread-safe RFC 4122 v4 UUID via the vendored stduuid library. The previous
    // hand-rolled generator shared a single mt19937 across threads without locking.
    static thread_local std::mt19937 engine{std::random_device{}()};
    static thread_local uuids::uuid_random_generator gen{engine};
    return uuids::to_string(gen());
}

// Runs one schema statement inside the migration transaction. A duplicate
// column means an earlier step (or an older build) already added it, which is
// expected for the ALTERs below, so it counts as success. Any other error
// fails the whole migration, which is then rolled back.
static bool migration_step(sqlite3* db, const char* sql) {
    char* err = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &err) == SQLITE_OK) {
        sqlite3_free(err);
        return true;
    }
    const std::string msg = err ? err : "unknown error";
    sqlite3_free(err);
    if (msg.find("duplicate column name") != std::string::npos) return true;
    LOG_ERROR("SQLite: schema migration step failed: {} ({})", msg, sql);
    return false;
}

static bool run_migrations(sqlite3* db) {
    // Runs inside the transaction opened by init_database(), so this read sees
    // the same state the steps below act on.
    int user_version = 0;
    {
        sqlite3_stmt* vstmt = nullptr;
        if (sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &vstmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(vstmt) == SQLITE_ROW) user_version = sqlite3_column_int(vstmt, 0);
            sqlite3_finalize(vstmt);
        }
    }
    const int kSchemaVersion = 5;
    if (user_version < 3) {
        const char* schema_sessions =
            "CREATE TABLE IF NOT EXISTS sessions ("
            "  id TEXT PRIMARY KEY,"
            "  title TEXT,"
            "  provider TEXT,"
            "  model TEXT,"
            "  created_at INTEGER,"
            "  workspace TEXT DEFAULT '',"
            "  parent_session_id TEXT DEFAULT ''"
            ");";
        if (!migration_step(db, schema_sessions)) return false;

        const char* schema_messages =
            "CREATE TABLE IF NOT EXISTS messages ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  session_id TEXT,"
            "  sender TEXT,"
            "  content TEXT,"
            "  created_at INTEGER,"
            "  FOREIGN KEY(session_id) REFERENCES sessions(id) ON DELETE CASCADE"
            ");";
        if (!migration_step(db, schema_messages)) return false;

        if (!migration_step(db, "PRAGMA user_version = 1;")) return false;
    }

    // ── Migration v1 → v2: add workspace column ──
    if (user_version < 2) {
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN workspace TEXT DEFAULT '';")) return false;
        if (!migration_step(db, "PRAGMA user_version = 2;")) return false;
    }

    // ── Migration v2 → v3: add model_capabilities and model_runtime_stats tables ──
    if (user_version < 3) {
        const char* schema_cap =
            "CREATE TABLE IF NOT EXISTS model_capabilities ("
            "  model_id TEXT PRIMARY KEY,"
            "  provider TEXT NOT NULL,"
            "  model_name TEXT NOT NULL,"
            "  architecture_info TEXT DEFAULT '',"
            "  context_window INTEGER DEFAULT 0,"
            "  output_limit INTEGER DEFAULT 0,"
            "  tool_call_supported INTEGER DEFAULT 1,"
            "  multi_turn_reliable INTEGER DEFAULT 1,"
            "  verified_benchmark TEXT DEFAULT '',"
            "  recommended_for TEXT DEFAULT ''"
            ");";
        if (!migration_step(db, schema_cap)) return false;

        const char* schema_rt =
            "CREATE TABLE IF NOT EXISTS model_runtime_stats ("
            "  model_id TEXT PRIMARY KEY,"
            "  total_turns INTEGER DEFAULT 0,"
            "  successful_turns INTEGER DEFAULT 0,"
            "  failed_turns INTEGER DEFAULT 0,"
            "  tool_loop_failures INTEGER DEFAULT 0,"
            "  avg_latency_ms REAL DEFAULT 0.0,"
            "  positive_feedback_count INTEGER DEFAULT 0,"
            "  negative_feedback_count INTEGER DEFAULT 0,"
            "  last_used INTEGER DEFAULT 0"
            ");";
        if (!migration_step(db, schema_rt)) return false;
        if (!migration_step(db, "PRAGMA user_version = 3;")) return false;
    }

    // ── Migration v3 → v4: study buddy tables ──
    if (user_version < 4) {
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS study_courses ("
            "  id TEXT PRIMARY KEY,"
            "  title TEXT NOT NULL,"
            "  root_path TEXT NOT NULL,"
            "  created_at INTEGER"
            ");")) return false;
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS study_chapters ("
            "  id TEXT PRIMARY KEY,"
            "  course_id TEXT NOT NULL,"
            "  slug TEXT NOT NULL,"
            "  title TEXT NOT NULL,"
            "  path TEXT NOT NULL,"
            "  order_index INTEGER DEFAULT 0,"
            "  FOREIGN KEY(course_id) REFERENCES study_courses(id) ON DELETE CASCADE"
            ");")) return false;
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS study_topics ("
            "  id TEXT PRIMARY KEY,"
            "  chapter_id TEXT NOT NULL,"
            "  name TEXT NOT NULL,"
            "  mastery REAL DEFAULT 0,"
            "  last_seen_at INTEGER DEFAULT 0,"
            "  FOREIGN KEY(chapter_id) REFERENCES study_chapters(id) ON DELETE CASCADE"
            ");")) return false;
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS study_questions ("
            "  id TEXT PRIMARY KEY,"
            "  chapter_id TEXT NOT NULL,"
            "  topic_id TEXT,"
            "  type TEXT NOT NULL,"
            "  prompt_html TEXT NOT NULL,"
            "  choices_json TEXT DEFAULT '[]',"
            "  answer_key TEXT DEFAULT '',"
            "  difficulty INTEGER DEFAULT 1,"
            "  FOREIGN KEY(chapter_id) REFERENCES study_chapters(id) ON DELETE CASCADE,"
            "  FOREIGN KEY(topic_id) REFERENCES study_topics(id) ON DELETE SET NULL"
            ");")) return false;
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS study_attempts ("
            "  id TEXT PRIMARY KEY,"
            "  question_id TEXT NOT NULL,"
            "  student_answer TEXT,"
            "  correct INTEGER DEFAULT 0,"
            "  score REAL DEFAULT 0,"
            "  feedback TEXT DEFAULT '',"
            "  created_at INTEGER,"
            "  FOREIGN KEY(question_id) REFERENCES study_questions(id) ON DELETE CASCADE"
            ");")) return false;
        if (!migration_step(db, "PRAGMA user_version = 4;")) return false;
        (void)kSchemaVersion;
    }

    // ── Migration v4 → v5: persist cumulative token counts on sessions ──
    if (user_version < 5) {
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN prompt_tokens INTEGER DEFAULT 0;")) return false;
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN completion_tokens INTEGER DEFAULT 0;")) return false;
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN total_tokens INTEGER DEFAULT 0;")) return false;
        if (!migration_step(db, "PRAGMA user_version = 5;")) return false;
    }

    // ── Migration v5 → v6: persisted per-session prompt queue ──
    if (user_version < 6) {
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS queued_prompts ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  session_id TEXT,"
            "  content TEXT,"
            "  created_at INTEGER,"
            "  FOREIGN KEY(session_id) REFERENCES sessions(id) ON DELETE CASCADE"
            ");")) return false;
        if (!migration_step(db, "PRAGMA user_version = 6;")) return false;
    }

    // ── Migration v6 → v7: persist agent/reasoning mode per session ──
    if (user_version < 7) {
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN agent_mode TEXT DEFAULT '';")) return false;
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN reasoning_mode TEXT DEFAULT '';")) return false;
        if (!migration_step(db, "PRAGMA user_version = 7;")) return false;
    }

    // ── Migration v7 → v8: track parent session ID for subagents ──
    if (user_version < 8) {
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN parent_session_id TEXT DEFAULT '';")) return false;
        if (!migration_step(db, "PRAGMA user_version = 8;")) return false;
    }

    // ── Migration v8 → v9: persona column (unused since personas were removed; kept for schema history) ──
    if (user_version < 9) {
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN persona TEXT DEFAULT '';")) return false;
        if (!migration_step(db, "PRAGMA user_version = 9;")) return false;
    }

    // ── Migration v9 → v10: subagent_runs (unused since the router was removed; kept for schema history) ──
    // No foreign keys: runs are learning data and outlive their sessions.
    if (user_version < 10) {
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS subagent_runs ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  task_id TEXT NOT NULL,"
            "  attempt INTEGER NOT NULL,"
            "  parent_session_id TEXT DEFAULT '',"
            "  provider TEXT,"
            "  model TEXT,"
            "  mode TEXT,"
            "  difficulty TEXT,"
            "  outcome TEXT,"
            "  error TEXT DEFAULT '',"
            "  latency_ms REAL DEFAULT 0,"
            "  started_at INTEGER,"
            "  rating INTEGER,"
            "  rating_note TEXT DEFAULT '',"
            "  quality REAL DEFAULT -1,"
            "  UNIQUE(task_id, attempt)"
            ");")) return false;
        // UNIQUE(task_id, attempt) already indexes lookups by task_id.
        if (!migration_step(db, "CREATE INDEX IF NOT EXISTS idx_subagent_runs_parent "
            "ON subagent_runs(parent_session_id, started_at);")) return false;
        if (!migration_step(db, "CREATE TABLE IF NOT EXISTS subagent_arms ("
            "  key TEXT PRIMARY KEY,"
            "  alpha REAL DEFAULT 0,"
            "  beta REAL DEFAULT 0,"
            "  runs INTEGER DEFAULT 0,"
            "  failures INTEGER DEFAULT 0,"
            "  rated INTEGER DEFAULT 0,"
            "  rating_sum REAL DEFAULT 0,"
            "  latency_ms REAL DEFAULT 0,"
            "  cooldown_until INTEGER DEFAULT 0,"
            "  consecutive_transient INTEGER DEFAULT 0,"
            "  updated_at INTEGER DEFAULT 0"
            ");")) return false;
        if (!migration_step(db, "PRAGMA user_version = 10;")) return false;
    }

    // ── Migration v10 → v11: per-session model-call aggregate (usage_stats.h) ──
    if (user_version < 11) {
        if (!migration_step(db, "ALTER TABLE sessions ADD COLUMN usage_stats TEXT DEFAULT '';")) return false;
        if (!migration_step(db, "PRAGMA user_version = 11;")) return false;
    }

    // Ensure performance indexes exist on messages and sessions
    if (!migration_step(db, "CREATE INDEX IF NOT EXISTS idx_messages_session_created ON messages(session_id, created_at);")) return false;
    // Superseded by idx_messages_session_created (leading column is session_id).
    if (!migration_step(db, "DROP INDEX IF EXISTS idx_messages_session_id;")) return false;
    if (!migration_step(db, "CREATE INDEX IF NOT EXISTS idx_sessions_parent ON sessions(parent_session_id);")) return false;

    return true;
}

void init_database() {
    PERF_SCOPE("init_database");
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    // The TUI and the server can open the same file at once. BEGIN IMMEDIATE takes
    // the write lock first, so one process migrates and the other waits, then
    // sees the finished schema. Either the whole migration commits or none of it.
    if (!migration_step(db, "BEGIN IMMEDIATE;")) {
        LOG_ERROR("SQLite: could not start schema migration (database busy?)");
        return;
    }
    if (!run_migrations(db) || !migration_step(db, "COMMIT;")) {
        LOG_ERROR("SQLite: schema migration rolled back");
        if (!sqlite3_get_autocommit(db)) sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
        return;
    }

    LOG_INFO("SQLite: database opened successfully at {}", get_db_path());
}

std::string create_new_session(const std::string& provider, const std::string& model,
                               const std::string& workspace,
                               const std::string& custom_id) {
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return "";
    }

    // Always use a UUID primary key. custom_id is the optional display title.
    const std::string final_id = generate_uuid();
    std::string title =
        custom_id.empty() ? ("Session - " + model) : custom_id;
    if (!custom_id.empty()) {
        std::string base_title = custom_id;
        int counter = 1;
        while (true) {
            const char* check_sql = "SELECT COUNT(*) FROM sessions WHERE title = ?;";
            sqlite3_stmt* check_stmt = nullptr;
            int count = 0;
            if (prepare_stmt(db, check_sql, &check_stmt)) {
                sqlite3_bind_text(check_stmt, 1, title.c_str(), -1, SQLITE_STATIC);
                if (sqlite3_step(check_stmt) == SQLITE_ROW) {
                    count = sqlite3_column_int(check_stmt, 0);
                }
                sqlite3_finalize(check_stmt);
            }
            if (count == 0) {
                break;
            }
            title = base_title + " (" + std::to_string(counter++) + ")";
        }
    }

    auto now = std::chrono::system_clock::now();
    long long created_at = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();

    const char* sql = "INSERT INTO sessions (id, title, provider, model, created_at, workspace) VALUES (?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, final_id.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, title.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, provider.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 4, model.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 5, created_at);
        sqlite3_bind_text(stmt, 6, workspace.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

    return final_id;
}

std::string get_last_active_session() {
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return "";
    }

    std::string uuid = "";
    const char* sql =
        "SELECT sessions.id "
        "FROM sessions "
        "WHERE COALESCE(sessions.agent_mode, '') != 'subagent' "
        "  AND sessions.id NOT LIKE 'ses_%' "
        "ORDER BY COALESCE(" LAST_MSG_TIME_SQL ", sessions.created_at) DESC "
        "LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* val = sqlite3_column_text(stmt, 0);
            if (val) uuid = reinterpret_cast<const char*>(val);
        }
        sqlite3_finalize(stmt);
    }

    return uuid;
}

bool is_valid_session_id(const std::string& id) {
    if (id.empty() || id.size() > 255) return false;
    for (char c : id) {
        if (c == '/' || c == '\\' || c == '?' || c == '#' || c == '%' || c == '*' ||
            static_cast<unsigned char>(c) < 32 || c == 127) {
            return false;
        }
    }
    return true;
}

bool session_exists(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return false;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return false;
    const char* sql = "SELECT 1 FROM sessions WHERE id = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
    bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
    sqlite3_finalize(stmt);
    return exists;
}

void ensure_session_row(const std::string& id,
                        const std::string& title,
                        const std::string& provider,
                        const std::string& model,
                        const std::string& workspace,
                        const std::string& parent_session_id) {
    if (id.empty() || !is_valid_session_id(id)) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    const char* check_sql = "SELECT COALESCE(parent_session_id, '') FROM sessions WHERE id = ? LIMIT 1;";
    sqlite3_stmt* check_stmt = nullptr;
    bool exists = false;
    std::string existing_parent;
    if (prepare_stmt(db, check_sql, &check_stmt)) {
        sqlite3_bind_text(check_stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(check_stmt) == SQLITE_ROW) {
            exists = true;
            const auto* p = sqlite3_column_text(check_stmt, 0);
            if (p) existing_parent = reinterpret_cast<const char*>(p);
        }
        sqlite3_finalize(check_stmt);
    }
    if (exists) {
        if (!parent_session_id.empty() && existing_parent.empty()) {
            sqlite3_stmt* upd_stmt = nullptr;
            if (prepare_stmt(db, "UPDATE sessions SET parent_session_id = ? WHERE id = ?;", &upd_stmt)) {
                sqlite3_bind_text(upd_stmt, 1, parent_session_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(upd_stmt, 2, id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(upd_stmt);
                sqlite3_finalize(upd_stmt);
            }
        }
        return;
    }

    auto now = std::chrono::system_clock::now();
    long long created_at = std::chrono::duration_cast<std::chrono::seconds>(
                               now.time_since_epoch())
                               .count();
    std::string use_title = title.empty() ? ("Subagent " + id) : title;
    const char* sql =
        "INSERT INTO sessions (id, title, provider, model, created_at, workspace, agent_mode, parent_session_id) "
        "VALUES (?, ?, ?, ?, ?, ?, 'subagent', ?);";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, use_title.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, provider.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 4, model.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 5, created_at);
        sqlite3_bind_text(stmt, 6, workspace.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 7, parent_session_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}


std::string encode_reasoning_row(const std::string& text, const std::string& signature) {
    if (signature.empty()) return text;
    return nlohmann::json{{"text", text}, {"signature", signature}}.dump(
        -1, ' ', false, nlohmann::json::error_handler_t::replace);
}

namespace {
// encode_reasoning_row() inverse: {text, signature} for a signed row, the
// content as plain text otherwise.
qcode::ReasoningContentPart decode_reasoning_row(const std::string& content) {
    if (!content.empty() && content.front() == '{') {
        try {
            const auto j = nlohmann::json::parse(content);
            if (j.is_object() && j.size() == 2 && j.contains("text") &&
                j.contains("signature") && j["text"].is_string() &&
                j["signature"].is_string()) {
                return {j["text"].get<std::string>(), j["signature"].get<std::string>()};
            }
        } catch (...) {
        }
    }
    return {content, ""};
}
}  // namespace

bool save_message(const std::string& session_id, const std::string& sender, const std::string& content) {
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return false;
    }

    auto now = std::chrono::system_clock::now();
    long long created_at = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    static MessageWriterConnection writer;
    return writer.write(session_id, sender, content, created_at);
}

// ── Persisted prompt queue ──

void queued_prompt_append_last(const std::string& session_id, const std::string& text) {
    if (session_id.empty() || !is_valid_session_id(session_id) || text.empty()) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    const std::string sql =
        "UPDATE queued_prompts SET content = content || char(10) || ? "
        "WHERE id = (SELECT id FROM queued_prompts WHERE session_id = ? ORDER BY id DESC LIMIT 1);";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql.c_str(), &stmt)) {
        sqlite3_bind_text(stmt, 1, text.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            LOG_ERROR("SQLite: queued_prompt_append_last failed: {}", sqlite3_errmsg(db));
        }
        sqlite3_finalize(stmt);
    }
}

void queued_prompt_add(const std::string& session_id, const std::string& content) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    auto now = std::chrono::system_clock::now();
    const long long created_at =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();

    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db,
            "INSERT INTO queued_prompts (session_id, content, created_at) VALUES (?, ?, ?);",
            &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, content.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 3, created_at);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            LOG_ERROR("SQLite: queued_prompt_add failed: {}", sqlite3_errmsg(db));
        }
        sqlite3_finalize(stmt);
    }
}

std::vector<std::string> queued_prompt_load(const std::string& session_id) {
    std::vector<std::string> out;
    if (session_id.empty() || !is_valid_session_id(session_id)) return out;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return out;

    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db,
            "SELECT content FROM queued_prompts WHERE session_id = ? ORDER BY id ASC;",
            &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto* text = sqlite3_column_text(stmt, 0);
            if (text) out.emplace_back(reinterpret_cast<const char*>(text));
        }
        sqlite3_finalize(stmt);
    }
    return out;
}

bool queued_prompt_pop(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return false;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return false;

    // Delete only the oldest row for this session. A failed delete leaves the
    // row behind, so the prompt would run again after a restart: retry busy
    // errors and report failure rather than dropping it silently.
    const std::string sql =
        "DELETE FROM queued_prompts WHERE id = ("
        "  SELECT id FROM queued_prompts WHERE session_id = ?"
        "  ORDER BY id ASC LIMIT 1);";
    for (int attempt = 0; attempt < 3; ++attempt) {
        sqlite3_stmt* stmt = nullptr;
        if (!prepare_stmt(db, sql.c_str(), &stmt)) return false;
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        const int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc == SQLITE_DONE) return true;
        if (rc != SQLITE_BUSY && rc != SQLITE_LOCKED) {
            LOG_ERROR("SQLite: queued_prompt_pop failed rc={}: {}", rc, sqlite3_errmsg(db));
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20 * (attempt + 1)));
    }
    LOG_ERROR("SQLite: queued_prompt_pop gave up after busy retries for session '{}'", session_id);
    return false;
}

void queued_prompt_remove_at(const std::string& session_id, size_t index_1based) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return;
    if (index_1based == 0) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    // Positional delete: nth row in FIFO order.
    const std::string sql =
        "DELETE FROM queued_prompts WHERE id = ("
        "  SELECT id FROM queued_prompts WHERE session_id = ?"
        "  ORDER BY id ASC LIMIT 1 OFFSET ?);";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql.c_str(), &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, static_cast<long long>(index_1based - 1));
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            LOG_ERROR("SQLite: queued_prompt_remove_at failed: {}", sqlite3_errmsg(db));
        }
        sqlite3_finalize(stmt);
    }
}

void queued_prompt_clear(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, "DELETE FROM queued_prompts WHERE session_id = ?;", &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            LOG_ERROR("SQLite: queued_prompt_clear failed: {}", sqlite3_errmsg(db));
        }
        sqlite3_finalize(stmt);
    }
}

std::vector<qcode::Message> load_session_history_parsed(const std::string& session_id) {
    std::vector<qcode::Message> history;
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return history;
    }

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return history;
    }

    const char* sql = "SELECT sender, content, id FROM messages WHERE session_id = ? ORDER BY id ASC;";
    sqlite3_stmt* stmt = nullptr;
    int legacy_tool_seq = 0;
    long long newest_id = 0;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            newest_id = std::max<long long>(newest_id, sqlite3_column_int64(stmt, 2));
            const unsigned char* sender_txt = sqlite3_column_text(stmt, 0);
            const unsigned char* content_txt = sqlite3_column_text(stmt, 1);

            std::string sender = sender_txt ? reinterpret_cast<const char*>(sender_txt) : "";
            std::string content = content_txt ? reinterpret_cast<const char*>(content_txt) : "";

            if (sender == "User" || sender == "user") {
                // Attachment envelope written by the generate route:
                // {"text": "...", "images": [{mime_type, data, description}]}.
                // Anything else stays a plain-text user message.
                qcode::MessageContent parts;
                if (!content.empty() && content.front() == '{') {
                    try {
                        auto j = nlohmann::json::parse(content);
                        if (j.is_object() && j.contains("images") &&
                            j["images"].is_array()) {
                            const std::string txt = j.value("text", "");
                            if (!txt.empty()) {
                                parts.emplace_back(qcode::TextContentPart{txt});
                            }
                            for (const auto& ji : j["images"]) {
                                if (!ji.is_object()) continue;
                                parts.emplace_back(qcode::ImageContentPart{
                                    ji.value("data", ""),
                                    ji.value("mime_type", ""),
                                    ji.value("description", "")});
                            }
                        }
                    } catch (...) {
                        parts.clear();
                    }
                }
                if (parts.empty()) {
                    history.push_back(qcode::Message::user(content));
                } else {
                    history.push_back(qcode::Message(
                        qcode::kMessageRoleUser, std::move(parts)));
                }
                continue;
            }
            if (sender == "Reasoning" || sender == "reasoning") {
                auto reasoning = decode_reasoning_row(content);
                if (!history.empty() &&
                    history.back().role == qcode::kMessageRoleAssistant &&
                    !history.back().has_tool_results()) {
                    history.back().content.push_back(std::move(reasoning));
                } else {
                    history.push_back(qcode::Message::assistant_with_reasoning(
                        "", reasoning.text, reasoning.signature));
                }
                continue;
            }
            if (sender == "Assistant" || sender == "assistant") {
                if (!history.empty() &&
                    history.back().role == qcode::kMessageRoleAssistant &&
                    !history.back().has_text() &&
                    !history.back().has_tool_results()) {
                    history.back().content.push_back(qcode::TextContentPart{content});
                } else {
                    history.push_back(qcode::Message::assistant(content));
                }
                continue;
            }

            // Structured tool rows (and legacy text forms) -> pretty ToolBlocks.
            if (sender == "ToolCall") {
                try {
                    auto j = nlohmann::json::parse(content);
                    if (j.is_object() && j.contains("id") && j.contains("name")) {
                        auto args = j.value("arguments", nlohmann::json::object());
                        qcode::ToolCallContentPart call{
                            j.at("id").get<std::string>(),
                            j.at("name").get<std::string>(),
                            std::move(args),
                            j.value("thought_signature", "")};
                        // Merge into the previous assistant turn so parallel
                        // tool_calls (and the preamble text) stay one message.
                        if (!history.empty() &&
                            history.back().role == qcode::kMessageRoleAssistant &&
                            !history.back().has_tool_results()) {
                            history.back().content.push_back(std::move(call));
                        } else {
                            history.push_back(qcode::Message::assistant_with_tools(
                                "", {std::move(call)}));
                        }
                        continue;
                    }
                } catch (...) {
                }
                // Legacy: bash({"command":"..."})
                const auto paren = content.find('(');
                if (paren != std::string::npos && content.back() == ')') {
                    try {
                        auto args = nlohmann::json::parse(
                            content.substr(paren + 1,
                                           content.size() - paren - 2));
                        const std::string tool_name = content.substr(0, paren);
                        const std::string id =
                            "legacy-call-" + std::to_string(++legacy_tool_seq);
                        history.push_back(
                            qcode::Message::assistant_with_tools(
                                "", {{id, tool_name, std::move(args)}}));
                        continue;
                    } catch (...) {
                    }
                }
                history.push_back(qcode::Message::system(content));
                continue;
            }

            if (sender == "ToolResult") {
                try {
                    auto j = nlohmann::json::parse(content);
                    if (j.is_object() && j.contains("tool_call_id")) {
                        auto result = j.contains("result") ? std::move(j["result"])
                                                           : nlohmann::json();
                        history.push_back(qcode::Message::tool_results(
                            {{j.at("tool_call_id").get<std::string>(),
                              std::move(result),
                              j.value("is_error", false),
                              j.value("duration_ms", 0.0)}}));
                        continue;
                    }
                } catch (...) {
                }
                // Legacy: "  ✔ bash (4ms)" - pair with previous legacy call if possible.
                double duration_ms = 0.0;
                const auto open = content.rfind('(');
                const auto close = content.rfind(')');
                if (open != std::string::npos && close != std::string::npos &&
                    close > open) {
                    std::string dur = content.substr(open + 1, close - open - 1);
                    if (dur.size() > 2 &&
                        dur.compare(dur.size() - 2, 2, "ms") == 0) {
                        try {
                            duration_ms = std::stod(dur.substr(0, dur.size() - 2));
                        } catch (...) {
                        }
                    }
                }
                std::string call_id;
                if (!history.empty()) {
                    const auto& prev = history.back();
                    if (prev.has_tool_calls()) {
                        const auto calls = prev.get_tool_calls();
                        if (!calls.empty()) call_id = calls.back().id;
                    }
                }
                if (call_id.empty()) {
                    call_id = "legacy-result-" + std::to_string(++legacy_tool_seq);
                }
                const bool is_error =
                    content.find("failed") != std::string::npos ||
                    content.find("✖") != std::string::npos ||
                    content.find("✗") != std::string::npos;
                history.push_back(qcode::Message::tool_results(
                    {{call_id, nlohmann::json::object(), is_error, duration_ms}}));
                continue;
            }

            // Persisted tool/status rows are display history.
            history.push_back(qcode::Message::system(content));
        }
        sqlite3_finalize(stmt);
        remember_seen_last_id(session_id, newest_id);
    }

    // Parallel tool results land in completion order; the tool loop sent
    // them in call order (and the next request must replay that prefix).
    qcode::order_tool_results_by_call(history);
    return history;
}

void reload_session_history(const std::string& session_id, ChatState& state) {
    state.messages_history =
        std::make_shared<qcode::Messages>(load_session_history_parsed(session_id));
    // Live counters belong to the previous session — clear them, then restore
    // the persisted cumulative totals so the Stats tab shows the real numbers
    // for the freshly opened session instead of 0.
    if (state.total_prompt_tokens) *state.total_prompt_tokens = 0;
    if (state.total_completion_tokens) *state.total_completion_tokens = 0;
    if (state.total_tokens) *state.total_tokens = 0;
    {
        SessionStats restored = get_session_stats(session_id);
        if (state.total_prompt_tokens) *state.total_prompt_tokens = restored.prompt_tokens;
        if (state.total_completion_tokens) *state.total_completion_tokens = restored.completion_tokens;
        if (state.total_tokens) *state.total_tokens = restored.total_tokens;
        // Tool calls + accumulated tool time are reconstructed from persisted
        // messages; restore them too so the Stats tab is complete after a
        // session switch (the live counters were zeroed above).
        if (state.tool_call_count) *state.tool_call_count = restored.tool_calls;
        if (state.total_tool_time_ms) *state.total_tool_time_ms = restored.total_tool_time_ms;
    }
    if (state.current_context_tokens) *state.current_context_tokens = 0;
    // NOTE: tool_call_count / total_tool_time_ms are intentionally NOT cleared
    // here anymore — their persisted cumulative values are restored just above
    // (reconstructed from stored messages) so the Stats tab survives a session
    // switch instead of dropping to 0.
    if (state.last_actual_prompt_tokens) *state.last_actual_prompt_tokens = 0;
    if (state.last_estimated_tokens) *state.last_estimated_tokens = 0;
    if (state.consecutive_prunes) *state.consecutive_prunes = 0;
    if (state.history_window_start) *state.history_window_start = 0;
    if (state.auto_scroll) *state.auto_scroll = true;
    if (state.scroll_line) *state.scroll_line = INT_MAX;
    if (state.tool_collapse_state) state.tool_collapse_state->clear();
    if (state.tool_arrow_boxes) state.tool_arrow_boxes->clear();
    if (state.thinking_expand_state) state.thinking_expand_state->clear();
    if (state.thinking_header_boxes) state.thinking_header_boxes->clear();
    state.files_detail_open = false;
}

// Inserts the rows for one overwrite_session_history() call using a single
// prepared INSERT statement. Returns false on the first prepare/step failure;
// the caller is responsible for rolling back the surrounding transaction.
static bool write_session_history_rows(sqlite3* db, const std::string& session_id,
                                       const std::vector<qcode::Message>& messages) {
    const char* delete_sql = "DELETE FROM messages WHERE session_id = ?;";
    sqlite3_stmt* del_stmt = nullptr;
    if (!prepare_stmt(db, delete_sql, &del_stmt)) return false;
    sqlite3_bind_text(del_stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
    const int del_rc = sqlite3_step(del_stmt);
    sqlite3_finalize(del_stmt);
    if (del_rc != SQLITE_DONE) {
        LOG_ERROR("SQLite: overwrite delete failed: {}", sqlite3_errmsg(db));
        return false;
    }

    const char* insert_sql =
        "INSERT INTO messages (session_id, sender, content, created_at) "
        "VALUES (?, ?, ?, ?);";
    sqlite3_stmt* ins_stmt = nullptr;
    if (!prepare_stmt(db, insert_sql, &ins_stmt)) return false;

    auto now = std::chrono::system_clock::now();
    const long long created_at =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();

    auto insert_row = [&](const char* sender, const std::string& content,
                          const char* label) -> bool {
        sqlite3_reset(ins_stmt);
        sqlite3_clear_bindings(ins_stmt);
        sqlite3_bind_text(ins_stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins_stmt, 2, sender, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins_stmt, 3, content.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins_stmt, 4, created_at);
        if (sqlite3_step(ins_stmt) == SQLITE_DONE) return true;
        LOG_ERROR("SQLite: overwrite insert {} failed: {}", label, sqlite3_errmsg(db));
        return false;
    };

    bool ok = true;
    for (const auto& m : messages) {
        if (!ok) break;
        // User messages carrying image attachments persist as one
        // envelope row so reloads restore text + images together; the
        // per-part loop below would silently drop ImageContentPart.
        if (m.role == qcode::kMessageRoleUser && m.has_images()) {
            nlohmann::json env{{"text", m.get_text()},
                               {"images", nlohmann::json::array()}};
            for (const auto& part : m.content) {
                if (const auto* ip = std::get_if<qcode::ImageContentPart>(&part)) {
                    nlohmann::json ji{{"mime_type", ip->mime_type},
                                      {"data", ip->data}};
                    if (!ip->description.empty()) {
                        ji["description"] = ip->description;
                    }
                    env["images"].push_back(std::move(ji));
                }
            }
            const std::string content =
                env.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            ok = insert_row("User", content, "User(envelope)");
            continue;
        }
        for (const auto& part : m.content) {
            if (!ok) break;
            if (const auto* rcp = std::get_if<qcode::ReasoningContentPart>(&part)) {
                if (rcp->text.empty()) continue;
                ok = insert_row("Reasoning",
                                encode_reasoning_row(rcp->text, rcp->signature),
                                "Reasoning");
            } else if (const auto* tcp = std::get_if<qcode::ToolCallContentPart>(&part)) {
                nlohmann::json call_json = {
                    {"id", tcp->id},
                    {"name", tcp->tool_name},
                    {"arguments", tcp->arguments},
                };
                if (!tcp->thought_signature.empty()) {
                    call_json["thought_signature"] = tcp->thought_signature;
                }
                const std::string content =
                    call_json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
                ok = insert_row("ToolCall", content, "ToolCall");
            } else if (const auto* trp = std::get_if<qcode::ToolResultContentPart>(&part)) {
                nlohmann::json result_json = {
                    {"tool_call_id", trp->tool_call_id},
                    {"result", trp->result},
                    {"is_error", trp->is_error},
                    {"duration_ms", trp->duration_ms},
                };
                const std::string content =
                    result_json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
                ok = insert_row("ToolResult", content, "ToolResult");
            } else if (const auto* tp = std::get_if<qcode::TextContentPart>(&part)) {
                if (tp->text.empty() && m.content.size() > 1) continue;
                const char* sender = "Assistant";
                if (m.role == qcode::kMessageRoleUser) sender = "User";
                else if (m.role == qcode::kMessageRoleAssistant) sender = "Assistant";
                else if (m.role == qcode::kMessageRoleSystem) sender = "System";
                ok = insert_row(sender, tp->text, "Text");
            }
        }
    }
    sqlite3_finalize(ins_stmt);
    return ok;
}

// Best-effort rollback of any transaction left open on this handle.
static void rollback_if_open(sqlite3* db) {
    if (sqlite3_get_autocommit(db)) return;  // no transaction active
    char* err_msg = nullptr;
    if (sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, &err_msg) != SQLITE_OK) {
        LOG_ERROR("SQLite: failed to roll back transaction: {}", err_msg ? err_msg : "unknown");
        sqlite3_free(err_msg);
    }
}

bool overwrite_session_history(const std::string& session_id, const std::vector<qcode::Message>& messages) {
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return false;
    }

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return false;
    }

    // BEGIN IMMEDIATE takes the write lock before the check, so no other process
    // can add a row between the check and the rewrite.
    char* err_msg = nullptr;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE;", nullptr, nullptr, &err_msg) != SQLITE_OK) {
        LOG_ERROR("SQLite: failed to begin transaction: {}", err_msg ? err_msg : "unknown");
        sqlite3_free(err_msg);
        return false;
    }

    // Refuse if another process wrote to this session after this process last
    // loaded or wrote it: the rewrite would delete those rows. The caller reloads
    // from the database and decides again.
    long long seen = 0;
    const long long current = last_message_id(db, session_id);
    if (seen_last_id(session_id, seen) && seen != current) {
        LOG_WARN("SQLite: session '{}' changed in another process (last id {} -> {}); overwrite skipped",
                 session_id, seen, current);
        rollback_if_open(db);
        return false;
    }

    if (!write_session_history_rows(db, session_id, messages)) {
        LOG_ERROR("SQLite: overwrite of session '{}' rolled back", session_id);
        rollback_if_open(db);
        return false;
    }

    if (sqlite3_exec(db, "COMMIT;", nullptr, nullptr, &err_msg) != SQLITE_OK) {
        LOG_ERROR("SQLite: failed to commit transaction: {}", err_msg ? err_msg : "unknown");
        sqlite3_free(err_msg);
        rollback_if_open(db);
        return false;
    }
    remember_seen_last_id(session_id, last_message_id(db, session_id));
    // Compaction shrinks history; hand the freed pages back (new files only,
    // see init_database).
    sqlite3_exec(db, "PRAGMA incremental_vacuum;", nullptr, nullptr, nullptr);
    return true;
}

std::vector<std::pair<std::string, std::string>> load_session_messages(const std::string& session_id) {
    std::vector<std::pair<std::string, std::string>> out;
    if (session_id.empty() || !is_valid_session_id(session_id)) return out;

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return out;

    const char* sql = "SELECT sender, content FROM messages WHERE session_id = ? ORDER BY id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* sender_txt = sqlite3_column_text(stmt, 0);
            const unsigned char* content_txt = sqlite3_column_text(stmt, 1);
            std::string sender = sender_txt ? reinterpret_cast<const char*>(sender_txt) : "";
            std::string content = content_txt ? reinterpret_cast<const char*>(content_txt) : "";
            out.emplace_back(std::move(sender), std::move(content));
        }
        sqlite3_finalize(stmt);
    }
    return out;
}

std::optional<std::pair<std::string, std::string>> load_last_session_message(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return std::nullopt;

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return std::nullopt;

    const char* sql = "SELECT sender, content FROM messages WHERE session_id = ? ORDER BY id DESC LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* sender_txt = sqlite3_column_text(stmt, 0);
            const unsigned char* content_txt = sqlite3_column_text(stmt, 1);
            std::string sender = sender_txt ? reinterpret_cast<const char*>(sender_txt) : "";
            std::string content = content_txt ? reinterpret_cast<const char*>(content_txt) : "";
            sqlite3_finalize(stmt);
            return std::make_pair(std::move(sender), std::move(content));
        }
        sqlite3_finalize(stmt);
    }
    return std::nullopt;
}

std::vector<std::pair<std::string, std::string>> list_sessions(bool include_subagents) {
    std::vector<std::pair<std::string, std::string>> sessions;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return sessions;
    }

    std::string sql =
        "SELECT sessions.id, sessions.title "
        "FROM sessions ";
    if (!include_subagents) {
        sql += "WHERE COALESCE(sessions.agent_mode, '') != 'subagent' "
               "  AND sessions.id NOT LIKE 'ses_%' ";
    }
    sql += "ORDER BY COALESCE(" LAST_MSG_TIME_SQL ", sessions.created_at) DESC;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql.c_str(), &stmt)) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* id_txt = sqlite3_column_text(stmt, 0);
            const unsigned char* title_txt = sqlite3_column_text(stmt, 1);
            
            std::string id = id_txt ? reinterpret_cast<const char*>(id_txt) : "";
            std::string title = title_txt ? reinterpret_cast<const char*>(title_txt) : "";
            sessions.push_back({id, title});
        }
        sqlite3_finalize(stmt);
    }

    return sessions;
}

static SessionInfo read_session_info_row(sqlite3_stmt* stmt) {
    SessionInfo info;
    const unsigned char* id_txt = sqlite3_column_text(stmt, 0);
    const unsigned char* title_txt = sqlite3_column_text(stmt, 1);
    const unsigned char* ws_txt = sqlite3_column_text(stmt, 2);
    const unsigned char* prov_txt = sqlite3_column_text(stmt, 3);
    const unsigned char* model_txt = sqlite3_column_text(stmt, 4);
    const unsigned char* pid_txt = sqlite3_column_text(stmt, 7);
    info.id = id_txt ? reinterpret_cast<const char*>(id_txt) : "";
    info.title = title_txt ? reinterpret_cast<const char*>(title_txt) : "";
    info.workspace = ws_txt ? reinterpret_cast<const char*>(ws_txt) : "";
    info.provider = prov_txt ? reinterpret_cast<const char*>(prov_txt) : "";
    info.model = model_txt ? reinterpret_cast<const char*>(model_txt) : "";
    info.last_active_at = sqlite3_column_int64(stmt, 5);
    info.message_count = sqlite3_column_int(stmt, 6);
    info.parent_session_id = pid_txt ? reinterpret_cast<const char*>(pid_txt) : "";
    const unsigned char* agent_txt = sqlite3_column_text(stmt, 8);
    const unsigned char* reasoning_txt = sqlite3_column_text(stmt, 9);
    info.agent_mode = agent_txt ? reinterpret_cast<const char*>(agent_txt) : "";
    info.reasoning_mode = reasoning_txt ? reinterpret_cast<const char*>(reasoning_txt) : "";
    return info;
}

std::vector<SessionInfo> list_sessions_full(bool include_subagents, const std::string& parent_session_id) {
    std::vector<SessionInfo> sessions;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return sessions;
    }

    // Per-row correlated subqueries instead of a GROUP BY over every message:
    // each is a seek on idx_messages_session_created, and only for the
    // sessions that survive the WHERE (subagent rows are skipped entirely).
    // ~10x faster on a 500k-message database (40ms -> 4ms).
    std::string sql = "SELECT " SESSION_INFO_COLUMNS_SQL " FROM sessions ";
    if (include_subagents && !parent_session_id.empty()) {
        // Bound value is non-empty, so `=` matches the COALESCE form and can
        // use idx_sessions_parent.
        sql += "WHERE sessions.parent_session_id = ? ";
    } else if (!include_subagents) {
        sql += "WHERE COALESCE(sessions.agent_mode, '') != 'subagent' "
               "  AND sessions.id NOT LIKE 'ses_%' ";
    }
    sql += "ORDER BY last_active DESC;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql.c_str(), &stmt)) {
        if (include_subagents && !parent_session_id.empty()) {
            sqlite3_bind_text(stmt, 1, parent_session_id.c_str(), -1, SQLITE_TRANSIENT);
        }
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            sessions.push_back(read_session_info_row(stmt));
        }
        sqlite3_finalize(stmt);
    }

    return sessions;
}

std::optional<SessionInfo> get_session_info(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return std::nullopt;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return std::nullopt;

    const char* sql =
        "SELECT " SESSION_INFO_COLUMNS_SQL " FROM sessions "
        "WHERE sessions.id = ?;";
    std::optional<SessionInfo> result;
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            result = read_session_info_row(stmt);
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

std::string get_session_workspace(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return "";
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return "";

    std::string result;
    const char* sql = "SELECT COALESCE(workspace, '') FROM sessions WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* val = sqlite3_column_text(stmt, 0);
            result = val ? reinterpret_cast<const char*>(val) : "";
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

std::string get_session_title(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return "";
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return "";

    std::string result;
    const char* sql = "SELECT COALESCE(title, '') FROM sessions WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* val = sqlite3_column_text(stmt, 0);
            result = val ? reinterpret_cast<const char*>(val) : "";
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

SessionStats get_session_stats(const std::string& session_id,
                               int live_tool_calls,
                               double live_tool_time_ms,
                               int live_prompt_tokens,
                               int live_completion_tokens,
                               int live_total_tokens) {
    SessionStats stats;
    stats.id = session_id;
    if (session_id.empty() || !is_valid_session_id(session_id)) return stats;
    PERF_SCOPE("get_session_stats");

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return stats;

    // ── Session metadata ──
    {
        const char* sql =
            "SELECT COALESCE(title, ''), COALESCE(workspace, ''), "
            "COALESCE(provider, ''), COALESCE(model, ''), "
            "COALESCE(created_at, 0), "
            "COALESCE(prompt_tokens, 0), COALESCE(completion_tokens, 0), "
            "COALESCE(total_tokens, 0), COALESCE(usage_stats, '') FROM sessions WHERE id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (prepare_stmt(db, sql, &stmt)) {
            sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                const unsigned char* t = sqlite3_column_text(stmt, 0);
                const unsigned char* w = sqlite3_column_text(stmt, 1);
                const unsigned char* p = sqlite3_column_text(stmt, 2);
                const unsigned char* m = sqlite3_column_text(stmt, 3);
                stats.title = t ? reinterpret_cast<const char*>(t) : "";
                stats.workspace = w ? reinterpret_cast<const char*>(w) : "";
                stats.provider = p ? reinterpret_cast<const char*>(p) : "";
                stats.model = m ? reinterpret_cast<const char*>(m) : "";
                stats.created_at = sqlite3_column_int64(stmt, 4);
                // Persisted cumulative token totals (source of truth across
                // restarts / session switches). Live in-memory counters only
                // ever hold the latest turn, so the stored value is what we
                // surface for historical sessions.
                stats.prompt_tokens = sqlite3_column_int(stmt, 5);
                stats.completion_tokens = sqlite3_column_int(stmt, 6);
                stats.total_tokens = sqlite3_column_int(stmt, 7);

                // Reconcile with per-call usage stats if session tokens row missed tool turns
                const unsigned char* raw_u = sqlite3_column_text(stmt, 8);
                const std::string u_text = raw_u ? reinterpret_cast<const char*>(raw_u) : "";
                if (!u_text.empty()) {
                    SessionUsageStats u = SessionUsageStats::from_json(
                        nlohmann::json::parse(u_text, nullptr, /*allow_exceptions=*/false));
                    if (u.input_tokens > stats.prompt_tokens) {
                        stats.prompt_tokens = static_cast<int>(u.input_tokens);
                    }
                    if (u.output_tokens > stats.completion_tokens) {
                        stats.completion_tokens = static_cast<int>(u.output_tokens);
                    }
                    stats.total_tokens = std::max(stats.total_tokens, stats.prompt_tokens + stats.completion_tokens);
                }
            }
            sqlite3_finalize(stmt);
        }
    }

    // ── Message counts + token/tool accumulation from stored JSON ──
    {
        // Persisted token/tool counters from prior runs live in ToolResult JSON.
        auto tool_field = [](const char* key, bool as_int) {
            std::string path = std::string("'$.") + key + "'";
            std::string value = "json_extract(content, " + path + ")";
            if (as_int) value = "CAST(" + value + " AS INTEGER)";
            return "COALESCE(SUM(CASE WHEN sender = 'ToolResult' AND json_valid(content) "
                   "AND json_type(content, " + path + ") IN ('integer', 'real') "
                   "THEN " + value + " ELSE 0 END), 0)";
        };
        std::string sql =
            "SELECT COUNT(*), "
            "COALESCE(SUM(sender = 'User'), 0), "
            "COALESCE(SUM(sender = 'Assistant'), 0), "
            "COALESCE(SUM(sender = 'ToolCall'), 0), " +
            tool_field("prompt_tokens", true) + ", " +
            tool_field("completion_tokens", true) + ", " +
            tool_field("total_tokens", true) + ", " +
            tool_field("duration_ms", false) +
            " FROM messages WHERE session_id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (prepare_stmt(db, sql.c_str(), &stmt)) {
            sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                stats.message_count = sqlite3_column_int(stmt, 0);
                stats.user_messages = sqlite3_column_int(stmt, 1);
                stats.assistant_messages = sqlite3_column_int(stmt, 2);
                stats.tool_calls = sqlite3_column_int(stmt, 3);
                stats.prompt_tokens += sqlite3_column_int(stmt, 4);
                stats.completion_tokens += sqlite3_column_int(stmt, 5);
                stats.total_tokens += sqlite3_column_int(stmt, 6);
                stats.total_tool_time_ms += sqlite3_column_double(stmt, 7);
            }
            sqlite3_finalize(stmt);
        }
    }


    // Tool calls / tool time are reconstructed from persisted messages rows,
    // so add any live counters from the in-flight generation on top.
    stats.tool_calls += live_tool_calls;
    stats.total_tool_time_ms += live_tool_time_ms;
    // Token totals: the stored value is already cumulative across all prior
    // turns. The live value is the *current* (latest) turn's absolute count, so
    // add it on top rather than taking the max (which would drop history).
    stats.prompt_tokens += live_prompt_tokens;
    stats.completion_tokens += live_completion_tokens;
    stats.total_tokens += live_total_tokens;

    return stats;
}

void persist_session_token_stats(const std::string& session_id,
                                 int prompt_tokens_delta,
                                 int completion_tokens_delta,
                                 int total_tokens_delta) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    const char* sql =
        "UPDATE sessions SET "
        "  prompt_tokens = prompt_tokens + ?, "
        "  completion_tokens = completion_tokens + ?, "
        "  total_tokens = total_tokens + ? "
        "WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_int(stmt, 1, prompt_tokens_delta);
        sqlite3_bind_int(stmt, 2, completion_tokens_delta);
        sqlite3_bind_int(stmt, 3, total_tokens_delta);
        sqlite3_bind_text(stmt, 4, session_id.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

SessionUsageStats get_session_usage_stats(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return {};
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return {};
    SessionUsageStats stats;
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, "SELECT COALESCE(usage_stats, '') FROM sessions WHERE id = ?;",
                     &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* raw = sqlite3_column_text(stmt, 0);
            const std::string text = raw ? reinterpret_cast<const char*>(raw) : "";
            if (!text.empty()) {
                stats = SessionUsageStats::from_json(
                    nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false));
            }
        }
        sqlite3_finalize(stmt);
    }
    return stats;
}

void record_session_model_call(const std::string& session_id,
                               const ModelCallUsage& call) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;
    // Read-modify-write. The handle lock serializes this process; BEGIN
    // IMMEDIATE takes the database write lock before the read, so a TUI and a
    // server recording calls on one session never drop each other's call.
    // (busy_timeout bounds the wait; on failure the update runs unguarded.)
    const bool txn = sqlite3_get_autocommit(db) != 0 &&
                     sqlite3_exec(db, "BEGIN IMMEDIATE;", nullptr, nullptr, nullptr) == SQLITE_OK;
    if (!txn) {
        LOG_WARN("SQLite: usage stats update for {} runs without a write lock: {}",
                 session_id, sqlite3_errmsg(db));
    }
    SessionUsageStats stats;
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, "SELECT COALESCE(usage_stats, '') FROM sessions WHERE id = ?;",
                     &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* raw = sqlite3_column_text(stmt, 0);
            const std::string text = raw ? reinterpret_cast<const char*>(raw) : "";
            if (!text.empty()) {
                stats = SessionUsageStats::from_json(
                    nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false));
            }
        }
        sqlite3_finalize(stmt);
    }
    stats.add(call);
    const std::string blob = stats.to_json().dump();
    bool written = false;
    if (prepare_stmt(db, "UPDATE sessions SET usage_stats = ? WHERE id = ?;", &stmt)) {
        sqlite3_bind_text(stmt, 1, blob.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_STATIC);
        written = sqlite3_step(stmt) == SQLITE_DONE;
        sqlite3_finalize(stmt);
    }
    if (txn) {
        if (sqlite3_exec(db, written ? "COMMIT;" : "ROLLBACK;", nullptr, nullptr, nullptr) !=
            SQLITE_OK) {
            LOG_ERROR("SQLite: usage stats commit failed: {}", sqlite3_errmsg(db));
            rollback_if_open(db);
        }
    }
    if (!written) {
        LOG_ERROR("SQLite: usage stats update failed for {}", session_id);
    }
}

void rename_session(const std::string& session_id, const std::string& new_title) {
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return;
    }

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return;
    }

    const char* sql = "UPDATE sessions SET title = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, new_title.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

}

void set_session_workspace(const std::string& session_id, const std::string& workspace) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return;

    const char* sql = "UPDATE sessions SET workspace = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, workspace.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, session_id.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::pair<std::string, std::string> get_session_provider_model(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return {};
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return {};

    const char* sql = "SELECT COALESCE(provider, ''), COALESCE(model, '') FROM sessions WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    std::pair<std::string, std::string> pm;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto* prov = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            const auto* mod = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            if (prov) pm.first = prov;
            if (mod) pm.second = mod;
        }
        sqlite3_finalize(stmt);
    }
    return pm;
}

void set_session_provider_model(const std::string& session_id, const std::string& provider, const std::string& model) {
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return;
    }

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return;
    }

    const char* sql = "UPDATE sessions SET provider = ?, model = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, provider.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, model.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, session_id.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

}

std::pair<std::string, std::string> get_session_modes(const std::string& session_id) {
    // Returns {agent_mode, reasoning_mode}; either is empty when unset
    // (pre-v7 rows or brand-new sessions).
    if (session_id.empty() || !is_valid_session_id(session_id)) return {};
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return {};

    const char* sql =
        "SELECT agent_mode, reasoning_mode FROM sessions WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    std::pair<std::string, std::string> modes;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto* agent = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            const auto* reasoning = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            if (agent) modes.first = agent;
            if (reasoning) modes.second = reasoning;
        }
        sqlite3_finalize(stmt);
    }
    return modes;
}

void set_session_modes(const std::string& session_id,
                       const std::string& agent_mode,
                       const std::string& reasoning_mode) {
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return;
    }

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return;
    }

    const char* sql = "UPDATE sessions SET agent_mode = ?, reasoning_mode = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, agent_mode.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, reasoning_mode.c_str(), -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, session_id.c_str(), -1, SQLITE_STATIC);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

}

std::vector<std::string> get_child_session_ids(const std::string& parent_session_id) {
    std::vector<std::string> children;
    if (parent_session_id.empty() || !is_valid_session_id(parent_session_id)) return children;
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return children;

    const char* sql = "SELECT id FROM sessions WHERE parent_session_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, parent_session_id.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto* txt = sqlite3_column_text(stmt, 0);
            if (txt) children.emplace_back(reinterpret_cast<const char*>(txt));
        }
        sqlite3_finalize(stmt);
    }
    return children;
}

SubagentUsage get_subagent_usage(const std::string& session_id) {
    SubagentUsage out;
    std::vector<std::string> pending = get_child_session_ids(session_id);
    std::set<std::string> seen{session_id};
    while (!pending.empty()) {
        const std::string child = std::move(pending.back());
        pending.pop_back();
        if (!seen.insert(child).second) continue;
        ++out.sessions;
        out.usage.merge(get_session_usage_stats(child));
        for (auto& grandchild : get_child_session_ids(child)) {
            pending.push_back(std::move(grandchild));
        }
    }
    return out;
}

std::string get_parent_session_id(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) return "";
    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) return "";

    const char* sql = "SELECT COALESCE(parent_session_id, '') FROM sessions WHERE id = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    std::string pid;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto* txt = sqlite3_column_text(stmt, 0);
            if (txt) pid = reinterpret_cast<const char*>(txt);
        }
        sqlite3_finalize(stmt);
    }
    return pid;
}

bool is_child_session(const std::string& session_id) {
    return !get_parent_session_id(session_id).empty();
}

CompactResult compact_database() {
    CompactResult result;
    const std::string path = get_db_path();
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        result.bytes_before = static_cast<long long>(std::filesystem::file_size(path, ec));
    }
    // A connection of its own with a short wait: the shared handle opens with a
    // 5 s busy timeout, and a refusal should come back fast.
    sqlite3* db = nullptr;
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) {
        result.message = "could not open database at " + path;
        if (db) sqlite3_close(db);
        return result;
    }
    struct CloseOnExit {
        sqlite3* db;
        ~CloseOnExit() { sqlite3_close(db); }
    } close_on_exit{db};
    // VACUUM needs the write lock with no other transaction open. Another qcode
    // process that is writing holds it, and a busy wait would stall the command,
    // so take the lock with a short wait and refuse with a clear message if
    // another process has it. An open but idle process holds no lock and is fine.
    const auto refuse = [&result, &path]() {
        result.message = "another qcode process is using " + path +
                         "; close it (or stop qcode serve) and run again";
        return result;
    };
    sqlite3_busy_timeout(db, 500);
    char* err_msg = nullptr;
    if (sqlite3_exec(db, "BEGIN EXCLUSIVE;", nullptr, nullptr, &err_msg) != SQLITE_OK) {
        const int rc = sqlite3_errcode(db) & 0xff;
        sqlite3_free(err_msg);
        if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) return refuse();
        result.message = std::string("could not lock database: ") + sqlite3_errmsg(db);
        return result;
    }
    sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
    // Takes effect because VACUUM rebuilds the file with the new mode.
    sqlite3_exec(db, "PRAGMA auto_vacuum=INCREMENTAL;", nullptr, nullptr, nullptr);
    if (sqlite3_exec(db, "VACUUM;", nullptr, nullptr, &err_msg) != SQLITE_OK) {
        const int rc = sqlite3_errcode(db) & 0xff;
        const bool locked = rc == SQLITE_BUSY || rc == SQLITE_LOCKED;
        if (!locked) {
            result.message = std::string("VACUUM failed: ") + (err_msg ? err_msg : "unknown error");
        }
        sqlite3_free(err_msg);
        if (locked) return refuse();
        return result;
    }
    // VACUUM writes through the WAL; fold it back into the main file.
    sqlite3_exec(db, "PRAGMA wal_checkpoint(TRUNCATE);", nullptr, nullptr, nullptr);
    result.ok = true;
    result.message = "compacted " + path;
    if (std::filesystem::exists(path, ec)) {
        result.bytes_after = static_cast<long long>(std::filesystem::file_size(path, ec));
    }
    return result;
}

void delete_session(const std::string& session_id) {
    if (session_id.empty() || !is_valid_session_id(session_id)) {
        LOG_WARN("SQLite: refusing operation with invalid session id '{}'", session_id);
        return;
    }

    // First find any child sessions belonging to this session and delete them recursively
    auto children = get_child_session_ids(session_id);
    for (const auto& child_id : children) {
        delete_session(child_id);
    }

    auto db_lock = SharedDbHandle::instance().acquire();
    sqlite3* db = db_lock.db;
    if (!db) {
        return;
    }

    // Enable foreign keys to cascade deletes of messages / queued_prompts
    sqlite3_exec(db, "PRAGMA foreign_keys = ON;", nullptr, nullptr, nullptr);

    const char* sql = "DELETE FROM sessions WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (prepare_stmt(db, sql, &stmt)) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
    // Deleting a session frees its message pages; return them to the OS
    // (new files only, see init_database).
    sqlite3_exec(db, "PRAGMA incremental_vacuum;", nullptr, nullptr, nullptr);
}


} // namespace session
} // namespace qcode
