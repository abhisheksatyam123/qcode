#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qcode {

// ── Built-in prompt parts (T48) ──
// The prompt texts ship as Markdown files in libqcode/prompts/ (orchestrator,
// normal, subagent, subagent-rules, orchestrator-reminder, compaction). They
// are embedded into the binary at build time and can be overridden at runtime
// without a rebuild by dropping a same-named file into the prompt directory.
//
// Reading rule: a file is read verbatim and exactly ONE trailing newline is
// removed (together with a preceding '\r'). `text` therefore never ends with a
// newline; the code that assembles a prompt adds the line break the original
// literal had. The override directory is `$QCODE_PROMPTS_DIR` when set and
// non-empty, else `$HOME/.config/qcode/prompts`; files are re-read on every
// call and capped at 64 KiB.

struct PromptPart {
  std::string name;    // e.g. "subagent"
  std::string text;    // file content without its final newline
  std::string source;  // "builtin" or the absolute override file path
};

// Built-in text embedded at build time from libqcode/prompts/<name>.md.
// Empty when the name is unknown.
std::string_view builtin_prompt(std::string_view name);

// Names of the embedded prompts, in prompt order.
std::vector<std::string> prompt_part_names();

// Override directory: $QCODE_PROMPTS_DIR if set and non-empty, otherwise
// $HOME/.config/qcode/prompts. Empty when neither HOME nor the variable is set.
std::string prompt_override_dir();

// Load `<name>.md`: an override file in the directory above wins when it is a
// regular, readable file; otherwise the embedded text is returned. Never
// throws.
PromptPart load_prompt(std::string_view name);

// Replace `{{key}}` with the matching value. Unknown placeholders are left
// untouched.
std::string expand_prompt_placeholders(
    std::string_view text,
    const std::vector<std::pair<std::string, std::string>>& values);

}  // namespace qcode
