// T46.2: per-model thinking levels come from /providers instead of a fixed list.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { thinkingLevelsFor, clampThinkingLevel, thinkingLevelLabel } from '../src/utils.js';

const srcDir = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'src');
const html = fs.readFileSync(path.join(srcDir, 'index.html'), 'utf8');
const appJs = fs.readFileSync(path.join(srcDir, 'app.js'), 'utf8');
const styleCss = fs.readFileSync(path.join(srcDir, 'style.css'), 'utf8')
  .replace(/\/\*[\s\S]*?\*\//g, '');

const anthropic = {
  id: 'claude-opus-5-5', reasoning: true,
  reasoning_efforts: ['low', 'medium', 'high', 'xhigh', 'max', 'ultra'],
  reasoning_default: 'medium', thinking_allow_off: false
};
const deepseek = {
  id: 'deepseek-v4.1-flash', reasoning: true,
  reasoning_efforts: ['low', 'high', 'max'], reasoning_default: 'high'
};
const crouton = {
  id: 'crouton-alpha-free', reasoning: true,
  reasoning_efforts: ['minimal', 'low', 'medium', 'high', 'xhigh', 'max'],
  reasoning_default: 'medium'
};
const plain = { id: 'gemini-4-hydrogen', reasoning: false };

test('anthropic model has Low..Ultra and no Off (API rejects thinking off)', () => {
  const levels = thinkingLevelsFor(anthropic);
  assert.deepEqual(levels.map(l => l.id), ['low', 'medium', 'high', 'xhigh', 'max', 'ultra']);
  assert.ok(!levels.some(l => l.id === 'off'));
  assert.equal(levels.find(l => l.id === 'xhigh').label, 'X-High');
  assert.equal(levels.find(l => l.id === 'high').description, 'Deep reasoning');
});

test('deepseek gets off/low/high/max with off allowed by default', () => {
  assert.deepEqual(thinkingLevelsFor(deepseek).map(l => l.id), ['off', 'low', 'high', 'max']);
  assert.equal(thinkingLevelsFor(deepseek)[0].label, 'Off');
});

test('crouton includes minimal and every server level', () => {
  assert.deepEqual(thinkingLevelsFor(crouton).map(l => l.id),
    ['off', 'minimal', 'low', 'medium', 'high', 'xhigh', 'max']);
  assert.equal(thinkingLevelsFor(crouton).find(l => l.id === 'minimal').description,
    'Barely any reasoning');
});

test('non-reasoning models expose no levels and clamp to off', () => {
  assert.deepEqual(thinkingLevelsFor(plain), []);
  assert.equal(clampThinkingLevel('high', plain), 'off');
});

test('variants metadata wins and custom labels/descriptions survive', () => {
  const m = {
    reasoning: true, variants: [
      { id: 'low', label: 'Quick', description: 'Fast pass' },
      { id: 'high', label: 'Deep' }
    ]
  };
  const levels = thinkingLevelsFor(m);
  assert.deepEqual(levels.map(l => l.id), ['off', 'low', 'high']);
  assert.equal(levels[1].label, 'Quick');
  assert.equal(levels[2].label, 'Deep');
  assert.equal(levels[2].description, 'Deep reasoning');
});

test('clamp keeps a supported level', () => {
  assert.equal(clampThinkingLevel('high', deepseek), 'high');
  assert.equal(clampThinkingLevel('off', deepseek), 'off');
});

test('clamp falls back to the model default, then medium, then middle', () => {
  // Antrhopic rejects off: the default (medium) replaces it.
  assert.equal(clampThinkingLevel('off', anthropic), 'medium');
  assert.equal(clampThinkingLevel('ultra-nope', anthropic), 'medium');
  // No model default → medium when present.
  assert.equal(clampThinkingLevel('bogus', { ...crouton, reasoning_default: '' }), 'medium');
  // No default and no medium → the middle supported level.
  assert.equal(clampThinkingLevel('bogus', {
    reasoning: true, reasoning_efforts: ['low', 'high', 'max'], thinking_allow_off: false
  }), 'high');
});

test('thinkingLevelLabel turns ids into readable labels', () => {
  assert.equal(thinkingLevelLabel('xhigh'), 'X-High');
  assert.equal(thinkingLevelLabel('medium'), 'Medium');
});

test('settings select is rebuilt from the active model', () => {
  assert.match(html, /id="reasoning-select"/);
  assert.ok(!/<option value="(off|low|medium|high)"[^>]*>(Off|Low|Medium|High)<\/option>/.test(html),
    'reasoning-select must not hardcode the old levels');
  assert.match(appJs, /function updateReasoningSelect\(\)/);
  assert.match(appJs, /thinkingLevelsFor\(model\)/);
  assert.match(appJs, /'<option value="off">Not supported<\/option>'/);
  // Hooked on model apply, session sync, and the initial providers load.
  assert.match(appJs, /updateComposerModelLabel\(\);\n  updateReasoningSelect\(\);/);
  assert.match(appJs, /function syncActiveSessionModel\(\) \{[\s\S]*?updateReasoningSelect\(\);/);
  assert.match(appJs, /onProviderChange\(0\);\n    updateReasoningSelect\(\);/);
});

test('/variant picker and validation use the model levels', () => {
  assert.match(appJs, /const levels = thinkingLevelsFor\(model\);/);
  assert.match(appJs, /sublabel: l\.description/);
  assert.match(appJs, /Invalid variant ".*"\. Use ' \+ ids\.join\(' \| '\)/);
  assert.match(appJs, /if \(!levels\.length\) \{\n    addSystemMessage\('Thinking levels are not supported by this model\.'\)/);
});

test('composer thinking chip is a sibling of the model chip and stays on mobile', () => {
  assert.match(html, /<button id="composer-model"[^>]*><\/button>\s*<button id="composer-thinking"/);
  assert.match(html, /id="composer-thinking" class="composer-model composer-thinking hidden"/);
  assert.match(appJs, /function updateComposerThinkingLabel\(\)/);
  assert.match(appJs, /composerThinkingBtn\.addEventListener\('click', \(\) => handleVariantCommand\(''\)\)/);
  assert.match(styleCss, /\.composer-thinking \{[^}]*max-width/);
  const hideAt = styleCss.indexOf('.input-info { display: none; }');
  assert.ok(hideAt >= 0, 'narrow layout hides the keyboard hints');
  const narrow = styleCss.slice(styleCss.lastIndexOf('@media', hideAt));
  assert.ok(!/\.composer-thinking[^{]*\{[^}]*display:\s*none/.test(narrow),
    'the thinking chip must remain visible on mobile');
});

test('the Reasoning-is-Off hint uses the active model labels', () => {
  assert.ok(!appJs.includes('Reasoning is Off — set Low/Med/High'));
  assert.match(appJs, /Reasoning is Off — set ' \+ onLevels\.map\(l => l\.label\)\.join\('\/'\)/);
});
