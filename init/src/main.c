#include <init/interpreter.h>
#include <init/log.h>
#include <fcntl.h>
#include <init/parse.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define INIT_CONF_PATH "/boot/initcfg"
// #define INIT_CONF_PATH "./testcfg"

// Self-pipe: wakes the poll in main even if the child exits right before it
static int g_sigchld_pipe[2];

static void handle_sigchild(int signo) {
    (void)signo;
    write(g_sigchld_pipe[1], "", 1);
}

int main(void) {
    ILOG("opening configuration file at %s", INIT_CONF_PATH);
    FILE *cfg_file = fopen(INIT_CONF_PATH, "r");

    if (NULL == cfg_file) {
        IERR("failed to open configuration file");
        return EXIT_FAILURE;
    }

    fseek(cfg_file, 0, SEEK_END);
    size_t cfg_len = ftell(cfg_file);
    fseek(cfg_file, 0, SEEK_SET);

    ILOG("allocating space for configuration file contents");
    char *config = malloc(cfg_len + 1);

    if (NULL == config) {
        IERR("failed to allocate buffer");
        fclose(cfg_file);
        return EXIT_FAILURE;
    }

    ILOG("loading configuration file contents");
    fread(config, cfg_len, 1, cfg_file);

    struct directive *directives;
    size_t            num_directives;

    ILOG("parsing configuration file contents");
    if (PARSE_ERR == parse_config(&directives, &num_directives, config)) {
        free(config);
        fclose(cfg_file);
        return EXIT_FAILURE;
    }

    ILOG("running init");
    int r = interpret_config(directives, num_directives);

    if (INTERPRET_OK != r) {
        IERR("failed to run init");
    }

    // Reap children and orphans. Init must never exit
    if (0 != pipe2(g_sigchld_pipe, O_NONBLOCK | O_CLOEXEC)) {
        IERR("failed to create the SIGCHLD pipe");
    }

    struct sigaction act;
    memset(&act, 0, sizeof(struct sigaction));
    act.sa_handler = handle_sigchild;
    if (0 != sigaction(SIGCHLD, &act, NULL)) {
        IERR("failed to perform sigaction() for SIGCHLD");
    }

    struct pollfd pfd = {.fd = g_sigchld_pipe[0], .events = POLLIN};
    char buf[64];
    while (1) {
        while (waitpid(-1, NULL, WNOHANG) > 0);
        poll(&pfd, 1, -1);
        while (read(g_sigchld_pipe[0], buf, sizeof(buf)) > 0);
    }
}
