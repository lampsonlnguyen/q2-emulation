// The emulator page in Chromium, as a visitor uses it. Usage: NODE_PATH=... node browser.cjs update.tar
const {chromium} = require('playwright'), http = require('node:http'), fs = require('node:fs'), path = require('node:path'), assert = require('node:assert/strict');
const root = path.join(__dirname, '../..'), types = {'.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.wasm': 'application/wasm', '.png': 'image/png'};
const server = http.createServer((q, r) => { const f = path.join(root, decodeURIComponent(new URL(q.url, 'http://x').pathname).replace(/\/$/, '/index.html')); fs.readFile(f, (e, d) => { r.writeHead(e ? 404 : 200, {'content-type': types[path.extname(f)] || 'application/octet-stream'}); r.end(d); }); });
(async () => {
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const browser = await chromium.launch({executablePath: process.env.Q2_CHROME || undefined}), page = await browser.newPage(); let failure; page.on('pageerror', e => failure = e);
  await page.goto(`http://127.0.0.1:${server.address().port}/runtime/`);
  const booted = () => page.waitForFunction(() => document.getElementById('lcd').dataset.booted === 'true', null, {timeout: 60000, polling: 20});
  let t = Date.now(); await page.locator('#firmware').setInputFiles(path.resolve(process.argv[2])); // chosen: checked, saved and started
  await booted(); console.log('file to first picture', Date.now() - t, 'ms');
  await page.waitForTimeout(6000);
  const react = id => page.evaluate(async id => { const c = document.getElementById('screen'), x = c.getContext('2d'), look = () => { const d = new Uint32Array(x.getImageData(0, 0, c.width, c.height).data.buffer); let h = 0; for (const v of d) h = Math.imul(h ^ v, 16777619); return h; }, was = look(), at = performance.now(); document.getElementById(id).click(); while (look() === was) { if (performance.now() - at > 5000) return -1; await new Promise(r => setTimeout(r, 4)); } return Math.round(performance.now() - at); }, id);
  for (const id of ['wheel-down', 'wheel-up', 'wheel-down']) { const ms = await react(id); console.log('wheel to screen', ms, 'ms'); assert.ok(ms > 0 && ms < 1500, 'the wheel did not move the screen in time'); await page.waitForTimeout(500); }
  t = Date.now(); await page.locator('#reset').click(); await page.waitForFunction(() => document.getElementById('lcd').dataset.booted !== 'true', null, {polling: 10}); await booted(); console.log('restart', Date.now() - t, 'ms');
  await page.locator('#stop').click(); await page.waitForFunction(() => /Switched off/.test(document.getElementById('status').textContent));
  await page.reload(); await page.waitForFunction(() => !document.getElementById('start').disabled); // remembered
  t = Date.now(); await page.locator('#start').click(); await booted(); console.log('boot from the saved copy', Date.now() - t, 'ms');
  if (failure) throw failure;
  await browser.close(); server.close(); console.log('Q2 page checks passed');
})().catch(e => { console.error(e); process.exit(1); });
