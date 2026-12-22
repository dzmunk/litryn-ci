/* The index's exact records read by the incremental driver, and the changes
 * between two such readings. Locations are supplied by the current graph. */
#include "semantic_index.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result put_bytes(litryn_vector *out, const void *bytes, size_t length)
{
    return litryn_vector_append(out, bytes, length);
}

static litryn_result put_word(litryn_vector *out, litryn_u64 word)
{
    return put_bytes(out, &word, sizeof(word));
}

static litryn_result put_text(litryn_vector *out, const char *text)
{
    text = text ? text : "";
    return put_bytes(out, text, strlen(text) + 1);
}

/* What a reader reads of entry `i`: all but where it is written, its place among the entries
 * included. */
static litryn_result entry_reading(const litryn_semantic_index *x, size_t i, litryn_vector *out)
{
    const litryn_semantic_entry *e = (const litryn_semantic_entry *)x->entries.data + i;
    const litryn_u64 words[] = {i,
                                e->kind,
                                e->story,
                                e->level,
                                (litryn_u64)e->numbered | (litryn_u64)e->reading << 1 |
                                    (litryn_u64)e->listed << 2 | (litryn_u64)e->non_printing << 3 |
                                    (litryn_u64)e->pictureless << 4,
                                e->number_start,
                                e->number_end,
                                e->start,
                                e->value,
                                e->parent,
                                e->numbering.style,
                                e->numbering.reset,
                                e->numbering.length};
    TRY(put_bytes(out, words, sizeof(words)));
    TRY(put_bytes(out, e->numbering.format ? e->numbering.format : "", e->numbering.length));
    TRY(put_text(out, e->label));
    TRY(put_text(out, e->number));
    TRY(put_text(out, e->style));
    TRY(put_text(out, e->title));
    return put_text(out, e->figure_kind);
}

/* Of each kind's entries in order, what a listing reads: which nodes, their levels, flags and
 * whether they have a number and a title, and a figure's kind. */
static litryn_result listing_reading(const litryn_semantic_index *x, unsigned kind,
                                     litryn_vector *out)
{
    const litryn_semantic_entry *e = x->entries.data;
    for (size_t i = 0; i < x->entries.length; ++i)
    {
        if (e[i].kind != kind)
        {
            continue;
        }
        TRY(put_word(out, e[i].node.index));
        TRY(put_word(out, (litryn_u64)e[i].level << 8 | (litryn_u64)e[i].reading |
                              (litryn_u64)e[i].listed << 1 | (litryn_u64)e[i].numbered << 2 |
                              (litryn_u64)(e[i].number[0] != 0) << 3 |
                              (litryn_u64)(e[i].title[0] != 0) << 4));
        TRY(put_text(out, e[i].figure_kind));
    }
    return LITRYN_OK;
}

static bool any_generated(const litryn_semantic_index *x)
{
    const litryn_semantic_entry *e = x->entries.data;
    for (size_t i = 0; i < x->entries.length; ++i)
    {
        if (e[i].generated)
        {
            return true;
        }
    }
    return false;
}

/* A reading: a word counting its records, then each entry's by node, its node, its length and
 * its bytes, then each kind's listing, its length and its bytes. */
static litryn_result write_reading(const litryn_semantic_index *x, litryn_vector *out)
{
    if (x->calls || any_generated(x))
    {
        return LITRYN_OK;
    }
    const litryn_semantic_entry *e = x->entries.data;
    const size_t *by_node = x->by_node.data;
    TRY(put_word(out, x->by_node.length));
    for (size_t k = 0; k < x->by_node.length; ++k)
    {
        TRY(put_word(out, e[by_node[k]].node.index));
        const size_t at = out->length;
        TRY(put_word(out, 0));
        TRY(entry_reading(x, by_node[k], out));
        const litryn_u64 length = out->length - at - sizeof(litryn_u64);
        memcpy((unsigned char *)out->data + at, &length, sizeof(length));
    }
    for (unsigned kind = 0; kind <= LITRYN_SEMANTIC_EQUATION; ++kind)
    {
        const size_t at = out->length;
        TRY(put_word(out, 0));
        TRY(listing_reading(x, kind, out));
        const litryn_u64 length = out->length - at - sizeof(litryn_u64);
        memcpy((unsigned char *)out->data + at, &length, sizeof(length));
    }
    return LITRYN_OK;
}

void litryn_semantic_index_prepare_reading(litryn_semantic_index *x)
{
    if (!x->reading.length && write_reading(x, &x->reading) != LITRYN_OK)
    {
        /* No partially written reading may serve as evidence. */
        litryn_vector_clear(&x->reading);
    }
}

litryn_result litryn_semantic_index_reading(const litryn_semantic_index *x, litryn_vector *out)
{
    return x->reading.length ? put_bytes(out, x->reading.data, x->reading.length)
                             : write_reading(x, out);
}

/* A reading's next word and the record it opens, moving `at` past them; false past its end. */
static bool reading_take(const unsigned char *bytes, size_t length, size_t *at, litryn_u64 *word)
{
    if (length - *at < sizeof(*word))
    {
        return false;
    }
    memcpy(word, bytes + *at, sizeof(*word));
    *at += sizeof(*word);
    return true;
}

typedef struct reading_record
{
    litryn_u64 node;
    const unsigned char *bytes;
    size_t length;
} reading_record;

static bool reading_record_take(const unsigned char *bytes, size_t length, size_t *at,
                                reading_record *out)
{
    litryn_u64 size = 0;
    if (!reading_take(bytes, length, at, &out->node) || !reading_take(bytes, length, at, &size) ||
        size > length - *at)
    {
        return false;
    }
    out->bytes = bytes + *at;
    out->length = (size_t)size;
    *at += (size_t)size;
    return true;
}

litryn_result litryn_semantic_changes_init(litryn_semantic_changes *x, litryn_allocator allocator)
{
    *x = (litryn_semantic_changes){0};
    return litryn_vector_init(&x->changed, allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
}

void litryn_semantic_changes_destroy(litryn_semantic_changes *x)
{
    if (x)
    {
        litryn_vector_destroy(&x->changed);
        *x = (litryn_semantic_changes){0};
    }
}

litryn_result litryn_semantic_changes_state(litryn_semantic_changes *x,
                                            const litryn_semantic_index *index,
                                            const unsigned char *last, size_t length,
                                            litryn_u64 since)
{
    x->stated = false;
    x->listings = 0;
    litryn_vector_clear(&x->changed);
    litryn_vector scratch;
    TRY(litryn_vector_init(&scratch, x->changed.allocator, 1, 1));
    const litryn_vector *now = index->reading.length ? &index->reading : &scratch;
    litryn_result r = now == &scratch ? write_reading(index, &scratch) : LITRYN_OK;
    const unsigned char *a = now->data;
    if (r == LITRYN_OK && length && length == now->length && !memcmp(a, last, length))
    {
        x->stated = true;
        x->since = since;
        litryn_vector_destroy(&scratch);
        return LITRYN_OK;
    }
    size_t i = 0;
    size_t j = 0;
    litryn_u64 m = 0;
    litryn_u64 n = 0;
    bool readable = r == LITRYN_OK && now->length && length &&
                    reading_take(a, now->length, &i, &m) && reading_take(last, length, &j, &n);
    /* Both by node: each node either has, with what is read of it. */
    reading_record p = {0};
    reading_record q = {0};
    bool have_p = readable && m && reading_record_take(a, now->length, &i, &p);
    bool have_q = readable && n && reading_record_take(last, length, &j, &q);
    while (r == LITRYN_OK && readable && (have_p || have_q))
    {
        const bool both = have_p && have_q && p.node == q.node;
        const bool here = !both && have_p && (!have_q || p.node < q.node);
        const litryn_u32 node = (litryn_u32)(both || here ? p.node : q.node);
        if (!both || p.length != q.length || memcmp(p.bytes, q.bytes, p.length))
        {
            r = litryn_vector_append(&x->changed, &node, 1);
        }
        if (both || here)
        {
            have_p = --m && reading_record_take(a, now->length, &i, &p);
            readable = readable && (have_p || !m);
        }
        if (both || !here)
        {
            have_q = --n && reading_record_take(last, length, &j, &q);
            readable = readable && (have_q || !n);
        }
    }
    for (unsigned kind = 0; r == LITRYN_OK && readable && kind <= LITRYN_SEMANTIC_EQUATION; ++kind)
    {
        litryn_u64 sp = 0;
        litryn_u64 sq = 0;
        readable = reading_take(a, now->length, &i, &sp) && sp <= now->length - i &&
                   reading_take(last, length, &j, &sq) && sq <= length - j;
        if (readable && (sp != sq || memcmp(a + i, last + j, (size_t)sp)))
        {
            x->listings |= 1u << kind;
        }
        i += readable ? (size_t)sp : 0;
        j += readable ? (size_t)sq : 0;
    }
    readable = readable && i == now->length && j == length;
    litryn_vector_destroy(&scratch);
    TRY(r);
    if (!readable)
    {
        x->listings = 0;
        litryn_vector_clear(&x->changed);
        return LITRYN_OK;
    }
    x->stated = true;
    x->since = since;
    return LITRYN_OK;
}
