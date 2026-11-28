// T36.5: a model switch sticks per session across reload and session switches
// until the server stores it (generate persists provider/model server-side).
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { rememberSessionModel, resolveSessionModel, forgetSessionModel } from '../src/utils.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const APP = fs.readFileSync(path.join(__dirname, '..', 'src', 'app.js'), 'utf8');

function fakeStorage() {
  const m = new Map();
  return {
    getItem: k => (m.has(k) ? m.get(k) : null),
    setItem: (k, v) => { m.set(k, String(v)); },
    removeItem: k => { m.delete(k); },
    _map: m
  };
}

const KEY = 'qcode-session-model:s1';
const DAY = 24 * 60 * 60 * 1000;

// Body of a top-level `function name(` / `async function name(` declaration.
function functionBody(name) {
  const re = new RegExp(`^(?:async )?function ${name}\\(`, 'm');
  const m = re.exec(APP);
  assert.ok(m, `function ${name} not found`);
  const open = APP.indexOf('{', m.index);
  let depth = 0;
  for (let i = open; i < APP.length; i++) {
    if (APP[i] === '{') depth++;
    else if (APP[i] === '}') { depth--; if (depth === 0) return APP.slice(open, i + 1); }
  }
  assert.fail(`unterminated ${name}`);
}

test('rememberSessionModel writes the documented key and JSON shape', () => {
  const st = fakeStorage();
  const now = 1_700_000_000_000;
  assert.equal(rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5', now), true);
  assert.deepEqual(JSON.parse(st._map.get(KEY)), { provider: 'anthropic', model: 'claude-opus-5-5', at: now });
});

test('rememberSessionModel ignores missing storage/session/model and swallows storage errors', () => {
  const st = fakeStorage();
  assert.equal(rememberSessionModel(null, 's1', 'a', 'm'), false);
  assert.equal(rememberSessionModel(st, '', 'a', 'm'), false);
  assert.equal(rememberSessionModel(st, 's1', 'a', ''), false);
  assert.equal(st._map.size, 0);
  const broken = { setItem() { throw new Error('quota'); } };
  assert.equal(rememberSessionModel(broken, 's1', 'a', 'm'), false);
});

test('resolveSessionModel returns server values when nothing is remembered', () => {
  const st = fakeStorage();
  assert.deepEqual(resolveSessionModel(st, 's1', 'anthropic', 'claude-haiku-5-5'),
    { provider: 'anthropic', model: 'claude-haiku-5-5' });
  assert.deepEqual(resolveSessionModel(null, 's1', 'p', 'm'), { provider: 'p', model: 'm' });
  assert.deepEqual(resolveSessionModel(st, 's1', undefined, null), { provider: '', model: '' });
});

test('resolveSessionModel prefers the remembered override while the server is stale', () => {
  const st = fakeStorage();
  const now = 1_700_000_000_000;
  rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5', now);
  assert.deepEqual(resolveSessionModel(st, 's1', 'anthropic', 'claude-haiku-5-5', now + 1000),
    { provider: 'anthropic', model: 'claude-opus-5-5' });
  assert.ok(st._map.has(KEY), 'override kept while server is stale');
  // Repeated reads keep returning the override.
  assert.deepEqual(resolveSessionModel(st, 's1', 'anthropic', 'claude-haiku-5-5', now + 2000),
    { provider: 'anthropic', model: 'claude-opus-5-5' });
});

test('resolveSessionModel drops the override once the server caught up', () => {
  const st = fakeStorage();
  const now = 1_700_000_000_000;
  rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5', now);
  assert.deepEqual(resolveSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5', now + 1),
    { provider: 'anthropic', model: 'claude-opus-5-5' });
  assert.equal(st._map.has(KEY), false, 'caught-up override removed');
});

test('resolveSessionModel ignores malformed JSON and removes it', () => {
  const st = fakeStorage();
  st.setItem(KEY, '{not json');
  assert.deepEqual(resolveSessionModel(st, 's1', 'p', 'm'), { provider: 'p', model: 'm' });
  assert.equal(st._map.has(KEY), false);
  st.setItem(KEY, JSON.stringify({ provider: 'p', model: 42, at: Date.now() }));
  assert.deepEqual(resolveSessionModel(st, 's1', 'p', 'm'), { provider: 'p', model: 'm' });
  assert.equal(st._map.has(KEY), false);
  st.setItem(KEY, 'null');
  assert.deepEqual(resolveSessionModel(st, 's1', 'p', 'm'), { provider: 'p', model: 'm' });
});

test('resolveSessionModel expires overrides older than 30 days', () => {
  const st = fakeStorage();
  const now = 1_700_000_000_000;
  rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5', now - 31 * DAY);
  assert.deepEqual(resolveSessionModel(st, 's1', 'anthropic', 'claude-haiku-5-5', now),
    { provider: 'anthropic', model: 'claude-haiku-5-5' });
  assert.equal(st._map.has(KEY), false);
  rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5', now - 29 * DAY);
  assert.deepEqual(resolveSessionModel(st, 's1', 'anthropic', 'claude-haiku-5-5', now),
    { provider: 'anthropic', model: 'claude-opus-5-5' });
});

test('overrides are per session', () => {
  const st = fakeStorage();
  rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5');
  assert.deepEqual(resolveSessionModel(st, 's2', 'anthropic', 'claude-haiku-5-5'),
    { provider: 'anthropic', model: 'claude-haiku-5-5' });
});

test('forgetSessionModel removes the override and tolerates bad input', () => {
  const st = fakeStorage();
  rememberSessionModel(st, 's1', 'anthropic', 'claude-opus-5-5');
  forgetSessionModel(st, 's1');
  assert.equal(st._map.has(KEY), false);
  assert.doesNotThrow(() => forgetSessionModel(null, 's1'));
  assert.doesNotThrow(() => forgetSessionModel(st, ''));
  const broken = { removeItem() { throw new Error('denied'); } };
  assert.doesNotThrow(() => forgetSessionModel(broken, 's1'));
});

test('syncActiveSessionModel remembers the active session selection', () => {
  const body = functionBody('syncActiveSessionModel');
  assert.match(body, /remember/);
  assert.match(body, /rememberSessionModel\(sessionModelStorage\(\), session\.id, state\.provider, state\.model\)/);
});

test('session restores do not remember; user switches do', () => {
  assert.match(functionBody('restoreSessionProviderModel'), /restoringSessionModel = true/);
  assert.match(functionBody('syncActiveSessionModel'), /if \(!restoringSessionModel\) rememberSessionModel/);
  const restores = APP.match(/restoreSessionProviderModel\(resolved\.provider, resolved\.model\);/g) || [];
  assert.equal(restores.length, 2, 'both session restore paths use the non-remembering restore');
  assert.doesNotMatch(APP, /applyProviderModel\(resolved\.provider, resolved\.model\);\s*session\.provider/);
});

test('loadSessionData resolves the stored pair through the remembered override', () => {
  const body = functionBody('loadSessionData');
  assert.match(body, /resolveSessionModel\(sessionModelStorage\(\), id, info\.provider, info\.model\)/);
  assert.doesNotMatch(body, /session\.model = info\.model/);
});

test('makeSessionStub resolves list rows through the override', () => {
  const body = functionBody('makeSessionStub');
  assert.match(body, /resolveSessionModel\(sessionModelStorage\(\), id, row\.provider, row\.model\)/);
  assert.match(body, /model: served\.model/);
});

test('deleteSessionPermanently forgets the deleted session model', () => {
  assert.match(functionBody('deleteSessionPermanently'), /forgetSessionModel\(sessionModelStorage\(\), id\)/);
});

test('postGenerate sends the session/state model that the switch updated', () => {
  const body = functionBody('postGenerate');
  assert.match(body, /state\.model \|\| session\.model/);
  assert.match(body, /model: resolved\.model/);
});
