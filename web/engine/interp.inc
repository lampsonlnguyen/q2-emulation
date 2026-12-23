/* Runs from pc to the end of the first branch (or trap). Included twice by cpu.c: the second
 * copy records what each store overwrites. */
u32 NAME(struct cpu *c, u32 pc) {
    u32 *r = c->r; const u32 B = c->base;
    u32 n = 0, next = 0, branch = 0; /* branch: 1 = the next instruction is a delay slot */
    for (;;) {
        u32 i = *(u32 *)(B + pc);
        u32 rs = i >> 21 & 31, rt = i >> 16 & 31, rd = i >> 11 & 31, sa = i >> 6 & 31;
        s32 imm = (s16)i; u32 A = r[rs] + imm;
        n++;
        u32 br = 0, target = 0;     /* br: 1 taken or not, target set; 2 = likely, not taken */
        switch (i >> 26) {
        case 0:
            switch (i & 63) {
            case 0: r[rd] = r[rt] << sa; break;
            case 1: if (c->fcc[rt >> 2] == (rt & 1)) r[rd] = r[rs]; break;
            case 2: r[rd] = rs & 1 ? (sa ? r[rt] >> sa | r[rt] << (32 - sa) : r[rt]) : r[rt] >> sa; break;
            case 3: r[rd] = (s32)r[rt] >> sa; break;
            case 4: r[rd] = r[rt] << (r[rs] & 31); break;
            case 6: { u32 s = r[rs] & 31; r[rd] = sa & 1 ? (s ? r[rt] >> s | r[rt] << (32 - s) : r[rt]) : r[rt] >> s; break; }
            case 7: r[rd] = (s32)r[rt] >> (r[rs] & 31); break;
            case 8: br = 1; target = r[rs]; break;
            case 9: br = 1; target = r[rs]; r[rd] = pc + 8; break;
            case 10: if (!r[rt]) r[rd] = r[rs]; break;
            case 11: if (r[rt]) r[rd] = r[rs]; break;
            case 12: c->trap = T_SYSCALL; goto out_after;
            case 13: c->trap = T_BREAK; goto out_at;
            case 15: break;
            case 16: r[rd] = r[32]; break;
            case 17: r[32] = r[rs]; break;
            case 18: r[rd] = r[33]; break;
            case 19: r[33] = r[rs]; break;
            case 24: { s64 v = (s64)(s32)r[rs] * (s32)r[rt]; r[33] = v; r[32] = v >> 32; break; }
            case 25: { u64 v = (u64)r[rs] * r[rt]; r[33] = v; r[32] = v >> 32; break; }
            case 26: if (r[rt]) { if (r[rt] == ~0u) { r[33] = -r[rs]; r[32] = 0; } else { u32 q = (s32)r[rs] / (s32)r[rt]; r[32] = (s32)r[rs] % (s32)r[rt]; r[33] = q; } } break;
            case 27: if (r[rt]) { u32 q = r[rs] / r[rt]; r[32] = r[rs] % r[rt]; r[33] = q; } break;
            case 32: case 33: r[rd] = r[rs] + r[rt]; break;
            case 34: case 35: r[rd] = r[rs] - r[rt]; break;
            case 36: r[rd] = r[rs] & r[rt]; break;
            case 37: r[rd] = r[rs] | r[rt]; break;
            case 38: r[rd] = r[rs] ^ r[rt]; break;
            case 39: r[rd] = ~(r[rs] | r[rt]); break;
            case 42: r[rd] = (s32)r[rs] < (s32)r[rt]; break;
            case 43: r[rd] = r[rs] < r[rt]; break;
            case 48: if ((s32)r[rs] >= (s32)r[rt]) goto trap; break;
            case 49: if (r[rs] >= r[rt]) goto trap; break;
            case 50: if ((s32)r[rs] < (s32)r[rt]) goto trap; break;
            case 51: if (r[rs] < r[rt]) goto trap; break;
            case 52: if (r[rs] == r[rt]) goto trap; break;
            case 54: if (r[rs] != r[rt]) goto trap; break;
            default: goto ill;
            }
            r[0] = 0; break;
        case 1:
            switch (rt) {
            case 0: br = 1; target = (s32)r[rs] < 0; goto cond;
            case 1: br = 1; target = (s32)r[rs] >= 0; goto cond;
            case 2: br = 2; target = (s32)r[rs] < 0; goto cond;
            case 3: br = 2; target = (s32)r[rs] >= 0; goto cond;
            case 8: if ((s32)r[rs] >= imm) goto trap; break;
            case 9: if (r[rs] >= (u32)imm) goto trap; break;
            case 10: if ((s32)r[rs] < imm) goto trap; break;
            case 11: if (r[rs] < (u32)imm) goto trap; break;
            case 12: if (r[rs] == (u32)imm) goto trap; break;
            case 14: if (r[rs] != (u32)imm) goto trap; break;
            case 16: br = 1; target = (s32)r[rs] < 0; r[31] = pc + 8; goto cond;
            case 17: br = 1; target = (s32)r[rs] >= 0; r[31] = pc + 8; goto cond;
            case 18: br = 2; target = (s32)r[rs] < 0; r[31] = pc + 8; goto cond;
            case 19: br = 2; target = (s32)r[rs] >= 0; r[31] = pc + 8; goto cond;
            case 31: break; /* synci */
            default: goto ill;
            }
            break;
        case 3: r[31] = pc + 8; /* fall through */
        case 2: br = 1; target = ((pc + 4) & 0xf0000000) | (i & 0x3ffffff) << 2; break;
        case 4: br = 1; target = r[rs] == r[rt]; goto cond;
        case 5: br = 1; target = r[rs] != r[rt]; goto cond;
        case 6: br = 1; target = (s32)r[rs] <= 0; goto cond;
        case 7: br = 1; target = (s32)r[rs] > 0; goto cond;
        case 20: br = 2; target = r[rs] == r[rt]; goto cond;
        case 21: br = 2; target = r[rs] != r[rt]; goto cond;
        case 22: br = 2; target = (s32)r[rs] <= 0; goto cond;
        case 23: br = 2; target = (s32)r[rs] > 0; goto cond;
        case 8: case 9: r[rt] = A; r[0] = 0; break;
        case 10: r[rt] = (s32)r[rs] < imm; r[0] = 0; break;
        case 11: r[rt] = r[rs] < (u32)imm; r[0] = 0; break;
        case 12: r[rt] = r[rs] & (u16)i; r[0] = 0; break;
        case 13: r[rt] = r[rs] | (u16)i; r[0] = 0; break;
        case 14: r[rt] = r[rs] ^ (u16)i; r[0] = 0; break;
        case 15: r[rt] = i << 16; r[0] = 0; break;
        case 17:
            if (rs == 8) { br = rt & 2 ? 2 : 1; target = c->fcc[rt >> 2] == (rt & 1); goto cond; }
            if (!fpu(c, i)) goto ill;
            break;
        case 19: {
            u32 fr = rs, ft = rt, fs = rd, fd = sa; A = r[rs] + r[rt];
            switch (i & 63) {
            case 0: c->f[fd] = *(u32 *)(B + A); break;
            case 1: c->f[fd] = *(u64 *)(B + A); break;
            case 8: LOGW(A); *(u32 *)(B + A) = c->f[fs]; break;
            case 9: LOGW(A); LOGW(A + 4); *(u64 *)(B + A) = c->f[fs]; break;
            case 15: break;
            case 32: c->f[fd] = UF32(F32(c->f[fs]) * F32(c->f[ft]) + F32(c->f[fr])); break;
            case 33: c->f[fd] = UF64(F64(c->f[fs]) * F64(c->f[ft]) + F64(c->f[fr])); break;
            case 40: c->f[fd] = UF32(F32(c->f[fs]) * F32(c->f[ft]) - F32(c->f[fr])); break;
            case 41: c->f[fd] = UF64(F64(c->f[fs]) * F64(c->f[ft]) - F64(c->f[fr])); break;
            case 48: c->f[fd] = UF32(-(F32(c->f[fs]) * F32(c->f[ft]) + F32(c->f[fr]))); break;
            case 49: c->f[fd] = UF64(-(F64(c->f[fs]) * F64(c->f[ft]) + F64(c->f[fr]))); break;
            case 56: c->f[fd] = UF32(-(F32(c->f[fs]) * F32(c->f[ft]) - F32(c->f[fr]))); break;
            case 57: c->f[fd] = UF64(-(F64(c->f[fs]) * F64(c->f[ft]) - F64(c->f[fr]))); break;
            default: goto ill;
            }
            break;
        }
        case 28:
            switch (i & 63) {
            case 0: { u64 v = ((u64)r[32] << 32 | r[33]) + (s64)(s32)r[rs] * (s32)r[rt]; r[33] = v; r[32] = v >> 32; break; }
            case 1: { u64 v = ((u64)r[32] << 32 | r[33]) + (u64)r[rs] * r[rt]; r[33] = v; r[32] = v >> 32; break; }
            case 2: r[rd] = r[rs] * r[rt]; break;
            case 4: { u64 v = ((u64)r[32] << 32 | r[33]) - (s64)(s32)r[rs] * (s32)r[rt]; r[33] = v; r[32] = v >> 32; break; }
            case 5: { u64 v = ((u64)r[32] << 32 | r[33]) - (u64)r[rs] * r[rt]; r[33] = v; r[32] = v >> 32; break; }
            case 32: r[rd] = r[rs] ? __builtin_clz(r[rs]) : 32; break;
            case 33: r[rd] = ~r[rs] ? __builtin_clz(~r[rs]) : 32; break;
            default: goto ill;
            }
            r[0] = 0; break;
        case 31:
            switch (i & 63) {
            case 0: { u32 w = rd + 1; r[rt] = r[rs] >> sa & (w == 32 ? ~0u : (1u << w) - 1); break; }
            case 4: { u32 w = rd - sa + 1, m = (w >= 32 ? ~0u : (1u << w) - 1) << sa; r[rt] = (r[rt] & ~m) | (r[rs] << sa & m); break; }
            case 32:
                if (sa == 2) r[rd] = (r[rt] & 0xff00ff) << 8 | (r[rt] >> 8 & 0xff00ff);
                else if (sa == 16) r[rd] = (s8)r[rt];
                else if (sa == 24) r[rd] = (s16)r[rt];
                else goto ill;
                break;
            case 59: r[rt] = rdhwr(c, rd); break;
            default: goto ill;
            }
            r[0] = 0; break;
        case 32: r[rt] = *(s8 *)(B + A); r[0] = 0; break;
        case 33: r[rt] = *(s16 *)(B + A); r[0] = 0; break;
        case 34: { u32 k = A & 3, w = *(u32 *)(B + (A & ~3u)); r[rt] = k == 3 ? w : (r[rt] & (0xffffffu >> 8 * k)) | w << (24 - 8 * k); r[0] = 0; break; }
        case 35: r[rt] = *(u32 *)(B + A); r[0] = 0; break;
        case 36: r[rt] = *(u8 *)(B + A); r[0] = 0; break;
        case 37: r[rt] = *(u16 *)(B + A); r[0] = 0; break;
        case 38: { u32 k = A & 3, w = *(u32 *)(B + (A & ~3u)); r[rt] = k ? (r[rt] & ~(0xffffffffu >> 8 * k)) | w >> 8 * k : w; r[0] = 0; break; }
        case 40: LOGW(A); *(u8 *)(B + A) = r[rt]; break;
        case 41: LOGW(A); *(u16 *)(B + A) = r[rt]; break;
        case 42: { u32 k = A & 3, *p = (u32 *)(B + (A & ~3u)); LOGW(A); *p = k == 3 ? r[rt] : (*p & ~(0xffffffffu >> (24 - 8 * k))) | r[rt] >> (24 - 8 * k); break; }
        case 43: LOGW(A); if (A & 3) LOGW(A + 4); *(u32 *)(B + A) = r[rt]; break;
        case 46: { u32 k = A & 3, *p = (u32 *)(B + (A & ~3u)); LOGW(A); *p = k ? (*p & (0xffffffffu >> (32 - 8 * k))) | r[rt] << 8 * k : r[rt]; break; }
        case 47: case 51: break; /* cache, pref */
        case 48: r[rt] = *(u32 *)(B + A); c->ll = A; c->llv = r[rt]; r[0] = 0; break;
        case 56: if (c->ll == A && *(u32 *)(B + A) == c->llv) { LOGW(A); *(u32 *)(B + A) = r[rt]; r[rt] = 1; } else r[rt] = 0; c->ll = ~0u; r[0] = 0; break;
        case 49: c->f[rt] = *(u32 *)(B + A); break;
        case 53: c->f[rt] = *(u64 *)(B + A); break;
        case 57: LOGW(A); *(u32 *)(B + A) = c->f[rt]; break;
        case 61: LOGW(A); LOGW(A + 4); *(u64 *)(B + A) = c->f[rt]; break;
        default: goto ill;
        }
        if (0) {
        cond:
            if (target) target = pc + 4 + (imm << 2);
            else if (br == 2) { pc += 8; goto out; }
            else target = pc + 8;
            br = 1;
        }
        if (branch) { pc = next; goto out; }
        pc += 4;
        if (br) { branch = 1; next = target; }
        continue;
    trap: c->trap = T_TRAP; goto out_at;
    ill: c->trap = T_ILL; goto out_at;
    out_after:
        pc = branch ? next : pc + 4; goto out;
    out_at:
        if (branch) pc -= 4;
        goto out;
    }
out:
    c->fuel -= n; stat_interp += n;
    return pc;
}
