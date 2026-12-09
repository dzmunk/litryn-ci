#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "litryn/version.h"

#ifdef LITRYN_COMPILE_COMMAND
#include "compile_command.h"
#include "new_command.h"
#endif

static const char usage[] =
    "Usage: litryn compile FILE [options]     Typeset FILE and write it as PDF beside it\n"
    "       litryn new FILE [--starter NAME]  Start FILE from one of the editor's starters\n"
    "       litryn --version                  Say which Litryn this is\n"
    "       litryn --help                     Show this help\n"
    "\n"
    "litryn compile --help lists compile's options; litryn new lists the starters.\n";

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
#ifdef LITRYN_COMPILE_COMMAND
    if (argc >= 2 && !strcmp(argv[1], "new"))
    {
        return litryn_new_command(argc - 2, argv + 2);
    }
#endif
    fputs(usage, stderr);
    return 2;
}
