#ifndef LITRYN_LUA51_CONFIG_H
#define LITRYN_LUA51_CONFIG_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Lua's LUA_USER_H hook runs after luaconf.h. Avoid undefined casts for
 * nonfinite/large table keys: zero fails the VM's subsequent exact-equality
 * check, so those keys use its ordinary hash path. INT_MIN also uses hashing:
 * the VM's integer-key fast path subtracts one before converting to unsigned.
 * Keep upstream bytes intact.
 * The upper bounds are exclusive, including when PTRDIFF_MAX rounds upward
 * as a double. Out-of-range lua_tointeger conversions also return zero. */
static inline int litryn_lua51_number_int(double value)
{
    return value > (double)INT_MIN && value < (double)INT_MAX + 1.0 ? (int)value : 0;
}

static inline ptrdiff_t litryn_lua51_number_integer(double value)
{
    return value >= (double)PTRDIFF_MIN && value < (double)PTRDIFF_MAX + 1.0 ? (ptrdiff_t)value : 0;
}

/* Number text is "%.14g", as LuaJIT writes it, except that LuaJIT writes every NaN as "nan"
 * while C libraries write its sign: one spelling on both engines (LUA_RUNTIME "Admitted subset").
 */
static inline void litryn_lua51_number2str(char *text, double value)
{
    if (value != value)
    {
        memcpy(text, "nan", 4);
        return;
    }
    (void)sprintf(text, "%.14g", value);
}

#undef lua_number2str
#define lua_number2str(text, value) litryn_lua51_number2str((text), (value))
#undef lua_number2int
#undef lua_number2integer
#define lua_number2int(result, value) ((result) = litryn_lua51_number_int(value))
#define lua_number2integer(result, value) ((result) = litryn_lua51_number_integer(value))

#endif
