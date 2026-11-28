// T40: a pinned session row shows exactly one star in every state.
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

test('trailing pin star only for pinned, non-subagent rows that are running or loading', () => {
  assert.match(appJs, /\$\{isPinned && !isSub && \(isRunning \|\| isLoading\) \?/);
  const re = /\$\{isPinned && !isSub && \(isRunning \|\| isLoading\) \? `<span class="session-icon pin trailing">/;
  assert.match(appJs, re);
  // The old `isActive`-based duplicate condition is gone.
  assert.doesNotMatch(appJs, /isPinned && \(isActive \|\| session\.generating\)/);
  assert.doesNotMatch(appJs, /isPinned && \(isActive \|\| isRunning\)/);
});

test('passive pin star keeps no inline layout style', () => {
  assert.doesNotMatch(appJs, /style="margin-left: auto; margin-right: 2px;"/);
  assert.doesNotMatch(appJs, /<span class="session-icon pin"[^>]*style=/);
  assert.ok(ruleBodies(styleCss, '.session-icon.pin.trailing')
    .some(b => /margin-left:\s*auto/.test(b) && /margin-right:\s*2px/.test(b)),
    'trailing class carries margin-left:auto; margin-right:2px');
});

test('hover / focus-within hides the passive pin star without moving the title', () => {
  for (const sel of ['.session-item-wrapper:hover .session-icon.pin',
                     '.session-item-wrapper:focus-within .session-icon.pin']) {
    const bodies = ruleBodies(styleCss, sel);
    assert.ok(bodies.length > 0, `${sel} rule should exist`);
    assert.ok(bodies.some(b => /visibility:\s*hidden/.test(b)), `${sel} should set visibility:hidden`);
    assert.ok(!bodies.some(b => /display:\s*none/.test(b)), `${sel} must keep layout (no display:none)`);
  }
});

test('always-visible-action layouts remove the passive pin star', () => {
  const narrow = mediaBlock('(max-width: 1024px)');
  assert.ok(ruleBodies(narrow, '.session-icon.pin').some(b => /display:\s*none/.test(b)),
    'narrow-screen block must remove .session-icon.pin (no leftover indent)');
  assert.match(narrow, /\.session-item-actions\s*\{\s*opacity:\s*1;?\s*\}/);

  const touch = mediaBlock('(hover: none)');
  assert.ok(ruleBodies(touch, '.session-icon.pin').some(b => /display:\s*none/.test(b)),
    'hover:none block must remove .session-icon.pin (no leftover indent)');
  assert.match(touch, /\.msg-actions,\s*\.session-item-actions\s*\{\s*opacity:\s*1;?\s*\}/);
});

test('unpinned rows still expose only the hollow pin action button', () => {
  assert.match(appJs, /class="session-action-btn pin-session-btn\$\{isPinned \? ' on' : ''\}"/);
  for (const query of ['(max-width: 1024px)', '(hover: none)']) {
    const block = mediaBlock(query);
    assert.match(block, /\.session-action-btn\.pin-session-btn:not\(\.on\)\s*\{\s*display:\s*none;?\s*\}/,
      `${query} block must hide the unpinned pin button`);
  }
});
