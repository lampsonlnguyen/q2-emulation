/* Programs, signals, the system calls themselves, the scheduler and what JavaScript calls. */

/* ---- threads and programs ---- */
static void futex_wake(u32 host, u32 n, u32 bits) {
    for (struct thread *t = threads; t && n; t = t->next) if (t->st == W_FUTEX && t->faddr == host && t->fbits & bits) { t->st = RUN; t->retry = 0; t->c.r[2] = 0; t->c.r[7] = 0; n--; }
}
static struct thread *thread_new(struct proc *p, u32 tid) {
    struct thread *t = xalloc(sizeof *t); t->p = p; t->tid = tid; t->c.ll = ~0u; p->nthreads++;
    struct thread **q = &threads; while (*q) q = &(*q)->next; *q = t; return t;
}
static void thread_end(struct thread *t) {
    if (t->st == DEAD) return;
    if (t->cleartid && t->c.as && !t->c.undo && t->p->as == t->c.as) { *(u32 *)(t->c.base + t->cleartid) = 0; futex_wake(t->c.base + t->cleartid, 1, ~0u); }
    t->st = DEAD; t->p->nthreads--;
}
static void vfork_done(struct proc *p) {
    if (p->vfork) { struct thread *t = p->vfork; p->vfork = NULL; if (t->st == W_VFORK) { t->st = RUN; t->retry = 0; } }
}
static void proc_exit(struct proc *p, u32 status) {
    if (p->zombie) return;
    if (trace) klog("exit %u %s status %x", p->pid, p->comm, status);
    struct thread *borrower = NULL;
    for (struct thread *t = threads; t; t = t->next) if (t->p == p) { if (t->c.undo) borrower = t; if (p->vfork || p->borrow) t->cleartid = 0; thread_end(t); }
    if (borrower) give_back(borrower);
    p->zombie = 1; p->status = status; p->frozen = 0;
    vfork_done(p);
    files_put(p->files); p->files = NULL;
    struct as *a = p->as; p->as = NULL; as_put(a);
    for (struct thread *t = threads; t; t = t->next) if (t->p == p) t->c.as = NULL;
    for (struct proc *q = procs; q; q = q->next) if (q->parent == p) q->parent = NULL;
    if (p->demo) js_event(1, status, p->pid);
    if (p->parent) {
        struct sigact *s = &p->parent->act[SIGCHLD];
        if (s->handler == 1 || s->flags & 0x10000) p->parent = NULL; else sig_proc(p->parent, SIGCHLD);
    }
    io_event();
}
static void proc_reap(struct proc *p) {
    for (struct proc **q = &procs; *q; q = &(*q)->next) if (*q == p) { *q = p->next; break; }
    p->exe->ref--; p->cwd->ref--; xfree(p->act); xfree(p->cmdline); xfree(p);
}

struct image { u32 entry, phdr, phnum, base, brk; char interp[128]; };
static int load_elf(struct as *as, struct inode *i, u32 at, struct image *m) {
    int r = file_load(i); if (r) return r;
    const u8 *d = i->data;
    if (i->size < 52 || rd32(d) != 0x464c457f || d[4] != 1 || rd16(d + 18) != 8) return -ENOEXEC;
    u32 type = rd16(d + 16), ph = rd32(d + 28), n = rd16(d + 44), lo = ~0u, hi = 0;
    if (ph + n * 32 > i->size) return -ENOEXEC;
    m->interp[0] = 0; m->phdr = 0; m->phnum = n; m->brk = 0;
    for (u32 k = 0; k < n; k++) { const u8 *p = d + ph + k * 32; if (rd32(p) == 1) { u32 a = rd32(p + 8), e = a + rd32(p + 20); if (a < lo) lo = a; if (e > hi) hi = e; } }
    if (lo == ~0u) return -ENOEXEC;
    u32 bias = 0;
    if (type == 3) { lo &= ~(PAGE - 1); if (!at) { at = as_gap(as, PGUP(hi - lo) + 65536); if (!at) return -ENOMEM; at = (at + 65535) & ~65535u; } bias = at - lo; }
    if (hi + bias > as->mmap_top || lo + bias < PAGE) return -ENOMEM;
    m->base = bias; m->entry = rd32(d + 24) + bias;
    for (u32 k = 0; k < n; k++) {
        const u8 *p = d + ph + k * 32; u32 t = rd32(p), off = rd32(p + 4), va = rd32(p + 8) + bias, fs = rd32(p + 16), ms = rd32(p + 20), fl = rd32(p + 24);
        if (t == 3) { u32 l = fs < 127 ? fs : 127; memcpy(m->interp, d + off, l); m->interp[l] = 0; }
        if (t == 6) m->phdr = va;
        if (t != 1 || !ms) continue;
        if (off + fs > i->size) return -ENOEXEC;
        u32 prot = (fl & 4 ? 1 : 0) | (fl & 2) | (fl & 1 ? 4 : 0), a = va & ~(PAGE - 1), fe = PGUP(va + fs), me = PGUP(va + ms);
        as_unmap(as, a, me);
        if (fs) vma_add(as, a, fe, prot, i, off & ~(PAGE - 1), 0);
        if (me > (fs ? fe : a)) vma_add(as, fs ? fe : a, me, prot, NULL, 0, 0);
        memcpy((void *)(as->base + a), d + (off & ~(PAGE - 1)), fs ? fs + (va - a) : 0);
        if (me > m->brk) m->brk = me;
        if (!m->phdr && off <= ph && ph < off + fs) m->phdr = va + ph - off;
    }
    return 0;
}
struct strs { char *b; u32 n, cap, count; };
static void strs_add(struct strs *s, const char *p) { u32 l = slen(p) + 1; if (s->n + l > s->cap) { s->cap = (s->n + l) * 2 + 256; char *q = xalloc(s->cap); memcpy(q, s->b, s->n); xfree(s->b); s->b = q; } memcpy(s->b + s->n, p, l); s->n += l; s->count++; }
static u32 region_for(struct inode *i, const char *path) {
    u32 n = slen(path);
    if (n > 5 && !scmp(path + n - 5, "/demo")) return 256u << 20;
    if (!sncmp(path, "/mnt/mmc/", 9)) return 160u << 20;
    if (i->size > (1u << 20) || !sncmp(path, "/usr/", 5)) return 128u << 20;
    return 32u << 20;
}
static int do_exec(struct thread *t, const char *path, struct strs *av, struct strs *ev) {
    struct inode *i; char full[512], line[256];
    int r = walk(t->p->cwd, path, 1, &i, NULL, NULL); if (r) return r;
    if ((i->mode & S_FMT) != S_REG || !(i->mode & 0111)) return -EACCES;
    r = file_load(i); if (r) return r;
    path_of(i, full, sizeof full);
    if (i->size > 2 && i->data[0] == '#' && i->data[1] == '!') {
        static u32 depth; if (depth > 3) return -ELOOP;
        u32 k = 2, n = 0; while (k < i->size && i->data[k] == ' ') k++;
        while (k < i->size && i->data[k] != '\n' && n < 255) line[n++] = i->data[k++];
        while (n && (line[n - 1] == ' ' || line[n - 1] == '\r' || line[n - 1] == '\t')) n--;
        line[n] = 0; char *arg = schr(line, ' '); if (arg) { *arg++ = 0; while (*arg == ' ') arg++; }
        struct strs a = {0}; strs_add(&a, line); if (arg && *arg) strs_add(&a, arg); strs_add(&a, path);
        u32 o = 0, c = 0; while (c < av->count) { if (c) strs_add(&a, av->b + o); o += slen(av->b + o) + 1; c++; }
        depth++; r = do_exec(t, line, &a, ev); depth--; xfree(a.b); return r;
    }
    if (i->size < 52 || rd32(i->data) != 0x464c457f) return -ENOEXEC;
    u32 want = region_for(i, full); struct as *as = as_new(want);
    if (!as && want > (96u << 20)) as = as_new(96u << 20);
    if (!as) return -ENOMEM;
    struct image m, im; u32 entry, top = as->size - PAGE;
    as->brk = as->brk0 = 0x10000;
    r = load_elf(as, i, rd16(i->data + 16) == 3 ? 0x400000 : 0, &m);
    if (!r) {
        as->brk = as->brk0 = m.brk; entry = m.entry;
        if (m.interp[0]) { struct inode *l; r = walk(root_ino, m.interp, 1, &l, NULL, NULL); if (!r) r = load_elf(as, l, 0, &im); entry = im.entry; }
    }
    if (r) { as_put(as); return r; }
    /* no way back: the old program goes */
    struct proc *p = t->p; struct as *old = p->as;
    for (struct thread *o = threads; o; o = o->next) if (o->p == p && o != t) { o->cleartid = 0; thread_end(o); o->c.as = NULL; }
    t->tid = p->pid; t->cleartid = 0;
    if (t->c.undo) give_back(t);
    vfork_done(p); as_put(old); p->as = as;
    if (p->files->ref > 1) { struct files *f = xalloc(sizeof *f); memcpy(f, p->files, sizeof *f); f->ref = 1; for (u32 k = 0; k < NFD; k++) if (f->f[k]) f->f[k]->ref++; p->files->ref--; p->files = f; }
    for (u32 k = 0; k < NFD; k++) if (p->files->f[k] && p->files->cloexec[k / 32] >> k % 32 & 1) fd_close(p, k);
    memset(p->files->cloexec, 0, sizeof p->files->cloexec);
    for (u32 k = 0; k < NSIG; k++) if (p->act[k].handler != 1) memset(&p->act[k], 0, sizeof p->act[k]);
    if (p->exe) p->exe->ref--;
    p->exe = i; i->ref++;
    u32 n = slen(full), b = n; while (b && full[b - 1] != '/') b--;
    const char *cn = av->count ? path : full; b = slen(cn); while (b && cn[b - 1] != '/') b--;
    memset(p->comm, 0, 16); for (u32 k = 0; k < 15 && cn[b + k]; k++) p->comm[k] = cn[b + k];
    memcpy(t->comm, p->comm, 16);
    xfree(p->cmdline); p->cmdline = xalloc(av->n + 1); memcpy(p->cmdline, av->b, av->n); p->cmdn = av->n;
    p->demo = !scmp(full, "/release/bin/demo");
    if (trace) klog("exec %u %s", p->pid, full);
    /* the page a signal handler returns through, then the stack */
    vma_add(as, top, as->size, 5, NULL, 0, 0);
    u32 *tr = (void *)(as->base + top); tr[0] = 0x24021017; tr[1] = 12; tr[2] = 0x24021061; tr[3] = 12; /* sigreturn, rt_sigreturn */
    vma_add(as, top - (4u << 20), top, 3, NULL, 0, 0);
    u32 sp = top - 16; sp -= n + 1; memcpy((void *)(as->base + sp), full, n + 1); u32 execfn = sp;
    sp -= ev->n; u32 envp = sp; memcpy((void *)(as->base + sp), ev->b, ev->n);
    sp -= av->n; u32 argp = sp; memcpy((void *)(as->base + sp), av->b, av->n);
    sp = (sp - 16) & ~15u; u32 rnd = sp; js_random((void *)(as->base + rnd), 16);
    sp -= 8; memcpy((void *)(as->base + sp), "mips", 5); u32 plat = sp;
    u32 aux[] = { 3, m.phdr, 4, 32, 5, m.phnum, 6, PAGE, 7, m.interp[0] ? im.base : 0, 8, 0, 9, m.entry, 11, 0, 12, 0, 13, 0, 14, 0, 15, plat, 16, 0, 17, 100, 23, 0, 25, rnd, 31, execfn, 0, 0 };
    u32 words = 1 + av->count + 1 + ev->count + 1 + sizeof aux / 4;
    sp = (sp - words * 4) & ~15u; u32 *w = (void *)(as->base + sp);
    *w++ = av->count;
    for (u32 k = 0, o = argp; k < av->count; k++) { *w++ = o; o += slen((char *)(as->base + o)) + 1; }
    *w++ = 0;
    for (u32 k = 0, o = envp; k < ev->count; k++) { *w++ = o; o += slen((char *)(as->base + o)) + 1; }
    *w++ = 0; memcpy(w, aux, sizeof aux);
    memset(&t->c, 0, sizeof t->c); t->c.as = as; t->c.base = as->base; t->c.r[29] = sp; t->c.pc = entry; t->c.r[25] = entry; t->c.ll = ~0u;
    t->altsp = t->altn = 0; t->altfl = 2;
    return 0;
}
static struct proc *proc_new(struct proc *parent) {
    struct proc *p = xalloc(sizeof *p); p->pid = next_pid++; p->parent = parent; p->act = xalloc(NSIG * sizeof(struct sigact)); p->started = now / 10;
    if (parent) { p->pgid = parent->pgid; p->sid = parent->sid; p->umask = parent->umask; p->cwd = parent->cwd; p->exe = parent->exe; p->nice = parent->nice; memcpy(p->comm, parent->comm, 16); memcpy(p->act, parent->act, NSIG * sizeof(struct sigact)); p->cmdn = parent->cmdn; p->cmdline = xalloc(p->cmdn + 1); memcpy(p->cmdline, parent->cmdline, p->cmdn); p->exe->ref++; }
    else { p->pgid = p->sid = p->pid; p->umask = 022; p->cwd = root_ino; }
    p->cwd->ref++;
    struct proc **q = &procs; while (*q) q = &(*q)->next; *q = p; return p;
}
static s32 do_clone(u32 fl, u32 sp, u32 ptid, u32 tls, u32 ctid) {
    struct thread *t = cur; struct proc *p = t->p;
    if (fl & 0x10000) { /* a thread */
        materialize(t); struct thread *n = thread_new(p, next_pid++); u32 tid = n->tid;
        n->c = t->c; n->c.undo = NULL; n->c.nundo = 0; n->c.trap = 0; n->c.ll = ~0u; memcpy(n->mask, t->mask, 16); memcpy(n->comm, t->comm, 16); n->altfl = 2;
        if (sp) n->c.r[29] = sp;
        if (fl & 0x80000) n->c.tls = tls;
        if (fl & 0x100000) put32(ptid, tid);
        if (fl & 0x1000000) put32(ctid, tid);
        if (fl & 0x200000) n->cleartid = ctid;
        n->c.r[2] = 0; n->c.r[7] = 0; return tid;
    }
    materialize(t);
    struct proc *c = proc_new(p); struct thread *n = thread_new(c, c->pid);
    n->c = t->c; n->c.undo = NULL; n->c.trap = 0; n->c.ll = ~0u; memcpy(n->mask, t->mask, 16); memcpy(n->comm, t->comm, 16); n->altsp = t->altsp; n->altn = t->altn; n->altfl = t->altfl;
    if (sp) n->c.r[29] = sp;
    if (fl & 0x80000) n->c.tls = tls;
    if (fl & 0x400) { c->files = p->files; c->files->ref++; }
    else { c->files = xalloc(sizeof *c->files); memcpy(c->files, p->files, sizeof *c->files); c->files->ref = 1; for (u32 k = 0; k < NFD; k++) if (c->files->f[k]) c->files->f[k]->ref++; }
    c->as = p->as; c->as->ref++;
    n->c.r[2] = 0; n->c.r[7] = 0;
    if (fl & 0x100000) put32(ptid, c->pid);
    if (fl & 0x100) { /* CLONE_VM: vfork and posix_spawn */
        if (fl & 0x4000) { c->vfork = t; t->st = W_VFORK; t->deadline = 0; }
        return c->pid;
    }
    /* fork: run the child at once, on the parent's memory, noting what it changes */
    n->c.undocap = 65536; n->c.undo = xalloc(n->c.undocap * 8); c->borrow = 1; p->frozen = 1;
    for (struct proc *q = procs; q; q = q->next) if (q != c && q->as == p->as) q->frozen = 1;
    if (fl & 0x1000000) { struct thread *s = cur; cur = n; put32(ctid, c->pid); cur = s; }
    if (fl & 0x200000) n->cleartid = ctid;
    return c->pid;
}

/* ---- signals ---- */
#define BIT(s) (1u << (((s) - 1) & 31))
#define WORD(s) (((s) - 1) >> 5)
static int sig_ignored(struct proc *p, u32 s) { u32 h = p->act[s].handler; return h == 1 || (h == 0 && (s == SIGCHLD || s == SIGURG || s == SIGWINCH || s == SIGCONT)); }
static void sig_wake(struct thread *t, u32 s) { if (!(t->mask[WORD(s)] & BIT(s)) && (t->st == W_IO || t->st == W_SLEEP || t->st == W_FUTEX)) t->st = RUN; }
static void sig_thread(struct thread *t, u32 s) { if (!s || sig_ignored(t->p, s) || t->st == DEAD) return; t->pend[WORD(s)] |= BIT(s); sig_wake(t, s); }
static void sig_proc(struct proc *p, u32 s) {
    if (p->zombie) return;
    if (s == SIGCONT) p->frozen &= ~2u;
    if (s == SIGSTOP || (s >= SIGTSTP && s != SIGCONT && s < 28 && !p->act[s].handler)) { p->frozen |= 2; return; }
    if (sig_ignored(p, s) && s != SIGKILL) return;
    p->pend[WORD(s)] |= BIT(s); if (s == SIGKILL) p->frozen &= ~2u;
    for (struct thread *t = threads; t; t = t->next) if (t->p == p && t->st != DEAD && !(t->mask[WORD(s)] & BIT(s))) { sig_wake(t, s); break; }
}
static u32 sig_next(struct thread *t) {
    for (u32 w = 0; w < 4; w++) { u32 b = (t->pend[w] | t->p->pend[w]) & (~t->mask[w] | (w == 0 ? BIT(SIGKILL) : 0)); if (b) return w * 32 + __builtin_ctz(b) + 1; }
    return 0;
}
static void put_sigcontext(struct thread *t, u32 at) {
    u8 *s = (u8 *)(t->c.base + at); memset(s, 0, 592); *(u64 *)(s + 8) = t->c.pc;
    for (u32 k = 0; k < 32; k++) { *(s64 *)(s + 16 + 8 * k) = (s32)t->c.r[k]; *(u64 *)(s + 272 + 8 * k) = t->c.f[k]; }
    u32 csr = t->c.fcsr & 0x0103ffff; csr |= t->c.fcc[0] << 23; for (u32 k = 1; k < 8; k++) csr |= t->c.fcc[k] << (24 + k);
    *(u32 *)(s + 532) = csr; *(u32 *)(s + 540) = 1; *(u64 *)(s + 552) = t->c.r[32]; *(u64 *)(s + 560) = t->c.r[33];
}
static void get_sigcontext(struct thread *t, u32 at) {
    u8 *s = (u8 *)(t->c.base + at); t->c.pc = *(u32 *)(s + 8);
    for (u32 k = 0; k < 32; k++) { t->c.r[k] = *(u32 *)(s + 16 + 8 * k); t->c.f[k] = *(u64 *)(s + 272 + 8 * k); }
    t->c.r[0] = 0; u32 csr = *(u32 *)(s + 532); t->c.fcsr = csr; t->c.fcc[0] = csr >> 23 & 1; for (u32 k = 1; k < 8; k++) t->c.fcc[k] = csr >> (24 + k) & 1;
    t->c.r[32] = *(u32 *)(s + 552); t->c.r[33] = *(u32 *)(s + 560); t->c.ll = ~0u;
}
static u32 fault_addr;
static void sig_deliver(struct thread *t) { /* the calls that were waiting have been answered or wound back */
    u32 s = sig_next(t); struct proc *p = t->p; if (!s) return;
    if (t->pend[WORD(s)] & BIT(s)) t->pend[WORD(s)] &= ~BIT(s); else p->pend[WORD(s)] &= ~BIT(s);
    struct sigact a = p->act[s];
    if (a.handler == 1 && s != SIGKILL) return;
    if (a.handler == 0 || s == SIGKILL) {
        if (sig_ignored(p, s) && s != SIGKILL) return;
        if (s != SIGTERM && s != SIGKILL && s != SIGPIPE && s != SIGINT) klog("%s (%u) ended by signal %u at pc=%x ra=%x sp=%x", p->comm, p->pid, s, t->c.pc, t->c.r[31], t->c.r[29]);
        proc_exit(p, s); return;
    }
    if (t->c.undo) { struct thread *o = cur; cur = t; materialize(t); cur = o; if (t->st == DEAD) return; }
    u32 sp = t->c.r[29];
    if (a.flags & 0x08000000 && !(t->altfl & 2) && !(sp > t->altsp && sp <= t->altsp + t->altn)) sp = t->altsp + t->altn;
    u32 rt = a.flags & 8, size = rt ? 24 + 128 + 632 : 24 + 592 + 16, tramp = t->c.as->size - PAGE;
    sp = (sp - 32 - size) & ~7u;
    if (sp < PAGE || sp >= t->c.as->size) { proc_exit(p, SIGSEGV); return; }
    u32 *mask = t->use_saved ? t->saved : t->mask, sc = rt ? sp + 24 + 128 + 24 : sp + 24;
    put_sigcontext(t, sc); memcpy((void *)(t->c.base + sc + 592), mask, 16); t->use_saved = 0;
    if (rt) { u32 *si = (void *)(t->c.base + sp + 24); memset(si, 0, 128); si[0] = s; si[1] = 0; si[2] = 0; if (s == SIGSEGV || s == SIGBUS || s == SIGILL) { si[1] = 1; si[3] = fault_addr; } memset((void *)(t->c.base + sp + 152), 0, 24); }
    for (int k = 0; k < 4; k++) t->mask[k] |= a.mask[k];
    if (!(a.flags & 0x40000000)) t->mask[WORD(s)] |= BIT(s);
    if (a.flags & 0x80000000) p->act[s].handler = 0;
    t->c.r[4] = s; t->c.r[5] = rt ? sp + 24 : 0; t->c.r[6] = rt ? sp + 152 : sc; t->c.r[29] = sp; t->c.r[31] = tramp + (rt ? 8 : 0); t->c.r[25] = t->c.pc = a.handler; t->c.ll = ~0u;
}

/* ---- file calls ---- */
static s32 at_dir(s32 fd, const char *path, struct inode **d) {
    *d = cur->p->cwd; if (fd == -100 || (path && *path == '/')) return 0;
    struct file *f = fget(fd); if (!f) return -EBADF;
    if (!f->ino) return -ENOTDIR;
    *d = f->ino; return 0;
}
static s32 dev_open(struct file *f, struct inode *i) {
    f->kind = F_DEV;
    if (i->kind == D_NET) { static u32 id = 1; f->kind = F_NET; f->net = xalloc(sizeof *f->net); f->net->id = id++; f->net->next = nets_open; nets_open = f->net; }
    if (i->kind == D_EVENT) { f->ev = xalloc(sizeof *f->ev); f->link = special; special = f; }
    return 0;
}
static s32 do_open(s32 dfd, u32 upath, u32 fl, u32 mode) {
    const char *path = ustr(upath); struct inode *i, *d, *base; char last[256]; if (!path) return -EFAULT;
    s32 r = at_dir(dfd, path, &base); if (r) return r;
    if (cur->retry) { /* waiting on a FIFO's other end: this open is under way */ }
    r = walk(base, path, !(fl & O_NOFOLLOW) && (fl & (O_CREAT | O_EXCL)) != (O_CREAT | O_EXCL), &i, &d, last);
    if (r == -ENOENT && fl & O_CREAT && last[0]) {
        if (d->proc) return -EACCES;
        i = inode_new(S_REG | (mode & 07777 & ~cur->p->umask)); dir_add(d, last, i); r = 0;
    } else if (r) return r;
    else if ((fl & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) return -EEXIST;
    u32 ty = i->mode & S_FMT, acc = fl & O_ACC;
    if (ty == S_LNK && !(fl & O_PATH)) return -ELOOP;
    if (ty == S_DIR && acc) return -EISDIR;
    if (ty != S_DIR && fl & O_DIRECTORY) return -ENOTDIR;
    if (ty == S_SOCK) return -ENXIO;
    if (ty == S_REG && fl & O_TRUNC && acc) { file_size(i, 0); i->mtime = now_s(); }
    if (ty == S_FIFO) {
        if (!i->pipe) i->pipe = pipe_new();
        struct pipe *p = i->pipe;
        if (!cur->retry) { p->ref++; if (acc != 1) p->readers++; if (acc != 0) p->writers++; io_event(); }
        if (acc == 1 && !p->readers && fl & O_NONBLOCK) { p->ref--; p->writers--; return -ENXIO; }
        if (!(fl & O_NONBLOCK) && ((acc == 0 && !p->writers && !p->n) || (acc == 1 && !p->readers))) return wait_io(0);
        struct file *f = file_new(F_PIPE, fl); f->pipe = p; f->ino = i; i->ref++; return fd_install(f, 0, fl & O_CLOEXEC);
    }
    struct file *f = file_new(ty == S_DIR ? F_DIR : F_REG, fl & ~(O_CREAT | O_EXCL | O_TRUNC)); f->ino = i; i->ref++;
    if ((ty == S_CHR || ty == S_BLK) && !(fl & O_PATH)) dev_open(f, i);
    return fd_install(f, 0, fl & O_CLOEXEC);
}
static void fill_stat64(u32 *s, struct inode *i) {
    memset(s, 0, 104); u32 sz = (i->mode & S_FMT) == S_DIR ? 4096 : i->size;
    s[0] = i->dev; s[4] = i->ino; s[6] = i->mode; s[7] = i->nlink ? i->nlink : 1; s[8] = i->uid; s[9] = i->gid; s[10] = i->kind ? i->kind << 8 | i->minor : 0;
    s[14] = sz; s[16] = s[18] = s[20] = i->mtime; s[22] = 4096; s[24] = (sz + 511) / 512;
}
static void fill_stat(u32 *s, struct inode *i) {
    memset(s, 0, 144); s[0] = i->dev; s[4] = i->ino; s[5] = i->mode; s[6] = i->nlink ? i->nlink : 1; s[7] = i->uid; s[8] = i->gid; s[9] = i->kind ? i->kind << 8 | i->minor : 0;
    s[12] = (i->mode & S_FMT) == S_DIR ? 4096 : i->size; s[14] = s[16] = s[18] = i->mtime; s[20] = 4096; s[21] = (s[12] + 511) / 512;
}
static s32 stat_out(struct inode *i, u32 to, int old) { u32 s[40]; if (old) fill_stat(s, i); else fill_stat64(s, i); return out(to, s, old ? 144 : 104); }
static s32 do_stat(s32 dfd, u32 up, u32 to, int follow, int old) {
    const char *p = ustr(up); struct inode *b, *i; if (!p) return -EFAULT;
    s32 r = at_dir(dfd, p, &b); if (r) return r;
    if (!*p && dfd != -100) return stat_out(b, to, old);
    r = walk(b, p, follow, &i, NULL, NULL); return r ? r : stat_out(i, to, old);
}
static struct inode *file_ino(struct file *f) { static struct inode x; if (f->ino) return f->ino; memset(&x, 0, sizeof x); x.mode = (f->kind == F_PIPE ? S_FIFO : f->kind == F_SOCK ? S_SOCK : S_REG) | 0600; x.ino = (u32)f / 8; x.nlink = 1; return &x; }
struct lister { struct file *f; u32 cap; int old; };
static void list_add(void *x, const char *name, struct inode *i, u32 type) {
    struct lister *l = x; struct file *f = l->f; u32 n = slen(name) + 1, len = l->old ? (10 + n + 1 + 3) & ~3u : (19 + n + 7) & ~7u;
    if (f->dirn + len > l->cap) { l->cap = (l->cap + len) * 2 + 1024; f->dir = xrealloc(f->dir, l->cap); }
    u8 *d = f->dir + f->dirn; memset(d, 0, len); u32 t = type >> 12;
    if (l->old) { *(u32 *)d = i->ino; *(u32 *)(d + 4) = f->dirn + len; *(u16 *)(d + 8) = len; memcpy(d + 10, name, n); d[len - 1] = t; }
    else { *(u64 *)d = i->ino; *(u64 *)(d + 8) = f->dirn + len; *(u16 *)(d + 16) = len; d[18] = t; memcpy(d + 19, name, n); }
    f->dirn += len;
}
static s32 do_getdents(struct file *f, u32 to, u32 n, int old) {
    if (f->kind != F_DIR) return -ENOTDIR;
    if (BAD(to, n)) return -EFAULT;
    if (!f->pos || !f->dir) {
        struct lister l = { f, 0, old }; xfree(f->dir); f->dir = NULL; f->dirn = 0;
        list_add(&l, ".", f->ino, S_DIR); list_add(&l, "..", f->ino->parent ? f->ino->parent : f->ino, S_DIR);
        if (f->ino->proc) proc_list(f->ino, list_add, &l); else for (struct dent *e = f->ino->kids; e; e = e->next) list_add(&l, e->name, e->ino, e->ino->mode & S_FMT);
    }
    u32 at = f->pos, got = 0;
    while (at + got < f->dirn) { u32 len = *(u16 *)(f->dir + at + got + (old ? 8 : 16)); if (got + len > n) break; got += len; }
    if (!got && at < f->dirn) return -EINVAL;
    out(to, f->dir + at, got); f->pos += got; return got;
}
static s32 name_op(s32 dfd, u32 up, struct inode **i, struct inode **d, char *last) { /* a name that may not exist */
    const char *p = ustr(up); struct inode *b; if (!p) return -EFAULT;
    s32 r = at_dir(dfd, p, &b); if (r) return r;
    r = walk(b, p, 0, i, d, last); if (!r && (*i)->proc) return -EPERM;
    return r;
}
static s32 do_unlink(s32 dfd, u32 up, int dir) {
    struct inode *i, *d; char last[256]; s32 r = name_op(dfd, up, &i, &d, last); if (r) return r;
    int isd = (i->mode & S_FMT) == S_DIR;
    if (dir && !isd) return -ENOTDIR;
    if (!dir && isd) return -EISDIR;
    if (isd && i->kids) return -ENOTEMPTY;
    if (!last[0] || i->dev != d->dev) return -EBUSY;
    r = dir_del(d, last, &i); if (r) return r;
    if (isd) i->nlink = 0; else i->nlink--;
    inode_put(i); return 0;
}
static s32 do_rename(s32 fa, u32 a, s32 fb, u32 b) {
    struct inode *i, *d, *j, *e, *x; char la[256], lb[256];
    s32 r = name_op(fa, a, &i, &d, la); if (r) return r;
    r = name_op(fb, b, &j, &e, lb); if (r && (r != -ENOENT || !lb[0])) return r;
    if (i->dev != e->dev) return -EXDEV;
    if (i == j) return 0;
    for (struct inode *p = e; p != root_ino; p = p->parent) if (p == i) return -EINVAL;
    if (j) {
        int di = (i->mode & S_FMT) == S_DIR, dj = (j->mode & S_FMT) == S_DIR;
        if (dj && !di) return -EISDIR;
        if (!dj && di) return -ENOTDIR;
        if (dj && j->kids) return -ENOTEMPTY;
        dir_del(e, lb, &x); if (dj) x->nlink = 0; else x->nlink--;
        inode_put(x);
    }
    dir_del(d, la, &x); i->parent = NULL; dir_add(e, lb, i); i->parent = e; return 0;
}
static s32 make_node(s32 dfd, u32 up, u32 mode, const char *target) {
    struct inode *i, *d; char last[256]; s32 r = name_op(dfd, up, &i, &d, last);
    if (!r) return -EEXIST;
    if (r != -ENOENT || !last[0]) return r;
    if (d->proc) return -EPERM;
    if (!(mode & S_FMT)) mode |= S_REG;
    i = inode_new(target ? S_LNK | 0777 : (mode & S_FMT) | (mode & 07777 & ~cur->p->umask));
    if (target) { i->target = sdup(target); i->size = slen(target); }
    if ((mode & S_FMT) == S_DIR && !target) i->nlink = 2;
    if ((mode & S_FMT) == S_CHR) i->kind = D_NULL;
    dir_add(d, last, i); return 0;
}
static s32 rw_vec(struct file *f, u32 iov, u32 n, int wr) {
    s32 done = 0;
    if (n > 1024 || BAD(iov, n * 8)) return -EINVAL;
    for (u32 k = 0; k < n; k++) {
        u32 p = get32(iov + 8 * k), l = get32(iov + 8 * k + 4); if (!l) continue;
        if (BAD(p, l)) return done ? done : -EFAULT;
        if (!wr) uw(p, l);
        s32 r = wr ? f_write(f, U(p), l, &f->pos) : f_read(f, U(p), l, &f->pos);
        if (r == -9997) r = done ? 0 : wait_io(0);
        if (r < 0) { if (done) { cur->st = RUN; cur->retry = 0; return done; } return r; }
        done += r; if ((u32)r < l) break;
    }
    return done;
}
static s32 rw(s32 fd, u32 p, u32 n, int wr, u64 *pos) {
    struct file *f = fget(fd); if (!f || (f->flags & O_PATH)) return -EBADF;
    if (((f->flags & O_ACC) == (wr ? 0 : 1)) && f->kind != F_SOCK) return -EBADF;
    if (n && BAD(p, n)) return -EFAULT;
    if (n > 0x7fffffff) return -EINVAL;
    if (!wr && n) { if (cur->c.undo && n > 4096) materialize(cur); uw(p, n); }
    s32 r = wr ? f_write(f, U(p), n, pos ? pos : &f->pos) : f_read(f, U(p), n, pos ? pos : &f->pos);
    return r == -9997 ? wait_io(0) : r;
}
static s32 evdev(struct inode *i, u32 req, u32 arg) { /* as emulator/shim.c: what the Q2's keys, touch panel and wheel answer */
    u32 nr = req & 255, size = req >> 16 & 0x1fff, have = 0; int wheel = i->minor == 3, touch = i->minor == 2; u8 b[96];
    if ((req >> 8 & 255) != 'E') return -ENOTTY;
    if (!(req & 0x40000000)) return 0;
    memset(b, 0, sizeof b);
    if (nr == 1) return put32(arg, 0x010001);
    if (nr == 6) { const char *n = wheel ? "hyn_sliderbar" : touch ? "hyn_ts" : "md-gpio-keys"; have = slen(n) + 1; memcpy(b, n, have); }
    else if (nr == 0x20) b[0] = wheel || touch ? 0x0b : 3, have = 4;
    else if (nr == 0x21) { memset(b, 255, 96); have = 96; }
    else if (nr == 0x23) { if (wheel || touch) b[0] = 3, b[3] = 1; have = 8; }
    else if (nr >= 0x40 && nr < 0x80) { *(u32 *)(b + 8) = wheel ? 200 : nr == 0x40 ? 319 : nr == 0x41 ? 374 : 1; have = 24; }
    else if (nr == 2) have = 8;
    else if (nr == 9) b[0] = wheel || touch ? 2 : 0, have = 4;
    else if (nr == 0x18) have = 96;
    else if (nr > 0x20 && nr < 0x40) have = 2;
    else have = size < 8 ? size : 8;
    if (have > size) have = size;
    s32 r = out(arg, b, have); return r ? r : nr >= 0x40 && nr < 0x80 ? 0 : (s32)have;
}
static u32 backlight; /* the address of demo's g_backlight_status */
static double last_pan;
static s32 fb_ioctl(u32 req, u32 arg) {
    u32 nr = req & 0xffff;
    if (nr == 0x4600 || nr == 0x4601 || nr == 0x4606) {
        u32 v[40]; memset(v, 0, sizeof v);
        v[0] = v[2] = 320; v[1] = 375; v[3] = 750; v[5] = fb_y; v[6] = 32; v[8] = 16; v[9] = 8; v[11] = 8; v[12] = 8; v[15] = 8; v[17] = 24; v[18] = 8;
        if (nr == 0x4600) return out(arg, v, 160);
        /* the panel shows a new page at its next refresh, and a program that draws faster waits for it */
        if (!cur->retry && now - last_pan < 15.5 && last_pan <= now) return wait_io(last_pan + 16);
        if (cur->retry && now < cur->deadline) return wait_io(cur->deadline);
        last_pan = now; if (BAD(arg, 160)) return -EFAULT;
        fb_y = get32(arg + 20) % 750; if (fb_y > 375) fb_y = 375;
        for (int k = 0; k < 32; k++) if (fbmaps[k].as == cur->c.as) fb_owner = cur->c.as;
        if (cur->p->demo && !fb_drawn) { fb_drawn = 1; js_event(2, 0, 0); }
        return 0;
    }
    if (nr == 0x4602) { u32 f[17]; memset(f, 0, sizeof f); memcpy(f, "jzfb", 4); f[5] = 960000; f[8] = 2; f[9] = 1 << 16; f[11] = 1280; u16 *h = (u16 *)f; h[18] = 0; h[19] = 1; h[20] = 0; f[11] = 1280; return out(arg, f, 68); }
    if (nr == 0x4611) { fb_blank = arg; return 0; }
    if (nr == 0x4620) { if (cur->retry) return 0; double t = 1000.0 / 60; return wait_io((u32)(now / t + 1) * t); }
    return 0;
}
static s32 do_ioctl(s32 fd, u32 req, u32 arg) {
    struct file *f = fget(fd); if (!f) return -EBADF;
    if (req == 0x667e) { u32 v = get32(arg); if (v) f->flags |= O_NONBLOCK; else f->flags &= ~O_NONBLOCK; return 0; }
    if (req == 0x6601 || req == 0x6602) { u32 *w = &cur->p->files->cloexec[fd / 32]; if (req == 0x6601) *w |= 1u << fd % 32; else *w &= ~(1u << fd % 32); return 0; }
    if (req == 0x467f) {
        u32 n = 0; if (f->kind == F_PIPE) n = f->pipe->n; else if (f->kind == F_SOCK) { for (struct msg *m = f->sock->q; m; m = m->next) { n += m->n - m->off; if (f->sock->type != 2) break; } } else if (f->kind == F_REG) n = f->ino->size - f->pos; else if (f->ev) n = (f->ev->w - f->ev->r) * 16;
        return put32(arg, n);
    }
    if (f->kind == F_SOCK) { /* the network interfaces: lo, and wlan0 while the pretend Wi-Fi is joined */
        char name[17]; if (BAD(arg, 32)) return -EFAULT;
        memcpy(name, U(arg), 16); name[16] = 0; int w = !scmp(name, "wlan0"), lo = !scmp(name, "lo");
        if (!w && !lo) return -ENODEV;
        u8 a[16]; memset(a, 0, 16); a[0] = 2; if (lo) { a[4] = 127; a[7] = 1; } else { a[4] = 10; a[6] = 2; a[7] = 15; }
        switch (req) {
        case 0x8913: *(u16 *)a = lo ? 0x49 : net_cur >= 0 ? 0x1043 : 0x1003; a[4] = a[7] = 0; return out(arg + 16, a, 16);
        case 0x8915: if (w && (!online || net_cur < 0)) return -EADDRNOTAVAIL; return out(arg + 16, a, 16);
        case 0x8927: { static const u8 mac[16] = { 1, 0, 2, 0x51, 0x32, 0, 0, 2 }; return out(arg + 16, mac, 16); }
        case 0x8b0f: { static const u8 good[32] = { 0, 0, 70, 206, 160, 7 }; return !w ? -EOPNOTSUPP : net_cur < 0 ? -EOPNOTSUPP : out(get32(arg + 16), good, 32); } /* how strong the Wi-Fi is: -50 dBm */
        case 0x8933: return put32(arg + 16, lo ? 1 : 2);
        case 0x8914: case 0x8916: case 0x891c: return 0;
        }
        return -EOPNOTSUPP;
    }
    if (f->kind != F_DEV) return -ENOTTY;
    switch (f->ino->kind) {
    case D_FB: return fb_ioctl(req, arg);
    case D_EVENT: return evdev(f->ino, req, arg);
    case D_MCU:
        if (cur->p->demo && backlight && !*(u8 *)U(backlight)) *(u8 *)U(backlight) = 1;
        if (req & 0x80000000 && arg) { u32 n = req >> 16 & 0x1fff; if (!BAD(arg, n)) { uw(arg, n); memset(U(arg), 0, n); if (n >= 4 && (req & 255) == 0x73) *(u32 *)U(arg) = 1; } }
        return 0;
    case D_DAC: return 0;
    }
    return -ENOTTY;
}
static s32 do_fcntl(s32 fd, u32 cmd, u32 arg) {
    struct file *f = fget(fd); if (!f) return -EBADF;
    u32 *w = &cur->p->files->cloexec[fd / 32], b = 1u << fd % 32;
    switch (cmd) {
    case 0: case 1030: if (arg >= NFD) return -EINVAL; f->ref++; return fd_install(f, arg, cmd == 1030);
    case 1: return *w & b ? 1 : 0;
    case 2: if (arg & 1) *w |= b; else *w &= ~b; return 0;
    case 3: return (f->flags & ~O_CLOEXEC) | (f->kind == F_SOCK || f->kind == F_EVENTFD ? 2 : 0);
    case 4: f->flags = (f->flags & ~(O_NONBLOCK | O_APPEND)) | (arg & (O_NONBLOCK | O_APPEND)); return 0;
    case 14: case 33: if (!BAD(arg, 2)) { uw(arg, 2); *(u16 *)U(arg) = 2; } return 0; /* no lock in the way */
    case 6: case 7: case 34: case 35: case 23: case 24: return 0;
    case 1031: case 1032: return 65536;
    }
    return -EINVAL;
}

/* ---- waiting on several files ---- */
static void timers_run(void) {
    for (struct file *f = special; f; f = f->link) if (f->kind == F_TIMERFD && f->next && now >= f->next) {
        u64 n = 1; if (f->every > 0) { n += (u64)((now - f->next) / f->every); f->next += n * f->every; } else f->next = 0;
        f->count += n; io_event();
    }
    for (struct proc *p = procs; p; p = p->next) if (p->alarm && now >= p->alarm) { p->alarm = p->alarm_every ? now + p->alarm_every : 0; sig_proc(p, SIGALRM); }
}
static s32 do_poll(u32 at, u32 n, double ms) {
    if (n > NFD || (n && BAD(at, n * 8))) return -EINVAL;
    s32 hits = 0; uw(at, n * 8);
    for (u32 k = 0; k < n; k++) {
        s32 fd = get32(at + 8 * k); u16 *e = U(at + 8 * k + 4), m = 0;
        if (fd >= 0) { struct file *f = fget(fd); if (!f) m = POLLNVAL; else { m = f_poll(f); if (m & POLLIN) m |= 0x40; m &= e[0] | POLLERR | POLLHUP; } }
        e[1] = m; if (m) hits++;
    }
    if (hits || ms == 0 || expired()) return hits;
    return wait_io(until(ms));
}
static s32 do_select(u32 n, u32 rs, u32 ws, u32 es, double ms) {
    if (n > NFD) return -EINVAL;
    u32 in[2][NFD / 32], res[2][NFD / 32], words = (n + 31) / 32; s32 hits = 0; memset(res, 0, sizeof res);
    for (u32 k = 0; k < words; k++) { in[0][k] = rs ? get32(rs + 4 * k) : 0; in[1][k] = ws ? get32(ws + 4 * k) : 0; }
    for (u32 fd = 0; fd < n; fd++) {
        u32 a = in[0][fd / 32] >> fd % 32 & 1, b = in[1][fd / 32] >> fd % 32 & 1; if (!a && !b) continue;
        struct file *f = fget(fd); if (!f) return -EBADF;
        u32 m = f_poll(f);
        if (a && m & (POLLIN | POLLHUP | POLLERR)) res[0][fd / 32] |= 1u << fd % 32, hits++;
        if (b && m & (POLLOUT | POLLERR)) res[1][fd / 32] |= 1u << fd % 32, hits++;
    }
    if (!hits && ms != 0 && !expired()) return wait_io(until(ms));
    for (u32 k = 0; k < words; k++) { if (rs) put32(rs + 4 * k, res[0][k]); if (ws) put32(ws + 4 * k, res[1][k]); if (es) put32(es + 4 * k, 0); }
    return hits;
}
static s32 do_epoll_wait(s32 fd, u32 at, s32 max, s32 ms) {
    struct file *f = fget(fd); s32 n = 0; if (!f || f->kind != F_EPOLL) return -EBADF;
    if (max <= 0 || BAD(at, max * 16)) return -EINVAL;
    uw(at, max * 16);
    for (struct epitem *e = f->items; e && n < max; e = e->next) {
        u32 m = f_poll(e->f) & (e->events | POLLERR | POLLHUP);
        if (e->events & 1u << 31) { u32 fresh = m & ~e->last; e->last = m; if (!fresh) continue; }
        if (!m) continue;
        *(u32 *)U(at + 16 * n) = m; *(u64 *)U(at + 16 * n + 8) = e->data; n++;
        if (e->events & 1u << 30) e->events = 0;
    }
    if (n || ms == 0 || expired()) return n;
    return wait_io(until(ms));
}
static double ts_ms(u32 p) { return (double)(s32)get32(p) * 1000 + get32(p + 4) / 1e6; }
static s32 put_ts(u32 p, double ms) { u32 v[2] = { (u32)(ms / 1000) }; v[1] = (u32)((ms - v[0] * 1000.0) * 1e6); if (v[1] > 999999999) v[1] = 999999999; return out(p, v, 8); }
static double clock_ms(u32 id) {
    switch (id) { case 0: case 5: case 11: return js_wall(); case 2: return cur->p->cpu_ms; case 3: return cur->cpu_ms; default: return now = js_now(); }
}
static s32 do_futex(u32 at, u32 op, u32 val, u32 ts, u32 at2, u32 val3) {
    u32 cmd = op & 127; if (BAD(at, 4) || at & 3) return -EFAULT;
    u32 host = cur->c.base + at;
    switch (cmd) {
    case 0: case 9:
        if (cur->retry) { if (expired()) return -ETIMEDOUT; cur->st = W_FUTEX; return BLOCK; }
        if (*(u32 *)host != val) return -EAGAIN;
        cur->deadline = 0;
        if (ts) { double t = ts_ms(ts); cur->deadline = cmd == 0 ? now + t : op & 256 ? now + t - js_wall() : t; if (cur->deadline <= now) return -ETIMEDOUT; }
        cur->faddr = host; cur->fbits = cmd == 9 ? val3 : ~0u; cur->st = W_FUTEX; cur->retry = 1; return BLOCK;
    case 1: case 10: case 3: case 4: case 5: {
        s32 n = 0; u32 bits = cmd == 10 ? val3 : ~0u, moved = 0;
        if (cmd == 4 && *(u32 *)host != val3) return -EAGAIN;
        if (cmd == 5) {
            u32 *p = U(at2), o = *p, a = (s32)(val3 << 8) >> 20, c = (s32)(val3 << 20) >> 20; u32 k = val3 >> 28 & 7; if (val3 >> 31) a = 1u << a;
            *p = k == 0 ? a : k == 1 ? o + a : k == 2 ? o | a : k == 3 ? o & ~a : o ^ a;
            u32 q = val3 >> 24 & 15; int hit = q == 0 ? o == c : q == 1 ? o != c : q == 2 ? (s32)o < (s32)c : q == 3 ? (s32)o <= (s32)c : q == 4 ? (s32)o > (s32)c : (s32)o >= (s32)c;
            if (hit) for (struct thread *t = threads; t; t = t->next) if (t->st == W_FUTEX && t->faddr == cur->c.base + at2 && ts) { t->st = RUN; t->retry = 0; t->c.r[2] = t->c.r[7] = 0; ts--; n++; }
        }
        for (struct thread *t = threads; t; t = t->next) if (t->st == W_FUTEX && t->faddr == host && t->fbits & bits) {
            if (n < (s32)val) { t->st = RUN; t->retry = 0; t->c.r[2] = t->c.r[7] = 0; n++; }
            else if ((cmd == 3 || cmd == 4) && moved < ts) { t->faddr = cur->c.base + at2; moved++; }
            else if (cmd != 5) break;
        }
        return cmd == 4 ? n + (s32)moved : n;
    }
    }
    return -ENOSYS;
}
static s32 do_wait(s32 pid, u32 st, u32 opt, u32 ru) {
    int any = 0;
    for (struct proc *p = procs; p; p = p->next) {
        if (p->parent != cur->p || !(pid == -1 || (u32)pid == p->pid || (pid == 0 && p->pgid == cur->p->pgid) || (pid < -1 && p->pgid == (u32)-pid))) continue;
        any = 1; if (!p->zombie) continue;
        if (st) put32(st, p->status);
        if (ru && !BAD(ru, 72)) { uw(ru, 72); memset(U(ru), 0, 72); }
        u32 id = p->pid; proc_reap(p); return id;
    }
    if (!any) return -ECHILD;
    return opt & 1 ? 0 : wait_io(0);
}

/* ---- socket calls ---- */
static struct sock *sget(s32 fd, struct file **pf, s32 *e) { struct file *f = fget(fd); *pf = f; *e = -EBADF; if (!f) return NULL; *e = -ENOTSOCK; return f->kind == F_SOCK ? f->sock : NULL; }
static s32 addr_out(const u8 *a, u32 n, u32 to, u32 len) { if (!to || !len) return 0; u32 cap = get32(len); out(to, a, n < cap ? n : cap); return put32(len, n); }
static s32 new_socket_fd(struct sock *s, u32 type) { struct file *f = file_new(F_SOCK, 2 | (type & O_NONBLOCK)); f->sock = s; return fd_install(f, 0, type & O_CLOEXEC); }
static s32 do_socket(u32 d, u32 type) {
    u32 t = type & 15; if (d != 1 && d != 2 && d != 10) return -EAFNOSUPPORT;
    if (t != 1 && t != 2 && t != 5) return -EPERM;
    return new_socket_fd(sock_new(d, t), type);
}
static s32 do_recvfrom(s32 fd, u32 p, u32 n, u32 fl, u32 addr, u32 len) {
    struct file *f; s32 e; struct sock *s = sget(fd, &f, &e); if (!s) return e;
    if (BAD(p, n)) return -EFAULT;
    if (expired()) return -EAGAIN;
    struct msg *m = NULL; uw(p, n); s32 r = sock_recv(s, U(p), n, fl | (f->flags & O_NONBLOCK ? 0x40 : 0), &m);
    if (m) { if (addr) addr_out(m->addr, m->alen, addr, len); msg_free(m); }
    return r == -9997 ? wait_io(cur->retry ? cur->deadline : s->opt ? now + s->opt : 0) : r;
}
static s32 do_recvmsg(s32 fd, u32 mh, u32 fl) {
    struct file *f; s32 e; struct sock *s = sget(fd, &f, &e); if (!s) return e;
    if (BAD(mh, 28)) return -EFAULT;
    u32 iov = get32(mh + 8), n = get32(mh + 12), total = 0; if (n > 1024) return -EMSGSIZE;
    for (u32 k = 0; k < n; k++) total += get32(iov + 8 * k + 4);
    if (total > 1 << 20) total = 1 << 20;
    u8 *b = xalloc(total + 8); struct msg *m = NULL;
    s32 r = expired() ? -EAGAIN : sock_recv(s, b, total, fl | (f->flags & O_NONBLOCK ? 0x40 : 0), &m);
    if (r >= 0) {
        u32 at = 0; for (u32 k = 0; k < n && at < (u32)r; k++) { u32 l = get32(iov + 8 * k + 4); if (l > r - at) l = r - at; if (l) out(get32(iov + 8 * k), b + at, l); at += l; }
        u32 ctl = get32(mh + 16), cap = get32(mh + 20), used = 0, name = get32(mh);
        if (name && m && m->alen) { u32 c = get32(mh + 4); out(name, m->addr, m->alen < c ? m->alen : c); put32(mh + 4, m->alen); } else put32(mh + 4, 0);
        if (m && m->nfd && ctl && cap >= 12 + 4 * m->nfd) {
            put32(ctl, 12 + 4 * m->nfd); put32(ctl + 4, 0xffff); put32(ctl + 8, 1);
            for (u32 k = 0; k < m->nfd; k++) { put32(ctl + 12 + 4 * k, fd_install(m->fds[k], 0, fl & 0x40000000)); m->fds[k] = NULL; }
            used = 12 + 4 * m->nfd;
        }
        put32(mh + 20, used); put32(mh + 24, 0);
    }
    if (m) msg_free(m);
    xfree(b); return r == -9997 ? wait_io(cur->retry ? cur->deadline : s->opt ? now + s->opt : 0) : r;
}
static s32 do_sendmsg(s32 fd, u32 mh, u32 fl) {
    struct file *f; s32 e; struct sock *s = sget(fd, &f, &e); if (!s) return e;
    if (BAD(mh, 28)) return -EFAULT;
    u32 iov = get32(mh + 8), n = get32(mh + 12), total = 0, name = get32(mh), nl = get32(mh + 4), ctl = get32(mh + 16), cl = get32(mh + 20); if (n > 1024) return -EMSGSIZE;
    for (u32 k = 0; k < n; k++) { u32 l = get32(iov + 8 * k + 4); if (l && BAD(get32(iov + 8 * k), l)) return -EFAULT; total += l; }
    if (total > 1 << 22) return -EMSGSIZE;
    u8 *b = xalloc(total + 8); u32 at = 0; for (u32 k = 0; k < n; k++) { u32 l = get32(iov + 8 * k + 4); memcpy(b + at, U(get32(iov + 8 * k)), l); at += l; }
    struct file *fds[16]; u32 nfd = 0;
    if (ctl && cl >= 12 && get32(ctl + 4) == 0xffff && get32(ctl + 8) == 1) for (u32 o = 12; o + 4 <= get32(ctl) && nfd < 16; o += 4) { struct file *g = fget(get32(ctl + o)); if (g) fds[nfd++] = g; }
    s32 r = name && BAD(name, nl) ? -EFAULT : sock_send(s, b, total, fl | (f->flags & O_NONBLOCK ? 0x40 : 0), name ? U(name) : NULL, nl > 110 ? 110 : nl, fds, nfd);
    xfree(b); return r;
}
static s32 do_accept(s32 fd, u32 addr, u32 len, u32 fl) {
    struct file *f; s32 e; struct sock *s = sget(fd, &f, &e); if (!s) return e;
    if (!s->listening) return -EINVAL;
    if (!s->npend) return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
    struct sock *c = s->pending[0]; s->npend--; for (u32 k = 0; k < s->npend; k++) s->pending[k] = s->pending[k + 1];
    io_event(); u8 none[2] = { s->domain, 0 }; const u8 *a = none; u32 n = 2; if (c->peer && c->peer->alen) a = c->peer->addr, n = c->peer->alen;
    addr_out(a, n, addr, len); return new_socket_fd(c, fl);
}
static s32 do_getsockopt(s32 fd, u32 lv, u32 name, u32 val, u32 len) {
    struct file *f; s32 e; struct sock *s = sget(fd, &f, &e); if (!s) return e;
    u32 v = 0;
    if (lv == 0xffff) {
        if (name == 18) { struct sock *p = s->peer; u32 c[3] = { p ? p->pid : 0, 0, 0 }; if (get32(len) < 12) return -EINVAL; out(val, c, 12); return put32(len, 12); }
        if (name == 0x1007) { v = s->err; s->err = 0; } else if (name == 0x1008) v = s->type; else if (name == 0x1001 || name == 0x1002) v = 212992; else if (name == 0x1009) v = s->listening; else if (name == 0x1028) v = 0;
        else if (name == 31 || name == 59) return -ENOPROTOOPT;
    }
    put32(val, v); return put32(len, 4);
}

/* ---- the table ---- */
static void rlimit(u32 r, u32 *v) { v[0] = v[1] = 0x7fffffff; if (r == 3) v[0] = 2u << 20; if (r == 5) { v[0] = 1024; v[1] = 1024; } if (r == 4) v[0] = 0; if (r == 8) v[0] = v[1] = 1000; if (r == 9) v[0] = v[1] = 65536; }
static u32 missing[16];
static s32 syscall_(u32 nr, u32 *a) {
    struct thread *t = cur; struct proc *p = t->p; struct file *f; struct inode *i; s32 r; const char *s;
    if (t->c.undo) switch (nr) { /* what a forked child does on its way to exec; anything else gets it memory of its own */
        case 1: case 3: case 4: case 5: case 6: case 11: case 12: case 20: case 24: case 33: case 41: case 47: case 49: case 50: case 54: case 55: case 57: case 60: case 63: case 64: case 65: case 66: case 76: case 85: case 97: case 192: case 194: case 195: case 220: case 222: case 246: case 263: case 283: case 288: case 298: case 309: case 327: break;
        case 34: break;
        default: if (materialize(t)) return NORET;
    }
    switch (nr) {
    case 0: { u32 b[6]; for (int k = 0; k < 5; k++) b[k] = a[k + 1]; b[5] = get32(t->c.r[29] + 24); return syscall_(a[0] - 4000, b); }
    case 1: if (p->nthreads > 1) { thread_end(t); return NORET; } proc_exit(p, (a[0] & 255) << 8); return NORET;
    case 246: proc_exit(p, (a[0] & 255) << 8); return NORET;
    case 2: return do_clone(SIGCHLD, 0, 0, 0, 0);
    case 120: return do_clone(a[0], a[1], a[2], a[3], a[4]);
    case 3: return rw(a[0], a[1], a[2], 0, NULL);
    case 4: return rw(a[0], a[1], a[2], 1, NULL);
    case 5: return do_open(-100, a[0], a[1], a[2]);
    case 8: return do_open(-100, a[0], O_CREAT | O_TRUNC | 1, a[1]);
    case 288: return do_open(a[0], a[1], a[2], a[3]);
    case 6: return fd_close(p, a[0]);
    case 7: return do_wait(a[0], a[1], a[2], 0);
    case 114: return do_wait(a[0], a[1], a[2], a[3]);
    case 278: { /* waitid */
        s32 id = a[0] == 1 ? (s32)a[1] : a[0] == 2 ? -(s32)a[1] : -1, any = 0;
        for (struct proc *q = procs; q; q = q->next) if (q->parent == p && (id == -1 || (u32)id == q->pid || (id < -1 && q->pgid == (u32)-id))) {
            any = 1; if (!q->zombie) continue;
            if (a[2]) { u32 v[32]; memset(v, 0, 128); v[0] = SIGCHLD; v[2] = q->status & 127 ? 2 : 1; v[3] = q->pid; v[5] = q->status & 127 ? q->status & 127 : q->status >> 8; out(a[2], v, 128); }
            if (!(a[3] & 0x1000000)) proc_reap(q);
            return 0;
        }
        if (!any) return -ECHILD;
        if (a[3] & 1) { if (a[2]) put32(a[2] + 12, 0); return 0; }
        return wait_io(0);
    }
    case 9: case 296: { struct inode *d; char last[256]; r = name_op(nr == 9 ? -100 : (s32)a[0], a[nr == 9 ? 0 : 1], &i, &d, last); if (r) return r; struct inode *x; r = name_op(nr == 9 ? -100 : (s32)a[2], a[nr == 9 ? 1 : 3], &x, &d, last); if (!r) return -EEXIST; if (r != -ENOENT) return r; if ((i->mode & S_FMT) == S_DIR) return -EPERM; if (i->dev != d->dev) return -EXDEV; dir_add(d, last, i); i->nlink++; return 0; }
    case 10: return do_unlink(-100, a[0], 0);
    case 40: return do_unlink(-100, a[0], 1);
    case 294: return do_unlink(a[0], a[1], a[2] & 0x200);
    case 11: {
        struct strs av = {0}, ev = {0}; s = ustr(a[0]); if (!s) return -EFAULT;
        char *path = sdup(s);
        for (u32 q = a[1]; q; q += 4) { u32 v = get32(q); if (!v) break; const char *c = ustr(v); if (c) strs_add(&av, c); }
        for (u32 q = a[2]; q; q += 4) { u32 v = get32(q); if (!v) break; const char *c = ustr(v); if (c) strs_add(&ev, c); }
        r = do_exec(t, path, &av, &ev); xfree(path); xfree(av.b); xfree(ev.b); return r ? r : NORET;
    }
    case 12: s = ustr(a[0]); if (!s) return -EFAULT; r = walk(p->cwd, s, 1, &i, NULL, NULL); if (r) return r; if ((i->mode & S_FMT) != S_DIR) return -ENOTDIR; i->ref++; p->cwd->ref--; p->cwd = i; return 0;
    case 133: f = fget(a[0]); if (!f || f->kind != F_DIR) return -EBADF; f->ino->ref++; p->cwd->ref--; p->cwd = f->ino; return 0;
    case 13: { u32 v = now_s(); if (a[0]) put32(a[0], v); return v; }
    case 14: return make_node(-100, a[0], a[1], NULL);
    case 290: return make_node(a[0], a[1], a[2], NULL);
    case 15: case 299: s = ustr(a[nr == 15 ? 0 : 1]); if (!s) return -EFAULT; r = walk(p->cwd, s, 1, &i, NULL, NULL); if (r) return r; i->mode = (i->mode & S_FMT) | (a[nr == 15 ? 1 : 2] & 07777); return 0;
    case 94: f = fget(a[0]); if (!f) return -EBADF; if (f->ino) f->ino->mode = (f->ino->mode & S_FMT) | (a[1] & 07777); return 0;
    case 16: case 202: case 95: case 291: return 0; /* chown */
    case 19: case 140: {
        f = fget(a[0]); if (!f) return -EBADF; if (f->kind == F_PIPE || f->kind == F_SOCK) return -ESPIPE;
        s64 o = nr == 19 ? (s32)a[1] : (s64)((u64)a[1] << 32 | a[2]); u32 w = nr == 19 ? a[2] : a[4];
        o += w == 1 ? (s64)f->pos : w == 2 ? (f->kind == F_DEV ? 960000 : (s64)f->ino->size) : 0;
        if (o < 0 || w > 2) return -EINVAL;
        f->pos = o; if (nr == 19) return o;
        return out(a[3], &f->pos, 8);
    }
    case 20: return p->pid;
    case 222: return t->tid;
    case 64: return p->parent ? p->parent->pid : 1;
    case 65: return p->pgid;
    case 132: { struct proc *q = a[0] ? pfind(a[0]) : p; return q ? (s32)q->pgid : -ESRCH; }
    case 57: { struct proc *q = a[0] ? pfind(a[0]) : p; if (!q) return -ESRCH; q->pgid = a[1] ? a[1] : q->pid; return 0; }
    case 66: p->sid = p->pgid = p->pid; return p->pid;
    case 151: return p->sid;
    case 21: case 22: case 52: { /* mount and umount: only the card's place matters */ return nr == 21 ? 0 : -EINVAL; }
    case 23: case 46: case 81: case 185: case 190: case 138: case 139: case 170 + 1000: return 0;
    case 24: case 47: case 49: case 50: return 0;
    case 80: return 0;
    case 186: case 191: put32(a[0], 0); put32(a[1], 0); put32(a[2], 0); return 0;
    case 25: case 79: case 262: return 0; /* the clock is the browser's */
    case 27: { double left = p->alarm ? p->alarm - now : 0; p->alarm = a[0] ? now + a[0] * 1000.0 : 0; p->alarm_every = 0; return (s32)((left + 999) / 1000); }
    case 104: if (a[0]) return 0; if (a[1]) { double e = (s32)get32(a[1]) * 1000.0 + get32(a[1] + 4) / 1000.0, v = (s32)get32(a[1] + 8) * 1000.0 + get32(a[1] + 12) / 1000.0; p->alarm = v > 0 ? now + v : 0; p->alarm_every = e; } if (a[2]) { u32 z[4] = {0}; out(a[2], z, 16); } return 0;
    case 105: { double l = p->alarm ? p->alarm - now : 0; if (l < 0) l = 0; u32 z[4] = { 0, 0, l / 1000, (u32)(l * 1000) % 1000000 }; return out(a[1], z, 16); }
    case 29: return wait_io(0);
    case 30: case 267: case 316: case 292: s = ustr(nr == 316 || nr == 292 ? a[1] : a[0]); if (!s) return 0; r = walk(p->cwd, s, 1, &i, NULL, NULL); if (r) return r; i->mtime = now_s(); { u32 tp = nr == 316 || nr == 292 ? a[2] : a[1]; if (tp && nr == 30) i->mtime = get32(tp + 4); else if (tp && get32(tp + 12) < 1000000000) i->mtime = get32(tp + 8); } return 0;
    case 33: case 300: { struct inode *b; s = ustr(a[nr == 33 ? 0 : 1]); if (!s) return -EFAULT; r = at_dir(nr == 33 ? -100 : (s32)a[0], s, &b); if (r) return r; r = walk(b, s, 1, &i, NULL, NULL); if (r) return r; return a[nr == 33 ? 1 : 2] & 1 && (i->mode & S_FMT) == S_REG && !(i->mode & 0111) ? -EACCES : 0; }
    case 34: p->nice += (s32)a[0]; return 0;
    case 96: { struct proc *q = a[1] ? pfind(a[1]) : p; return 20 - (q ? q->nice : 0); }
    case 97: { struct proc *q = a[1] ? pfind_tid(a[1]) : p; if (!q) return -ESRCH; q->nice = a[2]; return 0; }
    case 36: case 342: case 118: case 152: case 305: return 0;
    case 144: f = NULL; for (struct vma *v = p->as->vmas; v; v = v->next) if (v->ino && v->ino->shared == v) shared_sync(v->ino); return 0;
    case 37: {
        if (a[1] > 127) return -EINVAL;
        if ((s32)a[0] > 1) { struct proc *q = pfind(a[0]); if (!q) return -ESRCH; if (a[1]) sig_proc(q, a[1]); return 0; }
        if (a[0] == 1) { if (a[1] == SIGTERM) js_event(3, 0, 0); if (a[1] == SIGUSR1 || a[1] == SIGUSR2) js_event(4, 0, 0); return 0; }
        s32 g = a[0] == 0 ? (s32)p->pgid : -(s32)a[0]; u32 n = 0;
        for (struct proc *q = procs; q; q = q->next) if (!q->zombie && ((s32)a[0] == -1 ? q != p : (s32)q->pgid == g)) { n++; if (a[1]) sig_proc(q, a[1]); }
        return n ? 0 : -ESRCH;
    }
    case 236: case 266: { u32 id = a[nr == 236 ? 0 : 1], sg = a[nr == 236 ? 1 : 2]; for (struct thread *q = threads; q; q = q->next) if (q->tid == id && q->st != DEAD) { if (sg) sig_thread(q, sg); return 0; } return -ESRCH; }
    case 38: return do_rename(-100, a[0], -100, a[1]);
    case 295: case 351: return do_rename(a[0], a[1], a[2], a[3]);
    case 39: return make_node(-100, a[0], S_DIR | (a[1] & 07777), NULL);
    case 289: return make_node(a[0], a[1], S_DIR | (a[2] & 07777), NULL);
    case 83: s = ustr(a[0]); return s ? make_node(-100, a[1], S_LNK, s) : -EFAULT;
    case 297: s = ustr(a[0]); return s ? make_node(a[1], a[2], S_LNK, s) : -EFAULT;
    case 85: case 298: {
        struct inode *b; u32 k = nr == 298; s = ustr(a[k]); if (!s) return -EFAULT; r = at_dir(k ? (s32)a[0] : -100, s, &b); if (r) return r;
        r = walk(b, s, 0, &i, NULL, NULL); if (r) return r; if ((i->mode & S_FMT) != S_LNK) return -EINVAL;
        u32 n = slen(i->target); if (n > a[k + 2]) n = a[k + 2]; r = out(a[k + 1], i->target, n); return r ? r : (s32)n;
    }
    case 41: f = fget(a[0]); if (!f) return -EBADF; f->ref++; return fd_install(f, 0, 0);
    case 63: case 327: f = fget(a[0]); if (!f || a[1] >= NFD) return -EBADF; if (a[0] == a[1]) return a[1]; f->ref++; fd_close(p, a[1]); return fd_install(f, a[1], nr == 327 && a[2] & O_CLOEXEC);
    case 42: case 328: {
        struct pipe *q = pipe_new(); q->ref = 2; q->readers = q->writers = 1; u32 fl = nr == 328 ? a[1] : 0;
        struct file *x = file_new(F_PIPE, fl & O_NONBLOCK), *y = file_new(F_PIPE, 1 | (fl & O_NONBLOCK)); x->pipe = y->pipe = q;
        s32 m = fd_install(x, 0, fl & O_CLOEXEC), n = fd_install(y, 0, fl & O_CLOEXEC); if (m < 0 || n < 0) return -EMFILE;
        if (nr == 42) { t->c.r[3] = n; return m; }
        put32(a[0], m); put32(a[0] + 4, n); return 0;
    }
    case 43: { u32 v[4] = { p->cpu_ms / 10, 0, 0, 0 }; if (a[0]) out(a[0], v, 16); return (u32)(now / 10); }
    case 45: return do_brk(p->as, a[0]);
    case 54: return do_ioctl(a[0], a[1], a[2]);
    case 55: case 220: return do_fcntl(a[0], a[1], a[2]);
    case 60: { u32 o = p->umask; p->umask = a[0] & 0777; return o; }
    case 61: return 0;
    case 75: case 128: case 129: return 0;
    case 76: { u32 v[2]; rlimit(a[0], v); return out(a[1], v, 8); }
    case 338: if (a[3]) { u32 v[2]; rlimit(a[1], v); u64 w[2] = { v[0] == 0x7fffffff ? ~0ull : v[0], v[1] == 0x7fffffff ? ~0ull : v[1] }; return out(a[3], w, 16); } return 0;
    case 77: { u32 v[18]; memset(v, 0, 72); double m = p->cpu_ms; v[0] = m / 1000; v[1] = (u32)(m * 1000) % 1000000; return out(a[1], v, 72); }
    case 78: if (a[0]) { double w = js_wall(); u32 v[2] = { w / 1000 }; v[1] = (w - v[0] * 1000.0) * 1000; out(a[0], v, 8); } if (a[1]) { u32 z[2] = {0}; out(a[1], z, 8); } return 0;
    case 88: js_event(a[2] == 0x1234567 ? 3 : 4, 0, 0); return 0;
    case 90: case 210: f = NULL; if (!(a[3] & 0x800)) { f = fget(a[4]); if (!f) return -EBADF; } return do_mmap(p->as, a[0], a[1], a[2], a[3], f, nr == 90 ? a[5] : a[5] * PAGE);
    case 91: if (a[0] & 4095 || a[0] >= p->as->size || a[1] > p->as->size - a[0]) return -EINVAL; as_unmap(p->as, a[0], a[0] + PGUP(a[1])); return 0;
    case 125: if (a[0] >= p->as->size || a[1] > p->as->size - a[0]) return -ENOMEM; do_protect(p->as, a[0], a[0] + PGUP(a[1]), a[2] & 7); return 0;
    case 167: { /* mremap */
        u32 o = PGUP(a[1]), n = PGUP(a[2]); if (n == o) return a[0]; if (n < o) { as_unmap(p->as, a[0] + n, a[0] + o); return a[0]; }
        struct vma *v = vma_find(p->as, a[0]); if (!v || v->ino) return -EINVAL;
        int room = a[0] + n <= p->as->mmap_top; for (struct vma *w = p->as->vmas; w && room; w = w->next) if (w->start < a[0] + n && w->end > a[0] + o && w != v) room = 0; if (v->end > a[0] + o) room = 0;
        if (room) { vma_add(p->as, a[0] + o, a[0] + n, v->prot, NULL, 0, 0); return a[0]; }
        if (!(a[3] & 1)) return -ENOMEM; u32 pr = v->prot; s32 d = do_mmap(p->as, 0, n, pr, 0x802, NULL, 0); if (d < 0) return d;
        memcpy(U(d), U(a[0]), o); as_unmap(p->as, a[0], a[0] + o); return d;
    }
    case 218: if (a[2] == 4) for (struct vma *v = p->as->vmas; v; v = v->next) { u32 b = v->start > a[0] ? v->start : a[0], e = v->end < a[0] + PGUP(a[1]) ? v->end : a[0] + PGUP(a[1]); if (b < e && !v->ino) memset(U(b), 0, e - b); } return 0;
    case 217: case 154: case 155: case 156: case 157: case 254: case 223: return 0;
    case 147: code_drop(p->as, a[0] & ~4095u, a[0] + a[1]); return 0;
    case 92: case 211: s = ustr(a[0]); if (!s) return -EFAULT; r = walk(p->cwd, s, 1, &i, NULL, NULL); if (r) return r; return file_size(i, a[nr == 92 ? 1 : 2]);
    case 93: case 212: f = fget(a[0]); if (!f) return -EBADF; if (f->kind != F_REG) return f->kind == F_DEV ? 0 : -EINVAL; { struct inode *q = f->ino; u32 n = a[nr == 93 ? 1 : 2]; if (q->shared && q->shared_as && n > q->size) { shared_sync(q); } q->mtime = now_s(); return file_size(q, n); }
    case 320: f = fget(a[0]); if (!f || f->kind != F_REG) return -EBADF; { u32 end = a[2] + a[4]; if (!(a[1] & 1) && end > f->ino->size) return file_size(f->ino, end); } return 0;
    case 99: case 100: case 255: case 256: {
        if (nr == 99 || nr == 255) { s = ustr(a[0]); if (!s) return -EFAULT; r = walk(p->cwd, s, 1, &i, NULL, NULL); if (r) return r; } else { f = fget(a[0]); if (!f) return -EBADF; i = file_ino(f); }
        u32 ty = i->dev == 3 ? 0x4d44 : i->dev == 5 ? 0x9fa0 : 0x01021994;
        if (nr < 200) { u32 v[16]; memset(v, 0, 64); v[0] = ty; v[1] = v[2] = 4096; v[3] = 7790720; v[4] = 6000000; v[5] = 100000; v[6] = 90000; v[7] = 6000000; v[10] = 255; return out(a[1], v, 64); }
        u32 v[24]; memset(v, 0, 96); v[0] = ty; v[1] = v[2] = 4096; v[4] = 7790720; v[6] = 6000000; v[8] = 100000; v[10] = 90000; v[12] = 6000000; v[16] = 255; return out(a[2], v, 88);
    }
    case 106: return do_stat(-100, a[0], a[1], 1, 1);
    case 107: return do_stat(-100, a[0], a[1], 0, 1);
    case 213: return do_stat(-100, a[0], a[1], 1, 0);
    case 214: return do_stat(-100, a[0], a[1], 0, 0);
    case 293: return do_stat(a[0], a[1], a[2], !(a[3] & 0x100), 0);
    case 108: case 215: f = fget(a[0]); return f ? stat_out(file_ino(f), a[1], nr == 108) : -EBADF;
    case 116: { u32 v[16], u = used_kb(); memset(v, 0, 64); v[0] = now / 1000; v[4] = 117864; v[5] = u < 117864 ? 117864 - u : 0; ((u16 *)v)[20] = 60; v[13] = 1024; return out(a[0], v, 64); }
    case 119: get_sigcontext(t, t->c.r[29] + 24); memcpy(t->mask, U(t->c.r[29] + 24 + 592), 16); return NORET;
    case 193: get_sigcontext(t, t->c.r[29] + 176); memcpy(t->mask, U(t->c.r[29] + 176 + 592), 16); return NORET;
    case 122: { char u[390]; memset(u, 0, 390); memcpy(u, "Linux", 5); memcpy(u + 65, "q2", 2); memcpy(u + 130, "5.10.0", 6); memcpy(u + 195, "#1 SMP PREEMPT", 14); memcpy(u + 260, "mips", 4); memcpy(u + 325, "(none)", 6); return out(a[0], u, 390); }
    case 141: case 219: f = fget(a[0]); return f ? do_getdents(f, a[1], a[2], nr == 141) : -EBADF;
    case 142: return do_select(a[0], a[1], a[2], a[3], a[4] ? (s32)get32(a[4]) * 1000.0 + get32(a[4] + 4) / 1000.0 : -1);
    case 301: return do_select(a[0], a[1], a[2], a[3], a[4] ? ts_ms(a[4]) : -1);
    case 188: return do_poll(a[0], a[1], (s32)a[2]);
    case 302: return do_poll(a[0], a[1], a[2] ? ts_ms(a[2]) : -1);
    case 143: return 0;
    case 145: case 146: f = fget(a[0]); return f ? rw_vec(f, a[1], a[2], nr == 146) : -EBADF;
    case 200: case 201: { u64 o = (u64)a[5] << 32 | a[4]; return rw(a[0], a[1], a[2], nr == 201, &o); }
    case 158: case 160: return 0;
    case 159: return put32(a[1], 0);
    case 161: return 0;
    case 162: t->c.fuel = 0; return 0;
    case 163: return a[0] ? 99 : 0;
    case 164: return a[0] ? 1 : 0;
    case 165: { u32 v[2] = { 0, 10000000 }; return out(a[1], v, 8); }
    case 239: return 0;
    case 240: { u32 v = 3; r = put32(a[2], v); return r ? r : 4; }
    case 312: if (a[0]) put32(a[0], 0); return 0;
    case 166: case 265: {
        if (t->retry) { if (expired()) return 0; t->st = W_SLEEP; return BLOCK; }
        u32 at = nr == 166 ? a[0] : a[2]; if (BAD(at, 8)) return -EFAULT; double ms = ts_ms(at);
        if (nr == 265 && a[1] & 1) t->deadline = a[0] == 0 ? now + ms - js_wall() : ms; else t->deadline = now + ms;
        if (t->deadline <= now) return 0;
        t->st = W_SLEEP; t->retry = 1; return BLOCK;
    }
    case 263: return put_ts(a[1], clock_ms(a[0]));
    case 264: { u32 v[2] = { 0, 1000 }; return a[1] ? out(a[1], v, 8) : 0; }
    case 168: return do_accept(a[0], a[1], a[2], 0);
    case 334: return do_accept(a[0], a[1], a[2], a[3]);
    case 169: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; if (BAD(a[1], a[2])) return -EFAULT; return sock_bind(q, U(a[1]), a[2]); }
    case 170: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; if (BAD(a[1], a[2])) return -EFAULT; return sock_connect(f, U(a[1]), a[2]); }
    case 171: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; if (!q->peer) return -ENOTCONN; u8 none[2] = { q->domain, 0 }; return q->peer->alen ? addr_out(q->peer->addr, q->peer->alen, a[1], a[2]) : addr_out(none, 2, a[1], a[2]); }
    case 172: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; u8 z[28]; memset(z, 0, 28); z[0] = q->domain; return q->alen ? addr_out(q->addr, q->alen, a[1], a[2]) : addr_out(z, q->domain == 1 ? 2 : q->domain == 2 ? 16 : 28, a[1], a[2]); }
    case 173: return do_getsockopt(a[0], a[1], a[2], a[3], a[4]);
    case 181: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; if (a[1] == 0xffff && a[2] == 0x1006) { double ms = (s32)get32(a[3]) * 1000.0 + get32(a[3] + 4) / 1000.0; q->opt = ms; } return 0; }
    case 174: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; if (!q->alen) { u8 any[16]; memset(any, 0, 16); any[0] = q->domain; sock_bind(q, any, q->domain == 1 ? 2 : 16); } q->listening = 1; return 0; }
    case 175: return do_recvfrom(a[0], a[1], a[2], a[3], 0, 0);
    case 176: return do_recvfrom(a[0], a[1], a[2], a[3], a[4], a[5]);
    case 177: return do_recvmsg(a[0], a[1], a[2]);
    case 178: case 180: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; u32 ad = nr == 180 ? a[4] : 0, al = ad ? a[5] : 0; if (BAD(a[1], a[2]) && a[2]) return -EFAULT; if (ad && (al > 110 || BAD(ad, al))) return -EINVAL; return sock_send(q, U(a[1]), a[2], a[3] | (f->flags & O_NONBLOCK ? 0x40 : 0), ad ? U(ad) : NULL, al, NULL, 0); }
    case 179: return do_sendmsg(a[0], a[1], a[2]);
    case 182: { struct sock *q = sget(a[0], &f, &r); if (!q) return r; if (a[1] != 1) q->rshut = 1; if (a[1] != 0) { q->wshut = 1; if (q->peer && q->type != 1) q->peer->rshut = 1; } io_event(); return 0; }
    case 183: return do_socket(a[0], a[1]);
    case 184: { struct sock *x = sock_new(1, a[1] & 15), *y = sock_new(1, a[1] & 15); x->peer = y; y->peer = x; x->conn = y->conn = 1; s32 m = new_socket_fd(x, a[1]), n = new_socket_fd(y, a[1]); put32(a[3], m); put32(a[3] + 4, n); return 0; }
    case 192: /* prctl */
        if (a[0] == 15) { s = ustr(a[1]); if (s) { memset(t->comm, 0, 16); for (int k = 0; k < 15 && s[k]; k++) t->comm[k] = s[k]; if (t->tid == p->pid) memcpy(p->comm, t->comm, 16); } return 0; }
        if (a[0] == 16) return out(a[1], t->comm, 16);
        if (a[0] == 46) return 1; /* PR_GET_FP_MODE: 64-bit registers */
        return a[0] == 45 ? 0 : a[0] == 1 || a[0] == 4 || a[0] == 38 || a[0] == 8 || a[0] == 3 || a[0] == 2 ? 0 : -EINVAL;
    case 194: { u32 g = a[0]; if (!g || g > 127) return -EINVAL; if (a[2]) { r = out(a[2], &p->act[g], 24); if (r) return r; } if (a[1]) { if (g == SIGKILL || g == SIGSTOP) return -EINVAL; if (BAD(a[1], 24)) return -EFAULT; memcpy(&p->act[g], U(a[1]), 24); } return 0; }
    case 195: { u32 o[4]; memcpy(o, t->mask, 16); if (a[1]) { if (BAD(a[1], 16)) return -EFAULT; u32 *v = U(a[1]); for (int k = 0; k < 4; k++) t->mask[k] = a[0] == 1 ? o[k] | v[k] : a[0] == 2 ? o[k] & ~v[k] : v[k]; } return a[2] ? out(a[2], o, 16) : 0; }
    case 196: { u32 o[4]; for (int k = 0; k < 4; k++) o[k] = (t->pend[k] | p->pend[k]) & t->mask[k]; return out(a[0], o, 16); }
    case 197: { u32 *v = U(a[0]); for (u32 g = 1; g < 128; g++) if (v[WORD(g)] & BIT(g) && (t->pend[WORD(g)] | p->pend[WORD(g)]) & BIT(g)) { t->pend[WORD(g)] &= ~BIT(g); p->pend[WORD(g)] &= ~BIT(g); if (a[1]) { uw(a[1], 128); memset(U(a[1]), 0, 128); put32(a[1], g); } return g; } if (expired()) return -EAGAIN; return wait_io(until(a[2] ? ts_ms(a[2]) : -1)); }
    case 199: if (!t->retry) { memcpy(t->saved, t->mask, 16); memcpy(t->mask, U(a[0]), 16); t->use_saved = 1; } return wait_io(0);
    case 203: { char b[512]; u32 n = path_of(p->cwd, b, 512) + 1; if (n > a[1]) return -ERANGE; r = out(a[0], b, n); return r ? r : (s32)n; }
    case 204: case 205: return 0;
    case 206: { u32 o[3] = { t->altsp, t->altfl, t->altn }; u32 v[3]; if (a[0]) { if (BAD(a[0], 12)) return -EFAULT; memcpy(v, U(a[0]), 12); } if (a[1]) { o[1] = o[2]; o[2] = t->altfl; out(a[1], o, 12); } if (a[0]) { t->altsp = v[0]; t->altn = v[1]; t->altfl = v[2]; } return 0; }
    case 207: case 237: {
        struct file *g = fget(a[1]); f = fget(a[0]); if (!f || !g || g->kind != F_REG) return -EBADF;
        u64 o = a[2] ? get32(a[2]) : g->pos; r = file_load(g->ino); if (r) return r; u32 n = a[3]; if (n > 262144) n = 262144;
        if (o >= g->ino->size) return 0; if (n > g->ino->size - o) n = g->ino->size - o;
        r = f_write(f, g->ino->data + o, n, &f->pos); if (r > 0) { o += r; if (a[2]) { put32(a[2], o); if (nr == 237) put32(a[2] + 4, 0); } else g->pos = o; } return r;
    }
    case 238: return do_futex(a[0], a[1], a[2], a[3], a[4], a[5]);
    case 248: case 326: { f = file_new(F_EPOLL, 2); return fd_install(f, 0, nr == 326 && a[0] & O_CLOEXEC); }
    case 249: {
        f = fget(a[0]); struct file *g = fget(a[2]); if (!f || !g || f->kind != F_EPOLL) return -EBADF;
        struct epitem **e = &f->items; while (*e && !((*e)->fd == a[2] && (*e)->f == g)) e = &(*e)->next;
        if (a[1] == 2) { struct epitem *d = *e; if (!d) return -ENOENT; *e = d->next; xfree(d); return 0; }
        if (a[1] == 1) { if (*e) return -EEXIST; *e = xalloc(sizeof **e); (*e)->fd = a[2]; (*e)->f = g; } else if (!*e) return -ENOENT;
        (*e)->events = get32(a[3]); memcpy(&(*e)->data, U(a[3] + 8), 8); (*e)->last = 0; io_event(); return 0;
    }
    case 250: case 313: return do_epoll_wait(a[0], a[1], a[2], a[3]);
    case 252: t->cleartid = a[0]; return t->tid;
    case 283: t->c.tls = a[0]; return 0;
    case 284: case 329: f = file_new(F_DUMMY, 0); return fd_install(f, 0, nr == 329 && a[0] & O_CLOEXEC);
    case 285: { static u32 wd = 1; return wd++; }
    case 286: return 0;
    case 309: return 0;
    case 319: case 325: f = file_new(F_EVENTFD, 2 | (nr == 325 ? a[1] & O_NONBLOCK : 0)); f->count = a[0]; f->sem = nr == 325 && a[1] & 1; return fd_install(f, 0, nr == 325 && a[1] & O_CLOEXEC);
    case 321: f = file_new(F_TIMERFD, 2 | (a[1] & O_NONBLOCK)); f->clock = a[0]; f->link = special; special = f; return fd_install(f, 0, a[1] & O_CLOEXEC);
    case 322: case 323: {
        f = fget(a[0]); if (!f || f->kind != F_TIMERFD) return -EBADF; u32 to = nr == 322 ? a[1] : a[3];
        if (to) { put_ts(to, f->every); put_ts(to + 8, f->next > now ? f->next - now : 0); }
        if (nr == 323) { double e = ts_ms(a[2]), v = ts_ms(a[2] + 8); f->every = e; f->count = 0; f->next = v > 0 ? (a[1] & 1 ? (f->clock == 0 ? now + v - js_wall() : v) : now + v) : 0; }
        return 0;
    }
    case 353: if (BAD(a[0], a[1])) return -EFAULT; uw(a[0], a[1]); js_random(U(a[0]), a[1]); return a[1];
    case 354: i = inode_new(S_REG | 0600); i->nlink = 0; f = file_new(F_REG, 2); f->ino = i; i->ref++; return fd_install(f, 0, a[1] & 1);
    }
    if (nr < 512 && !(missing[nr / 32] >> nr % 32 & 1)) { missing[nr / 32] |= 1u << nr % 32; klog("no system call %u (%s)", nr, p->comm); }
    return -ENOSYS;
}

/* ---- running ---- */
static void do_syscall(struct thread *t) {
    struct cpu *c = &t->c; u32 nr = c->r[2] - 4000, a[6] = { c->r[4], c->r[5], c->r[6], c->r[7], 0, 0 };
    if (!BAD(c->r[29] + 16, 8)) { a[4] = get32(c->r[29] + 16); a[5] = get32(c->r[29] + 20); }
    u32 was = c->pc; t->sysno = nr; nsys++;
    s32 r = syscall_(nr, a);
    if (trace > 1) klog("[%u %s] %u(%x,%x,%x,%x) = %d%s pc %x", t->tid, t->comm, nr, a[0], a[1], a[2], a[3], r, t->retry ? " again" : "", was);
    if (r == NORET) { t->retry = 0; return; }
    if (r == BLOCK) return;
    if (t->st != W_VFORK) t->st = RUN;
    t->retry = 0;
    if (r < 0 && r > -4096) { c->r[2] = -r; c->r[7] = 1; } else { c->r[2] = r; c->r[7] = 0; }
}
static void run_thread(struct thread *t) {
    struct cpu *c = &t->c; cur = t; double t0 = js_now(); now = t0; c->fuel = SLICE; c->ll = ~0u; u32 fuel0 = SLICE;
    if (t->retry) {
        u32 s = sig_next(t);
        if (s && (t->p->act[s].handler > 1 || s == SIGKILL || !sig_ignored(t->p, s))) { /* interrupted: made again after the handler, or told so */
            u32 nr = t->sysno, never = nr == 188 || nr == 142 || nr == 302 || nr == 301 || nr == 166 || nr == 199 || nr == 250 || nr == 313 || nr == 29 || nr == 197;
            t->retry = 0; t->st = RUN;
            if (t->p->act[s].flags & 0x10000000 && !never) c->pc -= 4; else { c->r[2] = EINTR; c->r[7] = 1; }
        } else { t->st = RUN; do_syscall(t); }
    }
    while (t->st == RUN) {
        if (sig_next(t)) { sig_deliver(t); if (t->st != RUN) break; }
        if (t->p->frozen) break;
        if (c->fuel <= 0) break;
        if (c->undo) {
            while (!c->trap && c->fuel > 0 && c->nundo + 4096 < c->undocap) c->pc = interp_logged(c, c->pc);
            if (!c->trap && (c->nundo + 4096 >= c->undocap || c->fuel <= 0)) { if (materialize(t)) break; c->fuel = SLICE / 2; continue; }
        } else cpu_run(c);
        u32 tr = c->trap; if (!tr) break;
        c->trap = 0;
        if (tr == T_SYSCALL) { do_syscall(t); continue; }
        fault_addr = c->pc;
        klog("%s (%u): trap %u at pc=%x ra=%x sp=%x v0=%x a0=%x t9=%x", t->comm, t->p->pid, tr, c->pc, c->r[31], c->r[29], c->r[2], c->r[4], c->r[25]);
        for (u32 k = 0; k < 32; k += 8) klog("  $%2u %08x %08x %08x %08x %08x %08x %08x %08x", k, c->r[k], c->r[k + 1], c->r[k + 2], c->r[k + 3], c->r[k + 4], c->r[k + 5], c->r[k + 6], c->r[k + 7]);
        if (!BAD(c->r[29], 256)) for (u32 k = 0; k < 64; k += 8) { u32 *w = U(c->r[29] + 4 * k); klog("  sp+%02x %08x %08x %08x %08x %08x %08x %08x %08x", 4 * k, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]); }
        u32 s = tr == T_SEGV ? SIGSEGV : tr == T_ILL ? SIGILL : tr == T_BREAK || tr == T_TRAP ? (tr == T_TRAP ? SIGFPE : SIGTRAP) : SIGSEGV;
        if (t->p->act[s].handler < 2 || t->mask[WORD(s)] & BIT(s)) { proc_exit(t->p, s); break; }
        sig_thread(t, s);
    }
    jit_flush();
    stat_total += fuel0 - (u32)c->fuel;
    double d = js_now() - t0; if (t->p) { t->p->cpu_ms += d; t->cpu_ms += d; }
}
static void sweep(void) { /* ended threads, and orphans nobody will wait for */
    for (struct thread **q = &threads; *q;) if ((*q)->st == DEAD) { struct thread *t = *q; *q = t->next; xfree(t->c.undo); xfree(t); } else q = &(*q)->next;
    for (struct proc *p = procs, *n; p; p = n) { n = p->next; if (p->zombie && !p->parent) proc_reap(p); }
}

/* ---- for JavaScript ---- */
static u32 busy_thread;
/* Runs for up to ms. Returns how long nothing will happen (ms), 0 when there is more to do now. */
EXPORT(q2_run) double q2_run(double ms) {
    double end = js_now() + ms;
    for (;;) {
        now = js_now(); timers_run();
        if (io_flag) { io_flag = 0; for (struct thread *t = threads; t; t = t->next) if (t->st == W_IO) t->st = RUN; }
        double wake = now + 1000; int ran = 0;
        for (struct thread *t = threads; t; t = t->next) {
            if (t->st == W_IO || t->st == W_FUTEX || t->st == W_SLEEP) if (t->deadline && t->retry) { if (now >= t->deadline) t->st = RUN; else if (t->deadline < wake) wake = t->deadline; }
            if (t->st != RUN || t->p->frozen) continue;
            busy_thread = (u32)t; run_thread(t); busy_thread = 0; ran = 1;
            if (js_now() >= end) { sweep(); return 0; }
        }
        sweep();
        if (ran || io_flag) continue;
        for (struct file *f = special; f; f = f->link) if (f->kind == F_TIMERFD && f->next && f->next < wake) wake = f->next;
        for (struct proc *p = procs; p; p = p->next) if (p->alarm && p->alarm < wake) wake = p->alarm;
        now = js_now(); if (wake <= now) continue;
        return wake - now;
    }
}
/* A guest program reached outside linear memory: WebAssembly stopped us in the middle of it. */
EXPORT(q2_fault) void q2_fault(void) {
    struct thread *t = (struct thread *)busy_thread; busy_thread = 0; if (!t || t->st == DEAD || t->p->zombie) return;
    klog("%s (%u): bad address near pc=%x ra=%x", t->comm, t->p->pid, t->c.pc, t->c.r[31]); proc_exit(t->p, SIGSEGV); sweep();
}
EXPORT(q2_alloc) void *q2_alloc(u32 n) { return xalloc(n); }
EXPORT(q2_free) void q2_free(void *p) { xfree(p); }
EXPORT(q2_mount) s32 q2_mount(const u8 *img_, u32 n) { next_pid = 2; now = js_now(); return squash_mount(img_, n); }
EXPORT(q2_mkdir) s32 q2_mkdir(const char *p, u32 dev) { s32 r = mkdirs(p); if (r) return r; struct inode *i; if (dev && !walk(root_ino, p, 1, &i, NULL, NULL)) i->dev = dev; return 0; }
EXPORT(q2_put) s32 q2_put(const char *path, const void *d, u32 n, u32 mode, u32 mtime) {
    s32 r = put_file(path, d, n, mode); struct inode *i; if (!r && !walk(root_ino, path, 1, &i, NULL, NULL)) { if (mtime) i->mtime = mtime; } return r;
}
EXPORT(q2_rename) s32 q2_rename(const char *a, const char *b) { struct inode *i, *d, *x, *e; char la[256], lb[256]; s32 r = walk(root_ino, a, 0, &i, &d, la); if (r) return r; r = walk(root_ino, b, 0, &x, &e, lb); if (!r) return -EEXIST; dir_del(d, la, &x); i->parent = NULL; dir_add(e, lb, i); return 0; }
static struct inode *look;
EXPORT(q2_open) s32 q2_open(const char *p) { s32 r = walk(root_ino, p, 1, &look, NULL, NULL); if (r) return r; if ((look->mode & S_FMT) == S_DIR) return -EISDIR; r = file_load(look); if (r) return r; shared_sync(look); return look->size; }
EXPORT(q2_data) u8 *q2_data(void) { return look->data; }
EXPORT(q2_mtime) u32 q2_mtime(void) { return look->mtime; }
/* Every file and folder below a folder, as "f name\n" and "d name\n" lines; the buffer is the caller's to free. */
static char *lst; static u32 lstn, lstcap;
static void list_tree(struct inode *d, const char *pre) {
    for (struct dent *e = d->kids; e; e = e->next) {
        u32 ty = e->ino->mode & S_FMT; if (ty != S_REG && ty != S_DIR) continue;
        char b[1200]; u32 n = fmt(b, sizeof b, "%c %s%s\n", ty == S_DIR ? 'd' : 'f', pre, e->name); if (n >= sizeof b) continue;
        if (lstn + n + 1 > lstcap) { lstcap = (lstn + n) * 2 + 4096; lst = xrealloc(lst, lstcap); }
        memcpy(lst + lstn, b, n + 1); lstn += n;
        if (ty == S_DIR) { char q[1200]; fmt(q, sizeof q, "%s%s/", pre, e->name); list_tree(e->ino, q); }
    }
}
EXPORT(q2_list) char *q2_list(const char *p) { struct inode *i; lst = xalloc(4096); lstn = 0; lstcap = 4096; if (!walk(root_ino, p, 1, &i, NULL, NULL)) list_tree(i, ""); return lst; }
static void device(const char *path, u32 kind, u32 minor) { struct inode *i, *d; char last[256]; if (!walk(root_ino, path, 0, &i, &d, last)) { dir_del(d, last, &i); i->nlink = 0; } else if (!last[0]) return; i = inode_new(S_CHR | 0666); i->kind = kind; i->minor = minor; dir_add(d, last, i); }
static u32 elf_symbol(const u8 *d, u32 n, const char *want) {
    u32 sh = rd32(d + 32), es = rd16(d + 46), ns = rd16(d + 48); if (es < 40 || sh > n || es * ns > n - sh) return 0;
    for (u32 k = 0; k < ns; k++) {
        const u8 *s = d + sh + k * es; if (rd32(s + 4) != 11) continue;
        u32 off = rd32(s + 16), len = rd32(s + 20), link = rd32(s + 24); if (link >= ns || off > n || len > n - off) continue;
        const u8 *st = d + sh + link * es; u32 so = rd32(st + 16), sn = rd32(st + 20); if (so > n || sn > n - so) continue;
        for (u32 q = 0; q + 16 <= len; q += 16) { u32 x = rd32(d + off + q); if (x < sn && !scmp((const char *)d + so + x, want)) return rd32(d + off + q + 4); }
    }
    return 0;
}
/* Makes the devices and readies demo's copy: its input handlers are set up only when the player's serial
 * number (from flash that is not here) has 14 characters, so that branch is made to pass. */
EXPORT(q2_setup) s32 q2_setup(void) {
    fbmem = xalloc(960000); mkdirs("/dev/input"); mkdirs("/dev/shm"); mkdirs("/tmp"); mkdirs("/proc"); mkdirs("/mnt/data"); mkdirs("/mnt/mmc");
    device("/dev/null", D_NULL, 3); device("/dev/zero", D_ZERO, 5); device("/dev/full", D_ZERO, 7); device("/dev/random", D_RANDOM, 8); device("/dev/urandom", D_RANDOM, 9); device("/dev/tty", D_TTY, 0); device("/dev/console", D_LOG, 1);
    device("/dev/fb0", D_FB, 0); device("/dev/mcu", D_MCU, 0); device("/dev/shanling_dac", D_DAC, 0); device("/dev/q2audio", D_AUDIO, 0); device("/dev/q2net", D_NET, 0);
    char b[24]; for (u32 k = 1; k <= 4; k++) { fmt(b, 24, "/dev/input/event%u", k); device(b, D_EVENT, k); }
    struct inode *i; s32 r = walk(root_ino, "/proc", 1, &i, NULL, NULL); if (r) return r; i->proc = P_ROOT; i->dev = 5;
    r = walk(root_ino, "/release/bin/demo", 1, &i, NULL, NULL); if (r) return r;
    r = file_load(i); if (r) return r;
    u8 *d = i->data; u32 n = i->size, start = elf_symbol(d, n, "home_page_init"), ph = rd32(d + 28), np = rd16(d + 44), at = 0;
    backlight = elf_symbol(d, n, "g_backlight_status");
    for (u32 k = 0; k < np && start; k++) { const u8 *p = d + ph + 32 * k; if (rd32(p) == 1 && start >= rd32(p + 8) && start - rd32(p + 8) < rd32(p + 16)) at = start - rd32(p + 8) + rd32(p + 4); }
    if (!at) { klog("this firmware has no home_page_init: input will not work"); return 0; }
    for (u32 k = at; k < at + 128 && k + 4 <= n; k += 4) { u32 w = rd32(d + k); if (w == 0x10000007) return 0; if (w == 0x10430007) { d[k + 2] = 0; d[k] = 7; d[k + 1] = 0; d[k + 3] = 0x10; return 0; } }
    klog("the serial-number check was not found: input may not work"); return 0;
}
/* args and env: strings one after another, each ending in 0 */
EXPORT(q2_spawn) s32 q2_spawn(const char *path, const char *args, u32 na, const char *env, u32 ne) {
    now = js_now(); struct proc *p = proc_new(NULL); struct thread *t = thread_new(p, p->pid); p->exe = root_ino; root_ino->ref++; p->files = xalloc(sizeof *p->files); p->files->ref = 1; p->as = xalloc(sizeof *p->as); p->as->ref = 1; p->as->pages = xalloc(8);
    struct inode *c; cur = t; if (!walk(root_ino, "/dev/console", 1, &c, NULL, NULL)) { struct file *f = file_new(F_DEV, 2); f->ino = c; c->ref++; f->ref = 3; p->files->f[0] = p->files->f[1] = p->files->f[2] = f; }
    struct strs a = {0}, e = {0}; while (na--) { strs_add(&a, args); args += slen(args) + 1; } while (ne--) { strs_add(&e, env); env += slen(env) + 1; }
    s32 r = do_exec(t, path, &a, &e); xfree(a.b); xfree(e.b); if (r) { klog("cannot start %s: %d", path, r); proc_exit(p, 127 << 8); return r; }
    return p->pid;
}
EXPORT(q2_input) void q2_input(u32 dev, const u32 *ev, u32 n) { /* n events of type | code << 16, value */
    double w = js_wall(); u32 s = w / 1000, us = (w - s * 1000.0) * 1000;
    for (struct file *f = special; f; f = f->link) if (f->ev && f->ino->minor == dev) for (u32 k = 0; k < n; k++) {
        struct evq *q = f->ev; if (q->w - q->r >= 512) q->r++;
        u32 *b = (u32 *)q->b[q->w++ & 511]; b[0] = s; b[1] = us; b[2] = ev[2 * k]; b[3] = ev[2 * k + 1];
    }
    io_event();
}
static u32 fb_hash[2]; static u64 fb_seen; static u32 *shown;
/* The picture as 375x320 RGBA when it has changed since the last call, else 0. */
EXPORT(q2_frame) u32 *q2_frame(void) {
    if (shown && fb_seen == stat_total) return NULL; /* nothing has run */
    fb_seen = stat_total; if (!shown) shown = xalloc(375 * 320 * 4);
    static u32 *prev; int first = !prev; if (first) prev = xalloc(480000);
    const u32 *s = (u32 *)fbmem; for (int k = 0; k < 32; k++) if (fb_owner && fbmaps[k].as == fb_owner) s = (u32 *)(fb_owner->base + fbmaps[k].at);
    s += fb_y * 320; const u64 *x = (u64 *)s, *y = (u64 *)prev; u32 diff = first || fb_blank != fb_hash[0];
    for (u32 k = 0; k < 60000 && !diff; k += 8) diff = ((x[k] ^ y[k]) | (x[k + 1] ^ y[k + 1]) | (x[k + 2] ^ y[k + 2]) | (x[k + 3] ^ y[k + 3]) | (x[k + 4] ^ y[k + 4]) | (x[k + 5] ^ y[k + 5]) | (x[k + 6] ^ y[k + 6]) | (x[k + 7] ^ y[k + 7])) != 0;
    if (!diff) return NULL;
    memcpy(prev, s, 480000); fb_hash[0] = fb_blank;
    for (u32 r = 0; r < 375; r++) for (u32 c = 0; c < 320; c++) { u32 v = fb_blank ? 0 : s[r * 320 + c]; shown[(319 - c) * 375 + r] = 0xff000000 | (v & 0xff00) | (v >> 16 & 255) | (v & 255) << 16; }
    return shown;
}
EXPORT(q2_changes) u32 q2_changes(u32 dev) { return changes[dev & 7]; }
/* on: the page passes web requests on, and the pretend Wi-Fi is one the player knows */
EXPORT(q2_wifi) void q2_wifi(u32 on) { online = on; if (on) { memset(&nets[0], 0, sizeof nets[0]); nets[0].used = 1; memcpy(nets[0].ssid, "\"" WSSID "\"", sizeof WSSID + 2); memcpy(nets[0].key, "NONE", 5); } wifi_start(); }
/* part of an answer; last: 1: that was all of it, 2: it broke off. Returns 0 when nobody waits for it. */
EXPORT(q2_net) u32 q2_net(u32 id, const u8 *d, u32 n, u32 last) {
    struct net *q = nets_open; while (q && q->id != id) q = q->next;
    if (!q) return 0;
    if (q->n + n > q->cap) { if (q->r) { memmove(q->b, q->b + q->r, q->n - q->r); q->n -= q->r; q->r = 0; } if (q->n + n > q->cap) { u32 c = (q->n + n) * 3 / 2 + 4096; u8 *b = xrealloc(q->b, c); if (!b) { q->done = 1; io_event(); return 0; } q->b = b; q->cap = c; } }
    memcpy(q->b + q->n, d, n); q->n += n; if (last) q->done = last;
    io_event(); return 1;
}
EXPORT(q2_audio) void q2_audio(u32 on) { audio_on = on; }
EXPORT(q2_trace) void q2_trace(u32 v) { trace = v; }
extern u32 jit_max, jit_dump;
EXPORT(q2_jitmax) void q2_jitmax(u32 n, u32 dump) { jit_max = n; jit_dump = dump; }
EXPORT(q2_jit) void q2_jit(u32 on, u32 threshold) { jit_on = on; if (threshold) jit_threshold = threshold; }
EXPORT(q2_stats) double *q2_stats(void) {
    static double s[12]; s[0] = stat_total; s[1] = stat_interp; s[2] = stat_regions; s[3] = stat_modules; s[4] = stat_jitms; s[5] = stat_jitbytes; s[6] = nsys; s[7] = used_kb(); s[8] = __builtin_wasm_memory_size(0) * 65536.0; s[9] = fb_drawn;
    u32 n = 0; for (struct thread *t = threads; t; t = t->next) n++;
    s[10] = n; return s;
}
EXPORT(q2_ps) void q2_ps(void) {
    for (struct thread *t = threads; t; t = t->next) klog("%u/%u %s [%s] state %u frozen %u call %u retry %u cpu %u ms pc %x ra %x wait %x due %d", t->p->pid, t->tid, t->p->comm, t->comm, t->st, t->p->frozen, t->sysno, t->retry, (u32)t->cpu_ms, t->c.pc, t->c.r[31], t->faddr - t->c.base, t->deadline ? (s32)(t->deadline - now) : -1);
}
