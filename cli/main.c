#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "litryn/version.h"

#ifdef LITRYN_COMPILE_COMMAND
#include "compile_command.h"
#endif

static const char usage[] = "Usage: litryn --version\n"
                            "       litryn compile INPUT -o OUTPUT [options]\n"
                            "       litryn compile --help\n";

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--version"))
    {
        printf("Litryn %s\n", litryn_version_string());
        printf("Compiler: %s\n", litryn_build_compiler());
        printf("Core: C17, static library, %zu-bit pointers\n", sizeof(void *) * CHAR_BIT);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--help"))
    {
        fputs(usage, stdout);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "compile"))
    {
#ifdef LITRYN_COMPILE_COMMAND
        return litryn_compile_command(argc - 2, argv + 2);
#else
        fputs("litryn compile: this build has no publication stack; configure with "
              "-DLITRYN_PROFILE=editor\n",
              stderr);
        return 2;
#endif
    }
    fputs(usage, stderr);
    return 2;
}
