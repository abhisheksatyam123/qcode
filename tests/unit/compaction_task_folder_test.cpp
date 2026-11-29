#include <qcode/compaction/compaction_request.h>
#include <qcode/session/task_notes.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <unistd.h>

namespace qcode {
namespace {

namespace fs = std::filesystem;

class CompactionTaskFolderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ws_ = fs::temp_directory_path() /
          ("qcode_compaction_tf_" + std::to_string(::getpid()) + "_" +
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

  fs::path ws_;
  static inline int counter_ = 0;
};

TEST_F(CompactionTaskFolderTest, FolderLinePresentForNewLayout) {
  write("tasks/index.md", "- [active] 2026-11-29-demo\n");
  write("tasks/2026-11-29-demo/todo.md",
        "# Demo\n\n## Tasks\n- [ ] Do thing\n\n## Systems\n- x\n\n"
        "## Result\n- pending\n\n## Log\n- 2026-11-29 10:00 [lead] init\n");

  const std::string msg = compaction::continuation_message(
      "summary text", "/tmp/handoff.md", ws_.string(), false);

  const std::string expected_folder =
      "Active task folder: " + (ws_ / "tasks/2026-11-29-demo").string() +
      " (todo.md, artifacts/, notes/)";
  const size_t folder_pos = msg.find(expected_folder);
  const size_t file_pos = msg.find("Task file ");
  ASSERT_NE(folder_pos, std::string::npos);
  ASSERT_NE(file_pos, std::string::npos);
  EXPECT_LT(folder_pos, file_pos);
  // A small task file is attached verbatim.
  EXPECT_NE(msg.find("(current contents):"), std::string::npos);
  EXPECT_EQ(msg.find(", truncated"), std::string::npos);
  EXPECT_NE(msg.find("- [ ] Do thing"), std::string::npos);
}

TEST_F(CompactionTaskFolderTest, FolderLineAbsentForLegacyLayout) {
  write("todo/index.md", "# Legacy todo\n- item 1\n");

  const std::string msg = compaction::continuation_message(
      "summary text", "/tmp/handoff.md", ws_.string(), false);

  EXPECT_EQ(msg.find("Active task folder:"), std::string::npos);
  EXPECT_NE(msg.find("Task file " + (ws_ / "todo/index.md").string()),
            std::string::npos);
}

TEST_F(CompactionTaskFolderTest, OversizeTodoKeepsResultAndNewestLogLines) {
  write("tasks/index.md", "- [active] 2026-11-29-big\n");
  std::string todo =
      "# Big Task\n\n"
      "## Tasks\n- [x] Step 1\n- [ ] Step 2\n\n"
      "## Systems\n- Important system fact\n\n"
      "## Result\n- Commit: COMMIT_SHA_ABC123 (pushed)\n- Deploy: DEPLOYED_OK\n\n"
      "## Log\n";
  for (int i = 0; i < 400; ++i) {
    std::ostringstream line;
    line << "- 2026-11-29 10:00 [sub] log-entry-" << std::setw(3)
         << std::setfill('0') << i << " " << std::string(70, 'x') << "\n";
    todo += line.str();
  }
  ASSERT_GT(todo.size(), 24000u);
  write("tasks/2026-11-29-big/todo.md", todo);

  const std::string msg =
      compaction::continuation_message("summary", "", ws_.string(), true);

  EXPECT_NE(msg.find("Active task folder: " +
                     (ws_ / "tasks/2026-11-29-big").string() +
                     " (todo.md, artifacts/, notes/)"),
            std::string::npos);
  EXPECT_NE(msg.find("(current contents, truncated):"), std::string::npos);
  EXPECT_NE(msg.find("## Tasks"), std::string::npos);
  EXPECT_NE(msg.find("## Systems"), std::string::npos);
  EXPECT_NE(msg.find("## Result"), std::string::npos);
  EXPECT_NE(msg.find("COMMIT_SHA_ABC123"), std::string::npos);
  EXPECT_NE(msg.find("DEPLOYED_OK"), std::string::npos);
  EXPECT_NE(msg.find("older Log lines omitted)"), std::string::npos);
  EXPECT_EQ(msg.find("log-entry-000"), std::string::npos);
  EXPECT_NE(msg.find("log-entry-399"), std::string::npos);
}

TEST_F(CompactionTaskFolderTest, HugeSectionsKeepResultAndDropLog) {
  write("tasks/index.md", "- [active] 2026-11-29-huge\n");
  std::string todo = "# Huge\n\n## Tasks\n";
  todo += std::string(30000, 'a');
  todo += "\n\n## Systems\n- fact\n\n## Result\n- RESULT_MARKER_OK\n\n"
          "## Log\n";
  for (int i = 0; i < 20; ++i) {
    todo += "- log-entry-" + std::to_string(i) + "\n";
  }
  ASSERT_GT(todo.size(), 24000u);
  write("tasks/2026-11-29-huge/todo.md", todo);

  const std::string msg =
      compaction::continuation_message("summary", "", ws_.string(), false);

  EXPECT_NE(msg.find("(current contents, truncated):"), std::string::npos);
  EXPECT_NE(msg.find("## Tasks"), std::string::npos);
  EXPECT_NE(msg.find("## Result"), std::string::npos);
  EXPECT_NE(msg.find("RESULT_MARKER_OK"), std::string::npos);
  EXPECT_NE(msg.find("[... truncated ...]"), std::string::npos);
  EXPECT_EQ(msg.find("log-entry-19"), std::string::npos);
}

TEST_F(CompactionTaskFolderTest, LegacyOversizeKeepsHeadAndTail) {
  std::string legacy = "LEGACY_HEAD_MARKER\n";
  legacy += std::string(30000, 'a');
  legacy += "\nLEGACY_TAIL_MARKER\n";
  write("todo/index.md", legacy);

  const std::string msg =
      compaction::continuation_message("summary", "", ws_.string(), false);

  EXPECT_EQ(msg.find("Active task folder:"), std::string::npos);
  EXPECT_NE(msg.find("(current contents, truncated):"), std::string::npos);
  EXPECT_NE(msg.find("[... truncated ...]"), std::string::npos);
  EXPECT_NE(msg.find("LEGACY_HEAD_MARKER"), std::string::npos);
  EXPECT_NE(msg.find("LEGACY_TAIL_MARKER"), std::string::npos);
}

TEST_F(CompactionTaskFolderTest, CompactionDirectiveMentionsTaskFolderAndResult) {
  const std::string dir = compaction::directive();
  EXPECT_NE(dir.find("## Tasks"), std::string::npos);
  EXPECT_NE(dir.find("## Systems"), std::string::npos);
  EXPECT_NE(dir.find("task folder"), std::string::npos);
  EXPECT_NE(dir.find("Result"), std::string::npos);
}

}  // namespace
}  // namespace qcode
