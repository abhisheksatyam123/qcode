#include <qcode/session/task_notes.h>

#include <qcode/core/logger.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

namespace qcode::task_notes {

namespace fs = std::filesystem;

namespace {

std::mutex& log_mutex() {
  static std::mutex m;
  return m;
}

fs::path root_of(const std::string& workspace) {
  if (!workspace.empty()) return fs::path(workspace);
  std::error_code ec;
  auto cwd = fs::current_path(ec);
  return ec ? fs::path(".") : cwd;
}

std::string now_stamp() {
  const auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
  return buf;
}

std::string today_date() {
  const auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char buf[16];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
  return buf;
}

std::string one_line(std::string s) {
  for (char& c : s) {
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  }
  constexpr size_t kMax = 240;
  if (s.size() > kMax) s = s.substr(0, kMax - 3) + "...";
  return s;
}

std::string trim_copy(const std::string& s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string ascii_lower(std::string s) {
  for (char& c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

std::string task_template(const std::string& title, const std::string& date,
                          const std::string& goal) {
  std::string out = "# " + title + "\n\n";
  out += "- Status: active\n";
  out += "- Created: " + date + "\n";
  out += "- Goal: " + goal + "\n\n";
  out += "## Tasks\n\n";
  out += "## Systems\n\n";
  out += "## Result\n\n";
  out += "## Log\n";
  return out;
}

// "- [active] <folder> ..." -> "<folder>"; empty when no active line.
std::string active_folder_from_index(const fs::path& index) {
  std::ifstream in(index);
  if (!in) return {};
  static const std::string kMarker = "- [active]";
  std::string line;
  while (std::getline(in, line)) {
    const std::string t = trim_copy(line);
    if (ascii_lower(t).rfind(kMarker, 0) != 0) continue;
    std::string rest = t.substr(kMarker.size());
    const size_t b = rest.find_first_not_of(" \t");
    if (b == std::string::npos) continue;
    const size_t e = rest.find_first_of(" \t", b);
    return rest.substr(b, e == std::string::npos ? std::string::npos : e - b);
  }
  return {};
}

// True when the file's header (before the first "## " heading) has a
// "- Status: active" bullet, case-insensitive.
bool header_status_active(const fs::path& file) {
  std::ifstream in(file);
  if (!in) return false;
  std::string line;
  while (std::getline(in, line)) {
    const std::string t = trim_copy(line);
    if (t.rfind("##", 0) == 0) break;
    const std::string lower = ascii_lower(t);
    static const std::string kPrefix = "- status:";
    if (lower.rfind(kPrefix, 0) != 0) continue;
    return trim_copy(lower.substr(kPrefix.size())) == "active";
  }
  return false;
}

struct Candidate {
  fs::path todo;
  fs::path dir;
  fs::file_time_type mtime;
  bool active = false;
};

// Newest task file among `candidates`, optionally only the active ones.
const Candidate* newest(const std::vector<Candidate>& candidates, bool active_only) {
  const Candidate* best = nullptr;
  for (const Candidate& c : candidates) {
    if (active_only && !c.active) continue;
    if (!best || c.mtime > best->mtime) best = &c;
  }
  return best;
}

Location default_new_layout(const fs::path& root) {
  const fs::path dir = root / "tasks" / (today_date() + "-untitled");
  return {(dir / "todo.md").string(), dir.string(), false, false};
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path);
  if (!in) return {};
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// Rewrite "- [active] ..." lines as "- [open] ...", keeping everything else.
std::string demote_active_lines(const std::string& content) {
  static const std::string kActive = "- [active]";
  static const std::string kOpen = "- [open]";
  std::string out;
  size_t pos = 0;
  while (pos < content.size()) {
    const size_t nl = content.find('\n', pos);
    const std::string line =
        content.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    const std::string t = trim_copy(line);
    if (ascii_lower(t).rfind(kActive, 0) == 0) {
      out += kOpen + t.substr(kActive.size());
    } else {
      out += line;
    }
    if (nl == std::string::npos) break;
    out += '\n';
    pos = nl + 1;
  }
  return out;
}

bool write_file(const fs::path& path, const std::string& content) {
  std::ofstream out(path, std::ios::binary);
  if (!out) return false;
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  out.flush();
  return static_cast<bool>(out);
}

// Append one index line, creating tasks/index.md with its "# Tasks" header when
// the file is missing or empty.
bool append_index_line(const fs::path& tasks_dir, const std::string& line) {
  std::error_code ec;
  fs::create_directories(tasks_dir, ec);
  if (ec) return false;
  const fs::path index = tasks_dir / "index.md";
  std::string content = read_file(index);
  if (content.empty()) content = "# Tasks\n\n";
  if (content.back() != '\n') content += '\n';
  content += line + "\n";
  return write_file(index, content);
}

}  // namespace

std::string default_template(const std::string& date) {
  return task_template("<Title>", date.empty() ? today_date() : date, "<one line>");
}

std::string slugify(std::string_view title) {
  std::string out;
  bool pending_dash = false;
  for (const char ch : title) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (std::isalnum(c)) {
      if (pending_dash && !out.empty()) out += '-';
      pending_dash = false;
      out += static_cast<char>(std::tolower(c));
    } else {
      pending_dash = true;
    }
  }
  constexpr size_t kMaxSlug = 60;
  if (out.size() > kMaxSlug) {
    out.resize(kMaxSlug);
    while (!out.empty() && out.back() == '-') out.pop_back();
  }
  return out;
}

Location resolve(const std::string& workspace) {
  const fs::path root = root_of(workspace);
  std::error_code ec;

  if (fs::is_directory(root / "tasks", ec)) {
    const fs::path tasks = root / "tasks";
    // 1. tasks/index.md "- [active] <folder>" whose tasks/<folder>/todo.md exists.
    const std::string folder = active_folder_from_index(tasks / "index.md");
    if (!folder.empty()) {
      const fs::path dir = tasks / folder;
      const fs::path todo = dir / "todo.md";
      if (fs::is_regular_file(todo, ec)) return {todo.string(), dir.string(), false, true};
    }
    // 2./3. newest tasks/*/todo.md, preferring header "- Status: active".
    std::vector<Candidate> candidates;
    for (fs::directory_iterator it(tasks, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code sub;
      if (!it->is_directory(sub)) continue;
      const fs::path todo = it->path() / "todo.md";
      if (!fs::is_regular_file(todo, sub)) continue;
      const auto mtime = fs::last_write_time(todo, sub);
      if (sub) continue;
      candidates.push_back({todo, it->path(), mtime, header_status_active(todo)});
    }
    if (const Candidate* best = newest(candidates, /*active_only=*/true)) {
      return {best->todo.string(), best->dir.string(), false, true};
    }
    if (const Candidate* best = newest(candidates, /*active_only=*/false)) {
      return {best->todo.string(), best->dir.string(), false, true};
    }
    return default_new_layout(root);
  }

  // Legacy layout: todo/, todo.md, scratchpad/todo/, scratchpad/todo.md.
  const fs::path dirs[] = {root / "todo", root / "scratchpad" / "todo"};
  const fs::path files[] = {root / "todo.md", root / "scratchpad" / "todo.md"};
  for (int i = 0; i < 2; ++i) {
    if (fs::is_directory(dirs[i], ec)) {
      const fs::path idx = dirs[i] / "index.md";
      return {idx.string(), std::string(), true, fs::is_regular_file(idx, ec)};
    }
    if (fs::is_regular_file(files[i], ec)) {
      return {files[i].string(), std::string(), false, true};
    }
  }
  return default_new_layout(root);
}

Location ensure(const std::string& workspace) {
  Location loc = resolve(workspace);
  if (loc.exists) return loc;
  std::error_code ec;

  if (!loc.task_dir.empty()) {
    const fs::path dir(loc.task_dir);
    fs::create_directories(dir / "artifacts", ec);
    if (ec) {
      LOG_WARN("task_notes: cannot create dir for {}: {}", loc.path, ec.message());
      return {};
    }
    fs::create_directories(dir / "notes", ec);
    if (ec) {
      LOG_WARN("task_notes: cannot create dir for {}: {}", loc.path, ec.message());
      return {};
    }
    if (!write_file(loc.path, default_template())) return {};
    if (!append_index_line(dir.parent_path(), "- [active] " + dir.filename().string() +
                                                    " \u2014 Untitled")) {
      LOG_WARN("task_notes: cannot record {} in tasks/index.md", dir.filename().string());
    }
    loc.exists = true;
    return loc;
  }

  fs::create_directories(fs::path(loc.path).parent_path(), ec);
  if (ec) {
    LOG_WARN("task_notes: cannot create dir for {}: {}", loc.path, ec.message());
    return {};
  }
  if (!write_file(loc.path, default_template())) return {};
  loc.exists = true;
  return loc;
}

Location create_task(const std::string& workspace, const std::string& title) {
  const fs::path root = root_of(workspace);
  const std::string clean_title = one_line(title);
  std::string slug = slugify(title);
  if (slug.empty()) slug = "untitled";
  const std::string base = today_date() + "-" + slug;

  std::error_code ec;
  const fs::path tasks = root / "tasks";
  std::string folder = base;
  for (int n = 2; fs::exists(tasks / folder, ec); ++n) {
    folder = base + "-" + std::to_string(n);
  }
  const fs::path dir = tasks / folder;
  fs::create_directories(dir / "artifacts", ec);
  if (ec) {
    LOG_WARN("task_notes: cannot create task folder {}: {}", dir.string(), ec.message());
    return {};
  }
  fs::create_directories(dir / "notes", ec);
  if (ec) {
    LOG_WARN("task_notes: cannot create task folder {}: {}", dir.string(), ec.message());
    return {};
  }
  const fs::path todo = dir / "todo.md";
  if (!write_file(todo, task_template(clean_title, today_date(), clean_title))) return {};

  const fs::path index = tasks / "index.md";
  std::string content = demote_active_lines(read_file(index));
  if (content.empty()) content = "# Tasks\n\n";
  if (content.back() != '\n') content += '\n';
  content += "- [active] " + folder + " \u2014 " + clean_title + "\n";
  if (!write_file(index, content)) {
    LOG_WARN("task_notes: cannot record {} in tasks/index.md", folder);
  }
  return {todo.string(), dir.string(), false, true};
}

std::string subagent_task_bullet(const Location& loc) {
  if (!loc.exists) return {};
  if (!loc.task_dir.empty()) {
    return "- Task folder: `" + loc.task_dir +
           "` \u2014 read `todo.md` there first (sections: Tasks, Systems, Result, Log). "
           "Do NOT rewrite it; you may only append one-line entries to the end of todo.md "
           "with a single `>>` append, formatted `- YYYY-MM-DD HH:MM [sub] <event>`. "
           "Put screenshots, logs, scripts and other outputs you create under `" +
           loc.task_dir + "/artifacts/`.\n";
  }
  return "- Task file: `" + loc.path +
         "` (sections: Tasks, Systems, Log). Read it first for context. Do NOT rewrite "
         "it; you may only append one-line entries to its Log section with a single `>>` "
         "append, formatted `- YYYY-MM-DD HH:MM [sub] <event>`.\n";
}

bool append_log(const std::string& workspace, const std::string& actor,
                const std::string& event) {
  std::lock_guard<std::mutex> lock(log_mutex());
  const Location loc = ensure(workspace);
  if (loc.path.empty()) return false;

  std::string content;
  {
    std::ifstream in(loc.path);
    std::ostringstream ss;
    ss << in.rdbuf();
    content = ss.str();
  }
  const bool has_log = content.rfind("## Log", 0) == 0 ||
                       content.find("\n## Log") != std::string::npos;
  std::ofstream out(loc.path, std::ios::app);
  if (!out) return false;
  if (!content.empty() && content.back() != '\n') out << '\n';
  if (!has_log) out << "\n## Log\n";
  out << "- " << now_stamp() << " [" << one_line(actor) << "] "
      << one_line(event) << '\n';
  return static_cast<bool>(out);
}

}  // namespace qcode::task_notes
