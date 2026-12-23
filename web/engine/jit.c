/* Hot MIPS code to WebAssembly. A region is the part of one function that the interpreter has seen run,
 * up to its calls and returns. It becomes one WebAssembly function: guest registers are locals, loaded at
 * the entries that need them and stored at the exits that changed them, and its loops are real loops. */
#include "core.h"
IMPORT(js_slots) u32 js_slots(u32 n);
u32 jit_on = 1, jit_threshold = 24, stat_regions, stat_modules, stat_jitbytes;
double stat_jitms;
u32 jit_max = ~0u, jit_dump;                /* for finding a miscompiled region */

enum { MAXB = 160, MAXI = 2400, MAXQ = 64, BUF = 3 << 20 };
enum { K_FALL, K_COND, K_LIKELY, K_J, K_CALL, K_JR, K_JALR, K_SYSCALL, K_EXIT };
struct set { u64 g; u32 f; u32 pad; };     /* g: r0..31, hi, lo, fcc at 40..47 */
struct blk {
    u32 pc, n;                             /* n: instructions, with the branch and its delay slot */
    u32 kind, bpc;                         /* the branch's own address */
    u32 t1, t2; s32 s1, s2;                /* targets, and their blocks or -1 */
    struct set in, out, w, live;           /* maybe changed on entry and after; written; needed */
    u8 entry, head, needsel; u32 lab;
};
static struct blk B[MAXB];
static u32 nb, ninsn;
static u8 fmode[32];                       /* 1 single, 2 double, 3 both: kept as i64 */
static struct as *AS;
static u8 *buf; static u32 bp;
static u32 level;
static struct { struct as *as; u32 pc; } queue[MAXQ];
static u32 nq;

/* ---- emitting ---- */
static inline void o(u32 b) { buf[bp++] = b; }
static void uleb(u32 v) { do { u8 b = v & 127; v >>= 7; o(b | (v ? 128 : 0)); } while (v); }
static void sleb(s32 v) { for (;;) { u8 b = v & 127; v >>= 7; if ((v == 0 && !(b & 64)) || (v == -1 && (b & 64))) { o(b); return; } o(b | 128); } }
static void put5(u32 at, u32 v) { for (int k = 0; k < 5; k++) { buf[at + k] = (v & 127) | (k < 4 ? 128 : 0); v >>= 7; } }
/* locals: three parameters, then i32s, i64s, f32s, f64s */
enum { L_CPU, L_BASE, L_ENTRY, L_FUEL, L_T, L_COND, L_ADDR, L_SEL, L_G, L_FCC = L_G + 34, L_TMP = L_FCC + 8,
       L_TMP64, L_X, L_S = L_X + 32, L_D = L_S + 32 };
static void get(u32 l) { o(0x20); uleb(l); }
static void set_(u32 l) { o(0x21); uleb(l); }
static void tee(u32 l) { o(0x22); uleb(l); }
static void ci(s32 v) { o(0x41); sleb(v); }
static void rg(u32 r) { if (r) get(L_G + r); else ci(0); }
static void rs_(u32 r) { if (r) set_(L_G + r); else o(0x1a); }
static void mem(u32 op, u32 align, u32 off) { o(op); uleb(align); uleb(off); }
enum { OFF_FUEL = 140, OFF_TRAP = 144, OFF_LL = 148, OFF_LLV = 152, OFF_TLS = 156, OFF_FCC = 160, OFF_F = 192 };

static void f_gets(u32 f) { if (fmode[f] == 1) get(L_S + f); else { get(L_X + f); o(0xa7); o(0xbe); } }
static void f_getd(u32 f) { if (fmode[f] == 2) get(L_D + f); else { get(L_X + f); o(0xbf); } }
static void f_getw(u32 f) { if (fmode[f] == 1) { get(L_S + f); o(0xbc); } else { get(L_X + f); o(0xa7); } }
static void f_getl(u32 f) { if (fmode[f] == 2) { get(L_D + f); o(0xbd); } else get(L_X + f); }
static void f_sets(u32 f) { if (fmode[f] == 1) set_(L_S + f); else { o(0xbc); o(0xad); set_(L_X + f); } }
static void f_setd(u32 f) { if (fmode[f] == 2) set_(L_D + f); else { o(0xbd); set_(L_X + f); } }
static void f_setw(u32 f) { if (fmode[f] == 1) { o(0xbe); set_(L_S + f); } else { o(0xad); set_(L_X + f); } }
static void f_setl(u32 f) { if (fmode[f] == 2) { o(0xbf); set_(L_D + f); } else set_(L_X + f); }

static void load_set(struct set s) {
    for (u32 r = 1; r < 34; r++) if (s.g >> r & 1) { get(L_CPU); mem(0x28, 2, r * 4); set_(L_G + r); }
    for (u32 k = 0; k < 8; k++) if (s.g >> (40 + k) & 1) { get(L_CPU); mem(0x28, 2, OFF_FCC + 4 * k); set_(L_FCC + k); }
    for (u32 f = 0; f < 32; f++) if (s.f >> f & 1) {
        get(L_CPU);
        if (fmode[f] == 1) { mem(0x2a, 2, OFF_F + 8 * f); set_(L_S + f); }
        else if (fmode[f] == 2) { mem(0x2b, 3, OFF_F + 8 * f); set_(L_D + f); }
        else { mem(0x29, 3, OFF_F + 8 * f); set_(L_X + f); }
    }
}
static void store_set(struct set s) {
    for (u32 r = 1; r < 34; r++) if (s.g >> r & 1) { get(L_CPU); get(L_G + r); mem(0x36, 2, r * 4); }
    for (u32 k = 0; k < 8; k++) if (s.g >> (40 + k) & 1) { get(L_CPU); get(L_FCC + k); mem(0x36, 2, OFF_FCC + 4 * k); }
    for (u32 f = 0; f < 32; f++) if (s.f >> f & 1) {
        get(L_CPU);
        if (fmode[f] == 1) { get(L_S + f); mem(0x38, 2, OFF_F + 8 * f); }
        else if (fmode[f] == 2) { get(L_D + f); mem(0x39, 3, OFF_F + 8 * f); }
        else { get(L_X + f); mem(0x37, 3, OFF_F + 8 * f); }
    }
    get(L_CPU); get(L_FUEL); mem(0x36, 2, OFF_FUEL);
}
static void exit_const(struct set s, u32 pc) { store_set(s); ci(pc); o(0x0f); }
static void exit_local(struct set s, u32 l) { store_set(s); get(l); o(0x0f); }

/* ---- what an instruction reads and writes; 0 when only the interpreter knows it ---- */
#define G(r) ((r) ? 1ull << (r) : 0)
#define CC(k) (1ull << (40 + (k)))
static void fm(u32 f, u32 m) { fmode[f] |= m; }
static int rw(u32 i, struct set *R, struct set *W, int modes) {
    u32 rs = i >> 21 & 31, rt = i >> 16 & 31, rd = i >> 11 & 31, sa = i >> 6 & 31, fn = i & 63;
    R->g = W->g = 0; R->f = W->f = 0;
#define FR(q, m) do { R->f |= 1u << (q); if (modes) fm(q, m); } while (0)
#define FW(q, m) do { W->f |= 1u << (q); if (modes) fm(q, m); } while (0)
    switch (i >> 26) {
    case 0:
        switch (fn) {
        case 0: case 2: case 3: R->g = G(rt); W->g = G(rd); return 1;
        case 1: R->g = G(rs) | G(rd) | CC(rt >> 2); W->g = G(rd); return 1;
        case 4: case 6: case 7: R->g = G(rs) | G(rt); W->g = G(rd); return 1;
        case 10: case 11: R->g = G(rs) | G(rt) | G(rd); W->g = G(rd); return 1;
        case 15: return 1;
        case 16: R->g = G(32); W->g = G(rd); return 1;
        case 17: R->g = G(rs); W->g = G(32); return 1;
        case 18: R->g = G(33); W->g = G(rd); return 1;
        case 19: R->g = G(rs); W->g = G(33); return 1;
        case 24: case 25: R->g = G(rs) | G(rt); W->g = G(32) | G(33); return 1;
        case 26: case 27: R->g = G(rs) | G(rt) | G(32) | G(33); W->g = G(32) | G(33); return 1;
        case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: case 42: case 43:
            R->g = G(rs) | G(rt); W->g = G(rd); return 1;
        case 52: case 54: R->g = G(rs) | G(rt); return 1;
        }
        return 0;
    case 8: case 9: case 10: case 11: case 12: case 13: case 14: R->g = G(rs); W->g = G(rt); return 1;
    case 15: W->g = G(rt); return 1;
    case 17:
        switch (rs) {
        case 0: FR(rd, 1); W->g = G(rt); return 1;
        case 3: FR(rd, 3); W->g = G(rt); return 1;
        case 4: R->g = G(rt); if (modes) { fm(rd, 1); } FW(rd, 1); R->f |= 1u << rd; return 1;
        case 7: R->g = G(rt); FR(rd, 3); FW(rd, 3); return 1;
        case 16: case 17: {
            u32 m = rs == 16 ? 1 : 2;
            switch (fn) {
            case 0: case 1: case 2: case 3: FR(rd, m); FR(rt, m); FW(sa, m); return 1;
            case 4: case 5: case 6: case 7: case 21: case 22: FR(rd, m); FW(sa, m); return 1;
            case 8: case 9: case 10: case 11: FR(rd, m); FW(sa, 2); return 1;
            case 12: case 13: case 14: case 15: FR(rd, m); FW(sa, 1); return 1;
            case 17: FR(rd, m); FR(sa, m); FW(sa, m); R->g = CC(rt >> 2); return 1;
            case 18: case 19: FR(rd, m); FR(sa, m); FW(sa, m); R->g = G(rt); return 1;
            case 32: if (rs != 17) return 0; FR(rd, 2); FW(sa, 1); return 1;
            case 33: if (rs != 16) return 0; FR(rd, 1); FW(sa, 2); return 1;
            }
            if (fn >= 48) { FR(rd, m); FR(rt, m); W->g = CC(sa >> 2); return 1; }
            return 0;
        }
        case 20: case 21:
            if (fn != 32 && fn != 33) return 0;
            FR(rd, rs == 20 ? 1 : 2); FW(sa, fn == 32 ? 1 : 2); return 1;
        }
        return 0;
    case 19:
        switch (fn) {
        case 0: R->g = G(rs) | G(rt); FW(sa, 1); return 1;
        case 1: R->g = G(rs) | G(rt); FW(sa, 2); return 1;
        case 8: R->g = G(rs) | G(rt); FR(rd, 1); return 1;
        case 9: R->g = G(rs) | G(rt); FR(rd, 2); return 1;
        case 15: return 1;
        case 32: case 40: case 48: case 56: FR(rs, 1); FR(rt, 1); FR(rd, 1); FW(sa, 1); return 1;
        case 33: case 41: case 49: case 57: FR(rs, 2); FR(rt, 2); FR(rd, 2); FW(sa, 2); return 1;
        }
        return 0;
    case 28:
        switch (fn) {
        case 0: case 1: case 4: case 5: R->g = G(rs) | G(rt) | G(32) | G(33); W->g = G(32) | G(33); return 1;
        case 2: R->g = G(rs) | G(rt); W->g = G(rd); return 1;
        case 32: case 33: R->g = G(rs); W->g = G(rd); return 1;
        }
        return 0;
    case 31:
        switch (fn) {
        case 0: R->g = G(rs); W->g = G(rt); return 1;
        case 4: R->g = G(rs) | G(rt); W->g = G(rt); return 1;
        case 32: if (sa != 2 && sa != 16 && sa != 24) return 0; R->g = G(rt); W->g = G(rd); return 1;
        case 59: if (rd != 29) return 0; W->g = G(rt); return 1;
        }
        return 0;
    case 32: case 33: case 35: case 36: case 37: case 48: R->g = G(rs); W->g = G(rt); return 1;
    case 34: case 38: case 56: R->g = G(rs) | G(rt); W->g = G(rt); return 1;
    case 40: case 41: case 42: case 43: case 46: R->g = G(rs) | G(rt); return 1;
    case 47: case 51: return 1;
    case 49: R->g = G(rs); FW(rt, 1); return 1;
    case 53: R->g = G(rs); FW(rt, 2); return 1;
    case 57: R->g = G(rs); FR(rt, 1); return 1;
    case 61: R->g = G(rs); FR(rt, 2); return 1;
    }
    return 0;
}

/* ---- one instruction ---- */
static u32 at_offset(u32 rs, s32 imm) { /* leaves the address's base part; returns the constant part */
    get(L_BASE);
    if (rs) { get(L_G + rs); o(0x6a); }
    if (imm < 0) { ci(imm); o(0x6a); return 0; }
    return imm;
}
static void addr_reg(u32 rs, s32 imm) { rg(rs); if (imm) { ci(imm); o(0x6a); } }
static void op2(u32 a, u32 b, u32 op, u32 d) { rg(a); rg(b); o(op); rs_(d); }
static void opi(u32 a, s32 v, u32 op, u32 d) { rg(a); ci(v); o(op); rs_(d); }
static void hilo_from64(void) { tee(L_TMP64); o(0xa7); set_(L_G + 33); get(L_TMP64); o(0x42); o(32); o(0x88); o(0xa7); set_(L_G + 32); }
static void fcmp(u32 fn, u32 a, u32 b, int d) {
    void (*g)(u32) = d ? f_getd : f_gets;
    u32 eq = d ? 0x61 : 0x5b, ne = eq + 1, lt = eq + 2, gt = eq + 3, le = eq + 4, ge = eq + 5;
#define P(x, y, op) do { g(x); g(y); o(op); } while (0)
    switch (fn & 7) {
    case 0: ci(0); break;
    case 1: P(a, a, ne); P(b, b, ne); o(0x72); break;
    case 2: P(a, b, eq); break;
    case 3: P(a, b, lt); P(a, b, gt); o(0x72); o(0x45); break;
    case 4: P(a, b, lt); break;
    case 5: P(a, b, ge); o(0x45); break;
    case 6: P(a, b, le); break;
    case 7: P(a, b, gt); o(0x45); break;
    }
}
/* the word holding an unaligned address, and that address's place in it: L_ADDR = address, L_TMP = 8 * k */
static void word_of(u32 rs, s32 imm) {
    addr_reg(rs, imm); tee(L_ADDR); ci(3); o(0x71); ci(3); o(0x74); set_(L_TMP);
    get(L_ADDR); ci(-4); o(0x71); get(L_BASE); o(0x6a); set_(L_ADDR);
}
static void insn(u32 i, u32 pc, struct set dirty) {
    u32 rs = i >> 21 & 31, rt = i >> 16 & 31, rd = i >> 11 & 31, sa = i >> 6 & 31, fn = i & 63;
    s32 imm = (s16)i; u32 off;
    switch (i >> 26) {
    case 0:
        switch (fn) {
        case 0: if (!rd) return; if (sa) opi(rt, sa, 0x74, rd); else { rg(rt); rs_(rd); } return;
        case 2: opi(rt, sa, rs & 1 ? 0x78 : 0x76, rd); return;
        case 3: opi(rt, sa, 0x75, rd); return;
        case 1: get(L_FCC + (rt >> 2)); if (!(rt & 1)) o(0x45); o(0x04); o(0x40); rg(rs); rs_(rd); o(0x0b); return;
        case 4: op2(rt, rs, 0x74, rd); return;
        case 6: op2(rt, rs, sa & 1 ? 0x78 : 0x76, rd); return;
        case 7: op2(rt, rs, 0x75, rd); return;
        case 10: if (rd) { rg(rd); rg(rs); rg(rt); o(0x1b); rs_(rd); } return;
        case 11: if (rd) { rg(rs); rg(rd); rg(rt); o(0x1b); rs_(rd); } return;
        case 15: return;
        case 16: get(L_G + 32); rs_(rd); return;
        case 17: rg(rs); set_(L_G + 32); return;
        case 18: get(L_G + 33); rs_(rd); return;
        case 19: rg(rs); set_(L_G + 33); return;
        case 24: case 25: rg(rs); o(fn == 24 ? 0xac : 0xad); rg(rt); o(fn == 24 ? 0xac : 0xad); o(0x7e); hilo_from64(); return;
        case 26:
            rg(rt); o(0x04); o(0x40);
            rg(rt); ci(-1); o(0x46); o(0x04); o(0x40); ci(0); rg(rs); o(0x6b); set_(L_G + 33); ci(0); set_(L_G + 32);
            o(0x05); rg(rs); rg(rt); o(0x6d); rg(rs); rg(rt); o(0x6f); set_(L_G + 32); set_(L_G + 33); o(0x0b); o(0x0b); return;
        case 27: rg(rt); o(0x04); o(0x40); rg(rs); rg(rt); o(0x6e); rg(rs); rg(rt); o(0x70); set_(L_G + 32); set_(L_G + 33); o(0x0b); return;
        case 32: case 33: if (!rt || !rs) { rg(rt ? rt : rs); rs_(rd); } else op2(rs, rt, 0x6a, rd); return;
        case 34: case 35: op2(rs, rt, 0x6b, rd); return;
        case 36: op2(rs, rt, 0x71, rd); return;
        case 37: if (!rt || !rs) { rg(rt ? rt : rs); rs_(rd); } else op2(rs, rt, 0x72, rd); return;
        case 38: op2(rs, rt, 0x73, rd); return;
        case 39: rg(rs); rg(rt); o(0x72); ci(-1); o(0x73); rs_(rd); return;
        case 42: op2(rs, rt, 0x48, rd); return;
        case 43: op2(rs, rt, 0x49, rd); return;
        case 52: case 54: /* the interpreter runs it again and raises the trap */
            rg(rs); rg(rt); o(fn == 52 ? 0x46 : 0x47); o(0x04); o(0x40); exit_const(dirty, pc); o(0x0b); return;
        }
        return;
    case 8: case 9: if (!rs) { ci(imm); rs_(rt); } else opi(rs, imm, 0x6a, rt); return;
    case 10: opi(rs, imm, 0x48, rt); return;
    case 11: opi(rs, imm, 0x49, rt); return;
    case 12: opi(rs, (u16)i, 0x71, rt); return;
    case 13: opi(rs, (u16)i, 0x72, rt); return;
    case 14: opi(rs, (u16)i, 0x73, rt); return;
    case 15: ci(i << 16); rs_(rt); return;
    case 17:
        switch (rs) {
        case 0: f_getw(rd); rs_(rt); return;
        case 3: get(L_X + rd); o(0x42); o(32); o(0x88); o(0xa7); rs_(rt); return;
        case 4:
            if (fmode[rd] == 1) { rg(rt); f_setw(rd); }
            else { get(L_X + rd); o(0x42); o(32); o(0x88); o(0x42); o(32); o(0x86); rg(rt); o(0xad); o(0x84); set_(L_X + rd); }
            return;
        case 7: get(L_X + rd); o(0xa7); o(0xad); rg(rt); o(0xad); o(0x42); o(32); o(0x86); o(0x84); set_(L_X + rd); return;
        case 16: case 17: {
            int d = rs == 17;
            void (*g)(u32) = d ? f_getd : f_gets; void (*s)(u32) = d ? f_setd : f_sets;
            u32 k = d ? 0xa0 : 0x92;     /* add, sub, mul, div follow */
            switch (fn) {
            case 0: case 1: case 2: case 3: g(rd); g(rt); o(k + fn); s(sa); return;
            case 4: g(rd); o(d ? 0x9f : 0x91); s(sa); return;
            case 5: g(rd); o(d ? 0x99 : 0x8b); s(sa); return;
            case 6: g(rd); s(sa); return;
            case 7: g(rd); o(d ? 0x9a : 0x8c); s(sa); return;
            case 21: case 22:
                if (d) { o(0x44); for (int q = 0; q < 6; q++) o(0); o(0xf0); o(0x3f); } else { o(0x43); o(0); o(0); o(0x80); o(0x3f); }
                g(rd); if (fn == 22) o(d ? 0x9f : 0x91); o(k + 3); s(sa); return;
            case 8: case 12: g(rd); o(d ? 0x9e : 0x90); break;
            case 9: case 13: g(rd); break;
            case 10: case 14: g(rd); o(d ? 0x9b : 0x8d); break;
            case 11: case 15: g(rd); o(d ? 0x9c : 0x8e); break;
            case 17: g(rd); g(sa); get(L_FCC + (rt >> 2)); if (!(rt & 1)) o(0x45); o(0x1b); s(sa); return;
            case 18: g(rd); g(sa); rg(rt); o(0x45); o(0x1b); s(sa); return;
            case 19: g(rd); g(sa); rg(rt); o(0x1b); s(sa); return;
            case 32: f_getd(rd); o(0xb6); f_sets(sa); return;
            case 33: f_gets(rd); o(0xbb); f_setd(sa); return;
            default: fcmp(fn, rd, rt, d); set_(L_FCC + (sa >> 2)); return;
            }
            o(0xfc);
            if (fn < 12) { o(d ? 6 : 4); f_setl(sa); } else { o(d ? 2 : 0); f_setw(sa); }
            return;
        }
        case 20: f_getw(rd); if (fn == 32) { o(0xb2); f_sets(sa); } else { o(0xb7); f_setd(sa); } return;
        case 21: f_getl(rd); if (fn == 32) { o(0xb4); f_sets(sa); } else { o(0xb9); f_setd(sa); } return;
        }
        return;
    case 19: {
        if (fn == 15) return;
        if (fn < 16) {
            get(L_BASE); rg(rs); o(0x6a); rg(rt); o(0x6a);
            if (fn == 0) { mem(0x2a, 0, 0); f_sets(sa); }
            else if (fn == 1) { mem(0x2b, 0, 0); f_setd(sa); }
            else if (fn == 8) { f_gets(rd); mem(0x38, 0, 0); }
            else { f_getd(rd); mem(0x39, 0, 0); }
            return;
        }
        int d = fn & 1;
        void (*g)(u32) = d ? f_getd : f_gets; u32 k = d ? 0xa0 : 0x92;
        g(rd); g(rt); o(k + 2); g(rs); o(fn & 8 ? k + 1 : k);
        if (fn >= 48) o(d ? 0x9a : 0x8c);
        (d ? f_setd : f_sets)(sa);
        return;
    }
    case 28:
        switch (fn) {
        case 0: case 1: case 4: case 5: {
            u32 x = fn & 1 ? 0xad : 0xac;
            get(L_G + 32); o(0xad); o(0x42); o(32); o(0x86); get(L_G + 33); o(0xad); o(0x84);
            rg(rs); o(x); rg(rt); o(x); o(0x7e); o(fn & 4 ? 0x7d : 0x7c); hilo_from64(); return;
        }
        case 2: op2(rs, rt, 0x6c, rd); return;
        case 32: rg(rs); o(0x67); rs_(rd); return;
        case 33: rg(rs); ci(-1); o(0x73); o(0x67); rs_(rd); return;
        }
        return;
    case 31:
        switch (fn) {
        case 0: { u32 w = rd + 1; rg(rs); if (sa) { ci(sa); o(0x76); } if (w + sa < 32) { ci((1u << w) - 1); o(0x71); } rs_(rt); return; }
        case 4: {
            u32 w = rd - sa + 1, m = (w >= 32 ? ~0u : (1u << w) - 1) << sa;
            rg(rt); ci(~m); o(0x71); rg(rs); if (sa) { ci(sa); o(0x74); } ci(m); o(0x71); o(0x72); rs_(rt); return;
        }
        case 32:
            if (sa == 2) { rg(rt); ci(0xff00ff); o(0x71); ci(8); o(0x74); rg(rt); ci(8); o(0x76); ci(0xff00ff); o(0x71); o(0x72); rs_(rd); }
            else { rg(rt); o(sa == 16 ? 0xc0 : 0xc1); rs_(rd); }
            return;
        case 59: get(L_CPU); mem(0x28, 2, OFF_TLS); rs_(rt); return;
        }
        return;
    case 32: off = at_offset(rs, imm); mem(0x2c, 0, off); rs_(rt); return;
    case 33: off = at_offset(rs, imm); mem(0x2e, 0, off); rs_(rt); return;
    case 35: off = at_offset(rs, imm); mem(0x28, 0, off); rs_(rt); return;
    case 36: off = at_offset(rs, imm); mem(0x2d, 0, off); rs_(rt); return;
    case 37: off = at_offset(rs, imm); mem(0x2f, 0, off); rs_(rt); return;
    case 40: off = at_offset(rs, imm); rg(rt); mem(0x3a, 0, off); return;
    case 41: off = at_offset(rs, imm); rg(rt); mem(0x3b, 0, off); return;
    case 43: off = at_offset(rs, imm); rg(rt); mem(0x36, 0, off); return;
    case 49: off = at_offset(rs, imm); mem(0x2a, 0, off); f_sets(rt); return;
    case 53: off = at_offset(rs, imm); mem(0x2b, 0, off); f_setd(rt); return;
    case 57: off = at_offset(rs, imm); f_gets(rt); mem(0x38, 0, off); return;
    case 61: off = at_offset(rs, imm); f_getd(rt); mem(0x39, 0, off); return;
    case 34:
        word_of(rs, imm);
        rg(rt); ci(0xffffff); get(L_TMP); o(0x76); o(0x71);
        get(L_ADDR); mem(0x28, 2, 0); ci(24); get(L_TMP); o(0x6b); o(0x74); o(0x72); rs_(rt); return;
    case 38:
        word_of(rs, imm);
        rg(rt); ci(-1); get(L_TMP); o(0x76); ci(-1); o(0x73); o(0x71);
        get(L_ADDR); mem(0x28, 2, 0); get(L_TMP); o(0x76); o(0x72); rs_(rt); return;
    case 42:
        word_of(rs, imm); ci(24); get(L_TMP); o(0x6b); set_(L_TMP);
        get(L_ADDR);
        get(L_ADDR); mem(0x28, 2, 0); ci(-1); get(L_TMP); o(0x76); ci(-1); o(0x73); o(0x71);
        rg(rt); get(L_TMP); o(0x76); o(0x72); mem(0x36, 2, 0); return;
    case 46:
        word_of(rs, imm);
        get(L_ADDR);
        get(L_ADDR); mem(0x28, 2, 0); ci(-1); get(L_TMP); o(0x74); ci(-1); o(0x73); o(0x71);
        rg(rt); get(L_TMP); o(0x74); o(0x72); mem(0x36, 2, 0); return;
    case 48:
        addr_reg(rs, imm); set_(L_ADDR);
        get(L_CPU); get(L_ADDR); mem(0x36, 2, OFF_LL);
        get(L_CPU); get(L_BASE); get(L_ADDR); o(0x6a); mem(0x28, 2, 0); tee(L_TMP); mem(0x36, 2, OFF_LLV);
        get(L_TMP); rs_(rt); return;
    case 56:
        addr_reg(rs, imm); set_(L_ADDR);
        get(L_CPU); mem(0x28, 2, OFF_LL); get(L_ADDR); o(0x46);
        get(L_BASE); get(L_ADDR); o(0x6a); mem(0x28, 2, 0); get(L_CPU); mem(0x28, 2, OFF_LLV); o(0x46); o(0x71); tee(L_TMP);
        o(0x04); o(0x40); get(L_BASE); get(L_ADDR); o(0x6a); rg(rt); mem(0x36, 2, 0); o(0x0b);
        get(L_CPU); ci(-1); mem(0x36, 2, OFF_LL);
        get(L_TMP); rs_(rt); return;
    }
}

/* ---- finding the region ---- */
static inline u32 code(u32 pc) { return *(u32 *)(AS->base + pc); }
static struct codepage *page_of(u32 pc) { return pc >= AS->size ? NULL : AS->pages[pc >> 12] ? AS->pages[pc >> 12] : code_fault(AS, pc); }
/* 0: not a branch. Else the kind, with its targets. */
static u32 branch(u32 i, u32 pc, u32 *t1, u32 *t2) {
    u32 op = i >> 26, rs = i >> 21 & 31, rt = i >> 16 & 31, fn = i & 63;
    u32 rel = pc + 4 + ((s32)(s16)i << 2);
    *t2 = pc + 8; *t1 = rel;
    switch (op) {
    case 0: if (fn == 8) return K_JR; if (fn == 9) return K_JALR; if (fn == 12) { *t2 = pc + 4; return K_SYSCALL; } return 0;
    case 1:
        if (rt <= 1) return K_COND;
        if (rt <= 3) return K_LIKELY;
        if (rt == 17 && rs == 0) return rel == pc + 8 ? K_J : K_CALL;
        return 0;
    case 2: *t1 = ((pc + 4) & 0xf0000000) | (i & 0x3ffffff) << 2; return K_J;
    case 3: *t1 = ((pc + 4) & 0xf0000000) | (i & 0x3ffffff) << 2; return K_CALL;
    case 4: if (rs == rt) return K_J; /* fall through */
    case 5: case 6: case 7: return K_COND;
    case 20: case 21: case 22: case 23: return K_LIKELY;
    case 17: if (rs == 8) return rt & 2 ? K_LIKELY : K_COND; return 0;
    }
    return 0;
}
static u32 cond_reads(u32 i) { u32 op = i >> 26; return op == 4 || op == 5 || op == 20 || op == 21 ? 3 : op == 17 ? 0 : 1; }
static u32 find(u32 pc) { for (u32 k = 0; k < nb; k++) if (B[k].pc == pc) return k; return ~0u; }
static int seen(u32 pc, u32 start) {       /* worth having in this region */
    struct codepage *cp = page_of(pc);
    if (!cp || pc & 3) return 0;
    if (pc == start) return 1;
    u32 k = pc >> 2 & 1023;
    return cp->cnt[k] && cp->cnt[k] != NOJIT && !cp->ent[k];
}
static void lead(u32 pc, u32 start, int entry) {
    if (!seen(pc, start) || (pc > start ? pc - start : start - pc) > 65536) return;
    u32 k = find(pc);
    if (k == ~0u) { if (nb == MAXB) return; k = nb++; memset(&B[k], 0, sizeof B[k]); B[k].pc = pc; }
    if (entry) B[k].entry = 1;
}
static int plain(u32 i) { struct set R, W; return rw(i, &R, &W, 0); }
static int discover(u32 start) {
    nb = ninsn = 0; memset(fmode, 0, sizeof fmode);
    lead(start, start, 1);
    for (u32 k = 0; k < nb; k++) {
        u32 pc = B[k].pc, n = 0;
        for (;; pc += 4, n++) {
            if (!page_of(pc) || !page_of(pc + 4) || n > 400) break;
            u32 i = code(pc), t1, t2, kd = branch(i, pc, &t1, &t2);
            if (kd == K_SYSCALL) { lead(t2, start, 1); break; }
            if (kd) {
                if (!plain(code(pc + 4))) break;
                if (kd == K_COND || kd == K_LIKELY || kd == K_J) lead(t1, start, 0);
                if (kd == K_COND || kd == K_LIKELY) lead(t2, start, 0);
                if (kd == K_CALL || kd == K_JALR) lead(t2, start, 1);
                break;
            }
            if (!plain(i)) break;
        }
        ninsn += n;
        if (ninsn > MAXI) { nb = nb < k + 1 ? nb : k + 1; break; }
    }
    /* sort by address, then cut each block at the next one's start */
    for (u32 a = 1; a < nb; a++) { struct blk t = B[a]; u32 b = a; while (b && B[b - 1].pc > t.pc) { B[b] = B[b - 1]; b--; } B[b] = t; }
    ninsn = 0;
    for (u32 k = 0; k < nb; k++) {
        struct blk *b = &B[k];
        u32 stop = k + 1 < nb ? B[k + 1].pc : ~0u, pc = b->pc;
        b->kind = K_EXIT; b->s1 = b->s2 = -1; b->n = 0;
        for (;; pc += 4) {
            if (pc == stop) { b->kind = K_FALL; b->t2 = pc; b->bpc = pc; break; }
            if (!page_of(pc) || !page_of(pc + 4) || b->n > 400) { b->bpc = pc; break; }
            u32 i = code(pc), t1, t2, kd = branch(i, pc, &t1, &t2);
            if (kd == K_SYSCALL) { b->kind = kd; b->t2 = t2; b->bpc = pc; b->n++; break; }
            if (kd) {
                if (!plain(code(pc + 4))) { b->bpc = pc; break; }
                b->kind = kd; b->t1 = t1; b->t2 = t2; b->bpc = pc; b->n += 2; break;
            }
            if (!plain(i)) { b->bpc = pc; break; }
            b->n++;
        }
        ninsn += b->n;
        if (b->kind == K_COND || b->kind == K_LIKELY || b->kind == K_J) b->s1 = (s32)find(b->t1);
        if (b->kind == K_COND || b->kind == K_LIKELY || b->kind == K_FALL) b->s2 = (s32)find(b->t2);
    }
    u32 k = find(start);
    return !(B[k].n == 0 && B[k].kind == K_EXIT); /* nothing here to compile */
}
static struct set or_(struct set a, struct set b) { a.g |= b.g; a.f |= b.f; return a; }
static int same(struct set a, struct set b) { return a.g == b.g && a.f == b.f; }
static void branch_reads(u32 i, u32 kd, struct set *R) {
    u32 rs = i >> 21 & 31, rt = i >> 16 & 31;
    R->g = 0; R->f = 0;
    if (kd == K_COND || kd == K_LIKELY) {
        if (i >> 26 == 17) R->g = CC(rt >> 2);
        else { u32 m = cond_reads(i); if (m & 1) R->g |= G(rs); if (m & 2) R->g |= G(rt); }
    } else if (kd == K_JR || kd == K_JALR) R->g = G(rs);
}
static u32 link_reg(u32 i, u32 kd) {
    if (kd == K_CALL) return 31;
    if (kd == K_JALR) return i >> 11 & 31;
    if (kd == K_J && i >> 26 == 1) return 31; /* bal to the next instruction but one */
    return 0;
}
static u32 body_len(struct blk *b) { return (b->bpc - b->pc) / 4; }
static int has_delay(struct blk *b) { return b->kind >= K_COND && b->kind <= K_JALR; }
static void analyse(void) {
    struct set R, W;
    for (u32 k = 0; k < nb; k++) {
        struct blk *b = &B[k];
        b->w.g = 0; b->w.f = 0;
        u32 n = body_len(b);
        for (u32 q = 0; q < n; q++) { rw(code(b->pc + 4 * q), &R, &W, 1); b->w = or_(b->w, W); }
        if (has_delay(b)) { rw(code(b->bpc + 4), &R, &W, 1); b->w = or_(b->w, W); b->w.g |= G(link_reg(code(b->bpc), b->kind)); }
        b->in.g = 0; b->in.f = 0; b->out = b->w; b->live = b->in;
    }
    for (int more = 1; more;) {
        more = 0;
        for (u32 k = 0; k < nb; k++) {
            struct blk *b = &B[k];
            s32 s[2] = { b->s1, b->s2 };
            for (int q = 0; q < 2; q++) if (s[q] >= 0) {
                struct blk *t = &B[s[q]]; struct set v = or_(t->in, b->out);
                if (!same(v, t->in)) { t->in = v; t->out = or_(t->out, v); more = 1; }
            }
        }
    }
    for (int more = 1; more;) {
        more = 0;
        for (u32 k = nb; k--;) {
            struct blk *b = &B[k];
            struct set L = { 0, 0, 0 };
            if (b->s1 >= 0) L = or_(L, B[b->s1].live);
            if (b->s2 >= 0) L = or_(L, B[b->s2].live);
            int two = b->kind == K_COND || b->kind == K_LIKELY;
            if ((two && (b->s1 < 0 || b->s2 < 0)) || (b->kind == K_J && b->s1 < 0) || (b->kind == K_FALL && b->s2 < 0) || b->kind >= K_CALL) L = or_(L, b->out);
            u32 i = code(b->bpc);
            if (has_delay(b)) {
                rw(code(b->bpc + 4), &R, &W, 0);
                if (b->kind != K_LIKELY) { L.g &= ~W.g; L.f &= ~W.f; }
                L = or_(L, R);
                L.g &= ~G(link_reg(i, b->kind));
                branch_reads(i, b->kind, &R); L = or_(L, R);
            }
            for (u32 q = body_len(b); q--;) {
                u32 x = code(b->pc + 4 * q);
                rw(x, &R, &W, 0);
                L.g &= ~W.g; L.f &= ~W.f; L = or_(L, R);
                if (x >> 26 == 0 && ((x & 63) == 52 || (x & 63) == 54)) L = or_(L, b->out);
            }
            L = or_(L, b->in); /* a loop's head can leave when the time is up */
            if (!same(L, b->live)) { b->live = L; more = 1; }
        }
    }
}

/* ---- control flow ---- */
static void go(s32 s, u32 pc, struct set dirty) {
    if (s < 0) { exit_const(dirty, pc); return; }
    if (B[s].needsel) { ci(s); set_(L_SEL); }
    o(0x0c); uleb(level - B[s].lab);
}
static void cond_code(u32 i) {
    u32 op = i >> 26, rs = i >> 21 & 31, rt = i >> 16 & 31;
    if (op == 17) { get(L_FCC + (rt >> 2)); if (!(rt & 1)) o(0x45); return; }
    if (op == 1) { rg(rs); ci(0); o(rt & 1 ? 0x4e : 0x48); return; }
    switch (op & 3) {
    case 0: case 1: {
        int ne = op & 1;
        if (!rt || !rs) { rg(rt ? rt : rs); if (!ne) o(0x45); }
        else { rg(rs); rg(rt); o(ne ? 0x47 : 0x46); }
        return;
    }
    case 2: rg(rs); ci(0); o(0x4c); return;
    default: rg(rs); ci(0); o(0x4a); return;
    }
}
static int fusible(u32 a, u32 b) { /* lwl+lwr or swl+swr of one unaligned word, either way round */
    u32 oa = a >> 26, ob = b >> 26;
    if ((a ^ b) & 0x03ff0000) return 0;
    if ((oa == 34 && ob == 38) || (oa == 42 && ob == 46)) return (s16)a == (s16)b + 3 && (oa == 42 || (a >> 21 & 31) != (a >> 16 & 31));
    if ((oa == 38 && ob == 34) || (oa == 46 && ob == 42)) return (s16)b == (s16)a + 3 && (oa == 46 || (a >> 21 & 31) != (a >> 16 & 31));
    return 0;
}
static void emit_block(u32 k) {
    struct blk *b = &B[k];
    struct set d = b->in, R, W;
    if (b->head) { get(L_FUEL); ci(0); o(0x48); o(0x04); o(0x40); exit_const(b->in, b->pc); o(0x0b); }
    if (b->n) { get(L_FUEL); ci(b->n); o(0x6b); set_(L_FUEL); }
    u32 n = body_len(b);
    for (u32 q = 0; q < n; q++) {
        u32 i = code(b->pc + 4 * q);
        if (q + 1 < n) {
            u32 j = code(b->pc + 4 * q + 4);
            if (fusible(i, j)) {
                u32 lo = i >> 26 == 38 || i >> 26 == 46 ? i : j;
                insn(((lo >> 26 == 38 ? 35u : 43u) << 26) | (lo & 0x3ffffff), b->pc + 4 * q, d);
                rw(i, &R, &W, 0); d = or_(d, W); q++; continue;
            }
        }
        insn(i, b->pc + 4 * q, d);
        rw(i, &R, &W, 0); d = or_(d, W);
    }
    u32 i = code(b->bpc);
    switch (b->kind) {
    case K_FALL: go(b->s2, b->t2, b->out); return;
    case K_EXIT: exit_const(d, b->bpc); return;
    case K_SYSCALL: get(L_CPU); ci(T_SYSCALL); mem(0x36, 2, OFF_TRAP); exit_const(d, b->t2); return;
    }
    u32 ds = code(b->bpc + 4), lr = link_reg(i, b->kind);
    rw(ds, &R, &W, 0);
    struct set br; branch_reads(i, b->kind, &br);
    if (b->kind == K_COND) {
        int late = !(W.g & br.g);
        if (!late) { cond_code(i); set_(L_COND); }
        insn(ds, b->bpc + 4, d);
        if (late) cond_code(i); else get(L_COND);
        if (b->s1 >= 0 && !B[b->s1].needsel) { o(0x0d); uleb(level - B[b->s1].lab); }
        else { o(0x04); o(0x40); level++; go(b->s1, b->t1, b->out); o(0x0b); level--; }
        go(b->s2, b->t2, b->out);
        return;
    }
    if (b->kind == K_LIKELY) {
        cond_code(i); o(0x04); o(0x40); level++;
        insn(ds, b->bpc + 4, d); go(b->s1, b->t1, b->out);
        o(0x0b); level--;
        go(b->s2, b->t2, b->out);
        return;
    }
    if (b->kind == K_JR || b->kind == K_JALR) { rg(i >> 21 & 31); set_(L_T); }
    if (lr) { ci(b->bpc + 8); set_(L_G + lr); }
    insn(ds, b->bpc + 4, d);
    if (b->kind == K_J) go(b->s1, b->t1, b->out);
    else if (b->kind == K_CALL) exit_const(b->out, b->t1);
    else exit_local(b->out, L_T);
}

/* Strongly connected parts (Tarjan), in reverse order of flow. Edges to an active loop's heads are cut. */
static u16 t_idx[MAXB], t_low[MAXB], t_stack[MAXB]; static u8 t_on[MAXB], t_in[MAXB];
static u32 t_n, t_sp;
struct parts { u16 *node; u16 *end; u32 n, used; };
static void tarjan(u32 v, struct parts *p) {
    t_idx[v] = t_low[v] = ++t_n; t_stack[t_sp++] = v; t_on[v] = 1;
    s32 s[2] = { B[v].s2, B[v].s1 };
    for (int q = 0; q < 2; q++) {
        s32 w = s[q];
        if (w < 0 || !t_in[w] || B[w].head) continue;
        if (!t_idx[w]) { tarjan(w, p); if (t_low[w] < t_low[v]) t_low[v] = t_low[w]; }
        else if (t_on[w] && t_idx[w] < t_low[v]) t_low[v] = t_idx[w];
    }
    if (t_low[v] == t_idx[v]) {
        u32 w;
        do { w = t_stack[--t_sp]; t_on[w] = 0; p->node[p->used++] = w; } while (w != v);
        p->end[p->n++] = p->used;
    }
}
static void br_table(u32 sel, const u16 *t, u32 n) { /* t: blocks to reach, by their number */
    u32 lo = ~0u, hi = 0;
    for (u32 k = 0; k < n; k++) { if (t[k] < lo) lo = t[k]; if (t[k] > hi) hi = t[k]; }
    get(sel); if (lo) { ci(lo); o(0x6b); }
    o(0x0e); uleb(hi - lo);
    for (u32 v = lo; v < hi; v++) { u32 g = hi; for (u32 k = 0; k < n; k++) if (t[k] == v) g = v; uleb(level - B[g].lab); }
    uleb(level - B[hi].lab);
}
static u16 entries[MAXB]; static u32 nent;
static void emit_set(const u16 *nodes, u32 n, const u16 *heads, u32 nheads); /* heads: what to dispatch to; NULL = the function's entries */
static u32 heads_of(const u16 *c, u32 n, u16 *out) {
    static u8 in[MAXB]; u32 m = 0;
    for (u32 k = 0; k < n; k++) in[c[k]] = 1;
    for (u32 k = 0; k < n; k++) {
        u32 h = B[c[k]].entry;
        for (u32 q = 0; q < nb && !h; q++) if (!in[q] && (B[q].s1 == c[k] || B[q].s2 == c[k])) h = 1;
        if (h) out[m++] = c[k];
    }
    for (u32 k = 0; k < n; k++) in[c[k]] = 0;
    if (!m) out[m++] = c[0];
    return m;
}
static int is_loop(const u16 *c, u32 n) { return n > 1 || ((B[c[0]].s1 == c[0] || B[c[0]].s2 == c[0]) && !B[c[0]].head); }
static void emit_set(const u16 *nodes, u32 n, const u16 *heads, u32 nheads) {
    u16 *mem_ = xalloc(n * 8);
    struct parts p = { mem_, mem_ + n, 0, 0 };
    memset(t_in, 0, sizeof t_in); memset(t_idx, 0, sizeof t_idx); t_n = t_sp = 0;
    for (u32 k = 0; k < n; k++) t_in[nodes[k]] = 1;
    for (u32 k = 0; k < n; k++) if (!t_idx[nodes[k]]) tarjan(nodes[k], &p);
    u16 *hs = mem_ + 2 * n;
    /* part 0 comes last in the flow, so its label is the outermost */
    for (u32 c = 0; c < p.n; c++) {
        u32 a = c ? p.end[c - 1] : 0, len = p.end[c] - a;
        o(0x02); o(0x40); level++;
        u32 m = 1; hs[0] = p.node[a];
        if (is_loop(p.node + a, len)) m = heads_of(p.node + a, len, hs);
        /* the enclosing loop's heads keep the loop's own label */
        for (u32 k = 0; k < m; k++) if (!B[hs[k]].head) { B[hs[k]].lab = level; B[hs[k]].needsel = m > 1; }
    }
    /* a loop's heads are inside this set: reach them by labels of their own for the dispatch */
    static u32 hl[MAXB]; static u8 hsel[MAXB];
    if (heads) {
        for (u32 k = 0; k < nheads; k++) { hl[heads[k]] = B[heads[k]].lab; hsel[heads[k]] = B[heads[k]].needsel; }
        for (u32 c = 0; c < p.n; c++) { /* with their edges cut, each head is a part alone */
            u32 a = c ? p.end[c - 1] : 0;
            for (u32 q = a; q < p.end[c]; q++) if (B[p.node[q]].head) B[p.node[q]].lab = level - (p.n - 1 - c);
        }
        if (nheads > 1) br_table(L_SEL, heads, nheads);
        else { o(0x0c); uleb(level - B[heads[0]].lab); }
        for (u32 k = 0; k < nheads; k++) { B[heads[k]].lab = hl[heads[k]]; B[heads[k]].needsel = hsel[heads[k]]; }
    } else {
        if (nent == 1) { load_set(B[entries[0]].live); go(entries[0], 0, B[0].in); }
        else {
            for (u32 k = 0; k < nent; k++) { o(0x02); o(0x40); level++; }
            get(L_ENTRY); o(0x0e); uleb(nent - 1); for (u32 k = 0; k < nent; k++) uleb(k);
            for (u32 k = 0; k < nent; k++) { o(0x0b); level--; load_set(B[entries[k]].live); go(entries[k], 0, B[0].in); }
        }
    }
    for (u32 c = p.n; c--;) {
        u32 a = c ? p.end[c - 1] : 0, len = p.end[c] - a;
        o(0x0b); level--;
        if (!is_loop(p.node + a, len)) { emit_block(p.node[a]); continue; }
        u32 m = heads_of(p.node + a, len, hs);
        o(0x03); o(0x40); level++;
        for (u32 k = 0; k < m; k++) { struct blk *b = &B[hs[k]]; b->lab = level; b->needsel = m > 1; b->head = 1; }
        u16 *mine = xalloc(m * 2); memcpy(mine, hs, m * 2);
        emit_set(p.node + a, len, mine, m);
        for (u32 k = 0; k < m; k++) B[mine[k]].head = 0;
        xfree(mine);
        o(0x0b); level--;
    }
    xfree(mem_);
}
static void region(void) {
    u16 all[MAXB];
    u32 at = bp; bp += 5;
    int fp = 0; for (u32 f = 0; f < 32; f++) fp |= fmode[f];
    o(fp ? 4 : 2);
    uleb(L_TMP64 - 3); o(0x7f);
    if (fp) { uleb(33); o(0x7e); uleb(32); o(0x7d); uleb(32); o(0x7c); }
    else { uleb(1); o(0x7e); }
    get(L_CPU); mem(0x28, 2, OFF_FUEL); set_(L_FUEL);
    for (u32 k = 0; k < nb; k++) all[k] = k;
    level = 0;
    emit_set(all, nb, NULL, 0);
    o(0x00); o(0x0b);
    put5(at, bp - at - 5);
}

/* ---- modules ---- */
static void section(u32 id, u32 *at) { o(id); *at = bp; bp += 5; }
static void close(u32 at) { put5(at, bp - at - 5); }
static void name(const char *s) { u32 n = slen(s); uleb(n); while (*s) o(*s++); }
void jit_flush(void) {
    if (!nq) return;
    double t = js_now();
    if (!buf) buf = xalloc(BUF);
    static u8 *body; static struct { struct codepage *cp; u32 k, e; } *ents; static u32 maxents = MAXQ * MAXB;
    if (!body) { body = xalloc(BUF); ents = xalloc(maxents * 12); }
    u8 *mod = buf; u32 nfn = 0, ne = 0;
    buf = body; bp = 0;
    for (u32 q = 0; q < nq; q++) {
        AS = queue[q].as;
        struct codepage *cp = page_of(queue[q].pc);
        if (cp && bp > BUF - (700 << 10)) { cp->cnt[queue[q].pc >> 2 & 1023]--; continue; } /* no room: ask again */
        if (!cp || cp->ent[queue[q].pc >> 2 & 1023]) continue;
        if (stat_regions + nfn >= jit_max) { cp->cnt[queue[q].pc >> 2 & 1023] = NOJIT; continue; }
        if (jit_dump && stat_regions + nfn + 1 == jit_max) klog("region %u: pc %x", jit_max, queue[q].pc);
        if (!discover(queue[q].pc)) { cp->cnt[queue[q].pc >> 2 & 1023] = NOJIT; continue; }
        analyse();
        nent = 0;
        for (u32 k = 0; k < nb; k++) if (B[k].entry) {
            struct codepage *p = page_of(B[k].pc);
            if (B[k].n == 0 && B[k].kind == K_EXIT) { p->cnt[B[k].pc >> 2 & 1023] = NOJIT; B[k].entry = 0; continue; }
            ents[ne].cp = p; ents[ne].k = B[k].pc >> 2 & 1023; ents[ne].e = nfn << 10 | nent; ne++;
            p->ent[B[k].pc >> 2 & 1023] = 1; /* taken: later regions of this module leave it alone */
            entries[nent++] = k;
        }
        region();
        if (jit_dump && stat_regions + nfn + 1 == jit_max) for (u32 k = 0; k < nb; k++) { klog("block %u pc %x n %u kind %u -> %d %d entry %u", k, B[k].pc, B[k].n, B[k].kind, B[k].s1, B[k].s2, B[k].entry); for (u32 z = 0; z < B[k].n; z++) klog("  %x: %08x", B[k].pc + 4 * z, code(B[k].pc + 4 * z)); }
        nfn++;
    }
    nq = 0;
    u32 blen = bp; buf = mod; bp = 0;
    if (nfn) {
        u32 slot = js_slots(nfn), at;
        static const u8 hd[] = { 0, 'a', 's', 'm', 1, 0, 0, 0 };
        for (u32 k = 0; k < 8; k++) o(hd[k]);
        section(1, &at); uleb(1); o(0x60); uleb(3); o(0x7f); o(0x7f); o(0x7f); uleb(1); o(0x7f); close(at);
        section(2, &at); uleb(2);
        name("e"); name("m"); o(2); o(0); uleb(1);
        name("e"); name("t"); o(1); o(0x70); o(0); uleb(1); close(at);
        section(3, &at); uleb(nfn); for (u32 k = 0; k < nfn; k++) o(0); close(at);
        section(9, &at); uleb(1); o(0); ci(slot); o(0x0b); uleb(nfn); for (u32 k = 0; k < nfn; k++) uleb(k); close(at);
        section(10, &at); uleb(nfn); memcpy(buf + bp, body, blen); bp += blen; close(at);
        s32 r = js_jit(buf, bp, nfn);
        for (u32 k = 0; k < ne; k++) {
            if (r < 0) { ents[k].cp->ent[ents[k].k] = 0; ents[k].cp->cnt[ents[k].k] = NOJIT; }
            else ents[k].cp->ent[ents[k].k] = ents[k].e + (slot << 10);
        }
        stat_regions += nfn; stat_modules++; stat_jitbytes += bp;
    }
    stat_jitms += js_now() - t;
}
void jit_request(struct cpu *c, u32 pc) {
    for (u32 k = 0; k < nq; k++) if (queue[k].as == c->as && queue[k].pc == pc) return;
    if (nq == MAXQ) jit_flush();
    queue[nq].as = c->as; queue[nq].pc = pc; nq++;
}
