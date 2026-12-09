#ifndef LITRYN_NATIVE_POLICY_H
#define LITRYN_NATIVE_POLICY_H
#include "litryn/vector.h"
#include "text_layout.h"
#include <stdint.h>
#include <sys/stat.h>
struct litryn_hyphenation_liang_registry;
litryn_result litryn_native_read_file(litryn_allocator, const char *, size_t, litryn_vector *,
                                      struct stat *);
/* The language's flow body (sequence_defaults in src/publishing.c): an A4 page, 210mm by 297mm,
 * less its 0.75in margins, 171.9mm by 258.9mm: the measure and extent a publication with no page
 * composes against. */
bool litryn_native_default_body(litryn_layout_unit *measure, litryn_layout_unit *extent);
/* The bytes a host's allocator may hold (DEVELOPMENT "No artificial limits": no fixed ceiling, the
 * platform's own). On Linux, the least of /proc/meminfo's MemAvailable and, for the process's
 * cgroup v2 and each of its ancestors, memory.max less memory.current, read when called, less a
 * headroom of an eighth (at least 64 MiB, never more than half) for what the allocator does not
 * count: code, stacks, the C library's bookkeeping and other processes' growth. A WebAssembly
 * module's maximum memory. SIZE_MAX where the platform says neither, whose allocations fail as they
 * would. */
size_t litryn_native_memory_quota(void);
/* Its parts, apart for tests. MemAvailable from /proc/meminfo's text, in bytes; false when absent
 * or malformed. */
bool litryn_native_meminfo_available(const char *, size_t, uint64_t *);
/* A cgroup's room from its memory.max and memory.current texts: false when unlimited ("max") or
 * malformed; zero when current is past max. */
bool litryn_native_cgroup_room(const char *, size_t, const char *, size_t, uint64_t *);
/* The quota from the bytes available: less the headroom above. */
size_t litryn_native_memory_headroom(uint64_t available);
/* A size as `--memory` and LITRYN_MEMORY write it: a positive whole number of bytes, or with K, M,
 * G or T (powers of 1024). False when malformed, zero or past size_t. */
bool litryn_native_memory_size(const char *, size_t *);
/* The release's hyphenation packs (docs/TEXT_COMPOSITION.md "Packs on first use"), each the
 * file DIRECTORY/PACK.hyph read the first time a hyphenating paragraph in a language whose lookup
 * finds it is composed; on the browser engine route fetched into that place first (litrynFetchPack
 * in apps/editor/browser/engine.mjs). A language without such a file has no pack; a file that
 * cannot be read, or a fetch that fails, leaves its pack unavailable until a retry. `directory` is
 * borrowed for the registry's life. Builds without the pattern provider make none: *out NULL. */
litryn_result litryn_native_hyphenation_create(litryn_allocator, const char *directory,
                                               struct litryn_hyphenation_liang_registry **out);
void litryn_native_hyphenation_destroy(struct litryn_hyphenation_liang_registry *);
/* The tag of the pack LANGUAGE's lookup finds (TEXT_COMPOSITION "Language tags") when the
 * registry has not yet asked for it; NULL when it has, when the lookup finds none, and always
 * without the pattern provider or a registry. */
const char *litryn_native_hyphenation_wanted(const struct litryn_hyphenation_liang_registry *,
                                             const char *language, size_t length);
/* Forgets the unavailable packs, so the next composition needing one asks again: true when one was
 * (litryn_hyphenation_liang_registry_retry). */
bool litryn_native_hyphenation_retry(struct litryn_hyphenation_liang_registry *);
litryn_result litryn_native_strut(void *, const litryn_line_geometry_strut_request *,
                                  litryn_line_geometry_strut *);
litryn_result litryn_native_spacing(void *, const litryn_block_layout_spacing_request *,
                                    litryn_block_layout_spacing *);
#endif
