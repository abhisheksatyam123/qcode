// Q3: queued prompts are one in-chat pending bubble per prompt, removable one by
// one; the count lives on the composer's Queue button; no duplicate toast/line.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { queuedBlockHtml } from '../src/utils.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const SRC = path.join(__dirname, '..', 'src');
const APP = fs.readFileSync(path.join(SRC, 'app.js'), 'utf8');
const CSS = fs.readFileSync(path.join(SRC, 'style.css'), 'utf8');
const HTML = fs.readFileSync(path.join(SRC, 'index.html'), 'utf8');

// Body of a top-level `function name(` declaration.
function fnBody(name) {
  const re = new RegExp('(?:^|\\n)(?:async )?function ' + name + '\\(');
  const m = re.exec(APP);
  assert.ok(m, name + ' not found');
  const start = m.index;
  const open = APP.indexOf('{', start);
  let depth = 0;
  for (let i = open; i < APP.length; i++) {
    if (APP[i] === '{') depth++;
    else if (APP[i] === '}') { depth--; if (depth === 0) return APP.slice(start, i + 1); }
  }
  throw new Error('unterminated ' + name);
}

const count = (html, re) => (html.match(re) || []).length;

test('queuedBlockHtml: one bubble and one remove button per prompt', () => {
  const html = queuedBlockHtml(['first', 'second', 'third']);
  assert.equal(count(html, /class="queued-bubble"/g), 3);
  assert.equal(count(html, /aria-label="Remove queued prompt"/g), 3);
  assert.equal(count(html, /title="Remove queued prompt"/g), 3);
  assert.match(html, /data-queue-index="0"[\s\S]*data-queue-index="2"/);
  assert.match(html, /Queued · 3/);
  assert.match(html, /sent at the next step/);
});

test('queuedBlockHtml: Clear all only when more than one prompt', () => {
  assert.equal(count(queuedBlockHtml(['one']), /data-queue-clear/g), 0);
  assert.equal(count(queuedBlockHtml(['one', 'two']), /data-queue-clear/g), 1);
  assert.equal(queuedBlockHtml([]).includes('queued-bubble'), false);
});

test('queuedBlockHtml: escapes prompt text', () => {
  const html = queuedBlockHtml(['<img src=x onerror=alert(1)> & "q"']);
  assert.equal(html.includes('<img'), false);
  assert.match(html, /&lt;img src=x onerror=alert\(1\)&gt; &amp; &quot;q&quot;/);
});

test('queuedBlockHtml: image items get a count chip inside their bubble', () => {
  const html = queuedBlockHtml([{ text: 'look', images: 1 }, { text: '', images: 2 }]);
  assert.match(html, /queued-chip">📎 1 image</);
  assert.match(html, /queued-chip">📎 2 images</);
  // An image prompt with no text has no text element, but still has its remove button.
  assert.equal(count(html, /class="queued-text"/g), 1);
  assert.equal(count(html, /aria-label="Remove queued prompt"/g), 2);
});

test('queuedBlockHtml: no slash-command hint text', () => {
  assert.equal(queuedBlockHtml(['a', 'b']).includes('/clear-queue'), false);
});

test('renderQueuedBlock wires remove and clear-all to the shared helpers', () => {
  const body = fnBody('renderQueuedBlock');
  assert.match(body, /queuedBlockHtml\(queue\)/);
  assert.match(body, /data-queue-clear[\s\S]*clearQueuedPrompts\(session\)/);
  assert.match(body, /removeQueuedPromptAt\(session, Number\(rm\.dataset\.queueIndex\)\)/);
  assert.match(body, /inFlight\.get\(textQueue\[i\]\)/, 'in-flight prompts cannot be withdrawn');
});

test('removeQueuedPromptAt: text first, then images, restoring images to the tray', () => {
  const body = fnBody('removeQueuedPromptAt');
  assert.match(body, /session\.promptQueue \|\| \[\]/);
  assert.match(body, /queue\.splice\(index, 1\)/);
  assert.match(body, /withdrawQueuedPrompts\(session\.id, removed\)/);
  assert.match(body, /const imageIndex = index - queue\.length/);
  assert.match(body, /restoreImageQueueItems\(\[dropped\]\)/);
});

test('/queue rm and /clear-queue reuse the shared helpers', () => {
  const rm = fnBody('handleQueueCommand');
  assert.match(rm, /removeQueuedPromptAt\(session, n - 1\)/);
  assert.match(fnBody('handleClearQueueCommand'), /clearQueuedPrompts\(session\)/);
  assert.match(fnBody('clearQueuedPrompts'), /restoreImageQueueItems\(dropped\)/);
});

test('successful queueing shows no "Prompt queued" toast', () => {
  assert.equal(APP.includes("showToast('Prompt queued')"), false);
  const body = fnBody('queuePrompt');
  assert.match(body, /if \(res\.status === 202\) return;/);
  // Error toasts remain.
  assert.match(body, /showToast\('Failed to queue prompt: '/);
});

test('updateQueueIndicator is the hook that sets the composer badge count', () => {
  const body = fnBody('updateQueueIndicator');
  assert.match(body, /sendBtn\.dataset\.queued = String\(queued\)/);
  assert.match(body, /\(session\.promptQueue \|\| \[\]\)\.length \+ \(session\.imageQueue \|\| \[\]\)\.length/);
});

test('the old queue line above the composer is gone (HTML, JS and CSS)', () => {
  assert.equal(HTML.includes('queue-indicator'), false);
  assert.equal(APP.includes("getElementById('queue-indicator')"), false);
  assert.equal(CSS.includes('.queue-indicator'), false);
  assert.equal(CSS.includes('.queue-dot'), false);
});

test('queued bubble and badge CSS use theme variables and have pop overrides', () => {
  const rule = (sel) => {
    const i = CSS.indexOf(sel + ' {');
    assert.ok(i >= 0, sel + ' rule');
    return CSS.slice(i, CSS.indexOf('}', i) + 1);
  };
  assert.match(rule('.queued-bubble'), /var\(--warning\)/);
  assert.match(rule('.queued-bubble'), /dashed/);
  assert.match(CSS, /html\[data-ui="pop"\] \.queued-bubble \{/);
  assert.match(CSS, /html\[data-ui="pop"\] #send-btn\.queue-mode\[data-queued\]/);
  assert.match(CSS, /#send-btn\.queue-mode\[data-queued\]:not\(\[data-queued="0"\]\)::after/);
});
