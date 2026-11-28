// T36.3: Session Stats must show the session's current provider/model after a
// model switch (picker, settings, /model), not the server-stored model that only
// changes on the next generate.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { statsModelLabel } from '../src/utils.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const APP = fs.readFileSync(path.join(__dirname, '..', 'src', 'app.js'), 'utf8');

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
  throw new Error(`unterminated function ${name}`);
}

const stored = { id: 's1', provider: 'opencode-go', model: 'deepseek-v4.1-flash', context: { window: 1000000 } };

test('statsModelLabel: current selection wins over server-stored model after a switch', () => {
  const session = { id: 's1', provider: 'anthropic', model: 'claude-opus-5-5' };
  assert.deepEqual(statsModelLabel(stored, session), { provider: 'anthropic', model: 'claude-opus-5-5' });
});

test('statsModelLabel: same-model session keeps stored provider when session provider is empty', () => {
  const session = { id: 's1', provider: '', model: 'deepseek-v4.1-flash' };
  assert.deepEqual(statsModelLabel(stored, session), { provider: 'opencode-go', model: 'deepseek-v4.1-flash' });
});

test('statsModelLabel: a different model without a session provider does not inherit the stored provider', () => {
  const session = { id: 's1', provider: '', model: 'claude-opus-5-5' };
  assert.deepEqual(statsModelLabel(stored, session), { provider: '', model: 'claude-opus-5-5' });
});

test('statsModelLabel: falls back to server-stored values when no session selection', () => {
  assert.deepEqual(statsModelLabel(stored, null), { provider: 'opencode-go', model: 'deepseek-v4.1-flash' });
  assert.deepEqual(statsModelLabel(stored, { id: 's1', provider: 'x', model: '' }),
    { provider: 'opencode-go', model: 'deepseek-v4.1-flash' });
});

test('statsModelLabel: tolerates missing data and session', () => {
  assert.deepEqual(statsModelLabel(null, null), { provider: '', model: '' });
  assert.deepEqual(statsModelLabel(undefined, { model: 'm', provider: 'p' }), { provider: 'p', model: 'm' });
});

test('app.js imports statsModelLabel and renderStatsTab uses it for the Model chip', () => {
  assert.match(APP, /statsModelLabel[^}]*\} from '\.\/utils\.js'/);
  const body = functionBody('renderStatsTab');
  assert.match(body, /const current = statsModelLabel\(data,/);
  assert.match(body, /const model = current\.model \|\| '—';/);
  assert.doesNotMatch(body, /const model = data\.model/);
});

test('model switch path re-renders an open Stats tab', () => {
  const body = functionBody('syncActiveSessionModel');
  assert.match(body, /session\.model = state\.model;/);
  assert.match(body, /state\.activeTab === 'stats'/);
  assert.match(body, /lastStatsData\.id === session\.id/);
  assert.match(body, /renderStatsTab\(lastStatsData\)/);
});

test('applyProviderModel (picker, /model, settings) syncs the session and stats', () => {
  const body = functionBody('applyProviderModel');
  assert.match(body, /syncActiveSessionModel\(\)/);
});

test('provider dropdown change also syncs the session and stats', () => {
  assert.match(APP, /onProviderChange\(parseInt\(providerSelect\.value, 10\)\);\s*syncActiveSessionModel\(\);/);
});

test('switching model does not refetch but the stats guard prevents cross-session labels', () => {
  // lastStatsData is module-level; the id guard keeps another session's stats
  // from being re-rendered (e.g. during a session switch before its fetch).
  const body = functionBody('syncActiveSessionModel');
  assert.match(body, /session && lastStatsData/);
});
