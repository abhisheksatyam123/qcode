# Files tab: workspace search + copy/paste

- [x] Issue 1: filter/search box only filters current directory; make it search the whole workspace tree (server endpoint + debounced UI results with relative paths, click to open/navigate).
- [x] Issue 2: add copy/paste for files/folders in Files tab (server copy endpoint; context menu + Ctrl+C/Ctrl+V into current or right-clicked folder).
- [x] Build debug + verify with throwaway server (search, copy file into folder, collision naming, path safety).
- [x] Deploy: release binary via scripts/deploy_server.sh + sync webui files (+ .gz) to ~/.local/bin/webui/, verify live.
- [x] Live verified: `/fs/search?q=todo` returns workspace hits; `/fs/copy` copied file into folder; served WebUI has new search placeholder/JS.
- [x] Debug/UI verified: search results show relative paths, clicking dir clears query and opens folder; context-menu Copy → right-click folder Paste auto-renames collision; keyboard Ctrl+C/Ctrl+V; Escape closes menu; error cases (self-copy, escape, missing) return proper HTTP codes.
