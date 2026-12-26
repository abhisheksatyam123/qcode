# Files tab: create new file / folder from WebUI

- [x] Server: POST `/session/:id/fs/create` `{path, type: "file"|"dir"}` — creates empty file or folder (parents allowed), 409 if exists, workspace-confined.
- [x] WebUI: New File / New Folder buttons in explorer header + context menu entries; modal name prompt with inline errors; create then refresh listing/open new file.
- [x] Build debug + test API/UI on throwaway server (create file/folder, nested, conflict, escape, parent-is-file).
- [x] Build release + deploy binary + sync webui (+ .gz); verify live.
- [x] Debug/API verified: create file/folder (nested parents), 409 existing, 400 parent-is-file / escape / bad type / trailing slash / empty. UI verified in headless Chrome: header New File/New Folder, modal context path, Enter/Create, file opens in editor, folder context-menu New File here, blank menu, inline conflict/invalid-name errors, Escape closes.
- [x] Live deploy verified: deploy log RESULT ok, /health ok, live POST /fs/create created file+folder then cleaned up, served WebUI has New File/New Folder buttons, live headless Chrome opens modal with current folder path.
