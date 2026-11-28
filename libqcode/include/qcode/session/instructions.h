#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace qcode {

// One user/project instruction file loaded for a session workspace.
//
// Sources (in this order, deduped by canonical path):
//   global   $HOME/.config/qcode/AGENTS.md
//   global   $HOME/.config/opencode/AGENTS.md
//   project  nearest AGENTS.md (else CLAUDE.md) from the workspace up to the
//            git root, never above $HOME
//   config   top-level "instructions": ["..."] in the opencode.json the app
//            loads (config_path(); `~` and workspace-relative paths expand)
//
// Each file is capped at 32 KiB: `content` holds the first 32 KiB followed by
// a "\n[truncated]" marker, `truncated` is true, and `bytes` is the file size
// on disk (before truncation). Files are re-read on every call (no cache).
struct InstructionFile {
  std::string path;     // canonical absolute path, as shown in the prompt
  std::string scope;    // "global" | "project" | "config"
  std::string content;  // file text (capped, see truncated)
  std::size_t bytes = 0;
  bool truncated = false;
};

// Load every instruction file that applies to `workspace`. Never throws; an
// empty or nonexistent workspace yields no project/config-relative file.
std::vector<InstructionFile> load_instructions(const std::string& workspace);

// Prompt section for the loaded files, or "" when there are none:
//
//   ### User and project instructions
//
//   Follow these instructions; they come from the user and override the
//   defaults above when they conflict.
//
//   #### <path> (<scope>)
//
//   <content>
//
std::string format_instructions_section(const std::vector<InstructionFile>& files);

// Core rules every subagent prompt carries (generation_service.cpp appends
// this block before the tool section). Exposed so tests can assert it.
std::string subagent_rules_block();

}  // namespace qcode
