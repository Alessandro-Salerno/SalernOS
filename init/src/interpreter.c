#include <asm/ioctls.h>
#include <errno.h>
#include <fcntl.h>
#include <init/interpreter.h>
#include <init/log.h>
#include <init/parse.h>
#include <init/table.h>
#include <salernos/ktty.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define EVAL_OK             LOOKUP_FOUND
#define EVAL_NOTABLE        -1
#define EVAL_NOT_RECOGNIZED -2
#define EVAL_WRONG_TYPE     -3

#define OPT_CLEAR 1

#define TTY_TEXT 1
#define TTY_GFX  2

static int g_active_options = 0;
static int g_tty_lock = 1;
static pid_t g_children[20] = {0}; // TODO: arbitrary number higher than TTY_MAX
static int g_num_children = 0;

static TableEntry g_values_entries[] = {
    {"TTY_TEXT_MODE", TYPE_INT, .value.local = (int)TTY_TEXT},
    {"TTY_GFX_MODE", TYPE_INT, .value.local = (int)TTY_GFX},
    {"OPT_CLEAR", TYPE_INT, .value.local = (int)OPT_CLEAR},
};
static Table g_values = CONST_TABLE(g_values_entries);

static void handle_sigusr1(int signo) {
    (void)signo;
    __atomic_store_n(&g_tty_lock, 0, __ATOMIC_SEQ_CST);
}

static void wait_start_signal(void) {
    while (__atomic_load_n(&g_tty_lock, __ATOMIC_SEQ_CST)) {
        // waiting until init has finished
    }
}

// Not inlined: GCC follows a TYPE_INT lookup into the string case and warns,
// though table_lookup only returns entries of the requested type
__attribute__((noinline)) static int eval(Table *table, const char *value,
                                          size_t value_len, Type exp_type,
                                          void *out_value, Type *out_type);

static int eval_entry(TableEntry *e, void *out_value, Type *out_type) {
    switch (e->type) {
        case TYPE_STRING:
            return eval(NULL, e->value.ptr, strlen(e->value.ptr), e->type,
                        out_value, out_type);
        case TYPE_INT:
            *(int *)out_value = (int)e->value.local;
            *out_type = e->type;
            return EVAL_OK;
        default:
            return EVAL_WRONG_TYPE;
    }
}

static int eval(Table *table, const char *value, size_t value_len,
                Type exp_type, void *out_value, Type *out_type) {
    Type _;
    if (out_type == NULL) out_type = &_;

    if (value[0] == '$') {
        if (table == NULL) return EVAL_NOTABLE;

        TableEntry e;
        int ret = table_lookup(table, &value[1], value_len - 1, exp_type, &e);

        if (ret == LOOKUP_FOUND) return eval_entry(&e, out_value, out_type);

        return EVAL_NOT_RECOGNIZED;
    }

    if (exp_type == TYPE_STRING) {
        char *buf = malloc(value_len + 1);
        memcpy(buf, value, value_len);
        buf[value_len] = 0;
        *(char **)out_value = buf;
        *out_type = TYPE_STRING;
        return EVAL_OK;
    }

    // TODO: add int type
    return EVAL_NOT_RECOGNIZED;
}

static int cb_env(Directive *d) {
    if (d->num_args != 3) return INTERPRET_ERR;

    const char *env_name, *env_value;

    if (eval(&g_values, d->args[1].str, d->args[1].len, TYPE_STRING, &env_name,
             NULL) != EVAL_OK) {
        log_err("unable to evaluate env name %.*s", (int)d->args[1].len,
                d->args[1].str);
        return INTERPRET_ERR;
    }

    if (eval(&g_values, d->args[2].str, d->args[2].len, TYPE_STRING, &env_value,
             NULL) != EVAL_OK) {
        log_err("unable to evaluate env value %.*s for env %.*s",
                (int)d->args[2].len, d->args[2].str, (int)d->args[1].len,
                d->args[1].str);
        return INTERPRET_ERR;
    }

    setenv(env_name, env_value, true);
    log_info("setting env %s=%s", env_name, env_value);
    return INTERPRET_OK;
}

static int cb_tty(Directive *d) {
    if (d->num_args < 4) return INTERPRET_ERR;

    const char *tty_path;
    int tty_mode;
    size_t argc = d->num_args - 3;
    char **argv = malloc(sizeof(char *) * (argc + 1));
    argv[argc] = NULL;

    if (eval(&g_values, d->args[1].str, d->args[1].len, TYPE_STRING, &tty_path,
             NULL) != EVAL_OK) {
        log_err("failed to evaluate tty path %.*s", (int)d->args[1].len,
                d->args[1].str);
        return INTERPRET_ERR;
    }

    if (eval(&g_values, d->args[2].str, d->args[2].len, TYPE_INT, &tty_mode,
             NULL) != EVAL_OK) {
        log_err("failed to evaluate tty mode %.*s", (int)d->args[1].len,
                d->args[1].str);
        return INTERPRET_ERR;
    }

    for (size_t i = 0; i < argc; i++) {
        if (eval(&g_values, d->args[3 + i].str, d->args[3 + i].len, TYPE_STRING,
                 &argv[i], NULL) != EVAL_OK) {
            log_err("failed to evaluate command line argument %.*s",
                    (int)d->args[3 + i].len, d->args[3 + i].str);
            return INTERPRET_ERR;
        }
    }

    int pid = fork();

    if (pid < 0) {
        log_err("failed to perform fork()");
        return INTERPRET_ERR;
    }

    if (pid == 0) {
        // init itself may still be in the devfs root
        chdir("/");
        // init keeps SIGUSR2 blocked until it can handle it
        sigset_t sigusr2;
        sigemptyset(&sigusr2);
        sigaddset(&sigusr2, SIGUSR2);
        sigprocmask(SIG_UNBLOCK, &sigusr2, NULL);
        int tty_fd = open(tty_path, O_RDWR);
        if (tty_fd == -1) exit(-1);

        dup2(tty_fd, STDOUT_FILENO);
        dup2(tty_fd, STDIN_FILENO);
        dup2(tty_fd, STDERR_FILENO);

        int sid = setsid();
        ioctl(tty_fd, TIOCSCTTY, NULL);
        log_info("moved %s on %s to session sid=%d", argv[0], tty_path, sid);

        log_info("running %s on %s", argv[0], tty_path);

        wait_start_signal();

        // Only after the start signal: until then init may still write to this
        // tty, and graphical ttys drop writes. The screen is not cleared, so
        // that init's log is still there when the tty goes back to text
        if (tty_mode == TTY_GFX) {
            log_info("switching tty %s to graphical mode", tty_path);
            ioctl(tty_fd, KTTY_IOCTL_SETMODE, KTTY_MODE_GRAPHICS);
        } else if (g_active_options & OPT_CLEAR) {
            fprintf(stderr, "\033[2J\033[H"); // ANSI escape to clear the screen
        }

        if (execv(argv[0], argv) != 0) {
            log_err("failed to perform execl() on %s", tty_path);
            exit(-1);
        }
    }

    g_children[g_num_children] = pid;
    g_num_children++;

    // TODO: cleanup all allocated memory
    return INTERPRET_OK;
}

static int cb_enable(Directive *d) {
    if (d->num_args != 2) return INTERPRET_ERR;

    int option;

    if (eval(&g_values, d->args[1].str, d->args[1].len, TYPE_INT, &option,
             NULL) != EVAL_OK) {
        log_err("failed to evaluate option %.*s", (int)d->args[1].len,
                d->args[1].str);
        return INTERPRET_ERR;
    }

    g_active_options |= option;
    log_info("set option with id=%04x, active_options=%04x", option,
             g_active_options);
    return INTERPRET_OK;
}

static int eval_string(Directive *d, size_t i, void *out_value) {
    if (eval(&g_values, d->args[i].str, d->args[i].len, TYPE_STRING, out_value,
             NULL) != EVAL_OK) {
        log_err("failed to evaluate argument %.*s", (int)d->args[i].len,
                d->args[i].str);
        return INTERPRET_ERR;
    }

    return INTERPRET_OK;
}

static int cb_mount(Directive *d) {
    if (d->num_args != 4) return INTERPRET_ERR;

    const char *source, *target, *fstype;
    if (eval_string(d, 1, &source) != INTERPRET_OK ||
        eval_string(d, 2, &target) != INTERPRET_OK ||
        eval_string(d, 3, &fstype) != INTERPRET_OK) {
        return INTERPRET_ERR;
    }

    // The initrd has no mount points, so they are created as needed
    if (mkdir(target, 0755) != 0 && errno != EEXIST) {
        log_err("failed to create %s: %s", target, strerror(errno));
        return INTERPRET_ERR;
    }

    if (mount(source, target, fstype, 0, NULL) != 0) {
        log_err("failed to mount %s (%s) on %s: %s", source, fstype, target,
                strerror(errno));
        return INTERPRET_ERR;
    }

    log_info("mounted %s (%s) on %s", source, fstype, target);
    return INTERPRET_OK;
}

static int cb_chroot(Directive *d) {
    if (d->num_args != 2) return INTERPRET_ERR;

    const char *path;
    if (eval_string(d, 1, &path) != INTERPRET_OK) return INTERPRET_ERR;

    if (chdir(path) != 0 || chroot(".") != 0) {
        log_err("failed to change root to %s: %s", path, strerror(errno));
        return INTERPRET_ERR;
    }

    log_info("changed root to %s", path);
    return INTERPRET_OK;
}

static int cb_exec(Directive *d) {
    if (d->num_args < 2) return INTERPRET_ERR;

    // They wait for a SIGUSR1 that only this init would send
    if (g_num_children != 0) {
        log_err("exec cannot come after tty");
        return INTERPRET_ERR;
    }

    size_t argc = d->num_args - 1;
    char **argv = malloc(sizeof(char *) * (argc + 1));
    if (argv == NULL) {
        log_err("failed to allocate argv");
        return INTERPRET_ERR;
    }

    for (size_t i = 0; i < argc; i++) {
        if (eval_string(d, 1 + i, &argv[i]) != INTERPRET_OK) {
            return INTERPRET_ERR;
        }
    }
    argv[argc] = NULL;

    log_info("executing %s", argv[0]);
    execv(argv[0], argv);
    log_err("failed to perform execv() on %s: %s", argv[0], strerror(errno));
    return INTERPRET_ERR;
}

static TableEntry g_directive_entries[] = {
    {"env", TYPE_FUNCTION, .value.ptr = cb_env},
    {"tty", TYPE_FUNCTION, .value.ptr = cb_tty},
    {"enable", TYPE_FUNCTION, .value.ptr = cb_enable},
    {"mount", TYPE_FUNCTION, .value.ptr = cb_mount},
    {"chroot", TYPE_FUNCTION, .value.ptr = cb_chroot},
    {"exec", TYPE_FUNCTION, .value.ptr = cb_exec},
};
static Table g_directives = CONST_TABLE(g_directive_entries);

int interpret_directive(Directive *d, size_t i, size_t n) {
    if (d->num_args == 0) return INTERPRET_ERR;

    log_info("processing directive %zu/%zu: %.*s", i + 1, n,
             (int)d->args[0].len, d->args[0].str);

    TableEntry drt_e;

    if (table_lookup(&g_directives, d->args[0].str, d->args[0].len,
                     TYPE_FUNCTION, &drt_e) == LOOKUP_NOT_FOUND) {
        log_err("%.*s is not a known directive", (int)d->args[0].len,
                d->args[0].str);
        return INTERPRET_ERR;
    }

    int (*cb)(Directive *) = drt_e.value.ptr;
    return cb(d);
}

int interpret_config(Directive *directives, size_t num_directives) {
    log_info("setting signal handler for SIGUSR1");
    struct sigaction act;
    memset(&act, 0, sizeof(struct sigaction));
    act.sa_handler = handle_sigusr1;
    if (sigaction(SIGUSR1, &act, NULL) != 0) {
        log_err("failed to perform sigaction() for SIGUSR1");
        exit(-1);
    }

    for (size_t i = 0; i < num_directives; i++) {
        if (interpret_directive(&directives[i], i, num_directives) !=
            INTERPRET_OK) {
            return INTERPRET_ERR;
        }
    }

    // Notify all children that they can start
    log_info("sending SIGUSR1 to all children");
    for (int i = 0; i < g_num_children; i++) kill(g_children[i], SIGUSR1);

    return INTERPRET_OK;
}
