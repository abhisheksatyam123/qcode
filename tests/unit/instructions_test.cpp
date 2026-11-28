#include <qcode/session/instructions.h>
#include <qcode/session/system_prompt.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

// setenv/unsetenv for one variable, restored on destruction (HOME and the
// config-location overrides must not leak between tests).
class ScopedEnvVar {
 public:
  explicit ScopedEnvVar(const char* name) : name_(name) {
    if (const char* value = std::getenv(name)) old_ = std::string(value);
  }
  ~ScopedEnvVar() {
    if (old_) {
      setenv(name_, old_->c_str(), 1);
    } else {
      unsetenv(name_);
    }
  }
  void set(const std::string& value) { setenv(name_, value.c_str(), 1); }
  void unset() { unsetenv(name_); }

 private:
  const char* name_;
  std::optional<std::string> old_;
};

void write_file(const fs::path& path, const std::string& content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << content;
}

class InstructionsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    home_ = fs::temp_directory_path() /
            ("qcode_instructions_" + std::to_string(getpid()) + "_" +
             std::to_string(++counter_));
    ws_ = home_ / "work" / "proj";
    fs::create_directories(ws_);
    home_env_.set(home_.string());
    xdg_env_.unset();       // config_path() must use our fake HOME
    config_env_.unset();    // no OPENCODE_CONFIG override
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(home_, ec);
  }

  fs::path home_;
  fs::path ws_;
  ScopedEnvVar home_env_{"HOME"};
  ScopedEnvVar xdg_env_{"XDG_CONFIG_HOME"};
  ScopedEnvVar config_env_{"OPENCODE_CONFIG"};
  static int counter_;
};

int InstructionsTest::counter_ = 0;

}  // namespace

TEST_F(InstructionsTest, LoadsGlobalProjectAndConfigSourcesInOrder) {
  write_file(home_ / ".config/qcode/AGENTS.md", "qcode global rules");
  write_file(home_ / ".config/opencode/AGENTS.md", "opencode global rules");
  write_file(ws_ / "AGENTS.md", "project rules");
  write_file(ws_ / "extra/notes.md", "config relative rules");
  write_file(home_ / "home-note.md", "config home rules");
  write_file(home_ / ".config/opencode/opencode.json",
             R"({"instructions":["extra/notes.md","~/home-note.md"]})");

  const auto files = qcode::load_instructions(ws_.string());
  ASSERT_EQ(files.size(), 5u);

  EXPECT_EQ(files[0].scope, "global");
  EXPECT_EQ(files[0].path, fs::canonical(home_ / ".config/qcode/AGENTS.md").string());
  EXPECT_EQ(files[0].content, "qcode global rules");
  EXPECT_FALSE(files[0].truncated);

  EXPECT_EQ(files[1].scope, "global");
  EXPECT_EQ(files[1].content, "opencode global rules");

  EXPECT_EQ(files[2].scope, "project");
  EXPECT_EQ(files[2].path, fs::canonical(ws_ / "AGENTS.md").string());
  EXPECT_EQ(files[2].content, "project rules");

  EXPECT_EQ(files[3].scope, "config");
  EXPECT_EQ(files[3].content, "config relative rules");

  EXPECT_EQ(files[4].scope, "config");
  EXPECT_EQ(files[4].content, "config home rules");

  EXPECT_EQ(files[2].bytes, std::string("project rules").size());
}

TEST_F(InstructionsTest, PrefersAgentsMdOverClaudeMd) {
  write_file(ws_ / "CLAUDE.md", "claude rules");
  auto files = qcode::load_instructions(ws_.string());
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].scope, "project");
  EXPECT_EQ(files[0].content, "claude rules");
  EXPECT_NE(files[0].path.find("CLAUDE.md"), std::string::npos);

  write_file(ws_ / "AGENTS.md", "agents rules");
  files = qcode::load_instructions(ws_.string());
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].content, "agents rules");
  EXPECT_NE(files[0].path.find("AGENTS.md"), std::string::npos);
}

TEST_F(InstructionsTest, WalksUpToNearestFileAndStopsAtGitRoot) {
  const fs::path repo = home_ / "work" / "repo";
  const fs::path deep = repo / "src" / "deep";
  fs::create_directories(repo / ".git");
  fs::create_directories(deep);
  write_file(repo / "AGENTS.md", "repo rules");
  write_file(home_ / "work" / "AGENTS.md", "above git root");

  auto files = qcode::load_instructions(deep.string());
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].content, "repo rules");

  // A nearer directory wins over the git root.
  write_file(repo / "src" / "AGENTS.md", "src rules");
  files = qcode::load_instructions(deep.string());
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files[0].content, "src rules");
}

TEST_F(InstructionsTest, TruncatesAt32KiBAndMarksIt) {
  const std::string big(40000, 'x');
  write_file(ws_ / "AGENTS.md", big);

  const auto files = qcode::load_instructions(ws_.string());
  ASSERT_EQ(files.size(), 1u);
  EXPECT_TRUE(files[0].truncated);
  EXPECT_EQ(files[0].bytes, big.size());
  const std::string marker = "\n[truncated]";
  EXPECT_EQ(files[0].content.size(), 32u * 1024u + marker.size());
  EXPECT_EQ(files[0].content.substr(files[0].content.size() - marker.size()), marker);
}

TEST_F(InstructionsTest, Exactly32KiBIsNotTruncated) {
  write_file(ws_ / "AGENTS.md", std::string(32u * 1024u, 'y'));
  const auto files = qcode::load_instructions(ws_.string());
  ASSERT_EQ(files.size(), 1u);
  EXPECT_FALSE(files[0].truncated);
}

TEST_F(InstructionsTest, DedupsByCanonicalPathAcrossSources) {
  write_file(ws_ / "AGENTS.md", "project rules");
  write_file(home_ / ".config/qcode/AGENTS.md", "global rules");
  write_file(home_ / ".config/opencode/opencode.json",
             R"({"instructions":["AGENTS.md","~/work/proj/AGENTS.md","~/.config/qcode/AGENTS.md"]})");

  const auto files = qcode::load_instructions(ws_.string());
  ASSERT_EQ(files.size(), 2u);
  EXPECT_EQ(files[0].scope, "global");
  EXPECT_EQ(files[0].content, "global rules");
  EXPECT_EQ(files[1].scope, "project");
  EXPECT_EQ(files[1].content, "project rules");
}

TEST_F(InstructionsTest, MissingFilesAndEmptyWorkspaceAreSafe) {
  EXPECT_TRUE(qcode::load_instructions(ws_.string()).empty());
  EXPECT_TRUE(qcode::load_instructions("").empty());
  EXPECT_TRUE(qcode::load_instructions("/nonexistent/qcode-workspace").empty());
  EXPECT_EQ(qcode::format_instructions_section({}), "");

  // A config entry that does not exist is skipped, not an error.
  write_file(home_ / ".config/opencode/opencode.json",
             R"({"instructions":["missing.md","/also/missing.md"]})");
  EXPECT_TRUE(qcode::load_instructions(ws_.string()).empty());
}

TEST_F(InstructionsTest, FormatSectionNamesPathAndScope) {
  write_file(ws_ / "AGENTS.md", "rule one");
  const auto files = qcode::load_instructions(ws_.string());
  const std::string section = qcode::format_instructions_section(files);
  EXPECT_EQ(section.rfind("### User and project instructions\n\n", 0), 0u);
  EXPECT_NE(section.find("Follow these instructions; they come from the user"), std::string::npos);
  EXPECT_NE(section.find("#### " + files[0].path + " (project)"), std::string::npos);
  EXPECT_NE(section.find("rule one"), std::string::npos);
}

TEST_F(InstructionsTest, BuildForModeAppendsInstructionsOnlyWithWorkspace) {
  write_file(ws_ / "AGENTS.md", "use bun, never npm");

  const std::string with_ws =
      qcode::SystemPrompt::build_for_mode("normal", false, ws_.string());
  EXPECT_NE(with_ws.find("### User and project instructions"), std::string::npos);
  EXPECT_NE(with_ws.find("use bun, never npm"), std::string::npos);

  const std::string without_ws = qcode::SystemPrompt::build_for_mode("normal", false);
  EXPECT_EQ(without_ws.find("### User and project instructions"), std::string::npos);

  const std::string default_ws =
      qcode::SystemPrompt::build_default(qcode::ToolConfig{}, ws_.string());
  EXPECT_NE(default_ws.find("use bun, never npm"), std::string::npos);
  const std::string default_no_ws = qcode::SystemPrompt::build_default(qcode::ToolConfig{});
  EXPECT_EQ(default_no_ws.find("### User and project instructions"), std::string::npos);
}

TEST_F(InstructionsTest, SubagentRulesBlockHasTheCoreRules) {
  const std::string rules = qcode::subagent_rules_block();
  EXPECT_EQ(rules.rfind("### Rules\n\n", 0), 0u);
  EXPECT_NE(rules.find("Understand before changing"), std::string::npos);
  EXPECT_NE(rules.find("file:line"), std::string::npos);
  EXPECT_NE(rules.find("Verify (build/test)"), std::string::npos);
  EXPECT_NE(rules.find("Ask the lead instead"), std::string::npos);
  EXPECT_NE(rules.find("Stay within the task's scope"), std::string::npos);
}
