// T34.1: image prompts queued client-side while a turn runs.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { shouldDispatchImageQueue } from '../src/utils.js';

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

test('sendMessage no longer rejects image prompts while generating', () => {
  const body = fnBody('sendMessage');
  assert.equal(body.includes('Wait for the current reply before sending images'), false);
  assert.match(body, /images\.length && \(session\.generating \|\| \(session\.imageQueue \|\| \[\]\)\.length\)/);
  assert.match(body, /session\.imageQueue\.push\(\{ text, imagePayload, meta, typed, attachments: taken \}\)/);
  assert.match(body, /dispatchImageQueue\(session\);/);
});

test('endStream schedules dispatchImageQueue after the reconcile refresh', () => {
  const body = fnBody('endStream');
  const refresh = body.indexOf('refreshSession(session, { force: true }), 300)');
  const dispatch = body.indexOf('setTimeout(() => dispatchImageQueue(session), 350)');
  assert.ok(refresh > 0, 'refresh timer present');
  assert.ok(dispatch > refresh, 'dispatch timer after refresh timer');
  assert.ok(body.indexOf('session.generating = false') < dispatch, 'generating cleared first');
});

test('refreshSession dispatches only when the server reports the session idle', () => {
  const body = fnBody('refreshSession');
  assert.match(body, /let idle = false;/);
  assert.match(body, /idle = true;/);
  // idle is set after the generating early-return, so a running server turn never dispatches.
  assert.ok(body.indexOf('idle = true;') > body.indexOf('return;\n    }\n    idle'));
  assert.match(body, /if \(idle\) dispatchImageQueue\(session\);/);
});

test('dispatchImageQueue is guarded and sends the head via runGeneration', () => {
  const body = fnBody('dispatchImageQueue');
  assert.match(body, /shouldDispatchImageQueue\(session, state\.openSessions\)/);
  assert.match(body, /session\.imageQueue\.shift\(\)/);
  assert.match(body, /session\.dispatchingImage = true;/);
  assert.match(body, /finally \{\s*session\.dispatchingImage = false;/);
  assert.match(body, /await runGeneration\(session, item\.text, null, item\.imagePayload, item\.meta\)/);
});

test('updateQueueIndicator counts text and image queues', () => {
  const body = fnBody('updateQueueIndicator');
  assert.match(body, /\(session\.promptQueue \|\| \[\]\)\.length \+ \(session\.imageQueue \|\| \[\]\)\.length/);
});

test('queued block shows image-queued prompts', () => {
  const rows = fnBody('renderQueuedBlock');
  assert.match(rows, /queuedBlockHtml\(queue\)/);
  const render = APP.slice(APP.indexOf('const queue = (session.promptQueue || []).concat('), APP.indexOf('const queue = (session.promptQueue || []).concat(') + 400);
  assert.match(render, /imageQueue/);
});

test('/queue list, rm and /clear-queue handle image prompts', () => {
  assert.match(fnBody('handleQueueCommand'), /imageQueue/);
  const clear = fnBody('clearQueuedPrompts');
  assert.match(clear, /session\.imageQueue = \[\]/);
});

test('Stop drops queued image prompts and restores them to the tray', () => {
  const body = fnBody('cancelSession');
  assert.match(body, /session\.imageQueue = \[\];/);
  assert.match(body, /restoreImageQueueItems\(droppedImages\)/);
});

test('shouldDispatchImageQueue: dispatches only the open, idle session with queued items', () => {
  const open = { id: 'a', imageQueue: [{ text: 'x' }], generating: false, stream: null };
  assert.equal(shouldDispatchImageQueue(open, [open]), true);
  assert.equal(shouldDispatchImageQueue(open, []), false, 'closed session');
  assert.equal(shouldDispatchImageQueue({ ...open, generating: true }, [open]), false, 'generating');
  assert.equal(shouldDispatchImageQueue({ ...open, stream: {} }, [open]), false, 'live stream');
  assert.equal(shouldDispatchImageQueue({ ...open, dispatchingImage: true }, [open]), false, 'dispatch in flight');
  assert.equal(shouldDispatchImageQueue({ ...open, imageQueue: [] }, [open]), false, 'empty queue');
  assert.equal(shouldDispatchImageQueue({ id: 'b' }, [open]), false, 'no queue');
  assert.equal(shouldDispatchImageQueue(null, [open]), false);
});
