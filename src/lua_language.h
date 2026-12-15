#ifndef LITRYN_LUA_LANGUAGE_H
#define LITRYN_LUA_LANGUAGE_H

#include <stdbool.h>
#include <stddef.h>

/* Non-executing lexical admission for the portable Lua 5.1 profile. The selected
 * VM remains the syntax checker. No allocation, source rewriting or evaluation. */
bool litryn_lua_language_admits(const unsigned char *bytes, size_t length);

#endif
