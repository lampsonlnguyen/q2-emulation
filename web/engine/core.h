/* Q2 direct core: runs the Q2's MIPS32r2 Linux programs in one WebAssembly instance, without an
 * emulated board or kernel. cpu.c interprets, jit.c compiles hot code to WebAssembly, fs.c is the
 * file system (SquashFS below, memory above) and kernel.c answers the system calls. */
#ifndef Q2_CORE_H
#define Q2_CORE_H
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long long s64;
typedef unsigned long size_t;
#define NULL ((void *)0)
#define PAGE 4096u
#define PGUP(x) (((u32)(x) + PAGE - 1) & ~(PAGE - 1))
#define EXPORT(n) __attribute__((export_name(#n), used))
#define IMPORT(n) __attribute__((import_module("env"), import_name(#n)))
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define memcpy __builtin_memcpy
#define memset __builtin_memset
#define memmove __builtin_memmove

/* host */
IMPORT(js_log) void js_log(const char *s, u32 n);
IMPORT(js_now) double js_now(void);       /* ms, monotonic */
IMPORT(js_wall) double js_wall(void);     /* ms since 1970 */
IMPORT(js_jit) s32 js_jit(const u8 *code, u32 n, u32 funcs); /* first table slot, or -1 */
IMPORT(js_random) void js_random(void *p, u32 n);
IMPORT(js_audio) void js_audio(const void *p, u32 n);
IMPORT(js_net) void js_net(u32 id, const void *req, u32 n); /* n 0: nobody waits for it any more */
IMPORT(js_event) void js_event(u32 kind, u32 a, u32 b);

/* util.c */
void *xalloc(u32 n);          /* zeroed */
void xfree(void *p);
void *xrealloc(void *p, u32 n);
u32 region_alloc(u32 size);   /* 1 MB granules of zeroed linear memory; 0 when out of memory */
void region_free(u32 addr, u32 size); /* the caller has zeroed what it touched */
u32 slen(const char *s);
int scmp(const char *a, const char *b);
int sncmp(const char *a, const char *b, u32 n);
char *schr(const char *s, int c);
int mcmp(const void *a, const void *b, u32 n);
char *sdup(const char *s);
int fmt(char *o, u32 n, const char *f, ...);
void klog(const char *f, ...);

/* A page of guest code. Pages of the same file at the same address share one, so a program
 * started again finds its code compiled already. */
struct codepage {
    u32 ent[1024];   /* compiled entry: table slot << 10 | entry number; 0 = none */
    u8 cnt[1024];    /* times the interpreter started a block here; NOJIT = never compile */
    u32 vpage, ref;
    void *ino; u32 off, gen; /* identity, 0 for private pages */
    struct codepage *next;
    u32 slots;
};
enum { NOJIT = 255 };

struct undo { u32 addr, val; };
struct as {                    /* an address space */
    u32 base, size;            /* where it lies in linear memory */
    struct codepage **pages;   /* by guest page */
    u32 npages, ref, brk0, brk, mmap_top;
    struct vma *vmas;
    u32 touched_kb;
};

/* Keep the offsets in step with jit.c (OFF_*). */
struct cpu {
    u32 r[34];                 /* 0: r0..r31, hi = 32, lo = 33 */
    u32 pc;                    /* 136 */
    s32 fuel;                  /* 140 */
    u32 trap;                  /* 144 */
    u32 ll, llv;               /* 148, 152 */
    u32 tls;                   /* 156 */
    u32 fcc[8];                /* 160 */
    u64 f[32];                 /* 192 */
    u32 fcsr, base;            /* 448 */
    struct as *as;
    struct undo *undo; u32 nundo, undocap; /* a forked child still borrowing its parent's memory */
};
enum { T_NONE, T_SYSCALL, T_SEGV, T_ILL, T_BREAK, T_TRAP, T_FPE, T_BUS, T_UNDOFULL };

struct codepage *code_fault(struct as *as, u32 pc); /* the page there, if it holds code */
u32 interp_block(struct cpu *c, u32 pc);
u32 interp_logged(struct cpu *c, u32 pc);
void cpu_run(struct cpu *c);   /* until fuel runs out or a trap */
extern u64 stat_interp, stat_total;
/* jit.c */
void jit_request(struct cpu *c, u32 pc);
void jit_flush(void);
extern u32 jit_on, jit_threshold, stat_regions, stat_modules, stat_jitbytes;
extern double stat_jitms;
#endif
