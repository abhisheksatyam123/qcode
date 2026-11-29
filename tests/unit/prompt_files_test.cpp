// T48.1: the built-in prompt texts are Markdown files embedded at build time,
// with runtime overrides. The assembled default prompts must stay
// byte-identical to the ones captured before the refactor (fixtures).
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

#include <gtest/gtest.h>

#include <qcode/compaction/compaction_request.h>
#include <qcode/generation/turn_prefix.h>
#include <qcode/session/instructions.h>
#include <qcode/session/prompt_files.h>
#include <qcode/session/system_prompt.h>

namespace {

namespace fs = std::filesystem;

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

fs::path fixture(const char* name) {
  return fs::path(QCODE_TEST_SOURCE_DIR) / "unit" / "fixtures" / name;
}

// Sets an environment variable for the lifetime of the scope, then restores it.
class ScopedEnv {
 public:
  ScopedEnv(const char* name, const std::string& value) : name_(name) {
    if (const char* old = std::getenv(name)) old_ = old;
    setenv(name_, value.c_str(), 1);
  }
  explicit ScopedEnv(const char* name) : name_(name) {
    if (const char* old = std::getenv(name)) old_ = old;
    unsetenv(name_);
  }
  ~ScopedEnv() {
    if (old_) {
      setenv(name_, old_->c_str(), 1);
    } else {
      unsetenv(name_);
    }
  }
  ScopedEnv(const ScopedEnv&) = delete;
  ScopedEnv& operator=(const ScopedEnv&) = delete;

 private:
  const char* name_;
  std::optional<std::string> old_;
};

class PromptFilesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("qcode_prompts_" + std::to_string(::getpid()) + "_" +
            std::to_string(counter_++));
    fs::create_directories(dir_);
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }
  void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
  }

  fs::path dir_;
  static int counter_;
};

int PromptFilesTest::counter_ = 0;

}  // namespace

TEST_F(PromptFilesTest, EveryBuiltinPromptIsEmbeddedAndNonEmpty) {
  const std::vector<std::string> names = qcode::prompt_part_names();
  EXPECT_EQ(names.size(), 6u);
  for (const auto& name : names) {
    EXPECT_FALSE(qcode::builtin_prompt(name).empty()) << name;
    const qcode::PromptPart part = qcode::load_prompt(name);
    EXPECT_EQ(part.name, name);
    EXPECT_EQ(part.source, "builtin") << name;
    EXPECT_FALSE(part.text.empty()) << name;
    // The loader strips exactly one trailing newline.
    EXPECT_NE(part.text.back(), '\n') << name;
  }
  EXPECT_TRUE(qcode::builtin_prompt("no-such-part").empty());
  EXPECT_EQ(qcode::load_prompt("no-such-part").text, "");
}

TEST_F(PromptFilesTest, DefaultAssembledPromptsMatchCapturedGoldens) {
  EXPECT_EQ(qcode::SystemPrompt::build_for_mode("orchestrator", true),
            read_file(fixture("default_orchestrator.txt")));
  EXPECT_EQ(qcode::SystemPrompt::build_for_mode("normal", true),
            read_file(fixture("default_normal.txt")));
  // No providers -> only the reminder, which starts the turn prefix.
  EXPECT_EQ(qcode::build_turn_system_prompt("", /*is_subagent=*/false, {}),
            read_file(fixture("orchestrator_reminder.txt")));
  EXPECT_EQ(qcode::compaction::directive(),
            read_file(fixture("compaction_directive.txt")));
}

TEST_F(PromptFilesTest, SubagentTemplateExpandsLikeTheOldPrompt) {
  const std::string tmpl = qcode::load_prompt("subagent").text;
  EXPECT_NE(tmpl.find("{{task_id}}"), std::string::npos);
  EXPECT_NE(tmpl.find("{{provider}}"), std::string::npos);
  EXPECT_NE(tmpl.find("{{model}}"), std::string::npos);
  EXPECT_NE(tmpl.find("{{description_line}}"), std::string::npos);

  const auto expand = [&tmpl](const std::string& description) {
    const std::string description_line =
        description.empty() ? std::string() : "Task: " + description + "\n";
    return qcode::expand_prompt_placeholders(
        tmpl, {{"task_id", "ses_test"},
               {"provider", "prov"},
               {"model", "mod"},
               {"description_line", description_line}});
  };

  // Assembled exactly as generation_service.cpp does: text + one newline.
  EXPECT_EQ(expand("desc") + "\n", read_file(fixture("subagent_intro_desc.txt")));
  EXPECT_EQ(expand("") + "\n", read_file(fixture("subagent_intro_nodesc.txt")));
  EXPECT_EQ(qcode::subagent_rules_block(), read_file(fixture("subagent_rules.txt")));
}

TEST_F(PromptFilesTest, OverrideFileWinsAndReportsItsPath) {
  const fs::path file = dir_ / "normal.md";
  write(file, "Override identity\n");
  {
    ScopedEnv prompts_dir("QCODE_PROMPTS_DIR", dir_.string());
    const qcode::PromptPart part = qcode::load_prompt("normal");
    EXPECT_EQ(part.text, "Override identity");
    EXPECT_EQ(part.source, file.string());
    EXPECT_EQ(qcode::SystemPrompt::normal_identity(), "Override identity");
    EXPECT_EQ(qcode::prompt_override_dir(), dir_.string());
    // Prompts without an override file still come from the binary.
    EXPECT_EQ(qcode::load_prompt("orchestrator").source, "builtin");
  }
  // Without the variable the embedded text is used again.
  EXPECT_EQ(qcode::SystemPrompt::normal_identity(),
            qcode::load_prompt("normal").text);
  EXPECT_EQ(qcode::load_prompt("normal").source, "builtin");
}

TEST_F(PromptFilesTest, OverrideStripsExactlyOneTrailingNewline) {
  write(dir_ / "compaction.md", "Directive text\n\n");
  ScopedEnv prompts_dir("QCODE_PROMPTS_DIR", dir_.string());
  EXPECT_EQ(qcode::load_prompt("compaction").text, "Directive text\n");
  // directive() keeps the newline the original literal ended with.
  EXPECT_EQ(qcode::compaction::directive(), "Directive text\n\n");
}

TEST_F(PromptFilesTest, OverrideDirDefaultsToConfigHomeAndRejectsNonFiles) {
  ScopedEnv prompts_dir("QCODE_PROMPTS_DIR");
  ScopedEnv home("HOME", dir_.string());
  EXPECT_EQ(qcode::prompt_override_dir(),
            (dir_ / ".config" / "qcode" / "prompts").string());
  // A directory named <name>.md is not a readable file: the builtin wins.
  fs::create_directories(dir_ / ".config" / "qcode" / "prompts" / "normal.md");
  EXPECT_EQ(qcode::load_prompt("normal").source, "builtin");
  EXPECT_FALSE(qcode::load_prompt("normal").text.empty());
}

TEST_F(PromptFilesTest, OverrideIsReadFreshOnEveryCall) {
  write(dir_ / "orchestrator.md", "First\n");
  ScopedEnv prompts_dir("QCODE_PROMPTS_DIR", dir_.string());
  EXPECT_EQ(qcode::load_prompt("orchestrator").text, "First");
  write(dir_ / "orchestrator.md", "Second\n");
  EXPECT_EQ(qcode::load_prompt("orchestrator").text, "Second");
}
