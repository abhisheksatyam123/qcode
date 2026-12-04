# WebUI: configurable chat width + settings modal restyle
- [x] Commit/push check: tree clean, main == origin/main (nothing to push)
- [x] Chat width slider + presets in Settings > Appearance (localStorage qcode-chat-width, drives --chat-max)
- [x] Settings modal restyle (section cards, contrast, inputs on page colour, pop-theme overrides)
- [x] Verify: bun build syntax check; headless Chromium against a throwaway qcode serve on :9192
      widths: default 864 / wide 1264 / full 1324 (= main pane), persisted across reload, no page errors
      contrast (section title / hint): qcode 6.39/7.96, qcode-light 5.85/7.22, opencode 11.32/5.06 (was hint ~5.5, sections flat 1.0)
- [x] Commit + push
Screenshots (local only, not committed): artifacts/*.png
