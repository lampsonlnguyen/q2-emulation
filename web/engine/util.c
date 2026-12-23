#include "core.h"
extern u8 __heap_base;
/* Linear memory is handed out in 1 MB granules, always zeroed: guest address spaces and big buffers
 * take whole granules, small blocks come from size classes. */
#define MB 1048576u
static struct { u32 at, n; } fr[512]; static u32 nfr;
static u32 top;
u32 region_alloc(u32 size) {
    u32 n = (size + MB - 1) / MB, best = ~0u;
    for (u32 k = 0; k < nfr; k++) if (fr[k].n >= n && (best == ~0u || fr[k].n < fr[best].n)) best = k;
    if (best != ~0u) {
        u32 at = fr[best].at; fr[best].at += n * MB; fr[best].n -= n;
        if (!fr[best].n) fr[best] = fr[--nfr];
        return at;
    }
    if (!top) top = ((u32)&__heap_base + MB - 1) / MB * MB;
    u32 at = top, have = __builtin_wasm_memory_size(0) * 65536u;
    if ((u64)at + (u64)n * MB > 0xfff00000ull) return 0;
    if (at + n * MB > have && __builtin_wasm_memory_grow(0, (at + n * MB - have + 65535) / 65536) == ~0ul) return 0;
    top = at + n * MB;
    return at;
}
void region_free(u32 addr, u32 size) {
    u32 n = (size + MB - 1) / MB;
    for (u32 k = 0; k < nfr; k++) {
        if (fr[k].at + fr[k].n * MB == addr) { addr = fr[k].at; n += fr[k].n; fr[k] = fr[--nfr]; k = ~0u; continue; }
        if (addr + n * MB == fr[k].at) { n += fr[k].n; fr[k] = fr[--nfr]; k = ~0u; continue; }
    }
    if (addr + n * MB == top) { top = addr; return; }
    if (nfr < 512) { fr[nfr].at = addr; fr[nfr++].n = n; }
}
struct hdr { u32 size, cls; };
static struct hdr *freel[32]; static u8 *slab; static u32 slabn;
void *xalloc(u32 n) {
    n = (n + 7) & ~7u; if (n < 8) n = 8;
    if (n > 200000) {
        struct hdr *h = (void *)region_alloc(n + 8);
        if (!h) { klog("out of memory: %u bytes", n); return NULL; }
        h->size = n; h->cls = 255; return h + 1;
    }
    u32 c = 3; while ((1u << c) < n) c++;
    u32 half = c > 4 && n <= (3u << (c - 2)) ? 1 : 0, sz = half ? 3u << (c - 2) : 1u << c, id = (c - 3) * 2 - half;
    if (id > 31) id = 31;
    struct hdr *h = freel[id];
    if (h) { freel[id] = *(struct hdr **)(h + 1); memset(h + 1, 0, sz); return h + 1; }
    if (slabn < sz + 8) { slab = (u8 *)region_alloc(MB); if (!slab) return NULL; slabn = MB; }
    h = (struct hdr *)slab; slab += sz + 8; slabn -= sz + 8;
    h->size = sz; h->cls = id; return h + 1;
}
void xfree(void *p) {
    if (!p) return;
    struct hdr *h = (struct hdr *)p - 1;
    if (h->cls == 255) { u32 n = h->size + 8; memset(h, 0, n); region_free((u32)h, n); return; }
    *(struct hdr **)p = freel[h->cls]; freel[h->cls] = h;
}
void *xrealloc(void *p, u32 n) {
    if (!p) return xalloc(n);
    struct hdr *h = (struct hdr *)p - 1;
    if (h->size >= n) return p;
    void *q = xalloc(n); if (!q) return NULL;
    memcpy(q, p, h->size); xfree(p); return q;
}
#undef memcpy
#undef memset
#undef memmove
/* with bulk memory these become single instructions */
void *memcpy(void *d, const void *s, size_t n) { __builtin_memcpy(d, s, n); return d; }
void *memmove(void *d, const void *s, size_t n) { __builtin_memmove(d, s, n); return d; }
void *memset(void *d, int c, size_t n) { __builtin_memset(d, c, n); return d; }
u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
int scmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (u8)*a - (u8)*b; }
int sncmp(const char *a, const char *b, u32 n) { while (n && *a && *a == *b) a++, b++, n--; return n ? (u8)*a - (u8)*b : 0; }
char *schr(const char *s, int c) { for (;; s++) { if (*s == c) return (char *)s; if (!*s) return NULL; } }
int mcmp(const void *a, const void *b, u32 n) { const u8 *x = a, *y = b; for (; n; n--, x++, y++) if (*x != *y) return *x - *y; return 0; }
char *sdup(const char *s) { u32 n = slen(s) + 1; char *d = xalloc(n); memcpy(d, s, n); return d; }
static int vfmt(char *o, u32 n, const char *f, __builtin_va_list ap) {
    u32 k = 0;
#define PUT(c) do { if (k + 1 < n) o[k] = (c); k++; } while (0)
    for (; *f; f++) {
        if (*f != '%') { PUT(*f); continue; }
        f++; int zero = 0, w = 0; if (*f == '0') zero = 1;
        while (*f >= '0' && *f <= '9') w = w * 10 + *f++ - '0';
        char t[24]; int m = 0;
        if (*f == 's') { const char *s = __builtin_va_arg(ap, const char *); if (!s) s = "(null)"; int l = slen(s); while (*s) PUT(*s++); while (l++ < w) PUT(' '); continue; }
        if (*f == 'c') { PUT(__builtin_va_arg(ap, int)); continue; }
        if (*f == '%') { PUT('%'); continue; }
        if (*f == 'x') { u32 v = __builtin_va_arg(ap, u32); do t[m++] = "0123456789abcdef"[v & 15]; while (v >>= 4); }
        else if (*f == 'L') { u64 v = __builtin_va_arg(ap, u64); do t[m++] = '0' + v % 10; while (v /= 10); }
        else { u32 v = __builtin_va_arg(ap, u32); int neg = *f == 'd' && (s32)v < 0; if (neg) v = -v; do t[m++] = '0' + v % 10; while (v /= 10); if (neg) t[m++] = '-'; }
        while (w-- > m) PUT(zero ? '0' : ' ');
        while (m) PUT(t[--m]);
    }
    if (n) o[k < n ? k : n - 1] = 0;
    return k;
}
int fmt(char *o, u32 n, const char *f, ...) { __builtin_va_list ap; __builtin_va_start(ap, f); int k = vfmt(o, n, f, ap); __builtin_va_end(ap); return k; }
void klog(const char *f, ...) { char b[600]; __builtin_va_list ap; __builtin_va_start(ap, f); int k = vfmt(b, sizeof b, f, ap); __builtin_va_end(ap); js_log(b, k < 599 ? k : 599); }
