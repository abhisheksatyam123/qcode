// Double-card UI: level-0 sessions card slides the drawer in from the left;
// level-1 files card opens the file manager (and toggles back to chat).
import { chromium } from 'playwright-core';

const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const THEME = process.argv[2] || 'opencode';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, switchTab, switchSession, openFsFile };\n';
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
    body: JSON.stringify({ provider: p.id, model: p.models[0].id, workspace: '/tmp/opencode/termtest', title: 'double-card-verify' }),
  });
  const data = await res.json();
  return { status: res.status, id: data.id };
});
const sid = created.id;
await page.evaluate(async (id) => {
  const q = (window as any).__qc;
  if (!q.state.openSessions.some((s: any) => s.id === id)) {
    q.state.openSessions.push({ id, title: 'double-card-verify', workspace: '/tmp/opencode/termtest', messages: [], generating: false, stream: null });
  }
  await q.switchSession(id);
}, sid);
await page.waitForTimeout(700);

const rectOf = (sel: string) => page.evaluate((s) => {
  const el = document.querySelector(s)!;
  const r = el.getBoundingClientRect();
  return { x: Math.round(r.x), y: Math.round(r.y), w: Math.round(r.width), right: Math.round(r.right) };
}, sel);

// Initial state: rail with two stacked cards, drawer closed (hidden under rail).
check.initial = await page.evaluate(() => {
  const rail = document.getElementById('card-rail')!.getBoundingClientRect();
  const s = document.getElementById('card-sessions-btn')!.getBoundingClientRect();
  const f = document.getElementById('card-files-btn')!.getBoundingClientRect();
  const sb = document.getElementById('sidebar')!;
  const main = document.getElementById('main-area')!.getBoundingClientRect();
  const labels = [...document.querySelectorAll('.rail-card')].map(el => {
    const label = el.querySelector('.rail-card-label') as HTMLElement;
    return { card: Math.round(el.getBoundingClientRect().width), labelFits: label.scrollWidth <= Math.round(el.getBoundingClientRect().width) };
  });
  return {
    railW: Math.round(rail.width),
    cardsStacked: Math.round(s.x) === Math.round(f.x) && f.y > s.y,
    drawerActive: sb.classList.contains('active'),
    drawerHidden: getComputedStyle(sb).visibility === 'hidden',
    mainX: Math.round(main.x),
    sessionsPreview: document.getElementById('card-sessions-count')?.textContent,
    cardExpanded: document.getElementById('card-sessions-btn')?.getAttribute('aria-expanded'),
    labels,
  };
});
await page.screenshot({ path: OUT + '/' + THEME + '-cards-closed.png' });

// Level-0 card: drawer slides in from the left.
await page.click('#card-sessions-btn');
await page.waitForTimeout(600);
check.drawerOpen = await page.evaluate(() => {
  const sb = document.getElementById('sidebar')!;
  const r = sb.getBoundingClientRect();
  const main = document.getElementById('main-area')!.getBoundingClientRect();
  const rail = document.getElementById('card-rail')!.getBoundingClientRect();
  return {
    active: sb.classList.contains('active'),
    x: Math.round(r.x),
    w: Math.round(r.width),
    railW: Math.round(rail.width),
    mainX: Math.round(main.x),
    expanded: document.getElementById('card-sessions-btn')?.getAttribute('aria-expanded'),
    cardOpenClass: document.getElementById('card-sessions-btn')?.classList.contains('open'),
  };
});
await page.screenshot({ path: OUT + '/' + THEME + '-cards-level0-open.png' });

// Close via the drawer's × button.
await page.click('#sidebar-close-btn');
await page.waitForTimeout(600);
check.drawerClosed = await page.evaluate(() => document.getElementById('sidebar')!.classList.contains('active'));

// Reopen via card, then close via card toggle.
await page.click('#card-sessions-btn');
await page.waitForTimeout(600);
await page.click('#card-sessions-btn');
await page.waitForTimeout(600);
check.cardToggles = await page.evaluate(() => !document.getElementById('sidebar')!.classList.contains('active'));

// Level-1 card: file manager opens (files view) with slide-in; card active.
await page.click('#card-files-btn');
await page.waitForTimeout(120);
check.filesEntering = await page.evaluate(() => document.getElementById('files-panel')?.classList.contains('panel-enter'));
await page.waitForTimeout(700);
check.filesOpen = await page.evaluate(() => ({
  panelVisible: !document.getElementById('files-panel')!.classList.contains('hidden'),
  cardActive: document.getElementById('card-files-btn')!.classList.contains('active'),
  editorTransformDone: getComputedStyle(document.getElementById('files-panel')!).transform === 'none',
}));
// Duplicate-free shell: no second nav/brand in the drawer, no extra Files title,
// and no empty editor toolbar while nothing is open.
check.clean = await page.evaluate(() => ({
  viewsGone: !document.getElementById('sidebar-views-section'),
  brandGone: !document.querySelector('#sidebar .sidebar-brand'),
  menuToggleGone: !document.getElementById('menu-toggle-btn'),
  filesTitleGone: !document.querySelector('#files-panel .side-tab-title'),
  toolbarHiddenEmpty: document.getElementById('fs-editor-toolbar')?.classList.contains('hidden') === true,
  placeholderText: document.querySelector('.fs-placeholder-text')?.textContent,
}));
await page.screenshot({ path: OUT + '/' + THEME + '-cards-level1-files-empty.png' });

// Open a file: editor toolbar appears; files card remains clean.
await page.evaluate(async () => { await (window as any).__qc.openFsFile('index.html'); });
await page.waitForTimeout(700);
check.fileOpen = await page.evaluate(() => ({
  path: document.getElementById('fs-editor-path')?.textContent,
  toolbarVisible: !document.getElementById('fs-editor-toolbar')!.classList.contains('hidden'),
}));
await page.screenshot({ path: OUT + '/' + THEME + '-cards-level1-files.png' });

// Terminal rail button switches views; chat rail button returns.
await page.click('#rail-terminal-btn');
await page.waitForFunction(() => !!document.querySelector('.xterm'), null, { timeout: 8000 }).catch(() => {});
check.terminalViaRail = await page.evaluate(() => ({
  xterm: !!document.querySelector('.xterm'),
  railActive: document.getElementById('rail-terminal-btn')!.classList.contains('active'),
}));
await page.click('#rail-chat-btn');
await page.waitForTimeout(500);
check.backToChat = await page.evaluate(() => ({
  mainVisible: !document.getElementById('main')!.classList.contains('hidden'),
  filesCardInactive: !document.getElementById('card-files-btn')!.classList.contains('active'),
}));

// Files card: first click opens Files; clicking again while in Files
// minimizes (collapses) the explorer tree but keeps the open file/editor;
// a third click expands the tree again.
await page.click('#card-files-btn');
await page.waitForTimeout(700);
const treeState = () => page.evaluate(() => {
  const q = (window as any).__qc;
  const explorer = document.getElementById('files-explorer')!;
  const browserPane = document.getElementById('fs-browser-pane')!.getBoundingClientRect();
  const editorPane = document.getElementById('fs-editor-pane')!.getBoundingClientRect();
  return {
    panelVisible: !document.getElementById('files-panel')!.classList.contains('hidden'),
    cardActive: document.getElementById('card-files-btn')!.classList.contains('active'),
    openPath: q.state.fsOpenPath,
    mode: q.state.fsViewMode,
    editorHidden: document.getElementById('fs-view-editor')!.classList.contains('hidden'),
    treeCollapsed: explorer.classList.contains('tree-collapsed'),
    browserW: Math.round(browserPane.width),
    editorW: Math.round(editorPane.width),
  };
});
check.filesOpened = await treeState();
await page.click('#card-files-btn');
await page.waitForTimeout(700);
check.filesCardMinimized = await treeState();
await page.screenshot({ path: OUT + '/' + THEME + '-cards-level1-minimized.png' });
await page.click('#card-files-btn');
await page.waitForTimeout(700);
check.filesCardKeepsFile = await treeState();

const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('initial_cards_closed', check.initial.railW === 60 && check.initial.cardsStacked && !check.initial.drawerActive && check.initial.drawerHidden && check.initial.mainX === 60);
assert('labels_fit', check.initial.labels.every((l: any) => l.labelFits));
assert('drawer_slides_open', check.drawerOpen.active && check.drawerOpen.x === check.drawerOpen.railW && check.drawerOpen.w === 276 && check.drawerOpen.mainX === 60 + 276 && check.drawerOpen.expanded === 'true' && check.drawerOpen.cardOpenClass);
assert('close_and_toggle', check.drawerClosed === false && check.cardToggles === true);
assert('files_card_opens_manager', check.filesOpen.panelVisible && check.filesOpen.cardActive && check.filesEntering === true);
assert('no_duplicates', check.clean.viewsGone && check.clean.brandGone && check.clean.menuToggleGone && check.clean.filesTitleGone && check.clean.toolbarHiddenEmpty);
assert('file_open_toolbar', check.fileOpen.path === 'index.html' && check.fileOpen.toolbarVisible === true);
assert('rail_terminal_chat', check.terminalViaRail.xterm && check.backToChat.mainVisible && check.backToChat.filesCardInactive);
assert('files_card_keeps_open_file', check.filesCardKeepsFile.panelVisible && check.filesCardKeepsFile.cardActive
  && check.filesCardKeepsFile.openPath === 'index.html' && check.filesCardKeepsFile.editorHidden === false
  && check.filesCardKeepsFile.treeCollapsed === false);
assert('files_card_minimizes_explorer', check.filesOpened.treeCollapsed === false && check.filesOpened.browserW > 0
  && check.filesCardMinimized.panelVisible && check.filesCardMinimized.treeCollapsed === true
  && check.filesCardMinimized.browserW === 0 && check.filesCardMinimized.editorW > check.filesOpened.editorW + 100
  && check.filesCardMinimized.openPath === 'index.html' && check.filesCardMinimized.mode === 'editor'
  && check.filesCardMinimized.editorHidden === false);

// Mobile viewport: drawer overlays with scrim; rail stays.
await page.setViewportSize({ width: 390, height: 844 });
await page.waitForTimeout(600);
await page.click('#card-sessions-btn');
await page.waitForTimeout(700);
check.mobile = await page.evaluate(() => {
  const sb = document.getElementById('sidebar')!;
  const r = sb.getBoundingClientRect();
  const rail = document.getElementById('card-rail')!.getBoundingClientRect();
  return {
    drawerX: Math.round(r.x),
    drawerW: Math.round(r.width),
    railVisible: rail.width > 0 && rail.right > 0,
    overlayActive: document.getElementById('sidebar-overlay')!.classList.contains('active'),
  };
});
await page.screenshot({ path: OUT + '/' + THEME + '-cards-mobile-drawer.png' });
assert('mobile_drawer', check.mobile.drawerX === 0 && check.mobile.overlayActive && check.mobile.railVisible);

check.deleted = await page.evaluate(async (id) => {
  const r = await fetch(`/session/${id}`, { method: 'DELETE' });
  return r.status;
}, sid);

console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
const fails = Object.entries(check).filter(([k, v]) => k.startsWith('assert_') && v === 'FAIL');
if (fails.length || errs.length) { console.error('FAILED:', fails.map(f => f[0]).join(',')); process.exit(1); }
console.log('ALL CHECKS PASSED');
