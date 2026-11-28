// T43: touch layouts must not show an outline pin star on every session card,
// and the Edit Session modal must offer a "Pin to top" toggle.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const srcDir = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'src');
const appJs = fs.readFileSync(path.join(srcDir, 'app.js'), 'utf8');
const styleCss = fs.readFileSync(path.join(srcDir, 'style.css'), 'utf8').replace(/\/\*[\s\S]*?\*\//g, '');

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

test('touch layouts never show the hollow pin button at rest', () => {
  for (const query of ['(max-width: 1024px)', '(hover: none)']) {
    const block = mediaBlock(query);
    assert.match(block, /\.session-action-btn\.pin-session-btn:not\(\.on\)\s*\{\s*display:\s*none;?\s*\}/,
      `${query} must hide the unpinned pin button`);
  }
});

test('touch layouts remove the passive pin star instead of leaving an indent', () => {
  for (const query of ['(max-width: 1024px)', '(hover: none)']) {
    const block = mediaBlock(query);
    assert.match(block, /\.session-icon\.pin\s*\{\s*display:\s*none;?\s*\}/,
      `${query} must display:none the passive pin star`);
    assert.doesNotMatch(block, /\.session-icon\.pin\s*\{[^}]*visibility:\s*hidden/,
      `${query} must not merely hide the passive pin star`);
  }
});

test('desktop hover keeps the outline pin button and hides only the passive star', () => {
  assert.match(styleCss, /\.session-item-wrapper:hover \.session-item-actions,\s*\n\.session-item-wrapper:focus-within \.session-item-actions\s*\{\s*opacity:\s*1;\s*\}/);
  assert.match(styleCss, /\.session-item-wrapper:hover \.session-icon\.pin,\s*\n\.session-item-wrapper:focus-within \.session-icon\.pin\s*\{\s*visibility:\s*hidden;\s*\}/);
});

test('Edit Session modal has a Pin to top checkbox reflecting state.pinned', () => {
  assert.match(appJs, /<input type="checkbox" id="es-pin"[^>]*\$\{state\.pinned\.includes\(sid\) \? ' checked' : ''\}/);
  assert.match(appJs, /<span>Pin to top<\/span>/);
});

test('pin toggle is shared by the row button and the modal, and survives the no-change path', () => {
  assert.match(appJs, /function setSessionPinned\(id, on\) \{/);
  assert.match(appJs, /localStorage\.setItem\('qcode-pinned', JSON\.stringify\(state\.pinned\)\)/);
  assert.match(appJs, /setSessionPinned\(btn\.dataset\.id, !btn\.classList\.contains\('on'\)\)/);
  // No-op payload (nothing changed) must still apply a pin toggle before closing.
  assert.match(appJs, /if \(!payload\) \{\s*\n\s*if \(wantPinned !== wasPinned\) setSessionPinned\(sid, wantPinned\);/);
});
