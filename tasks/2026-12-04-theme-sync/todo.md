# Themes: keep only QCode Pop, QCode Paper, OpenCode — one source for web + terminal
Facts:
- Was: web 3 themes (app.js THEMES); terminal 49 (themes.h: 16 hand-coded if-chains + 33 palette rows)
- Terminal theme not persisted; default "opencode" (libqcode/include/qcode/ui/chat_state.h:113). Web drops unknown saved themes.
- Terminal did not paint a background -> a light theme needed root bg + theme-aware text colours

- [x] themes/themes.json = single source (shared base colours; terminal-only markdown/syntax roles)
- [x] scripts/gen_themes.py: writes web THEMES block (between markers) + libqcode/include/qcode/ui/themes_generated.h;
      --check fails if out of sync; rejects text colours below 4.5:1 (body) / 3:1 (other) on the theme bg
- [x] CMake target qcode-themes-check gates `qcode` (skipped with a notice if Python 3 missing)
- [x] themes.h table-driven; 46 themes + legacy colour chains removed; unknown name -> opencode
- [x] Light themes in terminal: root bg/fg painted; hard-coded White/GrayLight/GrayDark/Default/#222 popup -> theme roles
      (dark themes keep previous colours)
- [x] /theme help text + docs/webui.md
- [x] Verify:
      build OK (no errors/warnings); web THEMES byte-identical except 2 marker lines
      drift tests: hand-edited app.js -> build fails; edited json w/o regen -> build fails; 1.05:1 colour -> rejected
      terminal (tmux + fake OpenAI endpoint, scripts/): picker lists exactly 3; all 3 switch and render markdown/code
      QCode Paper: 0 unpainted cells, only <3:1 text is the decorative md_hr rule
      OpenCode: identical fg/bg colour set to the old installed binary
- [x] Commit + push
- [x] Deploy (user approved): rebuilt at e118f3a; ~/.local/bin/qcode 068f972 -> e118f3a; webui app.js(+.gz) updated
      backup: ~/.local/share/qcode-backup-20261204-pre-themes/ (binary + webui)
      verified: installed binary picker lists 3 themes, all render; :9080 serves new app.js (gzip), web picker lists 3
      server on :9080 not restarted (its code is unchanged; it runs the old binary image until next restart)
Images (local only): artifacts/tui-*.png
