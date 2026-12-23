/* Sockets: AF_UNIX, and AF_INET between the Q2's own programs. There is no network beyond them. */
static struct sock *sock_new(u32 domain, u32 type) { struct sock *s = xalloc(sizeof *s); s->domain = domain; s->type = type; s->pid = cur ? cur->p->pid : 0; s->next = socks; socks = s; return s; }
static void wifi_start(void);
static struct sock *sock_find(u32 domain, const u8 *a, u32 n, s32 *err) {
    *err = -ECONNREFUSED;
    if (n < 2) { *err = -EINVAL; return NULL; }
    if (domain == 1) {
        if (n == 2 || !a[2]) { for (struct sock *s = socks; s; s = s->next) if (s->domain == 1 && s->alen == n && !s->conn && !mcmp(s->addr, a, n)) return s; return NULL; }
        char p[112]; u32 l = n - 2 > 108 ? 108 : n - 2; memcpy(p, a + 2, l); p[l] = 0;
        struct inode *i; int r = walk(cur->p->cwd, p, 1, &i, NULL, NULL);
        if (r == -ENOENT && !scmp(p, "/var/run/wpa_supplicant/wlan0")) { wifi_start(); r = walk(root_ino, p, 1, &i, NULL, NULL); } /* the firmware removes it as it switches Wi-Fi off */
        if (r) { *err = r; return NULL; }
        return i->sock;
    }
    u32 port = a[2] << 8 | a[3];
    if (domain == 2 && a[4] != 127 && a[4]) { *err = -ENETUNREACH; return NULL; }
    if (domain == 10 && !(a[23] == 1 || (a[18] == 0xff && a[20] == 127))) { *err = -ENETUNREACH; return NULL; }
    for (struct sock *s = socks; s; s = s->next) if (s->domain != 1 && s->port == port && !s->conn) return s;
    return NULL;
}
static void sock_push(struct sock *to, const u8 *d, u32 n, const u8 *addr, u32 alen, struct file **fds, u32 nfd) {
    struct msg *m = xalloc(sizeof *m); m->n = n; m->data = xalloc(n); memcpy(m->data, d, n);
    if (alen) { m->alen = alen; memcpy(m->addr, addr, alen); }
    m->nfd = nfd; for (u32 k = 0; k < nfd; k++) { m->fds[k] = fds[k]; fds[k]->ref++; }
    if (to->qe) to->qe->next = m; else to->q = m;
    to->qe = m; to->queued += n + 64; io_event();
}
static s32 sock_send(struct sock *s, const u8 *d, u32 n, u32 fl, const u8 *addr, u32 alen, struct file **fds, u32 nfd) {
    struct sock *to = s->peer; s32 err = -ENOTCONN;
    if (s->type == 1 || s->type == 3) {
        if (addr) to = sock_find(s->domain, addr, alen, &err);
        if (!to) return err;
        if (to->service) return to->service(s, d, n);
    } else {
        if (s->conn == 2 || s->wshut) { if (!(fl & 0x4000)) sig_thread(cur, SIGPIPE); return -EPIPE; }
        if (!to) return -ENOTCONN;
        if (!n && !nfd) return 0;
    }
    if (to->queued >= 262144) return fl & 0x40 ? -EAGAIN : wait_io(0);
    if (s->type == 2 && n > 131072) n = 131072;
    sock_push(to, d, n, s->addr, s->alen, fds, nfd); return n;
}
static s32 sock_recv(struct sock *s, u8 *d, u32 n, u32 fl, struct msg **meta) {
    u32 got = 0;
    if (s->type == 2 && !s->conn && !s->q) return -ENOTCONN;
    while (s->q) {
        struct msg *m = s->q; u32 k = m->n - m->off; if (k > n - got) k = n - got;
        if (got && m->nfd) break;
        memcpy(d + got, m->data + m->off, k); got += k;
        if (meta && !*meta) { struct msg *c = xalloc(sizeof *c); *c = *m; c->data = NULL; c->next = NULL; *meta = c; if (fl & 2) c->nfd = 0; else m->nfd = 0; }
        if (fl & 2) return got;
        m->off += k;
        if (m->off < m->n && s->type == 2) break;
        s->q = m->next; if (!s->q) s->qe = NULL;
        s->queued -= m->n + 64; msg_free(m); io_event();
        if (s->type != 2 || got == n) break;
        if (meta && *meta && (*meta)->nfd) break;
    }
    if (got || (meta && *meta)) return got;
    if (!n && s->type == 2) return 0;
    if (s->conn == 2 || s->rshut) return 0;
    if (s->err) { s32 e = s->err; s->err = 0; return -e; }
    if (fl & 0x40) return -EAGAIN;
    return -9997; /* the caller waits, with its own time limit */
}
static s32 sock_connect(struct file *f, const u8 *a, u32 n) {
    struct sock *s = f->sock; s32 err;
    if (s->conn == 1 && s->type != 1) return -EISCONN;
    if (n >= 2 && !(a[0] | a[1])) { s->peer = NULL; s->conn = 0; return 0; }
    struct sock *t = sock_find(s->domain, a, n, &err);
    if (!t) return err;
    if (s->type == 1) { s->peer = t; s->conn = 1; return 0; }
    if (!t->listening) return -ECONNREFUSED;
    if (t->npend >= 32) return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
    struct sock *c = sock_new(s->domain, s->type); /* the other end, for accept() */
    c->pid = t->pid; c->peer = s; s->peer = c; c->conn = s->conn = 1;
    c->alen = t->alen; memcpy(c->addr, t->addr, t->alen); t->pending[t->npend++] = c; io_event(); return 0;
}
static s32 sock_bind(struct sock *s, const u8 *a, u32 n) {
    static u32 autoport = 40000, autoname = 1;
    if (n > 110 || n < 2) return -EINVAL;
    if (s->domain == 1) {
        if (n == 2) { memcpy(s->addr, a, 2); s->alen = 3 + fmt((char *)s->addr + 3, 20, "%05x", autoname++); return 0; }
        if (a[2]) {
            char p[112], last[256]; memcpy(p, a + 2, n - 2); p[n - 2] = 0; struct inode *i, *d;
            int r = walk(cur->p->cwd, p, 0, &i, &d, last);
            if (!r) return -EADDRINUSE;
            if (r != -ENOENT || !last[0]) return r;
            i = inode_new(S_SOCK | (0777 & ~cur->p->umask)); i->ref++; dir_add(d, last, i); i->sock = s; s->bound = i;
        } else { s32 e; if (sock_find(1, a, n, &e)) return -EADDRINUSE; }
    } else {
        u32 port = a[2] << 8 | a[3];
        if (port) for (struct sock *o = socks; o; o = o->next) if (o != s && o->domain != 1 && o->port == port && !o->conn && o->type == s->type) return -EADDRINUSE;
        s->port = port ? port : autoport++;
    }
    s->alen = n; memcpy(s->addr, a, n);
    if (s->domain != 1) { s->addr[2] = s->port >> 8; s->addr[3] = s->port; }
    return 0;
}

/* The pretend Wi-Fi (as emulator/wifi.py): wpa_supplicant's control socket, with one open network to
 * join. It says it is connected; the only way
 * out is a web request, by guest/libcurl.c and the page. */
static struct { u8 used, disabled; char ssid[128], key[32]; } nets[16]; static s32 net_cur = -1;
static struct { u8 a[112]; u32 n; } mons[16]; static struct sock *wpa;
#define WSSID "Browser Wi-Fi"
#define WBSS "02:51:32:00:00:01"
static void wifi_tell(const char *m) { s32 e; for (int k = 0; k < 16; k++) if (mons[k].n) { struct sock *t = sock_find(1, mons[k].a, mons[k].n, &e); if (t) sock_push(t, (const u8 *)m, slen(m), wpa->addr, wpa->alen, NULL, 0); else mons[k].n = 0; } }
static int wifi_ours(s32 i) { return i >= 0 && nets[i].used && (!scmp(nets[i].ssid, "\"" WSSID "\"") || !scmp(nets[i].ssid, "42726f777365722057692d4669")) && (!nets[i].key[0] || !scmp(nets[i].key, "NONE")); }
static void wifi_join(void) { for (int k = 0; online && net_cur < 0 && k < 16; k++) if (wifi_ours(k) && !nets[k].disabled) net_cur = k; }
static int wifi_service(struct sock *from, const u8 *p, u32 n) {
    static char cmd[4100], buf[4096], ev[256];
    u32 len = n; if (n > 4096) n = 4096;
    memcpy(cmd, p, n); cmd[n] = 0; for (u32 k = 0; k < n; k++) if (cmd[k] == '\n' || cmd[k] == '\r') { cmd[k] = 0; break; }
    char *arg = schr(cmd, ' '); if (arg) *arg++ = 0; else arg = cmd + slen(cmd);
    const char *r = "FAIL\n", *note = NULL; s32 id = -1; int all = !scmp(arg, "all");
    if (*arg >= '0' && *arg <= '9') { id = 0; for (char *q = arg; *q >= '0' && *q <= '9'; q++) id = id * 10 + *q - '0'; if (id > 15 || !nets[id].used) id = -1; }
#define IS(s) (!scmp(cmd, s))
    if (IS("PING")) r = "PONG\n";
    else if (IS("ATTACH") || IS("DETACH")) {
        int at = -1; for (int k = 0; k < 16; k++) { if (mons[k].n == from->alen && !mcmp(mons[k].a, from->addr, from->alen)) mons[k].n = 0; if (!mons[k].n && at < 0) at = k; }
        if (IS("ATTACH") && at >= 0) { memcpy(mons[at].a, from->addr, from->alen); mons[at].n = from->alen; }
        r = "OK\n";
    } else if (IS("STATUS") || IS("STATUS-VERBOSE")) {
        if (net_cur < 0) r = "wpa_state=INACTIVE\naddress=02:51:32:00:00:02\n";
        else { fmt(buf, sizeof buf, "bssid=" WBSS "\nfreq=2437\nssid=" WSSID "\nid=%d\nmode=station\nkey_mgmt=NONE\nwpa_state=COMPLETED\n%saddress=02:51:32:00:00:02\n", net_cur, online ? "ip_address=10.0.2.15\n" : ""); r = buf; }
    } else if (IS("SCAN")) { r = "OK\n"; note = "<3>CTRL-EVENT-SCAN-RESULTS "; }
    else if (IS("SCAN_RESULTS")) r = "bssid / frequency / signal level / flags / ssid\n" WBSS "\t2437\t-42\t[ESS]\t" WSSID "\n";
    else if (IS("BSS") && (!scmp(arg, "0") || !scmp(arg, "FIRST") || !scmp(arg, WBSS))) r = "bssid=" WBSS "\nfreq=2437\nlevel=-42\nflags=[ESS]\nssid=" WSSID "\n";
    else if (IS("SIGNAL_POLL") && net_cur >= 0) r = "RSSI=-42\nLINKSPEED=72\nNOISE=9999\nFREQUENCY=2437\n";
    else if (IS("LIST_NETWORKS")) {
        u32 o = fmt(buf, sizeof buf, "network id / ssid / bssid / flags\n");
        for (int k = 0; k < 16; k++) if (nets[k].used && o < 3800) o += fmt(buf + o, sizeof buf - o, "%d\t%s\tany\t%s\n", k, nets[k].ssid[0] == '"' ? WSSID : nets[k].ssid, k == net_cur ? "[CURRENT]" : nets[k].disabled ? "[DISABLED]" : "");
        r = buf;
    } else if (IS("ADD_NETWORK")) { for (int k = 0; k < 16; k++) if (!nets[k].used) { memset(&nets[k], 0, sizeof nets[k]); nets[k].used = nets[k].disabled = 1; fmt(buf, 64, "%d\n", k); r = buf; break; } }
    else if ((IS("SET_NETWORK") || IS("GET_NETWORK")) && id >= 0) {
        char *key = schr(arg, ' ');
        if (key) {
            key++; char *val = schr(key, ' '), *d = NULL; u32 cap = 0; if (val) *val++ = 0;
            if (!scmp(key, "ssid")) d = nets[id].ssid, cap = 128; else if (!scmp(key, "key_mgmt")) d = nets[id].key, cap = 32;
            if (IS("SET_NETWORK")) { if (d && val && slen(val) < cap) memcpy(d, val, slen(val) + 1); r = "OK\n"; }
            else if (d) { fmt(buf, 200, "%s\n", d); r = buf; }
        }
    } else if (IS("SELECT_NETWORK") || IS("ENABLE_NETWORK") || IS("RECONNECT") || IS("REASSOCIATE")) {
        if (id < 0 && (all || !*arg)) for (int k = 0; k < 16; k++) if (wifi_ours(k) && (!nets[k].disabled || IS("ENABLE_NETWORK"))) { id = k; break; }
        if (wifi_ours(id)) { net_cur = id; nets[id].disabled = 0; fmt(ev, sizeof ev, "<3>CTRL-EVENT-CONNECTED - Connection to " WBSS " completed [id=%d id_str=]", id); note = ev; }
        r = "OK\n";
    } else if (IS("DISCONNECT") || IS("TERMINATE") || IS("DISABLE_NETWORK") || IS("REMOVE_NETWORK")) {
        if (IS("DISABLE_NETWORK") || IS("REMOVE_NETWORK")) for (int k = 0; k < 16; k++) if (k == id || all) { nets[k].disabled = 1; if (IS("REMOVE_NETWORK")) nets[k].used = 0; }
        if (net_cur >= 0 && (IS("DISCONNECT") || IS("TERMINATE") || net_cur == id || all)) { net_cur = -1; note = "<3>CTRL-EVENT-DISCONNECTED bssid=" WBSS " reason=3 locally_generated=1"; }
        r = "OK\n";
    } else if (IS("INTERFACES") || IS("IFNAME")) r = "wlan0\n";
    else if (IS("SET") || IS("AP_SCAN") || IS("SCAN_INTERVAL") || IS("SAVE_CONFIG")) r = "OK\n";
    sock_push(from, (const u8 *)r, slen(r), wpa->addr, wpa->alen, NULL, 0);
    if (note) wifi_tell(note);
    return len;
}
static void wifi_start(void) {
    const char *at = "/var/run/wpa_supplicant/wlan0"; struct inode *i, *d; char last[256];
    mkdirs("/var/run/wpa_supplicant");
    if (!walk(root_ino, at, 0, &i, &d, last)) return;
    wpa = sock_new(1, 1); wpa->service = wifi_service; i = inode_new(S_SOCK | 0777); i->ref++; dir_add(d, last, i); i->sock = wpa; wpa->bound = i;
    wpa->addr[0] = 1; memcpy(wpa->addr + 2, at, slen(at) + 1); wpa->alen = slen(at) + 3;
}
