#include <errno.h>
#include <fcntl.h>
#include <init/interpreter.h>
#include <init/log.h>
#include <init/parse.h>
#include <poll.h>
#include <salernos/devpower.h>
#include <salernos/ktty.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define INIT_CONF_PATH "/boot/initcfg"
// The kernel hands the first init the devfs root here, before devfs is mounted
#define DEVFS_FD        3
#define TERM_TIMEOUT_MS 5000
#define KILL_TIMEOUT_MS 1000
#define KILL_ROUNDS     5
// #define INIT_CONF_PATH "./testcfg"

// Self-pipe: wakes the poll in main even if the signal arrives right before it
static int g_wake_pipe[2];
static volatile sig_atomic_t g_shutdown = false;

static void handle_sigchild(int signo) {
    (void)signo;
    write(g_wake_pipe[1], "", 1);
}

// The kernel sends it when the power button is pressed
static void handle_sigusr2(int signo) {
    (void)signo;
    g_shutdown = true;
    write(g_wake_pipe[1], "", 1);
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Orphans come to init, so no children left means no processes left
static bool reap_all(long timeout_ms) {
    struct pollfd pfd = {.fd = g_wake_pipe[0], .events = POLLIN};
    long deadline = now_ms() + timeout_ms;
    char buf[64];

    while (true) {
        pid_t r;
        while ((r = waitpid(-1, NULL, WNOHANG)) > 0);
        if (r == -1 && errno == ECHILD) return true;

        long left = deadline - now_ms();
        if (left <= 0) return false;

        poll(&pfd, 1, left);
        while (read(g_wake_pipe[0], buf, sizeof(buf)) > 0);
    }
}

static void shutdown_system(void) {
    g_shutdown = false;

    // A graphical session may own init's tty, which then drops every write, or
    // another tty may be on screen
    ioctl(STDERR_FILENO, KTTY_IOCTL_SETMODE, KTTY_MODE_TEXT);
    int tty_num;
    if (ioctl(STDERR_FILENO, KTTY_IOCTL_GETNUM, &tty_num) == 0) {
        ioctl(STDERR_FILENO, KTTY_IOCTL_SWITCH, tty_num);
    }

    log_info("shutting down, sending SIGTERM to all processes");
    kill(-1, SIGTERM);
    bool done = reap_all(TERM_TIMEOUT_MS);

    // Repeated because a child forked during a broadcast misses it
    for (int i = 0; !done && i < KILL_ROUNDS; i++) {
        log_info("sending SIGKILL to all processes");
        kill(-1, SIGKILL);
        done = reap_all(KILL_TIMEOUT_MS);
    }

    if (!done) log_err("some processes survived SIGKILL");

    log_info("syncing file systems");
    sync();

    log_info("powering off");
    int power_fd = open("/dev/power", O_RDWR);
    if (power_fd == -1 || ioctl(power_fd, DEVPOWER_IOCTL_SHUTDOWN) != 0) {
        log_err("failed to power off");
    }

    if (power_fd != -1) close(power_fd);
}

int main(void) {
    // A press before the handler exists stays pending, even across exec
    sigset_t sigusr2;
    sigemptyset(&sigusr2);
    sigaddset(&sigusr2, SIGUSR2);
    sigprocmask(SIG_BLOCK, &sigusr2, NULL);

    // Device names in the configuration are relative to devfs, paths are not
    struct stat devfs_stat;
    if (fstat(DEVFS_FD, &devfs_stat) == 0 && S_ISDIR(devfs_stat.st_mode)) {
        fchdir(DEVFS_FD);
        close(DEVFS_FD);
    }

    log_info("opening configuration file at %s", INIT_CONF_PATH);
    FILE *cfg_file = fopen(INIT_CONF_PATH, "r");

    if (cfg_file == NULL) {
        log_err("failed to open configuration file");
        return EXIT_FAILURE;
    }

    fseek(cfg_file, 0, SEEK_END);
    size_t cfg_len = ftell(cfg_file);
    fseek(cfg_file, 0, SEEK_SET);

    log_info("allocating space for configuration file contents");
    char *config = malloc(cfg_len + 1);

    if (config == NULL) {
        log_err("failed to allocate buffer");
        fclose(cfg_file);
        return EXIT_FAILURE;
    }

    log_info("loading configuration file contents");
    fread(config, cfg_len, 1, cfg_file);
    config[cfg_len] = 0;
    // Otherwise exec would leak it
    fclose(cfg_file);

    Directive *directives;
    size_t num_directives;

    log_info("parsing configuration file contents");
    if (parse_config(config, &directives, &num_directives) == PARSE_ERR) {
        free(config);
        return EXIT_FAILURE;
    }

    log_info("running init");
    int r = interpret_config(directives, num_directives);

    if (r != INTERPRET_OK) log_err("failed to run init");

    // Reap children and orphans. Init must never exit
    if (pipe2(g_wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        log_err("failed to create the SIGCHLD pipe");
    }

    struct sigaction act;
    memset(&act, 0, sizeof(struct sigaction));
    act.sa_handler = handle_sigchild;
    if (sigaction(SIGCHLD, &act, NULL) != 0) {
        log_err("failed to perform sigaction() for SIGCHLD");
    }

    act.sa_handler = handle_sigusr2;
    if (sigaction(SIGUSR2, &act, NULL) != 0) {
        log_err("failed to perform sigaction() for SIGUSR2");
    }
    sigprocmask(SIG_UNBLOCK, &sigusr2, NULL);

    struct pollfd pfd = {.fd = g_wake_pipe[0], .events = POLLIN};
    char buf[64];
    while (true) {
        while (waitpid(-1, NULL, WNOHANG) > 0);
        if (g_shutdown) shutdown_system();
        poll(&pfd, 1, -1);
        while (read(g_wake_pipe[0], buf, sizeof(buf)) > 0);
    }
}
