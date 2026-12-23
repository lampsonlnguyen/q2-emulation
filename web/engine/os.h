/* Shared by fs.c and kernel.c. */
#ifndef Q2_OS_H
#define Q2_OS_H
#include "core.h"
enum { EPERM = 1, ENOENT, ESRCH, EINTR, EIO, ENXIO, E2BIG, ENOEXEC, EBADF, ECHILD, EAGAIN, ENOMEM, EACCES, EFAULT, EBUSY = 16,
       EEXIST, EXDEV, ENODEV, ENOTDIR, EISDIR, EINVAL, ENFILE, EMFILE, ENOTTY, EFBIG = 27, ENOSPC, ESPIPE, EROFS, EMLINK, EPIPE, EDOM,
       ERANGE, ENAMETOOLONG = 78, ENOSYS = 89, ELOOP, ENOTEMPTY = 93, ENOTSOCK = 95, EDESTADDRREQ, EMSGSIZE, EPROTOTYPE,
       ENOPROTOOPT, EPROTONOSUPPORT = 120, EOPNOTSUPP = 122, EAFNOSUPPORT = 124, EADDRINUSE, EADDRNOTAVAIL, ENETDOWN,
       ENETUNREACH, ECONNRESET = 131, ENOBUFS, EISCONN, ENOTCONN, ETIMEDOUT = 145, ECONNREFUSED, EHOSTUNREACH = 148, EALREADY, EINPROGRESS };
enum { S_FIFO = 0010000, S_CHR = 0020000, S_DIR = 0040000, S_BLK = 0060000, S_REG = 0100000, S_LNK = 0120000, S_SOCK = 0140000, S_FMT = 0170000 };
enum { D_NONE, D_NULL, D_ZERO, D_RANDOM, D_TTY, D_FB, D_EVENT, D_MCU, D_DAC, D_AUDIO, D_LOG, D_NET };
struct inode {
    u32 ino, mode, uid, gid, nlink, mtime, size, cap, gen, dev, ref; /* ref: open files and mappings */
    u8 *data;
    char *target;
    struct dent *kids, **hash; u32 nkids;
    struct inode *parent;
    u32 kind, minor;                       /* a device */
    u32 proc;                              /* /proc: what it shows */
    u32 sqstart, sqblocks, frag, fragoff; u32 *sqsizes; u8 lazy;  /* still in the SquashFS image */
    struct pipe *pipe; struct sock *sock;
    struct vma *shared; struct as *shared_as; /* a live shared mapping holds its newest contents */
};
struct dent { struct dent *next, *hnext; struct inode *ino; char name[]; };
static inline u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static inline u32 rd16(const u8 *p) { return p[0] | p[1] << 8; }
extern struct inode *root_ino;
struct inode *inode_new(u32 mode);
void inode_put(struct inode *i);
struct inode *dir_find(struct inode *d, const char *name, u32 n);
struct dent *dir_add(struct inode *d, const char *name, struct inode *i);
int dir_del(struct inode *d, const char *name, struct inode **out);
int file_load(struct inode *i);
int file_size(struct inode *i, u32 n);      /* grow or cut */
int squash_mount(const u8 *img, u32 n);
/* follow: 1 = also a link at the end. parent/last: where the last name would go */
int walk(struct inode *cwd, const char *path, int follow, struct inode **out, struct inode **parent, char *last);
struct inode *proc_lookup(struct inode *d, const char *name);
int mkdirs(const char *path);
int put_file(const char *path, const void *data, u32 n, u32 mode);
int path_of(struct inode *i, char *o, u32 n);
u32 now_s(void);
extern u32 changes[8];                      /* by dev: counts every change to that tree */
#endif
