# Files tab upload/actions on mobile + desktop

- [x] Verify mobile layout: upload/new buttons visible in Files header; header buttons touch-sized (34px), entries 40px; context menu items 40px.
- [x] Touch long-press on file/folder/blank opens the context menu (replaces right-click on mobile); suppress trailing click; horizontal scroll/move cancels.
- [x] Test mobile viewport (390x844 touch): upload files/folder buttons, modal fit, long-press menu, no page errors.
- [x] Sync webui (+ .gz) to live ~/.local/bin/webui/ (webui-only change, no server restart needed) and verify live.
- [x] Mobile (390x844 touch, debug + live): upload button 34x34 visible; upload file via tap works; modal fits 351px; long-press file and blank area opens context menu, copy item 330x40, no accidental open/navigation; desktop behavior unchanged (pointer handlers gated to touch, CSS media query).
- [x] Folder picker button triggers chooser on mobile; Playwright mobile cannot assign a directory path (desktop folder upload test passed).
