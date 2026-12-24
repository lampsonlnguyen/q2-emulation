import {WIDTH, HEIGHT, KEYS, keyEvents, touchEvents} from './hardware.js?v=10';
const el = id => document.getElementById(id);
const lines = [];
export function log(stage, detail) {
  lines.push(new Date().toISOString() + ' [' + stage + '] ' + String(detail));
  if (lines.length > 10000) lines.splice(0, 1000);
  show();
}
let shown = 0;
function show() { if (shown || !el('diagnostics').closest('details').open) return; shown = setTimeout(() => { shown = 0; el('diagnostics').textContent = lines.slice(-200).join('\n'); }, 250); }
el('diagnostics').closest('details').addEventListener('toggle', show);
window.addEventListener('error', e => log('JS_ERROR', e.message));
window.addEventListener('unhandledrejection', e => log('PROMISE', e.reason));
export function download(blob, name) { const url = URL.createObjectURL(blob), a = document.createElement('a'); a.href = url; a.download = name; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); }
el('download-log').onclick = () => download(new Blob([lines.join('\n')], {type: 'text/plain'}), 'q2-session.log');

const canvas = el('screen'), ctx = canvas.getContext('2d', {alpha: false});
canvas.width = WIDTH; canvas.height = HEIGHT;
export function draw(buffer) { ctx.putImageData(new ImageData(new Uint8ClampedArray(buffer), WIDTH, HEIGHT), 0, 0); }
el('screenshot').onclick = () => canvas.toBlob(blob => blob && download(blob, 'q2-screen.png'));

// The Q2's own timing (docs/DEVELOPMENT.md): its wheel reports every 12 ms, 200 units a circle, 28 units a step.
const REPORT = 12, STEP = 28;
export function connectInput(emit) {
  let active = true, position = 100, travel = 0, touching = false, still = 0, finger = 0;
  function report() { // one report of a finger on the wheel; it is lifted once it has rested a moment
    if (travel) {
      if (!touching) { touching = true; emit(3, [[3, 0, position], [3, 24, 1]]); travel += Math.sign(travel) * STEP / 2; }
      const step = Math.sign(travel) * Math.min(Math.abs(travel), Math.abs(travel) > 5 * STEP ? 12 : 6);
      travel -= step; position = ((position - step - 1) % 200 + 200) % 200 + 1; still = 0;
      emit(3, [[3, 0, position]]); return;
    }
    if (++still < 8) { emit(3, [[3, 0, position]]); return; }
    emit(3, [[3, 24, 0]]); touching = false; clearInterval(finger); finger = 0;
  }
  function turn(steps) { // clockwise is positive
    if (!active) return;
    if (travel && Math.sign(travel) !== Math.sign(steps)) travel = 0;
    travel = Math.max(-20 * STEP, Math.min(20 * STEP, travel + steps * STEP));
    if (!finger) { still = 0; report(); finger = setInterval(report, REPORT); }
  }
  const held = new Map();
  function press(key) { if (!active || held.has(key)) return; held.set(key, performance.now()); emit(1, keyEvents(key, true)); }
  function release(key) { // no press is shorter than a real one
    if (!held.has(key)) return;
    const left = 90 - (performance.now() - held.get(key)); if (left > 0) { setTimeout(release, left, key); return; }
    held.delete(key); emit(1, keyEvents(key, false));
  }
  const releaseAll = () => { for (const k of [...held.keys()]) release(k); };
  const off = new AbortController(), on = (target, type, f, o = {}) => target.addEventListener(type, f, {signal: off.signal, ...o});
  const ring = el('wheel');
  for (const b of document.querySelectorAll('[data-key]')) {
    on(b, 'pointerdown', e => { if (e.button === 0) press(b.dataset.key); });
    for (const t of ['pointerup', 'pointercancel', 'lostpointercapture']) on(b, t, () => release(b.dataset.key));
    on(b, 'click', e => { if (e.detail === 0) { press(b.dataset.key); release(b.dataset.key); } }); // from the keyboard
  }
  let drag = null;
  const angle = e => { const r = ring.getBoundingClientRect(); return Math.atan2(e.clientY - r.top - r.height / 2, e.clientX - r.left - r.width / 2); };
  function mark(a) { ring.dataset.dragging = 'true'; ring.style.setProperty('--contact-x', 50 + 40 * Math.cos(a) + '%'); ring.style.setProperty('--contact-y', 50 + 40 * Math.sin(a) + '%'); }
  on(ring, 'pointerdown', e => {
    if (e.button !== 0 || !e.isPrimary || drag || e.target.closest('.center')) return;
    drag = {id: e.pointerId, angle: angle(e), x: e.clientX, y: e.clientY, turned: 0, moved: false, key: e.target.closest('button')?.dataset.key};
    (e.target.closest('button') || ring).setPointerCapture(e.pointerId);
  });
  on(ring, 'pointermove', e => {
    if (drag?.id !== e.pointerId) return;
    if (!drag.moved && Math.hypot(e.clientX - drag.x, e.clientY - drag.y) < 6) return;
    if (!drag.moved && drag.key) release(drag.key); // it was a turn, not a press
    const a = angle(e); drag.turned += Math.atan2(Math.sin(a - drag.angle), Math.cos(a - drag.angle)); drag.angle = a; drag.moved = true; mark(a);
    const steps = Math.trunc(drag.turned / (Math.PI / 12)); if (steps) { drag.turned -= steps * Math.PI / 12; turn(steps); }
  });
  for (const t of ['pointerup', 'pointercancel', 'lostpointercapture']) on(ring, t, e => { if (drag?.id === e.pointerId) { drag = null; delete ring.dataset.dragging; } });
  let scrolled = 0, scrolledAt = 0;
  function scroll(e) {
    const d = (Math.abs(e.deltaY) >= Math.abs(e.deltaX) ? e.deltaY : e.deltaX) * (e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? 100 : 1);
    if (!d) return;
    e.preventDefault(); const now = performance.now(); if (now - scrolledAt > 170) scrolled = 0; scrolledAt = now; scrolled += d;
    const steps = Math.trunc(scrolled / 30); if (steps) { scrolled -= steps * 30; turn(Math.max(-3, Math.min(3, steps))); }
  }
  on(ring, 'wheel', scroll, {passive: false}); on(canvas, 'wheel', scroll, {passive: false});
  on(el('wheel-up'), 'click', () => turn(-1)); on(el('wheel-down'), 'click', () => turn(1));
  let touched = 0;
  function touch(e, phase) { const r = canvas.getBoundingClientRect(); emit(2, touchEvents((e.clientX - r.left) * WIDTH / r.width, (e.clientY - r.top) * HEIGHT / r.height, phase)); }
  on(canvas, 'pointerdown', e => { canvas.setPointerCapture(e.pointerId); touch(e, 'down'); });
  on(canvas, 'pointermove', e => { const now = performance.now(); if (canvas.hasPointerCapture(e.pointerId) && now - touched >= REPORT - 2) { touched = now; touch(e, 'move'); } });
  for (const t of ['pointerup', 'pointercancel']) on(canvas, t, e => { touch(e, 'move'); touch(e, 'up'); });
  const keys = new Map([['Enter', 'centre'], ['Escape', 'return'], [' ', 'play'], ['ArrowLeft', 'prev'], ['ArrowRight', 'next']]);
  on(window, 'keydown', e => {
    if (e.ctrlKey || e.altKey || e.metaKey || e.target.closest('input,textarea,select,[contenteditable]')) return;
    if (e.key === 'ArrowUp' || e.key === 'ArrowDown') { e.preventDefault(); turn(e.key === 'ArrowUp' ? -1 : 1); return; }
    const key = keys.get(e.key); if (!key) return;
    if (e.target.closest('button') && (key === 'centre' || key === 'play')) { if (!e.target.closest('.player')) return; }
    e.preventDefault(); if (!e.repeat) press(key);
  });
  on(window, 'keyup', e => { const key = keys.get(e.key); if (key) release(key); });
  on(window, 'blur', releaseAll);
  return () => { active = false; off.abort(); clearInterval(finger); delete ring.dataset.dragging; };
}
export {KEYS};
