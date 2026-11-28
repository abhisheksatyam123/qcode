#include <qcode/session/instructions.h>

#include <qcode/config/config.h>
#include <qcode/core/logger.h>

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qcode {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxInstructionBytes = 32 * 1024;
constexpr const char* kTruncationMarker = "\n[truncated]";

fs::path home_dir() {
  const char* home = std::getenv("HOME");
  if (home == nullptr || *home == '\0') return {};
  std::error_code ec;
  const fs::path p = fs::weakly_canonical(fs::path(home), ec);
  return ec ? fs::path(home) : p;
}

// Absolute, lexically normalized form of a path that need not exist yet.
fs::path normalized(const fs::path& path) {
  std::error_code ec;
  const fs::path absolute = path.is_absolute() ? path : fs::absolute(path, ec);
  if (ec) return path;
  const fs::path canon = fs::weakly_canonical(absolute, ec);
  return ec ? absolute : canon;
}

bool same_path(const fs::path& a, const fs::path& b) {
  if (a.empty() || b.empty()) return false;
  return a == b;
}

// Read at most the cap; returns false when the file cannot be opened.
bool read_capped(const fs::path& path, std::string& content, bool& truncated,
                 std::size_t& bytes) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  bytes = ec ? 0 : static_cast<std::size_t>(size);
  content.resize(kMaxInstructionBytes + 1);
  in.read(content.data(), static_cast<std::streamsize>(content.size()));
  const auto read = static_cast<std::size_t>(in.gcount());
  truncated = read > kMaxInstructionBytes || (!ec && bytes > kMaxInstructionBytes);
  content.resize(truncated ? kMaxInstructionBytes : read);
  if (!ec && bytes == 0) bytes = read;
  return true;
}

// Append `path` unless it was already loaded (dedup by canonical path).
bool append_file(const fs::path& path, const char* scope,
                 std::vector<InstructionFile>& out,
                 std::unordered_set<std::string>& seen) {
  std::error_code ec;
  if (path.empty() || !fs::is_regular_file(path, ec)) return false;
  const fs::path canon = normalized(path);
  const std::string key = canon.string();
  if (seen.count(key) != 0) return false;

  InstructionFile file;
  file.path = key;
  file.scope = scope;
  if (!read_capped(path, file.content, file.truncated, file.bytes)) return false;
  if (file.truncated) file.content += kTruncationMarker;
  seen.insert(key);
  out.push_back(std::move(file));
  return true;
}

// "~" expands to $HOME; relative paths resolve against the workspace.
fs::path expand_config_path(const std::string& raw, const fs::path& home,
                            const fs::path& workspace) {
  fs::path p(raw);
  if (raw == "~") {
    if (!home.empty()) p = home;
  } else if (raw.rfind("~/", 0) == 0) {
    if (!home.empty()) p = home / raw.substr(2);
  }
  if (p.is_relative() && !workspace.empty()) p = workspace / p;
  return p;
}

}  // namespace

std::vector<InstructionFile> load_instructions(const std::string& workspace) {
  std::vector<InstructionFile> files;
  std::unordered_set<std::string> seen;

  const fs::path home = home_dir();
  const fs::path ws = workspace.empty() ? fs::path() : normalized(fs::path(workspace));

  // ── global ──
  if (!home.empty()) {
    append_file(home / ".config/qcode/AGENTS.md", "global", files, seen);
    append_file(home / ".config/opencode/AGENTS.md", "global", files, seen);
  }

  // ── project: nearest AGENTS.md (else CLAUDE.md) up to the git root ──
  if (!ws.empty()) {
    fs::path dir = ws;
    for (;;) {
      std::error_code ec;
      const fs::path agents = dir / "AGENTS.md";
      const fs::path claude = dir / "CLAUDE.md";
      if (fs::is_regular_file(agents, ec)) {
        append_file(agents, "project", files, seen);
        break;
      }
      if (fs::is_regular_file(claude, ec)) {
        append_file(claude, "project", files, seen);
        break;
      }
      // The git root is searched too, then the walk stops.
      if (fs::exists(dir / ".git", ec)) break;
      if (same_path(dir, home)) break;
      const fs::path parent = dir.parent_path();
      if (parent.empty() || same_path(parent, dir)) break;
      dir = parent;
    }
  }

  // ── config: opencode.json "instructions" ──
  const std::string config_file = qcode::config_path();
  std::error_code ec;
  if (!config_file.empty() && fs::is_regular_file(config_file, ec)) {
    try {
      std::ifstream in(config_file);
      const nlohmann::json config = nlohmann::json::parse(in);
      const auto it = config.find("instructions");
      if (it != config.end() && it->is_array()) {
        for (const auto& entry : *it) {
          if (!entry.is_string()) {
            LOG_DEBUG("instructions: skipping non-string entry in {}", config_file);
            continue;
          }
          const std::string raw = entry.get<std::string>();
          if (raw.empty()) continue;
          const fs::path path = expand_config_path(raw, home, ws);
          if (!append_file(path, "config", files, seen)) {
            LOG_DEBUG("instructions: skipping missing file {} (from {})", path.string(),
                      config_file);
          }
        }
      }
    } catch (const std::exception& e) {
      LOG_DEBUG("instructions: cannot read {}: {}", config_file, e.what());
    }
  }

  return files;
}

std::string format_instructions_section(const std::vector<InstructionFile>& files) {
  if (files.empty()) return {};
  std::string out =
      "### User and project instructions\n\n"
      "Follow these instructions; they come from the user and override the "
      "defaults above when they conflict.\n\n";
  for (const auto& file : files) {
    out += "#### " + file.path + " (" + file.scope + ")\n\n";
    out += file.content;
    out += "\n\n";
  }
  return out;
}

std::string subagent_rules_block() {
  return
      "### Rules\n\n"
      "- Understand before changing: read the code and the task file first; do "
      "not guess at how something works.\n"
      "- Back every claim with code or a command's output (cite `file:line`). "
      "Never invent.\n"
      "- Verify (build/test) before reporting done, and say exactly what you "
      "verified.\n"
      "- Never run destructive actions (force push, `rm -rf`, history rewrites, "
      "dropping data, restarting services). Ask the lead instead.\n"
      "- Stay within the task's scope; report anything else instead of doing it.\n";
}

}  // namespace qcode
