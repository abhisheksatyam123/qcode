#include <qcode/session/session_store.h>
#include <qcode/core/message.h>

#include <gtest/gtest.h>
#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <vector>
#include <string>

namespace qcode {
namespace session {
namespace {

class SessionStoreTest : public ::testing::Test {
protected:
    void SetUp() override {
        std::error_code ec;
        std::filesystem::create_directories("/tmp/qcode_session_store_test", ec);
        db_path_ = "/tmp/qcode_session_store_test/test_" +
                   std::to_string(::getpid()) + "_" +
                   std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                   ".db";
        std::filesystem::remove(db_path_, ec);
        std::filesystem::remove(db_path_ + "-wal", ec);
        std::filesystem::remove(db_path_ + "-shm", ec);
        setenv("QCODE_DB_PATH", db_path_.c_str(), 1);
        init_database();
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove(db_path_, ec);
        std::filesystem::remove(db_path_ + "-wal", ec);
        std::filesystem::remove(db_path_ + "-shm", ec);
        unsetenv("QCODE_DB_PATH");
    }

    std::string db_path_;
};

TEST_F(SessionStoreTest, CreateListRenameDelete) {
    const std::string sid =
        create_new_session("prov", "model", "/ws", "First");
    ASSERT_FALSE(sid.empty());
    EXPECT_TRUE(is_valid_session_id(sid));
    EXPECT_EQ(get_session_title(sid), "First");
    EXPECT_EQ(get_session_workspace(sid), "/ws");

    rename_session(sid, "Renamed");
    EXPECT_EQ(get_session_title(sid), "Renamed");

    set_session_workspace(sid, "/other/ws");
    EXPECT_EQ(get_session_workspace(sid), "/other/ws");
    set_session_workspace("bad/id", "/x");  // invalid id: no-op
    EXPECT_EQ(get_session_workspace(sid), "/other/ws");

    set_session_provider_model(sid, "openai", "gpt-4");
    auto list = list_sessions_full();
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].provider, "openai");
    EXPECT_EQ(list[0].model, "gpt-4");

    delete_session(sid);
    EXPECT_TRUE(list_sessions_full().empty());
}

TEST_F(SessionStoreTest, SaveAndLoadMessages) {
    const std::string sid = create_new_session("prov", "model", "/ws");
    save_message(sid, "User", "hello");
    save_message(sid, "Assistant", "world");
    auto msgs = load_session_messages(sid);
    ASSERT_EQ(msgs.size(), 2u);
    EXPECT_EQ(msgs[0].first, "User");
    EXPECT_EQ(msgs[0].second, "hello");
    EXPECT_EQ(msgs[1].first, "Assistant");
    EXPECT_EQ(msgs[1].second, "world");

    qcode::Messages overwrite;
    overwrite.push_back(qcode::Message::user("only"));
    overwrite_session_history(sid, overwrite);
    auto parsed = load_session_history_parsed(sid);
    ASSERT_EQ(parsed.size(), 1u);
    EXPECT_EQ(parsed[0].get_text(), "only");
}

// Another process appends a row after this one loaded the history. An overwrite
// from the stale copy must refuse and keep that row; after a reload it succeeds.
TEST_F(SessionStoreTest, OverwriteRefusesStaleHistoryWrittenElsewhere) {
    const std::string sid = create_new_session("prov", "model", "/ws");
    save_message(sid, "User", "one");
    save_message(sid, "Assistant", "two");
    const auto stale = load_session_history_parsed(sid);
    ASSERT_EQ(stale.size(), 2u);

    // Second connection plays the other process.
    const char* path = std::getenv("QCODE_DB_PATH");
    ASSERT_NE(path, nullptr);
    sqlite3* other = nullptr;
    ASSERT_EQ(sqlite3_open(path, &other), SQLITE_OK);
    sqlite3_busy_timeout(other, 5000);
    sqlite3_stmt* stmt = nullptr;
    ASSERT_EQ(sqlite3_prepare_v2(other,
        "INSERT INTO messages (session_id, sender, content) VALUES (?, 'User', 'elsewhere');",
        -1, &stmt, nullptr), SQLITE_OK);
    sqlite3_bind_text(stmt, 1, sid.c_str(), -1, SQLITE_STATIC);
    ASSERT_EQ(sqlite3_step(stmt), SQLITE_DONE);
    sqlite3_finalize(stmt);
    sqlite3_close(other);

    qcode::Messages compacted;
    compacted.push_back(qcode::Message::user("summary"));
    EXPECT_FALSE(overwrite_session_history(sid, compacted));

    auto rows = load_session_messages(sid);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[2].second, "elsewhere");

    // Reloading records the new last id, so the overwrite is no longer stale.
    load_session_history_parsed(sid);
    EXPECT_TRUE(overwrite_session_history(sid, compacted));
    auto after = load_session_history_parsed(sid);
    ASSERT_EQ(after.size(), 1u);
    EXPECT_EQ(after[0].get_text(), "summary");
}

TEST_F(SessionStoreTest, InvalidSessionIdRejected) {
    EXPECT_FALSE(is_valid_session_id(""));
    EXPECT_FALSE(is_valid_session_id(std::string(256, 'a')));
    EXPECT_FALSE(is_valid_session_id("has/slash"));
    EXPECT_TRUE(is_valid_session_id("plain-id"));
}


TEST_F(SessionStoreTest, RoundTripToolTurnKeepsTextAndThoughtSignature) {
    const std::string sid = create_new_session("google", "gemini-4-hydrogen", "/ws");
    qcode::Messages original;
    original.push_back(qcode::Message::user("list files"));
    qcode::ToolCallContentPart call{"call_1", "bash",
                                    nlohmann::json{{"command", "ls"}},
                                    "thought-sig"};
    original.push_back(qcode::Message::assistant_with_tools("I'll list them", {call}));
    original.push_back(qcode::Message::tool_results(
        {{"call_1", nlohmann::json{{"output", "a.cpp"}}, false}}));
    overwrite_session_history(sid, original);

    auto parsed = load_session_history_parsed(sid);
    ASSERT_EQ(parsed.size(), 3u);
    EXPECT_EQ(parsed[0].get_text(), "list files");
    EXPECT_EQ(parsed[1].get_text(), "I'll list them");
    ASSERT_TRUE(parsed[1].has_tool_calls());
    ASSERT_EQ(parsed[1].get_tool_calls().size(), 1u);
    EXPECT_EQ(parsed[1].get_tool_calls()[0].id, "call_1");
    EXPECT_EQ(parsed[1].get_tool_calls()[0].thought_signature, "thought-sig");
    ASSERT_TRUE(parsed[2].has_tool_results());
    EXPECT_EQ(parsed[2].get_tool_results()[0].tool_call_id, "call_1");
}

TEST_F(SessionStoreTest, MergesParallelToolCallsIntoOneAssistantTurn) {
    const std::string sid = create_new_session("opencode", "muse-spark-1.3", "/ws");
    qcode::Messages original;
    original.push_back(qcode::Message::user("do both"));
    original.push_back(qcode::Message::assistant_with_tools(
        "", {{"c1", "bash", nlohmann::json{{"command", "ls"}}}}));
    original.push_back(qcode::Message::assistant_with_tools(
        "", {{"c2", "bash", nlohmann::json{{"command", "pwd"}}}}));
    overwrite_session_history(sid, original);
    auto parsed = load_session_history_parsed(sid);
    ASSERT_EQ(parsed.size(), 2u);
    ASSERT_TRUE(parsed[1].has_tool_calls());
    EXPECT_EQ(parsed[1].get_tool_calls().size(), 2u);
}

TEST_F(SessionStoreTest, RoundTripAssistantReasoningPreserved) {
    const std::string sid = create_new_session("opencode", "muse-spark-1.3", "/ws");
    qcode::Messages original;
    original.push_back(qcode::Message::user("solve this"));
    original.push_back(qcode::Message::assistant_with_reasoning(
        "42 is the answer", "deep thinking about life"));
    overwrite_session_history(sid, original);

    auto parsed = load_session_history_parsed(sid);
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_EQ(parsed[0].get_text(), "solve this");
    EXPECT_EQ(parsed[1].get_text(), "42 is the answer");
    EXPECT_TRUE(parsed[1].has_reasoning());
    EXPECT_EQ(parsed[1].get_reasoning(), "deep thinking about life");
    EXPECT_EQ(parsed[1].role, qcode::kMessageRoleAssistant);

    auto msgs = load_session_messages(sid);
    bool found_reasoning = false;
    for (const auto& [sender, content] : msgs) {
        if (sender == "Reasoning") {
            found_reasoning = true;
            EXPECT_EQ(content, "deep thinking about life");
        }
        EXPECT_NE(sender, "System");
    }
    EXPECT_TRUE(found_reasoning);
}

TEST_F(SessionStoreTest, SubagentsAreScopedToParentSession) {
    const std::string parent = create_new_session("prov", "model", "/ws", "Parent Main");
    ensure_session_row("ses_child_one", "Child One", "prov", "model", "/ws", parent);
    ensure_session_row("ses_child_two", "Child Two", "prov", "model", "/ws", parent);
    ensure_session_row("ses_orphan", "Orphan", "prov", "model", "/ws", "deadbeef-dead-beef-dead-deadbeefdead");

    auto all = list_sessions_full(true);
    ASSERT_EQ(all.size(), 4u);

    auto scoped = list_sessions_full(true, parent);
    ASSERT_EQ(scoped.size(), 2u);
    for (const auto& s : scoped) {
        EXPECT_EQ(s.parent_session_id, parent);
    }

    auto children = get_child_session_ids(parent);
    ASSERT_EQ(children.size(), 2u);
}

TEST_F(SessionStoreTest, DeleteParentCascadesToChildSessions) {
    const std::string parent = create_new_session("prov", "model", "/ws", "Cascade Parent");
    ensure_session_row("ses_cascade_a", "Cascade A", "prov", "model", "/ws", parent);
    ensure_session_row("ses_cascade_b", "Cascade B", "prov", "model", "/ws", parent);
    save_message("ses_cascade_a", "User", "hello child");

    ASSERT_EQ(list_sessions_full(true).size(), 3u);

    delete_session(parent);

    auto remaining = list_sessions_full(true);
    EXPECT_TRUE(remaining.empty());
    EXPECT_TRUE(load_session_messages("ses_cascade_a").empty());
}

TEST_F(SessionStoreTest, SubagentSessionsAreFilteredFromInteractiveLists) {
    const std::string sid1 = create_new_session("prov", "model", "/ws", "Main Chat");
    ensure_session_row("ses_subagent_123", "Subagent Task", "prov", "model", "/ws");

    // get_last_active_session should ignore subagents
    EXPECT_EQ(get_last_active_session(), sid1);

    // list_sessions should exclude subagents by default
    auto primary = list_sessions_full(false);
    ASSERT_EQ(primary.size(), 1u);
    EXPECT_EQ(primary[0].id, sid1);
    EXPECT_EQ(primary[0].title, "Main Chat");

    // list_sessions(true) includes subagents
    auto all = list_sessions_full(true);
    ASSERT_EQ(all.size(), 2u);

    // subagent message history is still loadable
    save_message("ses_subagent_123", "Assistant", "done");
    auto msgs = load_session_messages("ses_subagent_123");
    ASSERT_EQ(msgs.size(), 1u);
    EXPECT_EQ(msgs[0].second, "done");
}

TEST_F(SessionStoreTest, ParentAndChildSessionQueries) {
    const std::string parent = create_new_session("prov", "model", "/ws", "Parent");
    ensure_session_row("ses_child_1", "Child 1", "prov", "model", "/ws", parent);

    EXPECT_FALSE(is_child_session(parent));
    EXPECT_EQ(get_parent_session_id(parent), "");

    EXPECT_TRUE(is_child_session("ses_child_1"));
    EXPECT_EQ(get_parent_session_id("ses_child_1"), parent);
}

TEST_F(SessionStoreTest, SessionListsCarryCountsActivityAndModes) {
    const std::string a = create_new_session("prov", "model", "/ws", "A");
    const std::string b = create_new_session("prov", "model", "/ws", "B");
    ensure_session_row("ses_kid", "Kid", "prov", "model", "/ws", a);
    set_session_modes(a, "orchestrator", "high");
    save_message(a, "User", "one");
    save_message(a, "Assistant", "two");
    save_message("ses_kid", "Assistant", "x");

    auto list = list_sessions_full();
    ASSERT_EQ(list.size(), 2u);
    const auto& ia = list[0].id == a ? list[0] : list[1];
    const auto& ib = list[0].id == a ? list[1] : list[0];
    EXPECT_EQ(ia.message_count, 2);
    EXPECT_EQ(ib.message_count, 0);
    EXPECT_GT(ia.last_active_at, 0);
    EXPECT_EQ(ia.agent_mode, "orchestrator");
    EXPECT_EQ(ia.reasoning_mode, "high");
    EXPECT_EQ(ib.agent_mode, "");

    auto kids = list_sessions_full(true, a);
    ASSERT_EQ(kids.size(), 1u);
    EXPECT_EQ(kids[0].id, "ses_kid");
    EXPECT_EQ(kids[0].message_count, 1);
    EXPECT_EQ(kids[0].agent_mode, "subagent");
    EXPECT_TRUE(list_sessions_full(true, b).empty());

    auto info = get_session_info(a);
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->message_count, 2);
    EXPECT_EQ(info->reasoning_mode, "high");
    EXPECT_FALSE(get_session_info("no-such-session").has_value());
}

TEST_F(SessionStoreTest, DeletedSessionPagesAreReturnedToTheFile) {
    const std::string sid = create_new_session("prov", "model", "/ws", "Big");
    const std::string blob(4000, 'x');
    for (int i = 0; i < 2000; ++i) save_message(sid, "ToolResult", blob);

    delete_session(sid);

    // Read the file directly: a fresh file uses incremental auto_vacuum and
    // delete_session hands the freed pages back, so nothing stays on the
    // freelist.
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(db_path_.c_str(), &raw), SQLITE_OK);
    auto pragma_int = [&](const char* sql) {
        sqlite3_stmt* st = nullptr;
        int value = -1;
        if (sqlite3_prepare_v2(raw, sql, -1, &st, nullptr) == SQLITE_OK &&
            sqlite3_step(st) == SQLITE_ROW) {
            value = sqlite3_column_int(st, 0);
        }
        sqlite3_finalize(st);
        return value;
    };
    EXPECT_EQ(pragma_int("PRAGMA auto_vacuum;"), 2);  // INCREMENTAL
    EXPECT_EQ(pragma_int("PRAGMA freelist_count;"), 0);
    sqlite3_close(raw);
}

TEST_F(SessionStoreTest, CompactConvertsLegacyFileToIncrementalVacuum) {
    const std::string sid = create_new_session("prov", "model", "/ws", "Legacy");
    save_message(sid, "User", "hello");

    // Simulate a database created before auto_vacuum was enabled.
    {
        sqlite3* raw = nullptr;
        ASSERT_EQ(sqlite3_open(db_path_.c_str(), &raw), SQLITE_OK);
        sqlite3_exec(raw, "PRAGMA auto_vacuum=NONE; VACUUM;", nullptr, nullptr, nullptr);
        sqlite3_close(raw);
    }

    const CompactResult result = compact_database();
    ASSERT_TRUE(result.ok) << result.message;
    EXPECT_GT(result.bytes_before, 0);
    EXPECT_GT(result.bytes_after, 0);

    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(db_path_.c_str(), &raw), SQLITE_OK);
    sqlite3_stmt* st = nullptr;
    ASSERT_EQ(sqlite3_prepare_v2(raw, "PRAGMA auto_vacuum;", -1, &st, nullptr), SQLITE_OK);
    ASSERT_EQ(sqlite3_step(st), SQLITE_ROW);
    EXPECT_EQ(sqlite3_column_int(st, 0), 2);  // INCREMENTAL
    sqlite3_finalize(st);
    sqlite3_close(raw);

    // Data survives the rewrite.
    auto msgs = load_session_messages(sid);
    ASSERT_EQ(msgs.size(), 1u);
    EXPECT_EQ(msgs[0].second, "hello");
}

// Two processes (TUI and server) share one database file. This runs the same
// first-launch path in several processes at once: each one migrates a fresh
// file and writes its own session. Every row must land and no process may fail.
// The children are re-executions of this binary running only the child test
// below, so they never inherit an open SQLite connection from the parent.
TEST_F(SessionStoreTest, ConcurrentProcessesMigrateAndWriteOneDatabase) {
    const std::string shared = db_path_ + ".shared";
    std::error_code ec;
    std::filesystem::remove(shared, ec);
    std::filesystem::remove(shared + "-wal", ec);
    std::filesystem::remove(shared + "-shm", ec);
    // The global test environment rewrites QCODE_DB_PATH in every process, so
    // children get the shared path through their own variable.
    setenv("QCODE_CONCURRENT_DB", shared.c_str(), 1);
    setenv("QCODE_CONCURRENT_CHILD", "1", 1);

    constexpr int kChildren = 4;
    constexpr int kRowsPerChild = 300;
    std::vector<pid_t> pids;
    for (int i = 0; i < kChildren; ++i) {
        pid_t pid = fork();
        ASSERT_GE(pid, 0);
        if (pid == 0) {
            execl("/proc/self/exe", "qcode_tests",
                  "--gtest_filter=SessionStore.ConcurrentChildWriter", nullptr);
            _exit(127);
        }
        pids.push_back(pid);
    }

    for (pid_t pid : pids) {
        int status = 0;
        ASSERT_EQ(waitpid(pid, &status, 0), pid);
        EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
            << "child " << pid << " failed (status " << status << ")";
    }

    // Read back through the parent's own connection, pointed at the shared file.
    setenv("QCODE_DB_PATH", shared.c_str(), 1);
    for (pid_t pid : pids) {
        const std::string sid = "ses_child_" + std::to_string(pid);
        EXPECT_EQ(load_session_messages(sid).size(), static_cast<size_t>(kRowsPerChild))
            << "rows lost for " << sid;
    }
    EXPECT_EQ(list_sessions_full(true).size(), static_cast<size_t>(kChildren));

    unsetenv("QCODE_CONCURRENT_CHILD");
    unsetenv("QCODE_CONCURRENT_DB");
    setenv("QCODE_DB_PATH", db_path_.c_str(), 1);
    std::filesystem::remove(shared, ec);
    std::filesystem::remove(shared + "-wal", ec);
    std::filesystem::remove(shared + "-shm", ec);
}

// Runs only when re-executed by the test above (QCODE_CONCURRENT_CHILD set).
// Plain TEST, not TEST_F: the fixture would point QCODE_DB_PATH somewhere else.
TEST(SessionStore, ConcurrentChildWriter) {
    if (!std::getenv("QCODE_CONCURRENT_CHILD")) GTEST_SKIP();
    setenv("QCODE_DB_PATH", std::getenv("QCODE_CONCURRENT_DB"), 1);
    constexpr int kRowsPerChild = 300;
    const std::string sid = "ses_child_" + std::to_string(::getpid());
    init_database();
    ensure_session_row(sid, "child", "prov", "model", "/ws");
    for (int k = 0; k < kRowsPerChild; ++k) {
        save_message(sid, "User", "row " + std::to_string(k));
    }
    EXPECT_EQ(load_session_messages(sid).size(), static_cast<size_t>(kRowsPerChild));
}

TEST_F(SessionStoreTest, SaveAndQueuePopReportTheirResult) {
    const std::string sid = create_new_session("prov", "model", "/ws", "Results");
    EXPECT_TRUE(save_message(sid, "User", "ok"));
    EXPECT_FALSE(save_message("bad/id", "User", "rejected"));

    queued_prompt_add(sid, "first");
    EXPECT_TRUE(queued_prompt_pop(sid));
    EXPECT_TRUE(queued_prompt_load(sid).empty());
    EXPECT_FALSE(queued_prompt_pop("bad/id"));
}

// A database last written by a version 4 build: the tables and columns that
// existed before v5. Migrating it must keep its rows and add everything newer.
TEST_F(SessionStoreTest, UpgradesAnOlderDatabaseInOneTransaction) {
    const std::string old_path = db_path_ + ".v4";
    std::error_code ec;
    std::filesystem::remove(old_path, ec);
    std::filesystem::remove(old_path + "-wal", ec);
    std::filesystem::remove(old_path + "-shm", ec);

    const char* sid = "11111111-1111-1111-1111-111111111111";
    {
        sqlite3* raw = nullptr;
        ASSERT_EQ(sqlite3_open(old_path.c_str(), &raw), SQLITE_OK);
        ASSERT_EQ(sqlite3_exec(raw,
            "PRAGMA journal_mode=WAL;"
            "CREATE TABLE sessions (id TEXT PRIMARY KEY, title TEXT, provider TEXT, model TEXT,"
            "  created_at INTEGER, workspace TEXT DEFAULT '', parent_session_id TEXT DEFAULT '');"
            "CREATE TABLE messages (id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT,"
            "  sender TEXT, content TEXT, created_at INTEGER,"
            "  FOREIGN KEY(session_id) REFERENCES sessions(id) ON DELETE CASCADE);"
            "INSERT INTO sessions(id, title, created_at, workspace) VALUES("
            "  '11111111-1111-1111-1111-111111111111', 'Old chat', 100, '/old');"
            "INSERT INTO messages(session_id, sender, content, created_at) VALUES("
            "  '11111111-1111-1111-1111-111111111111', 'User', 'hello from v4', 101);"
            "PRAGMA user_version = 4;",
            nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(raw);
    }

    setenv("QCODE_DB_PATH", old_path.c_str(), 1);
    init_database();

    // Existing rows survive the upgrade.
    EXPECT_EQ(get_session_title(sid), "Old chat");
    auto msgs = load_session_messages(sid);
    ASSERT_EQ(msgs.size(), 1u);
    EXPECT_EQ(msgs[0].second, "hello from v4");

    // Version and every later column or table are in place.
    sqlite3* raw = nullptr;
    ASSERT_EQ(sqlite3_open(old_path.c_str(), &raw), SQLITE_OK);
    auto pragma_int = [&](const char* sql) {
        sqlite3_stmt* st = nullptr;
        int value = -1;
        if (sqlite3_prepare_v2(raw, sql, -1, &st, nullptr) == SQLITE_OK &&
            sqlite3_step(st) == SQLITE_ROW) {
            value = sqlite3_column_int(st, 0);
        }
        sqlite3_finalize(st);
        return value;
    };
    EXPECT_EQ(pragma_int("PRAGMA user_version;"), 11);
    EXPECT_EQ(pragma_int("SELECT COUNT(*) FROM pragma_table_info('sessions') WHERE name IN "
                         "('prompt_tokens','completion_tokens','total_tokens','agent_mode',"
                         "'reasoning_mode','persona','usage_stats');"), 7);
    EXPECT_EQ(pragma_int("SELECT COUNT(*) FROM sqlite_master WHERE name = 'queued_prompts';"), 1);

    // Running it again on a current file changes nothing.
    init_database();
    EXPECT_EQ(pragma_int("PRAGMA user_version;"), 11);
    sqlite3_close(raw);

    setenv("QCODE_DB_PATH", db_path_.c_str(), 1);
    std::filesystem::remove(old_path, ec);
    std::filesystem::remove(old_path + "-wal", ec);
    std::filesystem::remove(old_path + "-shm", ec);
}

TEST_F(SessionStoreTest, LoadLastSessionMessage) {
    const std::string sid = create_new_session("prov", "model", "/ws", "Last Msg Test");
    EXPECT_EQ(load_last_session_message(sid), std::nullopt);

    save_message(sid, "User", "Hello");
    auto last1 = load_last_session_message(sid);
    ASSERT_TRUE(last1.has_value());
    EXPECT_EQ(last1->first, "User");
    EXPECT_EQ(last1->second, "Hello");

    save_message(sid, "Assistant", "World");
    auto last2 = load_last_session_message(sid);
    ASSERT_TRUE(last2.has_value());
    EXPECT_EQ(last2->first, "Assistant");
    EXPECT_EQ(last2->second, "World");

    save_message(sid, "Assistant", "Error: failed to connect");
    auto last3 = load_last_session_message(sid);
    ASSERT_TRUE(last3.has_value());
    EXPECT_EQ(last3->first, "Assistant");
    EXPECT_EQ(last3->second, "Error: failed to connect");
}

// Anthropic replays signed thinking only: the signature survives a reload
// (session rows and the overwrite used by /compact).
TEST_F(SessionStoreTest, SignedReasoningRowsKeepTheirSignature) {
    const std::string sid = create_new_session("anthropic", "claude", "/ws");
    EXPECT_EQ(encode_reasoning_row("Plain.", ""), "Plain.");
    save_message(sid, "User", "hi");
    save_message(sid, "Reasoning", encode_reasoning_row("Think.", "sig-1"));
    save_message(sid, "Assistant", "Hello.");

    auto check = [](const std::vector<qcode::Message>& history) {
        ASSERT_EQ(history.size(), 2u);
        const auto& reply = history[1];
        EXPECT_EQ(reply.get_text(), "Hello.");
        const qcode::ReasoningContentPart* thought = nullptr;
        for (const auto& part : reply.content) {
            if (const auto* rp = std::get_if<qcode::ReasoningContentPart>(&part)) thought = rp;
        }
        ASSERT_NE(thought, nullptr);
        EXPECT_EQ(thought->text, "Think.");
        EXPECT_EQ(thought->signature, "sig-1");
    };
    const auto history = load_session_history_parsed(sid);
    check(history);
    overwrite_session_history(sid, history);
    check(load_session_history_parsed(sid));
}

// Parallel results are saved as they finish; the loop sent them in call order.
TEST_F(SessionStoreTest, ParallelToolResultsReloadInCallOrder) {
    const std::string sid = create_new_session("anthropic", "claude", "/ws");
    save_message(sid, "User", "run both");
    save_message(sid, "ToolCall", R"({"id":"c1","name":"bash","arguments":{"command":"sleep 1"}})");
    save_message(sid, "ToolCall", R"({"id":"c2","name":"bash","arguments":{"command":"true"}})");
    save_message(sid, "ToolResult", R"({"tool_call_id":"c2","result":"two","is_error":false})");
    save_message(sid, "ToolResult", R"({"tool_call_id":"c1","result":"one","is_error":false})");
    const auto history = load_session_history_parsed(sid);
    ASSERT_EQ(history.size(), 4u);
    EXPECT_EQ(history[1].get_tool_calls().size(), 2u);
    EXPECT_EQ(history[2].get_tool_results().at(0).tool_call_id, "c1");
    EXPECT_EQ(history[3].get_tool_results().at(0).tool_call_id, "c2");
}

// Subagents bill their own (child) sessions; the parent rolls them up.
TEST_F(SessionStoreTest, SubagentUsageRollsUpChildSessions) {
    const std::string parent = create_new_session("prov", "model", "/ws", "Parent");
    ensure_session_row("ses_sub_a", "A", "prov", "model", "/ws", parent);
    ensure_session_row("ses_sub_b", "B", "prov", "model", "/ws", "ses_sub_a");
    ModelCallUsage call;
    call.input_tokens = 100;
    call.output_tokens = 10;
    call.provider = "p";
    call.model = "m";
    call.cost = {.priced = true, .input = 0.01, .output = 0.02};
    record_session_model_call("ses_sub_a", call);
    record_session_model_call("ses_sub_b", call);
    record_session_model_call(parent, call);  // the lead's own call

    const auto sub = get_subagent_usage(parent);
    EXPECT_EQ(sub.sessions, 2);
    EXPECT_EQ(sub.usage.model_calls, 2);
    EXPECT_EQ(sub.usage.input_tokens, 200);
    EXPECT_NEAR(sub.usage.cost.total(), 0.06, 1e-9);
    EXPECT_EQ(sub.usage.by_model.at("p/m").calls, 2);
    EXPECT_EQ(get_subagent_usage("ses_sub_b").sessions, 0);
}

}  // namespace
}  // namespace session
}  // namespace qcode

