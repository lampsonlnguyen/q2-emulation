#include "core.h"
u64 stat_interp, stat_total;
typedef u32 (*blockfn)(struct cpu *, u32 base, u32 entry);

static inline float F32(u64 v) { union { u32 u; float f; } x = { (u32)v }; return x.f; }
static inline u64 UF32(float f) { union { float f; u32 u; } x = { f }; return x.u; }
static inline double F64(u64 v) { union { u64 u; double f; } x = { v }; return x.f; }
static inline u64 UF64(double f) { union { double f; u64 u; } x = { f }; return x.u; }
/* MIPS with NaN2008: out of range saturates, NaN gives 0; the same as WebAssembly's trunc_sat. */
static inline s32 sat32(double d) { return __builtin_wasm_trunc_saturate_s_i32_f64(d); }
static inline s64 sat64(double d) { return __builtin_wasm_trunc_saturate_s_i64_f64(d); }
static double round_mode(double d, u32 rm) {
    switch (rm & 3) {
    case 0: return __builtin_rint(d);
    case 1: return __builtin_trunc(d);
    case 2: return __builtin_ceil(d);
    default: return __builtin_floor(d);
    }
}
static u32 rdhwr(struct cpu *c, u32 rd) {
    switch (rd) {
    case 0: return 0;
    case 1: return 32;          /* SYNCI_Step */
    case 2: return (u32)(js_now() * 500000.0); /* CC */
    case 3: return 2;
    case 29: return c->tls;
    default: return 0;
    }
}
static int fcond(u32 op, double a, double b) {
    int un = a != a || b != b;
    return ((op & 1) && un) || (!un && (((op & 2) && a == b) || ((op & 4) && a < b)));
}
/* One FPU instruction. Returns 0 when it is not known. */
static int fpu(struct cpu *c, u32 i) {
    u32 fmt = i >> 21 & 31, ft = i >> 16 & 31, fs = i >> 11 & 31, fd = i >> 6 & 31, fn = i & 63;
    u32 *r = c->r; u64 *f = c->f;
    switch (fmt) {
    case 0: if (ft) r[ft] = (u32)f[fs]; return 1;                           /* mfc1 */
    case 3: if (ft) r[ft] = f[fs] >> 32; return 1;                          /* mfhc1 */
    case 4: f[fs] = (f[fs] & ~0xffffffffull) | r[ft]; return 1;             /* mtc1 */
    case 7: f[fs] = (u32)f[fs] | (u64)r[ft] << 32; return 1;                /* mthc1 */
    case 2: {                                                                 /* cfc1 */
        u32 v = 0;
        if (fs == 0) v = 0x00f70000 | 0x00000300; /* FIR: S, D, W, L, F64, NaN2008 */
        else if (fs == 31 || fs == 25 || fs == 28) {
            v = c->fcsr & 0x0103ffff; v |= 0x000c0000; /* NAN2008, ABS2008 */
            v |= c->fcc[0] << 23;
            for (u32 k = 1; k < 8; k++) v |= c->fcc[k] << (24 + k);
        }
        if (ft) r[ft] = v;
        return 1;
    }
    case 6:                                                                   /* ctc1 */
        if (fs == 31) {
            c->fcsr = r[ft]; c->fcc[0] = r[ft] >> 23 & 1;
            for (u32 k = 1; k < 8; k++) c->fcc[k] = r[ft] >> (24 + k) & 1;
        } else if (fs == 28) c->fcsr = (c->fcsr & ~0xf87u) | (r[ft] & 0xf83) | (r[ft] & 4) << 22;
        return 1;
    case 16: {                                                                /* S */
        float a = F32(f[fs]), b = F32(f[ft]);
        switch (fn) {
        case 0: f[fd] = UF32(a + b); return 1;
        case 1: f[fd] = UF32(a - b); return 1;
        case 2: f[fd] = UF32(a * b); return 1;
        case 3: f[fd] = UF32(a / b); return 1;
        case 4: f[fd] = UF32(__builtin_sqrtf(a)); return 1;
        case 5: f[fd] = (u32)f[fs] & 0x7fffffff; return 1;
        case 6: f[fd] = f[fs]; return 1;
        case 7: f[fd] = (u32)f[fs] ^ 0x80000000; return 1;
        case 8: case 9: case 10: case 11: f[fd] = sat64(round_mode(a, fn)); return 1;
        case 12: case 13: case 14: case 15: f[fd] = (u32)sat32(round_mode(a, fn)); return 1;
        case 17: if (c->fcc[ft >> 2] == (ft & 1)) f[fd] = f[fs]; return 1;
        case 18: if (!r[ft]) f[fd] = f[fs]; return 1;
        case 19: if (r[ft]) f[fd] = f[fs]; return 1;
        case 21: f[fd] = UF32(1.0f / a); return 1;
        case 22: f[fd] = UF32(1.0f / __builtin_sqrtf(a)); return 1;
        case 33: f[fd] = UF64(a); return 1;
        case 36: f[fd] = (u32)sat32(round_mode(a, c->fcsr)); return 1;
        case 37: f[fd] = sat64(round_mode(a, c->fcsr)); return 1;
        }
        if (fn >= 48) { c->fcc[fd >> 2] = fcond(fn, a, b); return 1; }
        return 0;
    }
    case 17: {                                                                /* D */
        double a = F64(f[fs]), b = F64(f[ft]);
        switch (fn) {
        case 0: f[fd] = UF64(a + b); return 1;
        case 1: f[fd] = UF64(a - b); return 1;
        case 2: f[fd] = UF64(a * b); return 1;
        case 3: f[fd] = UF64(a / b); return 1;
        case 4: f[fd] = UF64(__builtin_sqrt(a)); return 1;
        case 5: f[fd] = f[fs] & ~(1ull << 63); return 1;
        case 6: f[fd] = f[fs]; return 1;
        case 7: f[fd] = f[fs] ^ (1ull << 63); return 1;
        case 8: case 9: case 10: case 11: f[fd] = sat64(round_mode(a, fn)); return 1;
        case 12: case 13: case 14: case 15: f[fd] = (u32)sat32(round_mode(a, fn)); return 1;
        case 17: if (c->fcc[ft >> 2] == (ft & 1)) f[fd] = f[fs]; return 1;
        case 18: if (!r[ft]) f[fd] = f[fs]; return 1;
        case 19: if (r[ft]) f[fd] = f[fs]; return 1;
        case 21: f[fd] = UF64(1.0 / a); return 1;
        case 22: f[fd] = UF64(1.0 / __builtin_sqrt(a)); return 1;
        case 32: f[fd] = UF32((float)a); return 1;
        case 36: f[fd] = (u32)sat32(round_mode(a, c->fcsr)); return 1;
        case 37: f[fd] = sat64(round_mode(a, c->fcsr)); return 1;
        }
        if (fn >= 48) { c->fcc[fd >> 2] = fcond(fn, a, b); return 1; }
        return 0;
    }
    case 20: /* W */
        if (fn == 32) { f[fd] = UF32((float)(s32)f[fs]); return 1; }
        if (fn == 33) { f[fd] = UF64((double)(s32)f[fs]); return 1; }
        return 0;
    case 21: /* L */
        if (fn == 32) { f[fd] = UF32((float)(s64)f[fs]); return 1; }
        if (fn == 33) { f[fd] = UF64((double)(s64)f[fs]); return 1; }
        return 0;
    }
    return 0;
}

#define NAME interp_block
#define LOGW(a) ((void)0)
#include "interp.inc"
#undef NAME
#undef LOGW
static inline void logw(struct cpu *c, u32 a) {
    a &= ~3u;
    if (c->nundo < c->undocap) c->undo[c->nundo++] = (struct undo){ a, *(u32 *)(c->base + a) };
}
#define NAME interp_logged
#define LOGW(a) logw(c, a)
#include "interp.inc"

void cpu_run(struct cpu *c) {
    struct as *as = c->as;
    u32 pc = c->pc, base = c->base;
    while (c->fuel > 0 && !c->trap) {
        struct codepage *cp;
        if (unlikely(pc >= as->size || pc & 3 || (!(cp = as->pages[pc >> 12]) && !(cp = code_fault(as, pc))))) { c->trap = T_SEGV; break; }
        u32 e = cp->ent[pc >> 2 & 1023];
        if (likely(e)) { pc = ((blockfn)(e >> 10))(c, base, e & 1023); continue; }
        u8 *n = &cp->cnt[pc >> 2 & 1023];
        if (*n < jit_threshold) { if (++*n == jit_threshold && jit_on) { c->pc = pc; jit_request(c, pc); if (cp->ent[pc >> 2 & 1023]) continue; } }
        pc = interp_block(c, pc);
    }
    c->pc = pc;
}
