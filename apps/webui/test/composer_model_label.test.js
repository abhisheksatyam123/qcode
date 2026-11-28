// T42.1: the composer hint line also shows the model currently in use.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const srcDir = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'src');
const html = fs.readFileSync(path.join(srcDir, 'index.html'), 'utf8');
const appJs = fs.readFileSync(path.join(srcDir, 'app.js'), 'utf8');
const styleCss = fs.readFileSync(path.join(srcDir, 'style.css'), 'utf8').replace(/\/\*[\s\S]*?\*\//g, '');

// Split the stylesheet into top-level blocks so media-query rules can be checked in isolation.
function mediaBlock(query) {
  const start = styleCss.indexOf('@media ' + query);
  assert.ok(start >= 0, `missing @media ${query}`);
  let depth = 0;
  for (let i = styleCss.indexOf('{', start); i < styleCss.length; i++) {
    if (styleCss[i] === '{') depth++;
    else if (styleCss[i] === '}') {
      depth--;
      if (depth === 0) return styleCss.slice(start, i + 1);
    }
  }
  assert.fail(`unterminated @media ${query}`);
}

function ruleBodies(css, selector) {
  const bodies = [];
  const re = /([^{}]+)\{([^{}]*)\}/g;
  let m;
  while ((m = re.exec(css))) {
    if (m[1].split(',').map(s => s.trim()).includes(selector)) bodies.push(m[2]);
  }
  return bodies;
}

test('composer meta groups the model label with the existing hint line', () => {
  assert.match(html, /<div class="composer-meta">/);
  assert.match(html, /id="composer-model" class="composer-model hidden" type="button"/);
  assert.match(html, /<span class="input-info"><span><kbd>\/<\/kbd> commands<\/span>/);
  // The model label and the hint text are siblings inside the same meta group.
  const meta = html.slice(html.indexOf('<div class="composer-meta">'));
  const model = meta.indexOf('id="composer-model"');
  const hint = meta.indexOf('class="input-info"');
  assert.ok(model >= 0 && hint > model, 'model label sits before the hint line');
});

test('model label is truncated with an ellipsis and styled like the hint text', () => {
  const bodies = ruleBodies(styleCss, '.composer-model');
  assert.ok(bodies.length > 0, '.composer-model rule should exist');
  assert.ok(bodies.some(b => /text-overflow:\s*ellipsis/.test(b)), 'long model names must ellipsize');
  assert.ok(bodies.some(b => /overflow:\s*hidden/.test(b)), 'label clips its overflow');
  assert.ok(bodies.some(b => /white-space:\s*nowrap/.test(b)), 'label stays on one line');
  assert.ok(bodies.some(b => /color:\s*var\(--faint\)/.test(b)), 'label uses the muted hint color');
  assert.ok(bodies.some(b => /font-size:\s*var\(--text-xs\)/.test(b)), 'label matches the hint font size');
});

test('narrow screens hide only the hint text, never the model label', () => {
  const narrow = mediaBlock('(max-width: 768px)');
  assert.ok(ruleBodies(narrow, '.input-info').some(b => /display:\s*none/.test(b)),
    'narrow block still hides .input-info');
  assert.ok(!ruleBodies(narrow, '.composer-model').some(b => /display:\s*none/.test(b)),
    'narrow block must not hide .composer-model');
  assert.ok(ruleBodies(narrow, '.composer-model').some(b => /max-width:\s*[^;]+/.test(b)),
    'narrow block keeps the model label width bounded');
});

test('label text resolves to the model display name with an id fallback', () => {
  assert.match(appJs, /function updateComposerModelLabel\(\)/);
  const fn = appJs.slice(appJs.indexOf('function updateComposerModelLabel()'));
  const body = fn.slice(0, fn.indexOf('\n}\n') + 3);
  assert.match(body, /state\.providers.*find\(p => p\.id === state\.provider\)/);
  assert.match(body, /let name = state\.model \|\| ''/);
  assert.match(body, /const m = provider\.models\.find\(x => x\.id === state\.model\)/);
  assert.match(body, /if \(m && m\.name\) name = m\.name/);
  assert.match(body, /composerModelBtn\.textContent = name/);
  // Nothing selected -> the label stays out of the way.
  assert.match(body, /composerModelBtn\.classList\.add\('hidden'\)/);
});

test('label refreshes on model switch, session switch and initial load', () => {
  const apply = appJs.slice(appJs.indexOf('function applyProviderModel('));
  assert.match(apply.slice(0, 900), /updateComposerModelLabel\(\)/,
    'applyProviderModel (model switch + session restore) refreshes the label');
  assert.match(appJs, /restoreFsTreeState\(\);\n  updateSettingsModalModelInfo\(\);\n  updateComposerModelLabel\(\);/,
    'init refreshes the label once providers are loaded');
});

test('clicking the label opens the existing model picker', () => {
  assert.match(appJs, /composerModelBtn\.addEventListener\('click', \(\) => handleModelCommand\(''\)\)/);
});
