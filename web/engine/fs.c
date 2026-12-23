#include "os.h"
struct inode *root_ino; u32 changes[8];
static u32 next_ino = 100000;
u32 now_s(void) { return (u32)(js_wall() / 1000); }
struct inode *inode_new(u32 mode) {
    struct inode *i = xalloc(sizeof *i);
    i->ino = next_ino++; i->mode = mode; i->nlink = 1; i->mtime = now_s(); i->dev = 1; i->frag = ~0u;
    return i;
}
void inode_put(struct inode *i) { /* gone once nothing names it or uses it */
    if (i->nlink || i->ref || i->kids) return;
    if (i->pipe || i->sock) return;
    xfree(i->data); xfree(i->target); xfree(i->sqsizes); xfree(i->hash); xfree(i);
}
static u32 hash(const char *s, u32 n) { u32 h = 5381; while (n--) h = h * 33 ^ (u8)*s++; return h & 63; }
struct inode *dir_find(struct inode *d, const char *name, u32 n) {
    if (!d->hash) return NULL;
    for (struct dent *e = d->hash[hash(name, n)]; e; e = e->hnext) if (!sncmp(e->name, name, n) && !e->name[n]) return e->ino;
    return NULL;
}
struct dent *dir_add(struct inode *d, const char *name, struct inode *i) {
    u32 n = slen(name), h = hash(name, n);
    struct dent *e = xalloc(sizeof *e + n + 1);
    memcpy(e->name, name, n + 1); e->ino = i;
    if (!d->hash) d->hash = xalloc(64 * 4);
    e->hnext = d->hash[h]; d->hash[h] = e;
    e->next = NULL; struct dent **p = &d->kids; while (*p && d->nkids < 3000) p = &(*p)->next; /* keep the order while it is cheap */
    e->next = *p; *p = e; d->nkids++; d->mtime = now_s();
    if ((i->mode & S_FMT) == S_DIR) { i->parent = d; d->nlink++; }
    else if (!i->parent) i->parent = d;
    if (i->dev == 1) i->dev = d->dev;
    changes[d->dev & 7]++; return e;
}
int dir_del(struct inode *d, const char *name, struct inode **out) {
    struct dent **h = d->hash ? &d->hash[hash(name, slen(name))] : NULL;
    while (h && *h && scmp((*h)->name, name)) h = &(*h)->hnext;
    if (!h || !*h) return -ENOENT;
    struct dent *e = *h; *h = e->hnext;
    struct dent **p = &d->kids; while (*p != e) p = &(*p)->next;
    *p = e->next; d->nkids--; d->mtime = now_s();
    if ((e->ino->mode & S_FMT) == S_DIR) d->nlink--;
    changes[d->dev & 7]++; *out = e->ino; xfree(e); return 0;
}

/* ---- LZO1X ---- */
static int lzo(const u8 *ip, u32 n, u8 *out, u32 cap) {
    const u8 *end = ip + n, *m; u8 *op = out, *oe = out + cap; u32 t, state = 0, next;
    if (*ip > 17) {
        t = *ip++ - 17;
        if (t < 4) { next = t; goto match_next; }
        while (t--) *op++ = *ip++;
        state = 4;
    }
    while (ip < end) {
        t = *ip++;
        if (t < 16) {
            if (state == 0) {
                if (t == 0) { while (!*ip) t += 255, ip++; t += 15 + *ip++; }
                t += 3; if (op + t > oe) return -1;
                while (t--) *op++ = *ip++;
                state = 4; continue;
            }
            next = t & 3;
            if (state != 4) { m = op - 1 - (t >> 2) - (*ip++ << 2); if (m < out || op + 2 > oe) return -1; op[0] = m[0]; op[1] = m[1]; op += 2; goto match_next; }
            m = op - (1 + 0x800) - (t >> 2) - (*ip++ << 2); t = 3;
        } else if (t >= 64) { next = t & 3; m = op - 1 - (t >> 2 & 7) - (*ip++ << 3); t = (t >> 5) + 1; }
        else if (t >= 32) {
            t = (t & 31) + 2; if (t == 2) { while (!*ip) t += 255, ip++; t += 31 + *ip++; }
            next = ip[0] | ip[1] << 8; ip += 2; m = op - 1 - (next >> 2); next &= 3;
        } else {
            m = op - ((t & 8) << 11); t = (t & 7) + 2; if (t == 2) { while (!*ip) t += 255, ip++; t += 7 + *ip++; }
            next = ip[0] | ip[1] << 8; ip += 2; m -= next >> 2; next &= 3;
            if (m == op) return op - out;
            m -= 0x4000;
        }
        if (m < out || op + t > oe) return -1;
        while (t--) *op++ = *m++;
    match_next:
        state = next; while (next--) *op++ = *ip++;
    }
    return op - out;
}

/* ---- SquashFS 4.0 ---- */
static const u8 *img; static u32 imgn, blksz, nfrag;
static u32 *fragtab; /* start, size pairs */
static u8 *fragbuf; static u32 fragcur = ~0u;
/* a run of metadata blocks as one buffer; *index: where each block's contents begin in it */
struct meta { u8 *p; u32 n, start, *from, *to, blocks; };
static int meta_read(struct meta *m, u32 start, u32 end) {
    u32 cap = 0, at = start, k = 0;
    while (at < end) { cap += 8192; at += 2 + (rd16(img + at) & 0x7fff); k++; }
    m->p = xalloc(cap + 8); m->from = xalloc(k * 4 + 4); m->to = xalloc(k * 4 + 4); m->blocks = k; m->start = start;
    at = start; k = 0;
    while (at < end) {
        u32 h = rd16(img + at), n = h & 0x7fff;
        m->from[k] = at - start; m->to[k++] = m->n;
        if (h & 0x8000) { memcpy(m->p + m->n, img + at + 2, n); m->n += n; }
        else { int r = lzo(img + at + 2, n, m->p + m->n, 8192); if (r < 0) return -EIO; m->n += r; }
        at += 2 + n;
    }
    return 0;
}
static u8 *meta_at(struct meta *m, u32 block, u32 off) {
    u32 lo = 0, hi = m->blocks;
    while (lo + 1 < hi) { u32 k = (lo + hi) / 2; if (m->from[k] <= block) lo = k; else hi = k; }
    return m->p + m->to[lo] + off;
}
static struct inode *load_inode(struct meta *im, struct meta *dm, const u32 *ids, u32 block, u32 off, int depth) {
    u8 *p = meta_at(im, block, off);
    u32 type = rd16(p), perm = rd16(p + 2), kind = type > 7 ? type - 7 : type;
    static const u32 fmts[] = { 0, S_DIR, S_REG, S_LNK, S_BLK, S_CHR, S_FIFO, S_SOCK };
    struct inode *i = inode_new(fmts[kind] | perm);
    i->mtime = rd32(p + 8); i->uid = ids[rd16(p + 4)]; i->gid = ids[rd16(p + 6)];
    if (kind == 2) {
        u8 *b; u32 n;
        if (type == 2) { i->sqstart = rd32(p + 16); i->frag = rd32(p + 20); i->fragoff = rd32(p + 24); i->size = rd32(p + 28); b = p + 32; }
        else { i->sqstart = rd32(p + 16); i->size = rd32(p + 24); i->frag = rd32(p + 44); i->fragoff = rd32(p + 48); b = p + 56; }
        n = i->frag == ~0u ? (i->size + blksz - 1) / blksz : i->size / blksz;
        i->sqblocks = n; i->lazy = i->size > 0;
        if (n) { i->sqsizes = xalloc(n * 4); memcpy(i->sqsizes, b, n * 4); }
    } else if (kind == 3) {
        u32 n = rd32(p + 20); i->target = xalloc(n + 1); memcpy(i->target, p + 24, n); i->size = n;
    } else if (kind == 1 && depth < 64) {
        u32 dblk, n, doff;
        if (type == 1) { dblk = rd32(p + 16); n = rd16(p + 24); doff = rd16(p + 26); }
        else { n = rd32(p + 20); dblk = rd32(p + 24); doff = rd16(p + 34); }
        i->nlink = 2;
        if (n > 3) {
            u8 *d = meta_at(dm, dblk, doff), *e = d + n - 3;
            while (d < e) {
                u32 count = rd32(d) + 1, start = rd32(d + 4); d += 12;
                while (count--) {
                    u32 o2 = rd16(d), len = rd16(d + 6) + 1; char name[260];
                    memcpy(name, d + 8, len); name[len] = 0; d += 8 + len;
                    dir_add(i, name, load_inode(im, dm, ids, start, o2, depth + 1));
                }
            }
        }
        i->mtime = rd32(p + 8);
    }
    return i;
}
int squash_mount(const u8 *data, u32 n) {
    img = data; imgn = n;
    if (n < 96 || rd32(img) != 0x73717368 || rd16(img + 28) != 4) return -EINVAL;
    if (rd16(img + 20) != 3) return -EOPNOTSUPP; /* LZO is what the Q2's firmware uses */
    blksz = rd32(img + 12); nfrag = rd32(img + 16);
    u32 root = rd32(img + 32), rooth = rd32(img + 36);
    u32 idt = rd32(img + 48), itab = rd32(img + 64), dtab = rd32(img + 72), ftab = rd32(img + 80);
    u32 nid = rd16(img + 26);
    struct meta im = {0}, dm = {0}, fm_ = {0}, idm = {0};
    if (meta_read(&im, itab, dtab)) return -EIO;
    u32 dend = nfrag ? rd32(img + ftab) : rd32(img + idt);
    if (meta_read(&dm, dtab, dend)) return -EIO;
    if (nfrag) {
        u32 first = rd32(img + ftab); if (meta_read(&fm_, first, ftab)) return -EIO;
        fragtab = xalloc(nfrag * 8);
        for (u32 k = 0; k < nfrag; k++) { fragtab[k * 2] = rd32(fm_.p + k * 16); fragtab[k * 2 + 1] = rd32(fm_.p + k * 16 + 8); }
    }
    u32 idfirst = rd32(img + idt); if (meta_read(&idm, idfirst, idfirst + 2 + (rd16(img + idfirst) & 0x7fff))) return -EIO;
    u32 *ids = xalloc(nid * 4 + 4); memcpy(ids, idm.p, nid * 4);
    root_ino = load_inode(&im, &dm, ids, root >> 16 | rooth << 16, root & 0xffff, 0);
    root_ino->parent = root_ino;
    xfree(im.p); xfree(dm.p); xfree(fm_.p); xfree(idm.p); xfree(ids);
    return 0;
}
int file_load(struct inode *i) {
    if (!i->lazy) return 0;
    u8 *d = xalloc(i->size + 16); if (!d) return -ENOMEM;
    u32 at = i->sqstart, done = 0;
    for (u32 k = 0; k < i->sqblocks; k++) {
        u32 s = i->sqsizes[k], n = s & 0xffffff, want = i->size - done < blksz ? i->size - done : blksz;
        if (n) {
            if (at + n > imgn) goto bad;
            if (s & 1 << 24) memcpy(d + done, img + at, n);
            else if (lzo(img + at, n, d + done, want) < 0) goto bad;
        }
        at += n; done += want;
    }
    if (i->frag != ~0u && done < i->size) {
        if (fragcur != i->frag) {
            if (!fragbuf) fragbuf = xalloc(blksz);
            u32 s = fragtab[i->frag * 2 + 1], n = s & 0xffffff; const u8 *p = img + fragtab[i->frag * 2];
            if (s & 1 << 24) memcpy(fragbuf, p, n); else if (lzo(p, n, fragbuf, blksz) < 0) goto bad;
            fragcur = i->frag;
        }
        memcpy(d + done, fragbuf + i->fragoff, i->size - done);
    }
    i->data = d; i->cap = i->size; i->lazy = 0; xfree(i->sqsizes); i->sqsizes = NULL;
    return 0;
bad:
    xfree(d); klog("damaged file in the firmware image"); return -EIO;
}
int file_size(struct inode *i, u32 n) {
    changes[i->dev & 7]++;
    if (n == 0) { if (i->lazy) { i->lazy = 0; } else if (i->data) memset(i->data, 0, i->size); i->size = 0; i->gen++; return 0; }
    int r = file_load(i); if (r) return r;
    if (n > i->cap) {
        if (n > 1u << 30) return -EFBIG;
        u32 c = i->cap * 2 > n ? i->cap * 2 : n; if (c > n + (16 << 20)) c = n + (16 << 20);
        u8 *d = xrealloc(i->data, c + 16); if (!d) return -ENOSPC;
        i->data = d; i->cap = c;
    }
    if (n < i->size) memset(i->data + n, 0, i->size - n);
    i->size = n; i->gen++; return 0;
}

/* ---- names ---- */
int walk(struct inode *cwd, const char *path, int follow, struct inode **out, struct inode **parent, char *last) {
    char *buf = xalloc(8192); u32 links = 0; int r = 0;
    struct inode *d = cwd, *par = cwd; const char *p = buf;
    if (slen(path) > 4000) { r = -ENAMETOOLONG; goto done; }
    if (!*path) { r = -ENOENT; goto done; }
    memcpy(buf, path, slen(path) + 1);
    if (*p == '/') d = par = root_ino;
    if (last) *last = 0;
    if (out) *out = NULL;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) { if (out) *out = d; if (parent) *parent = par; goto done; }
        const char *e = p; while (*e && *e != '/') e++;
        u32 n = e - p; if (n > 255) { r = -ENAMETOOLONG; goto done; }
        const char *rest = e; while (*rest == '/') rest++;
        if ((d->mode & S_FMT) != S_DIR) { r = -ENOTDIR; goto done; }
        if (n == 1 && *p == '.') { p = e; continue; }
        if (n == 2 && p[0] == '.' && p[1] == '.') { d = d->parent ? d->parent : root_ino; par = d; p = e; continue; }
        char name[256]; memcpy(name, p, n); name[n] = 0;
        struct inode *i = d->proc ? proc_lookup(d, name) : dir_find(d, name, n);
        par = d;
        if (!*rest) { if (parent) *parent = d; if (last) memcpy(last, name, n + 1); }
        if (!i) { r = -ENOENT; goto done; }
        if ((i->mode & S_FMT) == S_LNK && (*rest || *e || follow)) {
            if (++links > 40) { r = -ELOOP; goto done; }
            u32 tl = slen(i->target), rl = slen(e);
            if (tl + rl > 8000) { r = -ENAMETOOLONG; goto done; }
            char *nb_ = xalloc(8192); memcpy(nb_, i->target, tl); memcpy(nb_ + tl, e, rl + 1);
            xfree(buf); buf = nb_; p = buf;
            if (*p == '/') d = root_ino;
            continue;
        }
        d = i; p = e;
    }
done:
    xfree(buf); return r;
}
int mkdirs(const char *path) {
    struct inode *d = root_ino; const char *p = path;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) return 0;
        const char *e = p; while (*e && *e != '/') e++;
        char name[256]; memcpy(name, p, e - p); name[e - p] = 0;
        struct inode *i = dir_find(d, name, e - p);
        if (i && (i->mode & S_FMT) == S_LNK) { int r = walk(d, i->target, 1, &i, NULL, NULL); if (r) return r; }
        if (!i) { i = inode_new(S_DIR | 0755); i->nlink = 2; dir_add(d, name, i); }
        if ((i->mode & S_FMT) != S_DIR) return -ENOTDIR;
        d = i; p = e;
    }
}
int put_file(const char *path, const void *data, u32 n, u32 mode) {
    struct inode *i, *d; char last[256];
    int r = walk(root_ino, path, 1, &i, &d, last);
    if (r == -ENOENT && !last[0]) return r;
    if (r && r != -ENOENT) return r;
    if (!i) { i = inode_new(S_REG | mode); dir_add(d, last, i); }
    if (n) { file_size(i, 0); r = file_size(i, n); if (r) return r; memcpy(i->data, data, n); } else file_size(i, 0);
    i->mode = (i->mode & S_FMT) | mode;
    return 0;
}
int path_of(struct inode *i, char *o, u32 n) {
    char *t = xalloc(4096); u32 at = 4095; t[at] = 0;
    while (i != root_ino) {
        struct inode *p = i->parent; struct dent *e = p ? p->kids : NULL;
        while (e && e->ino != i) e = e->next;
        if (!e) { at = 4095; const char *s = " (deleted)"; u32 l = slen(s); at -= l; memcpy(t + at, s, l); break; }
        u32 l = slen(e->name); if (l + 1 > at) break;
        at -= l; memcpy(t + at, e->name, l); t[--at] = '/'; i = p;
    }
    if (at == 4095) t[--at] = '/';
    u32 l = 4095 - at; if (l >= n) l = n - 1;
    memcpy(o, t + at, l); o[l] = 0; xfree(t); return l;
}
