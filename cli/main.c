#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "litryn/version.h"

#ifdef LITRYN_COMPILE_COMMAND
#include "compile_command.h"
#include "language_server.h"
#include "lookup.h"
#include "mcp.h"
#include "new_command.h"
#include "platform.h"
#endif

static const char usage[] =
    "Usage: litryn compile FILE [options]     Typeset FILE and write it as PDF beside it\n"
    "       litryn new FILE [--starter NAME]  Start FILE from one of the editor's starters\n"
    "       litryn lsp                        Serve an editor as its language server\n"
#ifdef LITRYN_COMPILE_COMMAND
    "       litryn lookup [NAME [OPTION]]     Show the language card or explain a command\n"
    "       litryn mcp FILE [--evaluate]      Serve one document over MCP on standard I/O\n"
#endif
    "       litryn --version                  Say which Litryn this is\n"
    "       litryn --help                     Show this help\n"
    "\n"
    "litryn compile --help lists compile's options; litryn new lists the starters.\n";

int main(int argc, char **argv)
{
#ifdef LITRYN_COMPILE_COMMAND
    /* A document written to standard output is bytes, and paths are UTF-8, on every system. */
    litryn_platform_binary_streams();
    argv = litryn_platform_arguments(argc, argv);
    if (!argv)
    {
        fputs("litryn: cannot read the arguments\n", stderr);
        return 1;
    }
#endif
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
    if (argc >= 2 && !strcmp(argv[1], "lsp"))
    {
        return litryn_language_command(argc - 2, argv + 2);
    }
    if (argc >= 2 && !strcmp(argv[1], "lookup"))
    {
        return litryn_lookup_command(argc - 2, argv + 2);
    }
    if (argc >= 2 && !strcmp(argv[1], "mcp"))
    {
        return litryn_mcp_command(argc - 2, argv + 2);
    }
#endif
    fputs(usage, stderr);
    return 2;
}
