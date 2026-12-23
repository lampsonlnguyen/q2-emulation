/* Stands in for the firmware's libcurl.so.4 inside the web emulator. The easy interface, over the core's
 * /dev/q2net: one open file is one request, which the page makes with fetch(). The browser does the names,
 * the TLS and the redirects, so the options about those are accepted and have nothing to do.
 * Written: "METHOD\nURL\nrange start\nheader\nheader\n\n" and the body, in one write. Read: the head's
 * length in 8 digits and "\n", the head "status\nredirect\nfinal URL\ncontent length or -1\nheader\n...", then
 * the body; or "!", a curl error in 7 digits and "\n". */
typedef unsigned int u32; typedef long long s64; typedef unsigned long size_t;
extern void *malloc(size_t), *realloc(void *, size_t), *calloc(size_t, size_t); extern void free(void *);
extern void *memcpy(void *, const void *, size_t), *memset(void *, int, size_t); extern size_t strlen(const char *); extern char *strdup(const char *);
extern int open(const char *, int, ...), close(int), poll(void *, unsigned long, int); extern long read(int, void *, size_t), write(int, const void *, size_t);
extern size_t fwrite(const void *, size_t, size_t, void *), fread(void *, size_t, size_t, void *); extern void *stdout; extern int atoi(const char *);
struct ts { long s, n; }; extern int clock_gettime(int, struct ts *);
struct curl_slist { char *data; struct curl_slist *next; };
typedef size_t (*datafn)(char *, size_t, size_t, void *);
struct easy {
    char *url, *post, *custom, *agent; s64 postn, from; int is_post, nobody, fail, noprogress, include;
    struct curl_slist *headers; datafn write, header, readfn; void *wdata, *hdata, *rdata, *pdata, *priv;
    int (*xfer)(void *, s64, s64, s64, s64); int (*progress)(void *, double, double, double, double);
    long timeout; char *errbuf;
    long code; char *redirect, *final, *type; s64 length, got; double took;
};
static long ms(void) { struct ts t; clock_gettime(1, &t); return t.s * 1000 + t.n / 1000000; }
static void keep(char **p, const char *s) { free(*p); *p = s ? strdup(s) : 0; }
int curl_global_init(long f) { return 0; }
int curl_global_init_mem(long f, void *a, void *b, void *c, void *d, void *e) { return 0; }
void curl_global_cleanup(void) {}
char *curl_version(void) { return "libcurl/7.69.1 Q2WebEmulator"; }
static void defaults(struct easy *e) { memset(e, 0, sizeof *e); e->postn = -1; e->noprogress = 1; e->length = -1; }
struct easy *curl_easy_init(void) { struct easy *e = malloc(sizeof *e); if (e) defaults(e); return e; }
static void drop(struct easy *e) { free(e->url); free(e->post); free(e->custom); free(e->agent); free(e->redirect); free(e->final); free(e->type); }
void curl_easy_reset(struct easy *e) { drop(e); defaults(e); }
void curl_easy_cleanup(struct easy *e) { if (e) { drop(e); free(e); } }
struct curl_slist *curl_slist_append(struct curl_slist *l, const char *s) {
    struct curl_slist *n = malloc(sizeof *n), *p = l; if (!n) return 0;
    n->data = strdup(s); n->next = 0; if (!l) return n;
    while (p->next) p = p->next;
    p->next = n; return l;
}
void curl_slist_free_all(struct curl_slist *l) { while (l) { struct curl_slist *n = l->next; free(l->data); free(l); l = n; } }
void curl_free(void *p) { free(p); }
static int plain(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.' || c == '_' || c == '~'; }
char *curl_easy_escape(struct easy *e, const char *s, int n) {
    size_t len = n ? (size_t)n : strlen(s); char *o = malloc(len * 3 + 1), *p = o; if (!o) return 0;
    for (; len; len--, s++) { int c = (unsigned char)*s; if (plain(c)) *p++ = c; else { *p++ = '%'; *p++ = "0123456789ABCDEF"[c >> 4]; *p++ = "0123456789ABCDEF"[c & 15]; } }
    *p = 0; return o;
}
char *curl_escape(const char *s, int n) { return curl_easy_escape(0, s, n); }
static int hex(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
char *curl_easy_unescape(struct easy *e, const char *s, int n, int *outn) {
    size_t len = n ? (size_t)n : strlen(s); char *o = malloc(len + 1), *p = o; if (!o) return 0;
    while (len) { if (*s == '%' && len > 2 && hex(s[1]) >= 0 && hex(s[2]) >= 0) { *p++ = hex(s[1]) << 4 | hex(s[2]); s += 3; len -= 3; } else { *p++ = *s++; len--; } }
    *p = 0; if (outn) *outn = p - o;
    return o;
}
/* o32 passes a long or a pointer in the third place, and a curl_off_t in the third and fourth */
int curl_easy_setopt(struct easy *e, int opt, u32 a, u32 b) {
    char *s = (char *)a; s64 big = (s64)((unsigned long long)b << 32 | a);
    switch (opt) {
    case 10002: keep(&e->url, s); break;
    case 10015: case 10165: free(e->post); e->post = 0; if (s) { size_t n = e->postn >= 0 ? (size_t)e->postn : strlen(s); e->post = malloc(n + 1); memcpy(e->post, s, n); e->post[n] = 0; if (e->postn < 0) e->postn = n; e->is_post = 1; e->nobody = 0; } break;
    case 60: e->postn = (int)a; break;
    case 30120: e->postn = big; break;
    case 47: e->is_post = a; if (a) e->nobody = 0; break;
    case 80: if (a) e->is_post = e->nobody = 0; break;
    case 44: e->nobody = a; break;
    case 10036: keep(&e->custom, s); break;
    case 10023: e->headers = (void *)a; break;
    case 10018: keep(&e->agent, s); break;
    case 20011: e->write = (datafn)a; break;
    case 10001: e->wdata = (void *)a; break;
    case 20079: e->header = (datafn)a; break;
    case 10029: e->hdata = (void *)a; break;
    case 20012: e->readfn = (datafn)a; break;
    case 10009: e->rdata = (void *)a; break;
    case 20219: e->xfer = (void *)a; break;
    case 20056: e->progress = (void *)a; break;
    case 10057: e->pdata = (void *)a; break;
    case 43: e->noprogress = a; break;
    case 42: e->include = a; break;
    case 45: e->fail = a; break;
    case 21: e->from = (int)a; break;
    case 30116: e->from = big; break;
    case 13: e->timeout = a * 1000; break;
    case 155: e->timeout = a; break;
    case 10010: e->errbuf = s; break;
    case 10103: e->priv = (void *)a; break;
    }
    return 0;
}
const char *curl_easy_strerror(int c) {
    switch (c) { case 0: return "No error"; case 3: return "URL using bad/illegal format or missing URL"; case 6: return "Couldn't resolve host name"; case 7: return "Couldn't connect to server"; case 22: return "HTTP response code said error"; case 23: return "Failed writing received data to disk/application"; case 28: return "Timeout was reached"; case 42: return "Operation was aborted by an application callback"; case 56: return "Failure when receiving data from the peer"; }
    return "Unknown error";
}
struct buf { char *p; size_t n, cap; };
static void add(struct buf *b, const char *s, size_t n) { if (b->n + n + 1 > b->cap) { b->cap = (b->n + n) * 2 + 256; b->p = realloc(b->p, b->cap); } memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0; }
static void line(struct buf *b, const char *s) { for (; s && *s; s++) if (*s != '\n' && *s != '\r') add(b, s, 1); add(b, "\n", 1); }
static int give(struct easy *e, char *p, size_t n) {
    while (n) { size_t k = n > 16384 ? 16384 : n, r = e->write ? e->write(p, 1, k, e->wdata) : fwrite(p, 1, k, e->wdata ? e->wdata : stdout); if (r != k) return 23; p += k; n -= k; e->got += k; }
    return 0;
}
static int tell(struct easy *e) {
    s64 total = e->length > 0 ? e->length : 0; if (e->noprogress) return 0;
    if (e->xfer) return e->xfer(e->pdata, total, e->got, 0, 0) ? 42 : 0;
    if (e->progress) return e->progress(e->pdata, (u32)total, (u32)e->got, 0, 0) ? 42 : 0;
    return 0;
}
static char *cut(char **p) { char *s = *p, *q = s; while (*q && *q != '\n') q++; if (*q) *q++ = 0; *p = q; return s; }
static int answer(struct easy *e, char *h) { /* the head, all of it */
    e->code = atoi(cut(&h)); char *s = cut(&h); if (*s) keep(&e->redirect, s);
    keep(&e->final, cut(&h)); s = cut(&h); if (*s != '-') { e->length = 0; for (; *s >= '0' && *s <= '9'; s++) e->length = e->length * 10 + *s - '0'; }
    char st[64]; int n = 0; const char *t = "HTTP/1.1 "; while (*t) st[n++] = *t++;
    st[n++] = '0' + e->code / 100 % 10; st[n++] = '0' + e->code / 10 % 10; st[n++] = '0' + e->code % 10; st[n++] = ' '; st[n++] = '\r'; st[n++] = '\n';
    if (e->header && e->header(st, 1, n, e->hdata) != (size_t)n) return 23;
    while (*h) {
        s = cut(&h); static const char ct[] = "content-type: "; int k = 0; while (ct[k] && (s[k] | 32) == ct[k]) k++; if (!ct[k]) keep(&e->type, s + k);
        if (e->header) { struct buf b = { 0, 0, 0 }; add(&b, s, strlen(s)); add(&b, "\r\n", 2); size_t r = e->header(b.p, 1, b.n, e->hdata); free(b.p); if (r != b.n) return 23; }
    }
    if (e->header) { char end[3] = "\r\n"; if (e->header(end, 1, 2, e->hdata) != 2) return 23; }
    return e->fail && e->code >= 400 ? 22 : 0;
}
static int perform(struct easy *e) {
    struct buf q = { 0, 0, 0 }, head = { 0, 0, 0 }; long t0 = ms(); int r = 0, body = 0, fd; static const int CH = 65536;
    if (!e->url) return 3;
    line(&q, e->custom ? e->custom : e->nobody ? "HEAD" : e->is_post ? "POST" : "GET"); line(&q, e->url);
    char num[24]; int n = 24; u32 v = e->from; /* 64-bit division would need libgcc, which not every program has */ num[--n] = 0; do num[--n] = '0' + v % 10; while (v /= 10); line(&q, num + n);
    for (struct curl_slist *h = e->headers; h; h = h->next) if (*h->data) line(&q, h->data);
    line(&q, "");
    if (e->is_post && e->post) add(&q, e->post, e->postn);
    else if (e->is_post && e->readfn) { char b[4096]; size_t k; while ((k = e->readfn(b, 1, sizeof b, e->rdata)) && k <= sizeof b) add(&q, b, k); }
    fd = open("/dev/q2net", 2 | 0x80 | 0x80000); if (fd < 0) { free(q.p); return 7; }
    if (write(fd, q.p, q.n) != (long)q.n) r = 7;
    free(q.p);
    char *b = malloc(CH + 1); if (!b) r = 27;
    while (!r) {
        struct { int fd; short ev, rev; } p = { fd, 1, 0 }; poll(&p, 1, 200);
        long k = read(fd, b, CH), now = ms();
        if (k < 0 && p.rev & 8) { r = 56; break; } /* it broke off */
        if (k == 0) { if (!body) r = 56; break; }
        if (k > 0) {
            if (body) r = give(e, b, k);
            else {
                add(&head, b, k);
                if (head.n >= 9) {
                    size_t len = head.p[0] == '!' ? 0 : atoi(head.p);
                    if (head.p[0] == '!') r = atoi(head.p + 1);
                    else if (head.n >= 9 + len) {
                        size_t rest = head.n - 9 - len; char *tail = rest ? malloc(rest) : 0;
                        if (rest) memcpy(tail, head.p + 9 + len, rest);
                        head.p[9 + len] = 0; body = 1; r = answer(e, head.p + 9);
                        if (!r && rest) r = give(e, tail, rest);
                        free(tail);
                    }
                }
            }
        }
        if (!r) r = tell(e);
        if (!r && e->timeout && now - t0 > e->timeout) r = 28;
    }
    if (!r) r = tell(e);
    free(b); free(head.p); close(fd); e->took = (ms() - t0) / 1000.0;
    return r;
}
int curl_easy_perform(struct easy *e) {
    e->code = 0; e->got = 0; e->length = -1; keep(&e->redirect, 0); keep(&e->final, e->url); keep(&e->type, 0);
    int r = perform(e); if (e->errbuf) { const char *s = r ? curl_easy_strerror(r) : ""; memcpy(e->errbuf, s, strlen(s) + 1); }
    return r;
}
int curl_easy_getinfo(struct easy *e, int what, void *to) {
    switch (what) {
    case 0x200002: *(long *)to = e->code; return 0;
    case 0x100001: *(char **)to = e->final; return 0;
    case 0x10001f: *(char **)to = e->redirect; return 0;
    case 0x100012: *(char **)to = e->type; return 0;
    case 0x100015: *(void **)to = e->priv; return 0;
    case 0x300003: *(double *)to = e->took; return 0;
    case 0x300008: *(double *)to = (u32)e->got; return 0;
    case 0x300009: *(double *)to = e->took > 0 ? (u32)e->got / e->took : 0; return 0;
    case 0x30000f: *(double *)to = (int)e->length; return 0;
    case 0x600008: *(s64 *)to = e->got; return 0;
    case 0x600009: *(s64 *)to = e->took > 0 ? (int)((double)(u32)e->got / e->took) : 0; return 0;
    case 0x60000f: *(s64 *)to = e->length; return 0;
    }
    switch (what >> 20) { case 1: *(char **)to = 0; return 0; case 2: *(long *)to = 0; return 0; case 3: *(double *)to = 0; return 0; case 6: *(s64 *)to = 0; return 0; }
    return 48;
}
