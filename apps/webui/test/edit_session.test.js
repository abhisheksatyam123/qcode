// T37: the session edit button edits the name and the workspace path.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { editSessionPayload, PALETTE_COMMANDS } from '../src/utils.js';

const srcDir = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'src');
const appJs = fs.readFileSync(path.join(srcDir, 'app.js'), 'utf8');

function fnSource(name) {
  const start = appJs.search(new RegExp('(async )?function ' + name + '\\('));
  assert.ok(start >= 0, name + ' should exist');
  const next = appJs.slice(start + 10).search(/\n(async )?function /);
  return appJs.slice(start, next < 0 ? undefined : start + 10 + next);
}

const cur = { title: 'ttd', workspace: '/home/u/proj' };

test('editSessionPayload sends only changed, trimmed fields', () => {
  assert.equal(editSessionPayload('s1', cur, { title: ' ttd ', workspace: '/home/u/proj/' }), null);
  assert.deepEqual(editSessionPayload('s1', cur, { title: 'new', workspace: '/home/u/proj' }), { session_id: 's1', title: 'new' });
  assert.deepEqual(editSessionPayload('s1', cur, { title: 'ttd', workspace: ' ~/other/ ' }), { session_id: 's1', workspace: '~/other' });
  assert.deepEqual(editSessionPayload('s1', cur, { title: 'n', workspace: '/x' }), { session_id: 's1', title: 'n', workspace: '/x' });
  assert.deepEqual(editSessionPayload('s1', { title: 't', workspace: '/' }, { title: 't', workspace: '/' }), null);
});

test('editSessionPayload rejects an empty name and relative workspaces', () => {
  assert.ok(editSessionPayload('s1', cur, { title: '  ', workspace: '/x' }).error);
  assert.match(editSessionPayload('s1', cur, { title: 'ttd', workspace: 'rel/dir' }).error, /full path/);
  // An emptied workspace box keeps the stored workspace.
  assert.equal(editSessionPayload('s1', cur, { title: 'ttd', workspace: '' }), null);
});

test('sidebar edit button opens the Edit Session modal', () => {
  assert.match(appJs, /title="Edit session \(name, workspace\)" aria-label="Edit session: /);
  assert.match(appJs, /showEditSessionModal\(btn\.dataset\.id\)/);
  assert.doesNotMatch(appJs, /showRenameModal/);
  assert.equal(PALETTE_COMMANDS.find(c => c.id === 'session_rename').label, 'Edit Session');
});

test('Edit Session modal has name + workspace fields with the folder browser', () => {
  const src = fnSource('showEditSessionModal');
  assert.match(src, /id="es-title"/);
  assert.match(src, /id="es-workspace"/);
  assert.match(src, /id="es-browser"/);
  assert.match(src, /id="es-fb-list"/);
  assert.match(src, /attachFolderBrowser\(\{/);
  assert.match(src, /Stop the running turn to change the workspace/);
  assert.match(src, /fetch\('\/rename'/);
  assert.match(src, /editSessionPayload\(sid, current/);
  // Old servers ignore `workspace` and answer without it.
  assert.match(src, /typeof data\.workspace === 'string'/);
  assert.match(src, /Restart the qcode server to change the workspace/);
  // New Session keeps using the shared browser.
  assert.match(fnSource('showNewSessionModal'), /attachFolderBrowser\(\{ wsInput, fbBox, fbUp, fbPath, fbError, fbList \}\)/);
});

test('saving an edit refreshes the header, sidebar and Files for a new workspace', () => {
  const src = fnSource('applySessionEdit');
  assert.match(src, /state\.sessionWorkspace = stripTags\(workspace/);
  assert.match(src, /updateStatusBar\(\)/);
  assert.match(src, /renderSessionTabs\(\)/);
  assert.match(src, /delete state\.fsCache\[sid\]/);
  assert.match(src, /loadFilesTab\(\)/);
});
