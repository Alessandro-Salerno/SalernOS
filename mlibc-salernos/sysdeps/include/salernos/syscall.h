#include <stdarg.h>
#include <stdint.h>

#define __SALERNOS_SYSCALL_TEST          0
#define __SALERNOS_SYSCALL_WRITEV        1
#define __SALERNOS_SYSCALL_READV         2
#define __SALERNOS_SYSCALL_EXECVE        3
#define __SALERNOS_SYSCALL_FORK          4
#define __SALERNOS_SYSSCALL_SYSINFO      5
#define __SALERNOS_SYSCALL_WAITPID       6
#define __SALERNOS_SYSCALL_EXIT          7
#define __SALERNOS_SYSCALL_IOCTL         8
#define __SALERNOS_SYSCALL_OPENAT        9
#define __SALERNOS_SYSCALL_MMAP          10
#define __SALERNOS_SYSCALL_SET_TLS       11
#define __SALERNOS_SYSCALL_SEEK          12
#define __SALERNOS_SYSCALL_ISATTY        13
#define __SALERNOS_SYSCALL_FSTATAT       14
#define __SALERNOS_SYSCALL_TRUNCATE      15
#define __SALERNOS_SYSCALL_PIPE2         16
#define __SALERNOS_SYSCALL_GETPID        17
#define __SALERNOS_SYSCALL_CLONE         18
#define __SALERNOS_SYSCALL_EXIT_THREAD   19
#define __SALERNOS_SYSCALL_FUTEX         20
#define __SALERNOS_SYSCALL_GETPPID       21
#define __SALERNOS_SYSCALL_GETPGID       22
#define __SALERNOS_SYSCALL_GETSID        23
#define __SALERNOS_SYSCALL_SETPGID       24
#define __SALERNOS_SYSCALL_SETSID        25
#define __SALERNOS_SYSCALL_SIGPROCMASK   26
#define __SALERNOS_SYSCALL_SIGPENDING    27
#define __SALERNOS_SYSCALL_SIGTHREADMASK 28
#define __SALERNOS_SYSCALL_SIGACTION     29
#define __SALERNOS_SYSCALL_KILL          30
#define __SALERNOS_SYSCALL_KILL_THREAD   31
#define __SALERNOS_SYSCALL_SIGRETURN     32
#define __SALERNOS_SYSCALL_DUP3          33
#define __SALERNOS_SYSCALL_GETCWD        34
#define __SALERNOS_SYSCALL_FCNTL         35
#define __SALERNOS_SYSCALL_CLOSE         36
#define __SALERNOS_SYSCALL_READDIR       37
#define __SALERNOS_SYSCALL_CHDIR         38
#define __SALERNOS_SYSCALL_CLOCK_GET     39
#define __SALERNOS_SYSCALL_FACCESSAT     40
#define __SALERNOS_SYSCALL_PPOLL         41
#define __SALERNOS_SYSCALL_READLINKAT    42
#define __SALERNOS_SYSCALL_SYMLINKAT     43
#define __SALERNOS_SYSCALL_UNLINKAT      44
#define __SALERNOS_SYSCALL_SOCKET        45
#define __SALERNOS_SYSCALL_BIND          46
#define __SALERNOS_SYSCALL_LISTEN        47
#define __SALERNOS_SYSCALL_ACCEPT        48
#define __SALERNOS_SYSCALL_CONNECT       49
#define __SALERNOS_SYSCALL_SENDMSG       50
#define __SALERNOS_SYSCALL_RECVMSG       51
#define __SALERNOS_SYSCALL_SETITIMER     52
#define __SALERNOS_SYSCALL_MKDIRAT       53
#define __SALERNOS_SYSCALL_GETPEERNAME   54
#define __SALERNOS_SYSCALL_MUNMAP        55
#define __SALERNOS_SYSCALL_LINKAT        56
#define __SALERNOS_SYSCALL_RENAMEAT      57
#define __SALERNOS_SYSCALL_MOUNT         58
#define __SALERNOS_SYSCALL_UMOUNT2       59
#define __SALERNOS_SYSCALL_UTIMENSAT     60
#define __SALERNOS_SYSCALL_SYNC          61
#define __SALERNOS_SYSCALL_FCHDIR        62
#define __SALERNOS_SYSCALL_CHROOT        63
#define __SALERNOS_SYSCALL_PREADV        64
#define __SALERNOS_SYSCALL_PWRITEV       65

struct __syscall_ret {
    uint64_t ret;
    uint64_t errno;
};

static struct __syscall_ret __syscall(int number, ...) {
    va_list args;
    va_start(args, number);
    register uint64_t    a1 asm("rdi") = va_arg(args, uint64_t);
    register uint64_t    a2 asm("rsi") = va_arg(args, uint64_t);
    register uint64_t    a3 asm("rdx") = va_arg(args, uint64_t);
    register uint64_t    a4 asm("r10") = va_arg(args, uint64_t);
    register uint64_t    a5 asm("r8")  = va_arg(args, uint64_t);
    register uint64_t    a6 asm("r9")  = va_arg(args, uint64_t);
    struct __syscall_ret s;
    asm volatile(
        "syscall"
        : "=a"(s.ret), "=d"(s.errno)
        : "a"(number), "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5), "r"(a6)
        : "rcx", "r11", "memory");
    va_end(args);
    return s;
}
