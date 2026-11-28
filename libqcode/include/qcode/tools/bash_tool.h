#pragma once

#include <qcode/core/tool.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace qcode {

using JsonValue = nlohmann::json;

// ── Background task entry ──

struct BackgroundTaskEntry {
  std::string id;
  int pid = 0;
  std::string command;
  std::string cwd;
  std::chrono::system_clock::time_point start_time;
  std::chrono::system_clock::time_point end_time;
  std::string status;  // "running", "exited", "killed", "failed"
  std::string output_path;
  int exit_code = -1;
};

// ── Background Registry ──

class BackgroundRegistry {
 public:
  static BackgroundRegistry& instance();

  void register_task(const std::string& id, int pid, const std::string& command,
                     const std::string& cwd, const std::string& output_path);

  std::optional<BackgroundTaskEntry> get_task(const std::string& id) const;
  std::vector<BackgroundTaskEntry> list_tasks() const;
  std::vector<BackgroundTaskEntry> list_task_details() const;

  bool kill_task(const std::string& id);
  bool remove_task(const std::string& id);

  struct CleanupResult {
    int removed = 0;
    int kept = 0;
  };
  CleanupResult cleanup(std::chrono::milliseconds max_age);

 private:
  BackgroundRegistry() = default;
  // Reaps finished children so their status leaves "running" (and no
  // zombie is left). Called with mutex_ held.
  void reap_locked() const;

  mutable std::mutex mutex_;
  mutable std::map<std::string, BackgroundTaskEntry> tasks_;
};

// ── Bash Tool Schema ──
// Direct port of opencode's BashTool parameter schema (src/tool/bash/index.ts)

namespace BashToolSchema {

inline JsonValue parameters() {
  JsonValue s;
  s["type"] = "object";
  s["properties"] = JsonValue::object();
  auto& p = s["properties"];

  p["mode"] = JsonValue{
    {"type", "string"},
    {"enum", {"run", "background", "list", "status", "kill", "cleanup", "remove"}},
    {"description", "run|background|list|status|kill|cleanup|remove. Default run."}
  };
  p["command"] = JsonValue{
    {"type", "string"},
    {"description", "Command for run/background."}
  };
  p["workdir"] = JsonValue{
    {"type", "string"},
    {"description",
     "Working directory. Defaults to the session workspace; on Android that is "
     "the app sandbox ($HOME), not /."}
  };
  p["timeout"] = JsonValue{
    {"type", "integer"},
    {"description", "Timeout ms (default 120000). Leave undefined unless you specifically need to restrict execution time."}
  };
  p["auto_background"] = JsonValue{
    {"type", "boolean"},
    {"description", "Auto-background on timeout (default true). Leave undefined."}
  };
  p["max_output_chars"] = JsonValue{
    {"type", "integer"}, {"minimum", 1},
    {"description", "Optional inline output character budget for run results."}
  };
  p["max_output_lines"] = JsonValue{
    {"type", "integer"}, {"minimum", 1},
    {"description", "Optional inline output line budget for run results."}
  };
  p["run_in_background"] = JsonValue{
    {"type", "boolean"},
    {"description", "Deprecated alias for mode=background."}
  };
  p["description"] = JsonValue{
    {"type", "string"},
    {"description", "Optional 5-10 word purpose; derived from the command when omitted."}
  };
  p["id"] = JsonValue{
    {"type", "string"},
    {"description", "Background task id."}
  };
  p["max_age_ms"] = JsonValue{
    {"type", "integer"},
    {"description", "cleanup max age ms."}
  };

  return s;
}

}  // namespace BashToolSchema

// Guardrail for destructive shell commands. Returns a human-readable reason when
// the command matches a known destructive pattern, or an empty string otherwise.
// This is a guardrail, not a sandbox: it inspects the command text only.
std::string destructive_command_reason(const std::string& command);

// ── Bash tool systemd scope helpers ──
// Tool children (builds, test runners, servers) are launched in a transient
// systemd user scope so a runaway command is OOM-killed on its own instead of
// taking the whole qcode-server unit down. These helpers are pure so the
// decision and argv construction can be unit-tested without a live systemd.

namespace bash_tool_scope {

struct ScopeConfig {
  bool enabled = true;             // QCODE_TOOL_SCOPE != 0/false/off/no
  std::string memory_max = "60%";  // QCODE_TOOL_MEMORY_MAX
  std::string swap_max = "1G";     // QCODE_TOOL_SWAP_MAX
};

// Parse the three env overrides. nullopt means the variable is unset; empty or
// whitespace-only values keep the default. Invalid property values (embedded
// whitespace/control chars) also fall back to the default so systemd-run never
// fails on a malformed setting.
ScopeConfig parse_scope_config(
    const std::optional<std::string>& scope_env,
    const std::optional<std::string>& memory_env,
    const std::optional<std::string>& swap_env);

// Inputs to the availability decision, injected for testability.
struct ScopeEnvironment {
  bool is_linux = true;
  bool is_android = false;
  bool systemd_run_found = true;
  bool user_manager_reachable = true;
  bool probe_ok = true;
};

bool should_use_scope(const ScopeConfig& config, const ScopeEnvironment& env);

// Build the exec argv (argv[0] included; the executable path is exec'd
// separately). Scoped:
//   systemd-run --user --scope --quiet --collect
//       -p MemoryMax=<n> -p MemorySwapMax=<n> -- <shell> -c <command>
// Unscoped: sh -c <command> (argv[0] "sh", exactly as the old execl call).
// The user's command stays a single argv element, so quoting is unchanged.
std::vector<std::string> build_scope_argv(bool scoped,
                                          const std::string& systemd_run_path,
                                          const ScopeConfig& config,
                                          const std::string& shell,
                                          const std::string& command);

// Process-wide cached configuration and availability (thread-safe, decided
// once; the first availability check also probes systemd-run).
const ScopeConfig& process_scope_config();
bool process_scope_available();
const std::string& process_systemd_run_path();

}  // namespace bash_tool_scope

// ── BashTool executor ──
// Direct port of opencode's BashTool (src/tool/bash/index.ts)

class BashTool {
 public:
  static JsonValue execute(const JsonValue& args, const ToolExecutionContext& context);
  static Tool definition();

 private:
  static JsonValue exec_run(const JsonValue& args, const ToolExecutionContext& context);
  static JsonValue exec_background(const JsonValue& args, const ToolExecutionContext& context);
  static JsonValue exec_list();
  static JsonValue exec_status(const JsonValue& args);
  static JsonValue exec_kill(const JsonValue& args);
  static JsonValue exec_remove(const JsonValue& args);
  static JsonValue exec_cleanup(const JsonValue& args);

  static std::string run_shell(const std::string& command, const std::string& cwd,
                               int timeout_ms, std::optional<int> max_chars,
                               std::optional<int> max_lines, int& exit_code,
                               std::shared_ptr<std::atomic<bool>> abort_flag = nullptr);
};

}  // namespace qcode
