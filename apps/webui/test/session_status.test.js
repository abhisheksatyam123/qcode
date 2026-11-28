// T36.1: the running indicator follows the server's generating flag.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { reconcileGenerating } from '../src/utils.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const app = fs.readFileSync(path.join(here, '../src/app.js'), 'utf8');

function fnBody(name) {
  const start = app.indexOf('function ' + name + '(');
  assert.ok(start >= 0, name + ' exists');
  const next = app.indexOf('\nfunction ', start + 1);
  const nextAsync = app.indexOf('\nasync function ', start + 1);
  const ends = [next, nextAsync].filter(i => i > 0);
  return app.slice(start, ends.length ? Math.min(...ends) : undefined);
}

test('reconcileGenerating: server idle clears a stale local flag', () => {
  assert.equal(reconcileGenerating({ generating: true, stream: null }, { generating: false }), false);
});

test('reconcileGenerating: server running shows running without a stream', () => {
  assert.equal(reconcileGenerating({ generating: false, stream: null }, { generating: true, turn: 4 }), true);
});

test('reconcileGenerating: a live stream stays authoritative', () => {
  assert.equal(reconcileGenerating({ generating: true, stream: {} }, { generating: false }), true);
});

test('reconcileGenerating: the turn the user stopped does not show running while winding down', () => {
  const s = { generating: false, stream: null, stoppedTurn: 7 };
  assert.equal(reconcileGenerating(s, { generating: true, turn: 7 }), false);
  assert.equal(reconcileGenerating(s, { generating: true, turn: 8 }), true);
});

test('reconcileGenerating: tolerates missing info', () => {
  assert.equal(reconcileGenerating({ generating: true, stream: null }, null), false);
  assert.equal(reconcileGenerating(null, { generating: true }), true);
});

test('refreshSession reconciles the flag from the server for every open session', () => {
  const body = fnBody('refreshSession');
  assert.match(body, /reconcileGenerating\(session, info\)/);
  assert.match(body, /applyServerGenerating\(session, generating\)/);
  // The old early return that left non-current sessions untouched is gone.
  assert.doesNotMatch(body, /if \(info\.generating\) \{\s*\/\/ Reattach/);
});

test('applyServerGenerating re-renders the sidebar and, for the current session, the header', () => {
  const body = fnBody('applyServerGenerating');
  assert.match(body, /renderSessionTabs\(\)/);
  assert.match(body, /if \(session\.id === state\.sessionId\)/);
  assert.match(body, /setGenerating\(session\.generating\)/);
  assert.match(body, /updateStatusBar\(\)/);
});

test('light poll refreshes every open background session, not only the active one', () => {
  const body = fnBody('refreshActiveSession');
  assert.match(body, /for \(const s of \[\.\.\.state\.openSessions\]\)/);
  assert.match(body, /if \(s\.id === state\.sessionId\) continue;/);
  assert.match(body, /else refreshSession\(s\);/);
});

test('detachStream asks the server instead of leaving the dot stuck', () => {
  const body = fnBody('detachStream');
  assert.match(body, /session\.stream = null;/);
  assert.match(body, /if \(session\.generating\) refreshSession\(session\)/);
});

test('image queue dispatch still runs only when the server reports idle', () => {
  const body = fnBody('refreshSession');
  assert.match(body, /if \(info\.generating\) return;\s*idle = true;/);
  assert.match(body, /if \(idle\) dispatchImageQueue\(session\)/);
});

test('light poll also checks stub sessions (history not loaded) so their dot is right', () => {
  const body = fnBody('refreshActiveSession');
  assert.match(body, /if \(s\.stub\) refreshStubStatus\(s\);\s*else refreshSession\(s\);/);
  const stub = fnBody('refreshStubStatus');
  assert.match(stub, /fetch\('\/session\/' \+ session\.id/);
  assert.match(stub, /applyServerGenerating\(session, reconcileGenerating\(session, info\)\)/);
  assert.doesNotMatch(stub, /syncSessionMessages/);
});
