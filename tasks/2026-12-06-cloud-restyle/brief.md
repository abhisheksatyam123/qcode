# Task: Restyle the WebUI "activity cloud" to match the app's theme/art style

Repo: /home/abhi/projects/qcode. Only edit apps/webui/src/style.css (and apps/webui/src/app.js ONLY if the SVG markup must change).
Do NOT git commit/push, do NOT restart/kill any running qcode server, do NOT touch build/.

## Problem
The cloud that wraps a turn's reasoning + tool calls (CSS from style.css:3112 "Activity cloud"; JS renderActivityCloud near app.js:6103)
does not match the rest of the app:
- Hardcoded colours: --cloud-glow #a78bfa (reasoning), #22d3ee (tool), #fbbf24 (retry) at style.css:3116-3126. These ignore the active theme.
- Neon glow / drop-shadow look (filter: drop-shadow, glow box-shadows) clashes with the app's flat, token-driven style.
- No variant for the "QCode Pop" UI identity (html[data-ui="pop"], style.css:2963+): 2px ink outlines (--pop-line),
  hard offset shadows (--pop-shadow / --pop-shadow-sm), sticker-like tilted badges, halftone canvas.

## Requirements
1. Derive every cloud colour from theme tokens only: --accent, --accent-soft, --accent-line, --blue, --warning, --warning-soft,
   --danger, --success, --surface, --surface-raised, --border, --border-strong, --muted, --text. No new hex literals.
   Suggested mapping: reasoning=--accent, tool=--blue, retry=--warning, done/answer=--accent (muted when done).
2. Classic UI: calm, flat look consistent with other components (pills/badges/tool blocks in style.css). Subtle motion only
   (gentle float/breathe); drop the heavy neon drop-shadow glow. Use --radius-*, --ease, --fast/--med tokens.
3. Pop UI: add html[data-ui="pop"] .activity-cloud ... rules: 2px var(--pop-line) outline on the cloud shape and pill,
   var(--pop-shadow-sm) hard shadow, solid fill (no glow), slight sticker tilt like .brand-mark/.role-avatar, bold weight.
4. Must look right in both dark and light themes (check every theme in THEMES in app.js) and keep text contrast >= 4.5:1.
5. Respect prefers-reduced-motion (disable float/breathe/shake/pulse).
6. Keep all existing states/behaviour: state-thinking/tool/retry/answer, done pill, hover tooltip, drawer, inline view untouched.

## Verify
Harness + scripts already exist in tasks/2026-12-04-activity-cloud/scripts (harness.ts, cloud-test.ts, cloud-contrast.ts, cloud-edge.ts).
Read them, run them with bun, and save new screenshots for each state in classic dark, classic light and pop
into tasks/2026-12-06-cloud-restyle/artifacts/. Report: files changed, per-state colour mapping, test/contrast results, screenshot paths.
