// The Q2's way out: a request its libcurl stand-in wrote (engine/guest/libcurl.c), made with fetch().
// A browser lets a page read only what a site shares with other sites (CORS), so this reaches public APIs but
// not every address. GitHub's release files are the case that matters: github.com does not share them, so
// the person downloads one in the ordinary way and hands it over (askFile), and the Q2 gets it as the answer.
const enc = new TextEncoder(), dec = new TextDecoder();
const COULD_NOT_CONNECT = 7, BAD_URL = 3;
const cacheStore = () => typeof caches === 'undefined' ? memoryStore() : {
  async get(url) { const a = await (await caches.open('q2-net')).match(url); return a ? a.json() : null; },
  async put(url, v) { await (await caches.open('q2-net')).put(url, new Response(JSON.stringify(v), {headers: {'content-type': 'application/json'}})); }
};
export const memoryStore = (m = new Map()) => ({async get(u) { return m.get(u) || null; }, async put(u, v) { m.set(u, v); }});
// Only the web, never this computer or its network, whatever a program on the card asks for.
export function allowed(address) {
  let u; try { u = new URL(address); } catch { return null; }
  if (u.protocol === 'http:') u.protocol = 'https:'; // a secure page may not load the other kind
  if (u.protocol !== 'https:' || u.username || u.password) return null;
  const h = u.hostname.toLowerCase().replace(/\.$/, '');
  if (!h.includes('.') || h.startsWith('[') || /^[\d.]+$/.test(h) || /(^|\.)(localhost|local|lan|home|internal|intranet|arpa)$/.test(h)) return null;
  return u;
}
export function parse(bytes) {
  let at = 0; const lines = [];
  for (;;) { const e = bytes.indexOf(10, at); if (e < 0) throw Error('bad request'); const l = dec.decode(bytes.subarray(at, e)); at = e + 1; if (!l && lines.length >= 3) break; lines.push(l); }
  const [method, url, from, ...rest] = lines, headers = [];
  for (const l of rest) { const c = l.indexOf(':'), name = l.slice(0, c).trim(), value = l.slice(c + 1).trim(); if (c > 0 && value && /^[\w-]+$/.test(name) && !/^(user-agent|host|content-length|connection|accept-encoding|cookie|origin|referer|expect|transfer-encoding)$/i.test(name)) headers.push([name, value]); }
  return {method, url, from: Number(from) || 0, headers, body: bytes.slice(at)};
}
export class Net {
  // answer(id, bytes, last): false when the Q2 has stopped waiting; last is 2 for an answer cut short. askFile({id, url, name}) and dropFile(id): the page's part
  // store: {get(url), put(url, {at, status, text})}, what GitHub's API said before
  constructor({store = cacheStore(), answer, askFile, dropFile, log, fetch: f = (...a) => fetch(...a)}) { Object.assign(this, {store, answer, askFile, dropFile, log, fetch: f}); this.open = new Map(); }
  fail(id, code) { const o = this.open.get(id); this.open.delete(id); if (o?.begun) this.answer(id, new Uint8Array(0), 2); else this.answer(id, enc.encode('!' + String(code).padStart(7, '0') + '\n'), true); }
  // the answer's first part: engine/guest/libcurl.c
  head(id, {status, redirect = '', url, length = -1, headers = []}, last = false) {
    const o = this.open.get(id); if (o) o.begun = true;
    const h = enc.encode([status, redirect, url, length, ...headers.map(([k, v]) => k + ': ' + v)].join('\n'));
    const all = new Uint8Array(9 + h.length); all.set(enc.encode(String(h.length).padStart(8, '0') + '\n')); all.set(h, 9); return this.answer(id, all, last);
  }
  request(id, bytes) {
    if (!bytes) { const o = this.open.get(id); this.open.delete(id); if (o?.file) this.dropFile(id); else o?.abort?.abort(); return; }
    this.run(id, bytes).catch(e => { if (this.open.has(id)) { this.log('NET ' + e.message); this.fail(id, COULD_NOT_CONNECT); } });
  }
  async run(id, bytes) {
    const r = parse(bytes), u = allowed(r.url), abort = new AbortController(); this.open.set(id, {abort});
    if (!u) { this.log('NET refused ' + r.url.slice(0, 200)); return this.fail(id, BAD_URL); }
    if (u.hostname === 'github.com') {
      const latest = u.pathname.match(/^\/([\w.-]+\/[\w.-]+)\/releases\/latest\/?$/);
      if (latest) { // it only redirects, to the tag's page: the same from GitHub's API
        const a = await this.api('https://api.github.com/repos/' + latest[1] + '/releases/latest', abort.signal), tag = a.status === 200 ? JSON.parse(a.text).tag_name : null;
        this.log('NET latest ' + latest[1] + ' ' + (tag || a.status));
        this.head(id, {status: tag ? 302 : a.status === 200 ? 404 : a.status, redirect: tag ? 'https://github.com/' + latest[1] + '/releases/tag/' + tag : '', url: u.href, length: 0}, true); this.open.delete(id); return;
      }
      const file = u.pathname.match(/^\/[\w.-]+\/[\w.-]+\/releases\/(?:latest\/)?download\/(?:[^/]+\/)?([^/]+)$/);
      if (file && r.method === 'GET') { this.open.set(id, {file: true, from: r.from, url: u.href}); this.log('NET needs a file: ' + u.href); this.askFile({id, url: u.href, name: decodeURIComponent(file[1])}); return; }
    }
    if (r.method === 'GET' && u.hostname === 'api.github.com' && /^\/repos\/[^/]+\/[^/]+\/releases\b/.test(u.pathname)) {
      const a = await this.api(u.href, abort.signal), body = enc.encode(a.text); this.log('NET ' + a.status + ' ' + u.href);
      this.head(id, {status: a.status, url: u.href, length: body.length, headers: [['content-type', 'application/json; charset=utf-8']]}); this.answer(id, body, true); this.open.delete(id); return;
    }
    if (r.from) r.headers.push(['Range', 'bytes=' + r.from + '-']);
    const a = await this.fetch(u.href, {method: r.method, headers: r.headers, body: r.body.length && !/^(GET|HEAD)$/.test(r.method) ? r.body : undefined, signal: abort.signal, credentials: 'omit', referrerPolicy: 'no-referrer'});
    this.log('NET ' + a.status + ' ' + r.method + ' ' + u.origin + u.pathname);
    const encoded = a.headers.get('content-encoding'), length = !encoded && a.headers.has('content-length') ? Number(a.headers.get('content-length')) : -1;
    if (!this.head(id, {status: a.status, url: a.url || u.href, length, headers: [...a.headers].filter(([k]) => k !== 'content-encoding')})) return abort.abort();
    if (a.body && r.method !== 'HEAD') for (const reader = a.body.getReader();;) { const {done, value} = await reader.read(); if (done) break; if (value.length && !this.answer(id, value, false)) return abort.abort(); }
    this.open.delete(id); this.answer(id, new Uint8Array(0), true);
  }
  // GitHub answers 60 of these an hour, and the App Store asks one for each app: an answer is good for an hour,
  // and an older one is better than a refusal
  async api(url, signal) {
    const had = await this.store.get(url).catch(() => null); if (had && Date.now() - had.at < 3600000) return had;
    const a = await this.fetch(url, {signal, credentials: 'omit', referrerPolicy: 'no-referrer'}), now = {at: Date.now(), status: a.status, text: await a.text()};
    if (a.status === 200 || a.status === 404) { await this.store.put(url, now).catch(() => {}); return now; }
    this.log('NET GitHub answered ' + a.status + ' for ' + url + (a.status === 403 || a.status === 429 ? ' (60 requests an hour)' : '')); return had || now;
  }
  file(id, bytes) { // the person's answer to askFile; null: they said no
    const o = this.open.get(id); if (!o?.file) return;
    if (!bytes) return this.fail(id, COULD_NOT_CONNECT); // before anything was answered
    this.open.delete(id); const rest = bytes.subarray(Math.min(o.from, bytes.length));
    this.head(id, {status: o.from ? 206 : 200, url: o.url, length: rest.length, headers: [['content-type', 'application/octet-stream']]});
    for (let i = 0; i < rest.length; i += 1 << 20) this.answer(id, rest.subarray(i, i + (1 << 20)), false);
    this.answer(id, new Uint8Array(0), true);
  }
}
