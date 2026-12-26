# WebUI Architecture & Features

Stack: `apps/webui/src/` — `app.js`, `utils.js` (pure exports), `index.html`, `style.css`.
Build: none. The CMake target `qcode-webui-assets` copies `apps/webui/src/` next to the `qcode` binary and pre-compresses it.

## Modules
- `utils.js` (pure, no DOM): fuzzyScore/Filter, shortPath, formatBytes/Ms,
  detectFsLanguage, parseToolValue, sessionIdFromTaskResult,
  extractChildSessionId, esc, capitalize, relTime, extractFrontmatter,
  stripFrontmatter, transformWikilinks, SLASH_COMMANDS, PALETTE_COMMANDS.
  `app.js` imports these utilities.
- `app.js` (stateful UI & networking): parseFrontmatter (`window.jsyaml`),
  renderMarkdown/getMarkedRenderer/renderFrontmatterBox/tagMarkdownLinks,
  streaming message rendering, modal management, layout transitions, and file explorer.

## Layout & Navigation

### 1. Collapsible Left Navigation Sidebar
- Collapsible on all screens (desktop & mobile) via `Ctrl+B` (or `Cmd+B`), `#menu-toggle-btn` in `#main-header`, or `.sidebar-close-btn` inside `#sidebar`.
- When collapsed, `#main-area` expands to 100% full width, dedicating maximum screen real estate to chat and editor.
- Anchored `#menu-toggle-btn` with `aria-expanded` and tooltip states ("Collapse sidebar" / "Expand sidebar").
- Collapsed state is persisted across reloads via `localStorage.getItem('qcode-sidebar-collapsed')`.

### 2. Collapsible File Tree in Files View
- File browser panel can be collapsed via `#fs-collapse-btn` or keyboard shortcut `Alt+F`.
- When the file tree is collapsed, the code editor and diff viewer expand to 100% full width.
- Collapsed state is persisted via `localStorage.getItem('qcode-fs-tree-collapsed')`.

### 3. Clean Header & Title Rendering
- HTML/SVG tags are sanitized using `stripTags()` to prevent escaped markup from leaking into titles.
- Workspace directory displays with an inline SVG folder icon and shortened path, with full path visible on hover tooltip.
- Browser `document.title` reflects `<Session Title> · QCode`.

### 4. New Session Modal & Title Reflection
- Modal provides dedicated inputs for session title (`#ns-title`) and workspace directory (`#ns-workspace`).
- Submitting via Enter or button sends `POST /sessions` with resolved title and workspace.
- The user-entered title is immediately reflected in the header, tab bar, sidebar session list, and document title without being overwritten by session UUIDs.

## Streaming & Generation
- `runGeneration` streams NDJSON `POST /session/:id/generate` via `getReader`.
- Transport abort automatically invokes `?resume=1` retry into the same `assistantMsg` without duplicating prompts.
- Inline stream errors surface gracefully via `.stream-error` banners.
- Server maintains 2.5s `backend.heartbeat` keepalives, per-turn abort flags, and graceful shutdown handling.

## Stats Tab
- Session-scoped usage from `GET /session/:id/stats`: cost (each call priced at its model's
  opencode.json `cost` when it ran; unpriced, legacy and estimated calls are noted), cache
  reads/writes and hit rate, latency (avg call, TTFT, output tok/s), context used vs
  `limit.context`, and a per-model table.
- Follows a running turn: every `backend.step.latency` stream event (one per model call,
  persisted before it is sent) schedules a quiet, debounced reload; the turn end reloads
  once more.

## Thinking & Reasoning Visibility
- Reasoning effort configurable via `/variant` or dropdown (`off`, `low`, `medium`, `high`).
- Thinking trace toggle (`#thinking-toggle-btn` / `F2`) allows instantly expanding or collapsing model reasoning blocks.
- Reasoning is visible by default when generated, styled inside collapsible `<details class="thought-block">`.

## Subagents & Delegated Tasks Tab
- Displays all delegated child sessions and live background tasks from `GET /tasks` and `GET /sessions?include_subagents=1`.
- Scoped to active parent session.
- Subagent sessions display a `🤖 child` badge.
- When viewing a subagent session, `#parent-back-btn` (`← parent`) enables one-click return to the orchestrator session.
- Permanently deleting an orchestrator session cascade-deletes all its child subagent sessions.

## UI Polish & Styling
- **Unified Tool Call Background**: All tool blocks (`.tool-block`, `.tool-header`, `.tool-body`, `.tool-output`, `.error`, and `.message.tool`) share `#0d131f` background for visual consistency.
- **Background Message Sync**: Automatically synchronizes session messages on window focus, online event, or visibility changes without interrupting active streaming turns.
- **Theme Engine**: Color theme switching via `/theme`. Three themes, shared with the terminal UI: QCode Pop (`qcode`), QCode Paper (`qcode-light`) and OpenCode (`opencode`). They are defined once in `themes/themes.json`; `scripts/gen_themes.py` generates the web `THEMES` table and `libqcode/include/qcode/ui/themes_generated.h`, and the build fails if either is out of date.
- **QCode Pop identity**: the `qcode` and `qcode-light` themes set `ui: 'pop'`, which turns on the comic styling under `html[data-ui="pop"]` (ink outlines, hard shadows, halftone canvas). The `opencode` classic palette is unaffected.

## Persistence & Local Storage
- `qcode-prefs`: Provider, model, reasoning, active tab, thinking toggle, theme.
- `qcode-sidebar-collapsed`: Navigation sidebar collapsed state.
- `qcode-fs-tree-collapsed`: File explorer tree collapsed state.
- `qcode-pinned`: Array of pinned/starred session IDs (`★/☆`).
- `qcode-draft-<sessionId>`: Per-session input draft autosave (cleared on send).

## Vendoring (Local-First)
All third-party frontend dependencies are vendored locally under `src/` to guarantee offline and headless operation:
- `vendor-hljs.min.js` (Syntax highlighting for 32+ languages, loaded on demand by `app.js`)
- `vendor-marked.min.js` (GFM Markdown parsing)
- `vendor-codemirror.min.js` (CodeMirror 6 for the live markdown editor in `md-editor.js`, loaded when a markdown file opens; rebuild with `bun install && bun run build` in `apps/webui/vendor-src/`)
- `vendor-jsyaml.min.js` (YAML frontmatter parsing)
