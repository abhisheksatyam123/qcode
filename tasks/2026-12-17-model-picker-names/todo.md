# Model picker: model names hidden on phones
- [x] Root cause: `.item-label{flex:1}` (basis 0) only gets leftover space after `.item-id` + non-shrinking badges → 0px on phones
- [x] Fix markup (`.item-meta` wrapper) + CSS (label priority; narrow container → name line 1, id+badges line 2)
- [x] Verify in headless Chromium (phone 412px + desktop 1280px), before vs after
- [x] Deploy app.js/style.css (+.gz) to ~/.local/bin/webui
## Round 2 (duplicate id line, big badges)
- [x] Model id no longer drawn (still searchable via hint + tooltip); capabilities shown as 13px tinted icons + compact ctx text on the name line
- [x] Verified on real WebUI (isolated :19082) in Chromium + Firefox at 360/412/1280px; /agent and /theme pickers unaffected
- [x] Deployed app.js/style.css/utils.js (+.gz)
