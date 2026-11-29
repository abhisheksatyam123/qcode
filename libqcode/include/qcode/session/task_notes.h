#pragma once

#include <string>
#include <string_view>

namespace qcode::task_notes {

// Project-scoped task notes ("todo"). All task data lives in the workspace
// root - never in a global notes vault.
//
// Layout (new): <ws>/tasks/index.md plus one folder per task,
//   <ws>/tasks/<YYYY-MM-DD>-<slug>/{todo.md, artifacts/, notes/}
// resolve() picks, in order:
//   1. the folder named by a `- [active] <folder>` line in <ws>/tasks/index.md,
//      when <ws>/tasks/<folder>/todo.md exists;
//   2. else the most recently modified <ws>/tasks/*/todo.md whose header says
//      `- Status: active` (case-insensitive);
//   3. else the most recently modified <ws>/tasks/*/todo.md;
//   4. else <ws>/tasks/<today>-untitled/todo.md, not created (exists = false).
//
// Legacy fallback - used only when <ws>/tasks/ is not a directory - first
// existing wins:
//   <ws>/todo/               folder form -> <ws>/todo/index.md
//   <ws>/todo.md             single file
//   <ws>/scratchpad/todo/    folder form -> index.md
//   <ws>/scratchpad/todo.md
// When no legacy path exists either, the new-layout default above is returned.
//
// Every task file has the header bullets (Status, Created, Goal) and the
// top-level sections: ## Tasks, ## Systems, ## Result, ## Log.
// Log is the last section and is append-only.

struct Location {
  std::string path;      // markdown file agents read/write
  std::string task_dir;  // task folder (new layout); empty for the legacy layout
  bool is_folder = false;
  bool exists = false;
};

// Resolve without creating anything.
Location resolve(const std::string& workspace);

// Resolve, creating the default template file when nothing exists. Under the
// new layout this also creates artifacts/, notes/ and the tasks/index.md line.
// Returns an empty path on failure.
Location ensure(const std::string& workspace);

// Default contents for a fresh task file. `date` defaults to today (local).
std::string default_template(const std::string& date = std::string());

// Lowercase ASCII slug: runs of non-alphanumerics collapse to '-', trimmed and
// capped at 60 chars. Empty when the title has no alphanumerics.
std::string slugify(std::string_view title);

// Create <ws>/tasks/<today>-<slug>/ (todo.md, artifacts/, notes/), demote any
// previous `- [active]` index lines to `- [open]`, and record the new folder as
// active in <ws>/tasks/index.md. A -2/-3 suffix keeps the folder unique.
Location create_task(const std::string& workspace, const std::string& title);

// The "Task file" bullet appended to a subagent's system prompt: folder form
// for the new layout, the legacy wording otherwise. Empty when !loc.exists.
std::string subagent_task_bullet(const Location& loc);

// Append "- YYYY-MM-DD HH:MM [actor] event" to the Log section. Creates the
// file / Log section if missing. Serialized in-process so parallel subagents
// never interleave. Newlines in `event` collapse to spaces.
bool append_log(const std::string& workspace, const std::string& actor,
                const std::string& event);

}  // namespace qcode::task_notes
