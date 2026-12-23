/* /proc, made when it is read. An entry's proc field: pid << 8 | what it is. */
enum { P_ROOT = 1, P_PID, P_FDDIR, P_TASKDIR, P_SELF, P_EXE, P_FD, P_CWD, P_FILE };
static const char *const pid_files[] = { "stat", "status", "cmdline", "comm", "maps", "statm", "oom_score_adj", "wchan", "syscall", "auxv", "environ", "mounts", "smaps", "oom_adj", "limits", "io", NULL };
static const char *const root_files[] = { "meminfo", "mounts", "cpuinfo", "uptime", "loadavg", "stat", "version", "partitions", "vmstat", "filesystems", "modules", "cmdline", "devices", NULL };
static struct inode *ptmp[128]; static u32 ptn;
static struct inode *pnew(u32 mode, u32 proc) {
    struct inode *i = ptmp[ptn & 127]; if (i) { i->ref--; inode_put(i); }
    i = inode_new(mode); i->nlink = 0; i->ref = 1; i->proc = proc; i->dev = 5; ptmp[ptn++ & 127] = i; i->ino = 200000 + proc; return i;
}
static struct proc *pfind(u32 pid) { for (struct proc *p = procs; p; p = p->next) if (p->pid == pid) return p; return NULL; }
static struct proc *pfind_tid(u32 tid) { struct proc *p = pfind(tid); if (p) return p; for (struct thread *t = threads; t; t = t->next) if (t->tid == tid && t->st != DEAD) return t->p; return NULL; }
static u32 num(const char *s) { u32 v = 0; if (!*s) return 0; for (; *s; s++) { if (*s < '0' || *s > '9') return 0; v = v * 10 + *s - '0'; } return v; }
static void ptext(struct inode *i, const char *s, u32 n) { i->data = xalloc(n + 1); memcpy(i->data, s, n); i->size = i->cap = n; }
static u32 as_used_kb(struct as *a) { /* pages of its own that are in use */
    u32 k = 0;
    for (struct vma *v = a->vmas; v; v = v->next) {
        if (v->shared || (v->ino && !(v->prot & 2))) continue;
        for (u32 p = v->start; p < v->end; p += PAGE) { const u64 *w = (void *)(a->base + p); for (u32 q = 0; q < 512; q += 4) if (w[q] | w[q + 1] | w[q + 2] | w[q + 3]) { k += 4; break; } }
    }
    return k;
}
static u32 used_cache; static double used_at = -1e9;
static u32 used_kb(void) {
    if (now - used_at > 3000) {
        used_at = now; used_cache = 24000; /* the Q2's kernel, and what programs map from files */
        for (struct proc *p = procs; p; p = p->next) if (p->as && !p->borrow && !p->vfork) used_cache += as_used_kb(p->as);
    }
    return used_cache;
}
static struct inode *proc_file(struct proc *p, const char *name) {
    static char b[16384]; u32 n = 0; struct inode *i = pnew(S_REG | 0444, (p ? p->pid << 8 : 0) | P_FILE);
#define PF(...) n += fmt(b + n, n < sizeof b ? sizeof b - n : 0, __VA_ARGS__)
    if (p) {
        u32 ppid = p->parent ? p->parent->pid : 1, ticks = p->cpu_ms / 10;
        if (!scmp(name, "stat")) PF("%u (%s) %c %u %u %u 0 -1 4194304 0 0 0 0 %u 0 0 0 20 %d %u 0 %u %u %u 4294967295 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0\n", p->pid, p->comm, p->zombie ? 'Z' : 'S', ppid, p->pgid, p->sid, ticks, p->nice, p->nthreads, p->started, p->as ? p->as->brk : 0, 1000);
        else if (!scmp(name, "status")) PF("Name:\t%s\nState:\t%s\nTgid:\t%u\nPid:\t%u\nPPid:\t%u\nTracerPid:\t0\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\nVmSize:\t%u kB\nVmRSS:\t%u kB\nThreads:\t%u\n", p->comm, p->zombie ? "Z (zombie)" : "S (sleeping)", p->pid, p->pid, ppid, 20000, 8000, p->nthreads);
        else if (!scmp(name, "cmdline")) { ptext(i, p->cmdline ? p->cmdline : "", p->zombie ? 0 : p->cmdn); return i; }
        else if (!scmp(name, "comm")) PF("%s\n", p->comm);
        else if (!scmp(name, "maps") || !scmp(name, "smaps")) { for (struct vma *v = p->as ? p->as->vmas : NULL; v && n < sizeof b - 400; v = v->next) { char q[256]; q[0] = 0; if (v->ino) path_of(v->ino, q, 256); PF("%08x-%08x %c%c%c%c %08x 00:01 %u %s\n", v->start, v->end, v->prot & 1 ? 'r' : '-', v->prot & 2 ? 'w' : '-', v->prot & 4 ? 'x' : '-', v->shared ? 's' : 'p', v->off, v->ino ? v->ino->ino : 0, q); } }
        else if (!scmp(name, "statm")) { u32 k = p->as ? as_used_kb(p->as) / 4 : 0; PF("%u %u %u 100 0 %u 0\n", k + 4000, k + 2000, 2000, k); }
        else if (!scmp(name, "oom_score_adj") || !scmp(name, "oom_adj")) { PF("0\n"); i->mode = S_REG | 0644; }
        else if (!scmp(name, "wchan")) PF("0");
        else if (!scmp(name, "mounts")) return proc_file(NULL, "mounts");
        else if (scmp(name, "syscall") && scmp(name, "auxv") && scmp(name, "environ") && scmp(name, "limits") && scmp(name, "io")) return NULL;
    } else {
        if (!scmp(name, "meminfo")) {
            u32 u = used_kb(), f = 117864 > u ? 117864 - u : 0;
            PF("MemTotal:         117864 kB\nMemFree:        %8u kB\nMemAvailable:   %8u kB\nBuffers:               0 kB\nCached:                0 kB\nSwapCached:            0 kB\nSwapTotal:             0 kB\nSwapFree:              0 kB\n", f, f);
        } else if (!scmp(name, "mounts")) PF("/dev/root / squashfs ro,relatime 0 0\nproc /proc proc rw,relatime 0 0\ntmpfs /tmp tmpfs rw,relatime 0 0\n/dev/mtdblock6 /mnt/data ubifs rw,relatime 0 0\n%s", dir_find(dir_find(root_ino, "mnt", 3), "mmc", 3)->dev == 3 ? "/dev/mmcblk4p1 /mnt/mmc vfat rw,relatime,fmask=0000,dmask=0000,codepage=437,iocharset=utf8 0 0\n" : "");
        else if (!scmp(name, "cpuinfo")) PF("system type\t\t: X2000\nmachine\t\t\t: q2\nprocessor\t\t: 0\ncpu model\t\t: Ingenic XBurst II V0.1  FPU V0.1\nBogoMIPS\t\t: 1196.03\nisa\t\t\t: mips1 mips2 mips32r1 mips32r2\nprocessor\t\t: 1\ncpu model\t\t: Ingenic XBurst II V0.1  FPU V0.1\nBogoMIPS\t\t: 1196.03\n");
        else if (!scmp(name, "uptime")) PF("%u.%02u %u.00\n", (u32)(now / 1000), (u32)(now / 10) % 100, (u32)(now / 1000));
        else if (!scmp(name, "loadavg")) PF("0.20 0.10 0.05 1/%u %u\n", 60, next_pid);
        else if (!scmp(name, "stat")) { u32 busy = 0; for (struct proc *p = procs; p; p = p->next) busy += p->cpu_ms / 10; PF("cpu  %u 0 0 %u 0 0 0 0 0 0\ncpu0 %u 0 0 %u 0 0 0 0 0 0\nintr 0\nctxt 0\nbtime %u\nprocesses %u\n", busy, (u32)(now / 5), busy, (u32)(now / 10), now_s() - (u32)(now / 1000), next_pid); }
        else if (!scmp(name, "version")) PF("Linux version 5.10.0 (q2) #1 SMP PREEMPT\n");
        else if (!scmp(name, "partitions")) PF("major minor  #blocks  name\n\n 179        0   31166976 mmcblk4\n 179        1   31162880 mmcblk4p1\n");
        else if (!scmp(name, "vmstat")) PF("nr_free_pages 20000\npgpgin 0\npgpgout 0\npgfault 0\npgmajfault 0\n");
        else if (!scmp(name, "filesystems")) PF("nodev\tproc\nnodev\ttmpfs\n\tvfat\n\tsquashfs\n");
        else { int ok = 0; for (const char *const *f = root_files; *f; f++) if (!scmp(*f, name)) ok = 1; if (!ok) return NULL; }
    }
    ptext(i, b, n < sizeof b ? n : sizeof b - 1); return i;
}
struct inode *proc_lookup(struct inode *d, const char *name) {
    u32 what = d->proc & 255, pid = d->proc >> 8, k; struct inode *i;
    if (what == P_ROOT) {
        if ((i = dir_find(d, name, slen(name)))) return i; /* sys, net: ordinary folders */
        if (!scmp(name, "self")) { i = pnew(S_LNK | 0777, P_SELF); i->target = xalloc(16); fmt(i->target, 16, "%u", cur->p->pid); return i; }
        k = num(name); if (k && pfind_tid(k)) { i = pnew(S_DIR | 0555, pfind_tid(k)->pid << 8 | P_PID); i->parent = d; return i; }
        return proc_file(NULL, name);
    }
    struct proc *p = pfind(pid); if (!p) return NULL;
    if (what == P_TASKDIR) { k = num(name); if (!k) return NULL; i = pnew(S_DIR | 0555, pid << 8 | P_PID); i->parent = d; return i; }
    if (what == P_FDDIR) {
        k = num(name); if ((!k && scmp(name, "0")) || k >= NFD || !p->files || !p->files->f[k]) return NULL;
        struct file *f = p->files->f[k]; i = pnew(S_LNK | 0700, pid << 8 | P_FD); i->target = xalloc(520);
        if (f->kind == F_SOCK) fmt(i->target, 64, "socket:[%u]", (u32)f->sock / 8); else if (f->ino) path_of(f->ino, i->target, 512); else fmt(i->target, 64, "anon_inode:[%u]", f->kind);
        if (f->ino && i->target[0] == '/' && f->kind != F_SOCK) i->parent = NULL;
        return i;
    }
    if (what == P_PID) {
        if (!scmp(name, "fd") || !scmp(name, "task")) { i = pnew(S_DIR | 0555, pid << 8 | (name[0] == 'f' ? P_FDDIR : P_TASKDIR)); i->parent = d; return i; }
        if (!scmp(name, "exe") || !scmp(name, "cwd")) { struct inode *t = name[0] == 'e' ? p->exe : p->cwd; if (!t) return NULL; i = pnew(S_LNK | 0777, pid << 8 | P_EXE); i->target = xalloc(520); path_of(t, i->target, 512); return i; }
        return proc_file(p, name);
    }
    return NULL;
}
static void proc_list(struct inode *d, void (*add)(void *, const char *, struct inode *, u32), void *x) {
    u32 what = d->proc & 255; char b[16]; struct proc *p = pfind(d->proc >> 8);
    if (what == P_ROOT) {
        for (struct proc *q = procs; q; q = q->next) { fmt(b, 16, "%u", q->pid); add(x, b, d, S_DIR); }
        add(x, "self", d, S_LNK);
        for (const char *const *f = root_files; *f; f++) add(x, *f, d, S_REG);
        for (struct dent *e = d->kids; e; e = e->next) add(x, e->name, e->ino, e->ino->mode & S_FMT);
    } else if (!p) return;
    else if (what == P_FDDIR) { for (u32 k = 0; p->files && k < NFD; k++) if (p->files->f[k]) { fmt(b, 16, "%u", k); add(x, b, d, S_LNK); } }
    else if (what == P_TASKDIR) { for (struct thread *t = threads; t; t = t->next) if (t->p == p && t->st != DEAD) { fmt(b, 16, "%u", t->tid); add(x, b, d, S_DIR); } }
    else { add(x, "fd", d, S_DIR); add(x, "task", d, S_DIR); add(x, "exe", d, S_LNK); add(x, "cwd", d, S_LNK); for (const char *const *f = pid_files; *f; f++) add(x, *f, d, S_REG); }
}
