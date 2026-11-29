#include <qcode/session/environment_info.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

namespace qcode {
namespace {

std::string trim_ws(std::string s) {
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
    s.pop_back();
  }
  size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\n' || s[start] == '\r')) {
    ++start;
  }
  return s.substr(start);
}

std::string format_date_line() {
  const std::time_t now = std::time(nullptr);
  std::tm tm_buf{};
  if (localtime_r(&now, &tm_buf) == nullptr) {
    return "unknown";
  }
  char date_buf[64]{};
  if (std::strftime(date_buf, sizeof(date_buf), "%Y-%m-%d (%a)", &tm_buf) == 0) {
    return "unknown";
  }
  char tz_buf[64]{};
  if (std::strftime(tz_buf, sizeof(tz_buf), "%Z", &tm_buf) == 0 || tz_buf[0] == '\0') {
    std::strftime(tz_buf, sizeof(tz_buf), "%z", &tm_buf);
  }
  std::string out = date_buf;
  if (tz_buf[0] != '\0') {
    out += ", timezone ";
    out += tz_buf;
  }
  return out;
}

std::string format_os_line() {
  struct utsname u{};
  if (uname(&u) != 0) {
    return "unknown";
  }
  std::string out = u.sysname;
  if (u.release[0] != '\0') {
    out += " ";
    out += u.release;
  }
  if (u.machine[0] != '\0') {
    out += " (";
    out += u.machine;
    out += ")";
  }
  return out;
}

struct CmdResult {
  bool ok = false;
  std::string stdout_text;
};

CmdResult run_git_with_timeout(const std::vector<const char*>& argv, int timeout_ms) {
  CmdResult res;
  int pipefd[2]{-1, -1};
  if (pipe(pipefd) != 0) return res;

  const pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    return res;
  }
  if (pid == 0) {
    close(pipefd[0]);
    dup2(pipefd[1], STDOUT_FILENO);
    close(pipefd[1]);
    const int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
    execvp("git", const_cast<char* const*>(argv.data()));
    _exit(127);
  }

  close(pipefd[1]);
  const int flags = fcntl(pipefd[0], F_GETFL, 0);
  if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  std::array<char, 1024> buf{};
  bool eof = false;
  bool timed_out = false;

  while (!eof) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      timed_out = true;
      break;
    }
    const int remaining_ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
    struct pollfd pfd{pipefd[0], POLLIN, 0};
    const int pr = poll(&pfd, 1, remaining_ms > 0 ? remaining_ms : 1);
    if (pr < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (pr == 0) {
      timed_out = true;
      break;
    }
    while (true) {
      const ssize_t n = read(pipefd[0], buf.data(), buf.size());
      if (n > 0) {
        if (res.stdout_text.size() < 64 * 1024) {
          res.stdout_text.append(buf.data(), static_cast<size_t>(n));
        }
      } else if (n == 0) {
        eof = true;
        break;
      } else {
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        if (errno == EINTR) continue;
        eof = true;
        break;
      }
    }
  }
  close(pipefd[0]);

  if (timed_out) {
    kill(pid, SIGKILL);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  if (!timed_out && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
    res.ok = true;
  }
  return res;
}

std::string compute_git_summary(const std::string& workspace) {
  if (workspace.empty()) return "not a git repository";
  std::error_code ec;
  if (!std::filesystem::is_directory(workspace, ec)) {
    return "not a git repository";
  }

  constexpr int kGitTimeoutMs = 1000;
  const CmdResult branch_res = run_git_with_timeout(
      {"git", "-C", workspace.c_str(), "rev-parse", "--abbrev-ref", "HEAD", nullptr},
      kGitTimeoutMs);
  if (!branch_res.ok) {
    return "not a git repository";
  }
  const std::string branch = trim_ws(branch_res.stdout_text);
  if (branch.empty()) {
    return "not a git repository";
  }

  // Branch only. The system prompt precedes the conversation, so any
  // dirty-file count would invalidate the provider's whole prompt cache on
  // every edit; the branch alone changes rarely.
  return "branch " + branch;
}

std::string cached_git_summary(const std::string& workspace) {
  struct Entry {
    std::string summary;
    std::chrono::steady_clock::time_point expires_at;
  };
  static std::mutex mu;
  static std::unordered_map<std::string, Entry> cache;

  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> lock(mu);
    auto it = cache.find(workspace);
    if (it != cache.end() && now < it->second.expires_at) {
      return it->second.summary;
    }
  }

  std::string summary = compute_git_summary(workspace);
  {
    std::lock_guard<std::mutex> lock(mu);
    cache[workspace] = Entry{summary, std::chrono::steady_clock::now() + std::chrono::seconds(30)};
  }
  return summary;
}

}  // namespace

std::string environment_block(const std::string& workspace) {
  std::ostringstream ss;
  ss << "### Environment\n";
  ss << "- Date: " << format_date_line() << "\n";
  ss << "- OS: " << format_os_line() << "\n";
  ss << "- Workspace: " << (workspace.empty() ? "(none)" : workspace) << "\n";
  ss << "- Git: " << cached_git_summary(workspace);
  return ss.str();
}

}  // namespace qcode
