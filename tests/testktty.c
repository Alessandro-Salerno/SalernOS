#include <errno.h>
#include <fcntl.h>
#include <salernos/ktty.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_RESULTS 64

static volatile sig_atomic_t Releases = 0;
static volatile sig_atomic_t Acquires = 0;
static char                  Results[MAX_RESULTS][128];
static int                   NumResults = 0;
static int                   NumFailed  = 0;
static int                   Fd;
static int                   Self;
static int                   Other;

static void on_release(int sig) {
    (void)sig;
    Releases++;
}

static void on_acquire(int sig) {
    (void)sig;
    Acquires++;
}

static void on_alarm(int sig) {
    (void)sig;
}

// Output is buffered because writes to a graphics KTTY are dropped
static void check(const char *name, int ok) {
    snprintf(Results[NumResults++],
             sizeof(Results[0]),
             "%s %s",
             ok ? "PASS" : "FAIL",
             name);
    NumFailed += !ok;
}

static int ioctl_errno(unsigned long op, void *arg) {
    return -1 == ioctl(Fd, op, arg) ? errno : 0;
}

static int set_switch_mode(int mode) {
    struct ktty_switchmode sm = {.mode   = mode,
                                 .relsig = SIGUSR1,
                                 .acqsig = SIGUSR2};
    return ioctl_errno(KTTY_IOCTL_SETSWITCHMODE, &sm);
}

static int is_foreground(void) {
    alarm(1);
    int ret = ioctl(Fd, KTTY_IOCTL_WAITFG, 0);
    alarm(0);
    return 0 == ret;
}

static void settle(void) {
    usleep(200000);
}

static void switch_to(int num) {
    ioctl(Fd, KTTY_IOCTL_SWITCH, (void *)(uintptr_t)num);
    settle();
}

int main(void) {
    struct sigaction sa = {0};
    sa.sa_handler       = on_release;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = on_acquire;
    sigaction(SIGUSR2, &sa, NULL);
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);

    Fd = open("/dev/tty", O_RDWR);
    if (-1 == Fd || -1 == ioctl(Fd, KTTY_IOCTL_GETNUM, &Self)) {
        perror("testktty");
        return 1;
    }
    Other = Self + 1;

    check("text: switch mode rejected", EINVAL == set_switch_mode(KTTY_SWITCH_PROCESS));
    check("text: invalid mode rejected", EINVAL == ioctl_errno(KTTY_IOCTL_SETMODE, (void *)7));
    check("switch to missing ktty", ENXIO == ioctl_errno(KTTY_IOCTL_SWITCH, (void *)1000));
    check("waitfg in foreground", is_foreground());

    ioctl(Fd, KTTY_IOCTL_SETMODE, (void *)KTTY_MODE_GRAPHICS);
    check("graphics: invalid switch mode rejected", EINVAL == set_switch_mode(5));

    // Auto mode
    check("auto: set", 0 == set_switch_mode(KTTY_SWITCH_AUTO));
    switch_to(Other);
    check("auto: switched without asking", !is_foreground() && 0 == Releases);
    switch_to(Self);
    check("auto: back, no acquire signal", is_foreground() && 0 == Acquires);

    // Process mode: deny, then allow
    check("process: set", 0 == set_switch_mode(KTTY_SWITCH_PROCESS));
    check("process: release without request", EINVAL == ioctl_errno(KTTY_IOCTL_RELEASE, (void *)KTTY_RELEASE_ALLOW));
    switch_to(Other);
    check("process: release signal sent", 1 == Releases && is_foreground());
    check("process: deny", 0 == ioctl_errno(KTTY_IOCTL_RELEASE, (void *)KTTY_RELEASE_DENY));
    settle();
    check("process: still foreground after deny", is_foreground());
    check("process: deny cleared request", EINVAL == ioctl_errno(KTTY_IOCTL_RELEASE, (void *)KTTY_RELEASE_ALLOW));
    switch_to(Other);
    check("process: asked again", 2 == Releases);
    check("process: allow", 0 == ioctl_errno(KTTY_IOCTL_RELEASE, (void *)KTTY_RELEASE_ALLOW));
    settle();
    check("process: switched after allow", !is_foreground());
    switch_to(Self);
    check("process: acquire signal on return", 1 == Acquires && is_foreground());

    // Repeated requests while pending
    switch_to(Other);
    switch_to(Other);
    check("process: asked on every request", 4 == Releases && is_foreground());
    switch_to(Self);
    check("process: switch to self cancels request", EINVAL == ioctl_errno(KTTY_IOCTL_RELEASE, (void *)KTTY_RELEASE_ALLOW));

    // Only the owner can change the switch mode
    pid_t child = fork();
    if (0 == child) {
        _exit(EPERM == set_switch_mode(KTTY_SWITCH_AUTO) ? 0 : 1);
    }
    int status;
    waitpid(child, &status, 0);
    check("non-owner gets EPERM", WIFEXITED(status) && 0 == WEXITSTATUS(status));

    // Going back to auto while a request is pending completes the switch
    switch_to(Other);
    check("pending + auto: asked", 5 == Releases && is_foreground());
    set_switch_mode(KTTY_SWITCH_AUTO);
    settle();
    check("pending + auto: switched", !is_foreground());
    switch_to(Self);

    // Going back to text mode while a request is pending completes the switch
    set_switch_mode(KTTY_SWITCH_PROCESS);
    switch_to(Other);
    check("pending + text: asked", 6 == Releases && is_foreground());
    ioctl(Fd, KTTY_IOCTL_SETMODE, (void *)KTTY_MODE_TEXT);
    settle();
    check("pending + text: switched", !is_foreground());
    switch_to(Self);
    check("text: switch mode reset", EINVAL == set_switch_mode(KTTY_SWITCH_PROCESS));

    // An owner that exits must not block switching
    child = fork();
    if (0 == child) {
        ioctl(Fd, KTTY_IOCTL_SETMODE, (void *)KTTY_MODE_GRAPHICS);
        _exit(0 == set_switch_mode(KTTY_SWITCH_PROCESS) ? 0 : 1);
    }
    waitpid(child, &status, 0);
    check("dead owner: child set process mode", WIFEXITED(status) && 0 == WEXITSTATUS(status));
    switch_to(Other);
    check("dead owner: switched anyway", !is_foreground());
    switch_to(Self);
    ioctl(Fd, KTTY_IOCTL_SETMODE, (void *)KTTY_MODE_TEXT);

    for (int i = 0; i < NumResults; i++) {
        printf("%s\n", Results[i]);
    }
    printf("%d/%d passed\n", NumResults - NumFailed, NumResults);
    return 0 != NumFailed;
}
