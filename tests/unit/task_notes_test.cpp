// Per-task folder layout: <ws>/tasks/index.md + <ws>/tasks/<YYYY-MM-DD>-<slug>/
// {todo.md, artifacts/, notes/}, with the legacy todo/ layout still resolved.
#include <qcode/compaction/compaction_request.h>
#include <qcode/session/session_store.h>
#include <qcode/session/task_notes.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

namespace qcode {
namespace {

namespace fs = std::filesystem;

std::string today() {
  const auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm tm{};
  localtime_r(&t, &tm);
  char buf[16];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
  return buf;
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

class TaskNotesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ws_ = fs::temp_directory_path() /
          ("qcode_task_notes_" + std::to_string(::getpid()) + "_" +
           std::to_string(counter_++));
    fs::create_directories(ws_);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(ws_, ec);
  }

  fs::path write(const std::string& rel, const std::string& text) {
    const fs::path path = ws_ / rel;
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return path;
  }

  fs::path task_file(const std::string& folder, const std::string& status) {
    return write("tasks/" + folder + "/todo.md",
                 "# " + folder + "\n\n- Status: " + status + "\n- Created: 2026-01-01\n"
                 "- Goal: test\n\n## Tasks\n\n## Systems\n\n## Result\n\n## Log\n");
  }

  void set_mtime(const fs::path& path, int seconds_ago) {
    fs::last_write_time(path, fs::file_time_type::clock::now() -
                                  std::chrono::seconds(seconds_ago));
  }

  fs::path ws_;
  static int counter_;
};

int TaskNotesTest::counter_ = 0;

TEST_F(TaskNotesTest, IndexActiveLineWins) {
  task_file("2026-01-01-a", "active");
  // b is newer, but the index names a first.
  const fs::path b = task_file("2026-01-02-b", "active");
  set_mtime(b, 1);
  write("tasks/index.md",
        "# Tasks\n\n- [active] 2026-01-01-a \xe2\x80\x94 A\n"
        "- [active] 2026-01-02-b \xe2\x80\x94 B\n");

  const auto loc = task_notes::resolve(ws_.string());
  EXPECT_TRUE(loc.exists);
  EXPECT_EQ(loc.path, (ws_ / "tasks/2026-01-01-a/todo.md").string());
  EXPECT_EQ(loc.task_dir, (ws_ / "tasks/2026-01-01-a").string());
  EXPECT_FALSE(loc.is_folder);
}

TEST_F(TaskNotesTest, IndexActiveWithMissingFolderFallsThrough) {
  const fs::path a = task_file("2026-01-01-a", "active");
  const fs::path b = task_file("2026-01-02-b", "blocked");
  set_mtime(a, 100);
  set_mtime(b, 1);
  write("tasks/index.md", "# Tasks\n\n- [active] 2026-01-09-missing \xe2\x80\x94 Gone\n");

  // No index winner, so the active-status fallback picks the older a over the
  // newer inactive b.
  const auto loc = task_notes::resolve(ws_.string());
  EXPECT_TRUE(loc.exists);
  EXPECT_EQ(loc.path, a.string());
}

TEST_F(TaskNotesTest, StatusActiveFallbackUsesModificationTime) {
  const fs::path active = task_file("2026-01-01-a", "ACTIVE");
  const fs::path inactive = task_file("2026-01-02-b", "done");
  set_mtime(active, 100);
  set_mtime(inactive, 1);

  auto loc = task_notes::resolve(ws_.string());
  EXPECT_EQ(loc.path, active.string());
  EXPECT_EQ(loc.task_dir, (ws_ / "tasks/2026-01-01-a").string());

  // Two active tasks: the most recently modified wins.
  const fs::path active_new = task_file("2026-01-03-c", "active");
  set_mtime(active_new, 0);
  loc = task_notes::resolve(ws_.string());
  EXPECT_EQ(loc.path, active_new.string());
}

TEST_F(TaskNotesTest, NewestTodoWinsWhenNoStatusActive) {
  task_file("2026-01-01-a", "done");
  const fs::path b = task_file("2026-01-02-b", "blocked");
  set_mtime(ws_ / "tasks/2026-01-01-a/todo.md", 100);
  set_mtime(b, 1);

  const auto loc = task_notes::resolve(ws_.string());
  EXPECT_TRUE(loc.exists);
  EXPECT_EQ(loc.path, b.string());
}

TEST_F(TaskNotesTest, LegacyFallbackOrder) {
  // scratchpad/todo.md alone.
  const fs::path scratch = write("scratchpad/todo.md", "- scratch\n");
  auto loc = task_notes::resolve(ws_.string());
  ASSERT_TRUE(loc.exists);
  EXPECT_EQ(loc.path, scratch.string());
  EXPECT_TRUE(loc.task_dir.empty());

  // todo.md beats scratchpad/.
  const fs::path root_file = write("todo.md", "- root\n");
  loc = task_notes::resolve(ws_.string());
  EXPECT_EQ(loc.path, root_file.string());

  // todo/index.md beats todo.md.
  const fs::path index = write("todo/index.md", "- folder\n");
  loc = task_notes::resolve(ws_.string());
  EXPECT_TRUE(loc.exists);
  EXPECT_EQ(loc.path, index.string());
  EXPECT_TRUE(loc.is_folder);
  EXPECT_TRUE(loc.task_dir.empty());
}

TEST_F(TaskNotesTest, DefaultsToNewLayoutWhenNothingExists) {
  const auto loc = task_notes::resolve(ws_.string());
  const std::string folder = today() + "-untitled";
  EXPECT_FALSE(loc.exists);
  EXPECT_EQ(loc.path, (ws_ / "tasks" / folder / "todo.md").string());
  EXPECT_EQ(loc.task_dir, (ws_ / "tasks" / folder).string());
  EXPECT_FALSE(fs::exists(ws_ / "tasks"));  // resolve never creates
}

TEST_F(TaskNotesTest, EnsureCreatesFolderSubdirsAndIndexLine) {
  const auto loc = task_notes::ensure(ws_.string());
  const std::string folder = today() + "-untitled";
  ASSERT_TRUE(loc.exists);
  EXPECT_EQ(loc.path, (ws_ / "tasks" / folder / "todo.md").string());
  EXPECT_EQ(loc.task_dir, (ws_ / "tasks" / folder).string());
  EXPECT_TRUE(fs::is_directory(ws_ / "tasks" / folder / "artifacts"));
  EXPECT_TRUE(fs::is_directory(ws_ / "tasks" / folder / "notes"));

  const std::string text = read_file(loc.path);
  EXPECT_EQ(text.rfind("# <Title>", 0), 0u);
  EXPECT_NE(text.find("- Status: active"), std::string::npos);
  EXPECT_NE(text.find("- Created: " + today()), std::string::npos);
  EXPECT_NE(text.find("## Result"), std::string::npos);
  EXPECT_NE(text.find("## Log"), std::string::npos);
  // Log is the last section: append_log's `>>` keeps working.
  EXPECT_EQ(text.size() - std::string("## Log\n").size(),
            text.rfind("## Log\n"));

  const std::string index = read_file(ws_ / "tasks/index.md");
  EXPECT_EQ(index.rfind("# Tasks\n", 0), 0u);
  EXPECT_NE(index.find("- [active] " + folder + " \xe2\x80\x94 Untitled"),
            std::string::npos);

  // A second ensure returns the same file and adds no second index line.
  const auto again = task_notes::ensure(ws_.string());
  EXPECT_EQ(again.path, loc.path);
  EXPECT_EQ(read_file(ws_ / "tasks/index.md"), index);
}

TEST_F(TaskNotesTest, DefaultTemplateHasAllSections) {
  const std::string t = task_notes::default_template("2026-02-03");
  EXPECT_EQ(t.rfind("# <Title>\n\n- Status: active\n- Created: 2026-02-03\n", 0), 0u);
  EXPECT_NE(t.find("## Tasks"), std::string::npos);
  EXPECT_NE(t.find("## Systems"), std::string::npos);
  EXPECT_NE(t.find("## Result"), std::string::npos);
  EXPECT_EQ(t.size() - std::string("## Log\n").size(), t.rfind("## Log\n"));
}

TEST_F(TaskNotesTest, Slugify) {
  EXPECT_EQ(task_notes::slugify("Fix: Crash on Empty Input!"),
            "fix-crash-on-empty-input");
  EXPECT_EQ(task_notes::slugify("  a__b  "), "a-b");
  EXPECT_EQ(task_notes::slugify("!!!"), "");
  EXPECT_EQ(task_notes::slugify("Ünïcode"), "n-code");
  EXPECT_EQ(task_notes::slugify(std::string(80, 'x')).size(), 60u);
}

TEST_F(TaskNotesTest, CreateTaskSlugUniquenessAndActiveDemotion) {
  const auto first = task_notes::create_task(ws_.string(), "Fix: Crash on Empty Input!");
  const std::string base = today() + "-fix-crash-on-empty-input";
  ASSERT_TRUE(first.exists);
  EXPECT_EQ(first.path, (ws_ / "tasks" / base / "todo.md").string());
  EXPECT_EQ(read_file(first.path).rfind("# Fix: Crash on Empty Input!", 0), 0u);
  EXPECT_TRUE(fs::is_directory(ws_ / "tasks" / base / "artifacts"));
  EXPECT_TRUE(fs::is_directory(ws_ / "tasks" / base / "notes"));

  const auto second = task_notes::create_task(ws_.string(), "Fix: Crash on Empty Input!");
  EXPECT_EQ(second.path, (ws_ / "tasks" / (base + "-2") / "todo.md").string());

  const std::string index = read_file(ws_ / "tasks/index.md");
  EXPECT_NE(index.find("- [active] " + base + "-2"), std::string::npos);
  // The earlier active line was demoted; exactly one [active] remains.
  EXPECT_NE(index.find("- [open] " + base + " "), std::string::npos);
  size_t active = 0;
  for (size_t p = index.find("[active]"); p != std::string::npos;
       p = index.find("[active]", p + 1)) {
    ++active;
  }
  EXPECT_EQ(active, 1u);

  // A title without alphanumerics still gets a folder.
  const auto untitled = task_notes::create_task(ws_.string(), "!!!");
  EXPECT_EQ(untitled.path, (ws_ / "tasks" / (today() + "-untitled") / "todo.md").string());
}

TEST_F(TaskNotesTest, HandoffPathUsesTaskArtifactsForNewLayout) {
  task_file("2026-01-01-a", "active");
  const std::string sid = "11111111-1111-4111-8111-111111111111";
  session::ensure_session_row(sid, "handoff", "p", "m", ws_.string());

  const std::string path = compaction::handoff_path(sid);
  EXPECT_EQ(path, (ws_ / "tasks/2026-01-01-a/artifacts" /
                   ("handoff-" + sid + ".md")).string());
}

TEST_F(TaskNotesTest, HandoffPathKeepsScratchpadForLegacyLayout) {
  write("todo/index.md", "- legacy\n");
  const std::string sid = "22222222-2222-4222-8222-222222222222";
  session::ensure_session_row(sid, "handoff", "p", "m", ws_.string());

  const std::string path = compaction::handoff_path(sid);
  EXPECT_EQ(path, (ws_ / "scratchpad" / ("handoff-" + sid + ".md")).string());
}

TEST_F(TaskNotesTest, SubagentTaskBulletMatchesTheLayout) {
  task_file("2026-01-01-a", "active");
  const auto notes = task_notes::resolve(ws_.string());
  const std::string bullet = task_notes::subagent_task_bullet(notes);
  EXPECT_EQ(bullet.rfind("- Task folder: `" + notes.task_dir + "` \xe2\x80\x94 read "
                         "`todo.md` there first (sections: Tasks, Systems, Result, Log).",
                         0),
            0u);
  EXPECT_NE(bullet.find("to the end of todo.md with a single `>>` append"), std::string::npos);
  EXPECT_NE(bullet.find("under `" + notes.task_dir + "/artifacts/`."), std::string::npos);

  // Legacy layout keeps the single-file wording.
  std::error_code ec;
  fs::remove_all(ws_ / "tasks", ec);
  write("todo.md", "# legacy\n");
  const std::string legacy = task_notes::subagent_task_bullet(
      task_notes::resolve(ws_.string()));
  EXPECT_EQ(legacy.rfind("- Task file: `" + (ws_ / "todo.md").string() +
                             "` (sections: Tasks, Systems, Log).",
                         0),
            0u);
  EXPECT_EQ(legacy.find("Task folder"), std::string::npos);

  // Not yet created: no bullet.
  std::error_code ec2;
  fs::remove(ws_ / "todo.md", ec2);
  EXPECT_TRUE(task_notes::subagent_task_bullet(task_notes::resolve(ws_.string())).empty());
}

}  // namespace
}  // namespace qcode
