# Fix: tool expand/hide buttons dead in full-chat (rail hidden)

## Root cause (verified in headless Chrome against live :9080)
- Hiding rail (`html.rail-hidden`) shifts #messages to viewport left edge (full-width chat / phone).
- #rail-edge was fixed 84px wide, full-height, z-index 60, display:flex when rail-hidden, grip hidden.
- Left-aligned controls (.cloud-pill x~18-28px, .tool-header far-left) fell under it; elementFromPoint => DIV#rail-edge; taps never reached buttons.
- With rail visible, chat starts at x>=60+ and pill clears the (display:none) edge strip -> worked.
- Mouse/fine-pointer unaffected (strip shrinks to 8px via media query) — touch-only bug. Desktop centered 800px chat also unaffected (pill x~242).

## Fix
- [x] CSS (`apps/webui/src/style.css`): #rail-edge 84px -> 20px true edge strip (grip margin 40px -> 6px). Hover:fine 8px unchanged. Cascade: last rule wins; earlier 28/48px rules remain but overridden.
- [x] JS (`apps/webui/src/app.js` setupRailSwipe): tap-forwarding on #rail-edge — click within 20px while rail-hidden re-dispatches to element underneath (pointerEvents toggle + elementFromPoint), guarded against just-unhidden rail. Swipe-right logic unchanged.

## Verification (headless Chrome, Playwright)
- Before: touch 800/480 pill+header hits DIV#rail-edge, 0 clicks; expand-center (x>84) worked. Touch 1280 centered worked.
- After (patched source via python http): touch 800 pill/header fire, swipe-right on edge unhides rail (hiddenAfterSwipe=false). Touch 480 pill/header fire (after dismissing harness boot-toast artifact). Mouse 1280 regressions: pill fires; edgeW=8px.
- After (live :9080, deployed files): touch 800 + 480 pill+header fire (1 each first tap). Expand-center tap in fixture hits opened drawer body (fixture overlap, pre-existing; expand-first isolated test: hit BUTTON, fires).
- bun build parse OK. Live health ok; utils.js still contains opencode-go.

## Deploy
- [x] Synced style.css/app.js (+regenerated .gz via gzip -9 equivalent) to ~/.local/bin/webui/ (server reads per-request; no restart needed). Old files backed up to /tmp/opencode/webui-backup-railfix/. NOTE: deploy_server.sh binary-only — webui sync must be done alongside binary deploys.
- Hard-refresh (Ctrl+Shift+R) required in browser to drop cached app.js/style.css.

## Follow-up: swipe-to-show regression (reported after first fix)
- Shrinking #rail-edge 84px->20px also shrank the swipe-to-show hit zone: CDP touch swipes starting x=25..80 failed (STILL HIDDEN), x<=20 OK.
- Fix: document-level show gesture in app.js by touch START x (SHOW_ZONE=84), direction-locked (dx>=24, |dx|>|dy|), vertical cancels, trailing click swallowed (capture, 700ms), pointer-peek suppressed in window. Strip stays 20px/inert for tapping (CSS pointer-events none default / auto when hidden for forwarding). Strip-level swipe() retained as backup.
- Verified live: swipes start5/25/40/60/80 => SHOWN; start100 => hidden (outside zone); vertical up from x=10/40 => stays hidden (event-logged, no claim); tap pill @x29 => pill fires + stays hidden; tap empty x40 => stays hidden. Deployed app.js/style.css(+gz) to ~/.local/bin/webui (backup /tmp/opencode/webui-backup-railswoosh/). Hard-refresh needed (cached app.js).
- Note: multi-gesture CDP sequences in one page show a headless-Chrome stale-point quirk (phantom touchmove at previous gesture end claims a false swipe). Fresh-page tests are clean: vertical stays hidden, swipes at 5/40/80 show rail. Real devices deliver coherent streams.
