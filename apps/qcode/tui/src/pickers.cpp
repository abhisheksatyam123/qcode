#include "pickers.h"
#include <ftxui/screen/string.hpp>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <string>

namespace qcode {
namespace tui {

using namespace ftxui;

ftxui::Element search_bar(const std::string& query, const std::string& theme) {
    return hbox({
        text(" > ") | bold | color(accent(theme)),
        query.empty()
            ? (text("Search...") | dim | color(theme_text_muted(theme)))
            : (text(query) | color(theme_text(theme))),
        filler(),
    });
}

// ── Theme selector popup ──
ftxui::Element build_theme_popup(
    const std::vector<ThemeEntry>& entries,
    int select_idx,
    const std::string& active_theme,
    const std::string& query,
    const std::string& theme
) {
    Elements lines;
    lines.push_back(text(" Select Theme") | bold | color(accent2(theme)));
    lines.push_back(separatorLight());
    lines.push_back(search_bar(query, theme));
    lines.push_back(separatorLight());

    if (entries.empty()) {
        lines.push_back(text("  (no matches)") | dim);
    } else {
        const int total = static_cast<int>(entries.size());
        select_idx = std::clamp(select_idx, 0, total - 1);

        constexpr int MAX_VISIBLE = 8;
        int window_start = 0;
        if (select_idx >= MAX_VISIBLE) {
            window_start = select_idx - MAX_VISIBLE + 1;
        }
        int window_end = std::min(total, window_start + MAX_VISIBLE);

        if (window_start > 0) {
            lines.push_back(text("  ▲ " + std::to_string(window_start) + " more themes above") | dim | color(accent(theme)));
        }

        for (int i = window_start; i < window_end; i++) {
            const auto& e = entries[i];
            bool active = (e.name == active_theme);
            std::string marker = (i == select_idx) ? " ▶ " : (active ? " ● " : "   ");

            auto swatch = hbox({
                text(" ■") | color(accent(e.name)),
                text("■ ") | color(accent2(e.name)),
            });

            auto row = hbox({
                text(marker) | color(i == select_idx ? accent2(theme) : (active ? accent(theme) : theme_fg(theme))),
                swatch,
                text(e.name) | (i == select_idx ? bold : nothing) | color(i == select_idx ? theme_text(theme) : (active ? accent2(theme) : theme_subtle(theme))),
                text("  (" + e.description + ")") | dim,
            });

            if (i == select_idx)
                row = row | bgcolor(bg_popup(theme)) | bold;
            else if (active)
                row = row | color(accent2(theme));
            lines.push_back(row);
        }

        if (window_end < total) {
            lines.push_back(text("  ▼ " + std::to_string(total - window_end) + " more themes below") | dim | color(accent(theme)));
        }
    }

    lines.push_back(separatorLight());
    lines.push_back(text(" ↑↓ navigate  Enter select  Esc cancel") | dim);

    return vbox(std::move(lines)) | borderRounded | bgcolor(bg_popup(theme)) | color(accent(theme)) |
           size(WIDTH, EQUAL, 56) | hcenter;
}

// ── Model selector popup with model details panel ──
ftxui::Element build_model_popup(
    const std::vector<ModelEntry>& entries,
    int select_idx,
    int selected_provider,
    int selected_model,
    const std::string& query,
    const std::string& theme
) {
    Elements left_lines;
    left_lines.push_back(text(" Select Model") | bold | color(accent2(theme)));
    left_lines.push_back(separatorLight());

    left_lines.push_back(search_bar(query, theme));
    left_lines.push_back(separatorLight());

    Elements right_lines;
    right_lines.push_back(text(" Model Details") | bold | color(accent2(theme)));
    right_lines.push_back(separatorLight());

    if (entries.empty()) {
        left_lines.push_back(text("  (no matches)") | dim);
        right_lines.push_back(text("  No model selected") | dim);
    } else {
        const int total = static_cast<int>(entries.size());
        select_idx = std::clamp(select_idx, 0, total - 1);

        constexpr int MAX_VISIBLE = 8;
        int window_start = 0;
        if (select_idx >= MAX_VISIBLE) {
            window_start = select_idx - MAX_VISIBLE + 1;
        }
        int window_end = std::min(total, window_start + MAX_VISIBLE);

        if (window_start > 0) {
            left_lines.push_back(text("  ▲ " + std::to_string(window_start) + " more models above") | dim | color(accent(theme)));
        }

        std::string last_cat;
        for (int i = window_start; i < window_end; i++) {
            const auto& e = entries[i];
            if (e.category != last_cat) {
                if (!last_cat.empty() || i > window_start) left_lines.push_back(text(""));
                left_lines.push_back(text(" " + e.category) | bold | color(accent2(theme)));
                last_cat = e.category;
            }

            bool active = (e.provider_idx == selected_provider && e.model_idx == selected_model);
            std::string marker = (i == select_idx) ? " ▶ " : (active ? " ● " : "   ");
            std::string line_text = marker + e.model_name;

            auto line = text(line_text);
            if (i == select_idx)
                line = line | bgcolor(bg_popup(theme)) | bold;
            else if (active)
                line = line | color(accent2(theme));
            left_lines.push_back(line);
        }

        if (window_end < total) {
            left_lines.push_back(text("  ▼ " + std::to_string(total - window_end) + " more models below") | dim | color(accent(theme)));
        }

        // ── Populate Right details panel for selected item ──
        const auto& sel_entry = entries[select_idx];
        right_lines.push_back(hbox({ text(" Model: ") | bold | color(accent(theme)), text(sel_entry.model_name) | bold }));
        right_lines.push_back(hbox({ text(" Provider: ") | dim, text(sel_entry.category) }));
        if (!sel_entry.model_id.empty() && sel_entry.model_id != sel_entry.model_name) {
            right_lines.push_back(hbox({ text(" ID: ") | dim, text(sel_entry.model_id) | dim }));
        }
    }

    left_lines.push_back(separatorLight());
    left_lines.push_back(text(" ↑↓ navigate  Enter select  Esc cancel") | dim);

    auto left_box = vbox(std::move(left_lines)) | size(WIDTH, EQUAL, 34);
    auto right_box = vbox(std::move(right_lines)) | size(WIDTH, EQUAL, 40);

    return hbox({ left_box, separatorLight(), right_box }) | borderRounded | bgcolor(bg_popup(theme)) | color(accent(theme)) | hcenter;
}

std::string format_relative_time(long long ts) {
    if (ts <= 0) return "";
    auto now = std::chrono::system_clock::now();
    long long now_sec = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
    long long diff = now_sec - ts;
    if (diff < 0) diff = 0;
    if (diff < 60) return "just now";
    if (diff < 3600) return std::to_string(diff / 60) + "m ago";
    if (diff < 86400) return std::to_string(diff / 3600) + "h ago";
    if (diff < 86400 * 7) return std::to_string(diff / 86400) + "d ago";
    std::time_t t = static_cast<std::time_t>(ts);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%b %d", &tm);
    return buf;
}

// ── Session selector popup ──
ftxui::Element build_session_popup(
    const std::vector<session::SessionInfo>& entries,
    int select_idx,
    const std::string& active_session_id,
    const std::string& query,
    const std::string& theme
) {
    Elements lines;
    lines.push_back(text(" Select Session") | bold | color(accent2(theme)));
    lines.push_back(separatorLight());
    lines.push_back(search_bar(query, theme));
    lines.push_back(separatorLight());

    if (entries.empty()) {
        lines.push_back(text("  (no matches)") | dim);
    } else {
        const int total = static_cast<int>(entries.size());
        select_idx = std::clamp(select_idx, 0, total - 1);

        constexpr int MAX_VISIBLE = 8;
        int window_start = 0;
        if (select_idx >= MAX_VISIBLE) {
            window_start = select_idx - MAX_VISIBLE + 1;
        }
        int window_end = std::min(total, window_start + MAX_VISIBLE);

        if (window_start > 0) {
            lines.push_back(text("  ▲ " + std::to_string(window_start) + " more sessions above") | dim | color(accent(theme)));
        }

        for (int i = window_start; i < window_end; i++) {
            const auto& e = entries[i];
            bool active = (e.id == active_session_id);
            std::string marker = (i == select_idx) ? " ▶ " : (active ? " ● " : "   ");
            
            std::string time_str = format_relative_time(e.last_active_at);
            std::string count_str = e.message_count > 0 ? (std::to_string(e.message_count) + " msgs") : "new";

            auto row = hbox({
                text(marker) | color(i == select_idx ? accent2(theme) : (active ? accent(theme) : theme_fg(theme))),
                text(e.title) | (i == select_idx ? bold : nothing) | color(i == select_idx ? theme_text(theme) : (active ? accent2(theme) : theme_subtle(theme))),
                text(!e.model.empty() ? (" [" + e.model + "]") : "") | dim | color(Color::CyanLight),
                text(!e.workspace.empty() ? (" " + e.workspace) : "") | dim | color(dim_gray(theme)),
                filler(),
                text(" " + count_str + " ") | dim | color(theme_subtle(theme)),
                text(!time_str.empty() ? ("· " + time_str + " ") : " ") | dim | color(accent2(theme)),
            });

            if (i == select_idx)
                row = row | bgcolor(bg_popup(theme)) | bold;
            else if (active)
                row = row | color(accent2(theme));
            lines.push_back(row);
        }

        if (window_end < total) {
            lines.push_back(text("  ▼ " + std::to_string(total - window_end) + " more sessions below") | dim | color(accent(theme)));
        }
    }

    lines.push_back(separatorLight());
    lines.push_back(text(" ↑↓ navigate  Enter select  Ctrl-D delete  Esc cancel") | dim);

    return vbox(std::move(lines)) | borderRounded | bgcolor(bg_popup(theme)) | color(accent(theme)) |
           size(WIDTH, EQUAL, 60) | hcenter;
}

constexpr int kVariantPopupWidth = 72;

// Clips `s` to `max_width` terminal cells, ending in "…" when cut.
static std::string fit_cells(const std::string& s, int max_width) {
    if (max_width <= 0) return {};
    if (ftxui::string_width(s) <= max_width) return s;
    std::string out;
    int width = 0;
    for (const auto& glyph : ftxui::Utf8ToGlyphs(s)) {
        const int w = ftxui::string_width(glyph);
        if (width + w > max_width - 1) break;
        out += glyph;
        width += w;
    }
    return out + "…";
}

ftxui::Element build_variant_popup(
    const std::vector<VariantEntry>& entries,
    int select_idx,
    const std::string& active_variant,
    const std::string& query,
    const std::string& theme
) {
    Elements lines;
    lines.push_back(text(" Select Variant") | bold | color(accent2(theme)));
    lines.push_back(separatorLight());
    lines.push_back(search_bar(query, theme));
    lines.push_back(separatorLight());

    if (entries.empty()) {
        lines.push_back(text("  (no matches)") | dim);
    } else {
        const int total = static_cast<int>(entries.size());
        select_idx = std::clamp(select_idx, 0, total - 1);
        // Titles never shrink; descriptions are clipped to the popup.
        constexpr int kInnerWidth = kVariantPopupWidth - 2;
        for (int i = 0; i < total; ++i) {
            const auto& e = entries[i];
            const bool active = (e.id == active_variant);
            const std::string marker =
                (i == select_idx) ? " ▶ " : (active ? " ● " : "   ");
            const int room = kInnerWidth - 3 - ftxui::string_width(e.title) - 2;
            auto row = hbox({
                text(marker) | color(i == select_idx ? accent2(theme)
                                : (active ? accent(theme) : theme_fg(theme))),
                text(e.title) |
                    (i == select_idx ? bold : nothing) |
                    color(i == select_idx ? theme_text(theme)
                          : (active ? accent2(theme) : theme_subtle(theme))),
                text("  " + fit_cells(e.description, room)) | dim,
            });
            if (i == select_idx)
                row = row | bgcolor(bg_popup(theme)) | bold;
            else if (active)
                row = row | color(accent2(theme));
            lines.push_back(row);
        }
    }

    lines.push_back(separatorLight());
    lines.push_back(text(" ↑↓ navigate  Enter select  Esc cancel") | dim);
    return vbox(std::move(lines)) | borderRounded | bgcolor(bg_popup(theme)) |
           color(accent(theme)) | size(WIDTH, EQUAL, kVariantPopupWidth) | hcenter;
}

ftxui::Element build_help_popup(const std::string& theme) {
    auto key = [&](const std::string& k, const std::string& label) {
        return hbox({
            text("  " + k) | bold | color(theme_text(theme)) |
                size(WIDTH, EQUAL, 16),
            text(label) | dim | color(theme_text_muted(theme)),
        });
    };
    Elements lines;
    lines.push_back(hbox({
        text(" Help") | bold | color(theme_text(theme)),
        filler(),
        text("esc/enter") | dim | color(theme_text_muted(theme)),
        text(" "),
    }));
    lines.push_back(separatorLight());
    lines.push_back(text(" Type / in the prompt to see every command.") |
                    dim | color(theme_text_muted(theme)));
    lines.push_back(text(""));
    lines.push_back(text(" Session") | bold | color(accent2(theme)));
    lines.push_back(key("/new", "New session"));
    lines.push_back(key("/session", "Switch session"));
    lines.push_back(key("/compact", "Summarize context"));
    lines.push_back(text(""));
    lines.push_back(text(" Model") | bold | color(accent2(theme)));
    lines.push_back(key("/model", "Switch model"));
    lines.push_back(key("/variant", "Reasoning effort"));
    lines.push_back(text(""));
    lines.push_back(text(" View") | bold | color(accent2(theme)));
    lines.push_back(key("esc", "Stop generation"));
    lines.push_back(key("/retry", "Retry last prompt"));
    lines.push_back(key("/thinking", "Show / hide thinking"));
    lines.push_back(key("f3", "Copy mode (select text)"));
    lines.push_back(key("click", "Tabs, files, tasks, ▸ tool blocks"));
    lines.push_back(separatorLight());
    lines.push_back(text(" enter close") | dim | color(theme_text_muted(theme)));
    return vbox(std::move(lines)) | borderRounded | bgcolor(bg_popup(theme)) |
           color(theme_border(theme)) | size(WIDTH, EQUAL, 52) | hcenter;
}

}  // namespace tui
}  // namespace qcode
