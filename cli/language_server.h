#ifndef LITRYN_LANGUAGE_SERVER_H
#define LITRYN_LANGUAGE_SERVER_H
#include "litryn/allocator.h"
#include <stdbool.h>
#include <stddef.h>

/* A server of the Language Server Protocol 3.17, over a pair of streams. */
typedef struct litryn_language_streams
{
    void *user;
    /* The next `length` bytes, waiting for them: false when the input ends before. */
    bool (*read)(void *user, void *bytes, size_t length);
    /* Whether bytes wait, or the input has ended. */
    bool (*waiting)(void *user);
    bool (*write)(void *user, const void *bytes, size_t length);
} litryn_language_streams;

/* Serves one client until it says `exit` or the input ends: the exit status the protocol asks
 * for, zero after `shutdown`. */
int litryn_language_server_run(litryn_allocator, const litryn_language_streams *);

/* `litryn lsp`, `argv` what follows it: over standard input and output. */
int litryn_language_command(int argc, char **argv);
#endif
