// Usage: NODE_PATH=/home/abhi/tmp/e2e/node_modules node probe.js <url> <screenshot.png>
const { chromium } = require('playwright');
(async () => {
  const [url, shot] = [process.argv[2], process.argv[3]];
  const browser = await chromium.launch({
    executablePath: '/home/abhi/.cache/ms-playwright/chromium_headless_shell-1194/chrome-linux/headless_shell',
    args: ['--no-sandbox'],
  });
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } });
  const pageErrors = [], consoleErrors = [], failedRequests = [];
  page.on('pageerror', e => pageErrors.push(String(e && e.message || e)));
  page.on('console', m => { if (m.type() === 'error') consoleErrors.push(m.text()); });
  page.on('requestfailed', r => failedRequests.push(r.url() + ' ' + (r.failure() && r.failure().errorText)));
  const resp = await page.goto(url, { waitUntil: 'load', timeout: 20000 });
  let visible = false, visErr = null;
  try {
    await page.locator('#input-area').waitFor({ state: 'visible', timeout: 10000 });
    visible = true;
  } catch (e) { visErr = String(e.message).split('\n')[0]; }
  await page.waitForTimeout(1000);
  await page.screenshot({ path: shot, fullPage: false });
  const result = {
    status: resp && resp.status(), inputAreaVisible: visible, visibleError: visErr,
    pageErrors, consoleErrors, failedRequests,
  };
  console.log(JSON.stringify(result, null, 2));
  await browser.close();
  process.exitCode = (pageErrors.length || consoleErrors.length || !visible || result.status !== 200) ? 1 : 0;
})().catch(e => { console.error('PROBE FAILED', e); process.exit(2); });
