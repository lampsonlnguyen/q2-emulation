// Boots a real firmware in Node and uses it: the first picture must come soon, the wheel must move the
// screen, and settings must survive a restart. Usage: node firmware.mjs update.tar
import fs from 'node:fs'; import assert from 'node:assert/strict'; import path from 'node:path';
import {Q2Core} from '../../runtime/core.js'; import {keyEvents, wheelReports} from '../../runtime/hardware.js';
const LIMIT = {boot: 15000, wheel: 1000}; // ms; a build machine is slow and noisy: here about 1500 and 100
const tar = fs.readFileSync(process.argv[2]), at = tar.indexOf('hsqs', 0, 'latin1'); assert.ok(at > 0, 'no SquashFS in ' + process.argv[2]);
const image = tar.subarray(at), wasm = fs.readFileSync(path.join(import.meta.dirname, '../../runtime/q2core.wasm')), sleep = ms => new Promise(r => setTimeout(r, ms));
async function start(card, settings) {
  const m = {log: [], drawn: 0}, t = performance.now();
  m.q = await Q2Core.create(wasm, {log: s => m.log.push(s), audio() {}, event(kind, a) { if (kind === 2) m.drawn = performance.now() - t; if (kind === 1) throw Error('demo ended, status ' + a + '\n' + m.log.slice(-20).join('\n')); }});
  m.q.boot(image, card, settings);
  m.run = async (ms, until) => { const end = performance.now() + ms; let frames = 0; while (performance.now() < end) { const w = m.q.run(8); if (m.q.frame()) { frames++; if (until === 'frame') return frames; } if (until === 'drawn' && m.drawn) return 1; if (w > 0) await sleep(Math.min(w, 5)); } return frames; };
  assert.ok(await m.run(LIMIT.boot, 'drawn'), 'no picture within ' + LIMIT.boot + ' ms\n' + m.log.slice(-20).join('\n'));
  await m.run(6500); return m;
}
let m = await start([{name: 'Music/readme.txt', bytes: new TextEncoder().encode('hello')}], []);
console.log('first picture', Math.round(m.drawn), 'ms');
let position = 100;
async function wheel(n) { const t = performance.now(), r = wheelReports(n, position); position = r.position; let seen = 0; for (const e of r.reports) { m.q.input(3, e); if (await m.run(12) && !seen) seen = performance.now() - t; } if (!seen && await m.run(LIMIT.wheel, 'frame')) seen = performance.now() - t; return seen; }
for (const n of [1, -1, 1]) { const ms = await wheel(n); console.log('wheel to screen', Math.round(ms), 'ms'); assert.ok(ms && ms < LIMIT.wheel, 'the wheel did not move the screen'); await m.run(500); }
m.q.input(1, keyEvents('centre', true)); await m.run(125); m.q.input(1, keyEvents('centre', false)); await m.run(3000);
const settings = m.q.snapshot('/mnt/data'); assert.ok(settings.some(f => f.name === 'config.ini'), 'the firmware wrote no config.ini');
const card = m.q.snapshot('/mnt/mmc'); assert.deepEqual(card.filter(f => f.name.startsWith('Music')).map(f => f.name), ['Music/readme.txt']);
const s = m.q.stats(); console.log(Math.round(s.instructions / 1e6) + 'M instructions, ' + (100 * s.interpreted / s.instructions).toFixed(1) + '% interpreted, ' + s.regions + ' regions compiled');
assert.ok(s.interpreted < s.instructions * .3, 'most code should be compiled');
// The same card too: Q2 Pod 2.0.7 crashes when its settings name a ratings file that the card lacks.
m = await start(card, settings); console.log('restart with saved settings', Math.round(m.drawn), 'ms');
console.log('Q2 firmware checks passed'); process.exit(0);
