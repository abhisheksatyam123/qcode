#include "routes_internal.h"
#include "http_utils.h"
#include "workspace_fs.h"

#include <qcode/session/session_store.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unordered_set>
#include <unistd.h>

namespace fs = std::filesystem;

namespace qcode {
namespace server {

namespace {


constexpr std::uintmax_t kMaxFsUploadBytes = 25 * 1024 * 1024;

// Validates a browser-supplied relative upload path ("folder/sub/file.txt").
// Rejects absolute paths, empty/./.. segments, control chars, and overlong
// paths. Backslashes are folded to '/' for Windows-originated drops.
bool sanitize_fs_upload_path(const std::string& raw, std::string& out) {
    std::string clean;
    clean.reserve(raw.size());
    for (char c : raw) clean.push_back(c == '\\' ? '/' : c);
    if (clean.empty() || clean.front() == '/' || clean.size() > 1024) return false;
    size_t start = 0;
    while (true) {
        const size_t slash = clean.find('/', start);
        const std::string part = slash == std::string::npos
            ? clean.substr(start) : clean.substr(start, slash - start);
        if (part.empty() || part == "." || part == ".." || part.size() > 255) return false;
        for (unsigned char c : part) {
            if (c < 0x20 || c == 0x7f) return false;
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    out = clean;
    return true;
}

std::string numbered_fs_upload_name(const std::string& name, int n) {
    const size_t dot = name.rfind('.');
    const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
    const std::string suffix = "-" + std::to_string(n);
    if (stem.size() + suffix.size() + ext.size() > 240) {
        const size_t keep = 240 > suffix.size() + ext.size()
            ? 240 - suffix.size() - ext.size() : 0;
        stem.resize(std::min(stem.size(), keep));
    }
    return stem + suffix + ext;
}

static std::string get_mime_type(const std::string& path) {
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = path.substr(dot + 1);
    for (auto& c : ext) c = std::tolower(static_cast<unsigned char>(c));
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "gif") return "image/gif";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "webp") return "image/webp";
    if (ext == "ico") return "image/x-icon";
    if (ext == "bmp") return "image/bmp";
    if (ext == "html" || ext == "htm") return "text/html; charset=utf-8";
    if (ext == "css") return "text/css; charset=utf-8";
    if (ext == "js" || ext == "mjs") return "application/javascript; charset=utf-8";
    if (ext == "json") return "application/json; charset=utf-8";
    if (ext == "xml") return "application/xml";
    if (ext == "pdf") return "application/pdf";
    if (ext == "txt" || ext == "log" || ext == "md") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

} // namespace

void register_fs_routes(httplib::Server& svr) {
svr.Get("/session/([^/]+)/files", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    std::string ws = qcode::session::get_session_workspace(sid);
    if (!ws.empty()) ws = expand_tilde(ws);
    if (ws.empty()) {
        // Fall back to the server's current working directory.
        char cwd[4096] = {0};
        if (getcwd(cwd, sizeof(cwd))) ws = cwd;
    }

    nlohmann::json j;
    j["workspace"] = ws;
    j["is_git_repo"] = false;
    j["files"] = nlohmann::json::array();
    j["diff"] = "";
    j["diff_truncated"] = false;

    if (ws.empty()) {
        res.set_content(j.dump(2), "application/json");
        return;
    }

    // A moved or deleted workspace is an error, not "not a git repo": answer
    // with the same 404 the Explorer uses so both tabs report it the same way.
    std::error_code dir_ec;
    if (!fs::is_directory(ws, dir_ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({
            {"error", "directory not found"},
            {"workspace", ws},
            {"is_git_repo", false},
            {"exists", false}
        }).dump(), "application/json");
        return;
    }

    // Detect a git repository (walk up to find .git).
    bool is_git = false;
    std::string probe = ws;
    for (int i = 0; i < 64; i++) {
        std::string dotgit = probe + "/.git";
        struct stat st;
        if (stat(dotgit.c_str(), &st) == 0) { is_git = true; break; }
        auto pos = probe.find_last_of('/');
        if (pos == std::string::npos) break;
        probe = probe.substr(0, pos);
    }
    j["is_git_repo"] = is_git;

    if (is_git) {
        // Porcelain status: type, insertions, deletions, file path.
        std::string status_cmd = "cd " + shell_quote(ws) +
            " && git -c core.quotepath=false status --porcelain=v1 --branch 2>/dev/null";
        std::string status_out = exec_capture(status_cmd);
        int insertions = 0, deletions = 0, untracked = 0, modified = 0, staged = 0;
        for (const auto& line : split_lines(status_out)) {
            if (line.empty()) continue;
            // Skip the "## branch..." header line.
            if (line.rfind("## ", 0) == 0) continue;
            std::string xy = line.substr(0, 2);
            std::string path = line.substr(3);
            // Handle renamed "R  old -> new".
            std::string fname = path;
            auto arrow = path.find(" -> ");
            if (arrow != std::string::npos) fname = path.substr(arrow + 4);
            std::string type = "modified";
            if (xy[0] == '?' && xy[1] == '?') { type = "untracked"; untracked++; }
            else if (xy[0] == 'A' || xy[1] == 'A') { type = "added"; staged++; }
            else if (xy[0] == 'M' || xy[1] == 'M') { type = "modified"; modified++; }
            else if (xy[0] == 'D' || xy[1] == 'D') { type = "deleted"; }
            else if (xy[0] == 'R') { type = "renamed"; }
            nlohmann::json fobj = {{"path", fname}, {"type", type},
                                   {"x", std::string(1, xy[0])}, {"y", std::string(1, xy[1])}};
            j["files"].push_back(fobj);
        }

        // Per-file insertion/deletion counts (ignores chmod noise). `add -N`
        // (once per request: it writes the index) lets the diffs below
        // include untracked files.
        std::string numstat_cmd = "cd " + shell_quote(ws) +
            " && git --no-pager add -N . >/dev/null 2>&1; "
            "git --no-pager diff HEAD --numstat -- . 2>/dev/null";
        std::map<std::string, std::pair<int,int>> per_file;
        for (const auto& line : split_lines(exec_capture(numstat_cmd))) {
            if (line.empty()) continue;
            // Format: "<add>\t<del>\t<path>" (binary shows '-' for counts).
            auto t1 = line.find('\t');
            if (t1 == std::string::npos) continue;
            auto t2 = line.find('\t', t1 + 1);
            if (t2 == std::string::npos) continue;
            std::string add_s = line.substr(0, t1);
            std::string del_s = line.substr(t1 + 1, t2 - t1 - 1);
            std::string fpath = line.substr(t2 + 1);
            int a = (add_s == "-" || add_s.empty()) ? 0 : std::atoi(add_s.c_str());
            int d = (del_s == "-" || del_s.empty()) ? 0 : std::atoi(del_s.c_str());
            per_file[fpath] = {a, d};
            insertions += a;
            deletions += d;
        }

        // Attach counts to the file list.
        for (auto& fobj : j["files"]) {
            std::string fp = fobj.value("path", "");
            auto it = per_file.find(fp);
            if (it != per_file.end()) {
                fobj["insertions"] = it->second.first;
                fobj["deletions"] = it->second.second;
            }
        }

        // Unified diff of all changes (tracked + untracked), with stat summary.
        // Split into per-file sections and drop sections that have no real
        // content (pure chmod / mode-only changes) so the diff stays useful.
        // Capped at whole lines, so a huge change (lockfiles, generated code)
        // cannot bloat the response.
        constexpr size_t kMaxDiffBytes = 512 * 1024;
        std::string diff_cmd = "cd " + shell_quote(ws) +
            " && git --no-pager diff HEAD -- . 2>/dev/null | head -c " +
            std::to_string(kMaxDiffBytes + 1);
        std::string raw_diff = exec_capture(diff_cmd);
        const bool diff_truncated = raw_diff.size() > kMaxDiffBytes;
        if (diff_truncated) {
            const auto nl = raw_diff.rfind('\n', kMaxDiffBytes - 1);
            raw_diff.resize(nl == std::string::npos ? 0 : nl + 1);
        }

        std::vector<std::vector<std::string>> sections;
        std::vector<std::string> cur;
        for (const auto& line : split_lines(raw_diff)) {
            if (line.rfind("diff --git ", 0) == 0) {
                if (!cur.empty()) sections.push_back(cur);
                cur.clear();
            }
            // Skip chmod-only noise lines entirely.
            if (line.rfind("old mode ", 0) == 0) continue;
            if (line.rfind("new mode ", 0) == 0) continue;
            if (line.rfind("new file mode ", 0) == 0) continue;
            if (line.rfind("deleted file mode ", 0) == 0) continue;
            cur.push_back(line);
        }
        if (!cur.empty()) sections.push_back(cur);

        std::string filtered_diff;
        for (const auto& sec : sections) {
            // A section is "real" if it has a hunk header (@@) or a +/- line.
            bool has_content = false;
            for (const auto& l : sec) {
                if (l.rfind("@@", 0) == 0) { has_content = true; break; }
                if (l.rfind("+", 0) == 0 && l.rfind("+++", 0) != 0) { has_content = true; break; }
                if (l.rfind("-", 0) == 0 && l.rfind("---", 0) != 0) { has_content = true; break; }
            }
            if (!has_content) continue;  // skip mode-only file sections
            for (const auto& l : sec) filtered_diff += l + "\n";
        }
        j["diff"] = filtered_diff;
        j["diff_truncated"] = diff_truncated;
        j["insertions"] = insertions;
        j["deletions"] = deletions;
        j["untracked"] = untracked;
        j["modified"] = modified;
        j["staged"] = staged;
    } else {
        j["diff"] = "";
    }

    res.set_content(j.dump(2), "application/json");
});

// ── Workspace filesystem: list directory ──
// GET /session/:id/fs/list?path=relative/dir
svr.Get("/session/([^/]+)/fs/list", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    std::string ws = resolve_session_workspace(sid);
    std::string rel = req.has_param("path") ? req.get_param_value("path") : "";
    // Strip leading "./"
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    if (rel == ".") rel.clear();

    std::string abs, rel_norm;
    std::string err = resolve_workspace_path(ws, rel, abs, rel_norm);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}}).dump(), "application/json");
        return;
    }

    nlohmann::json j;
    j["workspace"] = ws;
    j["path"] = rel_norm;
    j["entries"] = nlohmann::json::array();

    std::error_code ec;
    if (!fs::exists(abs, ec) || !fs::is_directory(abs, ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({
            {"error", "directory not found"},
            {"workspace", ws},
            {"path", rel_norm},
            {"exists", false}
        }).dump(), "application/json");
        return;
    }

    std::vector<nlohmann::json> dirs, files;
    for (const auto& entry : fs::directory_iterator(abs, ec)) {
        if (ec) break;
        const auto& p = entry.path();
        std::string name = p.filename().string();
        if (name.empty() || name[0] == '.') continue;  // skip hidden
        bool is_dir = entry.is_directory(ec);
        nlohmann::json e = {
            {"name", name},
            {"type", is_dir ? "dir" : "file"},
            {"path", rel_norm.empty() ? name : (rel_norm + "/" + name)}
        };
        if (!is_dir) {
            auto sz = entry.file_size(ec);
            if (!ec) e["size"] = static_cast<std::uint64_t>(sz);
        }
        if (is_dir) dirs.push_back(std::move(e));
        else files.push_back(std::move(e));
    }
    std::sort(dirs.begin(), dirs.end(),
              [](const nlohmann::json& a, const nlohmann::json& b) {
                  return a["name"].get<std::string>() < b["name"].get<std::string>();
              });
    std::sort(files.begin(), files.end(),
              [](const nlohmann::json& a, const nlohmann::json& b) {
                  return a["name"].get<std::string>() < b["name"].get<std::string>();
              });
    for (auto& e : dirs) j["entries"].push_back(std::move(e));
    for (auto& e : files) j["entries"].push_back(std::move(e));
    res.set_content(j.dump(2), "application/json");
});


// ── Workspace filesystem: search file tree ──
// GET /session/:id/fs/search?q=query&limit=80
// Case-insensitive match against workspace-relative paths. Skips hidden
// entries and heavy generated directories so the walk stays bounded.
svr.Get("/session/([^/]+)/fs/search", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    std::string raw_q = req.has_param("q") ? req.get_param_value("q") : "";
    if (raw_q.size() > 256) raw_q.resize(256);
    auto trim_copy = [](const std::string& in) {
        size_t a = 0, b = in.size();
        while (a < b && std::isspace(static_cast<unsigned char>(in[a]))) ++a;
        while (b > a && std::isspace(static_cast<unsigned char>(in[b - 1]))) --b;
        return in.substr(a, b - a);
    };
    std::string q = trim_copy(raw_q);
    if (q.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"query required"})", "application/json");
        return;
    }
    int limit = 80;
    if (req.has_param("limit")) {
        try {
            limit = std::stoi(req.get_param_value("limit"));
        } catch (...) {
            limit = 80;
        }
    }
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;

    auto lower_copy = [](std::string in) {
        for (auto& c : in) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return in;
    };
    std::string q_lower = lower_copy(q);
    std::vector<std::string> tokens;
    {
        std::istringstream iss(q_lower);
        std::string tok;
        while (iss >> tok) tokens.push_back(tok);
    }

    std::string ws = resolve_session_workspace(sid);
    std::string root_abs, root_rel;
    std::string err = resolve_workspace_path(ws, "", root_abs, root_rel);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}, {"workspace", ws}}).dump(), "application/json");
        return;
    }

    std::error_code ec;
    if (!fs::exists(root_abs, ec) || !fs::is_directory(root_abs, ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({
            {"error", "directory not found"},
            {"workspace", ws},
            {"exists", false}
        }).dump(), "application/json");
        return;
    }

    static const std::unordered_set<std::string> skip_dirs = {
        ".git", "node_modules", ".venv", "venv", "__pycache__", ".cache",
        "build", "dist", "target", ".next", ".idea", ".vscode"
    };

    struct Hit {
        int rank;
        std::string path;
        std::string name;
        std::string type;
        bool has_size;
        std::uintmax_t size;
    };
    std::vector<Hit> hits;
    bool truncated = false;
    constexpr size_t kMaxVisited = 40000;
    size_t visited = 1;
    for (auto it = fs::recursive_directory_iterator(
             root_abs, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (visited >= kMaxVisited) { truncated = true; break; }
        ++visited;
        const auto& entry = *it;
        std::string name = entry.path().filename().string();
        if (name.empty() || name[0] == '.') {
            if (entry.is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        bool is_dir = entry.is_directory(ec);
        if (is_dir && skip_dirs.count(name)) {
            it.disable_recursion_pending();
            continue;
        }
        std::string rel = entry.path().lexically_relative(root_abs).generic_string();
        if (rel.empty() || rel.rfind("..", 0) == 0) continue;
        std::string rel_lower = lower_copy(rel);
        bool match = true;
        for (const auto& tok : tokens) {
            if (rel_lower.find(tok) == std::string::npos) { match = false; break; }
        }
        if (!match) continue;
        std::string name_lower = lower_copy(name);
        int rank = 3;
        if (name_lower == q_lower) rank = 0;
        else if (name_lower.rfind(q_lower, 0) == 0) rank = 1;
        else if (name_lower.find(q_lower) != std::string::npos) rank = 2;
        Hit h{rank, rel, name, is_dir ? "dir" : "file", false, 0};
        if (!is_dir) {
            auto sz = entry.file_size(ec);
            if (!ec) { h.has_size = true; h.size = static_cast<std::uintmax_t>(sz); }
        }
        hits.push_back(std::move(h));
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        if (a.path.size() != b.path.size()) return a.path.size() < b.path.size();
        return a.path < b.path;
    });
    if (hits.size() > static_cast<size_t>(limit)) truncated = true;
    nlohmann::json results = nlohmann::json::array();
    for (size_t i = 0; i < hits.size() && i < static_cast<size_t>(limit); ++i) {
        nlohmann::json e = {
            {"name", hits[i].name},
            {"type", hits[i].type},
            {"path", hits[i].path}
        };
        if (hits[i].has_size) e["size"] = static_cast<std::uint64_t>(hits[i].size);
        results.push_back(std::move(e));
    }
    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"query", q},
        {"results", results},
        {"truncated", truncated},
        {"limit", limit}
    };
    res.set_content(j.dump(2), "application/json");
});

// ── Workspace filesystem: read file ──
// GET /session/:id/fs/read?path=relative/file
svr.Get("/session/([^/]+)/fs/read", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    if (!req.has_param("path") || req.get_param_value("path").empty()) {
        res.status = 400;
        res.set_content(R"({"error":"path required"})", "application/json");
        return;
    }
    std::string rel = req.get_param_value("path");
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);

    std::string ws = resolve_session_workspace(sid);
    std::string abs, rel_norm;
    std::string err = resolve_workspace_path(ws, rel, abs, rel_norm);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}}).dump(), "application/json");
        return;
    }

    std::error_code ec;
    if (!fs::exists(abs, ec) || !fs::is_regular_file(abs, ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({{"error", "not a file"}, {"path", rel_norm}}).dump(),
                        "application/json");
        return;
    }
    auto sz = fs::file_size(abs, ec);
    if (ec) {
        res.status = 500;
        res.set_content(R"({"error":"stat failed"})", "application/json");
        return;
    }
    if (sz > kMaxFsFileBytes) {
        res.status = 413;
        res.set_content(nlohmann::json({
            {"error", "file too large"},
            {"size", static_cast<std::uint64_t>(sz)},
            {"max", static_cast<std::uint64_t>(kMaxFsFileBytes)}
        }).dump(), "application/json");
        return;
    }

    std::ifstream in(abs, std::ios::binary);
    if (!in) {
        res.status = 500;
        res.set_content(R"({"error":"open failed"})", "application/json");
        return;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string content = ss.str();
    if (looks_binary(content)) {
        res.status = 415;
        res.set_content(nlohmann::json({
            {"error", "binary file"},
            {"path", rel_norm},
            {"size", static_cast<std::uint64_t>(sz)},
            {"is_binary", true}
        }).dump(), "application/json");
        return;
    }

    nlohmann::json j = {
        {"workspace", ws},
        {"path", rel_norm},
        {"size", static_cast<std::uint64_t>(sz)},
        {"content", content}
    };
    res.set_content(j.dump(2), "application/json");
});


// ── Workspace filesystem: raw file stream ──
// GET /session/:id/fs/raw?path=relative/file
svr.Get("/session/([^/]+)/fs/raw", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content("invalid session_id", "text/plain");
        return;
    }
    if (!req.has_param("path") || req.get_param_value("path").empty()) {
        res.status = 400;
        res.set_content("path required", "text/plain");
        return;
    }
    std::string rel = req.get_param_value("path");
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);

    std::string ws = resolve_session_workspace(sid);
    std::string abs, rel_norm;
    std::string err = resolve_workspace_path(ws, rel, abs, rel_norm);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(err, "text/plain");
        return;
    }

    std::error_code ec;
    if (!fs::exists(abs, ec) || !fs::is_regular_file(abs, ec)) {
        res.status = 404;
        res.set_content("not a file", "text/plain");
        return;
    }

    std::ifstream in(abs, std::ios::binary);
    if (!in) {
        res.status = 500;
        res.set_content("open failed", "text/plain");
        return;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string content = ss.str();
    std::string mime = get_mime_type(rel_norm);
    res.set_content(content, mime);
});

// ── Workspace filesystem: write file ──
// PUT /session/:id/fs/write  body: { "path": "rel/file", "content": "..." }
svr.Put("/session/([^/]+)/fs/write", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    nlohmann::json body;
    try { body = nlohmann::json::parse(req.body); }
    catch (...) {
        res.status = 400;
        res.set_content(R"({"error":"invalid json"})", "application/json");
        return;
    }
    if (!body.contains("path") || !body["path"].is_string() ||
        body["path"].get<std::string>().empty()) {
        res.status = 400;
        res.set_content(R"({"error":"path required"})", "application/json");
        return;
    }
    if (!body.contains("content") || !body["content"].is_string()) {
        res.status = 400;
        res.set_content(R"({"error":"content required string"})", "application/json");
        return;
    }
    std::string rel = body["path"].get<std::string>();
    std::string content = body["content"].get<std::string>();
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    if (content.size() > kMaxFsFileBytes) {
        res.status = 413;
        res.set_content(nlohmann::json({
            {"error", "content too large"},
            {"max", static_cast<std::uint64_t>(kMaxFsFileBytes)}
        }).dump(), "application/json");
        return;
    }

    std::string ws = resolve_session_workspace(sid);
    std::string abs, rel_norm;
    std::string err = resolve_workspace_path(ws, rel, abs, rel_norm);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}}).dump(), "application/json");
        return;
    }
    if (rel_norm.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"cannot write workspace root"})", "application/json");
        return;
    }

    std::error_code ec;
    // Refuse to overwrite directories.
    if (fs::exists(abs, ec) && fs::is_directory(abs, ec)) {
        res.status = 400;
        res.set_content(R"({"error":"path is a directory"})", "application/json");
        return;
    }
    // Create parent dirs if needed.
    fs::path parent = fs::path(abs).parent_path();
    if (!parent.empty() && !fs::exists(parent, ec)) {
        fs::create_directories(parent, ec);
        if (ec) {
            res.status = 500;
            res.set_content(nlohmann::json({{"error", "mkdir failed"},
                                            {"detail", ec.message()}}).dump(),
                            "application/json");
            return;
        }
    }

    std::ofstream out(abs, std::ios::binary | std::ios::trunc);
    if (!out) {
        res.status = 500;
        res.set_content(R"({"error":"open for write failed"})", "application/json");
        return;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    if (!out) {
        res.status = 500;
        res.set_content(R"({"error":"write failed"})", "application/json");
        return;
    }

    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"path", rel_norm},
        {"size", content.size()}
    };
    res.set_content(j.dump(2), "application/json");
});



// ── Workspace filesystem: create empty file or folder ──
// POST /session/:id/fs/create  body: { "path": "rel/name", "type": "file"|"dir" }
// Fails with 409 instead of overwriting when the path already exists.
svr.Post("/session/([^/]+)/fs/create", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    nlohmann::json body = nlohmann::json::parse(req.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        res.status = 400;
        res.set_content(R"({"error":"invalid json body"})", "application/json");
        return;
    }
    std::string rel = body.value("path", std::string());
    std::string type = body.value("type", std::string());
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    if (rel == ".") rel.clear();
    if (type != "file" && type != "dir") {
        res.status = 400;
        res.set_content(R"({"error":"type must be file or dir"})", "application/json");
        return;
    }
    if (rel.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"path required"})", "application/json");
        return;
    }
    if (rel.back() == '/') {
        res.status = 400;
        res.set_content(R"({"error":"path must not end with /"})", "application/json");
        return;
    }
    if (rel.find('\0') != std::string::npos) {
        res.status = 400;
        res.set_content(R"({"error":"invalid path"})", "application/json");
        return;
    }

    std::string ws = resolve_session_workspace(sid);
    std::string abs, rel_norm;
    std::string err = resolve_workspace_path(ws, rel, abs, rel_norm);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}, {"workspace", ws}}).dump(), "application/json");
        return;
    }
    if (rel_norm.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"cannot create workspace root"})", "application/json");
        return;
    }

    auto path_exists_nofollow = [](const fs::path& p) {
        std::error_code sec;
        auto st = fs::symlink_status(p, sec);
        return !sec && st.type() != fs::file_type::not_found;
    };
    if (path_exists_nofollow(abs)) {
        res.status = 409;
        res.set_content(nlohmann::json({
            {"error", "path already exists"},
            {"path", rel_norm}
        }).dump(), "application/json");
        return;
    }

    std::error_code ec;
    fs::path parent = fs::path(abs).parent_path();
    if (!parent.empty()) {
        std::error_code pec;
        auto pst = fs::status(parent, pec);
        if (!pec && fs::exists(pst) && !fs::is_directory(pst)) {
            res.status = 400;
            res.set_content(R"({"error":"parent path is not a directory"})", "application/json");
            return;
        }
        if (!fs::exists(parent, pec)) {
            fs::create_directories(parent, pec);
            if (pec) {
                res.status = 500;
                res.set_content(nlohmann::json({
                    {"error", "mkdir failed"},
                    {"detail", pec.message()}
                }).dump(), "application/json");
                return;
            }
        }
    }

    if (type == "dir") {
        fs::create_directories(abs, ec);
        if (ec) {
            res.status = 500;
            res.set_content(nlohmann::json({
                {"error", "create folder failed"},
                {"detail", ec.message()}
            }).dump(), "application/json");
            return;
        }
    } else {
        std::ofstream out(abs, std::ios::binary);
        if (!out) {
            res.status = 500;
            res.set_content(R"({"error":"create file failed"})", "application/json");
            return;
        }
        out.close();
        if (!out) {
            res.status = 500;
            res.set_content(R"({"error":"create file failed"})", "application/json");
            return;
        }
    }

    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"path", rel_norm},
        {"type", type},
        {"size", 0}
    };
    res.set_content(j.dump(2), "application/json");
});


// ── Workspace filesystem: upload one file (raw body) into a folder ──
// POST /session/:id/fs/upload?dir=rel/dir&name=rel/path/file.txt
// Body is the raw file (Content-Type is its mime). `name` may contain
// subfolders to preserve a dropped/selected folder tree. Existing targets are
// never overwritten: name-2.ext, name-3.ext, ... is used instead.
svr.Post("/session/([^/]+)/fs/upload", [](const httplib::Request& req, httplib::Response& res,
                                         const httplib::ContentReader& content_reader) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    if (!req.has_param("name")) {
        res.status = 400;
        res.set_content(R"({"error":"name required"})", "application/json");
        return;
    }
    std::string upload_name;
    if (!sanitize_fs_upload_path(req.get_param_value("name"), upload_name)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid name"})", "application/json");
        return;
    }
    std::string dir_param = req.has_param("dir") ? req.get_param_value("dir") : "";
    while (dir_param.rfind("./", 0) == 0) dir_param = dir_param.substr(2);
    if (dir_param == ".") dir_param.clear();

    if (req.has_header("Content-Length") &&
        req.get_header_value_u64("Content-Length") > kMaxFsUploadBytes) {
        uint64_t drained = 0;
        content_reader([&](const char*, size_t len) {
            drained += len;
            return drained <= 2 * kMaxFsUploadBytes;
        });
        res.status = 413;
        res.set_content("{\"error\":\"file too large (max 25 MiB)\"}", "application/json");
        return;
    }

    std::string ws = resolve_session_workspace(sid);
    std::string dir_abs, dir_rel;
    std::string err = resolve_workspace_path(ws, dir_param, dir_abs, dir_rel);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}, {"workspace", ws}}).dump(), "application/json");
        return;
    }
    std::error_code ec;
    if (!fs::exists(dir_abs, ec) || !fs::is_directory(dir_abs, ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({
            {"error", "destination folder not found"},
            {"dir", dir_rel}
        }).dump(), "application/json");
        return;
    }

    std::string combined = dir_rel.empty() ? upload_name : (dir_rel + "/" + upload_name);
    std::string target_abs, target_rel;
    err = resolve_workspace_path(ws, combined, target_abs, target_rel);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}, {"workspace", ws}}).dump(), "application/json");
        return;
    }
    std::string dir_prefix = dir_abs;
    if (!dir_prefix.empty() && dir_prefix.back() != '/') dir_prefix += '/';
    if (target_abs.rfind(dir_prefix, 0) != 0) {
        res.status = 400;
        res.set_content(R"({"error":"path escapes destination folder"})", "application/json");
        return;
    }

    fs::path target_path(target_abs);
    fs::path parent_abs = target_path.parent_path();
    std::error_code pec;
    auto pst = fs::status(parent_abs, pec);
    if (!pec && fs::exists(pst) && !fs::is_directory(pst)) {
        res.status = 400;
        res.set_content(R"({"error":"parent path is not a directory"})", "application/json");
        return;
    }
    if (!fs::exists(parent_abs, pec)) {
        fs::create_directories(parent_abs, pec);
        if (pec) {
            res.status = 500;
            res.set_content(nlohmann::json({
                {"error", "mkdir failed"},
                {"detail", pec.message()}
            }).dump(), "application/json");
            return;
        }
    }

    static std::atomic<uint64_t> fs_upload_counter{0};
    const fs::path tmp = parent_abs / (".upload-" + std::to_string(getpid()) + "-" +
                                       std::to_string(fs_upload_counter++) + ".tmp");
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
        res.status = 500;
        res.set_content(R"({"error":"write failed"})", "application/json");
        return;
    }
    uint64_t total = 0;
    bool too_large = false;
    bool write_failed = false;
    const bool received = content_reader([&](const char* data, size_t len) {
        total += len;
        if (total > kMaxFsUploadBytes) {
            too_large = true;
            return false;
        }
        if (!out.write(data, static_cast<std::streamsize>(len))) {
            write_failed = true;
            return false;
        }
        return true;
    });
    out.close();
    if (too_large) {
        fs::remove(tmp, ec);
        res.status = 413;
        res.set_content("{\"error\":\"file too large (max 25 MiB)\"}", "application/json");
        return;
    }
    if (write_failed || out.fail()) {
        fs::remove(tmp, ec);
        res.status = 500;
        res.set_content(R"({"error":"write failed"})", "application/json");
        return;
    }
    if (!received) {
        fs::remove(tmp, ec);
        res.status = 400;
        res.set_content(R"({"error":"upload interrupted"})", "application/json");
        return;
    }

    auto path_exists_nofollow = [](const fs::path& p) {
        std::error_code sec;
        auto st = fs::symlink_status(p, sec);
        return !sec && st.type() != fs::file_type::not_found;
    };
    const std::string base_name = target_path.filename().string();
    std::string final_name = base_name;
    fs::path final_abs = target_path;
    bool renamed = false;
    if (path_exists_nofollow(final_abs)) {
        renamed = true;
        final_name.clear();
        for (int n = 2; n <= 10000; ++n) {
            const std::string cand = numbered_fs_upload_name(base_name, n);
            const fs::path cand_abs = parent_abs / cand;
            if (!path_exists_nofollow(cand_abs)) {
                final_name = cand;
                final_abs = cand_abs;
                break;
            }
        }
        if (final_name.empty()) {
            fs::remove(tmp, ec);
            res.status = 409;
            res.set_content(R"({"error":"too many existing files with that name"})", "application/json");
            return;
        }
    }
    fs::rename(tmp, final_abs, ec);
    if (ec) {
        fs::remove(tmp, ec);
        res.status = 500;
        res.set_content(nlohmann::json({
            {"error", "write failed"},
            {"detail", ec.message()}
        }).dump(), "application/json");
        return;
    }
    fs::path rel_target(target_rel);
    std::string rel_parent = rel_target.parent_path().generic_string();
    std::string dest_rel = rel_parent.empty() ? final_name : (rel_parent + "/" + final_name);
    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"path", dest_rel},
        {"name", final_name},
        {"renamed", renamed},
        {"size", total}
    };
    res.set_content(j.dump(2), "application/json");
});

// ── Workspace filesystem: copy file/folder into a directory ──
// POST /session/:id/fs/copy  body: { "source": "rel/path", "dest_dir": "rel/dir" }
// Destination keeps the source basename. If that name already exists, a
// " (copy)" suffix (then " (copy 2)", ...) is appended instead of overwriting.
svr.Post("/session/([^/]+)/fs/copy", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    nlohmann::json body = nlohmann::json::parse(req.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        res.status = 400;
        res.set_content(R"({"error":"invalid json body"})", "application/json");
        return;
    }
    std::string source = body.value("source", std::string());
    std::string dest_dir = body.value("dest_dir", std::string());
    while (source.rfind("./", 0) == 0) source = source.substr(2);
    while (dest_dir.rfind("./", 0) == 0) dest_dir = dest_dir.substr(2);
    if (source == ".") source.clear();
    if (dest_dir == ".") dest_dir.clear();
    if (source.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"source required"})", "application/json");
        return;
    }

    std::string ws = resolve_session_workspace(sid);
    std::string src_abs, src_rel;
    std::string err = resolve_workspace_path(ws, source, src_abs, src_rel);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}, {"workspace", ws}}).dump(), "application/json");
        return;
    }
    if (src_rel.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"cannot copy workspace root"})", "application/json");
        return;
    }

    std::string dst_dir_abs, dst_dir_rel;
    err = resolve_workspace_path(ws, dest_dir, dst_dir_abs, dst_dir_rel);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}, {"workspace", ws}}).dump(), "application/json");
        return;
    }

    std::error_code ec;
    if (!fs::exists(src_abs, ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({{"error", "source not found"}, {"source", src_rel}}).dump(), "application/json");
        return;
    }
    bool src_is_dir = fs::is_directory(src_abs, ec);
    bool src_is_regular = fs::is_regular_file(src_abs, ec);
    if (!src_is_dir && !src_is_regular) {
        res.status = 400;
        res.set_content(R"({"error":"source must be a file or folder"})", "application/json");
        return;
    }
    if (!fs::exists(dst_dir_abs, ec) || !fs::is_directory(dst_dir_abs, ec)) {
        res.status = 404;
        res.set_content(nlohmann::json({{"error", "destination folder not found"}, {"dest_dir", dst_dir_rel}}).dump(), "application/json");
        return;
    }
    if (src_is_dir) {
        std::string prefix = src_abs;
        if (!prefix.empty() && prefix.back() != '/') prefix += '/';
        if (dst_dir_abs == src_abs || dst_dir_abs.rfind(prefix, 0) == 0) {
            res.status = 400;
            res.set_content(R"({"error":"cannot copy a folder into itself"})", "application/json");
            return;
        }
    }

    std::string base_name = fs::path(src_abs).filename().string();
    if (base_name.empty() || base_name == "." || base_name == "..") {
        res.status = 400;
        res.set_content(R"({"error":"invalid source name"})", "application/json");
        return;
    }
    auto path_exists_nofollow = [](const fs::path& p) {
        std::error_code sec;
        auto st = fs::symlink_status(p, sec);
        return !sec && st.type() != fs::file_type::not_found;
    };
    auto make_candidate = [&](int n) -> std::string {
        if (src_is_dir) {
            if (n <= 1) return base_name + " (copy)";
            return base_name + " (copy " + std::to_string(n) + ")";
        }
        fs::path bp(base_name);
        std::string stem = bp.stem().string();
        std::string ext = bp.extension().string();
        if (stem.empty()) stem = base_name;
        if (n <= 1) return stem + " (copy)" + ext;
        return stem + " (copy " + std::to_string(n) + ")" + ext;
    };
    std::string target_name = base_name;
    bool renamed = false;
    fs::path target_abs = fs::path(dst_dir_abs) / target_name;
    if (path_exists_nofollow(target_abs)) {
        renamed = true;
        target_name.clear();
        for (int n = 1; n <= 999; ++n) {
            std::string cand = make_candidate(n);
            if (!path_exists_nofollow(fs::path(dst_dir_abs) / cand)) {
                target_name = cand;
                target_abs = fs::path(dst_dir_abs) / cand;
                break;
            }
        }
        if (target_name.empty()) {
            res.status = 409;
            res.set_content(R"({"error":"too many existing copies in destination"})", "application/json");
            return;
        }
    }

    fs::copy(src_abs, target_abs,
             fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) {
        res.status = 500;
        res.set_content(nlohmann::json({
            {"error", "copy failed: " + ec.message()},
            {"source", src_rel}
        }).dump(), "application/json");
        return;
    }
    std::string dest_rel = dst_dir_rel.empty() ? target_name : (dst_dir_rel + "/" + target_name);
    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"source", src_rel},
        {"dest", dest_rel},
        {"name", target_name},
        {"renamed", renamed}
    };
    res.set_content(j.dump(2), "application/json");
});

// ── Workspace filesystem: delete a file or folder ──
// POST /session/:id/fs/delete  body: { "path": "rel/path" }
// Deletes the file, or the folder with everything inside it (recursive).
// The workspace root itself can never be deleted.
//
// Symlink safety: resolve_workspace_path() canonicalizes (weakly_canonical),
// which resolves a final-component symlink to its TARGET — deleting that
// result would remove the target and leave the link dangling. So deletion
// instead works on a lexical path (root + normalized segments, no symlink
// resolution), verifies the canonical parent directory stays inside the
// workspace, and always unlinks a symlink itself rather than following it.
// Folder removal likewise never descends into symlinked subdirectories.
svr.Post("/session/([^/]+)/fs/delete", [](const httplib::Request& req, httplib::Response& res) {
    namespace fs = std::filesystem;
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    nlohmann::json body = nlohmann::json::parse(req.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        res.status = 400;
        res.set_content(R"({"error":"invalid json body"})", "application/json");
        return;
    }
    std::string rel = body.value("path", std::string());
    if (rel.find('\0') != std::string::npos) {
        res.status = 400;
        res.set_content(R"({"error":"invalid path"})", "application/json");
        return;
    }
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    if (rel.empty() || rel == ".") {
        res.status = 400;
        res.set_content(R"({"error":"path required"})", "application/json");
        return;
    }

    std::string ws = resolve_session_workspace(sid);
    std::error_code ec;
    fs::path root = fs::weakly_canonical(fs::path(ws), ec);
    if (ec || root.empty()) root = fs::absolute(fs::path(ws), ec);
    if (ec || root.empty()) {
        res.status = 500;
        res.set_content(R"({"error":"invalid workspace"})", "application/json");
        return;
    }
    const std::string root_s = root.string();
    auto within_root = [&root_s](const std::string& cand_s) {
        if (cand_s == root_s) return true;
        std::string prefix = root_s;
        if (prefix.empty() || prefix.back() != '/') prefix += '/';
        return cand_s.rfind(prefix, 0) == 0;
    };

    // Lexically normalize into root-relative segments. ".." pops a segment;
    // popping past the workspace root is an escape.
    std::vector<std::string> segs;
    std::string rel_work = rel;
    if (!rel_work.empty() && (rel_work[0] == '/' || rel_work == "~" || rel_work.rfind("~/", 0) == 0)) {
        std::error_code aec;
        std::string abs_in = fs::path(expand_tilde(rel_work)).lexically_normal().string();
        std::string ws_lex = fs::absolute(fs::path(ws), aec).lexically_normal().string();
        if (aec || !within_root(abs_in) || abs_in == ws_lex) {
            // Lexical workspace spelling differs from the canonical root
            // (e.g. workspace reached through a symlinked prefix); fall back
            // to the canonical resolver for absolute inputs in that case.
            std::string can_abs, can_rel;
            std::string cerr = resolve_workspace_path(ws, rel, can_abs, can_rel);
            if (!cerr.empty()) {
                res.status = 400;
                res.set_content(nlohmann::json({{"error", cerr}, {"workspace", ws}}).dump(), "application/json");
                return;
            }
            if (can_rel.empty()) {
                res.status = 400;
                res.set_content(R"({"error":"cannot delete the workspace root"})", "application/json");
                return;
            }
            rel_work = can_rel;
        } else {
            rel_work = abs_in.substr(ws_lex.size() + 1);
        }
    }
    bool escaped = false;
    size_t pos = 0;
    while (pos <= rel_work.size()) {
        size_t slash = rel_work.find('/', pos);
        std::string part = slash == std::string::npos ? rel_work.substr(pos) : rel_work.substr(pos, slash - pos);
        if (part == "..") {
            if (segs.empty()) { escaped = true; break; }
            segs.pop_back();
        } else if (!part.empty() && part != ".") {
            segs.push_back(part);
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    if (escaped) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", "path escapes workspace"}, {"workspace", ws}}).dump(), "application/json");
        return;
    }
    if (segs.empty()) {
        res.status = 400;
        res.set_content(R"({"error":"cannot delete the workspace root"})", "application/json");
        return;
    }
    std::string rel_norm;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i) rel_norm += "/";
        rel_norm += segs[i];
    }
    const fs::path target = root / fs::path(rel_norm);

    std::error_code sec;
    auto lst = fs::symlink_status(target, sec);
    if (sec || lst.type() == fs::file_type::not_found) {
        res.status = 404;
        res.set_content(nlohmann::json({
            {"error", "path not found"},
            {"path", rel_norm}
        }).dump(), "application/json");
        return;
    }
    const bool is_symlink = lst.type() == fs::file_type::symlink;
    const bool is_dir = !is_symlink && lst.type() == fs::file_type::directory;

    // The canonical parent must stay inside the workspace: this rejects
    // deletion through an intermediate symlinked directory that points
    // outside, while still allowing the final symlink itself to be unlinked.
    std::error_code pec;
    fs::path parent_can = fs::weakly_canonical(target.parent_path(), pec);
    if (pec || !within_root(parent_can.string())) {
        res.status = 400;
        res.set_content(R"({"error":"path escapes workspace"})", "application/json");
        return;
    }
    if (!is_symlink) {
        std::error_code cec;
        fs::path can = fs::weakly_canonical(target, cec);
        if (cec || !within_root(can.string())) {
            res.status = 400;
            res.set_content(R"({"error":"path escapes workspace"})", "application/json");
            return;
        }
    }

    // Count entries (without following directory symlinks) for the response.
    std::uintmax_t removed = 0;
    if (is_dir) {
        std::error_code wec;
        fs::recursive_directory_iterator it(target, fs::directory_options::skip_permission_denied, wec);
        const fs::recursive_directory_iterator end_it;
        for (; !wec && it != end_it; it.increment(wec)) ++removed;
    }

    std::error_code dec;
    if (is_dir) {
        fs::remove_all(target, dec);
    } else {
        fs::remove(target, dec);
    }
    if (dec) {
        res.status = 500;
        res.set_content(nlohmann::json({
            {"error", "delete failed: " + dec.message()},
            {"path", rel_norm}
        }).dump(), "application/json");
        return;
    }
    removed += 1;

    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"path", rel_norm},
        {"type", is_dir ? "dir" : "file"},
        {"removed", removed}
    };
    res.set_content(j.dump(2), "application/json");
});

// ── Workspace filesystem: lookup path → absolute+relative ──
// GET /session/:id/fs/exists?path=relative
svr.Get("/session/([^/]+)/fs/exists", [](const httplib::Request& req, httplib::Response& res) {
    std::string sid = url_decode(req.matches[1]);
    if (!qcode::session::is_valid_session_id(sid)) {
        res.status = 400;
        res.set_content(R"({"error":"invalid session_id"})", "application/json");
        return;
    }
    if (!req.has_param("path") || req.get_param_value("path").empty()) {
        res.status = 400;
        res.set_content(R"({"error":"path required"})", "application/json");
        return;
    }
    std::string rel = req.get_param_value("path");
    while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
    if (rel == ".") rel.clear();

    std::string ws = resolve_session_workspace(sid);
    std::string abs, rel_norm;
    std::string err = resolve_workspace_path(ws, rel, abs, rel_norm);
    if (!err.empty()) {
        res.status = 400;
        res.set_content(nlohmann::json({{"error", err}}).dump(), "application/json");
        return;
    }

    std::error_code ec;
    bool exists = fs::exists(abs, ec);
    bool is_dir = exists && fs::is_directory(abs, ec);
    nlohmann::json j = {
        {"ok", true},
        {"workspace", ws},
        {"path", rel_norm},
        {"exists", exists},
        {"type", exists ? (is_dir ? "dir" : "file") : "none"},
        {"full_path", abs}
    };
    if (exists && !is_dir) {
        auto sz = fs::file_size(abs, ec);
        if (!ec) j["size"] = static_cast<std::uint64_t>(sz);
    }
    res.set_content(j.dump(2), "application/json");
});



}

}  // namespace server
}  // namespace qcode
