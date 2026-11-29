// T48.1: the built-in prompt texts are Markdown files embedded at build time,
// with runtime overrides. The assembled default prompts must stay
// byte-identical to the ones captured before the refactor (fixtures).
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string_view>
#include <string>
#include <unistd.h>
#include <vector>

#include <gtest/gtest.h>

#include <qcode/compaction/compaction_request.h>
#include <qcode/generation/generation_service.h>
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

// QCODE_UPDATE_GOLDENS=1 writes the actual output into the fixture instead of
// comparing (used to regenerate the goldens after a prompt edit). Without it
// the output is compared byte for byte.
bool update_goldens() {
  const char* value = std::getenv("QCODE_UPDATE_GOLDENS");
  return value != nullptr && std::string(value) == "1";
}

void expect_golden(const std::string& actual, const char* name) {
  if (update_goldens()) {
    std::ofstream out(fixture(name), std::ios::binary | std::ios::trunc);
    out.write(actual.data(), static_cast<std::streamsize>(actual.size()));
    return;
  }
  EXPECT_EQ(actual, read_file(fixture(name))) << "fixture " << name;
}

// Whitespace-separated word count (ASCII whitespace).
std::size_t count_words(std::string_view text) {
  std::size_t words = 0;
  bool in_word = false;
  for (const char c : text) {
    const bool space = std::isspace(static_cast<unsigned char>(c)) != 0;
    if (!space && !in_word) ++words;
    in_word = !space;
  }
  return words;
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
  EXPECT_EQ(names.size(), 7u);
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

// Size budgets (words) keep the built-in prompts short enough to read and
// maintain. Raise a budget only with a reason.
TEST_F(PromptFilesTest, BuiltinPromptsStayWithinWordBudgets) {
  struct Budget {
    const char* name;
    std::size_t max_words;
  };
  const Budget budgets[] = {
      {"orchestrator", 1000},   {"normal", 450},
      {"subagent", 200},        {"subagent-rules", 150},
      {"core-rules", 150},      {"orchestrator-reminder", 60},
      {"compaction", 260},
  };
  for (const Budget& budget : budgets) {
    const std::size_t words = count_words(qcode::builtin_prompt(budget.name));
    EXPECT_LE(words, budget.max_words)
        << "prompt '" << budget.name << "' has " << words
        << " words; budget is " << budget.max_words;
  }
}

TEST_F(PromptFilesTest, DefaultAssembledPromptsMatchCapturedGoldens) {
  expect_golden(qcode::SystemPrompt::build_for_mode("orchestrator", true),
                "default_orchestrator.txt");
  expect_golden(qcode::SystemPrompt::build_for_mode("normal", true),
                "default_normal.txt");
  // No providers -> only the reminder, which starts the turn prefix.
  expect_golden(qcode::build_turn_system_prompt("", /*is_subagent=*/false, {}),
                "orchestrator_reminder.txt");
  expect_golden(qcode::compaction::directive(), "compaction_directive.txt");
}

TEST_F(PromptFilesTest, SubagentTemplateIsStaticAndPlaceholdersStillExpand) {
  const std::string tmpl = qcode::load_prompt("subagent").text;
  // Prompt-cache guard: the built-in template carries no per-subagent value.
  // It is the shared prefix of every sibling subagent; the volatile identity
  // (task_id / provider:model / task description) is appended after the
  // environment block by qcode::subagent_system_prompt (see the test below).
  EXPECT_EQ(tmpl.find("{{"), std::string::npos);
  EXPECT_NE(tmpl.find("You are a subagent working for the orchestrator"),
            std::string::npos);
  // Assembled exactly as generation_service.cpp does: text + one newline.
  expect_golden(tmpl + "\n", "subagent_template.txt");

  // Overrides that do use placeholders are still expanded, anywhere in file.
  const fs::path override = dir_ / "subagent.md";
  write(override, "Custom {{task_id}} on {{provider}}:{{model}}\n{{description_line}}");
  ScopedEnv prompts_dir("QCODE_PROMPTS_DIR", dir_.string());
  const std::string expanded = qcode::expand_prompt_placeholders(
      qcode::load_prompt("subagent").text,
      {{"task_id", "ses_test"},
       {"provider", "prov"},
       {"model", "mod"},
       {"description_line", "Task: desc\n"}});
  EXPECT_EQ(expanded, "Custom ses_test on prov:mod\nTask: desc\n");
  expect_golden(qcode::subagent_rules_block(), "subagent_rules.txt");
}

TEST_F(PromptFilesTest, SiblingSubagentsShareTheWholePrefixExceptTheTail) {
  // Two subagents of one orchestrator turn: same workspace/model, different
  // task_id + description. Everything except the trailing "### This subagent"
  // section must be byte-identical, so the provider's implicit prefix cache
  // (systemInstruction + contents) serves a fresh sibling's step 0 instead of
  // reporting cachedContentTokenCount = 0.
  auto providers = std::make_shared<std::vector<qcode::ProviderInfo>>();
  qcode::SubagentEnv env{providers, "antigravity", "gemini-4-hydrogen-sonar", ""};
  const std::string first = qcode::subagent_system_prompt(
      env, "ses_1795937025491b5k87x", "antigravity", "gemini-4-hydrogen-sonar",
      "Antigravity cache probe", false);
  const std::string second = qcode::subagent_system_prompt(
      env, "ses_1795937025491gqpba5", "antigravity", "gemini-4-hydrogen-sonar",
      "Deterministic prefix audit", false);

  constexpr std::string_view kTailMarker = "### This subagent";
  const auto first_tail = first.find(kTailMarker);
  const auto second_tail = second.find(kTailMarker);
  ASSERT_NE(first_tail, std::string::npos);
  ASSERT_NE(second_tail, std::string::npos);
  EXPECT_EQ(first.substr(0, first_tail), second.substr(0, second_tail));
  // The shared prefix is the bulk of the prompt, not a few leading tokens.
  EXPECT_GT(first_tail, 1000u);
  // The identity section is the very last section: one occurrence, placed
  // after the environment block that ends the shared part.
  EXPECT_EQ(first.rfind(kTailMarker), first_tail);
  const auto first_env = first.find("### Environment");
  ASSERT_NE(first_env, std::string::npos);
  EXPECT_LT(first_env, first_tail);
  // Per-subagent values are in the tail only.
  EXPECT_GT(first.find("ses_1795937025491b5k87x"), first_tail);
  EXPECT_GT(second.find("ses_1795937025491gqpba5"), second_tail);
  EXPECT_GT(first.find("Antigravity cache probe"), first_tail);
  EXPECT_GT(second.find("Deterministic prefix audit"), second_tail);
  EXPECT_NE(first.find("antigravity:gemini-4-hydrogen-sonar"), std::string::npos);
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
