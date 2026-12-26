# Files tab: upload files / folders from browser into workspace

- [x] Server: POST `/session/:id/fs/upload?dir=...&name=...` raw streaming body (25 MiB cap), creates parent dirs, preserves folder relative paths, auto-renames collisions, workspace-confined.
- [x] WebUI: Upload Files / Upload Folder header buttons + context menu items + drag-and-drop files/folders onto tree/folder; sequential upload with progress toast; refresh view.
- [x] Build debug + test API/UI on throwaway server (binary/size/paths/collisions/traversal/folder tree/drop).
- [ ] Build release + deploy binary + sync webui (+ .gz); verify live.
- [x] API verified: text/binary/zero-byte/nested folder path uploads, collision rename `-2`, 413 over 25 MiB (no temp leftovers), traversal/absolute/bad segment 400, parent-is-file 400, dir escape 400, missing dir 404.
- [x] UI verified (headless Chrome): header Upload files multi-file, header Upload folder preserves folder tree, folder context menu upload into target, flat drag-drop onto folder entry, recursive folder drop (dropfolder/sub/b.txt).
