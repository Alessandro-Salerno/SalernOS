#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

#define TEST_KEY  0x5a1e
#define TEST_SIZE 5000

static int Failures = 0;

#define CHECK(cond)                                           \
    do {                                                      \
        if (!(cond)) {                                        \
            fprintf(stderr,                                   \
                    "[%d] FAIL line %d: %s (errno %d: %s)\n", \
                    getpid(),                                 \
                    __LINE__,                                 \
                    #cond,                                    \
                    errno,                                    \
                    strerror(errno));                         \
            Failures++;                                       \
        }                                                     \
    } while (0)

static int run_child(int shmid, char *inherited) {
    inherited[4096] = 'C';

    char *again = shmat(shmid, NULL, 0);
    CHECK((void *)-1 != again);
    if ((void *)-1 != again) {
        again[1] = 'D';
        CHECK('P' == again[0]);
        CHECK(0 == shmdt(again));
    }

    int keyed = shmget(TEST_KEY, 0, 0);
    CHECK(keyed >= 0);
    if (keyed >= 0) {
        char *kmem = shmat(keyed, NULL, 0);
        CHECK((void *)-1 != kmem);
        if ((void *)-1 != kmem) {
            CHECK(0 == strcmp(kmem, "from parent"));
            strcpy(kmem, "from child");
            CHECK(0 == shmdt(kmem));
        }
    }

    return 0 == Failures ? 0 : 1;
}

int main(void) {
    int shmid = shmget(IPC_PRIVATE, TEST_SIZE, IPC_CREAT | 0600);
    CHECK(shmid >= 0);
    if (shmid < 0) {
        return 1;
    }

    char *mem = shmat(shmid, NULL, 0);
    CHECK((void *)-1 != mem);
    if ((void *)-1 == mem) {
        return 1;
    }

    struct shmid_ds ds;
    CHECK(0 == shmctl(shmid, IPC_STAT, &ds));
    CHECK(TEST_SIZE == ds.shm_segsz);
    CHECK(0600 == ds.shm_perm.mode);
    CHECK(IPC_PRIVATE == ds.shm_perm.__ipc_perm_key);

    ds.shm_perm.mode = 0644;
    CHECK(0 == shmctl(shmid, IPC_SET, &ds));
    CHECK(0 == shmctl(shmid, IPC_STAT, &ds));
    CHECK(0644 == ds.shm_perm.mode);

    int keyed = shmget(TEST_KEY, 4096, IPC_CREAT | 0600);
    CHECK(keyed >= 0);
    CHECK(keyed == shmget(TEST_KEY, 0, 0));
    CHECK(-1 == shmget(TEST_KEY, 4096, IPC_CREAT | IPC_EXCL | 0600) &&
          EEXIST == errno);
    CHECK(-1 == shmget(TEST_KEY, 8192, 0) && EINVAL == errno);
    CHECK(0 == shmctl(keyed, IPC_STAT, &ds));
    CHECK(TEST_KEY == ds.shm_perm.__ipc_perm_key);

    char *kmem = shmat(keyed, NULL, 0);
    CHECK((void *)-1 != kmem);
    strcpy(kmem, "from parent");

    mem[0] = 'P';

    pid_t pid = fork();
    if (0 == pid) {
        exit(run_child(shmid, mem));
    }

    int status;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && 0 == WEXITSTATUS(status));

    CHECK('D' == mem[1]);
    CHECK('C' == mem[4096]);
    CHECK(0 == strcmp(kmem, "from child"));

    CHECK(-1 == shmdt(mem + 1) && EINVAL == errno);
    CHECK(0 == shmdt(mem));
    CHECK(0 == shmdt(kmem));

    CHECK(0 == shmctl(shmid, IPC_RMID, NULL));
    CHECK((void *)-1 == shmat(shmid, NULL, 0) && EINVAL == errno);
    CHECK(0 == shmctl(keyed, IPC_RMID, NULL));
    CHECK(-1 == shmget(TEST_KEY, 0, 0) && ENOENT == errno);

    printf("testshm: %s (%d failures)\n",
           0 == Failures ? "OK" : "FAILED",
           Failures);
    return 0 == Failures ? 0 : 1;
}
