/* The test launcher that gives each native test the stack of the smallest supported host: it
 * lowers the soft stack limit to its first argument (bytes) and runs the rest as the test.
 * Windows gives every program's main thread 1 MiB, so a test that needs more fails here too
 * (docs/VALIDATION.md "Stack"). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s BYTES PROGRAM [ARGUMENT...]\n", argv[0]);
        return 2;
    }
    char *end = NULL;
    errno = 0;
    unsigned long long bytes = strtoull(argv[1], &end, 10);
    if (errno || !end || *end || !bytes)
    {
        fprintf(stderr, "%s: a stack of %s bytes\n", argv[0], argv[1]);
        return 2;
    }
    struct rlimit limit;
    if (getrlimit(RLIMIT_STACK, &limit))
    {
        perror("getrlimit");
        return 2;
    }
    if (limit.rlim_max != RLIM_INFINITY && limit.rlim_max < (rlim_t)bytes)
    {
        fprintf(stderr, "%s: the hard stack limit is below %llu bytes\n", argv[0], bytes);
        return 2;
    }
    limit.rlim_cur = (rlim_t)bytes;
    if (setrlimit(RLIMIT_STACK, &limit))
    {
        perror("setrlimit");
        return 2;
    }
    execv(argv[2], argv + 2);
    fprintf(stderr, "%s: %s: %s\n", argv[0], argv[2], strerror(errno));
    return 127;
}
