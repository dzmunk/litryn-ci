#ifndef LITRYN_HYPHENATION_LIANG_H
#define LITRYN_HYPHENATION_LIANG_H
#include "hyphenation.h"

typedef struct litryn_hyphenation_liang_registry litryn_hyphenation_liang_registry;

typedef struct litryn_hyphenation_liang_work
{
    litryn_u64 calls, unavailable, english_spans, danish_spans;
    litryn_u64 graphemes, words, symbols, transitions, overlays;
    litryn_u64 exception_lookups, exception_hits, candidates, peak_word;
} litryn_hyphenation_liang_work;

typedef struct litryn_hyphenation_liang_context
{
    litryn_allocator allocator;
    const litryn_hyphenation_liang_registry *registry;
    litryn_hyphenation_liang_work work; /* Caller-owned counters; zero before an operation. */
} litryn_hyphenation_liang_context;

/* Static immutable registry, exactly en-us and da; no fallback aliases. Packs are
 * opaque generated typed arrays, not caller-provided serialized or mutable data. */
const litryn_hyphenation_liang_registry *litryn_hyphenation_liang_builtin(void);
/* Direct generic provider callback. Uses only supplied stored EGC/scalar records.
 * Each word character is one scalar in one EGC with an explicit simple case map.
 * A one-scalar U+00AD EGC (not HardBreak) is transparent metadata, not a symbol.
 * Other unsupported EGCs terminate words. No normalization or display policy.
 * Word ranges span first through last real symbol, including internal SHY bytes;
 * each break maps to the next real symbol's original logical byte start.
 * Runtime word limit: UINT32_MAX-3 symbols, further limited by size_t/allocation.
 * Operation-local vectors use context allocator and are released before return.
 * Context counters/available commit only on callback success; generic discovery
 * retains its complete-report atomicity even if an earlier span succeeded. */
litryn_result litryn_hyphenation_liang_provide(void *user,
                                               const litryn_hyphenation_provider_request *request,
                                               litryn_hyphenation_emit_fn emit, void *sink,
                                               bool *available);
#endif
