// Files editor: text/code files open editable, basic editing works
// (typing, Tab/Shift+Tab, indent-preserving Enter, Ctrl+Z/Y undo/redo,
// Ctrl+S save, dirty state), and the toolbar stays decluttered.
import { chromium } from 'playwright-core';
import { mkdirSync, writeFileSync, readFileSync, existsSync } from 'node:fs';

const WS = '/tmp/opencode/edittest';
mkdirSync(WS, { recursive: true });
writeFileSync(WS + '/notes.txt', 'one\ntwo\n');
writeFileSync(WS + '/code.js', '  indented line\nplain\n');
writeFileSync(WS + '/doc.md', '# Title\n\nbody\n');

const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const THEME = process.argv[2] || 'opencode';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, switchTab, switchSession, openFsFile, saveOpenFile };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await page.goto('http://127.0.0.1:9192/');
await page.waitForTimeout(1800);

const check: Record<string, any> = {};
const created = await page.evaluate(async () => {
  const provs = await (await fetch('/providers')).json();
  const p = provs[0];
  const res = await fetch('/sessions', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ provider: p.id, model: p.models[0].id, workspace: '/tmp/opencode/edittest', title: 'file-editing-verify' }),
  });
  const data = await res.json();
  return { status: res.status, id: data.id, workspace: data.workspace, title: 'file-editing-verify' };
});
check.created = created.status;
await page.evaluate(async (s) => {
  const q = (window as any).__qc;
  q.state.openSessions.push({ id: s.id, title: s.title, workspace: s.workspace, messages: [], generating: false, stream: null });
  await q.switchSession(s.id);
}, created);
await page.waitForTimeout(600);
await page.click('#card-files-btn');
await page.waitForFunction(() => document.querySelector('#fs-listing .fs-entry .fs-name')?.textContent === 'code.js', null, { timeout: 8000 }).catch(() => {});
await page.waitForTimeout(800);

const ed = () => page.evaluate(() => {
  const q = (window as any).__qc;
  const ta = document.getElementById('fs-editor') as HTMLTextAreaElement;
  return {
    mode: q.state.fsViewMode,
    openPath: q.state.fsOpenPath,
    dirty: q.state.fsDirty,
    value: ta.value,
    disabled: ta.disabled,
    focused: document.activeElement === ta,
    gutter: document.getElementById('fs-editor-lines')?.textContent,
    saveDisabled: (document.getElementById('fs-save-btn') as HTMLButtonElement)?.disabled,
    saveHidden: document.getElementById('fs-save-btn')?.classList.contains('hidden'),
    dirtyBadgeHidden: document.getElementById('fs-dirty-badge')?.classList.contains('hidden'),
    editBtnHidden: document.getElementById('fs-edit-btn')?.classList.contains('hidden'),
    editBtnText: document.getElementById('fs-edit-btn')?.textContent,
    status: document.getElementById('fs-editor-status')?.textContent,
    removedControls: document.querySelectorAll('#fs-copy-path-btn,#fs-copy-content-btn,#fs-wrap-btn,#fs-raw-btn,#fs-md-toggle,#fs-file-icon').length,
    toolbarActions: [...document.querySelectorAll('#fs-editor-toolbar .fs-editor-actions > *')].map(el => el.id || el.className),
  };
});
const setCaret = (n: number) => page.evaluate((pos) => {
  const ta = document.getElementById('fs-editor') as HTMLTextAreaElement;
  ta.focus();
  ta.setSelectionRange(pos, pos);
}, n);

// Code/text files open straight into the editor (no separate Edit click).
await page.locator('#fs-listing .fs-entry', { hasText: 'notes.txt' }).first().click();
await page.waitForTimeout(700);
const openedTxt = await ed();
check.openedTxt = openedTxt;
await page.screenshot({ path: OUT + '/' + THEME + '-file-editing-editor.png' });

// Typing marks dirty, updates the gutter, enables Save.
await page.click('#fs-editor');
await setCaret(openedTxt.value.length);
await page.keyboard.type('three\n', { delay: 15 });
await page.waitForTimeout(300);
const typed = await ed();
check.typed = { value: typed.value, dirty: typed.dirty, gutter: typed.gutter, saveDisabled: typed.saveDisabled, badgeHidden: typed.dirtyBadgeHidden, status: typed.status };

// Undo/redo restore the text (native textarea stack).
await page.keyboard.press('Control+z');
await page.waitForTimeout(250);
const undone = await ed();
await page.keyboard.press('Control+y');
await page.waitForTimeout(250);
const redone = await ed();
check.undoRedo = { afterUndo: undone.value, afterRedo: redone.value };

// Tab inserts two spaces; Shift+Tab removes them; both are undoable.
const beforeTab = redone.value;
await page.keyboard.press('Tab');
await page.waitForTimeout(200);
const afterTab = await ed();
await page.keyboard.press('Shift+Tab');
await page.waitForTimeout(200);
const afterUntab = await ed();
check.tab = { beforeLen: beforeTab.length, afterTabLen: afterTab.value.length, afterUntabLen: afterUntab.value.length, afterTabDirty: afterTab.dirty };

// Ctrl+S saves to disk and clears the dirty state.
await page.keyboard.press('Control+s');
await page.waitForTimeout(900);
const saved = await ed();
check.saved = { dirty: saved.dirty, saveDisabled: saved.saveDisabled, disk: readFileSync(WS + '/notes.txt', 'utf8'), status: saved.status };

// Enter keeps the current line's indentation.
await page.locator('#fs-listing .fs-entry', { hasText: 'code.js' }).first().click();
await page.waitForTimeout(700);
const openedJs = await ed();
await setCaret('  indented line'.length);
await page.keyboard.press('Enter');
await page.waitForTimeout(250);
const afterEnter = await ed();
await page.keyboard.press('Control+z');
await page.waitForTimeout(250);
const jsUndone = await ed();
check.enterIndent = { openedMode: openedJs.mode, afterEnter: afterEnter.value, afterUndo: jsUndone.value };

// Leave code.js clean again (reopen discards nothing since undo restored it).
await page.evaluate(async () => { await (window as any).__qc.openFsFile('code.js'); });
await page.waitForTimeout(300);

// Markdown opens rendered; Edit shows the source; edits preview + save.
await page.locator('#fs-listing .fs-entry', { hasText: 'doc.md' }).first().click();
await page.waitForTimeout(700);
const openedMd = await ed();
check.openedMd = { mode: openedMd.mode, editBtnHidden: openedMd.editBtnHidden, editBtnText: openedMd.editBtnText };
await page.click('#fs-edit-btn');
await page.waitForTimeout(300);
await setCaret((await ed()).value.length);
await page.keyboard.type('edited line\n', { delay: 15 });
await page.waitForTimeout(250);
const mdEdited = await ed();
await page.click('#fs-edit-btn'); // Preview
await page.waitForTimeout(400);
const mdPreview = await page.evaluate(() => ({
  mode: (window as any).__qc.state.fsViewMode,
  html: document.getElementById('fs-view-markdown')?.innerHTML || '',
  dirty: (window as any).__qc.state.fsDirty,
}));
await page.keyboard.press('Control+s'); // save from anywhere in Files view
await page.waitForTimeout(900);
const mdAfterSave = await ed();
check.markdown = { editedDirty: mdEdited.dirty, previewHasText: mdPreview.html.includes('edited line'), previewDirty: mdPreview.dirty, disk: readFileSync(WS + '/doc.md', 'utf8'), afterSaveDirty: mdAfterSave.dirty };
await page.screenshot({ path: OUT + '/' + THEME + '-file-editing-markdown.png' });

// Absolute paths (chat/markdown links) normalize into the workspace.
await page.evaluate(async () => { await (window as any).__qc.openFsFile('/tmp/opencode/edittest/notes.txt'); });
await page.waitForTimeout(700);
const openedAbs = await ed();
await setCaret(openedAbs.value.length);
await page.keyboard.type('abs\n', { delay: 15 });
await page.waitForTimeout(250);
await page.keyboard.press('Control+s');
await page.waitForTimeout(900);
const absSaved = await ed();
check.absPath = { openPath: openedAbs.openPath, mode: openedAbs.mode, disk: readFileSync(WS + '/notes.txt', 'utf8'), dirty: absSaved.dirty };

// A failed open must not leave a phantom file editable/savable.
writeFileSync(WS + '/notes.txt', 'one\ntwo\nthree\nabs\n'); // restore baseline for clarity
await page.evaluate(async () => { await (window as any).__qc.openFsFile('/definitely/not/here.txt'); });
await page.waitForTimeout(700);
const failedOpen = await ed();
check.failedOpen = { openPath: failedOpen.openPath, mode: failedOpen.mode };

// Server-side: absolute-inside accepted, absolute-outside and escapes rejected.
const serverAbs = await page.evaluate(async (id) => {
  const put = async (path: string) => {
    const res = await fetch(`/session/${id}/fs/write`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ path, content: 'server-abs\n' }),
    });
    return { status: res.status, body: await res.json().catch(() => ({})) };
  };
  return {
    inside: await put('/tmp/opencode/edittest/notes.txt'),
    outside: await put('/etc/passwd'),
    escape: await put('../escape.txt'),
  };
}, created.id);
check.serverAbs = {
  insideStatus: serverAbs.inside.status,
  insidePath: serverAbs.inside.body.path,
  outsideStatus: serverAbs.outside.status,
  outsideError: serverAbs.outside.body.error,
  escapeStatus: serverAbs.escape.status,
  escapeError: serverAbs.escape.body.error,
  escapedFileCreated: existsSync('/tmp/opencode/escape.txt'),
  disk: readFileSync(WS + '/notes.txt', 'utf8'),
};

const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('session_created', created.status === 200 && !!created.id);
assert('opens_in_editor', openedTxt.mode === 'editor' && openedTxt.value === 'one\ntwo\n' && openedTxt.disabled === false && openedTxt.focused === true);
assert('toolbar_decluttered', openedTxt.removedControls === 0 && openedTxt.editBtnHidden === true && openedTxt.saveHidden === true);
assert('typing_dirty', typed.value === 'one\ntwo\nthree\n' && typed.dirty === true && typed.saveDisabled === false && typed.saveHidden === false && typed.dirtyBadgeHidden === false && typed.status!.includes('Unsaved'));
assert('gutter_updates', typed.gutter === '1\n2\n3\n4\n');
assert('undo_redo', undone.value !== typed.value && redone.value === typed.value);
assert('tab_indents', afterTab.value.length === beforeTab.length + 2 && afterUntab.value.length === beforeTab.length);
assert('ctrl_s_saves', saved.dirty === false && saved.saveHidden === true && check.saved.disk === 'one\ntwo\nthree\n');
assert('enter_keeps_indent', openedJs.mode === 'editor' && afterEnter.value === '  indented line\n  \nplain\n' && jsUndone.value === '  indented line\nplain\n');
assert('markdown_flow', openedMd.mode === 'markdown' && openedMd.editBtnHidden === false && openedMd.editBtnText === 'Edit'
  && mdEdited.dirty === true && mdPreview.html.includes('edited line') && mdPreview.dirty === true
  && check.markdown.disk === '# Title\n\nbody\nedited line\n' && mdAfterSave.dirty === false);
assert('absolute_path_opens_and_saves', check.absPath.openPath === 'notes.txt' && check.absPath.mode === 'editor'
  && check.absPath.disk === 'one\ntwo\nthree\nabs\n' && check.absPath.dirty === false);
assert('failed_open_clears_editor', failedOpen.openPath === null && failedOpen.mode === 'placeholder');
assert('server_absolute_policy', check.serverAbs.insideStatus === 200 && check.serverAbs.insidePath === 'notes.txt'
  && check.serverAbs.disk === 'server-abs\n'
  && check.serverAbs.outsideStatus === 400 && check.serverAbs.outsideError === 'absolute paths not allowed'
  && check.serverAbs.escapeStatus === 400 && check.serverAbs.escapeError === 'path escapes workspace'
  && check.serverAbs.escapedFileCreated === false);

check.deleted = await page.evaluate(async (id) => (await fetch(`/session/${id}`, { method: 'DELETE' })).status, created.id);

console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
const fails = Object.entries(check).filter(([k, v]) => k.startsWith('assert_') && v === 'FAIL');
if (fails.length || errs.length) { console.error('FAILED:', fails.map(f => f[0]).join(',')); process.exit(1); }
console.log('ALL CHECKS PASSED');
