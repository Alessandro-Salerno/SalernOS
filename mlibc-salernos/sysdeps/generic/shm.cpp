#include <bits/ensure.h>
#include <errno.h>
#include <fcntl.h>
#include <frg/vector.hpp>
#include <limits.h>
#include <mlibc/all-sysdeps.hpp>
#include <mlibc/allocator.hpp>
#include <mlibc/lock.hpp>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <unistd.h>

#define SHM_DIR         "/tmp/__mlibc_shm"
#define SHM_PATH_LEN    64
#define SHM_ACCESS_MASK 0777

namespace {

struct shm_attachment {
    uintptr_t base;
    size_t    size;
};

using shm_attachments = frg::vector<shm_attachment, MemoryAllocator>;

FutexLock AttachmentsLock;

shm_attachments &get_attachments() {
    static frg::eternal<shm_attachments> singleton(getAllocator());
    return singleton.get();
}

void id_path(char *buf, int shmid) {
    snprintf(buf, SHM_PATH_LEN, SHM_DIR "/%d", shmid);
}

void meta_path(char *buf, int shmid) {
    snprintf(buf, SHM_PATH_LEN, SHM_DIR "/%d.meta", shmid);
}

void key_name(char *buf, key_t key) {
    snprintf(buf, SHM_PATH_LEN, "key-%08x", (unsigned int)key);
}

void key_path(char *buf, key_t key) {
    char name[SHM_PATH_LEN];
    key_name(name, key);
    snprintf(buf, SHM_PATH_LEN, SHM_DIR "/%s", name);
}

int next_id() {
    static unsigned int counter = 0;
    unsigned int        seq = __atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED);
    unsigned int        pid = (unsigned int)mlibc::sys_getpid();
    return (int)((((0x7fff & pid) << 16) | (0xffff & seq)) & INT_MAX);
}

int read_link(char *out, const char *path) {
    ssize_t len;
    int     err = mlibc::sys_readlink(path, out, SHM_PATH_LEN - 1, &len);
    if (0 != err) {
        return err;
    }

    out[len] = '\0';
    return 0;
}

int read_key(int *shmid, const char *path) {
    char target[SHM_PATH_LEN];
    int  err = read_link(target, path);
    if (0 != err) {
        return err;
    }

    char *end;
    long  id = strtol(target, &end, 10);
    if (end == target || '\0' != *end || id < 0 || id > INT_MAX) {
        return EINVAL;
    }

    *shmid = (int)id;
    return 0;
}

void unlink_key_of(const char *path, int shmid) {
    int owner;
    if (0 == read_key(&owner, path) && owner == shmid) {
        mlibc::sys_unlinkat(AT_FDCWD, path, 0);
    }
}

int write_meta(int shmid, int mode, key_t key) {
    char target[SHM_PATH_LEN];
    char path[SHM_PATH_LEN];
    char tmp[SHM_PATH_LEN];
    snprintf(target,
             SHM_PATH_LEN,
             "%o:%08x",
             SHM_ACCESS_MASK & mode,
             (unsigned int)key);
    meta_path(path, shmid);
    snprintf(tmp, SHM_PATH_LEN, "%s.%u", path, mlibc::this_tid());

    mlibc::sys_unlinkat(AT_FDCWD, tmp, 0);
    int err = mlibc::sys_symlink(target, tmp);
    if (0 != err) {
        return err;
    }

    err = mlibc::sys_rename(tmp, path);
    if (0 != err) {
        mlibc::sys_unlinkat(AT_FDCWD, tmp, 0);
    }

    return err;
}

void read_meta(int *mode, key_t *key, int shmid, const struct stat *st) {
    char         path[SHM_PATH_LEN];
    char         target[SHM_PATH_LEN];
    unsigned int meta_mode;
    unsigned int meta_key;
    meta_path(path, shmid);

    *mode = SHM_ACCESS_MASK & st->st_mode;
    *key  = IPC_PRIVATE;

    if (0 == read_link(target, path) &&
        2 == sscanf(target, "%o:%x", &meta_mode, &meta_key)) {
        *mode = SHM_ACCESS_MASK & meta_mode;
        *key  = (key_t)meta_key;
    }
}

int stat_segment(struct stat *out, int shmid) {
    char path[SHM_PATH_LEN];
    id_path(path, shmid);

    int err = mlibc::sys_stat(mlibc::fsfd_target::path, -1, path, 0, out);
    if (ENOENT == err) {
        return EINVAL;
    }

    return err;
}

int ensure_dir() {
    int err = mlibc::sys_mkdir(SHM_DIR, 0777);
    if (0 != err && EEXIST != err) {
        return err;
    }

    return 0;
}

int create_segment(int *shmid, size_t size, int mode, key_t key) {
    char path[SHM_PATH_LEN];

    for (;;) {
        int id = next_id();
        id_path(path, id);

        int fd;
        int err = mlibc::sys_open(path,
                                  O_RDWR | O_CREAT | O_EXCL,
                                  SHM_ACCESS_MASK & mode,
                                  &fd);
        if (EEXIST == err) {
            continue;
        }
        if (0 != err) {
            return err;
        }

        err = mlibc::sys_ftruncate(fd, size);
        mlibc::sys_close(fd);
        if (0 == err) {
            err = write_meta(id, mode, key);
        }
        if (0 != err) {
            mlibc::sys_unlinkat(AT_FDCWD, path, 0);
            return err;
        }

        *shmid = id;
        return 0;
    }
}

void destroy_segment(int shmid) {
    char path[SHM_PATH_LEN];
    id_path(path, shmid);
    mlibc::sys_unlinkat(AT_FDCWD, path, 0);
    meta_path(path, shmid);
    mlibc::sys_unlinkat(AT_FDCWD, path, 0);
}

int publish_key(int shmid, key_t key) {
    char target[SHM_PATH_LEN];
    char path[SHM_PATH_LEN];
    snprintf(target, SHM_PATH_LEN, "%d", shmid);
    key_path(path, key);

    return mlibc::sys_symlink(target, path);
}

int get_keyed(int *shm_id, key_t key, size_t size, int shmflg) {
    char path[SHM_PATH_LEN];
    key_path(path, key);

    for (;;) {
        int shmid;
        int err = read_key(&shmid, path);

        if (0 == err) {
            if ((IPC_CREAT & shmflg) && (IPC_EXCL & shmflg)) {
                return EEXIST;
            }

            struct stat st;
            err = stat_segment(&st, shmid);
            if (EINVAL == err) {
                unlink_key_of(path, shmid);
                continue;
            }
            if (0 != err) {
                return err;
            }

            if (size > (size_t)st.st_size) {
                return EINVAL;
            }

            *shm_id = shmid;
            return 0;
        }

        if (ENOENT != err) {
            return err;
        }

        if (!(IPC_CREAT & shmflg)) {
            return ENOENT;
        }

        if (0 == size) {
            return EINVAL;
        }

        err = create_segment(&shmid, size, shmflg, key);
        if (0 != err) {
            return err;
        }

        err = publish_key(shmid, key);
        if (0 == err) {
            *shm_id = shmid;
            return 0;
        }

        destroy_segment(shmid);
        if (EEXIST != err) {
            return err;
        }
    }
}

int remove_segment(int shmid) {
    struct stat st;
    int         err = stat_segment(&st, shmid);
    if (0 != err) {
        return err;
    }

    int   mode;
    key_t key;
    read_meta(&mode, &key, shmid, &st);

    if (IPC_PRIVATE != key) {
        char path[SHM_PATH_LEN];
        key_path(path, key);
        unlink_key_of(path, shmid);
    }

    destroy_segment(shmid);
    return 0;
}

} // namespace

namespace mlibc {

int sys_shmget(int *shm_id, key_t key, size_t size, int shmflg) {
    int err = ensure_dir();
    if (0 != err) {
        return err;
    }

    if (IPC_PRIVATE != key) {
        return get_keyed(shm_id, key, size, shmflg);
    }

    if (0 == size) {
        return EINVAL;
    }

    return create_segment(shm_id, size, shmflg, IPC_PRIVATE);
}

int sys_shmat(void **seg_start, int shmid, const void *shmaddr, int shmflg) {
    uintptr_t addr   = (uintptr_t)shmaddr;
    bool      rdonly = SHM_RDONLY & shmflg;

    if (0 != addr) {
        if (SHM_RND & shmflg) {
            addr &= ~(uintptr_t)(SHMLBA - 1);
        } else if (0 != addr % SHMLBA) {
            return EINVAL;
        }
    }

    char path[SHM_PATH_LEN];
    id_path(path, shmid);

    int fd;
    int err = sys_open(path, rdonly ? O_RDONLY : O_RDWR, 0, &fd);
    if (ENOENT == err) {
        return EINVAL;
    }
    if (0 != err) {
        return err;
    }

    struct stat st;
    err = sys_stat(fsfd_target::fd, fd, "", 0, &st);
    if (0 == err && 0 == st.st_size) {
        err = EINVAL;
    }
    if (0 != err) {
        sys_close(fd);
        return err;
    }

    int prot = PROT_READ;
    if (!rdonly) {
        prot |= PROT_WRITE;
    }
    if (SHM_EXEC & shmflg) {
        prot |= PROT_EXEC;
    }

    int flags = MAP_SHARED;
    if (0 != addr) {
        flags |= MAP_FIXED;
    }

    void *window;
    err = sys_vm_map((void *)addr, st.st_size, prot, flags, fd, 0, &window);
    sys_close(fd);
    if (0 != err) {
        return err;
    }

    AttachmentsLock.lock();
    get_attachments().push({(uintptr_t)window, (size_t)st.st_size});
    AttachmentsLock.unlock();

    *seg_start = window;
    return 0;
}

int sys_shmdt(const void *shmaddr) {
    uintptr_t addr = (uintptr_t)shmaddr;

    AttachmentsLock.lock();
    shm_attachments &attachments = get_attachments();

    for (size_t i = 0; i < attachments.size(); i++) {
        if (addr != attachments[i].base) {
            continue;
        }

        size_t size    = attachments[i].size;
        attachments[i] = attachments[attachments.size() - 1];
        attachments.pop();
        AttachmentsLock.unlock();
        return sys_vm_unmap((void *)addr, size);
    }

    AttachmentsLock.unlock();
    return EINVAL;
}

int sys_shmctl(int *idx, int shmid, int cmd, struct shmid_ds *buf) {
    struct stat st;
    int         mode;
    key_t       key;
    *idx = 0;

    switch (cmd) {
        case IPC_STAT: {
            int err = stat_segment(&st, shmid);
            if (0 != err) {
                return err;
            }

            read_meta(&mode, &key, shmid, &st);
            memset(buf, 0, sizeof(*buf));
            buf->shm_perm.__ipc_perm_key = key;
            buf->shm_perm.uid            = st.st_uid;
            buf->shm_perm.gid            = st.st_gid;
            buf->shm_perm.cuid           = st.st_uid;
            buf->shm_perm.cgid           = st.st_gid;
            buf->shm_perm.mode           = mode;
            buf->shm_segsz               = st.st_size;
            buf->shm_ctime               = st.st_ctime;
            return 0;
        }
        case IPC_SET: {
            int err = stat_segment(&st, shmid);
            if (0 != err) {
                return err;
            }

            read_meta(&mode, &key, shmid, &st);
            return write_meta(shmid, buf->shm_perm.mode, key);
        }
        case SHM_LOCK:
        case SHM_UNLOCK:
            return stat_segment(&st, shmid);
        case IPC_RMID:
            return remove_segment(shmid);
        default:
            return EINVAL;
    }
}

} // namespace mlibc
