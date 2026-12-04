#!/usr/bin/env python3
"""Generate qcode's theme tables from themes/themes.json (the single source).

Outputs:
  apps/webui/src/app.js                          the `const THEMES = {...};` block
                                                 between the <generated:themes> markers
  libqcode/include/qcode/ui/themes_generated.h   terminal palette table

Usage:
  python3 scripts/gen_themes.py           rewrite both outputs
  python3 scripts/gen_themes.py --check   exit 1 if either output is out of date
                                          (run by the CMake build)
Standard library only.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "themes" / "themes.json"
WEB = ROOT / "apps" / "webui" / "src" / "app.js"
TUI = ROOT / "libqcode" / "include" / "qcode" / "ui" / "themes_generated.h"

BASE_KEYS = ["bg", "surface", "raised", "text", "muted", "accent", "accent2",
             "danger", "warning", "success"]
WEB_KEYS = ["bg", "surface", "raised", "text", "muted", "accent", "accent2",
            "danger", "warning", "bubble", "success"]
TERM_KEYS = ["md_heading", "md_link", "md_link_text", "md_code", "md_quote", "md_emph",
             "md_strong", "md_hr", "md_list_item", "md_list_enum", "md_image",
             "md_image_text", "md_codeblock", "syn_comment", "syn_keyword", "syn_function",
             "syn_variable", "syn_string", "syn_number", "syn_type", "syn_operator",
             "syn_punct"]
# Minimum contrast against the theme background (WCAG): body text 4.5, other
# coloured text 3.0. md_hr is a rule, not text.
BODY_TEXT = {"text", "muted", "md_codeblock", "syn_variable"}
SKIP_CONTRAST = {"bg", "surface", "raised", "bubble", "md_hr"}

WEB_BEGIN = "// <generated:themes> from themes/themes.json by scripts/gen_themes.py. Do not edit by hand.\n"
WEB_END = "// </generated:themes>\n"
HEX = re.compile(r"^#[0-9A-Fa-f]{6}$")


def load():
    data = json.loads(SRC.read_text(encoding="utf-8"))
    themes = data["themes"]
    errors = []
    seen = set()
    for t in themes:
        tid = t.get("id", "?")
        if tid in seen:
            errors.append(f"{tid}: duplicate id")
        seen.add(tid)
        if t.get("scheme") not in ("dark", "light"):
            errors.append(f"{tid}: scheme must be dark or light")
        c, term = t.get("colors", {}), t.get("terminal", {})
        for k in BASE_KEYS:
            if not HEX.match(str(c.get(k, ""))):
                errors.append(f"{tid}: colors.{k} missing or not #RRGGBB")
        if "bubble" in c and not HEX.match(c["bubble"]):
            errors.append(f"{tid}: colors.bubble not #RRGGBB")
        for k in TERM_KEYS:
            if not HEX.match(str(term.get(k, ""))):
                errors.append(f"{tid}: terminal.{k} missing or not #RRGGBB")
        extra = set(term) - set(TERM_KEYS)
        if extra:
            errors.append(f"{tid}: unknown terminal keys {sorted(extra)}")
    if errors:
        sys.exit("themes.json invalid:\n  " + "\n  ".join(errors))
    return themes


def lum(h):
    def ch(v):
        v /= 255
        return v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    r, g, b = (int(h[i:i + 2], 16) for i in (1, 3, 5))
    return 0.2126 * ch(r) + 0.7152 * ch(g) + 0.0722 * ch(b)


def contrast(a, b):
    x, y = sorted((lum(a), lum(b)), reverse=True)
    return (x + 0.05) / (y + 0.05)


def contrast_errors(themes):
    out = []
    for t in themes:
        roles = {**t["colors"], **t["terminal"]}
        for k, v in roles.items():
            if k in SKIP_CONTRAST:
                continue
            need = 4.5 if k in BODY_TEXT else 3.0
            got = contrast(v, t["colors"]["bg"])
            if got < need:
                out.append(f"{t['id']}: {k} {v} on bg {t['colors']['bg']} is {got:.2f}:1 (need {need})")
    return out


def web_block(themes):
    obj = {}
    for t in themes:
        e = {"title": t["title"]}
        if t["scheme"] == "light":
            e["scheme"] = "light"
        if t.get("ui", "classic") != "classic":
            e["ui"] = t["ui"]
        for k in WEB_KEYS:
            if k in t["colors"]:
                e[k] = t["colors"][k]
        obj[t["id"]] = e
    return WEB_BEGIN + "const THEMES = " + json.dumps(obj, indent=2, ensure_ascii=False) + ";\n" + WEB_END


def render_web(themes):
    text = WEB.read_text(encoding="utf-8")
    block = web_block(themes)
    if WEB_BEGIN in text:
        pat = re.compile(re.escape(WEB_BEGIN) + r".*?" + re.escape(WEB_END), re.S)
        return pat.sub(lambda _: block, text, count=1)
    # First run: replace the hand-written block.
    pat = re.compile(r"const THEMES = \{\n.*?\n\};\n", re.S)
    if not pat.search(text):
        sys.exit("app.js: no THEMES block found")
    return pat.sub(lambda _: block, text, count=1)


def cpp_hex(h):
    return "0x" + h[1:].upper() + "u"


def render_tui(themes):
    lines = [
        "// Generated from themes/themes.json by scripts/gen_themes.py. Do not edit by hand.",
        "// The build runs `scripts/gen_themes.py --check` and fails if this file is stale.",
        "#pragma once",
        "",
        "// Included by qcode/ui/themes.h after ThemePalette is defined.",
        "namespace qcode {",
        "",
        "inline constexpr ThemePalette kThemePalettes[] = {",
        "    // id, title, light, accent, accent2, success, error, muted, panel_bg, warning, bg, md_text,",
        "    // " + ", ".join(TERM_KEYS[:8]) + ",",
        "    // " + ", ".join(TERM_KEYS[8:15]) + ",",
        "    // " + ", ".join(TERM_KEYS[15:]),
    ]
    for t in themes:
        c, term = t["colors"], t["terminal"]
        base = [c["accent"], c["accent2"], c["success"], c["danger"], c["muted"], c["surface"],
                c["warning"], c["bg"], c["text"]]
        vals = ", ".join(cpp_hex(v) for v in base + [term[k] for k in TERM_KEYS])
        light = "true" if t["scheme"] == "light" else "false"
        lines.append(f'    {{"{t["id"]}", "{t["title"]}", {light}, {vals}}},')
    lines += ["};", "", "}  // namespace qcode", ""]
    return "\n".join(lines)


def main():
    check = "--check" in sys.argv[1:]
    themes = load()
    errs = contrast_errors(themes)
    if errs:
        sys.exit("themes.json: colours too low-contrast:\n  " + "\n  ".join(errs))
    outputs = {WEB: render_web(themes), TUI: render_tui(themes)}
    stale = [p for p, body in outputs.items()
             if not p.exists() or p.read_text(encoding="utf-8") != body]
    if check:
        if stale:
            rel = ", ".join(str(p.relative_to(ROOT)) for p in stale)
            sys.exit(f"Themes out of sync with themes/themes.json: {rel}\n"
                     f"Run: python3 scripts/gen_themes.py")
        print(f"themes in sync ({len(themes)}: {', '.join(t['id'] for t in themes)})")
        return
    for p in stale:
        p.write_text(outputs[p], encoding="utf-8")
        print("wrote", p.relative_to(ROOT))
    if not stale:
        print("up to date")


if __name__ == "__main__":
    main()
