# Live markdown editor with Ctrl+E (Obsidian style)

- [x] CodeMirror 6 live editor (`apps/webui/src/md-editor.js`), same typography as the preview, markup shown only at the cursor
- [x] Ctrl+E (Mac: Cmd+E) and the Edit/Preview button switch views at the same scroll position
- [x] Save, undo, unsaved state, plain-editor fallback, phone layout: `scripts/run.sh`, results in `artifacts/e2e.txt`
- Known limits: tables, images and `[[wikilinks]]` stay as source while editing; code blocks have no syntax colours while editing
