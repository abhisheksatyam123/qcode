# Mascot (Spiddy 3D chibi)

How the WebUI mascot is drawn, driven, and how its vision assets are fetched. The 3D
chibi is the only mascot. Code: `apps/webui/src/hero3d.js` (renderer, models, moves,
dialogue), `hero.js` (act list and tool/sentiment-to-pose helpers), `roam.js` (move
pools and roam planning), `emotions.js` (chat emotion classifier), and
`vendor-three.min.js` (three.js).

## 1. 3D renderer

The same five hero themes can draw the mascot with the ported 3D chibi renderer
instead of the CSS character. It uses the original demo's five models, nine
expressions, and signature moves. The WebUI pins it at quarter of the demo size
(camera z 64) in the right gutter beside the message column, just above the
composer (`HERO3D_ANCHOR` in `app.js` reads the `#input-area` top edge and the
`#messages` right edge, so it stays outside the text while messages scroll).

```js
import { attachHero3D, hero3dForTheme, expressionForEmotion } from './hero3d.js';

const hero = attachHero3D(document.getElementById('slot'), {
  hero: hero3dForTheme('spiddy-night'), // batman
  expression: expressionForEmotion('worried'), // sad
  animation: 'batglide',
  caption: 'Monitoring the build',
  reducedMotion: false,
});
hero.moveTo({ left: 120, top: 240, width: 160, height: 150 });
hero.update({ animation: 'batarang', expression: 'happy' });
hero.destroy();
```

The controller exposes `update(patch)`, `state`, `destroy()`, plus `setHero`,
`setExpression`, `setAnimation`, `setCaption`, `moveTo`, and `setReducedMotion`. The
three.js canvas fills its container; `moveTo` sets the anchor as a top-left box in
container pixels. The WebUI calls it with the fixed top-right anchor so the model does
not wander over the conversation. The canvas is transparent and `pointer-events: none`,
and the only DOM text is the caption bubble.

Theme mapping:

| Theme | Hero |
| --- | --- |
| `spiddy` | `spidey` |
| `spiddy-night` | `batman` |
| `spiddy-steel` | `ironman` |
| `spiddy-jade` | `hulk` |
| `spiddy-brick` | `legobatman` |

There is no mascot option in Settings and no CSS renderer. If WebGL or three.js is
unavailable, the WebUI logs one `console.warn` and shows no mascot. On load it removes
the legacy `localStorage['qcode-mascot-style']` key.

The renderer, the generated textures, and the original move choreography live in
`src/hero3d.js`; the vendored library is `src/vendor-three.min.js`.

### 1.1 3D behaviour in the chat

Each hero now has **24 moves**: the original twelve signature moves plus twelve
shared-but-hero-flavoured acts (`think`, `search`, `wave`, `spin`, `jump`,
`stretch`, `shrug`, `point`, `facepalm`, `taunt`, `bow`, `celebrate`). The labels
differ per hero (`🤔 Hulk Think`, `🔍 Detective Scan`, `🎉 Everything Is Awesome`).
`think` and `search` ship their own props: floating thought bubbles above the head,
and a coloured scanner lens plus a ground scan ping. Each hero poses differently
(Hulk scratches his head and sniffs; Batman crosses his arms and holds a detective
lens; Iron Man taps the arc reactor and scans with his palm; Spidey taps his temple
and crouches behind a web lens; LEGO Batman strokes his chin and scans near the
cowl). Accent colours live in `HERO3D_ACCENTS`.

`app.js` drives the renderer by chat mode (`hero3dAnimationFor` in `hero3d.js`):

| Chat mode | Animation |
| --- | --- |
| generating, no running tool | `think` (always) |
| running file/web tool (`grep`, `glob`, `ls`, `read`, `search`, `find`, `rg`, `websearch`, `webfetch`, ...) | `search` (always) |
| running other tool (`bash`, `edit`, ...) | hero's `tools` pool |
| last turn succeeded | hero's `success` pool (celebrate/cheer/hero/bow) |
| last turn failed | hero's `error` pool (facepalm/shrug/brood/rage) |
| idle | the hero's full 24-move list, one act per roam tick |

Pools are per hero in `HERO3D_MODE_POOLS`; `hero3dPoolFor(mode, themeOrHero)` exposes
them and every entry is asserted to be a real move by `test/hero3d.test.js`.
The 3D mascot is pinned, so only the act and caption change — it does not move
around the chat pane.

### 1.2 Expressions and dialogue

Every roam tick advances an index, so the face is not stuck on one expression.
`hero3dExpressionFor({ mode, index })` cycles **all nine expressions**
(`neutral happy sad spideysense love angry zipped angel devil`) while idle; busy
modes rotate appropriate subsets (think/search stay focused, success uses
happy/love/angel, errors use sad/angry/zipped). The header **Anim** button also
advances the expression.

Dialogue is per hero in `HERO3D_VOICE`, with seven pools each (`greeting`,
`idle`, `think`, `tools`, `search`, `success`, `error`). `hero3dLineFor(theme,
mode, seed)` only ever returns a line from the current hero's own pool, so Batman
says Gotham lines, Iron Man says JARVIS/Stark lines, Hulk speaks in HULK caps, and
the LEGO hero talks about bricks — one hero never borrows another hero's dialogue.

## 2. Roaming moves

Roaming Spiddy (`roam.js`) picks moves from pools: idle uses the theme's own list
(`THEME_POOLS`: Spider-Man, Batman, Iron Man, Hulk and Brick Batman each have their own
set); busy modes use `ROAM_POOLS` (think: sit, nap, brood; tools: thwip, run, peek;
success: cheer, salute, hero; error: sit, peek). `planRoam` takes `reduced` as an input.

The moves are original choreography on the original Spiddy models, not a port of any
third-party character or artwork.

## 3. Vision assets (Mirage in the browser)

Mirage's in-browser path needs three files in one directory: `cactus.js`,
`cactus.wasm`, and `mirage.cact`. They are about 21 MB and are **not committed**.

```sh
scripts/fetch_mirage_wasm.sh                 # -> <repo>/build/mirage-wasm
scripts/fetch_mirage_wasm.sh --check DIR     # verify only
```

The script pins each file by size and sha256 and discards any download that does not
match. Pins:

| File | Bytes | sha256 | Source |
| --- | --- | --- | --- |
| `cactus.js` | 62247 | `707341e44776ab0eb8dfc8f6a579ed5ac41e2ffc6419a18012f61619a6dfc70c` | `Cactus-Compute/cactus@4e822c90` `releases/4.1.0/wasm/` |
| `cactus.wasm` | 1241811 | `6fb6cb41145cd51fd8af97644cd684fbdd434d4d3ce261881df58cbaef5b67f7` | same |
| `mirage.cact` | 21611043 | `4249a0f7515272ff76b9414bec17d7e7daf84b15b66c7fb4f17fce1e66f9f237` | `Cactus-Compute/mirage@76c1e9e5` |

Serving: the directory must be reachable from the page. The qcode server mounts the
WebUI directory as-is, so copying the bundle to `<webui_dir>/mirage-wasm/` serves it
without a server change. Then point the client at it:

```js
qcodeSpiddy.setMirageWasmBase('/mirage-wasm')   // localStorage['qcode-mirage-wasm-base']
```

`describeImage()` (in `mirage.js`) tries the HTTP bridge first, then WASM, then
returns `null`. Measured in headless Chromium: first call 28–30 s (weights load plus a
512 px describe), then about 17 s per describe. Single-threaded.

## 4. Not in scope here

- Serving the bundle from the qcode server by default. Needs a decision on where
  the 21 MB lives in deployments.
