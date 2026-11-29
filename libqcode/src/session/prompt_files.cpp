#include <qcode/session/prompt_files.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace qcode {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxPromptBytes = 64 * 1024;

std::string strip_one_trailing_newline(std::string text) {
  if (!text.empty() && text.back() == '\n') {
    text.pop_back();
    if (!text.empty() && text.back() == '\r') text.pop_back();
  }
  return text;
}

struct OverrideText {
  std::string text;
  std::string path;
};

// Reads `<dir>/<name>.md` when it is a regular readable file. The path is
// rejected if it escapes the override directory (load_prompt only passes the
// fixed built-in names, but guard anyway).
std::optional<OverrideText> read_override(const std::string& name) {
  const std::string dir = prompt_override_dir();
  if (dir.empty() || name.empty()) return std::nullopt;
  if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
      name.find("..") != std::string::npos) {
    return std::nullopt;
  }
  std::error_code ec;
  const fs::path file = fs::path(dir) / (name + ".md");
  if (!fs::is_regular_file(file, ec) || ec) return std::nullopt;

  std::ifstream in(file, std::ios::binary);
  if (!in) return std::nullopt;
  std::string text((std::istreambuf_iterator<char>(in)),
                   std::istreambuf_iterator<char>());
  if (in.bad()) return std::nullopt;
  if (text.size() > kMaxPromptBytes) text.resize(kMaxPromptBytes);

  const fs::path absolute = fs::absolute(file, ec);
  return OverrideText{std::move(text), ec ? file.string() : absolute.string()};
}

}  // namespace

std::vector<std::string> prompt_part_names() {
  return {"orchestrator", "normal",               "subagent",
          "subagent-rules", "core-rules",        "orchestrator-reminder",
          "compaction"};
}

std::string prompt_override_dir() {
  const char* configured = std::getenv("QCODE_PROMPTS_DIR");
  if (configured != nullptr && *configured != '\0') return configured;
  const char* home = std::getenv("HOME");
  if (home == nullptr || *home == '\0') return {};
  return (fs::path(home) / ".config" / "qcode" / "prompts").string();
}

PromptPart load_prompt(std::string_view name) {
  PromptPart part;
  part.name = std::string(name);
  part.source = "builtin";
  if (const auto override_text = read_override(part.name)) {
    part.text = strip_one_trailing_newline(override_text->text);
    part.source = override_text->path;
    return part;
  }
  part.text = strip_one_trailing_newline(std::string(builtin_prompt(name)));
  return part;
}

std::string expand_prompt_placeholders(
    std::string_view text,
    const std::vector<std::pair<std::string, std::string>>& values) {
  std::string out(text);
  for (const auto& [key, value] : values) {
    const std::string token = "{{" + key + "}}";
    std::string replaced;
    std::size_t start = 0;
    while (true) {
      const std::size_t found = out.find(token, start);
      if (found == std::string::npos) {
        replaced.append(out, start, std::string::npos);
        break;
      }
      replaced.append(out, start, found - start);
      replaced += value;
      start = found + token.size();
    }
    out = std::move(replaced);
  }
  return out;
}

}  // namespace qcode
