// T40/T45: a pinned session row shows exactly one star (the pin button) in every state.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const srcDir = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'src');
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

test('rows render no passive or trailing pin star: the pin button is the only star', () => {
  assert.doesNotMatch(appJs, /session-icon pin/);
  assert.doesNotMatch(styleCss, /\.session-icon\.pin/);
  // pinIcon is used exactly once in the row markup: the pin action button.
  const row = appJs.slice(appJs.indexOf('sessionTabsContainer.innerHTML = list.map'));
  const rowEnd = row.indexOf(".join('')");
  assert.equal((row.slice(0, rowEnd).match(/\$\{pinIcon\(/g) || []).length, 1);
});

test('pinned rows keep their pin button visible at rest; edit/delete only on hover', () => {
  assert.ok(ruleBodies(styleCss, '.session-item-wrapper.pinned .session-item-actions')
    .some(b => /opacity:\s*1/.test(b)), 'pinned actions must be visible at rest');
  const desk = mediaBlock('(hover: hover) and (min-width: 1025px)');
  assert.match(desk, /\.session-item-wrapper\.pinned:not\(:hover\):not\(:focus-within\) \.session-action-btn:not\(\.pin-session-btn\)\s*\{\s*visibility:\s*hidden;?\s*\}/);
});

test('always-visible-action layouts keep actions visible', () => {
  assert.match(mediaBlock('(max-width: 1024px)'), /\.session-item-actions\s*\{\s*opacity:\s*1;?\s*\}/);
  assert.match(mediaBlock('(hover: none)'), /\.msg-actions,\s*\.session-item-actions\s*\{\s*opacity:\s*1;?\s*\}/);
});

test('unpinned rows still expose only the hollow pin action button', () => {
  assert.match(appJs, /class="session-action-btn pin-session-btn\$\{isPinned \? ' on' : ''\}"/);
  for (const query of ['(max-width: 1024px)', '(hover: none)']) {
    const block = mediaBlock(query);
    assert.match(block, /\.session-action-btn\.pin-session-btn:not\(\.on\)\s*\{\s*display:\s*none;?\s*\}/,
      `${query} block must hide the unpinned pin button`);
  }
});
