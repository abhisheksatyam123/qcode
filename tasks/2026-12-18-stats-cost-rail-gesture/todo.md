# Stats cost table layout + rail tap-to-open

- [x] Reproduce stats cost table overflow at phone width (412px) with real session data
- [x] Fix cost/model table layout: phone shows each model as a block (name full width, figures as label/value)
- [x] Remove tap-to-open on rail edge strip (click handler); mouse peek limited to pointerType mouse
- [x] Keep left→right swipe from edge and right→left swipe on rail as the only gestures
- [x] Verify with Playwright at 412px and 1280px; swipe/tap via CDP and touch; no pageErrors
- [x] Sync webui to ~/.local/bin/webui (+ .gz)
- [x] Committed locally (not pushed)
- Artifacts: probe-stats-rail.mjs (before), verify-stats-rail.mjs, verify-rail-swipe-left.mjs, verify-mouse-peek.mjs
