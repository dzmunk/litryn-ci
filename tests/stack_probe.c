/* The test stack's negative control (docs/VALIDATION.md "Stack"): a child process uses about
 * KIB of stack, in 16 KiB frames, and the probe succeeds when the child's outcome is the one
 * named: `fits` when it finishes, `overflows` when the stack limit stops it. Under the test
 * launcher, half of LITRYN_TEST_STACK fits and one and a half times it overflows. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

enum
{
    FRAME = 16384
};

static unsigned descend(size_t levels, unsigned seed)
{
    volatile unsigned char frame[FRAME];
    memset((void *)frame, (int)(seed & 0xFFu), sizeof frame);
    unsigned below = levels > 1 ? descend(levels - 1, seed * 33u + 1u) : 0u;
    return below + frame[seed % FRAME];
}

int main(int argc, char **argv)
{
    char *end = NULL;
    unsigned long kib = argc == 3 ? strtoul(argv[1], &end, 10) : 0;
    bool fits = argc == 3 && !strcmp(argv[2], "fits");
    if (!end || *end || kib < 16 || (!fits && strcmp(argv[2], "overflows")))
    {
        fprintf(stderr, "usage: %s KIB fits|overflows\n", argv[0]);
        return 2;
    }
    fflush(NULL);
    pid_t child = fork();
    if (child < 0)
    {
        perror("fork");
        return 2;
    }
    if (child == 0)
    {
        _exit(descend(kib / 16, 7u) == 0xFFFFFFFFu ? 3 : 0);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child)
    {
        perror("waitpid");
        return 2;
    }
    bool finished = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    printf("%lu KiB of stack: %s, expected %s\n", kib, finished ? "fits" : "overflows",
           fits ? "fits" : "overflows");
    return finished == fits ? 0 : 1;
}
