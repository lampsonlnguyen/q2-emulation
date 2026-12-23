/* Runs a flat MIPS program at 0x400000 for tests/cpu.mjs: no kernel, a syscall ends it. */
#include "../core.h"
static struct as A; static struct cpu C;
struct codepage *code_fault(struct as *as, u32 pc) { return NULL; }
EXPORT(ct_init) u32 ct_init(void) { A.size = 16 << 20; A.base = region_alloc(A.size); A.pages = xalloc(A.size / PAGE * 4); C.as = &A; C.base = A.base; return A.base; }
EXPORT(ct_run) u32 ct_run(u32 len, u32 jit, u32 max) {
    jit_on = jit; if (jit > 1) jit_threshold = jit;
    for (u32 p = 0; p < A.size / PAGE; p++) if (A.pages[p]) { xfree(A.pages[p]); A.pages[p] = NULL; }
    for (u32 p = 0x400; p <= 0x400 + len / PAGE; p++) A.pages[p] = xalloc(sizeof(struct codepage));
    memset(&C, 0, 456); C.base = A.base; C.pc = 0x400000; C.r[29] = 0x800000;
    while (!C.trap && max--) { C.fuel = 5000; cpu_run(&C); jit_flush(); }
    return C.trap;
}
EXPORT(ct_cpu) u32 ct_cpu(void) { return (u32)&C; }
EXPORT(ct_stat) u32 ct_stat(void) { return stat_regions; }
