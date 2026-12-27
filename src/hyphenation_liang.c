#include "hyphenation_liang.h"
#include "hyphenation_liang_languages.h"
#include "resource_digest.h"
#include <string.h>

typedef struct liang_node
{
    litryn_u32 first_edge, edge_count, first_weight, weight_count;
} liang_node;

typedef struct liang_mapping
{
    litryn_u32 scalar, symbol;
} liang_mapping;

typedef struct liang_exception
{
    litryn_u32 first_symbol, symbol_count, first_break, break_count;
} liang_exception;

/* One read pack. Symbols are alphabet positions from 1 (0 the word boundary); the trie is in
 * breadth-first order, so edge k (its symbol in `edges`) leads to node k + 1. */
typedef struct liang_pack
{
    litryn_u32 left_min, right_min, depth;
    litryn_vector nodes, edges, weights, exceptions, exception_words, exception_breaks, mapping;
    litryn_vector alphabet; /* Each symbol's own scalar, symbol 1 first. */
} liang_pack;

typedef struct registry_entry
{
    size_t name, length; /* The file's name in `names`, NUL-terminated, and its stem's length. */
    bool words;          /* A script's word list (.words), else a language's patterns (.hyph). */
    litryn_hyphenation_liang_supply state;
    unsigned char
        digest[32]; /* LOADED: the SHA-256 the file ends with, which its reader checked. */
    liang_pack *pack;
    litryn_line_dictionary *dictionary;
} registry_entry;

struct litryn_hyphenation_liang_registry
{
    litryn_allocator allocator;
    litryn_hyphenation_liang_load_fn load;
    void *user;
    litryn_vector entries, names;
    litryn_u32 generation;
};

typedef struct word_symbol
{
    litryn_u32 value, scalar;
    size_t logical_start, logical_end;
} word_symbol;

/* One document exception: its folded symbols and breaks (symbols before each) in the arrays. */
typedef struct document_exception
{
    litryn_u32 first_symbol, symbol_count, first_break, break_count;
} document_exception;

/* A registry entry's folded exceptions: entries[first, first + count), ordered by symbols. */
typedef struct folded_block
{
    size_t entry, first, count;
} folded_block;

struct litryn_hyphenation_liang_exceptions
{
    litryn_allocator allocator;
    const litryn_hyphenation_liang_registry *registry; /* The one it folds through, once known. */
    litryn_vector canonical, blocks, entries, symbols, breaks;
};

typedef struct matcher
{
    const liang_pack *pack;
    const folded_block *block;
    litryn_vector word, scores, folded;
    litryn_hyphenation_emit_fn emit;
    void *sink;
    litryn_hyphenation_liang_work work;
    litryn_hyphenation_liang_rules rules;
    const litryn_hyphenation_liang_exceptions *exceptions;
} matcher;

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
#define COUNT(field) \
    do \
    { \
        if (m->work.field == UINT64_MAX) \
            return LITRYN_ERROR_LIMIT; \
        ++m->work.field; \
    } while (0)

/* The pack format (docs/TEXT_COMPOSITION.md "Pack format"). */
static const unsigned char pack_magic[8] = {'L', 'T', 'R', 'N', 'H', 'Y', 'P', 'H'};
#define PACK_VERSION 1u
#define PACK_MINIMUM_LIMIT 64u

typedef struct reader
{
    const unsigned char *at, *end;
    bool bad;
} reader;

/* An unsigned LEB128 number of at most 32 bits, in its shortest form. */
static litryn_u32 next(reader *r)
{
    litryn_u32 value = 0;
    for (unsigned shift = 0; !r->bad; shift += 7)
    {
        if (r->at == r->end || shift > 28)
        {
            break;
        }
        const unsigned char byte = *r->at++;
        if ((shift == 28 && byte > 0x0f) || (shift && byte == 0))
        {
            break;
        }
        value |= (litryn_u32)(byte & 0x7f) << shift;
        if (!(byte & 0x80))
        {
            return value;
        }
    }
    r->bad = true;
    return 0;
}

/* A count of items each taking at least one more byte: never more than the bytes left. */
static litryn_u32 count(reader *r)
{
    const litryn_u32 n = next(r);
    if ((size_t)(r->end - r->at) < n)
    {
        r->bad = true;
        return 0;
    }
    return n;
}

static bool valid_scalar(litryn_u32 c)
{
    return c && c <= 0x10ffff && (c < 0xd800 || c > 0xdfff);
}

static void pack_destroy(litryn_allocator allocator, liang_pack *p)
{
    if (!p)
    {
        return;
    }
    litryn_vector_destroy(&p->alphabet);
    litryn_vector_destroy(&p->mapping);
    litryn_vector_destroy(&p->exception_breaks);
    litryn_vector_destroy(&p->exception_words);
    litryn_vector_destroy(&p->exceptions);
    litryn_vector_destroy(&p->weights);
    litryn_vector_destroy(&p->edges);
    litryn_vector_destroy(&p->nodes);
    litryn_deallocate(allocator, p, sizeof(*p), _Alignof(liang_pack));
}

/* Appends one u32 when the reader is still good. */
static litryn_result put(litryn_vector *v, litryn_u32 value)
{
    return litryn_vector_append(v, &value, 1);
}

/* Reads the pack's sections after its header into p; r->bad for malformed bytes. */
static litryn_result read_sections(reader *r, liang_pack *p)
{
    const litryn_u32 letters = count(r);
    if (r->bad || !letters)
    {
        r->bad = true;
        return LITRYN_OK;
    }
    litryn_vector *const alphabet = &p->alphabet;
    litryn_result s = litryn_vector_reserve_exact(alphabet, letters);
    litryn_u32 scalar = 0;
    for (litryn_u32 i = 0; i < letters && s == LITRYN_OK && !r->bad; ++i)
    {
        const litryn_u32 delta = next(r);
        r->bad = r->bad || !delta || delta > 0x10ffff - scalar || !valid_scalar(scalar + delta);
        scalar += delta;
        s = put(alphabet, scalar);
    }
    /* The case map, by ascending scalar, each alphabet letter mapping to itself. */
    const litryn_u32 mapped = count(r);
    scalar = 0;
    for (litryn_u32 i = 0; i < mapped && s == LITRYN_OK && !r->bad; ++i)
    {
        const litryn_u32 delta = next(r);
        const litryn_u32 symbol = next(r);
        r->bad = r->bad || !delta || delta > 0x10ffff - scalar || !valid_scalar(scalar + delta) ||
                 !symbol || symbol > letters;
        scalar += delta;
        const liang_mapping m = {scalar, symbol};
        s = r->bad ? s : litryn_vector_append(&p->mapping, &m, 1);
    }
    for (litryn_u32 i = 0, k = 0; i < letters && s == LITRYN_OK && !r->bad; ++i)
    {
        const litryn_u32 letter = ((const litryn_u32 *)alphabet->data)[i];
        const liang_mapping *m = p->mapping.data;
        while (k < p->mapping.length && m[k].scalar < letter)
        {
            ++k;
        }
        r->bad = k == p->mapping.length || m[k].scalar != letter || m[k].symbol != i + 1;
    }
    /* The trie: each node's edge count and whether a pattern ends there, then its edges'
     * symbols, then each ending node's weights, one per boundary of its pattern. */
    const litryn_u32 node_count = count(r);
    r->bad = r->bad || !node_count;
    s = s == LITRYN_OK && !r->bad ? litryn_vector_reserve_exact(&p->nodes, node_count) : s;
    litryn_u32 edge_count = 0;
    for (litryn_u32 i = 0; i < node_count && s == LITRYN_OK && !r->bad; ++i)
    {
        const litryn_u32 word = next(r);
        const litryn_u32 edges = word >> 1;
        /* Breadth-first: a node's children follow every earlier node's, and come after it. */
        r->bad = r->bad || edges > node_count - 1 - edge_count || (edges && edge_count < i) ||
                 (!edges && !(word & 1)) || (i == 0 && (word & 1));
        const liang_node n = {
            .first_edge = edge_count, .edge_count = edges, .weight_count = word & 1};
        edge_count += edges;
        s = r->bad ? s : litryn_vector_append(&p->nodes, &n, 1);
    }
    r->bad = r->bad || edge_count != node_count - 1;
    if (s != LITRYN_OK || r->bad)
    {
        return s;
    }
    TRY(litryn_vector_reserve_exact(&p->edges, edge_count));
    liang_node *nodes = p->nodes.data;
    for (litryn_u32 i = 0; i < node_count && !r->bad; ++i)
    {
        litryn_u32 previous = 0;
        for (litryn_u32 k = 0; k < nodes[i].edge_count && !r->bad; ++k)
        {
            const litryn_u32 symbol = next(r);
            r->bad = r->bad || symbol > letters || (k && symbol <= previous);
            previous = symbol;
            TRY(put(&p->edges, symbol));
        }
    }
    /* Depths (held in first_weight until each node's weights are placed); children come after
     * their parent, so a node's depth is known before it is reached. */
    size_t weights = 0;
    nodes[0].first_weight = 0;
    for (litryn_u32 i = 0; i < node_count && !r->bad; ++i)
    {
        const litryn_u32 depth = nodes[i].first_weight;
        for (litryn_u32 k = 0; k < nodes[i].edge_count; ++k)
        {
            nodes[nodes[i].first_edge + k + 1].first_weight = depth + 1;
        }
        if (depth > p->depth)
        {
            p->depth = depth;
        }
        nodes[i].weight_count = nodes[i].weight_count ? depth + 1 : 0;
        if (nodes[i].weight_count > SIZE_MAX - weights || weights > UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        nodes[i].first_weight = (litryn_u32)weights;
        weights += nodes[i].weight_count;
    }
    if (r->bad || weights > (size_t)(r->end - r->at) || weights > UINT32_MAX)
    {
        r->bad = true;
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve_exact(&p->weights, weights));
    TRY(litryn_vector_append(&p->weights, r->at, weights));
    for (size_t i = 0; i < weights; ++i)
    {
        r->bad = r->bad || r->at[i] > 9;
    }
    r->at += weights;
    /* Exceptions: each word's symbols, then its breaks (letters before each), words ascending. */
    const litryn_u32 exceptions = count(r);
    for (litryn_u32 i = 0; i < exceptions && !r->bad; ++i)
    {
        const litryn_u32 length = count(r);
        liang_exception e = {.first_symbol = (litryn_u32)p->exception_words.length,
                             .symbol_count = length,
                             .first_break = (litryn_u32)p->exception_breaks.length};
        r->bad = r->bad || !length || p->exception_words.length > UINT32_MAX - length;
        for (litryn_u32 k = 0; k < length && !r->bad; ++k)
        {
            const litryn_u32 symbol = next(r);
            r->bad = r->bad || !symbol || symbol > letters;
            TRY(put(&p->exception_words, symbol));
        }
        e.break_count = count(r);
        r->bad = r->bad || (length && e.break_count > length - 1);
        litryn_u32 previous = 0;
        for (litryn_u32 k = 0; k < e.break_count && !r->bad; ++k)
        {
            const litryn_u32 at = next(r);
            r->bad = r->bad || at <= previous || at >= length;
            previous = at;
            TRY(put(&p->exception_breaks, at));
        }
        if (i && !r->bad)
        {
            /* Strictly after the word before it, a prefix first. */
            const liang_exception *before = (const liang_exception *)p->exceptions.data + i - 1;
            const litryn_u32 *words = p->exception_words.data;
            int order = 0;
            for (litryn_u32 k = 0; !order && k < before->symbol_count && k < length; ++k)
            {
                const litryn_u32 a = words[before->first_symbol + k];
                const litryn_u32 b = words[e.first_symbol + k];
                order = a < b ? -1 : a > b ? 1 : 0;
            }
            r->bad = order > 0 || (!order && before->symbol_count >= length);
        }
        if (!r->bad)
        {
            TRY(litryn_vector_append(&p->exceptions, &e, 1));
        }
    }
    r->bad = r->bad || r->at != r->end;
    return LITRYN_OK;
}

/* Reads a pack file for `language`: *out NULL when its bytes are not a whole, undamaged pack
 * of this format for exactly that language. */
static litryn_result read_pack(litryn_allocator allocator, const unsigned char *bytes,
                               size_t length, const char *language, size_t language_length,
                               liang_pack **out)
{
    *out = NULL;
    unsigned char digest[32];
    if (length < sizeof(pack_magic) + 32 || memcmp(bytes, pack_magic, sizeof(pack_magic)) ||
        litryn_resource_digest(bytes, length - 32, digest) != LITRYN_OK ||
        memcmp(digest, bytes + length - 32, 32))
    {
        return LITRYN_OK;
    }
    reader r = {.at = bytes + sizeof(pack_magic), .end = bytes + length - 32};
    if (next(&r) != PACK_VERSION)
    {
        return LITRYN_OK;
    }
    const litryn_u32 tag = count(&r);
    if (r.bad || tag != language_length || memcmp(r.at, language, tag))
    {
        return LITRYN_OK;
    }
    r.at += tag;
    const litryn_u32 licence = count(&r);
    for (litryn_u32 i = 0; i < licence && !r.bad; ++i)
    {
        r.bad = r.at[i] < 0x20 || r.at[i] > 0x7e;
    }
    r.at += r.bad ? 0 : licence;
    liang_pack *p = NULL;
    TRY(litryn_allocate(allocator, sizeof(*p), _Alignof(liang_pack), (void **)&p));
    memset(p, 0, sizeof(*p));
    p->left_min = next(&r);
    p->right_min = next(&r);
    r.bad = r.bad || !licence || !p->left_min || !p->right_min ||
            p->left_min > PACK_MINIMUM_LIMIT || p->right_min > PACK_MINIMUM_LIMIT;
    litryn_result s =
        litryn_vector_init(&p->nodes, allocator, sizeof(liang_node), _Alignof(liang_node));
    litryn_vector *const u32s[] = {&p->edges, &p->exception_words, &p->exception_breaks,
                                   &p->alphabet};
    for (size_t i = 0; i < 4 && s == LITRYN_OK; ++i)
    {
        s = litryn_vector_init(u32s[i], allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
    }
    s = s == LITRYN_OK ? litryn_vector_init(&p->weights, allocator, 1, 1) : s;
    s = s == LITRYN_OK ? litryn_vector_init(&p->exceptions, allocator, sizeof(liang_exception),
                                            _Alignof(liang_exception))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&p->mapping, allocator, sizeof(liang_mapping),
                                            _Alignof(liang_mapping))
                       : s;
    s = s == LITRYN_OK && !r.bad ? read_sections(&r, p) : s;
    if (s != LITRYN_OK || r.bad)
    {
        pack_destroy(allocator, p);
        return s;
    }
    *out = p;
    return LITRYN_OK;
}

/* The table row whose tag is language[0, length) without regard to ASCII case, or NULL. */
static const char *language_row(const char *language, size_t length)
{
    size_t lo = 0, hi = sizeof(liang_languages) / sizeof(*liang_languages);
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const char *tag = liang_languages[mid].tag;
        int order = 0;
        size_t i = 0;
        for (; !order && i < length && tag[i]; ++i)
        {
            const unsigned char c = (unsigned char)language[i];
            order = (int)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) - (int)(unsigned char)tag[i];
        }
        order = order ? order : (int)(i < length) - (int)(tag[i] != 0);
        if (!order)
        {
            return liang_languages[mid].pack;
        }
        if (order < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1;
        }
    }
    return NULL;
}

const char *litryn_hyphenation_liang_pack(const char *language, size_t length)
{
    if (!language)
    {
        return NULL;
    }
    while (length)
    {
        const char *pack = language_row(language, length);
        if (pack)
        {
            return pack;
        }
        /* The last subtag goes, and a single-letter subtag left before it. */
        while (length && language[length - 1] != '-')
        {
            --length;
        }
        length -= length != 0;
        if (length >= 2 && language[length - 2] == '-')
        {
            length -= 2;
        }
    }
    return NULL;
}

litryn_result litryn_hyphenation_liang_registry_create(litryn_allocator allocator,
                                                       litryn_hyphenation_liang_load_fn load,
                                                       void *user,
                                                       litryn_hyphenation_liang_registry **out)
{
    if (!out || !load || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    litryn_hyphenation_liang_registry *g = NULL;
    TRY(litryn_allocate(allocator, sizeof(*g), _Alignof(litryn_hyphenation_liang_registry),
                        (void **)&g));
    *g = (litryn_hyphenation_liang_registry){.allocator = allocator, .load = load, .user = user};
    litryn_result s = litryn_vector_init(&g->entries, allocator, sizeof(registry_entry),
                                         _Alignof(registry_entry));
    s = s == LITRYN_OK ? litryn_vector_init(&g->names, allocator, 1, 1) : s;
    if (s != LITRYN_OK)
    {
        litryn_hyphenation_liang_registry_destroy(g);
        return s;
    }
    *out = g;
    return LITRYN_OK;
}

void litryn_hyphenation_liang_registry_destroy(litryn_hyphenation_liang_registry *g)
{
    if (!g)
    {
        return;
    }
    registry_entry *entries = g->entries.data;
    for (size_t i = 0; i < g->entries.length; ++i)
    {
        pack_destroy(g->allocator, entries[i].pack);
        litryn_line_dictionary_destroy(entries[i].dictionary);
    }
    litryn_vector_destroy(&g->names);
    litryn_vector_destroy(&g->entries);
    litryn_deallocate(g->allocator, g, sizeof(*g), _Alignof(litryn_hyphenation_liang_registry));
}

static size_t entry_of(const litryn_hyphenation_liang_registry *g, const char *language,
                       size_t length, bool words)
{
    const registry_entry *entries = g->entries.data;
    const char *names = g->names.data;
    for (size_t i = 0; i < g->entries.length; ++i)
    {
        if (entries[i].length == length && entries[i].words == words &&
            !memcmp(names + entries[i].name, language, length))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

litryn_hyphenation_liang_supply
litryn_hyphenation_liang_registry_state(const litryn_hyphenation_liang_registry *g,
                                        const char *language, size_t length)
{
    const char *pack = litryn_hyphenation_liang_pack(language, length);
    if (!g || !pack)
    {
        return g ? LITRYN_HYPHENATION_LIANG_ABSENT : LITRYN_HYPHENATION_LIANG_UNASKED;
    }
    const size_t at = entry_of(g, pack, strlen(pack), false);
    return at == SIZE_MAX ? LITRYN_HYPHENATION_LIANG_UNASKED
                          : ((const registry_entry *)g->entries.data)[at].state;
}

bool litryn_hyphenation_liang_registry_next(const litryn_hyphenation_liang_registry *g,
                                            litryn_hyphenation_liang_file *file)
{
    const registry_entry *next = NULL;
    const char *names = g ? g->names.data : NULL;
    for (size_t i = 0; g && i < g->entries.length; ++i)
    {
        const registry_entry *e = (const registry_entry *)g->entries.data + i;
        if (e->state != LITRYN_HYPHENATION_LIANG_UNASKED &&
            (!file->name || strcmp(names + e->name, file->name) > 0) &&
            (!next || strcmp(names + e->name, names + next->name) < 0))
        {
            next = e;
        }
    }
    if (next)
    {
        *file = (litryn_hyphenation_liang_file){
            .name = names + next->name,
            .state = next->state,
            .digest = next->state == LITRYN_HYPHENATION_LIANG_LOADED ? next->digest : NULL};
    }
    return next != NULL;
}

bool litryn_hyphenation_liang_registry_retry(litryn_hyphenation_liang_registry *g)
{
    if (!g || g->generation == UINT32_MAX)
    {
        return false;
    }
    bool forgot = false;
    registry_entry *entries = g->entries.data;
    for (size_t i = 0; i < g->entries.length; ++i)
    {
        if (entries[i].state == LITRYN_HYPHENATION_LIANG_UNAVAILABLE)
        {
            entries[i].state = LITRYN_HYPHENATION_LIANG_UNASKED;
            forgot = true;
        }
    }
    g->generation += forgot;
    return forgot;
}

litryn_u32 litryn_hyphenation_liang_registry_generation(const litryn_hyphenation_liang_registry *g)
{
    return g ? g->generation : 0;
}

/* The pack's entry, asking the loader for its file (the stem, then `.words` for a script's word
 * list or `.hyph` for a language's patterns) when it has not been asked (or was forgotten);
 * `asked` when it was. */
static litryn_result supply(litryn_hyphenation_liang_registry *g, const char *language,
                            size_t length, bool words, size_t *out, bool *asked)
{
    *asked = false;
    const char *suffix = words ? ".words" : ".hyph";
    size_t at = entry_of(g, language, length, words);
    if (at == SIZE_MAX)
    {
        const registry_entry fresh = {.name = g->names.length, .length = length, .words = words};
        litryn_result s = litryn_vector_append(&g->names, language, length);
        s = s == LITRYN_OK ? litryn_vector_append(&g->names, suffix, strlen(suffix) + 1) : s;
        s = s == LITRYN_OK ? litryn_vector_append(&g->entries, &fresh, 1) : s;
        if (s != LITRYN_OK)
        {
            g->names.length = fresh.name;
            return s;
        }
        at = g->entries.length - 1;
    }
    *out = at;
    registry_entry *e = (registry_entry *)g->entries.data + at;
    if (e->state != LITRYN_HYPHENATION_LIANG_UNASKED)
    {
        return LITRYN_OK;
    }
    *asked = true;
    const char *file = (const char *)g->names.data + e->name;
    litryn_vector bytes;
    TRY(litryn_vector_init(&bytes, g->allocator, 1, 1));
    litryn_hyphenation_liang_supply answer = LITRYN_HYPHENATION_LIANG_UNASKED;
    litryn_result s = g->load(g->user, file, length + strlen(suffix), &bytes, &answer);
    liang_pack *pack = NULL;
    litryn_line_dictionary *dictionary = NULL;
    if (s == LITRYN_OK && answer == LITRYN_HYPHENATION_LIANG_LOADED)
    {
        s = words ? litryn_line_dictionary_read(g->allocator, bytes.data, bytes.length, language,
                                                length, &dictionary)
                  : read_pack(g->allocator, bytes.data, bytes.length, language, length, &pack);
        answer = pack || dictionary ? answer : LITRYN_HYPHENATION_LIANG_UNAVAILABLE;
    }
    unsigned char digest[32] = {0};
    if (pack || dictionary)
    {
        memcpy(digest, (const unsigned char *)bytes.data + bytes.length - 32, 32);
    }
    litryn_vector_destroy(&bytes);
    if (s == LITRYN_OK && answer != LITRYN_HYPHENATION_LIANG_LOADED &&
        answer != LITRYN_HYPHENATION_LIANG_ABSENT && answer != LITRYN_HYPHENATION_LIANG_UNAVAILABLE)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s != LITRYN_OK)
    {
        pack_destroy(g->allocator, pack);
        litryn_line_dictionary_destroy(dictionary);
        return s;
    }
    e = (registry_entry *)g->entries.data + at;
    e->state = answer;
    memcpy(e->digest, digest, sizeof(digest));
    e->pack = pack;
    e->dictionary = dictionary;
    return LITRYN_OK;
}

litryn_result litryn_hyphenation_liang_words(void *registry, const char *pack,
                                             const litryn_line_dictionary **out)
{
    litryn_hyphenation_liang_registry *g = registry;
    if (!pack || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (!g)
    {
        return LITRYN_OK;
    }
    size_t at = 0;
    bool asked = false;
    TRY(supply(g, pack, strlen(pack), true, &at, &asked));
    *out = ((const registry_entry *)g->entries.data)[at].dictionary;
    return LITRYN_OK;
}

static litryn_u32 map(const liang_pack *p, litryn_u32 scalar)
{
    const liang_mapping *mapping = p->mapping.data;
    size_t lo = 0;
    size_t hi = p->mapping.length;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (mapping[mid].scalar == scalar)
        {
            return mapping[mid].symbol;
        }
        if (mapping[mid].scalar < scalar)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return 0;
}

static litryn_u32 child(const liang_pack *p, litryn_u32 node, litryn_u32 symbol)
{
    const liang_node *n = (const liang_node *)p->nodes.data + node;
    const litryn_u32 *edges = p->edges.data;
    size_t lo = n->first_edge;
    size_t hi = lo + n->edge_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (edges[mid] == symbol)
        {
            return (litryn_u32)mid + 1;
        }
        if (edges[mid] < symbol)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return UINT32_MAX;
}

static const liang_exception *exception(matcher *m)
{
    const liang_pack *p = m->pack;
    const word_symbol *word = m->word.data;
    const liang_exception *exceptions = p->exceptions.data;
    const litryn_u32 *words = p->exception_words.data;
    size_t lo = 0;
    size_t hi = p->exceptions.length;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        const liang_exception *e = &exceptions[mid];
        size_t count = m->word.length < e->symbol_count ? m->word.length : e->symbol_count;
        int order = 0;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_u32 c = words[e->first_symbol + i];
            if (word[i].value != c)
            {
                order = word[i].value < c ? -1 : 1;
                break;
            }
        }
        if (!order)
        {
            order = m->word.length < e->symbol_count   ? -1
                    : m->word.length > e->symbol_count ? 1
                                                       : 0;
        }
        if (!order)
        {
            return e;
        }
        if (order < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1;
        }
    }
    return NULL;
}

/* Orders a folded word against a document exception's symbols. */
static int document_order(const litryn_hyphenation_liang_exceptions *x, const document_exception *e,
                          const litryn_u32 *word, size_t count)
{
    const litryn_u32 *symbols = (const litryn_u32 *)x->symbols.data + e->first_symbol;
    const size_t shorter = count < e->symbol_count ? count : e->symbol_count;
    for (size_t i = 0; i < shorter; ++i)
    {
        if (word[i] != symbols[i])
        {
            return word[i] < symbols[i] ? -1 : 1;
        }
    }
    return count < e->symbol_count ? -1 : count > e->symbol_count ? 1 : 0;
}

/* The document's exception for the matcher's word, in its pack's folded block, or NULL. */
static const document_exception *document_exception_of(matcher *m, litryn_vector *folded)
{
    const litryn_hyphenation_liang_exceptions *x = m->exceptions;
    const folded_block *b = m->block;
    if (!x || !b || !b->count)
    {
        return NULL;
    }
    const litryn_u32 *symbols = folded->data;
    const document_exception *entries = (const document_exception *)x->entries.data + b->first;
    size_t lo = 0;
    size_t hi = b->count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const document_exception *e = &entries[mid];
        const int order = document_order(x, e, symbols, m->word.length);
        if (!order)
        {
            return e;
        }
        if (order < 0)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1;
        }
    }
    return NULL;
}

/* A capital (Unicode Lu or Lt): a scalar the case map folds to another letter of the alphabet,
 * which tools/compile_hyphenation.py checks are exactly the alphabet's letters' capitals. */
static bool capital(const liang_pack *p, const word_symbol *letter)
{
    return ((const litryn_u32 *)p->alphabet.data)[letter->value - 1] != letter->scalar;
}

static litryn_result match(matcher *m)
{
    size_t count = m->word.length;
    if (!count)
    {
        return LITRYN_OK;
    }
    COUNT(words);
    if (count > m->work.peak_word)
    {
        m->work.peak_word = count;
    }
    const liang_pack *p = m->pack;
    const size_t left = m->rules.before ? m->rules.before : p->left_min;
    const size_t right = m->rules.after ? m->rules.after : p->right_min;
    const word_symbol *word = m->word.data;
    if (count < left || count - left < right || count < m->rules.min_word ||
        (m->rules.capitals_whole && capital(p, &word[0])))
    {
        return LITRYN_OK;
    }
    /* Scores correspond to boundaries in sentinel + word + sentinel. */
    TRY(litryn_vector_reserve(&m->scores, count + 3));
    unsigned char *scores = m->scores.data;
    memset(scores, 0, count + 3);
    const document_exception *d = NULL;
    if (m->exceptions && m->exceptions->entries.length)
    {
        /* The word's symbols alone, laid out as the exceptions hold theirs. */
        TRY(litryn_vector_reserve(&m->folded, count));
        for (size_t i = 0; i < count; ++i)
        {
            ((litryn_u32 *)m->folded.data)[i] = word[i].value;
        }
        m->folded.length = count;
        d = document_exception_of(m, &m->folded);
    }
    COUNT(exception_lookups);
    const liang_exception *e = d ? NULL : exception(m);
    if (d)
    {
        COUNT(exception_hits);
        const litryn_u32 *breaks = (const litryn_u32 *)m->exceptions->breaks.data + d->first_break;
        for (size_t i = 0; i < d->break_count; ++i)
        {
            scores[breaks[i] + 1] = 1;
        }
    }
    else if (e)
    {
        COUNT(exception_hits);
        for (size_t i = 0; i < e->break_count; ++i)
        {
            scores[((const litryn_u32 *)p->exception_breaks.data)[e->first_break + i] + 1] = 1;
        }
    }
    else
    {
        for (size_t start = 0; start < count + 2; ++start)
        {
            litryn_u32 node = 0;
            for (size_t at = start; at < count + 2 && at - start < p->depth; ++at)
            {
                litryn_u32 symbol = at == 0 || at == count + 1 ? 0 : word[at - 1].value;
                COUNT(transitions);
                node = child(p, node, symbol);
                if (node == UINT32_MAX)
                {
                    break;
                }
                const liang_node *n = (const liang_node *)p->nodes.data + node;
                if (n->weight_count)
                {
                    COUNT(overlays);
                }
                for (size_t i = 0; i < n->weight_count; ++i)
                {
                    unsigned char weight =
                        ((const unsigned char *)p->weights.data)[n->first_weight + i];
                    if (weight > scores[start + i])
                    {
                        scores[start + i] = weight;
                    }
                }
            }
        }
    }
    for (size_t i = left; i <= count - right; ++i)
    {
        if (scores[i + 1] & 1)
        {
            TRY(m->emit(m->sink, word[0].logical_start,
                        word[count - 1].logical_end - word[0].logical_start,
                        word[i].logical_start));
            COUNT(candidates);
        }
    }
    return LITRYN_OK;
}

static litryn_result scan(matcher *m, const litryn_hyphenation_provider_request *q)
{
    const litryn_typesetting_view *v = q->typesetting;
    size_t end = q->first_grapheme + q->grapheme_count;
    size_t byte = q->logical_start;
    for (size_t i = q->first_grapheme; i < end; ++i)
    {
        const litryn_typesetting_grapheme g_value = litryn_typesetting_grapheme_at(v, i);
        const litryn_typesetting_grapheme *g = &g_value;
        if (g->logical_start != byte ||
            g->logical_length > q->logical_start + q->logical_length - byte ||
            g->first_scalar < q->first_scalar ||
            g->first_scalar > q->first_scalar + q->scalar_count || !g->scalar_count ||
            g->scalar_count > q->first_scalar + q->scalar_count - g->first_scalar)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        byte += g->logical_length;
        COUNT(graphemes);
        /* Authored SHY is orthographic metadata, not a word edge or symbol.
         * The next real symbol retains its byte start after any SHYs, so a
         * matching break maps to the authored boundary without copied text. */
        if (g->scalar_count == 1 && !g->hard_break &&
            litryn_typesetting_scalar_at(v, g->first_scalar).value == 0x00ad)
        {
            continue;
        }
        litryn_u32 symbol =
            g->scalar_count == 1 && !g->hard_break
                ? map(m->pack, litryn_typesetting_scalar_at(v, g->first_scalar).value)
                : 0;
        if (!symbol)
        {
            TRY(match(m));
            litryn_vector_clear(&m->word);
        }
        else
        {
            if (m->word.length >= UINT32_MAX - 3 || m->word.length >= SIZE_MAX - 3)
            {
                return LITRYN_ERROR_LIMIT;
            }
            word_symbol value = {.value = symbol,
                                 .scalar = litryn_typesetting_scalar_at(v, g->first_scalar).value,
                                 .logical_start = g->logical_start,
                                 .logical_end = byte};
            TRY(litryn_vector_append(&m->word, &value, 1));
            COUNT(symbols);
        }
    }
    if (byte != q->logical_start + q->logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return match(m);
}

static litryn_result fold_block(litryn_hyphenation_liang_exceptions *x,
                                const litryn_hyphenation_liang_registry *registry, size_t entry,
                                const liang_pack *pack, const char *tag, const folded_block **out);

litryn_result litryn_hyphenation_liang_provide(void *user,
                                               const litryn_hyphenation_provider_request *request,
                                               litryn_hyphenation_emit_fn emit, void *sink,
                                               bool *available)
{
    const litryn_hyphenation_provider_request *q = request;
    litryn_hyphenation_liang_context *context = user;
    if (!context || !litryn_allocator_is_valid(context->allocator) || !q || !q->typesetting ||
        !emit || !available || (!q->language && q->language_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_view *v = q->typesetting;
    if (q->first_grapheme > v->grapheme_count ||
        q->grapheme_count > v->grapheme_count - q->first_grapheme ||
        q->first_scalar > v->scalar_count || q->scalar_count > v->scalar_count - q->first_scalar ||
        ((q->grapheme_count || q->scalar_count) && !v->piece_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (q->grapheme_count)
    {
        /* The span is its graphemes'. */
        const litryn_typesetting_grapheme first =
            litryn_typesetting_grapheme_at(v, q->first_grapheme);
        const litryn_typesetting_grapheme last =
            litryn_typesetting_grapheme_at(v, q->first_grapheme + q->grapheme_count - 1);
        if (q->logical_start != first.logical_start ||
            q->logical_length != last.logical_start + last.logical_length - first.logical_start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_hyphenation_liang_exceptions *const x = context->exceptions;
    if (x && x->registry && x->registry != context->registry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    matcher state = {.emit = emit, .sink = sink, .work = context->work, .rules = context->rules};
    matcher *m = &state;
    COUNT(calls);
    size_t entry = SIZE_MAX;
    const char *pack = litryn_hyphenation_liang_pack(q->language, q->language_length);
    if (context->registry && pack)
    {
        bool asked = false;
        TRY(supply(context->registry, pack, strlen(pack), false, &entry, &asked));
        if (asked)
        {
            COUNT(loads);
        }
        const registry_entry *e = (const registry_entry *)context->registry->entries.data + entry;
        m->pack = e->state == LITRYN_HYPHENATION_LIANG_LOADED ? e->pack : NULL;
    }
    if (!m->pack)
    {
        COUNT(unavailable);
        context->work = m->work;
        *available = false;
        return LITRYN_OK;
    }
    COUNT(pack_spans);
    if (x)
    {
        TRY(fold_block(x, context->registry, entry, m->pack, pack, &m->block));
        m->exceptions = x;
    }
    litryn_result status = litryn_vector_init(&m->word, context->allocator, sizeof(word_symbol),
                                              _Alignof(word_symbol));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&m->scores, context->allocator, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&m->folded, context->allocator, sizeof(litryn_u32),
                                    _Alignof(litryn_u32));
    }
    if (status == LITRYN_OK)
    {
        status = scan(m, q);
    }
    litryn_vector_destroy(&m->folded);
    litryn_vector_destroy(&m->scores);
    litryn_vector_destroy(&m->word);
    if (status == LITRYN_OK)
    {
        context->work = m->work;
        *available = true;
    }
    return status;
}

/* Folds one word as written (hyphens between its letters) through pack p: its symbols and the
 * symbol counts before each hyphen; false when a letter is none the pack reads. */
static litryn_result fold(const liang_pack *p, const unsigned char *word, size_t length,
                          litryn_vector *symbols, litryn_vector *breaks, bool *read)
{
    *read = true;
    litryn_u32 count = 0;
    for (size_t i = 0; i < length;)
    {
        if (word[i] == '-')
        {
            TRY(litryn_vector_append(breaks, &count, 1));
            ++i;
            continue;
        }
        /* UTF-8 the graph decoded and checked; a scalar of 1 to 4 bytes. */
        const unsigned char lead = word[i];
        const size_t bytes = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        if (bytes > length - i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_u32 scalar = bytes == 1 ? lead : (litryn_u32)(lead & (0x7f >> bytes));
        for (size_t k = 1; k < bytes; ++k)
        {
            scalar = scalar << 6 | (litryn_u32)(word[i + k] & 0x3f);
        }
        i += bytes;
        const litryn_u32 symbol = map(p, scalar);
        if (!symbol)
        {
            *read = false;
            return LITRYN_OK;
        }
        TRY(litryn_vector_append(symbols, &symbol, 1));
        ++count;
    }
    return LITRYN_OK;
}

static int entry_order(const litryn_hyphenation_liang_exceptions *x, const document_exception *a,
                       const document_exception *b)
{
    return document_order(x, b, (const litryn_u32 *)x->symbols.data + a->first_symbol,
                          a->symbol_count);
}

/* Folds the words the document lists for every language whose lookup finds the pack `tag`
 * through that pack, the first time a word hyphenated with it is matched: one block of the
 * entries, ordered by symbols, the first listed of words folding alike kept. A pack no listed
 * language finds has an empty block. */
static litryn_result fold_block(litryn_hyphenation_liang_exceptions *x,
                                const litryn_hyphenation_liang_registry *registry, size_t entry,
                                const liang_pack *pack, const char *tag, const folded_block **out)
{
    const folded_block *blocks = x->blocks.data;
    for (size_t i = 0; i < x->blocks.length; ++i)
    {
        if (blocks[i].entry == entry)
        {
            *out = &blocks[i];
            return LITRYN_OK;
        }
    }
    folded_block b = {.entry = entry, .first = x->entries.length};
    const unsigned char *canonical = x->canonical.data;
    const size_t symbols_before = x->symbols.length;
    const size_t breaks_before = x->breaks.length;
    litryn_result s = LITRYN_OK;
    /* The canonical list, checked when it was made: a tag, its words, an empty string. */
    for (size_t at = 0; at < x->canonical.length && s == LITRYN_OK;)
    {
        const size_t length = strlen((const char *)canonical + at);
        const char *found = litryn_hyphenation_liang_pack((const char *)canonical + at, length);
        const bool listed = found && !strcmp(found, tag);
        at += length + 1;
        for (size_t bytes; (bytes = strlen((const char *)canonical + at)) != 0 && s == LITRYN_OK;
             at += bytes + 1)
        {
            if (!listed)
            {
                continue;
            }
            document_exception e = {.first_symbol = (litryn_u32)x->symbols.length,
                                    .first_break = (litryn_u32)x->breaks.length};
            bool read = false;
            s = fold(pack, canonical + at, bytes, &x->symbols, &x->breaks, &read);
            e.symbol_count = (litryn_u32)(x->symbols.length - e.first_symbol);
            e.break_count = (litryn_u32)(x->breaks.length - e.first_break);
            if (s == LITRYN_OK && read && x->symbols.length <= UINT32_MAX &&
                x->breaks.length <= UINT32_MAX)
            {
                s = litryn_vector_append(&x->entries, &e, 1);
            }
            else
            {
                /* Its symbols stay unreferenced in the arrays. */
                x->breaks.length = e.first_break;
            }
        }
        ++at;
    }
    b.count = x->entries.length - b.first;
    if (s == LITRYN_OK && b.count > 1)
    {
        /* Insertion order by symbols, stable, so the first listed of words folding alike stands
         * first; then later equals are dropped. Lists are short. */
        document_exception *entries = (document_exception *)x->entries.data + b.first;
        for (size_t i = 1; i < b.count; ++i)
        {
            const document_exception e = entries[i];
            size_t j = i;
            while (j && entry_order(x, &entries[j - 1], &e) > 0)
            {
                entries[j] = entries[j - 1];
                --j;
            }
            entries[j] = e;
        }
        size_t kept = 1;
        for (size_t i = 1; i < b.count; ++i)
        {
            if (entry_order(x, &entries[kept - 1], &entries[i]))
            {
                entries[kept++] = entries[i];
            }
        }
        b.count = kept;
        x->entries.length = b.first + kept;
    }
    s = s == LITRYN_OK ? litryn_vector_append(&x->blocks, &b, 1) : s;
    if (s != LITRYN_OK)
    {
        /* Unobservable: the next match folds this language again. */
        x->entries.length = b.first;
        x->symbols.length = symbols_before;
        x->breaks.length = breaks_before;
        return s;
    }
    x->registry = registry;
    *out = (const folded_block *)x->blocks.data + x->blocks.length - 1;
    return LITRYN_OK;
}

litryn_result litryn_hyphenation_liang_exceptions_create(litryn_allocator allocator,
                                                         const unsigned char *canonical,
                                                         size_t length,
                                                         litryn_hyphenation_liang_exceptions **out)
{
    if (!out || (!canonical && length) || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    /* Each language: its tag, its words, then an empty string, every one NUL-terminated. */
    for (size_t at = 0; at < length;)
    {
        const unsigned char *end = memchr(canonical + at, 0, length - at);
        if (!end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at = (size_t)(end - canonical) + 1;
        for (bool more = true; more;)
        {
            end = at < length ? memchr(canonical + at, 0, length - at) : NULL;
            if (!end)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            more = end != canonical + at;
            at = (size_t)(end - canonical) + 1;
        }
    }
    litryn_hyphenation_liang_exceptions *x = NULL;
    TRY(litryn_allocate(allocator, sizeof(*x), _Alignof(litryn_hyphenation_liang_exceptions),
                        (void **)&x));
    memset(x, 0, sizeof(*x));
    x->allocator = allocator;
    litryn_result s = litryn_vector_init(&x->entries, allocator, sizeof(document_exception),
                                         _Alignof(document_exception));
    s = s == LITRYN_OK ? litryn_vector_init(&x->blocks, allocator, sizeof(folded_block),
                                            _Alignof(folded_block))
                       : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&x->symbols, allocator, sizeof(litryn_u32), _Alignof(litryn_u32))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&x->breaks, allocator, sizeof(litryn_u32), _Alignof(litryn_u32))
            : s;
    s = s == LITRYN_OK ? litryn_vector_init(&x->canonical, allocator, 1, 1) : s;
    s = s == LITRYN_OK ? litryn_vector_append(&x->canonical, canonical, length) : s;
    if (s != LITRYN_OK)
    {
        litryn_hyphenation_liang_exceptions_destroy(x);
        return s;
    }
    *out = x;
    return LITRYN_OK;
}

void litryn_hyphenation_liang_exceptions_destroy(litryn_hyphenation_liang_exceptions *x)
{
    if (!x)
    {
        return;
    }
    litryn_vector_destroy(&x->canonical);
    litryn_vector_destroy(&x->breaks);
    litryn_vector_destroy(&x->symbols);
    litryn_vector_destroy(&x->blocks);
    litryn_vector_destroy(&x->entries);
    litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_hyphenation_liang_exceptions));
}
