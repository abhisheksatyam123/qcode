// Per-turn environment block: day-granularity date (cache-friendly), OS,
// workspace and a ~30 s cached git summary; never fails outside a git repo.
// Also pins the host tool-contract wording: the Android sandbox note is
// compiled in only under __ANDROID__.
#include <qcode/compaction/compaction_request.h>
#include <qcode/generation/turn_prefix.h>
#include <qcode/session/environment_info.h>
#include <qcode/session/session_store.h>
#include <qcode/tools/tool_catalog.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unistd.h>

namespace qcode {
namespace {

namespace fs = std::filesystem;

std::string local_day() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
  if (localtime_r(&t, &tm) == nullptr) return "";
  char buf[32]{};
  if (std::strftime(buf, sizeof(buf), "%Y-%m-%d (%a)", &tm) == 0) return "";
  return buf;
}

std::size_t count_substr(const std::string& haystack, const std::string& needle) {
  std::size_t count = 0;
  for (std::size_t pos = haystack.find(needle); pos != std::string::npos;
       pos = haystack.find(needle, pos + needle.size())) {
    ++count;
  }
  return count;
}

constexpr const char* kEnvHeader = "### Environment";

class EnvironmentInfoTest : public ::testing::Test {
 protected:
  void SetUp() override {
    base_ = fs::temp_directory_path() /
            ("qcode_env_" + std::to_string(::getpid()) + "_" +
             std::to_string(counter_++));
    std::error_code ec;
    fs::remove_all(base_, ec);
    fs::create_directories(base_);
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(base_, ec);
  }

  static bool git_available() {
    return std::system("git --version >/dev/null 2>&1") == 0;
  }

  static int sh(const std::string& cmd) { return std::system(cmd.c_str()); }

  static void write_file(const fs::path& dir, const std::string& rel,
                         const std::string& text) {
    std::ofstream out(dir / rel, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
  }

  // A committed repo on branch main with one tracked file.
  fs::path make_repo(const std::string& name) {
    const fs::path repo = base_ / name;
    fs::create_directories(repo);
    const std::string dir = "'" + repo.string() + "'";
    EXPECT_EQ(sh("git -C " + dir + " init -q -b main"), 0);
    EXPECT_EQ(sh("git -C " + dir + " config user.email test@example.com"), 0);
    EXPECT_EQ(sh("git -C " + dir + " config user.name Test"), 0);
    write_file(repo, "a.txt", "a\n");
    EXPECT_EQ(sh("git -C " + dir + " add -A"), 0);
    EXPECT_EQ(sh("git -C " + dir + " commit -q -m init"), 0);
    return repo;
  }

  fs::path base_;
  static int counter_;
};

int EnvironmentInfoTest::counter_ = 0;

TEST_F(EnvironmentInfoTest, BlockHasHeaderDateOsAndWorkspace) {
  const fs::path dir = base_ / "plain";
  fs::create_directories(dir);
  const std::string before = local_day();
  const std::string block = environment_block(dir.string());
  const std::string after = local_day();

  // Markdown block shape: header, then one "- Key: value" line per fact.
  ASSERT_EQ(block.rfind("### Environment\n", 0), 0u);
  EXPECT_NE(block.find("- Workspace: " + dir.string() + "\n"), std::string::npos);
  // Date granularity is the day, so it is stable across turns.
  const std::string date_line = "- Date: " + before;
  const std::string date_line_after = "- Date: " + after;
  EXPECT_TRUE(block.find(date_line) != std::string::npos ||
              block.find(date_line_after) != std::string::npos);
  // OS line is "Linux <release> (<machine>)" on the host.
  const size_t os_pos = block.find("- OS: ");
  ASSERT_NE(os_pos, std::string::npos);
  const size_t os_end = block.find('\n', os_pos);
  EXPECT_GT(os_end - os_pos, std::string("- OS: ").size());
}

TEST_F(EnvironmentInfoTest, NonGitDirectoryIsNotAnError) {
  const fs::path dir = base_ / "no_git";
  fs::create_directories(dir);
  const std::string block = environment_block(dir.string());
  EXPECT_THAT(block, ::testing::HasSubstr("- Git: not a git repository"));
}

TEST_F(EnvironmentInfoTest, EmptyWorkspaceIsHandled) {
  const std::string block = environment_block("");
  EXPECT_THAT(block, ::testing::HasSubstr("- Workspace: (none)"));
  EXPECT_THAT(block, ::testing::HasSubstr("- Git: not a git repository"));
}

TEST_F(EnvironmentInfoTest, GitRepoReportsBranchWithoutDirtyCount) {
  if (!git_available()) GTEST_SKIP() << "git is not installed";
  const fs::path repo = make_repo("repo");
  // Uncommitted edits must not change the line: the system prompt precedes the
  // conversation, and a dirty count would invalidate the prompt cache.
  write_file(repo, "b.txt", "b\n");
  write_file(repo, "c.txt", "c\n");
  write_file(repo, "d.txt", "d\n");
  const std::string block = environment_block(repo.string());
  EXPECT_THAT(block, ::testing::HasSubstr("- Git: branch main"));
  EXPECT_EQ(block.find("uncommitted"), std::string::npos);
  EXPECT_EQ(block.find(", clean"), std::string::npos);
}

TEST_F(EnvironmentInfoTest, GitSummaryIsCachedPerWorkspace) {
  if (!git_available()) GTEST_SKIP() << "git is not installed";
  const fs::path repo = make_repo("cached");
  const std::string first = environment_block(repo.string());
  ASSERT_THAT(first, ::testing::HasSubstr("- Git: branch main"));

  // A branch switch is not picked up immediately: the git part is cached per
  // workspace for ~30 s, which keeps the prompt prefix stable across turns.
  const std::string dir = "'" + repo.string() + "'";
  ASSERT_EQ(sh("git -C " + dir + " checkout -q -b renamed"), 0);
  const std::string second = environment_block(repo.string());
  EXPECT_THAT(second, ::testing::HasSubstr("- Git: branch main"));
}

// Exactly one environment block per request, appended last; empty workspace
// keeps the old prompt byte-for-byte (the golden call).
TEST_F(EnvironmentInfoTest, TurnSystemPromptAppendsOneEnvironmentBlock) {
  const fs::path dir = base_ / "turn_ws";
  fs::create_directories(dir);

  const std::string golden = build_turn_system_prompt("", false, {});
  EXPECT_EQ(golden.find(kEnvHeader), std::string::npos);

  for (const char* mode : {"orchestrator", "normal"}) {
    const std::string prompt =
        build_turn_system_prompt("You are the agent.", false, {}, "", "", mode,
                                 dir.string());
    EXPECT_EQ(count_substr(prompt, kEnvHeader), 1u);
    EXPECT_NE(prompt.find("You are the agent."), std::string::npos);
    // The block is the tail of the prompt.
    EXPECT_LT(prompt.find("You are the agent."), prompt.rfind(kEnvHeader));
    EXPECT_TRUE(prompt.ends_with("not a git repository"));
  }

  // Subagent turns through the shared builder get it once too.
  const std::string sub = build_turn_system_prompt(
      "You are the agent.", true, {}, "", "", "subagent", dir.string());
  EXPECT_EQ(count_substr(sub, kEnvHeader), 1u);
  EXPECT_TRUE(sub.ends_with("not a git repository"));
}

// The compaction replay passes the same workspace through the same builder, so
// its system prompt is byte-identical to the live turn's (prompt-cache parity).
TEST_F(EnvironmentInfoTest, CompactionReplaySystemMatchesTheLiveTurn) {
  const std::string sid = "ses_env_parity";
  const fs::path dir = base_ / "parity_ws";
  fs::create_directories(dir);
  session::ensure_session_row(sid, "Parity", "provider", "model", dir.string());

  compaction::CacheReplayInput input;
  input.system_prompt = "You are the agent.";
  input.agent_mode = "normal";
  input.is_subagent = false;
  input.enable_tools = true;
  input.session_id = sid;

  const GenerateOptions replay =
      compaction::build_cache_replay_request(input, "wire-model", "provider", {});
  const std::string live = build_turn_system_prompt(
      input.system_prompt, false, {}, "", "", input.agent_mode, dir.string());
  EXPECT_EQ(replay.system, live);
  EXPECT_EQ(count_substr(replay.system, kEnvHeader), 1u);
  EXPECT_TRUE(replay.system.ends_with("not a git repository"));
}

// The Android app-sandbox note is compiled in only under __ANDROID__; on every
// other platform the Bash sentence ends right after "session workspace".
TEST_F(EnvironmentInfoTest, ToolContractAndroidNoteMatchesTheBuildPlatform) {
  const ToolConfig configs[] = {
      ToolConfig::normal(false),
      ToolConfig::normal(true),
      ToolConfig::orchestrator(false),
      ToolConfig::orchestrator(true),
      ToolConfig::subagent(false),
      ToolConfig::subagent(true),
      ToolConfig{false, false, false},
  };
  for (const ToolConfig& cfg : configs) {
    const std::string text = ToolCatalog::build_tool_section(cfg);
#ifdef __ANDROID__
    EXPECT_NE(text.find(
                  "Prefer relative paths under the session workspace (on Android: "
                  "app sandbox `$HOME`"),
              std::string::npos);
#else
    EXPECT_EQ(text.find("(on Android"), std::string::npos);
    EXPECT_EQ(text.find("app sandbox `$HOME`"), std::string::npos);
    EXPECT_EQ(text.find("`$TMPDIR`"), std::string::npos);
    if (cfg.enable_bash) {
      EXPECT_NE(text.find("Prefer relative paths under the session workspace."),
                std::string::npos);
    }
#endif
  }
}

}  // namespace
}  // namespace qcode
