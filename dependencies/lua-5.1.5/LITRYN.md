# Portable Lua provider

Unmodified Lua 5.1.5 from <https://www.lua.org/ftp/lua-5.1.5.tar.gz>.
Archive SHA-256: `2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333`.
[Copyright and license](COPYRIGHT) are retained. The manifest records the complete
upstream archive; build outputs stay outside the source tree.

`cmake/Lua51.cmake` builds the VM core with the standard Lua 5.1 C API.
Its `LUA_USER_H` configuration hook selects checked numeric-to-integer conversions
in `src/lua51_config.h`. Nonfinite/out-of-range and `INT_MIN` table keys use the VM's normal
hash path instead of an undefined C cast; out-of-range `lua_tointeger` returns zero.
The upstream source and pinned bytes remain unmodified.
No standard libraries are linked/opened and no loader or filesystem API is exposed
to documents. The shared adapter owns allocation, quotas, hooks and `doc.*`.
[The runtime contract](../../docs/SCRIPTING.md#runtime) defines common-language admission.
