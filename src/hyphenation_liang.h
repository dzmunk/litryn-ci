#ifndef LITRYN_HYPHENATION_LIANG_H
#define LITRYN_HYPHENATION_LIANG_H
#include "hyphenation.h"
#include "litryn/vector.h"

/* The packs a host supplies, each read from its bytes the first time a hyphenating paragraph in
 * its language is composed (docs/TEXT_COMPOSITION.md "Packs on first use"). */
typedef struct litryn_hyphenation_liang_registry litryn_hyphenation_liang_registry;

/* What a language's pack is to the registry: not yet asked for, read, absent from the host's
 * release, or in it but not to be had (unreadable, unfetched or malformed). */
typedef enum litryn_hyphenation_liang_supply
{
    LITRYN_HYPHENATION_LIANG_UNASKED = 0,
    LITRYN_HYPHENATION_LIANG_LOADED,
    LITRYN_HYPHENATION_LIANG_ABSENT,
    LITRYN_HYPHENATION_LIANG_UNAVAILABLE
} litryn_hyphenation_liang_supply;

/* The host's loader, asked once per pack, by its file name (and again after a retry, below,
 * while the pack stays unavailable): a language's patterns are the tag the lookup below finds and
 * `.hyph`, a script's word list (line_dictionary.h) its stem and `.words`. It appends the file's
 * bytes to `bytes` (empty, of the registry's allocator) and says LOADED, or says ABSENT or
 * UNAVAILABLE and leaves them. A refusal other than LITRYN_OK fails the composition that asked and
 * records nothing, so the next asks again. Called synchronously during composition, so output never
 * depends on when it answers. */
typedef litryn_result (*litryn_hyphenation_liang_load_fn)(void *user, const char *file,
                                                          size_t length, litryn_vector *bytes,
                                                          litryn_hyphenation_liang_supply *out);

/* The release's pack for text in `language` (docs/TEXT_COMPOSITION.md "Language tags"): the
 * language table's row for the tag, else for the tag with its last subtag dropped (and a
 * single-letter subtag left before it), and so on (RFC 4647 section 3.4 lookup), compared without
 * regard to ASCII case. The pack's tag, static and NUL-terminated, or NULL when no row matches. */
const char *litryn_hyphenation_liang_pack(const char *language, size_t length);

litryn_result litryn_hyphenation_liang_registry_create(litryn_allocator,
                                                       litryn_hyphenation_liang_load_fn load,
                                                       void *user,
                                                       litryn_hyphenation_liang_registry **out);
void litryn_hyphenation_liang_registry_destroy(litryn_hyphenation_liang_registry *);
/* The state of the pack the language's lookup finds: LOADED once read, UNASKED when never asked
 * for, ABSENT when the lookup finds none. */
litryn_hyphenation_liang_supply
litryn_hyphenation_liang_registry_state(const litryn_hyphenation_liang_registry *,
                                        const char *language, size_t length);

/* A file the loader was asked for and what came of it. */
typedef struct litryn_hyphenation_liang_file
{
    const char *name; /* As it was asked for; kept until the next file is. */
    litryn_hyphenation_liang_supply state;
    const unsigned char *digest; /* LOADED: the SHA-256 it ends with, of all before; else NULL. */
} litryn_hyphenation_liang_file;

/* The file whose name follows file->name (NULL: the first) in the order of their bytes, so what a
 * composition asked for reads alike whichever text asked first: false after the last. A pack
 * forgotten below has not been asked for. */
bool litryn_hyphenation_liang_registry_next(const litryn_hyphenation_liang_registry *,
                                            litryn_hyphenation_liang_file *file);
/* Forgets every unavailable pack, so the next composition needing one asks the loader again (a
 * host that comes back online): true when one was forgotten, which advances the generation that
 * keys a paragraph's discovery. The generation stops at UINT32_MAX, after which nothing is
 * forgotten. */
bool litryn_hyphenation_liang_registry_retry(litryn_hyphenation_liang_registry *);
litryn_u32 litryn_hyphenation_liang_registry_generation(const litryn_hyphenation_liang_registry *);
/* The release's word list for a script's pack stem (litryn_linebreak_dictionaries.get, its user
 * the registry, NULL for none): read the first time a paragraph has a run of the script, then
 * kept; *out NULL when the release has none or it cannot be had. */
litryn_result litryn_hyphenation_liang_words(void *registry, const char *pack,
                                             const litryn_line_dictionary **out);

typedef struct litryn_hyphenation_liang_work
{
    litryn_u64 calls, unavailable, pack_spans, loads;
    litryn_u64 graphemes, words, symbols, transitions, overlays;
    litryn_u64 exception_lookups, exception_hits, candidates, peak_word;
} litryn_hyphenation_liang_work;

/* A document's exceptions (LANGUAGE §6 `hyphenate-exceptions`), each language's folded through
 * its pack the first time a word in it is matched. */
typedef struct litryn_hyphenation_liang_exceptions litryn_hyphenation_liang_exceptions;

/* A paragraph's word rules (LANGUAGE §6, CSS's hyphenate-limit-chars): a word of fewer than
 * min_word letters keeps whole, a break leaves at least `before` letters before it and `after`
 * after it (zero: the pack's own minima), and capitals_whole keeps a word whole whose first letter
 * is a capital. Zero throughout is the pack's own policy. */
typedef struct litryn_hyphenation_liang_rules
{
    litryn_u32 min_word, before, after;
    bool capitals_whole;
} litryn_hyphenation_liang_rules;

typedef struct litryn_hyphenation_liang_context
{
    litryn_allocator allocator;
    litryn_hyphenation_liang_registry *registry; /* Optional: NULL, every language has no pack. */
    litryn_hyphenation_liang_work work;          /* Caller-owned counters; zero before. */
    litryn_hyphenation_liang_rules rules;        /* Read by each call. */
    litryn_hyphenation_liang_exceptions *exceptions; /* Optional, borrowed; folds as it is used. */
} litryn_hyphenation_liang_context;

/* Copies a document's exceptions (litryn_publishing_view.hyphenate_exceptions: each language's
 * tag, then its words as written, each NUL-terminated, the list ended by an empty string). A
 * language's words apply to all text whose language finds the same pack (`de` and `de-CH` alike);
 * a language without a pack, and a word holding a letter its pack does not read, can never match
 * text; of words folding alike for one pack the first listed wins. A word's hyphens are its
 * only breaks, as with a pack's own exceptions, and the paragraph's rules still apply. One object
 * serves one registry. */
litryn_result litryn_hyphenation_liang_exceptions_create(litryn_allocator,
                                                         const unsigned char *canonical,
                                                         size_t length,
                                                         litryn_hyphenation_liang_exceptions **out);
void litryn_hyphenation_liang_exceptions_destroy(litryn_hyphenation_liang_exceptions *);

/* Direct generic provider callback. Uses only supplied stored EGC/scalar records.
 * Each word character is one scalar in one EGC with an explicit simple case map.
 * A one-scalar U+00AD EGC (not HardBreak) is transparent metadata, not a symbol.
 * Other unsupported EGCs terminate words. No normalization or display policy.
 * Word ranges span first through last real symbol, including internal SHY bytes;
 * each break maps to the next real symbol's original logical byte start.
 * Runtime word limit: UINT32_MAX-3 symbols, further limited by size_t/allocation.
 * Operation-local vectors use context allocator and are released before return.
 * Context counters/available commit only on callback success; generic discovery
 * retains its complete-report atomicity even if an earlier span succeeded. A pack read
 * during a call stays in the registry whatever the call's outcome. */
litryn_result litryn_hyphenation_liang_provide(void *user,
                                               const litryn_hyphenation_provider_request *request,
                                               litryn_hyphenation_emit_fn emit, void *sink,
                                               bool *available);
#endif
