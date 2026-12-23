/* Runs on the emulated Q2 (net.mjs): uses the stand-in libcurl the way the firmware and card apps do. */
typedef long long s64; typedef unsigned long size_t; struct sl;
extern int printf(const char *, ...), strcmp(const char *, const char *), usleep(unsigned), setvbuf(void *, char *, int, size_t); extern void _exit(int); extern void *stdout;
extern int curl_global_init(long), curl_easy_setopt(void *, int, ...), curl_easy_perform(void *), curl_easy_getinfo(void *, int, ...);
extern void *curl_easy_init(void); extern void curl_easy_cleanup(void *), curl_easy_reset(void *), curl_slist_free_all(struct sl *), curl_free(void *);
extern struct sl *curl_slist_append(struct sl *, const char *); extern const char *curl_easy_strerror(int); extern char *curl_easy_escape(void *, const char *, int);
__asm__(".text\n.set noreorder\n.globl __start\n__start:\n.cpload $25\nli $8, -8\nand $29, $29, $8\naddiu $29, $29, -32\n"
        "lw $25, %call16(begin)($28)\njalr $25\nnop\n.set reorder\n"); /* the loader comes here with $25 set */
static struct { unsigned sum; int n, calls, stop; char text[256]; } got; static int heads, ticks, abort_at; static s64 total;
static size_t take(char *p, size_t s, size_t n, void *u) { n *= s; for (size_t k = 0; k < n; k++) { if (got.n < 255) got.text[got.n] = p[k]; got.sum = got.sum * 31 + (unsigned char)p[k]; got.n++; } got.calls++; return got.stop && got.n > got.stop ? 0 : n; }
static size_t head(char *p, size_t s, size_t n, void *u) { heads++; return s * n; }
static int tick(void *u, s64 t, s64 now, s64 ut, s64 un) { ticks++; if (t) total = t; return abort_at && ticks >= abort_at; }
static void *fresh(const char *url) {
    void *c = curl_easy_init(); __builtin_memset(&got, 0, sizeof got); heads = ticks = abort_at = 0; total = 0;
    curl_easy_setopt(c, 10002, url); curl_easy_setopt(c, 20011, take); curl_easy_setopt(c, 10001, &got); curl_easy_setopt(c, 20079, head);
    curl_easy_setopt(c, 20219, tick); curl_easy_setopt(c, 43, 0L); curl_easy_setopt(c, 78, 10L); curl_easy_setopt(c, 13, 20L); curl_easy_setopt(c, 10065, "/etc/scrobble-ca.pem"); return c;
}
static void done(const char *what, void *c) {
    int r = curl_easy_perform(c); long code = 0; char *to = 0, *type = 0; double len = 0; got.text[got.n < 255 ? got.n : 255] = 0;
    curl_easy_getinfo(c, 0x200002, &code); curl_easy_getinfo(c, 0x10001f, &to); curl_easy_getinfo(c, 0x100012, &type); curl_easy_getinfo(c, 0x30000f, &len);
    printf("NT %s r=%d code=%ld n=%d sum=%08x len=%d total=%d heads=%d ticked=%d type=%s to=%s text=%.60s\n", what, r, code, got.n, got.sum, (int)len, (int)total, heads > 0, ticks > 0, type ? type : "-", to ? to : "-", got.n < 200 ? got.text : "");
    curl_easy_cleanup(c);
}
__attribute__((used)) void begin(void) {
    void *c; struct sl *h; setvbuf(stdout, 0, 1, 1024); curl_global_init(3);
    done("get", fresh("https://api.test.example/json?q=a%20b"));
    c = fresh("http://api.test.example/post"); h = curl_slist_append(curl_slist_append(0, "Content-Type: application/json"), "X-Key: 5"); curl_easy_setopt(c, 10023, h); curl_easy_setopt(c, 10018, "agent/1"); curl_easy_setopt(c, 10015, "{\"a\":1}\n\nend"); done("post", c); curl_slist_free_all(h);
    done("big", fresh("https://api.test.example/big"));
    c = fresh("https://api.test.example/big"); curl_easy_setopt(c, 30116, (s64)2999000); done("resume", c);
    c = fresh("https://github.com/o/app/releases/latest"); curl_easy_setopt(c, 44, 1L); done("latest", c);
    c = fresh("https://github.com/o/none/releases/latest"); curl_easy_setopt(c, 44, 1L); done("norelease", c);
    c = fresh("https://github.com/o/busy/releases/latest"); curl_easy_setopt(c, 44, 1L); done("busy", c);
    done("file", fresh("https://github.com/o/app/releases/download/v1/app.zip"));
    done("refused", fresh("https://github.com/o/app/releases/download/v1/no.zip"));
    c = fresh("https://api.test.example/missing"); curl_easy_setopt(c, 45, 1L); done("failonerror", c);
    done("missing", fresh("https://api.test.example/missing"));
    done("down", fresh("https://nocors.test.example/"));
    done("local", fresh("http://192.168.1.1/")); done("local2", fresh("http://localhost:8080/")); done("scheme", fresh("file:///etc/passwd"));
    c = fresh("https://api.test.example/slow"); curl_easy_setopt(c, 13, 1L); done("timeout", c);
    c = fresh("https://api.test.example/slow"); abort_at = 3; done("cancel", c);
    c = fresh("https://api.test.example/big"); got.stop = 100000; done("stopped", c);
    done("broken", fresh("https://api.test.example/broken"));
    char *e = curl_easy_escape(0, "a b/\xc3\xa9", 0); printf("NT escape %s\n", e); curl_free(e);
    printf("NT end\n"); _exit(0);
}
