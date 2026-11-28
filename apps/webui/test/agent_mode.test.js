// T36.2: the Normal <-> Orchestrator switch must reach the header, the server
// and the next turn, and a load in flight must not undo a switch made meanwhile.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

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

const normalizeAgentMode = new Function(fnBody('normalizeAgentMode') + '\nreturn normalizeAgentMode;')();
const formatAgentModeTitle = new Function('normalizeAgentMode',
  fnBody('formatAgentModeTitle') + '\nreturn formatAgentModeTitle;')(normalizeAgentMode);

function makeSelectAgentMode(state, calls) {
  const fetchStub = async (url, opts) => {
    calls.fetch.push({ url, body: opts && opts.body ? JSON.parse(opts.body) : null });
    return { ok: true, json: async () => ({}) };
  };
  return new Function('state', 'fetch', 'updateStatusBar', 'showToast',
    'normalizeAgentMode', 'formatAgentModeTitle',
    fnBody('selectAgentMode') + '\nreturn selectAgentMode;')(
      state, fetchStub,
      () => calls.status.push(state.agentMode),
      (msg) => calls.toast.push(msg),
      normalizeAgentMode, formatAgentModeTitle);
}

test('header refresh call exists: app.js never calls the undefined syncMainHeader', () => {
  assert.doesNotMatch(APP, /\bsyncMainHeader\s*\(/, 'syncMainHeader is not defined; use updateStatusBar()');
  assert.match(APP, /\nfunction updateStatusBar\(\) \{/);
  assert.match(fnBody('selectAgentMode'), /\bupdateStatusBar\(\);/);
});

test('selectAgentMode: repaints the header, updates the session and persists the mode', async () => {
  const session = { id: 'abc', agentMode: 'normal', modeSeq: 0 };
  const state = { sessionId: 'abc', agentMode: 'normal', openSessions: [session] };
  const calls = { fetch: [], status: [], toast: [] };
  const select = makeSelectAgentMode(state, calls);

  await select('orchestrator');
  assert.equal(state.agentMode, 'orchestrator');
  assert.equal(session.agentMode, 'orchestrator');
  assert.equal(session.modeSeq, 1);
  assert.deepEqual(calls.status, ['orchestrator'], 'header must be repainted after the switch');
  assert.equal(calls.fetch.length, 1);
  assert.equal(calls.fetch[0].url, '/session/abc/mode');
  assert.deepEqual(calls.fetch[0].body, { agent_mode: 'orchestrator' });
  assert.deepEqual(calls.toast, ['Switched to Orchestrator mode']);

  await select('normal');
  assert.equal(session.agentMode, 'normal');
  assert.deepEqual(calls.fetch[1].body, { agent_mode: 'normal' });
});

test('selectAgentMode: subagent role is never picked and retired modes map to the two user modes', async () => {
  const session = { id: 'abc', agentMode: 'normal', modeSeq: 0 };
  const state = { sessionId: 'abc', agentMode: 'normal', openSessions: [session] };
  const calls = { fetch: [], status: [], toast: [] };
  const select = makeSelectAgentMode(state, calls);
  await select('subagent');
  assert.equal(calls.fetch.length, 0);
  assert.equal(state.agentMode, 'normal');
  await select('autonomous');
  assert.equal(session.agentMode, 'orchestrator');
  await select('plan');
  assert.equal(session.agentMode, 'normal');
});

test('normalizeAgentMode matches the server normalize_agent_mode (agent_mode.h)', () => {
  assert.equal(normalizeAgentMode('normal'), 'normal');
  assert.equal(normalizeAgentMode('orchestrator'), 'orchestrator');
  assert.equal(normalizeAgentMode('subagent'), 'subagent');
  assert.equal(normalizeAgentMode('autonomous'), 'orchestrator');
  assert.equal(normalizeAgentMode('monitor'), 'orchestrator');
  assert.equal(normalizeAgentMode('plan'), 'normal');
  assert.equal(normalizeAgentMode('build'), 'normal');
  assert.equal(normalizeAgentMode(''), 'normal');
  assert.equal(normalizeAgentMode(undefined), 'normal');
  assert.equal(formatAgentModeTitle('orchestrator'), 'Orchestrator');
  assert.equal(formatAgentModeTitle('autonomous'), 'Orchestrator');
  assert.equal(formatAgentModeTitle('normal'), 'Normal');
  assert.equal(formatAgentModeTitle('subagent'), 'Subagent');
});

// ensureSessionLoaded replaces a stub with the server snapshot. The snapshot is
// read before the POST can land, so a mode picked during the load must survive it.
function makeEnsureSessionLoaded(loadSnapshot) {
  return new Function('loadSessionWithRetry', fnBody('ensureSessionLoaded') + '\nreturn ensureSessionLoaded;')(
    () => loadSnapshot());
}

test('ensureSessionLoaded: keeps a mode picked while the stub was loading', async () => {
  let resolveLoad;
  const session = { id: 'abc', stub: true, agentMode: 'normal', messages: [], modeSeq: 0 };
  const ensure = makeEnsureSessionLoaded(() => new Promise(r => { resolveLoad = r; }));
  const p = ensure(session);
  // The user picks Orchestrator during the load (selectAgentMode's effect).
  session.agentMode = 'orchestrator';
  session.modeSeq += 1;
  // The GET that was sent before the POST still reports the old mode.
  resolveLoad({ id: 'abc', agentMode: 'normal', title: 'T', messages: [] });
  await p;
  assert.equal(session.stub, false);
  assert.equal(session.agentMode, 'orchestrator');
});

test('ensureSessionLoaded: without a pick, the server snapshot is used', async () => {
  const session = { id: 'abc', stub: true, agentMode: 'normal', messages: [], modeSeq: 0 };
  const ensure = makeEnsureSessionLoaded(async () => ({ id: 'abc', agentMode: 'orchestrator', title: 'T', messages: [] }));
  await ensure(session);
  assert.equal(session.stub, false);
  assert.equal(session.agentMode, 'orchestrator');
});

test('the switch path sends the stored session mode, not a stale copy', () => {
  // postGenerate sends the session's own mode; selectAgentMode keeps it in sync.
  assert.match(fnBody('selectAgentMode'), /session\.agentMode = mode;/);
  assert.match(APP, /agent_mode: normalizeAgentMode\(session\.agentMode \|\| state\.agentMode\)/);
});

// T38: a turn keeps the tool set it started with, so the UI says a mid-turn
// switch applies from the next message, and other clients' switches converge.
test('a mode switch while a turn runs is saved but applies from the next message', () => {
  const src = fnBody('selectAgentMode');
  assert.match(src, /const appliesLater = !!\(session && \(session\.generating \|\| session\.stream\)\)/);
  assert.match(src, /mode saved — it applies from your next message/);
  assert.match(src, /session\.modePending = true/);
  assert.match(src, /if \(res && !res\.ok\) throw new Error\(await responseError\(res\)\)/);
  assert.match(src, /Could not switch agent mode/);
  assert.match(src, /session\.agentMode = previous/);
});

test('refreshSession adopts a mode changed by another client', () => {
  const src = fnBody('applyServerAgentMode');
  assert.match(src, /if \(session\.modePending\) return/);
  assert.match(src, /state\.agentMode = next/);
  assert.match(src, /updateStatusBar\(\)/);
  const refresh = fnBody('refreshSession');
  assert.match(refresh, /applyServerAgentMode\(session, info\.agent_mode\)/);
  assert.match(fnBody('refreshStubStatus'), /applyServerAgentMode\(session, info\.agent_mode\)/);
});
