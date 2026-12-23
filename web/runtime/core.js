// The Q2 direct core: loads q2core.wasm, lays out the firmware's file system and runs it.
// Used by worker.js in the browser and by web/engine/test in Node.
const enc = new TextEncoder(), dec = new TextDecoder();
export const WIDTH = 375, HEIGHT = 320;

// Programs that work hardware which is not here, replaced as the desktop emulator does (emulator/q2emu.py).
const STANDINS = {
  '/usr/bin/checkappprocess.sh': 'while :; do sleep 3600; done',
  '/usr/bin/rtk_hciattach': 'touch /tmp/rtk_init_success; while :; do sleep 3600; done',
  '/usr/bin/hciconfig': 'exit 0',
  '/usr/bin/storage_config.sh': 'exit 1',
  '/usr/sbin/wpa_supplicant': 'echo join > /dev/q2net 2>/dev/null\n( while :; do sleep 3600; done ) >/dev/null 2>&1 &\nexit 0',
  '/sbin/udhcpc': 'exit 1',
};
const SYSFS = {
  '/proc/net/wireless': 'Inter-| sta-|   Quality        |   Discarded packets               | Missed | WE\n face | tus | link level noise |  nwid  crypt   frag  retry   misc | beacon | 22\n wlan0: 0000   70.  -50.  -96.        0      0      0      0      0        0',
  '/proc/net/dev': 'Inter-|   Receive                                                |  Transmit\n face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n    lo:       0       0    0    0    0     0          0         0        0       0    0    0    0     0       0          0\n wlan0:       0       0    0    0    0     0          0         0        0       0    0    0    0     0       0          0',
  '/sys/devices/i2c-0/0-0062/cw2015_capacity': '100',
  '/sys/devices/i2c-0/0-0062/cw2015_voltage': '4200',
  '/sys/class/power_supply/battery/status': 'Full',
  '/sys/class/power_supply/battery/voltage_now': '4200000',
  '/sys/class/udc/13500000.otg/state': 'not attached',
  '/sys/module/dwc2/parameters/pc_link': '0',
  '/sys/module/usb_f_mass_storage/parameters/pc_check': '0',
  '/sys/hynitron_debug/hyngescontrol': '',
};
// Every sound device becomes 44.1 kHz stereo written to the core's own /dev/q2audio.
const ASOUND = `
pcm.q2out { type file slave.pcm "null" file "/dev/q2audio" format "raw" }
pcm.!default { type plug slave { pcm "q2out" format S16_LE rate 44100 channels 2 } }
pcm.!hw { @args [ CARD DEV SUBDEV ] @args.CARD { type string default "0" } @args.DEV { type integer default 0 } @args.SUBDEV { type integer default -1 } type plug slave { pcm "q2out" format S16_LE rate 44100 channels 2 } }
pcm.!plughw { @args [ CARD DEV SUBDEV ] @args.CARD { type string default "0" } @args.DEV { type integer default 0 } @args.SUBDEV { type integer default -1 } type plug slave { pcm "q2out" format S16_LE rate 44100 channels 2 } }
`;
const START = `#!/bin/sh
export TSLIB_TSDEVICE=/dev/input/event2 TSLIB_CONFFILE=/etc/ts.conf TSLIB_PLUGINDIR=/usr/lib/ts
/usr/bin/dbus-daemon --config-file=/etc/dbus-1/system.conf
cd /tmp/q2emu/cores && exec /release/bin/demo
`;

export class Q2Core {
  // on: {log(text), event(kind, a, b), audio(Uint8Array)}
  static async create(wasm, on) {
    const q = new Q2Core(); q.on = on; q.instances = [];
    const env = {
      js_log: (p, n) => on.log(dec.decode(q.view(p, n))),
      js_now: () => performance.now(),
      js_wall: () => Date.now(),
      js_random: (p, n) => { for (let i = 0; i < n; i += 65536) crypto.getRandomValues(q.view(p + i, Math.min(65536, n - i))); },
      js_audio: (p, n) => on.audio(q.view(p, n).slice()),
      js_net: (id, p, n) => on.net?.(id, n ? q.view(p, n).slice() : null),
      js_event: (k, a, b) => on.event(k, a, b),
      js_slots: n => q.table.grow(n),
      js_jit: (p, n) => {
        // Keep each instance: V8 tells a memory's instances when it grows, but holds them weakly, and compiled
        // code whose instance object was collected would go on checking against the old size.
        try { q.instances.push(new WebAssembly.Instance(new WebAssembly.Module(q.view(p, n)), {e: {m: q.memory, t: q.table}})); return 0; }
        catch (e) { on.log('JIT: ' + e.message); return -1; }
      },
    };
    const {instance} = await WebAssembly.instantiate(wasm, {env});
    q.x = instance.exports; q.memory = q.x.memory; q.table = q.x.__indirect_function_table;
    q.stack = q.x.__stack_pointer.value; // a trap leaves the core's own stack where it was
    return q;
  }
  view(p, n) { // a new view when memory has grown
    if (!this.u8 || this.u8.buffer !== this.memory.buffer) this.u8 = new Uint8Array(this.memory.buffer);
    return this.u8.subarray(p >>> 0, (p >>> 0) + n);
  }
  bytes(data) { const p = this.x.q2_alloc(data.length + 1); if (!p) throw Error('Not enough memory'); this.view(p, data.length).set(data); return p; }
  with_(strings, f) { const ps = strings.map(s => this.bytes(enc.encode(s))); try { return f(...ps); } finally { ps.forEach(p => this.x.q2_free(p)); } }
  put(path, data, mode = 0o644, mtime = 0) {
    if (typeof data === 'string') data = enc.encode(data);
    const d = this.bytes(data);
    const r = this.with_([path], p => this.x.q2_put(p, d, data.length, mode, mtime));
    this.x.q2_free(d); return r;
  }
  mkdir(path, dev = 0) { return this.with_([path], p => this.x.q2_mkdir(p, dev)); }
  read(path) { const n = this.with_([path], p => this.x.q2_open(p)); return n < 0 ? null : this.view(this.x.q2_data(), n).slice(); }
  list(path) { // [{name, folder}]
    const p = this.with_([path], a => this.x.q2_list(a)); let e = p >>> 0; const u = this.view(0, this.memory.buffer.byteLength); while (u[e]) e++;
    const text = dec.decode(u.subarray(p >>> 0, e)); this.x.q2_free(p);
    return text.split('\n').filter(Boolean).map(l => ({name: l.slice(2), folder: l[0] === 'd'}));
  }
  snapshot(path) { // [{name, bytes, mtime}]
    return this.list(path).filter(f => !f.folder).map(f => { const bytes = this.read(path + '/' + f.name); return {name: f.name, bytes, mtime: this.x.q2_mtime() * 1000}; });
  }
  // files: [{name, bytes, mtime?}] for the card and for the player's own settings
  // libcurl: the stand-in library, when the page passes web requests on (net.js)
  boot(squashfs, sd, settings, {audio = false, libcurl = null} = {}) {
    const img = this.bytes(squashfs);
    let r = this.x.q2_mount(img, squashfs.length); if (r) throw Error('The firmware image could not be read (' + r + ')');
    r = this.x.q2_setup(); if (r) throw Error('This image has no /release/bin/demo (' + r + ')');
    for (const d of ['/tmp/q2emu/cores', '/var/run/dbus', '/run/dbus']) this.mkdir(d);
    this.mkdir('/mnt/mmc', 3); this.mkdir('/mnt/data', 4);
    for (const [path, text] of Object.entries(SYSFS)) { this.mkdir(path.slice(0, path.lastIndexOf('/'))); this.put(path, text + '\n'); }
    for (const [path, body] of Object.entries(STANDINS)) if (this.with_([path, path + '.q2emu-orig'], (a, b) => this.x.q2_rename(a, b)) === 0) this.put(path, '#!/bin/sh\n' + body + '\n', 0o755);
    for (const p of ['mmcblk4', ...Array.from({length: 10}, (_, i) => 'mmcblk4p' + i)]) this.put('/dev/' + p, '');
    this.put('/tmp/mmc_add', '');
    const conf = this.read('/usr/share/alsa/alsa.conf'); if (conf) this.put('/usr/share/alsa/alsa.conf', dec.decode(conf) + ASOUND);
    for (const [root, files] of [['/mnt/mmc/', sd], ['/mnt/data/', settings]]) for (const f of files) {
      const path = root + f.name, at = path.lastIndexOf('/'); this.mkdir(path.slice(0, at));
      this.put(path, f.bytes, 0o755, Math.floor((f.mtime || 0) / 1000));
    }
    if (libcurl) this.goOnline(libcurl);
    this.x.q2_wifi(libcurl ? 1 : 0); this.x.q2_audio(audio ? 1 : 0);
    this.put('/q2-start.sh', START, 0o755);
    const env = ['PATH=/sbin:/usr/sbin:/bin:/usr/bin', 'HOME=/root', 'SHELL=/bin/sh', 'USER=root', 'TERM=linux'];
    const a = this.bytes(enc.encode('/bin/sh\0/q2-start.sh\0')), e = this.bytes(enc.encode(env.join('\0') + '\0'));
    r = this.with_(['/bin/sh'], p => this.x.q2_spawn(p, a, 2, e, env.length)); this.x.q2_free(a); this.x.q2_free(e);
    if (r < 0) throw Error('The firmware could not be started (' + r + ')');
  }
  goOnline(libcurl) { // Wi-Fi on and joined, and the firmware's web requests to /dev/q2net
    this.put('/usr/lib/libcurl-q2.so', libcurl, 0o755);
    for (const name of ['libcurl.so.4', 'libcurl.so']) { this.with_(['/usr/lib/' + name, '/usr/lib/' + name + '.q2emu-orig'], (a, b) => this.x.q2_rename(a, b)); this.put('/usr/lib/' + name, libcurl, 0o755); }
    this.put('/sbin/udhcpc', '#!/bin/sh\necho "nameserver 10.0.2.3 # wlan0" > /tmp/resolv.conf\nwhile :; do sleep 3600; done\n', 0o755);
    const text = path => { const b = this.read(path); return b ? dec.decode(b) : ''; };
    const conf = text('/mnt/data/wpa_supplicant.conf');
    if (!conf.includes('"Browser Wi-Fi"')) this.put('/mnt/data/wpa_supplicant.conf', (conf || 'ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n') + '\nnetwork={\n\tssid="Browser Wi-Fi"\n\tkey_mgmt=NONE\n}\n');
    const ini = text('/mnt/data/config.ini');
    if (/^WIFI=/m.test(ini)) this.put('/mnt/data/config.ini', ini.replace(/^WIFI=.*$/m, 'WIFI=1'));
    else if (!ini) this.put('/mnt/data/config.ini', '[SYSSET]\nWIFI=1\n');
  }
  answer(id, bytes, last) { /* last: 1 or true, all of it; 2, it broke off */ const p = this.bytes(bytes), r = this.x.q2_net(id, p, bytes.length, Number(last)); this.x.q2_free(p); return !!r; }
  run(ms) { try { return this.x.q2_run(ms); } catch (e) { if (!(e instanceof WebAssembly.RuntimeError || e instanceof RangeError)) throw e; this.on.log('core: ' + e.message); if (this.x.__stack_pointer) this.x.__stack_pointer.value = this.stack; this.x.q2_fault(); return 0; } }
  input(device, events) { // events: [[type, code, value]]
    const all = [...events, [0, 0, 0]], w = new Uint32Array(all.length * 2);
    all.forEach(([t, c, v], i) => { w[2 * i] = t | c << 16; w[2 * i + 1] = v; });
    const p = this.bytes(new Uint8Array(w.buffer)); this.x.q2_input(device, p, all.length); this.x.q2_free(p);
  }
  frame() { const p = this.x.q2_frame(); return p ? this.view(p, WIDTH * HEIGHT * 4) : null; }
  stats() { const s = new Float64Array(this.memory.buffer, this.x.q2_stats(), 11); return {instructions: s[0], interpreted: s[1], regions: s[2], modules: s[3], jitMs: s[4], jitBytes: s[5], calls: s[6], usedKb: s[7], memory: s[8], drawn: !!s[9], threads: s[10]}; }
}
