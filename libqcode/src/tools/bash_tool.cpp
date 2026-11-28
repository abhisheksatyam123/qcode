#include <random>
#include <csignal>
#include <qcode/tools/bash_tool.h>
#include <qcode/core/logger.h>
#include <qcode/core/utf8.h>

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>
#include <thread>
#include <utility>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <fcntl.h>

namespace qcode {

// ── Background Registry ──

BackgroundRegistry& BackgroundRegistry::instance() {
  static BackgroundRegistry inst;
  return inst;
}

void BackgroundRegistry::register_task(const std::string& id, int pid,
                                        const std::string& command,
                                        const std::string& cwd,
                                        const std::string& output_path) {
  std::lock_guard<std::mutex> lock(mutex_);
  BackgroundTaskEntry entry;
  entry.id = id;
  entry.pid = pid;
  entry.command = command;
  entry.cwd = cwd;
  entry.start_time = std::chrono::system_clock::now();
  entry.status = "running";
  entry.output_path = output_path;
  tasks_[id] = std::move(entry);
}

void BackgroundRegistry::reap_locked() const {
  for (auto& [id, t] : tasks_) {
    if (t.status != "running" || t.pid <= 0) continue;
    int status = 0;
    const pid_t r = ::waitpid(t.pid, &status, WNOHANG);
    if (r == 0) continue;  // still running
    t.end_time = std::chrono::system_clock::now();
    if (r == t.pid && WIFEXITED(status)) {
      t.status = "exited";
      t.exit_code = WEXITSTATUS(status);
    } else if (r == t.pid && WIFSIGNALED(status)) {
      t.status = "killed";
    } else {
      t.status = "exited";  // already reaped elsewhere; exit code unknown
    }
  }
}

std::optional<BackgroundTaskEntry> BackgroundRegistry::get_task(const std::string& id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  reap_locked();
  auto it = tasks_.find(id);
  if (it != tasks_.end()) return it->second;
  return std::nullopt;
}

std::vector<BackgroundTaskEntry> BackgroundRegistry::list_tasks() const {
  std::lock_guard<std::mutex> lock(mutex_);
  reap_locked();
  std::vector<BackgroundTaskEntry> result;
  for (const auto& [k, v] : tasks_) result.push_back(v);
  return result;
}

std::vector<BackgroundTaskEntry> BackgroundRegistry::list_task_details() const {
  return list_tasks();
}

bool BackgroundRegistry::kill_task(const std::string& id) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = tasks_.find(id);
  if (it == tasks_.end()) return false;
  reap_locked();
  if (it->second.status != "running") return true;  // already finished
  if (it->second.pid > 0) {
    const pid_t pid = it->second.pid;
    ::kill(pid, SIGTERM);
    // Reap promptly: a zombie left behind would keep the transient systemd
    // scope (and its cgroup) alive after the command has already exited.
    bool reaped = false;
    auto reap = [&]() {
      for (int i = 0; i < 40; ++i) {
        const pid_t r = ::waitpid(pid, nullptr, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return false;
    };
    reaped = reap();
    if (!reaped) {
      ::kill(pid, SIGKILL);
      reap();
    }
  }
  it->second.status = "killed";
  it->second.end_time = std::chrono::system_clock::now();
  return true;
}

bool BackgroundRegistry::remove_task(const std::string& id) {
  std::lock_guard<std::mutex> lock(mutex_);
  return tasks_.erase(id) > 0;
}

BackgroundRegistry::CleanupResult BackgroundRegistry::cleanup(std::chrono::milliseconds max_age) {
  std::lock_guard<std::mutex> lock(mutex_);
  CleanupResult result{0, 0};
  auto now = std::chrono::system_clock::now();
  auto it = tasks_.begin();
  while (it != tasks_.end()) {
    auto age = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.start_time);
    if (age > max_age) {
      it = tasks_.erase(it);
      result.removed++;
    } else {
      ++it;
      result.kept++;
    }
  }
  return result;
}

// ── BashTool implementation ──
// Direct port of opencode's BashTool (src/tool/bash/index.ts)

static std::string generate_task_id() {
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
  std::string rand_part = std::to_string(rand() % 1000000);
  return "bg-" + std::to_string(ms) + "-" + rand_part;
}

// Quote a path as a single-quoted POSIX shell literal (escapes embedded
// single quotes) so a working directory containing shell metacharacters
// cannot inject commands into the `cd` prefix we prepend to the command.
static std::string shell_quote_literal(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') {
      out += '\'';
      out += '\\';
      out += '\'';
      out += '\'';
    } else {
      out += c;
    }
  }
  out += "'";
  return out;
}

static std::string resolve_cwd(const std::string& workdir, const std::string& fallback_workspace = "") {
  auto fallback = [&]() -> std::string {
    if (!fallback_workspace.empty()) return fallback_workspace;
#ifdef __ANDROID__
    // App process cwd is often "/", which is not writable. Prefer $HOME
    // (filesDir) so bash can create/edit files without an explicit workdir.
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
      return home;
    }
#endif
    return std::filesystem::current_path().string();
  };

  if (workdir.empty()) {
    return fallback();
  }
  std::error_code ec;
  auto p = std::filesystem::absolute(workdir, ec);
  if (ec) {
    return fallback();
  }
  return p.string();
}

// Models sometimes omit the UI-only `description` argument. Deriving a short
// one from the command keeps the call working instead of failing it with
// "description is required ...", which weak tool callers then report as the
// bash tool being unavailable for the rest of the turn.
static std::string derive_bash_description(const std::string& command) {
  constexpr size_t kMaxBytes = 60;
  std::string text;
  text.reserve(std::min(command.size(), kMaxBytes));
  bool prev_space = false;
  for (size_t i = 0; i < command.size() && text.size() < kMaxBytes;) {
    const size_t len = qcode::utils::utf8_sequence_length(command, i);
    if (len == 0) {
      ++i;  // skip an invalid byte rather than splitting it
      continue;
    }
    const std::string_view seq(command.data() + i, len);
    const bool is_space =
        len == 1 && std::isspace(static_cast<unsigned char>(seq[0])) != 0;
    if (is_space) {
      if (!text.empty() && !prev_space) text.push_back(' ');
      prev_space = true;
    } else {
      if (text.size() + len > kMaxBytes) break;
      text.append(seq);
      prev_space = false;
    }
    i += len;
  }
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text.empty() ? std::string("bash") : text;
}

// Prefer /bin/sh, then Android's /system/bin/sh.
static const char* resolve_shell_path() {
  if (access("/bin/sh", X_OK) == 0) return "/bin/sh";
  if (access("/system/bin/sh", X_OK) == 0) return "/system/bin/sh";
  return "/bin/sh";
}

  // On Android app sandboxes (targetSdk>=29), ELF binaries cannot be exec'd
  // from the app files dir. Bundled python lives in nativeLibraryDir as
  // libqcode_python3.so; expose it via shell functions + PATH.
  static void prepare_child_shell_env() {
#ifdef __ANDROID__
  const char* home = std::getenv("HOME");
  const char* native_lib = std::getenv("QCODE_NATIVE_LIB_DIR");
  const char* python_bin = std::getenv("QCODE_PYTHON_BIN");

  auto prepend_env = [](const char* key, const std::string& prefix) {
    if (prefix.empty()) return;
    const char* old = std::getenv(key);
    std::string next = prefix;
    if (old != nullptr && *old != '\0') {
      if (std::string(old).find(prefix) == 0) {
        return;
      }
      next.push_back(':');
      next += old;
    }
    setenv(key, next.c_str(), 1);
  };

  if (native_lib != nullptr && *native_lib != '\0') {
    prepend_env("PATH", native_lib);
    prepend_env("LD_LIBRARY_PATH", native_lib);
  }
  if (home != nullptr && *home != '\0') {
    const std::string bin = std::string(home) + "/bin";
    const std::string lib = std::string(home) + "/lib";
    const std::string tmp = std::string(home) + "/tmp";
    prepend_env("PATH", bin);
    prepend_env("LD_LIBRARY_PATH", lib);
    setenv("PYTHONHOME", home, 1);
    // System /tmp is not writable for untrusted apps; keep temps in sandbox.
    std::error_code ec;
    std::filesystem::create_directories(tmp, ec);
    setenv("TMPDIR", tmp.c_str(), 1);
    setenv("TMP", tmp.c_str(), 1);
    setenv("TEMP", tmp.c_str(), 1);
  }
  setenv("PYTHONNOUSERSITE", "1", 1);
  if (python_bin != nullptr && *python_bin != '\0') {
    setenv("QCODE_PYTHON_BIN", python_bin, 1);
  }
#else
  (void)0;
#endif
}

// Prefix that defines python/python3 shell functions pointing at the
// executable native-lib copy (required on Android 10+).
static std::string android_shell_prelude() {
#ifdef __ANDROID__
  std::string prelude;
  const char* python_bin = std::getenv("QCODE_PYTHON_BIN");
  if (python_bin != nullptr && *python_bin != '\0') {
    prelude += "python3(){ \"" + std::string(python_bin) +
               "\" \"$@\"; }; python(){ python3 \"$@\"; }; ";
  }
  // Keep relative paths and mktemp inside the sandbox even if a caller
  // overrides workdir incorrectly.
  prelude +=
      "if [ -n \"$HOME\" ]; then "
      "mkdir -p \"$HOME/tmp\" 2>/dev/null; "
      "export TMPDIR=\"$HOME/tmp\" TMP=\"$HOME/tmp\" TEMP=\"$HOME/tmp\"; "
      "fi; ";
  return prelude;
#else
  return "";
#endif
}


// ── Tool-child systemd scopes ──

namespace bash_tool_scope {

namespace {

std::string trim_ascii(const std::string& in) {
  size_t begin = 0;
  while (begin < in.size() &&
         std::isspace(static_cast<unsigned char>(in[begin]))) {
    ++begin;
  }
  size_t end = in.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(in[end - 1]))) {
    --end;
  }
  return in.substr(begin, end - begin);
}

bool scope_env_disables(const std::optional<std::string>& value) {
  if (!value.has_value()) return false;
  std::string v = trim_ascii(*value);
  std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return v == "0" || v == "false" || v == "off" || v == "no";
}

// systemd property values are passed as a single argv element, but reject
// embedded whitespace/control characters (and absurd lengths) so a malformed
// override can never make every systemd-run invocation fail.
std::string sanitize_property_value(const std::optional<std::string>& value,
                                    const char* fallback) {
  if (!value.has_value()) return fallback;
  std::string v = trim_ascii(*value);
  if (v.empty() || v.size() > 32) return fallback;
  for (char c : v) {
    const auto uc = static_cast<unsigned char>(c);
    if (uc <= 0x20 || uc == 0x7f) return fallback;
  }
  return v;
}

std::string find_systemd_run() {
  if (const char* path_env = std::getenv("PATH")) {
    std::string paths(path_env);
    size_t start = 0;
    while (start <= paths.size()) {
      const size_t colon = paths.find(':', start);
      std::string dir = colon == std::string::npos
                            ? paths.substr(start)
                            : paths.substr(start, colon - start);
      if (dir.empty()) dir = ".";
      const std::string candidate = dir + "/systemd-run";
      if (access(candidate.c_str(), X_OK) == 0) return candidate;
      if (colon == std::string::npos) break;
      start = colon + 1;
    }
  }
  if (access("/usr/bin/systemd-run", X_OK) == 0) return "/usr/bin/systemd-run";
  return std::string();
}

bool user_manager_reachable() {
  const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
  if (runtime_dir == nullptr || *runtime_dir == '\0') return false;
  const std::string base(runtime_dir);
  return access((base + "/systemd/private").c_str(), F_OK) == 0 ||
         access((base + "/bus").c_str(), F_OK) == 0;
}

// One-time probe: run `true` in a scope with the configured limits. This
// catches a missing/unreachable user manager and invalid limit values before
// the tool relies on systemd-run for real commands.
bool probe_scope(const std::string& systemd_run_path, const ScopeConfig& config,
                 const std::string& shell) {
  if (systemd_run_path.empty()) return false;
  std::vector<std::string> args = {
      "systemd-run",
      "--user",
      "--scope",
      "--quiet",
      "--collect",
      "-p",
      "MemoryMax=" + config.memory_max,
      "-p",
      "MemorySwapMax=" + config.swap_max,
      "--",
      shell,
      "-c",
      "true",
  };
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  const pid_t pid = fork();
  if (pid < 0) return false;
  if (pid == 0) {
    const int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
    execv(systemd_run_path.c_str(), argv.data());
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return false;
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

struct ProcessScopeState {
  ScopeConfig config;
  bool available = false;
  std::string systemd_run_path;
};

ProcessScopeState& process_state() {
  static ProcessScopeState state;
  static std::once_flag once;
  std::call_once(once, [] {
    state.config = parse_scope_config(
        std::getenv("QCODE_TOOL_SCOPE") != nullptr
            ? std::optional<std::string>(std::getenv("QCODE_TOOL_SCOPE"))
            : std::nullopt,
        std::getenv("QCODE_TOOL_MEMORY_MAX") != nullptr
            ? std::optional<std::string>(std::getenv("QCODE_TOOL_MEMORY_MAX"))
            : std::nullopt,
        std::getenv("QCODE_TOOL_SWAP_MAX") != nullptr
            ? std::optional<std::string>(std::getenv("QCODE_TOOL_SWAP_MAX"))
            : std::nullopt);

    ScopeEnvironment env;
#ifndef __linux__
    env.is_linux = false;
#endif
#ifdef __ANDROID__
    env.is_android = true;
#endif
    if (state.config.enabled && env.is_linux && !env.is_android) {
      state.systemd_run_path = find_systemd_run();
      env.systemd_run_found = !state.systemd_run_path.empty();
      env.user_manager_reachable = user_manager_reachable();
      env.probe_ok = env.systemd_run_found && env.user_manager_reachable &&
                     probe_scope(state.systemd_run_path, state.config,
                                 resolve_shell_path());
    } else {
      env.systemd_run_found = false;
      env.user_manager_reachable = false;
      env.probe_ok = false;
    }
    state.available = should_use_scope(state.config, env);
    LOG_DEBUG("BashTool: systemd scope {} (path={} memory={} swap={})",
              state.available ? "enabled" : "disabled",
              state.systemd_run_path, state.config.memory_max,
              state.config.swap_max);
  });
  return state;
}

}  // namespace

ScopeConfig parse_scope_config(const std::optional<std::string>& scope_env,
                               const std::optional<std::string>& memory_env,
                               const std::optional<std::string>& swap_env) {
  ScopeConfig config;
  config.enabled = !scope_env_disables(scope_env);
  config.memory_max = sanitize_property_value(memory_env, "60%");
  config.swap_max = sanitize_property_value(swap_env, "1G");
  return config;
}

bool should_use_scope(const ScopeConfig& config, const ScopeEnvironment& env) {
  return config.enabled && env.is_linux && !env.is_android &&
         env.systemd_run_found && env.user_manager_reachable && env.probe_ok;
}

std::vector<std::string> build_scope_argv(bool scoped,
                                          const std::string& systemd_run_path,
                                          const ScopeConfig& config,
                                          const std::string& shell,
                                          const std::string& command) {
  // The caller execs the resolved binary path separately (argv[0] is set
  // explicitly, exactly as the old execl calls did).
  (void)systemd_run_path;
  std::vector<std::string> argv;
  if (scoped) {
    argv = {
        "systemd-run",
        "--user",
        "--scope",
        "--quiet",
        "--collect",
        "-p",
        "MemoryMax=" + config.memory_max,
        "-p",
        "MemorySwapMax=" + config.swap_max,
        "--",
        shell,
        "-c",
        command,
    };
  } else {
    // argv[0] is "sh" as before; the caller execs the resolved shell path.
    argv = {"sh", "-c", command};
  }
  return argv;
}

const ScopeConfig& process_scope_config() {
  return process_state().config;
}

bool process_scope_available() { return process_state().available; }

const std::string& process_systemd_run_path() {
  return process_state().systemd_run_path;
}

}  // namespace bash_tool_scope


// ── Destructive-command guardrail ──
// Splits the command into simple segments, then checks each segment's program
// and arguments. Quotes are stripped, so 'rm' -rf "/" is caught too.

namespace {

std::vector<std::string> split_segments(const std::string& command) {
  std::vector<std::string> segments;
  std::string cur;
  for (size_t i = 0; i < command.size(); ++i) {
    char c = command[i];
    bool sep = c == ';' || c == '\n' || c == '|' || c == '&' ||
               (c == '(' || c == ')' || c == '`');
    if (sep) {
      segments.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  segments.push_back(cur);
  return segments;
}

std::vector<std::string> tokenize_segment(const std::string& segment) {
  std::vector<std::string> tokens;
  std::string cur;
  for (char c : segment) {
    if (c == '\'' || c == '"') continue;
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!cur.empty()) tokens.push_back(cur), cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) tokens.push_back(cur);
  return tokens;
}

bool has_short_flag(const std::vector<std::string>& args, char flag) {
  for (const auto& a : args) {
    if (a.size() > 1 && a[0] == '-' && a[1] != '-' && a.find(flag) != std::string::npos) return true;
  }
  return false;
}

bool has_long_flag(const std::vector<std::string>& args, const std::string& name) {
  for (const auto& a : args) {
    if (a == name) return true;
  }
  return false;
}

}  // namespace

std::string destructive_command_reason(const std::string& command) {
  for (const auto& segment : split_segments(command)) {
    auto tok = tokenize_segment(segment);
    if (tok.empty()) continue;
    // Drop leading assignments such as FOO=bar cmd.
    size_t p = 0;
    while (p < tok.size() && tok[p].find('=') != std::string::npos && tok[p][0] != '-') ++p;
    if (p >= tok.size()) continue;
    const std::string prog = tok[p].substr(tok[p].find_last_of('/') + 1);
    std::vector<std::string> args(tok.begin() + p + 1, tok.end());

    if (prog == "rm") {
      const bool recursive = has_short_flag(args, 'r') || has_short_flag(args, 'R') ||
                             has_long_flag(args, "--recursive");
      const bool force = has_short_flag(args, 'f') || has_long_flag(args, "--force");
      if (!(recursive && force)) continue;
      for (const auto& a : args) {
        if (a == "/" || a == "/*" || a == "~" || a == "~/" || a == "$HOME" || a == "$HOME/" ||
            a == "${HOME}" || a == "~/*") {
          return "blocked: recursive forced rm of '" + a + "' needs explicit user approval";
        }
      }
    } else if (prog == "git") {
      if (args.empty()) continue;
      const std::string sub = args[0];
      if (sub == "push") {
        for (const auto& a : args) {
          if (a == "--force" || a == "-f" || a == "--force-with-lease=" ||
              (a.rfind("--force", 0) == 0 && a.rfind("--force-with-lease", 0) != 0)) {
            return "blocked: git push --force needs explicit user approval";
          }
        }
        // Short combined flags such as -fu.
        for (const auto& a : args) {
          if (a.size() > 1 && a[0] == '-' && a[1] != '-' && a.find('f') != std::string::npos) {
            return "blocked: git push --force needs explicit user approval";
          }
        }
      } else if (sub == "reset" && has_long_flag(args, "--hard")) {
        return "blocked: git reset --hard discards uncommitted work; needs explicit user approval";
      } else if (sub == "clean" && has_short_flag(args, 'f') && !has_short_flag(args, 'n')) {
        return "blocked: git clean -f deletes untracked files; needs explicit user approval";
      }
    } else if (prog.rfind("mkfs", 0) == 0 || prog == "shutdown" || prog == "reboot" ||
               prog == "poweroff" || prog == "halt") {
      return "blocked: '" + prog + "' needs explicit user approval";
    } else if (prog == "dd") {
      for (const auto& a : args) {
        if (a.rfind("of=/dev/", 0) == 0) return "blocked: dd writing to a device needs explicit user approval";
      }
    }
  }
  return "";
}

static bool is_safe_command(const std::string& command, std::string& warning) {
  bool in_single_quote = false;
  bool in_double_quote = false;

  for (size_t i = 0; i < command.length(); ++i) {
    char c = command[i];

    if (!in_single_quote && c == '\\' && i + 1 < command.length()) {
      i++;
      continue;
    }

    if (c == '\'' && !in_double_quote) {
      in_single_quote = !in_single_quote;
      continue;
    }

    if (c == '"' && !in_single_quote) {
      in_double_quote = !in_double_quote;
      continue;
    }

    if (!in_single_quote && !in_double_quote && c == '<' && i + 1 < command.length() && command[i + 1] == '<') {
      size_t pos = i + 2;

      if (pos < command.length() && command[pos] == '<') {
        i = pos;
        continue;
      }

      bool strip_tabs = false;
      if (pos < command.length() && command[pos] == '-') {
        strip_tabs = true;
        pos++;
      }

      while (pos < command.length() && (command[pos] == ' ' || command[pos] == '\t')) {
        pos++;
      }

      if (pos >= command.length()) break;

      std::string label;
      char quote = 0;
      if (command[pos] == '\'' || command[pos] == '"') {
        quote = command[pos];
        pos++;
        while (pos < command.length()) {
          char ch = command[pos];
          if (ch == quote) {
            pos++;
            break;
          }
          label += ch;
          pos++;
        }
      } else {
        while (pos < command.length()) {
          char ch = command[pos];
          if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_') {
            label += ch;
            pos++;
          } else {
            break;
          }
        }
      }

      if (label.empty()) {
        i = pos;
        continue;
      }

      // Valid heredoc markers in Bash must start with an alpha character or underscore [a-zA-Z_]
      if (!(std::isalpha(static_cast<unsigned char>(label[0])) || label[0] == '_')) {
        i = pos;
        continue;
      }

      bool valid_identifier = true;
      for (char ch : label) {
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-') {
          valid_identifier = false;
          break;
        }
      }
      if (!valid_identifier) {
        i = pos;
        continue;
      }

      size_t line_end = command.find('\n', pos);
      if (line_end == std::string::npos) {
        line_end = command.length();
      } else {
        line_end++;
      }

      bool found = false;
      size_t search_pos = line_end;

      while (search_pos < command.length()) {
        size_t next_line = command.find('\n', search_pos);
        std::string_view line;
        if (next_line == std::string::npos) {
          line = std::string_view(command).substr(search_pos);
          search_pos = command.length();
        } else {
          line = std::string_view(command).substr(search_pos, next_line - search_pos);
          search_pos = next_line + 1;
        }

        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1);
        }

        if (strip_tabs) {
          while (!line.empty() && line.front() == '\t') {
            line.remove_prefix(1);
          }
        }

        if (line == label) {
          found = true;
          break;
        }
      }

      if (!found) {
        warning = "Syntax Error: Heredoc marker '" + label + "' is not terminated. "
                  "Make sure you close the heredoc on its own line.";
        return false;
      }

      i = pos;
    }
  }

  return true;
}



static std::string generate_unique_tool_file_name() {
  auto now = std::chrono::system_clock::now().time_since_epoch();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
  
  std::random_device rd;
  std::mt19937 generator(rd());
  std::uniform_int_distribution<int> distribution(0, 61);
  
  static const char charset[] =
      "0123456789"
      "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
      "abcdefghijklmnopqrstuvwxyz";
  std::string suffix;
  suffix.reserve(12);
  for (int i = 0; i < 12; ++i) {
    suffix += charset[distribution(generator)];
  }
  
  return "tool_" + std::to_string(ms) + suffix;
}

static std::string get_tool_output_dir() {
    // Truncated command output is written here. Configurable via
    // QCODE_TOOL_OUTPUT_DIR / OPENCODE_TOOL_OUTPUT_DIR; falls back to a
    // cache dir under HOME (or /tmp) so no absolute path is hardcoded.
    if (const char* d = std::getenv("QCODE_TOOL_OUTPUT_DIR")) return d;
    if (const char* d = std::getenv("OPENCODE_TOOL_OUTPUT_DIR")) return d;
    if (const char* h = std::getenv("HOME")) return std::string(h) + "/.cache/qcode/tool-output";
    return "/tmp/qcode-tool-output";
}

static void trim_incomplete_utf8_suffix(std::string& text) {
  if (text.empty()) return;
  auto lead = text.size() - 1;
  while (lead > 0 &&
         (static_cast<unsigned char>(text[lead]) & 0xC0U) == 0x80U) {
    --lead;
  }
  const auto first = static_cast<unsigned char>(text[lead]);
  size_t expected = 1;
  if ((first & 0xE0U) == 0xC0U) expected = 2;
  else if ((first & 0xF0U) == 0xE0U) expected = 3;
  else if ((first & 0xF8U) == 0xF0U) expected = 4;
  if (lead + expected > text.size()) text.resize(lead);
}

std::string BashTool::run_shell(const std::string& command,
                                const std::string& cwd, int timeout_ms,
                                std::optional<int> max_chars,
                                std::optional<int> max_lines, int& exit_code,
                                std::shared_ptr<std::atomic<bool>> abort_flag) {
  constexpr size_t kReadBufferSize = 4096;
  // Hard ceiling on inline capture so a huge or negative max_output_chars
  // (negative values wrap to a huge size_t) can never buffer unbounded output.
  constexpr size_t kMaxInlineChars = 8 * 1024 * 1024;
  size_t char_limit = 4096;
  if (max_chars.has_value()) {
    char_limit = *max_chars < 0 ? 0 : static_cast<size_t>(*max_chars);
  }
  char_limit = std::min(char_limit, kMaxInlineChars);
  const auto line_limit = max_lines.value_or(0);

  exit_code = -1;
  const auto cmd = android_shell_prelude() + "cd -- " + shell_quote_literal(cwd) +
                   " 2>/dev/null; " + command;

  // Launch the child in its own transient systemd scope when available. The
  // argv is built before fork so the child only calls async-signal-safe exec
  // helpers; the user's command remains one argv element, unchanged.
  const char* shell = resolve_shell_path();
  const bool use_scope = bash_tool_scope::process_scope_available();
  const std::string scope_path =
      use_scope ? bash_tool_scope::process_systemd_run_path() : std::string();
  auto plain_argv_s =
      bash_tool_scope::build_scope_argv(false, "", bash_tool_scope::process_scope_config(),
                                        shell, cmd);
  auto scoped_argv_s =
      use_scope ? bash_tool_scope::build_scope_argv(
                      true, scope_path,
                      bash_tool_scope::process_scope_config(), shell, cmd)
                : std::vector<std::string>();

  auto argv_pointers = [](std::vector<std::string>& args) {
    std::vector<char*> ptrs;
    ptrs.reserve(args.size() + 1);
    for (auto& a : args) ptrs.push_back(a.data());
    ptrs.push_back(nullptr);
    return ptrs;
  };
  auto plain_argv = argv_pointers(plain_argv_s);
  auto scoped_argv = argv_pointers(scoped_argv_s);

  const auto dir_path = get_tool_output_dir();
  std::error_code ec;
  std::filesystem::create_directories(dir_path, ec);
  const auto file_path =
      dir_path + "/" + generate_unique_tool_file_name();
  std::ofstream output_file(file_path, std::ios::out | std::ios::binary);

  int pipefds[2];
  if (pipe(pipefds) < 0) {
    output_file.close();
    std::filesystem::remove(file_path, ec);
    return "Error: Failed to create pipe";
  }

  pid_t pid = fork();
  if (pid < 0) {
    close(pipefds[0]);
    close(pipefds[1]);
    output_file.close();
    std::filesystem::remove(file_path, ec);
    return "Error: Failed to fork process";
  }

  if (pid == 0) {
    // Child process
    close(pipefds[0]); // close read end
    dup2(pipefds[1], STDOUT_FILENO);
    dup2(pipefds[1], STDERR_FILENO);
    close(pipefds[1]);

    // Set process group so we can kill child and its descendants
    setpgid(0, 0);

    prepare_child_shell_env();
    if (use_scope) {
      execv(scope_path.c_str(), scoped_argv.data());
      // systemd-run could not even be exec'd (e.g. removed after the probe):
      // fall back to the plain shell so the command is not lost.
    }
    execv(shell, plain_argv.data());
    exit(127);
  }

  // Parent process
  close(pipefds[1]); // close write end
  int fd = pipefds[0];

  // Set O_NONBLOCK on the read end
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);

  std::array<char, kReadBufferSize> buffer;
  std::string inline_output;
  size_t total_size = 0;
  size_t line_count = 0;
  std::optional<size_t> truncate_index;
  std::optional<size_t> line_boundary;
  bool is_aborted = false;
  bool timed_out = false;
  constexpr size_t kMaxSpoolBytes = 8 * 1024 * 1024;
  const auto started = std::chrono::steady_clock::now();

  fd_set read_fds;
  struct timeval timeout_tv;

  while (true) {
    if (abort_flag && abort_flag->load()) {
      is_aborted = true;
      break;
    }
    if (timeout_ms > 0 &&
        std::chrono::steady_clock::now() - started >=
            std::chrono::milliseconds(timeout_ms)) {
      timed_out = true;
      break;
    }

    FD_ZERO(&read_fds);
    FD_SET(fd, &read_fds);
    timeout_tv.tv_sec = 0;
    timeout_tv.tv_usec = 50000; // Check abort_flag every 50ms

    int ret = select(fd + 1, &read_fds, nullptr, nullptr, &timeout_tv);
    if (ret > 0) {
      if (FD_ISSET(fd, &read_fds)) {
        ssize_t bytes_read = read(fd, buffer.data(), buffer.size());
        if (bytes_read > 0) {
          if (output_file.is_open() && total_size < kMaxSpoolBytes) {
            const auto room = kMaxSpoolBytes - total_size;
            output_file.write(
                buffer.data(),
                static_cast<std::streamsize>(
                    std::min(room, static_cast<size_t>(bytes_read))));
          }

          auto chunk_inline_size = static_cast<size_t>(bytes_read);
          if (!truncate_index.has_value()) {
            if (total_size + bytes_read > char_limit) {
              truncate_index = char_limit;
            }

            if (line_limit > 0 && !line_boundary.has_value()) {
              for (ssize_t i = 0; i < bytes_read; ++i) {
                if (buffer[i] != '\n') continue;
                ++line_count;
                if (line_count == static_cast<size_t>(line_limit)) {
                  line_boundary = total_size + i + 1;
                  break;
                }
              }
            }

            if (line_boundary.has_value() &&
                total_size + bytes_read > line_boundary.value() &&
                (!truncate_index.has_value() ||
                 line_boundary.value() < truncate_index.value())) {
              truncate_index = line_boundary;
            }
            if (truncate_index.has_value()) {
              chunk_inline_size =
                  truncate_index.value() > total_size
                      ? std::min(static_cast<size_t>(bytes_read),
                                 truncate_index.value() - total_size)
                      : 0;
            } else if (line_boundary.has_value()) {
              chunk_inline_size = std::min(
                  static_cast<size_t>(bytes_read), line_boundary.value() - total_size);
            }
            inline_output.append(buffer.data(), chunk_inline_size);
          }
          total_size += bytes_read;
        } else if (bytes_read == 0) {
          // EOF
          break;
        } else {
          if (errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
          }
          break; // Read error
        }
      }
    } else if (ret < 0) {
      if (errno == EINTR) continue;
      break; // Select error
    }
  }

  close(fd);

  if (is_aborted || timed_out) {
    // Kill the whole process group
    kill(-pid, SIGTERM);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    kill(-pid, SIGKILL);
  }

  int status = 0;
  waitpid(pid, &status, 0);
  exit_code = status;
  if (exit_code != 0 && WIFEXITED(exit_code)) {
    exit_code = WEXITSTATUS(exit_code);
  }
  output_file.close();

  if (is_aborted) {
    return utils::sanitize_utf8(inline_output + "\n\n[Tool execution aborted]");
  }
  if (timed_out) {
    return utils::sanitize_utf8(inline_output + "\n\n[Tool execution timed out after " +
           std::to_string(timeout_ms) + "ms]");
  }

  if (!truncate_index.has_value()) {
    std::filesystem::remove(file_path, ec);
    return utils::sanitize_utf8(inline_output);
  }

  trim_incomplete_utf8_suffix(inline_output);
  if (!output_file) {
    LOG_ERROR("BashTool: failed to write full output to {}", file_path);
  }

  return utils::sanitize_utf8(inline_output + "\n\n" +
      "[Output truncated at " + std::to_string(truncate_index.value()) +
      " characters (total " + std::to_string(total_size) +
      "). Full output saved to " + file_path + "]\n" +
      "Inspect the saved output with targeted range reads (for example: nl -ba " + file_path + " | sed -n '<start>,<end>p') or a one-pass rg/python summarizer; avoid raw full-file dumps. " +
      "If you truly need more inline text, request the smallest useful output budget (for bash, max_output_chars); large values can bloat context.");
}

// ── Bounded bash concurrency limiter ──
//
// Replaces the old process-wide `g_bash_exec_mutex` (commit 43b9dd24) which
// serialized EVERY bash command in the process: a single long-running
// command stalled all parallel subagents, and waiting threads could not be
// interrupted while blocked on std::mutex::lock(). The limiter admits up to
// `slots()` concurrent commands (a small multiple of hardware concurrency)
// and waiters poll the abort flag so cancelled tasks never wedge.
class BashConcurrencyLimiter {
 public:
  static BashConcurrencyLimiter& instance() {
    static BashConcurrencyLimiter inst;
    return inst;
  }

  // Acquires an execution slot. Returns false if the abort flag fired while
  // waiting (caller must not launch a shell). Never blocks indefinitely on
  // abort: waiters wake at least every 50ms to re-check the flag.
  bool acquire(const std::shared_ptr<std::atomic<bool>>& abort_flag) {
    const size_t limit = slots();
    std::unique_lock<std::mutex> lock(mutex_);
    while (in_use_ >= limit) {
      if (abort_flag && abort_flag->load()) return false;
      cv_.wait_for(lock, std::chrono::milliseconds(50));
    }
    if (abort_flag && abort_flag->load()) return false;
    ++in_use_;
    return true;
  }

  void release() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      --in_use_;
    }
    cv_.notify_one();
  }

  // Slot count: QCODE_BASH_MAX_CONCURRENT=N overrides (read live so tests
  // can tighten/loosen it); otherwise clamp(hardware_concurrency, 4, 16).
  size_t slots() const {
    if (const char* env = std::getenv("QCODE_BASH_MAX_CONCURRENT")) {
      try {
        const int v = std::stoi(env);
        if (v >= 1) return static_cast<size_t>(v);
      } catch (...) {}
    }
    size_t hw = default_slots_.load();
    if (hw == 0) {
      unsigned hc = std::thread::hardware_concurrency();
      if (hc == 0) hc = 4;
      hw = std::clamp<unsigned>(hc, 4, 16);
      default_slots_.store(hw);
    }
    return hw;
  }

 private:
  BashConcurrencyLimiter() = default;

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  size_t in_use_ = 0;
  mutable std::atomic<size_t> default_slots_{0};
};

// RAII slot guard: releases the slot on every early-return path of exec_run.
class BashSlotGuard {
 public:
  explicit BashSlotGuard(BashConcurrencyLimiter& limiter) : limiter_(limiter) {}
  ~BashSlotGuard() { if (held_) limiter_.release(); }
  BashSlotGuard(const BashSlotGuard&) = delete;
  BashSlotGuard& operator=(const BashSlotGuard&) = delete;

  bool try_acquire(const std::shared_ptr<std::atomic<bool>>& abort_flag) {
    held_ = limiter_.acquire(abort_flag);
    return held_;
  }

 private:
  BashConcurrencyLimiter& limiter_;
  bool held_ = false;
};

JsonValue BashTool::exec_run(const JsonValue& args, const ToolExecutionContext& context) {
  // Bound concurrent shell execution process-wide (was: full serialization).
  BashSlotGuard slot(BashConcurrencyLimiter::instance());

  std::string desc = args.value("description", "");

  // If abort was requested while waiting for a slot, return immediately
  // without launching a shell.
  if (!slot.try_acquire(context.abort_flag)) {
    JsonValue result;
    result["title"] = desc.empty() ? "bash" : desc;
    result["output"] = "Error: Tool execution aborted by user";
    result["metadata"]["exit"] = -1;
    result["metadata"]["description"] = desc;
    result["metadata"]["backgrounded"] = false;
    return result;
  }

  LOG_DEBUG("BashTool: exec_run timeout={}", args.value("timeout", 30000));
  std::string command = args.value("command", "");
  if (command.empty()) {
    JsonValue err;
    err["error"] = "mode=run requires command";
    return err;
  }
  if (desc.empty()) desc = derive_bash_description(command);

  // Safety checks
  std::string warning;
  if (!is_safe_command(command, warning)) {
    JsonValue err;
    err["error"] = warning;
    return err;
  }
  std::string denied = destructive_command_reason(command);
  if (!denied.empty()) {
    LOG_WARN("BashTool: {} | command: {}", denied, command);
    JsonValue err;
    err["error"] = denied;
    return err;
  }

  std::string cwd = resolve_cwd(args.value("workdir", ""), context.workspace);
  int timeout = args.value("timeout", 120000);

  std::optional<int> max_chars, max_lines;
  if (args.contains("max_output_chars")) max_chars = args["max_output_chars"].get<int>();
  if (args.contains("max_output_lines")) max_lines = args["max_output_lines"].get<int>();

  int exit_code = 0;
  LOG_INFO("BashTool: run cwd={} timeout={}ms command={}", cwd, timeout, command);
  auto output =
      run_shell(command, cwd, timeout, max_chars, max_lines, exit_code, context.abort_flag);
  LOG_INFO("BashTool: exit={} cwd={}", exit_code, cwd);

  JsonValue result;
  result["title"] = desc;
  result["output"] = output;
  result["metadata"]["exit"] = exit_code;
  result["metadata"]["description"] = desc;
  result["metadata"]["backgrounded"] = false;
  return result;
}

JsonValue BashTool::exec_background(const JsonValue& args, const ToolExecutionContext& context) {
  std::string command = args.value("command", "");
  if (command.empty()) {
    JsonValue err;
    err["error"] = "mode=background requires command";
    return err;
  }
  std::string desc = args.value("description", "");
  if (desc.empty()) desc = derive_bash_description(command);

  // Safety checks
  std::string warning;
  if (!is_safe_command(command, warning)) {
    JsonValue err;
    err["error"] = warning;
    return err;
  }
  std::string denied = destructive_command_reason(command);
  if (!denied.empty()) {
    LOG_WARN("BashTool: {} | command: {}", denied, command);
    JsonValue err;
    err["error"] = denied;
    return err;
  }

  std::string task_id = generate_task_id();
  std::string cwd = resolve_cwd(args.value("workdir", ""), context.workspace);
  int timeout = args.value("timeout", 120000);
  (void)timeout;

  // Spawn background process
  const std::string cmd = android_shell_prelude() + "cd -- " +
                          shell_quote_literal(cwd) + " 2>/dev/null; " + command;
  const char* shell = resolve_shell_path();
  const bool use_scope = bash_tool_scope::process_scope_available();
  const std::string scope_path =
      use_scope ? bash_tool_scope::process_systemd_run_path() : std::string();
  auto plain_argv_s =
      bash_tool_scope::build_scope_argv(false, "", bash_tool_scope::process_scope_config(),
                                        shell, cmd);
  auto scoped_argv_s =
      use_scope ? bash_tool_scope::build_scope_argv(
                      true, scope_path,
                      bash_tool_scope::process_scope_config(), shell, cmd)
                : std::vector<std::string>();
  auto argv_pointers = [](std::vector<std::string>& args) {
    std::vector<char*> ptrs;
    ptrs.reserve(args.size() + 1);
    for (auto& a : args) ptrs.push_back(a.data());
    ptrs.push_back(nullptr);
    return ptrs;
  };
  auto plain_argv = argv_pointers(plain_argv_s);
  auto scoped_argv = argv_pointers(scoped_argv_s);

  pid_t pid = fork();
  if (pid == 0) {
    // Child process
    prepare_child_shell_env();
    if (use_scope) {
      execv(scope_path.c_str(), scoped_argv.data());
      // Fall back if systemd-run disappeared after the availability probe.
    }
    execv(shell, plain_argv.data());
    _exit(1);
  } else if (pid > 0) {
    // Parent
    BackgroundRegistry::instance().register_task(task_id, pid, command, cwd, "");
    JsonValue result;
    result["title"] = "Background: " + command.substr(0, 60);
    result["output"] = "Started background command (task ID: " + task_id + "). Use bash with mode=status to check status.";
    result["metadata"]["run_in_background"] = true;
    result["metadata"]["backgroundTaskId"] = task_id;
    return result;
  }

  JsonValue err;
  err["error"] = "Failed to fork process";
  return err;
}

JsonValue BashTool::exec_list() {
  auto tasks = BackgroundRegistry::instance().list_task_details();
  if (tasks.empty()) {
    JsonValue result;
    result["title"] = "bash list";
    result["output"] = "No background tasks.";
    result["metadata"]["count"] = 0;
    result["metadata"]["tasks"] = JsonValue::array();
    return result;
  }

  std::stringstream ss;
  for (const auto& t : tasks) {
    auto runtime = std::chrono::duration_cast<std::chrono::seconds>(
      (t.end_time.time_since_epoch() > std::chrono::system_clock::time_point().time_since_epoch()
        ? t.end_time : std::chrono::system_clock::now()) - t.start_time).count();
    ss << "- " << t.id << ": " << t.status << " pid=" << t.pid
       << " runtime=" << runtime << "s cmd=\"" << t.command << "\"\n";
  }
  JsonValue result;
  result["title"] = "bash list (" + std::to_string(tasks.size()) + ")";
  result["output"] = ss.str();
  result["metadata"]["count"] = tasks.size();
  return result;
}

JsonValue BashTool::exec_status(const JsonValue& args) {
  std::string id = args.value("id", "");
  if (id.empty()) {
    JsonValue err;
    err["error"] = "mode=status requires id";
    return err;
  }
  auto task = BackgroundRegistry::instance().get_task(id);
  if (!task.has_value()) {
    JsonValue result;
    result["title"] = "bash status " + id;
    result["output"] = "Task " + id + " not found.";
    result["metadata"]["found"] = false;
    result["metadata"]["id"] = id;
    return result;
  }

  auto runtime = std::chrono::duration_cast<std::chrono::seconds>(
    (task->end_time.time_since_epoch() > std::chrono::system_clock::time_point().time_since_epoch()
      ? task->end_time : std::chrono::system_clock::now()) - task->start_time).count();

  std::stringstream ss;
  ss << "Task " << task->id << "\n"
     << "status: " << task->status << "\n"
     << "pid: " << task->pid << "\n"
     << "cwd: " << task->cwd << "\n"
     << "runtime: " << runtime << "s\n"
     << "outputPath: " << (task->output_path.empty() ? "unknown" : task->output_path);

  JsonValue result;
  result["title"] = "bash status " + id;
  result["output"] = ss.str();
  result["metadata"]["found"] = true;
  return result;
}

JsonValue BashTool::exec_kill(const JsonValue& args) {
  std::string id = args.value("id", "");
  if (id.empty()) {
    JsonValue err;
    err["error"] = "mode=kill requires id";
    return err;
  }
  bool ok = BackgroundRegistry::instance().kill_task(id);
  JsonValue result;
  result["title"] = "bash kill " + id;
  if (ok) {
    result["output"] = "Kill signal sent for task " + id + ".";
    result["metadata"]["ok"] = true;
  } else {
    result["output"] = "Failed to kill task " + id + ": not found";
    result["metadata"]["ok"] = false;
  }
  result["metadata"]["id"] = id;
  return result;
}

JsonValue BashTool::exec_remove(const JsonValue& args) {
  std::string id = args.value("id", "");
  if (id.empty()) {
    JsonValue err;
    err["error"] = "mode=remove requires id";
    return err;
  }
  bool removed = BackgroundRegistry::instance().remove_task(id);
  JsonValue result;
  result["title"] = "bash remove " + id;
  result["output"] = removed ? "Removed task record " + id + "." : "Task " + id + " not found.";
  result["metadata"]["removed"] = removed;
  result["metadata"]["id"] = id;
  return result;
}

JsonValue BashTool::exec_cleanup(const JsonValue& args) {
  int max_age_ms = args.value("max_age_ms", 6 * 60 * 60 * 1000); // default 6 hours
  auto result = BackgroundRegistry::instance().cleanup(std::chrono::milliseconds(max_age_ms));
  JsonValue j;
  j["title"] = "bash cleanup";
  j["output"] = "Cleanup complete. Removed " + std::to_string(result.removed) +
                " task(s), kept " + std::to_string(result.kept) + ".";
  j["metadata"]["removed"] = result.removed;
  j["metadata"]["kept"] = result.kept;
  j["metadata"]["maxAgeMs"] = max_age_ms;
  return j;
}

JsonValue BashTool::execute(const JsonValue& args, const ToolExecutionContext& context) {
  std::string mode = "run";
  if (args.contains("mode")) mode = args["mode"].get<std::string>();
  else if (args.value("run_in_background", false)) mode = "background";

  JsonValue result;
  if (mode == "list") result = exec_list();
  else if (mode == "status") result = exec_status(args);
  else if (mode == "kill") result = exec_kill(args);
  else if (mode == "remove") result = exec_remove(args);
  else if (mode == "cleanup") result = exec_cleanup(args);
  else if (mode == "background") result = exec_background(args, context);
  else result = exec_run(args, context);

  utils::sanitize_json_strings(result);
  return result;
}

Tool BashTool::definition() {
  return Tool(
    "bash",
    BashToolSchema::parameters(),
    [](const JsonValue& args, const ToolExecutionContext& context) -> JsonValue {
      return BashTool::execute(args, context);
    }
  );
}

}  // namespace qcode
