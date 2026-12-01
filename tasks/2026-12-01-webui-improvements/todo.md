# WebUI improvement candidates (markdown rendering etc.)

- Status: open
- Created: 2026-12-01
- Goal: "would you suggest any other scope of improvement for Ui like markdown rendering" (suggestions only; awaiting user pick)

## Tasks
- [x] T1 [lead] survey WebUI rendering/perf, verify issues
- [ ] T2 [user] pick items to implement

## Systems
- Markdown: apps/webui/src/app.js renderMarkdown (~6890): marked (old API, vendored) + custom renderer (getMarkedRenderer ~6725), KaTeX/hljs lazy-loaded (~4159), mermaid lazy, PlantUML via https://www.plantuml.com (app.js:25). Streaming already incremental (renderMarkdownStreaming ~5881, stable-cut chunks). Copy buttons exist. Message window 40 + "show earlier" (~5698, 5786).
- Verified issues:
  1. No HTML sanitization: marked.parse('<img src=x onerror=alert(1)><script>') passes raw HTML into innerHTML. Server listens on 0.0.0.0:9080.
  2. Inline-math regex (app.js:6926) false positives: "costs $5 or $10" -> math "5 or ", "$HOME and $PATH" -> math; only ``` fences protected (~6900), so ~~~ fences mangled too.
  3. syncSessionMessages (app.js:3123) refetches FULL history after turn end/changes: this session 4,241 msgs = 12.5 MB raw / 6.3 MB gzip, 0.68 s server; initial load uses ?tail=100 (55 KB gz, 0.04 s).
  4. PlantUML diagrams send source to plantuml.com (privacy/offline).

## Result

## Log
- 2026-12-01 09:30 [lead] survey done; suggestions sent to user
