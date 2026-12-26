#include <sstream>
#include <unordered_set>
#include <algorithm>
#include <cstdio>
#include <qcode/config/provider_info.h>
#include <qcode/ui/chat_state.h>
#include <qcode/ui/markdown.h>
#include <qcode/ui/message_render.h>
#include <qcode/tools/image_tool.h>
#include <qcode/tools/task_tool.h>
#include <qcode/ui/themes.h>
#include <qcode/ui/tool_renderers.h>
#include <nlohmann/json.hpp>
#include <qcode/core/logger.h>
#include <ftxui/screen/terminal.hpp>

namespace qcode {

using namespace ftxui;

namespace {
class ReflectSimple : public ftxui::Node {
 public:
  ReflectSimple(ftxui::Element child, HitBox& box)
      : ftxui::Node(unpack(std::move(child))), reflected_box_(box) {}

  void ComputeRequirement() final {
    ftxui::Node::ComputeRequirement();
    requirement_ = children_[0]->requirement();
  }

  void SetBox(ftxui::Box box) final {
    reflected_box_.x_min = box.x_min;
    reflected_box_.x_max = box.x_max;
    reflected_box_.y_min = box.y_min;
    reflected_box_.y_max = box.y_max;
    ftxui::Node::SetBox(box);
    children_[0]->SetBox(box);
  }

 private:
  HitBox& reflected_box_;
};

ftxui::Decorator reflect_simple(HitBox& box) {
  return [&](ftxui::Element child) -> ftxui::Element {
    return std::make_shared<ReflectSimple>(std::move(child), box);
  };
}

int plain_wrap_width(int term_w) {
    int w = term_w;
    if (w <= 0) {
        w = 80;
        try {
            w = Terminal::Size().dimx;
        } catch (...) {
        }
        if (w <= 0) w = 80;
    }
    // Role gutter ("┃ " / "  ") + scrollbar + margin.
    return std::max(24, w - 8);
}

Elements wrap_plain_block(const std::string& body_text, int width) {
    Elements lines;
    std::istringstream body(body_text);
    std::string ln;
    bool any = false;
    while (std::getline(body, ln)) {
        any = true;
        if (ln.empty()) {
            lines.push_back(text(""));
            continue;
        }
        if (width <= 0 || static_cast<int>(ln.size()) <= width) {
            lines.push_back(text(ln));
            continue;
        }
        for (size_t i = 0; i < ln.size(); i += static_cast<size_t>(width)) {
            lines.push_back(text(ln.substr(i, static_cast<size_t>(width))));
        }
    }
    if (!any) lines.push_back(text(""));
    return lines;
}

Color prompt_green(const std::string& theme) { return theme_prompt(theme); }
Color command_fg(const std::string& theme) { return theme_is_light(theme) ? theme_text(theme) : Color::RGB(0xE5, 0xE5, 0xE5); }
Color output_fg(const std::string& theme) { return theme_is_light(theme) ? theme_subtle(theme) : Color::RGB(0xB0, 0xB0, 0xB0); }
Color error_fg(const std::string& theme) { return theme_error(theme); }
Color muted_fg(const std::string& theme) { return theme_muted(theme); }
Color success_fg(const std::string& theme) { return theme_success(theme); }
Color panel_bg(const std::string& theme) { return theme_panel_bg(theme); }

std::string format_duration(double duration_ms) {
    if (duration_ms <= 0) return {};
    if (duration_ms < 1000) {
        return std::to_string(static_cast<int>(duration_ms)) + "ms";
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1fs", duration_ms / 1000.0);
    return buf;
}

static std::string format_compact_tokens(long long n) {
    if (n >= 1000000) {
        char b[32]; std::snprintf(b, sizeof(b), "%.1fM", n / 1000000.0);
        return b;
    }
    if (n >= 10000) {
        char b[32]; std::snprintf(b, sizeof(b), "%.0fk", n / 1000.0);
        return b;
    }
    return std::to_string(n);
}

std::string truncate_utf8(std::string text, size_t max_chars) {
    if (text.size() <= max_chars) return text;
    if (max_chars <= 3) return text.substr(0, max_chars);
    return text.substr(0, max_chars - 3) + "...";
}

std::string json_string(const nlohmann::json& value,
                        std::initializer_list<const char*> keys) {
    for (const auto* key : keys) {
        if (value.contains(key) && value[key].is_string()) {
            return value[key].get<std::string>();
        }
    }
    return {};
}

bool is_bash_tool(const std::string& tool_name) {
    return tool_name == "bash" || tool_name == "shell" ||
           tool_name == "run_command";
}

// ── Upstream opencode tool text (tool.ts / session-data.ts) ──
// start:  "running <tool|desc>"            (toolStatus)
// fail:   "✖ <name> failed: <err>"         (fail/toolError)
// fallback start: "⚙ <name> [k=v, ...]"   (fallbackStart/info)
// final:  "<name> completed · <duration>" (fallbackFinal/span)
static std::string tool_info_kv(const nlohmann::json& args) {
    if (!args.is_object()) return {};
    std::string out;
    for (auto it = args.begin(); it != args.end(); ++it) {
        const auto& v = it.value();
        if (!v.is_string() && !v.is_number() && !v.is_boolean()) continue;
        std::string val = v.is_string() ? v.get<std::string>() : v.dump();
        if (val.size() > 40) val = val.substr(0, 37) + "...";
        if (!out.empty()) out += ", ";
        out += it.key() + "=" + val;
    }
    return out.empty() ? std::string{} : "[" + out + "]";
}
static std::string tool_start_text(const std::string& display_name,
                                   const std::string& desc) {
    if (!desc.empty()) return "running " + desc;
    if (!display_name.empty()) return "running " + display_name;
    return "running tool";
}
static std::string tool_fail_text(const std::string& display_name,
                                  const std::string& err) {
    std::string e = err;
    // single line, trimmed (upstream toolError().trim())
    e.erase(0, e.find_first_not_of(" \t\n\r"));
    e.erase(e.find_last_not_of(" \t\n\r") + 1);
    std::string nl;
    for (char c : e) nl += (c == '\n' || c == '\r' ? ' ' : c);
    if (nl.size() > 160) nl = nl.substr(0, 157) + "...";
    if (nl.empty()) return "✖ " + display_name + " failed";
    return "✖ " + display_name + " failed: " + nl;
}

}  // namespace

// Forward declarations
static Element render_tool_pair(const qcode::ToolCallContentPart& call_part,
                                const qcode::ToolResultContentPart& result_part,
                                const std::string& theme,
                                bool collapsed,
                                bool collapsible,
                                const ChatState& state);

// ════════════════════════════════════════════════════════════════════════════
//  ToolBlock — OpenCode-style multi-line shell session
// ════════════════════════════════════════════════════════════════════════════
//
//  ▸ # Read todo file                                    ✓ 4ms
//    $ cat path/to/file
//    line 1 of output
//    line 2
//    line 3
//    [+N more · click ▸ to expand]
//
Element ToolBlock(const std::string& icon,
                   const std::string& title,
                   const std::string& description,
                   Element content,
                   bool is_running,
                   const std::string& status,
                   Color accent_color,
                   double duration_ms,
                   bool collapsed,
                   bool collapsible,
                   const std::string& shell_command,
                   const std::string& theme,
                   ChatState* state,
                   const std::string& tool_call_id,
                   const std::string& open_session_id) {
    // ── Title row: ▸ # description · tool          ✓ 4ms ──
    Elements title_row;
    if (collapsible) {
        auto arrow_el = text(collapsed ? "▸" : "▾") | bold;
        if (state && !tool_call_id.empty() && state->tool_arrow_boxes) {
            arrow_el = std::move(arrow_el) | reflect_simple((*state->tool_arrow_boxes)[tool_call_id]);
        }
        title_row.push_back(std::move(arrow_el) | color(accent_color));
        title_row.push_back(text(" "));
    } else {
        title_row.push_back(text("  "));
    }

    std::string command = shell_command;
    if (command.rfind("$ ", 0) == 0) command = command.substr(2);

    const bool has_distinct_description =
        !description.empty() && description != shell_command &&
        description != command && !title.empty();

    if (has_distinct_description) {
        if (!icon.empty() && icon != "$") {
            title_row.push_back(text(icon + " ") | dim | color(accent_color));
        }
        title_row.push_back(text("# " + truncate_utf8(description, 60)) | bold |
                            color(command_fg(theme)));
        if (!title.empty() && description.find(title) == std::string::npos) {
            title_row.push_back(text(" · " + title) | dim | color(muted_fg(theme)));
        }
    } else if (!command.empty()) {
        title_row.push_back(text("$ ") | bold | color(prompt_green(theme)));
        title_row.push_back(text(truncate_utf8(command, 70)) | bold |
                            color(command_fg(theme)));
    } else {
        if (!icon.empty() && icon != "$") {
            title_row.push_back(text(icon + " ") | dim | color(accent_color));
        }
        title_row.push_back(text(!title.empty() ? title : "tool") | bold |
                            color(command_fg(theme)));
    }

    title_row.push_back(filler());

    const auto timing = format_duration(duration_ms);
    if (!timing.empty()) {
        title_row.push_back(text(timing + " ") | dim | color(muted_fg(theme)));
    }

    if (is_running || status == "running" || status == "calling") {
        // Upstream running state: animated marker + elapsed (footer frame
        // repaints ~4fps so this ticks without extra timers).
        std::string elapsed;
        if (duration_ms > 0) {
            const auto t = format_duration(duration_ms);
            if (!t.empty()) elapsed = " " + t;
        }
        title_row.push_back(
            text("⠋" + elapsed) | color(Color::Yellow) | bold);
    } else if (status == "failed" || status == "error") {
        title_row.push_back(text("✗") | color(error_fg(theme)) | bold);
    } else if (status == "success" || status == "completed" ||
               !status.empty()) {
        title_row.push_back(text("✓") | color(success_fg(theme)) | bold);
    }

    Elements body;
    Element title_el = hbox(std::move(title_row));
    if (state && !open_session_id.empty() && !tool_call_id.empty() &&
        state->tool_task_boxes && state->tool_task_sessions) {
        (*state->tool_task_sessions)[tool_call_id] = open_session_id;
        title_el = std::move(title_el) |
                   reflect_simple((*state->tool_task_boxes)[tool_call_id]);
    }
    body.push_back(std::move(title_el));

    // When expanded, only render the explicit command line if there was a separate description
    if (!collapsed) {
        if (has_distinct_description && !command.empty()) {
            std::istringstream iss(command);
            std::string line;
            bool first_line = true;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                body.push_back(hbox({
                    text(first_line ? "  $ " : "    ") | bold | color(prompt_green(theme)),
                    text(line) | bold | color(command_fg(theme)),
                }));
                first_line = false;
            }
        }

        // Output content
        if (content != emptyElement()) {
            body.push_back(hbox({
                text("  "),
                std::move(content) | flex,
            }));
        }
    }

    auto block = vbox(std::move(body));
    // Soft left rail + panel background (OpenCode BlockTool feel).
    block = hbox({
        text("┃") | color(theme_is_light(theme) ? theme_faint(theme) : Color::RGB(0x44, 0x44, 0x55)),
        text(" "),
        std::move(block) | flex,
    });
    block = std::move(block) | bgcolor(panel_bg(theme));
    return vbox({std::move(block)});
}

// ════════════════════════════════════════════════════════════════════════════
//  Colored truncated output (shell stdout look)
// ════════════════════════════════════════════════════════════════════════════
Element render_truncated_output(const std::string& output,
                                 int max_lines,
                                 const std::string& theme,
                                 bool is_error) {
    Elements lines;
    std::istringstream stream(output);
    std::string line;
    int shown = 0;
    int total_lines = 0;
    {
        std::istringstream counter(output);
        std::string tmp;
        while (std::getline(counter, tmp)) ++total_lines;
        if (!output.empty() && output.back() != '\n' && total_lines == 0) {
            total_lines = 1;
        }
    }

    const Color line_color = is_error ? error_fg(theme) : output_fg(theme);
    const bool unlimited = max_lines <= 0;

    while (std::getline(stream, line)) {
        if (!unlimited && shown >= max_lines) {
            const int remaining = total_lines - max_lines;
            if (remaining > 0) {
                lines.push_back(hbox({
                    text("[+" + std::to_string(remaining) +
                         " more · click arrow to expand") |
                        dim | color(accent(theme)),
                }));
            }
            break;
        }
        lines.push_back(text(line.empty() ? " " : line) | color(line_color));
        ++shown;
    }

    if (lines.empty()) return emptyElement();
    return vbox(std::move(lines));
}

// ════════════════════════════════════════════════════════════════════════════
//  Helpers
// ════════════════════════════════════════════════════════════════════════════
static bool is_task_tool(const std::string& name) {
    return name == "task" || name == "Task" || name == "dispatch_agent";
}

// "Continued · Map callers": what a task call does and to whom. `result` is null
// while it runs.
static std::string task_call_title(const nlohmann::json& args, const nlohmann::json& result) {
    const nlohmann::json meta = result.is_object() && result.contains("metadata") &&
                                        result["metadata"].is_object()
                                    ? result["metadata"]
                                    : nlohmann::json::object();
    const std::string action = json_string(args, {"action"});
    const std::string id = json_string(args, {"task_id"});
    std::string label;
    if (json_string(meta, {"status"}) == "not_started") label = "Reuse check";
    else if (action == "wait") label = "Wait";
    else if (action == "status") label = "Team status";
    else if (action == "kill") label = "Stop";
    else if (action == "message") label = "Message";
    else label = id.empty() ? "New" : "Continued";
    std::string name = json_string(meta, {"description"});
    if (name.empty()) name = json_string(args, {"description"});
    if (name.empty() && id == "lead") name = "Orchestrator";
    if (name.empty()) name = id;
    if (name.empty() && (action.empty() || action == "run")) {
        name = json_string(args, {"prompt"});
        name = name.substr(0, name.find('\n'));
    }
    return name.empty() ? label : label + " · " + name;
}

static std::string extract_tool_description(const qcode::ToolCallContentPart& part) {
    const auto& args = part.arguments;
    if (!args.is_object()) return "";
    if (is_task_tool(part.tool_name)) return task_call_title(args, nullptr);
    return json_string(args, {"description", "desc", "prompt", "toolSummary", "Instruction", "instruction"});
}

static std::string extract_shell_command(const qcode::ToolCallContentPart& part) {
    const auto& args = part.arguments;
    if (!args.is_object()) return part.tool_name;

    if (is_bash_tool(part.tool_name)) {
        auto command = json_string(args, {"CommandLine", "command", "cmd", "script"});
        if (!command.empty()) return command;
    }

    if (part.tool_name == "image" || part.tool_name == "view_image") {
        auto path = json_string(args, {"path", "file", "file_path", "filename"});
        if (!path.empty()) return "image " + path;
    }

    if (part.tool_name == "task" || part.tool_name == "dispatch_agent" || part.tool_name == "manage_task") {
        auto action = json_string(args, {"Action", "action"});
        auto desc = json_string(args, {"description", "prompt", "TaskId", "taskId"});
        if (!action.empty() || !desc.empty()) {
            return "task " + (action.empty() ? "" : action + " ") + desc;
        }
    }

    const auto kv = tool_info_kv(args);
    if (!kv.empty()) return "⚙ " + part.tool_name + " " + kv;
    return "⚙ " + part.tool_name;
}

static std::string extract_result_output(const qcode::ToolResultContentPart& part) {
    // Upstream toolError(): prefer trimmed message, never a raw JSON dump.
    if (part.result.is_string()) return part.result.get<std::string>();
    if (!part.result.is_object()) return part.result.dump();
    if (ImageTool::is_image_result(part)) return ImageTool::summary(part.result);
    auto output = json_string(part.result, {"output", "content", "result",
                                            "summary", "matches", "error", "message"});
    if (!output.empty()) return output;
    if (part.result.contains("error") && part.result["error"].is_string())
        return part.result["error"].get<std::string>();
    // Last resort: compact single-line summary, not pretty dump.
    std::string flat = part.result.dump();
    for (char& c : flat) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    if (flat.size() > 300) flat = flat.substr(0, 297) + "...";
    return flat;
}



static Element render_shell_output(const qcode::ToolCallContentPart& call_part,
                                   const qcode::ToolResultContentPart& result_part,
                                   const std::string& theme,
                                   bool collapsed) {
    if (collapsed && !result_part.is_error) return emptyElement();
    if (result_part.is_error) {
        // Upstream failTool: one-line "✖ name failed: err" stays visible
        // even when collapsed.
        const auto out = extract_result_output(result_part);
        Elements err_body;
        err_body.push_back(text(tool_fail_text(tool_display_name(call_part.tool_name), out)) |
                           color(error_fg(theme)) | bold);
        if (!collapsed && !out.empty()) {
            err_body.push_back(render_truncated_output(out, 8, theme, true));
        }
        return vbox(std::move(err_body));
    }

    Elements body;
    if (call_part.arguments.is_object()) {
        const auto workdir =
            json_string(call_part.arguments, {"workdir", "cwd", "Cwd"});
        if (!workdir.empty()) {
            body.push_back(hbox({
                text("in ") | dim | color(muted_fg(theme)),
                text(workdir) | dim | color(theme_is_light(theme) ? accent2(theme) : Color::RGB(0x7A, 0xA2, 0xF7)),
            }));
        }
    }

    const auto output = extract_result_output(result_part);
    if (!output.empty()) {
        body.push_back(render_truncated_output(
            output, 0, theme,
            result_part.is_error));
    }

    if (is_bash_tool(call_part.tool_name) &&
        result_part.result.is_object() &&
        result_part.result.contains("metadata") &&
        result_part.result["metadata"].is_object() &&
        result_part.result["metadata"].contains("exit")) {
        const int exit_code = result_part.result["metadata"]["exit"].get<int>();
        const auto exit_color = exit_code == 0 ? success_fg(theme) : error_fg(theme);
        body.push_back(hbox({
            text(exit_code == 0 ? "✓" : "✗") | color(exit_color) | bold,
            text(" exit " + std::to_string(exit_code)) | color(exit_color),
        }));
    }

    if (body.empty()) return emptyElement();
    return vbox(std::move(body));
}

static Element render_tool_call(const qcode::ToolCallContentPart& part,
                                 const std::string& theme,
                                 const ChatState& state) {
    const auto command = extract_shell_command(part);
    const auto desc = extract_tool_description(part);
    
    Elements body;
    // Upstream startTool text: "running <desc|tool>" + live elapsed in title.
    body.push_back(text(tool_start_text(tool_display_name(part.tool_name), desc)) |
                   dim | color(Color::Yellow));

    return ToolBlock(tool_icon(part.tool_name),
                      tool_display_name(part.tool_name), desc,
                      vbox(std::move(body)), true,
                      "running", accent(theme), 0.0, false, false,
                      command, theme, const_cast<ChatState*>(&state), part.id);
}

static Element render_tool_result(const qcode::ToolResultContentPart& part,
                                   const std::string& theme,
                                   const ChatState& state) {
    std::string tool_name;
    if (part.result.is_object()) {
        tool_name = json_string(part.result, {"tool_name", "title"});
    }
    const std::string status = part.is_error ? "failed" : "success";
    const auto output = extract_result_output(part);
    std::string open_sid;
    if (tool_name == "task" || tool_name == "Task") {
        open_sid = TaskTool::session_id_from_result(part.result);
    }
    return ToolBlock(tool_icon(tool_name), tool_display_name(tool_name), "",
                      output.empty()
                          ? emptyElement()
                          : render_truncated_output(output, 18, theme, part.is_error),
                      false, status,
                      part.is_error ? theme_error(theme) : theme_success(theme),
                      part.duration_ms, false, true,
                      tool_name.empty() ? "tool" : tool_name, theme,
                      const_cast<ChatState*>(&state), part.tool_call_id, open_sid);
}

// Opencode-style reasoning header: warning-coloured "+/- Thought" toggle
// (collapsed by default; static while busy — footer owns the spinner).
// Header-only click box: only the "+/- Thought" line toggles (body clicks
// pass through). Collapsed + expanded share the existing panel_bg + rail
// so Thought matches ToolBlock/User rows — no new palette entries.
static Element render_reasoning(const qcode::ReasoningContentPart& rp,
                                 const std::string& theme,
                                 bool expanded = true,
                                 bool busy = false,
                                 HitBox* header_box = nullptr,
                                 int terminal_width = 0,
                                 bool cache_markdown = true) {
    // Blank thinking (whitespace chunks kept for replay) has nothing to show.
    if (rp.text.find_first_not_of(" \t\r\n") == std::string::npos) {
        return emptyElement();
    }

    auto thought_line = [&](const char* marker) {
        return hbox({
            text(marker) | bold | color(theme_warning(theme)),
            text(" Thought") | color(theme_warning(theme)),
        });
    };

    // Collapsed summary — mirrors opencode hide-mode "+ Thought" (click the
    // header to expand; markers communicate the toggle). Always static: the
    // single animated spinner lives in the footer (single ownership).
    if (!expanded) {
        (void)busy;
        // Token estimate (chars/4, same estimator as generation_service) so
        // the collapsed line carries its cost like upstream usage totals.
        Elements bits = {thought_line("+")};
        if (!rp.text.empty()) {
            const long long est = (long long)(rp.text.size() + 3) / 4;
            bits.push_back(text(" · " + format_compact_tokens(est)) |
                           dim | color(dim_gray(theme)));
        }
        bits.push_back(text(" · click to expand") | dim | color(dim_gray(theme)));
        Element header = hbox(std::move(bits));
        if (header_box) header = std::move(header) | reflect_simple(*header_box);
        // Same existing background + rail as ToolBlock/User rows.
        return hbox({
                   text("┃") | color(theme_warning(theme)),
                   text(" "),
                   std::move(header) | flex,
               }) |
               bgcolor(panel_bg(theme));
    }

    Elements md = render_markdown(rp.text, theme, terminal_width, cache_markdown);
    Elements indented;
    for (auto& el : md) {
        indented.push_back(
            hbox({text("  "), std::move(el) | flex}) | dim);
    }

    Element header_row = hbox({
        thought_line("-"),
        text(" · click to collapse") | dim | color(dim_gray(theme)),
    });
    if (header_box) header_row = std::move(header_row) | reflect_simple(*header_box);
    Element content = vbox({
        std::move(header_row),
        vbox(std::move(indented)),
    });
    // One continuous rail + existing panel_bg for the whole Thought card.
    return hbox({
               text("┃") | color(theme_warning(theme)),
               text(" "),
               std::move(content) | flex,
           }) |
           bgcolor(panel_bg(theme));
}

Element render_message(const qcode::Message& msg, const ChatState& state,
                        const std::vector<ProviderInfo>& providers_list,
                        int selected_provider, int selected_model,
                        const std::string& theme,
                        const qcode::Message* adjacent_tool_results,
                        int message_index, int terminal_width,
                        bool in_flight,
                        std::span<const qcode::Message* const> paired_tool_results) {
    Elements parts;

    const bool has_text = msg.has_text();
    const bool has_tool_results = msg.has_tool_results();

    if (msg.role == kMessageRoleAssistant && has_text) {
        std::string model_label;
        if (selected_provider >= 0 &&
            selected_provider < static_cast<int>(providers_list.size()) &&
            selected_model >= 0 &&
            selected_model < static_cast<int>(
                providers_list[selected_provider].models.size())) {
            model_label =
                providers_list[selected_provider].models[selected_model].name;
        }
        (void)model_label;  // used by the completion tail below
    } else if (msg.role == kMessageRoleUser && !has_tool_results) {
        // Opencode-style user block: left border in the agent colour with a
        // subtle panel background — no label chrome.
        Elements user_lines;
        const int wrap_w = plain_wrap_width(terminal_width);
        for (const auto& part : msg.content) {
            if (const auto* img =
                    std::get_if<qcode::ImageContentPart>(&part)) {
                user_lines.push_back(hbox({
                    text("┃ ") | color(user_green(theme)),
                    text("[image: " + img->mime_type + ", " +
                         std::to_string(img->data.size()) + " b64 chars]") |
                        dim,
                }) | bgcolor(theme_panel_bg(theme)));
                continue;
            }
            const auto* tp = std::get_if<qcode::TextContentPart>(&part);
            if (!tp || tp->text.empty()) continue;
            for (auto& chunk : wrap_plain_block(tp->text, wrap_w)) {
                user_lines.push_back(
                    hbox({text("┃ ") | color(user_green(theme)), std::move(chunk)}) |
                    bgcolor(theme_panel_bg(theme)));
            }
        }
        parts.push_back(vbox(std::move(user_lines)));
    } else if (msg.role == kMessageRoleSystem) {
        parts.push_back(hbox({
            text("ℹ ") | dim | color(theme_muted(theme)),
            text("System") | dim | color(theme_muted(theme)),
        }));
    }

    std::unordered_map<std::string, const qcode::ToolCallContentPart*> tool_calls;
    std::unordered_map<std::string, const qcode::ToolResultContentPart*> tool_results;

    for (const auto& part : msg.content) {
        if (const auto* tool_part = std::get_if<qcode::ToolCallContentPart>(&part)) {
            tool_calls[tool_part->id] = tool_part;
        } else if (const auto* result_part =
                       std::get_if<qcode::ToolResultContentPart>(&part)) {
            tool_results[result_part->tool_call_id] = result_part;
        }
    }
    auto collect_results = [&](const qcode::Message& rows) {
        for (const auto& part : rows.content) {
            if (const auto* result_part =
                    std::get_if<qcode::ToolResultContentPart>(&part)) {
                tool_results[result_part->tool_call_id] = result_part;
            }
        }
    };
    if (adjacent_tool_results != nullptr) collect_results(*adjacent_tool_results);
    for (const auto* rows : paired_tool_results) collect_results(*rows);

    std::unordered_set<std::string> rendered_tool_results;

    // Thinking traces toggle by CLICKING the "+/- Thought" header (mirrors
    // opencode's onMouseUp toggle); per-message state, default collapsed.
    // Stable key: history row index when the view provides it, otherwise the
    // message address (unit tests render standalone messages).
    const bool turn_busy =
        state.is_generating && state.is_generating->load();
    const unsigned long thinking_key =
        message_index >= 0 ? static_cast<unsigned long>(message_index)
                           : reinterpret_cast<unsigned long>(&msg);
    bool thinking_expanded = false;
    if (state.thinking_expand_state) {
        auto it = state.thinking_expand_state->find(thinking_key);
        thinking_expanded =
            it != state.thinking_expand_state->end() && it->second;
    }

    for (const auto& part : msg.content) {
        if (const auto* reasoning_part =
                       std::get_if<qcode::ReasoningContentPart>(&part)) {
            if (*state.show_thinking) {
                // Header-only hit box: only the "+/- Thought" line toggles
                // (body clicks pass through). Box is filled for next frame.
                HitBox* header_box = nullptr;
                if (state.thinking_header_boxes) {
                    header_box =
                        &(*state.thinking_header_boxes)[thinking_key];
                }
                Element block = render_reasoning(*reasoning_part, theme,
                                                 thinking_expanded, turn_busy,
                                                 header_box, terminal_width,
                                                 !in_flight);
                parts.push_back(std::move(block));
            }
        } else if (const auto* tool_part =
                       std::get_if<qcode::ToolCallContentPart>(&part)) {
            auto result_it = tool_results.find(tool_part->id);
            if (result_it != tool_results.end()) {
                bool collapsed = true;
                if (state.tool_collapse_state &&
                    state.tool_collapse_state->count(tool_part->id)) {
                    collapsed = (*state.tool_collapse_state)[tool_part->id];
                }

                parts.push_back(render_tool_pair(
                    *tool_part, *result_it->second, theme, collapsed, true,
                    state));
                rendered_tool_results.insert(tool_part->id);
            } else {
                parts.push_back(render_tool_call(*tool_part, theme, state));
            }
        } else if (const auto* result_part =
                       std::get_if<qcode::ToolResultContentPart>(&part)) {
            if (rendered_tool_results.count(result_part->tool_call_id)) {
                continue;
            }
            parts.push_back(render_tool_result(*result_part, theme, state));
            rendered_tool_results.insert(result_part->tool_call_id);
        } else if (const auto* text_part = std::get_if<qcode::TextContentPart>(&part)) {
            if (text_part->text.empty()) continue;
            if (msg.role == kMessageRoleUser && !has_tool_results) {
                continue;
            }
            if (msg.role == kMessageRoleSystem) {
                Elements sys_lines;
                for (auto& chunk : wrap_plain_block(
                         text_part->text, plain_wrap_width(terminal_width))) {
                    sys_lines.push_back(
                        hbox({text("  "), std::move(chunk) | dim}));
                }
                parts.push_back(vbox(std::move(sys_lines)));
            } else {
                Elements md = render_markdown(text_part->text, theme,
                                              terminal_width, !in_flight);
                Elements indented;
                for (auto& el : md) {
                    indented.push_back(hbox({text("   "), std::move(el) | flex}));
                }
                parts.push_back(vbox(std::move(indented)));
            }
        }
    }

    // No completion tail: model/mode live in the header + footer (single
    // owner each). Rendering them per-message duplicates the header.

    return vbox(std::move(parts));
}

static Element render_tool_pair(const qcode::ToolCallContentPart& call_part,
                                 const qcode::ToolResultContentPart& result_part,
                                 const std::string& theme,
                                 bool collapsed,
                                 bool collapsible,
                                 const ChatState& state) {
    const auto command = extract_shell_command(call_part);
    auto desc = extract_tool_description(call_part);
    if (result_part.result.is_object()) {
        const auto title = json_string(result_part.result, {"title"});
        if (is_task_tool(call_part.tool_name) && call_part.arguments.is_object())
            desc = task_call_title(call_part.arguments, result_part.result);
        else if (!title.empty()) desc = title;
        else if (result_part.result.contains("metadata") &&
                 result_part.result["metadata"].is_object()) {
            const auto meta_desc = json_string(
                result_part.result["metadata"], {"description"});
            if (!meta_desc.empty()) desc = meta_desc;
        }
    }

    // A failed subagent run is a successful tool call that carries an error.
    const bool failed = result_part.is_error ||
                        (is_task_tool(call_part.tool_name) && result_part.result.is_object() &&
                         result_part.result.contains("error"));
    const std::string status = failed ? "failed" : "success";
    const Color status_color = failed ? theme_error(theme) : theme_success(theme);

    std::string open_sid;
    if (call_part.tool_name == "task" || call_part.tool_name == "Task") {
        open_sid = TaskTool::session_id_from_result(result_part.result);
    }
    return ToolBlock(
        tool_icon(call_part.tool_name), tool_display_name(call_part.tool_name),
        desc, render_shell_output(call_part, result_part, theme, collapsed),
        false, status, status_color, result_part.duration_ms, collapsed,
        collapsible, command, theme, const_cast<ChatState*>(&state),
        call_part.id, open_sid);
}

}  // namespace qcode
