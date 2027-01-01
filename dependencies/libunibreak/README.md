# Pinned private UAX #14 runtime

**libunibreak + Litryn Unicode-18 / UAX #14 revision-57 patch**, based on
[release 8.0.1, commit ff24f284a567a006c183b3507b6c650d6ec68b94](https://github.com/adah1972/libunibreak/tree/ff24f284a567a006c183b3507b6c650d6ec68b94).
Upstream implements Unicode 17 / revision 55. This patched copy is not an upstream
Unicode-18 release. License: [zlib/libpng](LICENCE); retained notices are unchanged.

Only optional `litryn_linebreak` consumes this runtime. CMake builds the line-break
algorithm, property tables, East Asian Width lookup and shared scalar readers.
No grapheme/word breaking implementation or tables are retained or built. utf8proc
remains the sole production EGC authority. The backend performs no allocation;
Litryn provides caller-allocated temporary UTF-32/status buffers. No initialization,
mutable allocator registry, network, C++ or generation step is needed to build.

[manifest.json](manifest.json) records current and original upstream SHA-256 hashes,
file classifications and final Unicode input hashes. [LITRYN_PATCHES.md](LITRYN_PATCHES.md)
describes regeneration and the small algorithm patch. Upstream byte/formatting
boundaries are retained; do not run Litryn's formatter or strict warning/tidy policy
on these files.
