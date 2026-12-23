/* The Linux the Q2's programs expect: processes, threads, signals, files, sockets, and the Q2's own devices.
 * One host thread runs every guest thread in turn. A call that has to wait leaves its registers alone and is
 * simply made again when something has happened (W_IO), so each call is written once, without waiting inside. */
#include "os.h"
enum { NFD = 1024, NSIG = 128, SLICE = 400000 };
enum { SIGHUP = 1, SIGINT, SIGQUIT, SIGILL, SIGTRAP, SIGABRT, SIGEMT, SIGFPE, SIGKILL, SIGBUS, SIGSEGV, SIGSYS, SIGPIPE, SIGALRM, SIGTERM,
       SIGUSR1, SIGUSR2, SIGCHLD, SIGPWR, SIGWINCH, SIGURG, SIGIO, SIGSTOP, SIGTSTP, SIGCONT };
enum { O_ACC = 3, O_APPEND = 8, O_NONBLOCK = 0x80, O_CREAT = 0x100, O_TRUNC = 0x200, O_EXCL = 0x400, O_DIRECTORY = 0x10000, O_NOFOLLOW = 0x20000, O_CLOEXEC = 0x80000, O_PATH = 0x200000 };
enum { BLOCK = -9999, NORET = -9998 };
enum { POLLIN = 1, POLLPRI = 2, POLLOUT = 4, POLLERR = 8, POLLHUP = 16, POLLNVAL = 32, POLLRDHUP = 0x2000 };

enum fkind { F_REG, F_DIR, F_PIPE, F_SOCK, F_DEV, F_EVENTFD, F_TIMERFD, F_EPOLL, F_NET, F_DUMMY };
/* a web request (guest/libcurl.c): what the page has answered and nobody has read yet */
struct net { u32 id, asked, done, r, n, cap; u8 *b; struct net *next; };
struct pipe { u8 *buf; u32 cap, r, n, readers, writers, ref; };
struct evq { u32 r, w; u8 b[512][16]; };
struct epitem { struct epitem *next; struct file *f; u32 fd, events, last; u64 data; };
struct file {
    enum fkind kind; u32 ref, flags; u64 pos; struct inode *ino;
    struct pipe *pipe; struct sock *sock; struct evq *ev;
    u64 count; u32 sem;                    /* eventfd */
    double next; double every; u32 clock;  /* timerfd */
    struct epitem *items;
    struct net *net;
    u8 *dir; u32 dirn;                     /* a folder's entries, as they were when it was first read */
    struct file *link;                     /* every open timerfd and input device */
};
struct msg { struct msg *next; u32 n, off, nfd; struct file *fds[16]; u32 alen; u8 addr[112]; u8 *data; };
struct sock {
    u32 domain, type, ref, port, conn, listening, backlog, rshut, wshut, err, queued, pid, opt;
    struct sock *peer; struct inode *bound; u32 alen; u8 addr[112];
    struct sock *pending[32]; u32 npend; struct msg *q, *qe;
    int (*service)(struct sock *from, const u8 *p, u32 n); /* answered by the core itself */
    struct sock *next;
};
struct vma { struct vma *next; u32 start, end, prot, shared; struct inode *ino; u32 off; };
struct sigact { u32 flags, handler, mask[4]; };
struct files { u32 ref; struct file *f[NFD]; u32 cloexec[NFD / 32]; };
struct proc {
    struct proc *next, *parent; u32 pid, pgid, sid, nthreads, zombie, status, frozen, borrow; s32 nice;
    struct as *as; struct files *files; struct sigact *act; struct inode *cwd, *exe; u32 umask;
    char comm[16]; char *cmdline; u32 cmdn; struct thread *vfork;  /* waiting for us to exec or exit */
    double alarm, alarm_every; double cpu_ms; u32 pend[4]; u32 started, demo;
};
enum tstate { RUN, W_IO, W_FUTEX, W_SLEEP, W_VFORK, DEAD };
struct thread {
    struct cpu c; struct thread *next; struct proc *p; u32 tid; enum tstate st; u32 retry; double deadline;
    u32 faddr, fbits; u32 pend[4], mask[4], saved[4], use_saved; u32 cleartid; char comm[16];
    u32 altsp, altn, altfl; double cpu_ms; u32 sysno;
};
static struct proc *procs; static struct thread *threads, *cur; static u32 next_pid = 2, io_flag, trace;
static struct net *nets_open; static u32 online; static void wifi_join(void); static struct file *special; static struct sock *socks; static double now; static u64 nsys;
static void sig_proc(struct proc *p, u32 sig); static void sig_thread(struct thread *t, u32 sig);
static void proc_exit(struct proc *p, u32 status); static int materialize(struct thread *t);
static void file_close(struct file *f);
static void io_event(void) { io_flag = 1; }

/* ---- guest memory ---- */
#define U(p) ((void *)(cur->c.base + (u32)(p)))
#define BAD(p, n) ((u32)(p) < 4096 || (u32)(p) >= cur->c.as->size || (u32)(n) > cur->c.as->size - (u32)(p))
static void uw(u32 p, u32 n) { /* about to write here: a borrowed address space keeps what was there */
    struct cpu *c = &cur->c;
    if (!c->undo) return;
    for (u32 a = p & ~3u; a < p + n; a += 4) { if (c->nundo >= c->undocap) { materialize(cur); return; } c->undo[c->nundo++] = (struct undo){ a, *(u32 *)(c->base + a) }; }
}
static int put32(u32 p, u32 v) { if (BAD(p, 4)) return -EFAULT; uw(p, 4); *(u32 *)U(p) = v; return 0; }
static u32 get32(u32 p) { return BAD(p, 4) ? 0 : *(u32 *)U(p); }
static int out(u32 p, const void *d, u32 n) { if (BAD(p, n)) return -EFAULT; uw(p, n); memcpy(U(p), d, n); return 0; }
static const char *ustr(u32 p) { if (BAD(p, 1)) return NULL; return U(p); }

/* ---- code pages ---- */
static struct codepage *cphash[4096];
static struct vma *vma_find(struct as *as, u32 a) { for (struct vma *v = as->vmas; v; v = v->next) if (a < v->end) return a >= v->start ? v : NULL; return NULL; }
struct codepage *code_fault(struct as *as, u32 pc) {
    struct vma *v = vma_find(as, pc);
    if (!v || !(v->prot & 4)) return NULL;
    u32 vp = pc >> 12; struct codepage *cp; u32 h = 0, off = 0;
    if (v->ino) {
        off = v->off + (vp << 12) - v->start; h = ((v->ino->ino * 31 + off / PAGE) * 31 + vp) & 4095;
        for (cp = cphash[h]; cp; cp = cp->next) if (cp->ino == v->ino && cp->off == off && cp->vpage == vp && cp->gen == v->ino->gen) goto have;
    }
    cp = xalloc(sizeof *cp); if (!cp) return NULL;
    cp->vpage = vp;
    if (v->ino) { cp->ino = v->ino; v->ino->ref++; cp->off = off; cp->gen = v->ino->gen; cp->next = cphash[h]; cphash[h] = cp; }
have:
    cp->ref++; as->pages[vp] = cp; return cp;
}
static void code_drop(struct as *as, u32 a, u32 b) {
    for (u32 p = a >> 12; p < (b + PAGE - 1) >> 12; p++) { struct codepage *cp = as->pages[p]; if (cp) { as->pages[p] = NULL; if (!--cp->ref && !cp->ino) xfree(cp); } }
}

/* ---- address spaces ---- */
static struct as *as_new(u32 size) {
    struct as *a = xalloc(sizeof *a);
    a->base = region_alloc(size);
    if (!a->base) { xfree(a); return NULL; }
    a->size = size; a->pages = xalloc(size / PAGE * 4); a->ref = 1; a->mmap_top = size - (4u << 20) - PAGE; return a;
}
static struct as *fb_owner; static u8 *fbmem; static u32 fb_y, fb_blank, fb_drawn;
struct fbmap { struct as *as; u32 at; } fbmaps[32];
static void shared_sync(struct inode *i) { /* bring a file up to date with the mapping that writes it */
    if (!i->shared) return;
    struct vma *v = i->shared; u32 n = v->end - v->start;
    if (v->off < i->size) { if (n > i->size - v->off) n = i->size - v->off; memcpy(i->data + v->off, (void *)(i->shared_as->base + v->start), n); }
}
static void vma_gone(struct as *as, struct vma *v) {
    if (v->ino) {
        if (v->ino->shared == v) { shared_sync(v->ino); v->ino->shared = NULL; v->ino->shared_as = NULL; }
        v->ino->ref--; inode_put(v->ino);
    }
    xfree(v);
}
static void as_unmap(struct as *as, u32 a, u32 b) {
    struct vma **p = &as->vmas;
    while (*p) {
        struct vma *v = *p;
        if (v->end <= a) { p = &v->next; continue; }
        if (v->start >= b) break;
        if (v->ino && v->ino->kind == D_FB) for (int k = 0; k < 32; k++) if (fbmaps[k].as == as && fbmaps[k].at >= a && fbmaps[k].at < b) {
            if (fb_owner == as) { memcpy(fbmem, (void *)(as->base + fbmaps[k].at), 960000); fb_owner = NULL; }
            fbmaps[k].as = NULL;
        }
        if (v->ino && v->ino->shared == v) shared_sync(v->ino);
        u32 s = v->start > a ? v->start : a, e = v->end < b ? v->end : b;
        memset((void *)(as->base + s), 0, e - s); if (v->prot & 4 || as->pages[s >> 12]) code_drop(as, s, e);
        if (v->start < a && v->end > b) {
            struct vma *w = xalloc(sizeof *w); *w = *v; w->start = b; w->off = v->off + b - v->start; if (w->ino) w->ino->ref++;
            v->end = a; w->next = v->next; v->next = w; return;
        }
        if (v->start < a) { v->end = a; p = &v->next; }
        else if (v->end > b) { v->off += b - v->start; v->start = b; p = &v->next; }
        else { *p = v->next; vma_gone(as, v); }
    }
}
static struct vma *vma_add(struct as *as, u32 a, u32 b, u32 prot, struct inode *ino, u32 off, u32 shared) {
    struct vma **p = &as->vmas, *prev = NULL;
    while (*p && (*p)->start < a) { prev = *p; p = &(*p)->next; }
    if (!ino && prev && !prev->ino && prev->end == a && prev->prot == prot) { prev->end = b; return prev; }
    struct vma *v = xalloc(sizeof *v); v->start = a; v->end = b; v->prot = prot; v->ino = ino; v->off = off; v->shared = shared;
    if (ino) ino->ref++;
    v->next = *p; *p = v; return v;
}
static u32 as_gap(struct as *as, u32 n) { /* the highest free place */
    u32 best = 0, at = as->brk;
    for (struct vma *v = as->vmas; ; v = v->next) {
        u32 lim = v ? v->start : as->mmap_top; if (lim > as->mmap_top) lim = as->mmap_top;
        if (lim > at && lim - at >= n) best = lim - n;
        if (!v || v->end >= as->mmap_top) break;
        if (v->end > at) at = v->end;
    }
    return best && best >= as->brk + (1 << 20) ? best : 0;
}
static void as_put(struct as *as) {
    if (--as->ref) return;
    jit_flush(); /* what is still queued refers to this memory */
    as_unmap(as, 0, as->size); region_free(as->base, as->size); xfree(as->pages); xfree(as);
}
static int file_into(struct as *as, u32 a, u32 n, struct inode *i, u32 off) {
    int r = file_load(i); if (r) return r;
    shared_sync(i);
    if (off < i->size) memcpy((void *)(as->base + a), i->data + off, i->size - off < n ? i->size - off : n);
    return 0;
}
static s32 do_mmap(struct as *as, u32 a, u32 n, u32 prot, u32 fl, struct file *f, u32 off) {
    n = PGUP(n); if (!n) return -EINVAL;
    if (fl & 0x100010) {
        if (a & (PAGE - 1) || a >= as->size || n > as->size - a) return -ENOMEM;
        if (fl & 0x100000) { for (struct vma *v = as->vmas; v; v = v->next) if (v->start < a + n && v->end > a) return -EEXIST; }
        as_unmap(as, a, a + n);
    } else {
        int free_ = a && !(a & (PAGE - 1)) && a >= as->brk + (1 << 20) && a < as->mmap_top && n < as->mmap_top - a;
        for (struct vma *v = as->vmas; v && free_; v = v->next) if (v->start < a + n && v->end > a) free_ = 0;
        if (!free_) a = as_gap(as, n);
        if (!a) { klog("mmap: no room for %u kB", n / 1024); return -ENOMEM; }
    }
    if (!f) { vma_add(as, a, a + n, prot & 7, NULL, 0, 0); return a; }
    if (f->kind == F_DEV && f->ino->kind == D_FB) {
        for (int k = 0; k < 32; k++) if (fb_owner && fbmaps[k].as == fb_owner) memcpy(fbmem, (void *)(fb_owner->base + fbmaps[k].at), 960000);
        vma_add(as, a, a + n, prot & 7, f->ino, off, 1);
        memcpy((void *)(as->base + a), fbmem + off, n < 960000 - off ? n : 960000 - off);
        for (int k = 0; k < 32; k++) if (!fbmaps[k].as) { fbmaps[k].as = as; fbmaps[k].at = a - off; break; }
        fb_owner = as; return a;
    }
    if (f->kind == F_DEV && f->ino->kind == D_ZERO) { vma_add(as, a, a + n, prot & 7, NULL, 0, 0); return a; }
    if (f->kind != F_REG) return -ENODEV;
    int r = file_into(as, a, n, f->ino, off); if (r) return r;
    struct vma *v = vma_add(as, a, a + n, prot & 7, f->ino, off, fl & 1);
    if (fl & 1 && prot & 2 && !f->ino->shared) { f->ino->shared = v; f->ino->shared_as = as; }
    return a;
}
static u32 do_brk(struct as *as, u32 a) {
    if (a < as->brk0) return as->brk;
    u32 o = PGUP(as->brk), n = PGUP(a);
    if (n > o) {
        if (n >= as->mmap_top) return as->brk;
        for (struct vma *v = as->vmas; v; v = v->next) if (v->start < n + PAGE && v->end > o) return as->brk;
        vma_add(as, o, n, 3, NULL, 0, 0);
    } else if (n < o) as_unmap(as, n, o);
    if (a < as->brk) { u32 e = PGUP(a) < as->brk ? PGUP(a) : as->brk; memset((void *)(as->base + a), 0, e - a); }
    as->brk = a; return a;
}
static void do_protect(struct as *as, u32 a, u32 b, u32 prot) {
    for (struct vma *v = as->vmas; v; v = v->next) {
        if (v->end <= a || v->start >= b || v->prot == prot) continue;
        if (v->start < a) { struct vma *w = xalloc(sizeof *w); *w = *v; w->start = a; w->off += a - v->start; if (w->ino) w->ino->ref++; v->end = a; v->next = w; continue; }
        if (v->end > b) { struct vma *w = xalloc(sizeof *w); *w = *v; w->start = b; w->off += b - v->start; if (w->ino) w->ino->ref++; v->end = b; v->next = w; }
        if (v->prot & 4 && !(prot & 4)) code_drop(as, v->start, v->end);
        v->prot = prot;
    }
}

/* ---- a forked child borrows its parent's memory until it execs, ends, or stays too long ---- */
static void rollback(struct thread *t) {
    struct cpu *c = &t->c;
    while (c->nundo) { c->nundo--; *(u32 *)(c->base + c->undo[c->nundo].addr) = c->undo[c->nundo].val; }
}
static void give_back(struct thread *t) {
    if (!t->c.undo) return;
    rollback(t); xfree(t->c.undo); t->c.undo = NULL; t->p->borrow = 0;
    for (struct proc *p = procs; p; p = p->next) if (p->as == t->c.as && p != t->p) p->frozen = 0;
}
static int materialize(struct thread *t) { /* a copy of its own after all */
    struct cpu *c = &t->c; struct as *o = c->as;
    if (!c->undo) return 0;
    struct as *n = as_new(o->size); if (!n) { klog("fork: out of memory"); give_back(t); proc_exit(t->p, SIGKILL); return -ENOMEM; }
    n->brk0 = o->brk0; n->brk = o->brk; n->mmap_top = o->mmap_top;
    for (struct vma *v = o->vmas; v; v = v->next) {
        struct inode *i = v->ino; if (i && i->kind == D_FB) continue;
        memcpy((void *)(n->base + v->start), (void *)(o->base + v->start), v->end - v->start);
        struct vma *w = xalloc(sizeof *w); *w = *v; w->next = NULL; w->shared = 0; if (i) i->ref++;
        struct vma **q = &n->vmas; while (*q) q = &(*q)->next; *q = w;
    }
    give_back(t); as_put(o); t->p->as = n; c->as = n; c->base = n->base; return 0;
}

/* ---- files ---- */
static struct file *file_new(enum fkind k, u32 flags) { struct file *f = xalloc(sizeof *f); f->kind = k; f->ref = 1; f->flags = flags; return f; }
static struct file *fget(s32 fd) { return fd >= 0 && fd < NFD ? cur->p->files->f[fd] : NULL; }
static s32 fd_install(struct file *f, u32 from, int cloexec) {
    struct files *t = cur->p->files;
    for (u32 k = from; k < NFD; k++) if (!t->f[k]) { t->f[k] = f; if (cloexec) t->cloexec[k / 32] |= 1u << k % 32; else t->cloexec[k / 32] &= ~(1u << k % 32); return k; }
    file_close(f); return -EMFILE;
}
static struct pipe *pipe_new(void) { struct pipe *p = xalloc(sizeof *p); p->cap = 65536; p->buf = xalloc(p->cap); return p; }
static void msg_free(struct msg *m) { for (u32 k = 0; k < m->nfd; k++) if (m->fds[k]) file_close(m->fds[k]); xfree(m->data); xfree(m); }
static void sock_free(struct sock *s) {
    for (struct msg *m = s->q; m;) { struct msg *n = m->next; msg_free(m); m = n; }
    s->q = s->qe = NULL;
    for (struct sock **p = &socks; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
    if (s->bound) { s->bound->sock = NULL; s->bound->ref--; inode_put(s->bound); }
    for (struct sock *o = socks; o; o = o->next) if (o->peer == s) { o->peer = NULL; if (o->type == 2 || o->type == 5) o->conn = 2; else o->conn = 0; }
    for (u32 k = 0; k < s->npend; k++) { struct sock *c = s->pending[k]; sock_free(c); }
    xfree(s);
}
static void file_close(struct file *f) {
    if (--f->ref) return;
    if (f->kind == F_PIPE) {
        struct pipe *p = f->pipe; u32 a = f->flags & O_ACC;
        if (a != 1) p->readers--;
        if (a != 0) p->writers--;
        if (!--p->ref) { if (f->ino) f->ino->pipe = NULL; xfree(p->buf); xfree(p); }
        io_event();
    }
    if (f->kind == F_SOCK) { sock_free(f->sock); io_event(); }
    if (f->kind == F_NET) { struct net *n = f->net; for (struct net **p = &nets_open; *p; p = &(*p)->next) if (*p == n) { *p = n->next; break; } if (n->asked && !n->done) js_net(n->id, NULL, 0); xfree(n->b); xfree(n); }
    if (f->kind == F_EPOLL) while (f->items) { struct epitem *e = f->items; f->items = e->next; xfree(e); }
    for (struct thread *t = threads; t; t = t->next) for (u32 k = 0; t->tid == t->p->pid && !t->p->zombie && t->p->files && k < NFD; k++) {
        struct file *g = t->p->files->f[k]; if (!g || g->kind != F_EPOLL) continue;
        for (struct epitem **e = &g->items; *e;) if ((*e)->f == f) { struct epitem *d = *e; *e = d->next; xfree(d); } else e = &(*e)->next;
    }
    if (f->ev || f->kind == F_TIMERFD) for (struct file **p = &special; *p; p = &(*p)->link) if (*p == f) { *p = f->link; break; }
    xfree(f->ev); xfree(f->dir);
    if (f->ino) { f->ino->ref--; inode_put(f->ino); }
    xfree(f);
}
static s32 fd_close(struct proc *p, u32 fd) { struct file *f = fd < NFD ? p->files->f[fd] : NULL; if (!f) return -EBADF; p->files->f[fd] = NULL; file_close(f); return 0; }
static void files_put(struct files *t) { if (--t->ref) return; for (u32 k = 0; k < NFD; k++) if (t->f[k]) file_close(t->f[k]); xfree(t); }

static u32 pipe_read(struct pipe *p, u8 *d, u32 n) {
    if (n > p->n) n = p->n;
    u32 a = p->cap - p->r < n ? p->cap - p->r : n; memcpy(d, p->buf + p->r, a); memcpy(d + a, p->buf, n - a);
    p->r = (p->r + n) % p->cap; p->n -= n; return n;
}
static u32 pipe_write(struct pipe *p, const u8 *d, u32 n) {
    if (n > p->cap - p->n) n = p->cap - p->n;
    u32 w = (p->r + p->n) % p->cap, a = p->cap - w < n ? p->cap - w : n; memcpy(p->buf + w, d, a); memcpy(p->buf, d + a, n - a);
    p->n += n; return n;
}
static s32 wait_io(double deadline) { cur->st = W_IO; cur->deadline = deadline; cur->retry = 1; return BLOCK; }
static double until(double ms) { return cur->retry ? cur->deadline : ms < 0 ? 0 : now + ms; } /* 0: no limit */
static int expired(void) { return cur->retry && cur->deadline && now >= cur->deadline; }

/* sound: the firmware's ALSA is pointed at /dev/q2audio, 44.1 kHz stereo, taken at the speed it is heard */
static double audio_end; static u32 audio_on;
static char logline[512]; static u32 logn;
static void log_out(const u8 *p, u32 n) { while (n--) { if (*p == '\n' || logn == sizeof logline) { js_log(logline, logn); logn = 0; } if (*p != '\n') logline[logn++] = *p; p++; } }

static s32 sock_recv(struct sock *s, u8 *d, u32 n, u32 fl, struct msg **meta);
static s32 sock_send(struct sock *s, const u8 *d, u32 n, u32 fl, const u8 *addr, u32 alen, struct file **fds, u32 nfd);
static s32 f_read(struct file *f, u8 *d, u32 n, u64 *pos) {
    switch (f->kind) {
    case F_REG: {
        struct inode *i = f->ino; int r = file_load(i); if (r) return r;
        shared_sync(i);
        if (*pos >= i->size) return 0;
        if (n > i->size - *pos) n = i->size - *pos;
        memcpy(d, i->data + *pos, n); *pos += n; return n;
    }
    case F_DIR: return -EISDIR;
    case F_PIPE:
        if (!n) return 0;
        if (f->pipe->n) { n = pipe_read(f->pipe, d, n); io_event(); return n; }
        if (!f->pipe->writers) return 0;
        return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
    case F_SOCK: return sock_recv(f->sock, d, n, f->flags & O_NONBLOCK ? 0x40 : 0, NULL);
    case F_EVENTFD: {
        if (n < 8) return -EINVAL;
        if (!f->count) return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
        u64 v = f->sem ? 1 : f->count; f->count -= v; memcpy(d, &v, 8); io_event(); return 8;
    }
    case F_NET: {
        struct net *q = f->net; u32 have = q->n - q->r;
        if (!have) return q->done == 2 ? -EIO : q->done || !q->asked ? 0 : f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
        if (n > have) n = have;
        memcpy(d, q->b + q->r, n); q->r += n; if (q->r == q->n) q->r = q->n = 0;
        return n;
    }
    case F_TIMERFD: {
        if (!f->count) return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
        memcpy(d, &f->count, 8); f->count = 0; return 8;
    }
    case F_DEV:
        switch (f->ino->kind) {
        case D_ZERO: memset(d, 0, n); return n;
        case D_RANDOM: js_random(d, n); return n;
        case D_FB: if (*pos >= 960000) return 0; if (n > 960000 - *pos) n = 960000 - *pos;
            { const u8 *s = fbmem; for (int k = 0; k < 32; k++) if (fb_owner && fbmaps[k].as == fb_owner) s = (u8 *)(fb_owner->base + fbmaps[k].at); memcpy(d, s + *pos, n); } *pos += n; return n;
        case D_EVENT: {
            struct evq *q = f->ev; u32 got = 0;
            while (q->r != q->w && n - got >= 16) { memcpy(d + got, q->b[q->r++ & 511], 16); got += 16; }
            if (got) return got;
            return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
        }
        default: return 0;
        }
    default: return -EINVAL;
    }
}
static s32 f_write(struct file *f, const u8 *d, u32 n, u64 *pos) {
    switch (f->kind) {
    case F_REG: {
        struct inode *i = f->ino; if (!n) return 0;
        if (f->flags & O_APPEND) *pos = i->size;
        if (*pos + n > (256u << 20)) return -EFBIG;
        int r = file_load(i); if (r) return r;
        if (*pos + n > i->size) { r = file_size(i, *pos + n); if (r) return r; }
        if (i->shared) { struct vma *v = i->shared; for (u32 k = 0; k < n; k++) { u32 o = *pos + k; if (o >= v->off && o - v->off < v->end - v->start) ((u8 *)(i->shared_as->base + v->start))[o - v->off] = d[k]; } }
        memcpy(i->data + *pos, d, n); *pos += n; i->gen++; i->mtime = now_s(); changes[i->dev & 7]++; return n;
    }
    case F_PIPE:
        if (!f->pipe->readers) { sig_thread(cur, SIGPIPE); return -EPIPE; }
        if (!n) return 0;
        if (f->pipe->cap - f->pipe->n < (n < 4096 ? n : 1)) return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(0);
        n = pipe_write(f->pipe, d, n); io_event(); return n;
    case F_SOCK: return sock_send(f->sock, d, n, f->flags & O_NONBLOCK ? 0x40 : 0, NULL, 0, NULL, 0);
    case F_NET: if (n == 5 && !mcmp(d, "join\n", 5)) { wifi_join(); return n; } /* wpa_supplicant has started (core.js) */
        if (f->net->asked) return -EBUSY; f->net->asked = 1; js_net(f->net->id, d, n); return n;
    case F_EVENTFD: { u64 v; if (n < 8) return -EINVAL; memcpy(&v, d, 8); f->count += v; io_event(); return 8; }
    case F_DEV:
        switch (f->ino->kind) {
        case D_FB: if (*pos >= 960000) return -ENOSPC; if (n > 960000 - *pos) n = 960000 - *pos; memcpy(fbmem + *pos, d, n);
            for (int k = 0; k < 32; k++) if (fb_owner && fbmaps[k].as == fb_owner) memcpy((u8 *)(fb_owner->base + fbmaps[k].at) + *pos, d, n);
            *pos += n; return n;
        case D_AUDIO: {
            if (audio_end < now) audio_end = now;
            if (audio_end - now > 180) return f->flags & O_NONBLOCK ? -EAGAIN : wait_io(audio_end - 120);
            /* the whole of it: ALSA's file plugin drops what a last, partly taken write leaves */
            if (audio_on) js_audio(d, n & ~3u);
            audio_end += (n & ~3u) / 176.4; return n;
        }
        case D_LOG: case D_TTY: log_out(d, n); return n;
        default: return n;
        }
    default: return -EINVAL;
    }
}
static u32 f_poll(struct file *f) {
    u32 m = 0;
    switch (f->kind) {
    case F_PIPE: {
        u32 a = f->flags & O_ACC;
        if (a != 1) { if (f->pipe->n) m |= POLLIN; if (!f->pipe->writers) m |= POLLHUP; }
        if (a != 0) { if (f->pipe->cap - f->pipe->n >= 4096) m |= POLLOUT; if (!f->pipe->readers) m |= POLLERR; }
        return m;
    }
    case F_SOCK: {
        struct sock *s = f->sock;
        if (s->listening) return s->npend ? POLLIN : 0;
        if (s->q || s->rshut) m |= POLLIN;
        if (s->type != 1) {
            if (s->conn == 2) m |= POLLIN | POLLHUP | POLLRDHUP;
            if (s->conn == 0) return m | POLLOUT | POLLHUP;
            if (s->conn == 1 && s->peer && s->peer->queued < 262144) m |= POLLOUT;
        } else if (!s->peer || s->peer->queued < 262144) m |= POLLOUT;
        return m;
    }
    case F_EVENTFD: return (f->count ? POLLIN : 0) | POLLOUT;
    case F_TIMERFD: return f->count ? POLLIN : 0;
    case F_DEV: if (f->ino->kind == D_EVENT) return f->ev->r != f->ev->w ? POLLIN : 0;
        if (f->ino->kind == D_AUDIO) return audio_end - now > 180 ? 0 : POLLOUT;
        return POLLIN | POLLOUT;
    case F_EPOLL: for (struct epitem *e = f->items; e; e = e->next) if (f_poll(e->f) & (e->events | POLLERR | POLLHUP)) return POLLIN; return 0;
    case F_NET: return (f->net->n > f->net->r ? POLLIN : f->net->done == 2 ? POLLERR : f->net->done ? POLLIN : 0) | POLLOUT;
    case F_DUMMY: return 0;
    default: return POLLIN | POLLOUT;
    }
}
#include "sock.inc"
#include "proc.inc"
#include "calls.inc"
