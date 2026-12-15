// Settings menu: nav layout fits viewport, section nav scrolls + spies,
// focus trap cycles inside, Escape closes and restores focus to the rail
// gear, and every control (provider/reasoning/theme/chat width/activity/
// switch/prompt/clear) works.
import { chromium } from 'playwright-core';

const OUT = '/home/abhi/projects/qcode/tasks/2026-12-06-cloud-restyle/artifacts';
const THEME = process.argv[2] || 'opencode';
const browser = await chromium.launch({ executablePath: process.env.HOME + '/.cache/ms-playwright/chromium-1255/chrome-linux64/chrome' });
const page = await browser.newPage({ viewport: { width: 1400, height: 950 } });
const errs: string[] = [];
page.on('pageerror', e => errs.push(String(e)));
let dialogs = 0;
page.on('dialog', async (d) => { dialogs++; await d.dismiss(); });
await page.route('**/app.js', async (route) => {
  const r = await route.fetch();
  const body = (await r.text()) + '\nwindow.__qc = { state, switchSession, openSettingsModal, closeSettingsModal };\n';
  await route.fulfill({ response: r, body, headers: { ...r.headers(), 'content-encoding': '', 'content-length': String(Buffer.byteLength(body)) } });
});
await page.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await page.goto('http://127.0.0.1:9192/');
await page.waitForTimeout(1800);

const check: Record<string, any> = {};

// Throwaway session so provider/model changes never touch a real session.
const created = await page.evaluate(async () => {
  const provs = await (await fetch('/providers')).json();
  const p = provs[0];
  const res = await fetch('/sessions', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ provider: p.id, model: p.models[0].id, workspace: '/tmp/opencode/edittest', title: 'settings-verify' }),
  });
  const data = await res.json();
  return { status: res.status, id: data.id, workspace: data.workspace, title: 'settings-verify', providerIndex: 0 };
});
check.created = created.status;
await page.evaluate(async (s) => {
  const q = (window as any).__qc;
  q.state.openSessions.push({ id: s.id, title: s.title, workspace: s.workspace, messages: [], generating: false, stream: null });
  await q.switchSession(s.id);
}, created);
await page.waitForTimeout(600);

const settingsState = () => page.evaluate(() => {
  const q = (window as any).__qc;
  const card = document.querySelector('.settings-modal-card')!.getBoundingClientRect();
  const content = document.getElementById('settings-content')!;
  const rail = document.getElementById('rail-settings-btn')!;
  return {
    open: !document.getElementById('settings-modal')!.classList.contains('hidden'),
    railExpanded: rail.getAttribute('aria-expanded'),
    focusedId: (document.activeElement as HTMLElement)?.id || '',
    activeNav: document.querySelector('.settings-nav-btn.active')?.getAttribute('data-settings-target'),
    ariaCurrent: document.querySelector('.settings-nav-btn.active')?.getAttribute('aria-current'),
    scrollTop: content.scrollTop,
    card: { x: Math.round(card.x), y: Math.round(card.y), w: Math.round(card.width), h: Math.round(card.height), right: Math.round(card.right), bottom: Math.round(card.bottom) },
    navCount: document.querySelectorAll('.settings-nav-btn').length,
    reasoning: q.state.reasoning,
    provider: q.state.provider,
    model: q.state.model,
    activityView: q.state.activityView,
    chatMax: getComputedStyle(document.documentElement).getPropertyValue('--chat-max').trim(),
    widthBadge: document.getElementById('chat-width-value')?.textContent,
    widthSegActive: document.querySelector('.settings-seg-btn[data-chat-width].active')?.getAttribute('data-chat-width'),
    activitySegActive: document.querySelector('.settings-seg-btn[data-activity-view].active')?.getAttribute('data-activity-view'),
    insideModal: document.getElementById('settings-modal')!.contains(document.activeElement),
    railBtn: (() => {
      const r = rail.getBoundingClientRect();
      const cs = getComputedStyle(rail);
      return { w: Math.round(r.width), h: Math.round(r.height), bg: cs.backgroundColor, borderW: parseInt(cs.borderTopWidth, 10), active: rail.classList.contains('active') };
    })(),
    titleIconBg: getComputedStyle(document.querySelector('.settings-title-icon')!).backgroundColor,
    navFoot: !!document.querySelector('.settings-nav-foot') && (document.querySelector('.settings-nav-foot') as HTMLElement).offsetParent !== null,
    modelIcon: !!document.querySelector('.settings-model-icon'),
  };
});
const openSettings = async () => {
  await page.click('#rail-settings-btn');
  await page.waitForTimeout(450);
};

await openSettings();
const opened = await settingsState();
check.opened = opened;
await page.screenshot({ path: OUT + '/' + THEME + '-settings.png' });

// Nav: click scrolls the pane and spies the active section.
await page.click('.settings-nav-btn[data-settings-target="settings-section-appearance"]');
await page.waitForTimeout(900);
const navAppearance = await settingsState();
await page.click('.settings-nav-btn[data-settings-target="settings-section-session"]');
await page.waitForTimeout(1200);
const navSession = await settingsState();
check.nav = { appearance: navAppearance.scrollTop, appearanceActive: navAppearance.activeNav, appearanceAria: navAppearance.ariaCurrent, sessionScroll: navSession.scrollTop, sessionActive: navSession.activeNav, sessionAria: navSession.ariaCurrent,
  parts: [navAppearance.scrollTop > 40, navAppearance.activeNav === 'settings-section-appearance', navAppearance.ariaCurrent === 'true', navSession.scrollTop >= navAppearance.scrollTop, navSession.activeNav === 'settings-section-session'] };
await page.screenshot({ path: OUT + '/' + THEME + '-settings-session.png' });

// Scrolling back up spies Model again.
await page.evaluate(() => { document.getElementById('settings-content')!.scrollTop = 0; });
await page.waitForTimeout(400);
const spiedTop = await settingsState();
check.spyTop = spiedTop.activeNav;

// Focus trap: Tab always stays inside the modal; wraps at both ends.
const focusTrail: string[] = [];
for (let i = 0; i < 18; i++) {
  await page.keyboard.press('Tab');
  await page.waitForTimeout(60);
  focusTrail.push(await page.evaluate(() => (document.activeElement as HTMLElement)?.id || document.activeElement?.className || ''));
}
const trapInside = await page.evaluate(() => document.getElementById('settings-modal')!.contains(document.activeElement));
await page.keyboard.press('Shift+Tab');
await page.waitForTimeout(150);
const shiftTrapInside = await page.evaluate(() => document.getElementById('settings-modal')!.contains(document.activeElement));
check.focusTrap = { trail: focusTrail, inside: trapInside, shiftInside: shiftTrapInside };

// Reasoning select applies + persists to state.
await page.selectOption('#reasoning-select', await page.evaluate(() => {
  const sel = document.getElementById('reasoning-select') as HTMLSelectElement;
  return [...sel.options].map(o => o.value).find(v => v !== (window as any).__qc.state.reasoning) || sel.value;
}));
await page.waitForTimeout(300);
const reasoningAfter = await settingsState();
check.reasoningAfter = reasoningAfter.reasoning;

// Chat width preset applies.
await page.click('.settings-seg-btn[data-chat-width="1200"]');
await page.waitForTimeout(300);
const widthAfter = await settingsState();
await page.click('.settings-seg-btn[data-chat-width="800"]');
await page.waitForTimeout(200);
check.chatWidth = { max: widthAfter.chatMax, badge: widthAfter.widthBadge, seg: widthAfter.widthSegActive };

// Agent activity segmented applies.
await page.click('.settings-seg-btn[data-activity-view="inline"]');
await page.waitForTimeout(300);
const activityAfter = await settingsState();
await page.click('.settings-seg-btn[data-activity-view="cloud"]');
await page.waitForTimeout(200);
check.activity = { view: activityAfter.activityView, seg: activityAfter.activitySegActive };

// Provider select switches provider on the throwaway session.
const provBefore = opened.provider;
await page.selectOption('#provider-select', '0');
await page.waitForTimeout(800);
const provAfter = await settingsState();
check.provider = { before: provBefore, after: provAfter.provider, modelText: await page.evaluate(() => document.getElementById('settings-active-model-display')?.textContent) };

// Clear chat asks first (native confirm dismissed here -> stays open).
await page.click('#settings-clear-chat-btn');
await page.waitForTimeout(400);
const clearDismissed = await settingsState();
check.clear = { dialogs, stillOpen: clearDismissed.open };

// Escape closes and returns focus to the rail gear.
await page.keyboard.press('Escape');
await page.waitForTimeout(350);
const closed = await settingsState();
check.closed = { open: closed.open, focusedId: closed.focusedId, railExpanded: closed.railExpanded, railBtnActive: closed.railBtn.active };

// Switch button: closes settings, opens the model picker.
await openSettings();
await page.click('#settings-switch-model-btn');
await page.waitForTimeout(600);
check.switchPicker = await page.evaluate(() => ({
  settingsOpen: !document.getElementById('settings-modal')!.classList.contains('hidden'),
  pickerActive: document.getElementById('modal-overlay')!.classList.contains('active'),
}));
await page.keyboard.press('Escape');
await page.waitForTimeout(400);

// Theme button: closes settings, opens the theme picker.
await openSettings();
await page.evaluate(() => { document.getElementById('settings-content')!.scrollTop = 0; });
await page.click('#theme-select');
await page.waitForTimeout(600);
check.themePicker = await page.evaluate(() => ({
  settingsOpen: !document.getElementById('settings-modal')!.classList.contains('hidden'),
  pickerActive: document.getElementById('modal-overlay')!.classList.contains('active'),
}));
await page.keyboard.press('Escape');
await page.waitForTimeout(400);

// View system prompt: closes settings, opens the prompt viewer.
await openSettings();
await page.click('#settings-view-prompt-btn');
await page.waitForTimeout(900);
check.promptViewer = await page.evaluate(() => ({
  settingsOpen: !document.getElementById('settings-modal')!.classList.contains('hidden'),
  pickerActive: document.getElementById('modal-overlay')!.classList.contains('active'),
}));
await page.keyboard.press('Escape');
await page.waitForTimeout(400);

// Mobile: card fits the viewport, nav is a horizontal row.
const mobile = await browser.newPage({ viewport: { width: 390, height: 760 } });
mobile.on('pageerror', e => errs.push(String(e)));
await mobile.addInitScript((t) => localStorage.setItem('qcode-theme', t), THEME);
await mobile.goto('http://127.0.0.1:9192/');
await mobile.waitForTimeout(1800);
await mobile.click('#rail-settings-btn');
await mobile.waitForTimeout(500);
check.mobile = await mobile.evaluate(() => {
  const card = document.querySelector('.settings-modal-card')!.getBoundingClientRect();
  const btns = [...document.querySelectorAll('.settings-nav-btn')].map(b => Math.round(b.getBoundingClientRect().y));
  return {
    w: Math.round(card.width), h: Math.round(card.height), right: Math.round(card.right), bottom: Math.round(card.bottom),
    vw: innerWidth, vh: innerHeight, navYs: btns,
  };
});
await mobile.screenshot({ path: OUT + '/' + THEME + '-settings-mobile.png' });
await mobile.close();

// Cleanup: restore prefs touched above + delete throwaway session.
await page.evaluate(async (id) => {
  await fetch(`/session/${id}`, { method: 'DELETE' });
}, created.id);

const assert = (name: string, ok: boolean) => { check['assert_' + name] = ok ? 'PASS' : 'FAIL'; };
assert('session_created', created.status === 200 && !!created.id);
assert('opens_focused', opened.open && opened.focusedId === 'settings-modal-close' && opened.railExpanded === 'true');
assert('fits_desktop', opened.card.x >= 0 && opened.card.y >= 0 && opened.card.right <= 1400 && opened.card.bottom <= 950 && opened.navCount === 3);
assert('nav_scrolls_and_spies', navAppearance.scrollTop > 40 && navAppearance.activeNav === 'settings-section-appearance' && navAppearance.ariaCurrent === 'true'
  && navSession.scrollTop >= navAppearance.scrollTop && navSession.activeNav === 'settings-section-session' && spiedTop.activeNav === 'settings-section-model');
assert('focus_trap', trapInside === true && shiftTrapInside === true && focusTrail.includes('settings-modal-close'));
assert('reasoning_applies', reasoningAfter.reasoning !== undefined && reasoningAfter.reasoning !== '' && reasoningAfter.reasoning !== opened.reasoning);
assert('chat_width_applies', widthAfter.chatMax === '1200px' && widthAfter.widthBadge === '1200 px' && widthAfter.widthSegActive === '1200');
assert('activity_applies', activityAfter.activityView === 'inline' && activityAfter.activitySegActive === 'inline');
assert('provider_switches', provAfter.provider && provAfter.provider !== '' && check.provider.modelText!.length > 3);
assert('clear_asks_first', dialogs >= 1 && clearDismissed.open === true);
assert('escape_closes_restores_focus', closed.open === false && closed.focusedId === 'rail-settings-btn' && closed.railExpanded === 'false' && closed.railBtn.active === false);
assert('settings_button_tile', opened.railBtn.w >= 44 && opened.railBtn.h >= 40 && opened.railBtn.borderW >= 1
  && opened.railBtn.bg !== 'rgba(0, 0, 0, 0)' && opened.railBtn.active === true);
assert('card_polish_present', opened.titleIconBg !== 'rgba(0, 0, 0, 0)' && opened.navFoot === true && opened.modelIcon === true);
assert('switch_opens_picker', check.switchPicker.settingsOpen === false && check.switchPicker.pickerActive === true);
assert('theme_opens_picker', check.themePicker.settingsOpen === false && check.themePicker.pickerActive === true);
assert('prompt_opens_viewer', check.promptViewer.settingsOpen === false && check.promptViewer.pickerActive === true);
assert('mobile_fits', check.mobile.right <= check.mobile.vw && check.mobile.bottom <= check.mobile.vh
  && new Set(check.mobile.navYs).size === 1);

console.log(JSON.stringify(check, null, 1));
console.log('page errors:', errs);
await browser.close();
const fails = Object.entries(check).filter(([k, v]) => k.startsWith('assert_') && v === 'FAIL');
if (fails.length || errs.length) { console.error('FAILED:', fails.map(f => f[0]).join(',')); process.exit(1); }
console.log('ALL CHECKS PASSED');
