// The way from a program on the Q2, by the stand-in libcurl and /dev/q2net, to fetch(). Needs clang, ld.lld and
// a firmware (for its C library). Usage: node net.mjs update.tar
import fs from 'node:fs'; import os from 'node:os'; import path from 'node:path'; import assert from 'node:assert/strict'; import {execFileSync} from 'node:child_process';
import {Q2Core} from '../../runtime/core.js'; import {Net, allowed, memoryStore} from '../../runtime/net.js';
const here = import.meta.dirname, dir = fs.mkdtempSync(path.join(os.tmpdir(), 'q2net-')), run = (...a) => execFileSync(a[0], a.slice(1), {cwd: dir, stdio: 'inherit'});
const cc = ['clang', '--target=mipsel-linux-gnu', '-march=mips32r2', '-mabi=32', '-mfp64', '-mnan=2008', '-mabs=2008', '-O1', '-fPIC', '-ffreestanding', '-fno-stack-protector'];
const lib = path.join(here, '../../runtime/libcurl-q2.so');
fs.writeFileSync(path.join(dir, 'c.c'), 'void *stdout;\n' + ['printf', 'strcmp', 'usleep', 'setvbuf', '_exit', 'memset'].map(f => 'void ' + f + '(void){}').join('\n')); // only names, to link with
run(...cc, '-fno-builtin', '-w', '-c', 'c.c', '-o', 'c.o'); run('ld.lld', '-m', 'elf32ltsmip', '-shared', '-soname', 'libc.so.6', '--hash-style=sysv', 'c.o', '-o', 'libc.so');
run(...cc, '-c', path.join(here, 'nettest.c'), '-o', 't.o');
run('ld.lld', '-m', 'elf32ltsmip', '-pie', '-e', '__start', '--dynamic-linker', '/lib/ld-linux-mipsn8.so.1', '--hash-style=sysv', 't.o', lib, 'libc.so', '--allow-shlib-undefined', '-o', 't');
const tar = fs.readFileSync(process.argv[2]), image = tar.subarray(tar.indexOf('hsqs', 0, 'latin1')), read = f => new Uint8Array(fs.readFileSync(f));
const big = Uint8Array.from({length: 3000000}, (_, i) => i * 7 >> 3), sum = b => { let s = 0; for (const c of b) s = Math.imul(s, 31) + c >>> 0; return s.toString(16).padStart(8, '0'); };
const lines = [], asked = [], dropped = [], aborted = []; let q, net, over = false;
const json = (v, status = 200) => new Response(JSON.stringify(v), {status, headers: {'content-type': 'application/json'}});
async function fetched(url, o) {
  asked.push(url); const u = new URL(url), h = Object.fromEntries(o.headers || []);
  assert.equal(o.credentials, 'omit');
  if (u.hostname === 'api.github.com') return u.pathname.includes('/app/') ? json({tag_name: 'v1.2'}) : u.pathname.includes('/none/') ? json({}, 404) : json({}, 403);
  if (u.hostname.startsWith('nocors')) throw TypeError('Failed to fetch');
  if (u.pathname === '/json') return json({q: u.searchParams.get('q')});
  if (u.pathname === '/post') { assert.deepEqual(h, {'Content-Type': 'application/json', 'X-Key': '5'}); assert.equal(u.protocol, 'https:'); return new Response(o.method + ' ' + new TextDecoder().decode(o.body).replaceAll('\n', '|')); }
  if (u.pathname === '/big') { const from = Number(/^bytes=(\d+)-$/.exec(h.Range)?.[1] || 0), b = big.subarray(from); return new Response(b, {status: from ? 206 : 200, headers: {'content-length': b.length}}); }
  if (u.pathname === '/slow') return new Promise((_, no) => o.signal.addEventListener('abort', () => { aborted.push(url); no(Error('aborted')); }));
  if (u.pathname === '/broken') return new Response(new ReadableStream({start(c) { c.enqueue(new Uint8Array(10)); setTimeout(() => c.error(Error('cut off')), 50); }}));
  return new Response('nothing', {status: 404});
}
q = await Q2Core.create(read(path.join(here, '../../runtime/q2core.wasm')), {log: s => { lines.push(s); if (s === 'NT end') over = true; }, audio() {}, event() {}, net: (id, b) => net.request(id, b)});
net = new Net({store: memoryStore(), fetch: fetched, log: s => lines.push(s), answer: (...a) => q.answer(...a), dropFile: id => dropped.push(id), askFile: ({id, name}) => setTimeout(() => net.file(id, name === 'app.zip' ? big : null), 100)});
q.boot(image, [], [], {libcurl: read(lib)}); q.put('/release/bin/demo', read(path.join(dir, 't')), 0o755);
for (const end = performance.now() + 60000; !over && performance.now() < end;) { const w = q.run(8); await new Promise(r => setTimeout(r, Math.min(Math.max(w, 0), 5))); }
const said = {}; for (const l of lines) { const m = /^NT (\w+) (.*)$/.exec(l); if (m) said[m[1]] = m[2]; }
assert.ok(over, 'the program did not finish\n' + lines.slice(-40).join('\n'));
const is = (what, ...parts) => { for (const p of parts) assert.ok((' ' + said[what] + ' ').includes(' ' + p + ' '), what + ': wanted ' + p + ', got ' + said[what] + '\n' + lines.slice(-30).join('\n')); };
const all = ['r=0', 'code=200', 'n=3000000', 'sum=' + sum(big), 'len=3000000', 'total=3000000'];
is('get', 'r=0', 'code=200', 'type=application/json', 'heads=1', 'ticked=1', 'text={"q":"a b"}'); is('post', 'r=0', 'text=POST {"a":1}||end');
is('big', ...all); is('resume', 'r=0', 'code=206', 'n=1000', 'sum=' + sum(big.subarray(2999000))); is('file', ...all); is('refused', 'r=7');
is('latest', 'r=0', 'code=302', 'to=https://github.com/o/app/releases/tag/v1.2'); is('norelease', 'r=0', 'code=404', 'to=-'); is('busy', 'r=0', 'code=403');
is('failonerror', 'r=22', 'code=404'); is('missing', 'r=0', 'code=404', 'text=nothing'); is('down', 'r=7', 'code=0');
for (const k of ['local', 'local2', 'scheme']) is(k, 'r=3'); is('timeout', 'r=28'); is('cancel', 'r=42'); is('stopped', 'r=23'); is('broken', 'n=10', 'r=56'); is('escape', 'a%20b%2F%C3%A9');

assert.equal(aborted.length, 2, 'a request nobody waits for must be stopped'); assert.ok(!asked.some(u => /192|localhost|file:/.test(u)));
for (const bad of ['http://10.0.0.1/', 'https://[::1]/', 'https://router/', 'https://nas.local/', 'https://2130706433/', 'https://0x7f.1/', 'https://a:b@x.com/', 'ftp://x.com/']) assert.equal(allowed(bad), null, bad);
fs.rmSync(dir, {recursive: true}); console.log('Q2 internet checks passed'); process.exit(0);
