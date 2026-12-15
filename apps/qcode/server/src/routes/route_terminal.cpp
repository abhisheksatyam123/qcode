#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include "routes_internal.h"
#include "http_utils.h"
#include "workspace_fs.h"

#include <qcode/core/logger.h>
#include <qcode/session/session_store.h>
#include <qcode/tools/image_tool.h>

#include <nlohmann/json.hpp>

#include <pty.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <fcntl.h>
#include <csignal>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace qcode {
namespace server {

namespace {

constexpr size_t kReplayCapBytes = 256 * 1024;
constexpr int kMaxCols = 500;
constexpr int kMaxRows = 200;

// Decodes base64 (whitespace-tolerant). Returns false on invalid characters.
bool base64_decode(const std::string& in, std::string& out) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    int acc = 0, bits = 0;
    for (char c : in) {
        if (c == '=') break;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        const int v = val(c);
        if (v < 0) return false;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xff));
        }
    }
    return true;
}

std::string pick_shell() {
    auto usable = [](const char* p) {
        return p && *p && ::access(p, X_OK) == 0;
    };
    if (const char* sh = std::getenv("SHELL"); usable(sh)) return sh;
    if (usable("/bin/bash")) return "/bin/bash";
    return "/bin/sh";
}

int clamp_dim(int v, int fallback, int maxv) {
    if (v <= 0) return fallback;
    return v > maxv ? maxv : v;
}

// One interactive shell per chat session, spawned under a PTY in the
// session's workspace. Output chunks are sequence-numbered so a stream can
// replay what it missed; a capped ring keeps the last 256 KiB.
struct Terminal {
    std::string session_id;
    std::string cwd;
    pid_t pid = -1;
    int master_fd = -1;

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::string> chunks;
    uint64_t base_seq = 0;   // seq of chunks.front()
    uint64_t next_seq = 0;   // seq one past the newest chunk
    size_t buffered = 0;
    bool dead = false;
    bool closing = false;    // kill requested; replaceable on next spawn
    int exit_code = -1;
    std::atomic<bool> stop{false};
    std::thread reader;

    ~Terminal() {
        terminate(true);
        if (reader.joinable()) reader.join();
    }

    bool replaceable() {
        std::lock_guard<std::mutex> lock(mutex);
        return dead || closing;
    }

    void append_chunk(const char* data, size_t n) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (dead) return;
            chunks.emplace_back(data, n);
            buffered += n;
            ++next_seq;
            while (buffered > kReplayCapBytes && chunks.size() > 1) {
                buffered -= chunks.front().size();
                chunks.pop_front();
                ++base_seq;
            }
        }
        cv.notify_all();
    }

    // Blocking write to the PTY master. The fd is dup'ed first so a racing
    // reader-thread close (and possible fd reuse) cannot corrupt the write.
    bool write_all(const std::string& data) {
        int fd = -1;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (dead || closing || master_fd < 0) return false;
            fd = ::fcntl(master_fd, F_DUPFD_CLOEXEC, 0);
            if (fd < 0) return false;
        }
        size_t off = 0;
        bool ok = true;
        while (off < data.size()) {
            ssize_t n = ::write(fd, data.data() + off, data.size() - off);
            if (n > 0) { off += static_cast<size_t>(n); continue; }
            if (n < 0 && errno == EINTR) continue;
            ok = false;
            break;
        }
        ::close(fd);
        return ok;
    }

    void resize(int cols, int rows) {
        std::lock_guard<std::mutex> lock(mutex);
        if (dead || master_fd < 0) return;
        winsize ws{};
        ws.ws_col = static_cast<unsigned short>(cols);
        ws.ws_row = static_cast<unsigned short>(rows);
        ::ioctl(master_fd, TIOCSWINSZ, &ws);
    }

    void terminate(bool force) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            closing = true;
        }
        stop.store(true);
        if (pid > 0) {
            if (::killpg(pid, force ? SIGKILL : SIGHUP) != 0) {
                ::kill(pid, force ? SIGKILL : SIGHUP);
            }
        }
        cv.notify_all();
    }

    void reader_loop() {
        char buf[8192];
        while (!stop.load()) {
            pollfd pfd{master_fd, POLLIN, 0};
            int r = ::poll(&pfd, 1, 250);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) continue;
            if ((pfd.revents & POLLIN) == 0) {
                if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
                continue;
            }
            ssize_t n = ::read(master_fd, buf, sizeof(buf));
            if (n > 0) {
                append_chunk(buf, static_cast<size_t>(n));
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            break;  // EOF, or EIO once the slave side is gone
        }
        // Reap: brief grace for SIGHUP to take effect, then force it.
        int status = 0;
        pid_t w = 0;
        for (int i = 0; i < 20 && w == 0; ++i) {
            w = ::waitpid(pid, &status, WNOHANG);
            if (w == 0) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (w == 0) {
            ::killpg(pid, SIGKILL);
            do {
                w = ::waitpid(pid, &status, 0);
            } while (w < 0 && errno == EINTR);
        }
        int code = -1;
        if (w > 0) {
            if (WIFEXITED(status)) code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            exit_code = code;
            dead = true;
            const int fd = master_fd;
            master_fd = -1;
            if (fd >= 0) ::close(fd);
        }
        cv.notify_all();
    }
};

std::mutex g_terminals_mutex;
std::unordered_map<std::string, std::shared_ptr<Terminal>> g_terminals;

std::shared_ptr<Terminal> find_terminal(const std::string& sid) {
    std::lock_guard<std::mutex> lock(g_terminals_mutex);
    auto it = g_terminals.find(sid);
    return it == g_terminals.end() ? nullptr : it->second;
}

std::shared_ptr<Terminal> get_or_spawn_terminal(const std::string& sid, const std::string& cwd,
                                                 int cols, int rows) {
    std::shared_ptr<Terminal> stale;
    {
        std::lock_guard<std::mutex> lock(g_terminals_mutex);
        auto it = g_terminals.find(sid);
        if (it != g_terminals.end()) {
            if (!it->second->replaceable() && it->second->cwd == cwd) return it->second;
            stale = it->second;
            g_terminals.erase(it);
        }
    }
    if (stale) {
        // Session workspace changed (or the shell died): kill and reap the old
        // shell before spawning one in the new root.
        stale->terminate(true);
        stale.reset();
    }

    auto term = std::make_shared<Terminal>();
    term->session_id = sid;
    term->cwd = cwd;

    winsize ws{};
    ws.ws_col = static_cast<unsigned short>(cols);
    ws.ws_row = static_cast<unsigned short>(rows);

    int master = -1;
    pid_t pid = ::forkpty(&master, nullptr, nullptr, &ws);
    if (pid == 0) {
        // Child: session leader with the PTY slave as controlling terminal.
        if (::chdir(cwd.c_str()) != 0) ::_exit(127);
        ::setenv("TERM", "xterm-256color", 1);
        const std::string shell = pick_shell();
        ::execl(shell.c_str(), shell.c_str(), "-i", nullptr);
        ::_exit(127);
    }
    if (pid < 0 || master < 0) {
        LOG_ERROR("terminal spawn failed for session {}: {}", sid, std::strerror(errno));
        return nullptr;
    }
    term->pid = pid;
    term->master_fd = master;
    term->reader = std::thread([term] { term->reader_loop(); });
    LOG_INFO("terminal spawned session={} pid={} cwd={} {}x{}", sid, pid, cwd, cols, rows);

    std::lock_guard<std::mutex> lock(g_terminals_mutex);
    auto it = g_terminals.find(sid);
    if (it != g_terminals.end() && !it->second->replaceable()) {
        term->terminate(true);  // lost a spawn race; the winner serves
        return it->second;
    }
    g_terminals[sid] = term;
    return term;
}

std::string terminal_cwd_for(const std::string& sid, const std::string& default_workspace) {
    std::string ws = expand_tilde(qcode::session::get_session_workspace(sid));
    if (ws.empty()) ws = expand_tilde(default_workspace);
    std::error_code ec;
    if (ws.empty() || !std::filesystem::is_directory(ws, ec)) {
        if (const char* home = std::getenv("HOME"); home && *home) return home;
        return "/";
    }
    return ws;
}

std::string output_line(const std::string& chunk) {
    nlohmann::json j{{"type", "output"},
                     {"data", qcode::ImageTool::base64_encode(chunk)}};
    return j.dump() + "\n";
}

}  // namespace

void shutdown_terminals() {
    std::vector<std::shared_ptr<Terminal>> all;
    {
        std::lock_guard<std::mutex> lock(g_terminals_mutex);
        for (auto& [sid, term] : g_terminals) all.push_back(term);
        g_terminals.clear();
    }
    for (auto& term : all) term->terminate(true);
}

void register_terminal_routes(httplib::Server& svr, const std::string& default_workspace) {
    // NDJSON stream: replay then live output, heartbeat while idle, one
    // exit line when the shell dies. Spawns the shell on first connect.
    svr.Get("/session/([^/]+)/terminal/stream",
            [default_workspace](const httplib::Request& req, httplib::Response& res) {
        const std::string sid = url_decode(req.matches[1]);
        const int cols = clamp_dim(atoi(req.get_param_value("cols").c_str()), 80, kMaxCols);
        const int rows = clamp_dim(atoi(req.get_param_value("rows").c_str()), 24, kMaxRows);
        auto term = get_or_spawn_terminal(sid, terminal_cwd_for(sid, default_workspace), cols, rows);
        if (!term) {
            send_error(res, 500, "could not start terminal");
            return;
        }
        res.set_chunked_content_provider("application/x-ndjson; charset=utf-8",
            [term, cursor = uint64_t{0}, started_at = std::chrono::steady_clock::now(),
             last_write = std::chrono::steady_clock::now(), exit_sent = false]
            (size_t /*offset*/, httplib::DataSink& sink) mutable -> bool {
            try {
                std::vector<std::string> lines;
                bool ended = false;
                {
                    std::unique_lock<std::mutex> lock(term->mutex);
                    if (cursor == 0 && term->base_seq == 0 && term->next_seq == 0) {
                        // First call: replay starts at the oldest buffered chunk.
                        cursor = term->base_seq;
                    }
                    if (cursor >= term->next_seq && !term->dead) {
                        term->cv.wait_for(lock, std::chrono::milliseconds(500), [&] {
                            return cursor < term->next_seq || term->dead;
                        });
                    }
                    cursor = std::max(cursor, term->base_seq);
                    size_t idx = static_cast<size_t>(cursor - term->base_seq);
                    for (; idx < term->chunks.size() && lines.size() < 64; ++idx) {
                        lines.push_back(output_line(term->chunks[idx]));
                    }
                    cursor = term->base_seq + idx;
                    ended = term->dead && cursor >= term->next_seq;
                    if (ended && !exit_sent) {
                        nlohmann::json done{{"type", "exit"}, {"code", term->exit_code}};
                        lines.push_back(done.dump() + "\n");
                        exit_sent = true;
                    }
                }
                for (const auto& line : lines) {
                    if (!sink.write(line.data(), line.size())) return false;
                    last_write = std::chrono::steady_clock::now();
                }
                if (ended) {
                    sink.done();
                    return true;
                }
                auto now = std::chrono::steady_clock::now();
                if (now - last_write >= std::chrono::milliseconds(2500)) {
                    const std::string hb = "{\"type\":\"heartbeat\"}\n";
                    if (!sink.write(hb.data(), hb.size())) return false;
                    last_write = now;
                }
                (void)started_at;
                (void)term;
                return true;
            } catch (...) {
                return false;
            }
        });
        res.set_header("Cache-Control", "no-cache, no-transform");
        res.set_header("Connection", "keep-alive");
        res.set_header("X-Accel-Buffering", "no");
    });

    svr.Post("/session/([^/]+)/terminal/input",
             [](const httplib::Request& req, httplib::Response& res) {
        nlohmann::json body;
        if (!parse_object_body(req.body, res, body)) return;
        if (!check_fields(body, res, {{"data", FieldType::String}})) return;
        std::string data;
        if (!base64_decode(body.value("data", ""), data)) {
            send_error(res, 400, "invalid base64 in 'data'");
            return;
        }
        auto term = find_terminal(url_decode(req.matches[1]));
        if (!term || !term->write_all(data)) {
            send_error(res, 409, "terminal not running");
            return;
        }
        res.set_content("{}", "application/json");
    });

    svr.Post("/session/([^/]+)/terminal/resize",
             [](const httplib::Request& req, httplib::Response& res) {
        nlohmann::json body;
        if (!parse_object_body(req.body, res, body)) return;
        if (!check_fields(body, res, {{"cols", FieldType::Number}, {"rows", FieldType::Number}})) return;
        const int cols = clamp_dim(body.value("cols", 80), 80, kMaxCols);
        const int rows = clamp_dim(body.value("rows", 24), 24, kMaxRows);
        auto term = find_terminal(url_decode(req.matches[1]));
        if (!term) {
            send_error(res, 409, "terminal not running");
            return;
        }
        term->resize(cols, rows);
        res.set_content("{}", "application/json");
    });

    svr.Post("/session/([^/]+)/terminal/kill",
             [](const httplib::Request& req, httplib::Response& res) {
        auto term = find_terminal(url_decode(req.matches[1]));
        if (term) term->terminate(false);
        res.set_content("{}", "application/json");
    });
}

}  // namespace server
}  // namespace qcode
