// Runs the Q2 core off the page's own thread. Messages in: boot, input, audio, save, file. Out: see post() calls.
import {Q2Core} from './core.js?v=10';
import {Net} from './net.js?v=10';
let core = null, net = null, audioOn = false, stopped = false, busy = 0, frames = 0, statsAt = 0, drawnAt = 0, last = null, saved = {3: 0, 4: 0};
const post = (type, data = {}, transfer = []) => self.postMessage({type, ...data}, transfer);
const lines = []; let linesTimer = 0;
function log(text) { // in batches: the firmware can write a great deal
  if (lines.length < 400) lines.push(text);
  if (!linesTimer) linesTimer = setTimeout(() => { linesTimer = 0; post('log', {lines: lines.splice(0)}); }, 200);
}
const channel = new MessageChannel(); let timer = 0;
channel.port1.onmessage = () => step();
function later(ms) { // 0: as soon as waiting messages have been seen
  clearTimeout(timer); timer = 0;
  // A worker's timer can be 4 ms late. While pictures are moving, the end of a wait goes round the message
  // queue instead, so they stay even; otherwise a little lateness is better than a busy processor.
  const moving = performance.now() - drawnAt < 250;
  if (ms < (moving ? 5 : 0.5)) channel.port2.postMessage(0); else timer = setTimeout(step, moving ? ms - 4 : ms);
}
function step() {
  if (stopped || !core) return;
  const start = performance.now();
  const wait = core.run(8);
  const pixels = core.frame();
  if (pixels) { const copy = pixels.slice(); frames++; drawnAt = performance.now(); post('frame', {pixels: copy.buffer}, [copy.buffer]); }
  const now = performance.now(); busy += now - start;
  if (now - statsAt >= 1000) {
    const s = core.stats(), dt = now - statsAt;
    if (last) post('stats', {fps: frames * 1000 / dt, load: Math.min(1, busy / dt), mips: (s.instructions - last.instructions) / dt / 1000, usedKb: s.usedKb, memory: s.memory, regions: s.regions});
    last = s; statsAt = now; busy = 0; frames = 0;
  }
  if (!stopped) later(wait > 0 ? Math.min(wait, 500) : 0);
}
function save(force) { // only what has changed; force: also when nothing has
  const out = {};
  for (const [dev, key, path] of [[3, 'sd', '/mnt/mmc'], [4, 'settings', '/mnt/data']]) {
    const n = core.x.q2_changes(dev);
    if (force || n !== saved[dev]) { out[key] = core.snapshot(path); saved[dev] = n; }
  }
  return out;
}
self.onmessage = async ({data: m}) => {
  try {
    switch (m.type) {
      case 'boot': {
        const get = async name => { const a = await fetch(new URL(name + '?v=' + m.version, import.meta.url)); if (!a.ok) throw Error(name + ' could not be loaded'); return a.arrayBuffer(); };
        const [wasm, libcurl] = await Promise.all([get('q2core.wasm'), m.internet ? get('libcurl-q2.so') : null]);
        if (m.internet) net = new Net({log, answer: (...a) => { const r = core.answer(...a); later(0); return r; }, askFile: f => post('need-file', f), dropFile: id => post('drop-file', {id})});
        core = await Q2Core.create(wasm, {
          log, net: (id, bytes) => net?.request(id, bytes), audio: pcm => audioOn && post('audio', {pcm: pcm.buffer}, [pcm.buffer]),
          event: (kind, a) => {
            const name = {1: 'ended', 2: 'drawn', 3: 'reboot', 4: 'off'}[kind];
            if (name === 'reboot' || name === 'off') stopped = true;
            setTimeout(() => post('event', {name, status: a}), 0);
          }});
        audioOn = m.audio; core.boot(new Uint8Array(m.firmware), m.sd, m.settings, {audio: audioOn, libcurl: libcurl && new Uint8Array(libcurl)});
        m.sd = m.settings = m.firmware = null;
        saved = {3: core.x.q2_changes(3), 4: core.x.q2_changes(4)}; statsAt = performance.now(); post('started'); later(0); break;
      }
      case 'input': if (core) { core.input(m.device, m.events); later(0); } break;
      case 'audio': audioOn = m.on; core?.x.q2_audio(m.on ? 1 : 0); break;
      case 'save': post('saved', {id: m.id, ...(core ? save(m.force) : {})}); break;
      case 'file': net?.file(m.id, m.bytes ? new Uint8Array(m.bytes) : null); break;
      case 'processes': core?.x.q2_ps(); break;
    }
  } catch (e) { post('error', {id: m.id, message: e.message, stack: e.stack}); }
};
