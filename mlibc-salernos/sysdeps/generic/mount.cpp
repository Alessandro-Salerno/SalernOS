// The linux option has these, but enabling it exposes functions SalernOS does
// not implement (epoll, statx, memfd_create) that autotools would then pick up

#include <errno.h>
#include <sys/mount.h>

namespace mlibc {

int sys_mount(const char   *source,
              const char   *target,
              const char   *fstype,
              unsigned long flags,
              const void   *data);
int sys_umount2(const char *target, int flags);

} // namespace mlibc

int mount(const char   *source,
          const char   *target,
          const char   *fstype,
          unsigned long flags,
          const void   *data) {
    if (int e = mlibc::sys_mount(source, target, fstype, flags, data); 0 != e) {
        errno = e;
        return -1;
    }

    return 0;
}

int umount(const char *target) {
    return umount2(target, 0);
}

int umount2(const char *target, int flags) {
    if (int e = mlibc::sys_umount2(target, flags); 0 != e) {
        errno = e;
        return -1;
    }

    return 0;
}
