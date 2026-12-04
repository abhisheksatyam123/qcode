#pragma once

#include <ftxui/screen/color.hpp>
#include <string>
#include <vector>

namespace qcode {

struct ThemeEntry {
    std::string name;
    std::string description;
};

// Terminal palette for one theme. The rows live in themes_generated.h, made
// from themes/themes.json, which the web UI's THEMES table is generated from
// too, so both UIs offer the same themes with the same base colours.
// Roles mirror opencode's Theme type: base chrome + markdown* + syntax*.
struct ThemePalette {
    const char* id;
    const char* title;
    bool light;  // light background: the TUI paints its own background
    unsigned accent;
    unsigned accent2;
    unsigned success;
    unsigned error;
    unsigned muted;
    unsigned panel_bg;
    unsigned warning;
    unsigned bg;
    unsigned md_text;
    unsigned md_heading;
    unsigned md_link;
    unsigned md_link_text;
    unsigned md_code;
    unsigned md_quote;
    unsigned md_emph;
    unsigned md_strong;
    unsigned md_hr;
    unsigned md_list_item;
    unsigned md_list_enum;
    unsigned md_image;
    unsigned md_image_text;
    unsigned md_codeblock;
    unsigned syn_comment;
    unsigned syn_keyword;
    unsigned syn_function;
    unsigned syn_variable;
    unsigned syn_string;
    unsigned syn_number;
    unsigned syn_type;
    unsigned syn_operator;
    unsigned syn_punct;
};

}  // namespace qcode

#include <qcode/ui/themes_generated.h>

namespace qcode {

inline constexpr const char* kDefaultTheme = "opencode";

inline const ThemePalette* find_theme_palette(const std::string& theme) {
    for (const auto& p : kThemePalettes) {
        if (theme == p.id) return &p;
    }
    return nullptr;
}

// Palette for `theme`; unknown names (old configs, typos) use the default.
inline const ThemePalette& theme_palette(const std::string& theme) {
    if (const auto* p = find_theme_palette(theme)) return *p;
    return *find_theme_palette(kDefaultTheme);
}

inline bool is_known_theme(const std::string& theme) {
    return find_theme_palette(theme) != nullptr;
}

inline bool theme_is_light(const std::string& theme) {
    return theme_palette(theme).light;
}

inline std::vector<ThemeEntry> builtin_theme_entries() {
    std::vector<ThemeEntry> out;
    for (const auto& p : kThemePalettes) out.push_back({p.id, p.title});
    return out;
}

inline ftxui::Color from_hex(unsigned rgb) {
    return ftxui::Color::RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

// `t` of the way from colour a to colour b (0 = a, 1 = b).
inline ftxui::Color mix_hex(unsigned a, unsigned b, double t) {
    auto ch = [&](int shift) {
        const double x = (a >> shift) & 0xFF, y = (b >> shift) & 0xFF;
        return static_cast<uint8_t>(x + (y - x) * t + 0.5);
    };
    return ftxui::Color::RGB(ch(16), ch(8), ch(0));
}

// ── Base roles ──────────────────────────────────────────────────────────────
inline ftxui::Color accent(const std::string& theme = kDefaultTheme) { return from_hex(theme_palette(theme).accent); }
inline ftxui::Color accent2(const std::string& theme = kDefaultTheme) { return from_hex(theme_palette(theme).accent2); }
inline ftxui::Color theme_prompt(const std::string& theme) { return accent2(theme); }
inline ftxui::Color theme_success(const std::string& theme) { return from_hex(theme_palette(theme).success); }
inline ftxui::Color theme_error(const std::string& theme) { return from_hex(theme_palette(theme).error); }
inline ftxui::Color theme_muted(const std::string& theme) { return from_hex(theme_palette(theme).muted); }
inline ftxui::Color theme_warning(const std::string& theme) { return from_hex(theme_palette(theme).warning); }
inline ftxui::Color theme_panel_bg(const std::string& theme) { return from_hex(theme_palette(theme).panel_bg); }
inline ftxui::Color theme_bg(const std::string& theme) { return from_hex(theme_palette(theme).bg); }
inline ftxui::Color theme_text(const std::string& theme = kDefaultTheme) { return from_hex(theme_palette(theme).md_text); }
inline ftxui::Color theme_text_muted(const std::string& theme = kDefaultTheme) { return theme_muted(theme); }
inline ftxui::Color theme_border(const std::string& theme = kDefaultTheme) { return theme_muted(theme); }

// Secondary text, between body text and muted (was Color::GrayLight).
inline ftxui::Color theme_subtle(const std::string& theme = kDefaultTheme) {
    const auto& p = theme_palette(theme);
    return mix_hex(p.md_text, p.muted, 0.45);
}
// Faint chrome: separators, hints (was Color::GrayDark / a fixed grey).
inline ftxui::Color theme_faint(const std::string& theme = kDefaultTheme) {
    const auto& p = theme_palette(theme);
    return mix_hex(p.muted, p.bg, 0.25);
}
// Popup / overlay background (was a fixed #222222).
inline ftxui::Color bg_popup(const std::string& theme = kDefaultTheme) {
    const auto& p = theme_palette(theme);
    return p.light ? from_hex(p.panel_bg) : ftxui::Color::RGB(0x22, 0x22, 0x22);
}
// Background behind the whole screen: the terminal's own for dark themes,
// the theme's for light ones (dark text would vanish on a dark terminal).
inline ftxui::Color theme_screen_bg(const std::string& theme) {
    return theme_is_light(theme) ? theme_bg(theme) : ftxui::Color(ftxui::Color::Default);
}
// Foreground where code used Color::Default (terminal's own text colour).
inline ftxui::Color theme_fg(const std::string& theme) {
    return theme_is_light(theme) ? theme_text(theme) : ftxui::Color(ftxui::Color::Default);
}
inline ftxui::Color user_green(const std::string& theme = kDefaultTheme) {
    return theme_is_light(theme) ? theme_success(theme) : ftxui::Color::RGB(0x22, 0xBB, 0x88);
}
inline ftxui::Color dim_gray(const std::string& theme = kDefaultTheme) {
    return theme_is_light(theme) ? theme_faint(theme) : ftxui::Color(ftxui::Color::GrayDark);
}

// ── Markdown + syntax roles ─────────────────────────────────────────────────
inline ftxui::Color theme_md_text(const std::string& theme) { return theme_text(theme); }
inline ftxui::Color theme_md_heading(const std::string& theme) { return from_hex(theme_palette(theme).md_heading); }
inline ftxui::Color theme_md_link(const std::string& theme) { return from_hex(theme_palette(theme).md_link); }
inline ftxui::Color theme_md_link_text(const std::string& theme) { return from_hex(theme_palette(theme).md_link_text); }
inline ftxui::Color theme_md_code(const std::string& theme) { return from_hex(theme_palette(theme).md_code); }
inline ftxui::Color theme_md_quote(const std::string& theme) { return from_hex(theme_palette(theme).md_quote); }
inline ftxui::Color theme_md_emph(const std::string& theme) { return from_hex(theme_palette(theme).md_emph); }
inline ftxui::Color theme_md_strong(const std::string& theme) { return from_hex(theme_palette(theme).md_strong); }
inline ftxui::Color theme_md_hr(const std::string& theme) { return from_hex(theme_palette(theme).md_hr); }
inline ftxui::Color theme_md_list_item(const std::string& theme) { return from_hex(theme_palette(theme).md_list_item); }
inline ftxui::Color theme_md_list_enum(const std::string& theme) { return from_hex(theme_palette(theme).md_list_enum); }
inline ftxui::Color theme_md_image(const std::string& theme) { return from_hex(theme_palette(theme).md_image); }
inline ftxui::Color theme_md_image_text(const std::string& theme) { return from_hex(theme_palette(theme).md_image_text); }
inline ftxui::Color theme_md_codeblock(const std::string& theme) { return from_hex(theme_palette(theme).md_codeblock); }
inline ftxui::Color theme_syn_comment(const std::string& theme) { return from_hex(theme_palette(theme).syn_comment); }
inline ftxui::Color theme_syn_keyword(const std::string& theme) { return from_hex(theme_palette(theme).syn_keyword); }
inline ftxui::Color theme_syn_function(const std::string& theme) { return from_hex(theme_palette(theme).syn_function); }
inline ftxui::Color theme_syn_variable(const std::string& theme) { return from_hex(theme_palette(theme).syn_variable); }
inline ftxui::Color theme_syn_string(const std::string& theme) { return from_hex(theme_palette(theme).syn_string); }
inline ftxui::Color theme_syn_number(const std::string& theme) { return from_hex(theme_palette(theme).syn_number); }
inline ftxui::Color theme_syn_type(const std::string& theme) { return from_hex(theme_palette(theme).syn_type); }
inline ftxui::Color theme_syn_operator(const std::string& theme) { return from_hex(theme_palette(theme).syn_operator); }
inline ftxui::Color theme_syn_punct(const std::string& theme) { return from_hex(theme_palette(theme).syn_punct); }

}  // namespace qcode
