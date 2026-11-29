// The WebUI's promptQueue is optimistic. If the tab misses
// backend.user.message.injected (reconnect after events were trimmed, events
// dropped while no stream is attached), only server truth can clear it.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { reconcilePromptQueue } from '../src/utils.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const APP = fs.readFileSync(path.join(__dirname, '..', 'src', 'app.js'), 'utf8');

// Body of a top-level `function name(` / `async function name(` declaration.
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

test('reconcilePromptQueue: drops prompts the server no longer holds', () => {
  assert.deepEqual(reconcilePromptQueue(['taken', 'waiting'], ['waiting']), ['waiting']);
  assert.deepEqual(reconcilePromptQueue(['taken'], []), []);
});

test('reconcilePromptQueue: keeps client order of prompts still queued', () => {
  assert.deepEqual(
    reconcilePromptQueue(['a', 'b', 'c'], ['c', 'a']),
    ['a', 'c']);
});

test('reconcilePromptQueue: duplicate texts are kept only as often as the server has them', () => {
  assert.deepEqual(reconcilePromptQueue(['a', 'a'], ['a']), ['a']);
  assert.deepEqual(reconcilePromptQueue(['a', 'a'], ['a', 'a']), ['a', 'a']);
  // One copy reached the server, one is still POSTing.
  assert.deepEqual(reconcilePromptQueue(['a', 'a'], ['a'], new Map([['a', 1]])), ['a', 'a']);
});

test('reconcilePromptQueue: an in-flight POST is never dropped', () => {
  assert.deepEqual(reconcilePromptQueue(['sending'], [], new Map([['sending', 1]])), ['sending']);
  assert.deepEqual(reconcilePromptQueue(['sending'], [], new Set(['sending'])), ['sending']);
  assert.deepEqual(reconcilePromptQueue(['sending'], [], ['sending']), ['sending']);
  // In-flight protection is limited by the count too.
  assert.deepEqual(reconcilePromptQueue(['a', 'a'], [], new Map([['a', 1]])), ['a']);
});

test('reconcilePromptQueue: tolerates missing or odd input', () => {
  assert.deepEqual(reconcilePromptQueue(null, null, null), []);
  assert.deepEqual(reconcilePromptQueue(['a'], undefined, {}), []);
  assert.deepEqual(reconcilePromptQueue([{ text: 'a' }], ['a']), ['a']);
});

test('endStream: clears prompts the ended turn drained, keeping in-flight POSTs', () => {
  const body = fnBody('endStream');
  assert.match(body, /reconcilePromptQueue\(session\.promptQueue, \[\], session\.queueInFlight\)/);
  assert.match(body, /updateQueueIndicator\(\);/);
});

test('applySnapshot: reconciles with evt.queued_prompts when present', () => {
  const body = fnBody('applySnapshot');
  assert.match(body, /Array\.isArray\(evt\.queued_prompts\)/);
  assert.match(body, /reconcilePromptQueue\(session\.promptQueue, evt\.queued_prompts, session\.queueInFlight\)/);
});

test('refreshSession: GET /session/:id clears an idle queue and honours queued_prompts', () => {
  const body = fnBody('refreshSession');
  assert.match(body, /Array\.isArray\(info\.queued_prompts\)/);
  assert.match(body, /info\.generating === false/);
  assert.match(body, /reconcilePromptQueue\(session\.promptQueue, serverQueued \|\| \[\], session\.queueInFlight\)/);
});

test('queuePrompt: tracks the POST in flight so a reconcile cannot drop it', () => {
  const body = fnBody('queuePrompt');
  assert.match(body, /addPromptInFlight\(session, text\)/);
  assert.match(body, /dropPromptInFlight\(session, text\)/);
});
