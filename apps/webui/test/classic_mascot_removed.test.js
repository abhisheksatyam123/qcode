import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

// T35.1: the CSS "Classic" mascot is gone. The 3D chibi is the only mascot renderer.
const here = path.dirname(fileURLToPath(import.meta.url));
const src = path.join(here, '../src');
const read = f => fs.readFileSync(path.join(src, f), 'utf8');

test('index.html has no mascot style option and no Classic CSS choice', () => {
  const html = read('index.html');
  assert.doesNotMatch(html, /mascot-style-select/);
  assert.doesNotMatch(html, /Classic CSS/);
  assert.match(html, /id="mascot-state-btn"/, 'header play/pause/remove control stays');
});

test('app.js has no classic mascot renderer or style setting', () => {
  const app = read('app.js');
  assert.doesNotMatch(app, /attachMascot/);
  assert.doesNotMatch(app, /from '\.\/mascot\.js'/);
  assert.doesNotMatch(app, /mascotStyle|MASCOT_STYLE_KEY|mascot-style-select|mascotStyleSelect/);
  assert.doesNotMatch(app, /roamCtlKind/);
  assert.doesNotMatch(app, /heroMarkup|hero-live|hero-intro|refineHeroStage/);
  // No line that talks about the mascot may mention a 'classic' style.
  for (const line of app.split('\n')) {
    if (/mascot|roam|spiddy/i.test(line)) assert.doesNotMatch(line, /'classic'/, line.trim().slice(0, 120));
  }
  // A stale stored choice is removed once on load.
  assert.match(app, /localStorage\.removeItem\('qcode-mascot-style'\)/);
});

test('without WebGL the mascot is off: one warning, no CSS fallback', () => {
  const app = read('app.js');
  const fn = app.slice(app.indexOf('function attachRoamCtl()'), app.indexOf('function roamSync()'));
  assert.match(fn, /hero3dDisabled = true;/);
  assert.match(fn, /console\.warn\(/);
  assert.match(fn, /return null;/);
  assert.doesNotMatch(fn, /attachMascot|mascot-roam/);
});

test('mascot.js is deleted and hero.js keeps only the shared helpers', () => {
  assert.equal(fs.existsSync(path.join(src, 'mascot.js')), false);
  assert.equal(fs.existsSync(path.join(src, 'mascot.js.gz')), false);
  const hero = read('hero.js');
  assert.doesNotMatch(hero, /heroMarkup|HERO_CAPTIONS|HERO_EMOTIONS/);
  assert.doesNotMatch(hero, /heroPoseForTool|heroEmotionForToolEvents|POSE_EMOTION/, 'the 2D pose helpers are gone');
  assert.match(hero, /export const HERO_ACTS/);
});

test('the 2D sentiment pipeline and its vendored leftovers are deleted', () => {
  const gone = ['emotions.js', 'sentiment-llm.js', 'vendor', 'fonts/KaTeX_Main-Regular.ttf', 'fonts/KaTeX_Main-Regular.woff'];
  for (const f of gone) assert.equal(fs.existsSync(path.join(src, f)), false, f + ' must be deleted');
  assert.equal(fs.existsSync(path.join(src, 'fonts', 'KaTeX_Main-Regular.woff2')), true, 'KaTeX woff2 is still served');
  const app = read('app.js');
  assert.doesNotMatch(app, /sentiment-llm|setSentimentEndpoint/);
});

test('style.css has no classic CSS mascot rules left', () => {
  const css = read('style.css');
  assert.doesNotMatch(css, /\.hero-(stage|spidey|caption|live|intro|act-|emo-|thread|body)/);
  assert.doesNotMatch(css, /\.mascot-roam/);
  assert.doesNotMatch(css, /@keyframes hero-/);
  // Kept: 3D canvas/caption, roam layer, header mascot button, Stats hero.
  assert.match(css, /\.hero3d-canvas/);
  assert.match(css, /\.hero3d-caption/);
  assert.match(css, /\.spiddy-roam-layer/);
  assert.match(css, /\.mascot-state-btn/);
  assert.match(css, /\.stats-session-hero/);
});
