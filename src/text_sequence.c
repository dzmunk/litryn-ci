#include "text_sequence.h"
#include "blocks.h"
#include "text_notes.h"
#include <assert.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

enum
{
    SUM_BYTES,
    SUM_ITEMS,
    SUM_MAPPINGS,
    SUM_OCCURRENCES,
    SUM_CONTEXTS,
    SUM_CALLED,
    SUM_HELD,
    SUM_BEGUN, /* litryn_text_sequence_begun */
    SUM_COUNT
};

_Static_assert(SUM_COUNT == LITRYN_BLOCK_SUMS, "a text's chunks take every sum");
_Static_assert(LITRYN_TEXT_CALLED <= LITRYN_BLOCK_SUMS, "each kind is a sum");

struct litryn_text_sequence
{
    litryn_allocator allocator;
    size_t references;
    litryn_blocks entries;
    /* Its first chunk's base: the occurrences and contexts before it are the scope's enclosing
     * every item (litryn_text_build_cut). */
    litryn_text_base first;
    const litryn_text_nodes *scope; /* Those occurrences, held; NULL for none. */
    litryn_text_labels labels;      /* Held. */
    /* Of const litryn_text_nodes *: the entries' that hold calls, in order, each held here too. */
    litryn_blocks called;
    litryn_text_notes notes;
};

static litryn_text_part *writable(const litryn_text_part *p)
{
    return (litryn_text_part *)(uintptr_t)p;
}

/* Whether a chunk does not go on with the paragraph of the one before; past the last (NULL), so. */
static bool begins(const litryn_text_part *p)
{
    return !p || !(p->flags & LITRYN_TEXT_PART_GOES_ON);
}

static litryn_text_paragraph_record *writable_record(const litryn_text_part *p)
{
    return (litryn_text_paragraph_record *)(uintptr_t)p->paragraph.record;
}

#define PART_ALIGN \
    (_Alignof(litryn_text_part) > _Alignof(litryn_text_paragraph_record) \
         ? _Alignof(litryn_text_part) \
         : _Alignof(litryn_text_paragraph_record))

/* Where a part of so many suppliers keeps its paragraph's record. */
static size_t record_offset(size_t suppliers)
{
    const size_t end = sizeof(litryn_text_part) + suppliers * sizeof(litryn_text_supplier);
    const size_t align = _Alignof(litryn_text_paragraph_record);
    return (end + align - 1) / align * align;
}

/* The bytes of its paragraph's name, its end's too; zero for none. */
static size_t name_bytes(const litryn_text_paragraph_record *r)
{
    return r->object_resource && r->object_resource[0] ? strlen(r->object_resource) + 1 : 0;
}

/* More bytes for `count` of `size`; false past what a size holds. */
static bool grow(size_t *bytes, size_t count, size_t size)
{
    if (size && count > (SIZE_MAX - *bytes) / size)
    {
        return false;
    }
    *bytes += count * size;
    return true;
}

/* The bytes of an object's picture's name, its end's too, and of its notation with its family. */
static size_t resource_bytes(const litryn_text_object *o)
{
    return o->resource && o->resource[0] ? strlen(o->resource) + 1 : 0;
}

static size_t notation_bytes(const litryn_text_object *o)
{
    return o->math_length + o->math_family_length;
}

static void part_drop(const litryn_text_part *held)
{
    litryn_text_part *p = writable(held);
    if (p && !--p->references)
    {
        litryn_text_chunk_drop(p->chunk);
        if (p->blocks)
        {
            litryn_typography_records_drop(p->blocks, p->paragraph.record->paragraph_defaults);
        }
        litryn_deallocate(p->allocator, p, p->bytes, PART_ALIGN);
    }
}

static const litryn_text_nodes *nodes_hold(const litryn_text_nodes *n)
{
    if (n)
    {
        ++((litryn_text_nodes *)(uintptr_t)n)->references;
    }
    return n;
}

void litryn_text_nodes_drop(const litryn_text_nodes *held)
{
    litryn_text_nodes *n = (litryn_text_nodes *)(uintptr_t)held;
    if (n && !--n->references)
    {
        litryn_deallocate(n->allocator, n, n->bytes, _Alignof(max_align_t));
    }
}

bool litryn_text_nodes_called(const litryn_text_nodes *n)
{
    size_t any = 0;
    for (size_t k = 0; n && k < LITRYN_TEXT_CALLED; ++k)
    {
        any |= n->called[k];
    }
    return any != 0;
}

static void called_hold(void *entry)
{
    nodes_hold(*(const litryn_text_nodes *const *)entry);
}

static void called_let_go(void *entry)
{
    litryn_text_nodes_drop(*(const litryn_text_nodes *const *)entry);
}

static litryn_block_metric called_measure(const void *entry)
{
    const litryn_text_nodes *n = *(const litryn_text_nodes *const *)entry;
    litryn_block_metric m = {.minimum = UINT64_MAX};
    memcpy(m.sum, n->called, sizeof(n->called));
    return m;
}

static void entry_hold(void *entry)
{
    const litryn_text_entry *e = entry;
    ++writable(e->part)->references;
    nodes_hold(e->nodes);
}

static void entry_let_go(void *entry)
{
    const litryn_text_entry *e = entry;
    part_drop(e->part);
    litryn_text_nodes_drop(e->nodes);
}

/* litryn_text_part_flags, its place's too. */
static unsigned entry_flags(const litryn_text_entry *e)
{
    const bool turns = e->advance.source > SIZE_MAX / 2;
    return e->part->flags |
           (turns                              ? LITRYN_TEXT_PART_TURNS
            : e->part->end > e->advance.source ? LITRYN_TEXT_PART_REACHES
                                               : 0u) |
           (e->nodes && e->nodes->bound ? LITRYN_TEXT_PART_BOUND : 0u);
}

static litryn_block_metric entry_measure(const void *entry)
{
    const litryn_text_entry *e = entry;
    const unsigned flags = entry_flags(e);
    return (litryn_block_metric){.sum = {[SUM_BYTES] = e->bytes,
                                         [SUM_ITEMS] = e->items,
                                         [SUM_MAPPINGS] = e->mappings,
                                         [SUM_OCCURRENCES] = e->advance.occurrence,
                                         [SUM_CONTEXTS] = e->advance.context,
                                         [SUM_CALLED] = e->advance.called,
                                         [SUM_HELD] = e->part->bytes + e->part->chunk->bytes_held +
                                                      (e->nodes ? e->nodes->bytes : 0),
                                         [SUM_BEGUN] = begins(e->part),
                                         [LITRYN_BLOCK_DISPLACEMENT] = e->advance.source},
                                 .minimum = e->nodes ? e->nodes->level : UINT64_MAX,
                                 .flags = flags};
}

/* Modular: exact either way. */
static litryn_text_base base_past(litryn_text_base from, const size_t sum[LITRYN_BLOCK_METRICS])
{
    return (litryn_text_base){.source = from.source + sum[LITRYN_BLOCK_DISPLACEMENT],
                              .occurrence = from.occurrence + sum[SUM_OCCURRENCES],
                              .context = from.context + sum[SUM_CONTEXTS],
                              .called = from.called + sum[SUM_CALLED]};
}

static litryn_text_base base_of(const litryn_text_sequence *s, size_t i)
{
    size_t sum[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&s->entries, i, sum);
    return base_past(s->first, sum);
}

static const litryn_text_entry *entry_of(const litryn_text_sequence *s, size_t i)
{
    return litryn_blocks_get(&s->entries, i);
}

size_t litryn_text_sequence_count(const litryn_text_sequence *s)
{
    return s ? s->entries.count : 0;
}

size_t litryn_text_sequence_begun(const litryn_text_sequence *s)
{
    return s ? s->entries.total[SUM_BEGUN] : 0;
}

const litryn_text_notes *litryn_text_sequence_notes(const litryn_text_sequence *s)
{
    static const litryn_text_notes none;
    return s ? &s->notes : &none;
}

size_t litryn_text_sequence_find(const litryn_text_sequence *s, size_t from, unsigned flags)
{
    return litryn_blocks_find_flagged(&s->entries, from, flags);
}

/* Whether some paragraph of a sequence has several chunks. */
static bool parts(const litryn_text_sequence *s)
{
    return s->entries.flags & LITRYN_TEXT_PART_GOES_ON;
}

/* The paragraph whose text chunk `i` holds (litryn_text_place.paragraph). */
static size_t paragraph_in(const litryn_text_sequence *s, size_t i)
{
    size_t sum[LITRYN_BLOCK_METRICS];
    if (!parts(s))
    {
        return i;
    }
    litryn_blocks_prefix(&s->entries, i, sum);
    return sum[SUM_BEGUN] - !begins(entry_of(s, i)->part);
}

size_t litryn_text_sequence_find_paragraph(const litryn_text_sequence *s, size_t from,
                                           unsigned flags)
{
    const size_t chunk = !parts(s) ? from
                         : from < s->entries.total[SUM_BEGUN]
                             ? litryn_blocks_find(&s->entries, SUM_BEGUN, from)
                             : s->entries.count;
    const size_t found = litryn_text_sequence_find(s, chunk, flags);
    return found == SIZE_MAX ? found : paragraph_in(s, found);
}

unsigned litryn_text_sequence_flags(const litryn_text_sequence *s)
{
    return s ? (unsigned)s->entries.flags : 0;
}

size_t litryn_text_sequence_bytes(const litryn_text_sequence *s)
{
    return s ? sizeof(*s) + s->entries.total[SUM_HELD] +
                   s->entries.count * sizeof(litryn_text_entry) +
                   s->called.count * sizeof(litryn_text_nodes *) +
                   litryn_text_notes_bytes(&s->notes) + (s->scope ? s->scope->bytes : 0)
             : 0;
}

static void labels_drop(litryn_text_labels *l)
{
    if (l->of)
    {
        l->drop(l->of);
    }
    *l = (litryn_text_labels){0};
}

void litryn_text_sequence_hold(const litryn_text_sequence *s)
{
    ++((litryn_text_sequence *)(uintptr_t)s)->references;
}

void litryn_text_sequence_drop(const litryn_text_sequence *held)
{
    litryn_text_sequence *s = (litryn_text_sequence *)(uintptr_t)held;
    if (s && !--s->references)
    {
        litryn_blocks_destroy(&s->entries);
        litryn_blocks_destroy(&s->called);
        litryn_text_notes_destroy(&s->notes);
        litryn_text_nodes_drop(s->scope);
        labels_drop(&s->labels);
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_text_sequence));
    }
}

bool litryn_text_sequence_made_with(const litryn_text_sequence *s, litryn_allocator a)
{
    return s && litryn_allocator_same(s->allocator, a);
}

/* The cursor from its chunk to the one before it lying beside it. */
static void step_back(litryn_text_cursor *c)
{
    const litryn_text_entry *e = &c->run[c->at.index - 1 - c->first];
    /* Modular: exact either way. */
    c->at.logical -= e->bytes;
    c->at.item -= e->items;
    c->at.mapping -= e->mappings;
    c->at.base.source -= e->advance.source;
    c->at.base.occurrence -= e->advance.occurrence;
    c->at.base.context -= e->advance.context;
    c->at.base.called -= e->advance.called;
    c->at.paragraph -= begins(c->at.part);
    c->at.part = e->part;
    c->at.chunk = c->at.part->chunk;
    --c->at.index;
}

static const litryn_text_place *stand(litryn_text_cursor *c, const litryn_text_sequence *s,
                                      const litryn_blocks_place *p)
{
    const litryn_text_entry *run = p->run;
    const litryn_text_part *part = run[p->index - p->first].part;
    *c = (litryn_text_cursor){.at = {.of = s,
                                     .part = part,
                                     .chunk = part->chunk,
                                     .index = p->index,
                                     .logical = p->prefix[SUM_BYTES],
                                     .item = p->prefix[SUM_ITEMS],
                                     .mapping = p->prefix[SUM_MAPPINGS],
                                     .paragraph = p->prefix[SUM_BEGUN] - !begins(part),
                                     .base = base_past(s->first, p->prefix)},
                              .run = run,
                              .first = p->first,
                              .end = p->first + p->count,
                              .parted = parts(s)};
    return &c->at;
}

/* The cursor to the chunk holding unit `i` of a sum, or the last one at the sum's end or past it.
 */
static const litryn_text_place *stand_at_unit(litryn_text_cursor *c, const litryn_text_sequence *s,
                                              size_t sum, size_t i)
{
    if (i >= s->entries.total[sum])
    {
        return litryn_text_cursor_seek(c, s, s->entries.count - 1);
    }
    litryn_blocks_place place;
    litryn_blocks_place_of(&s->entries, sum, i, &place);
    return stand(c, s, &place);
}

const litryn_text_place *litryn_text_cursor_seek(litryn_text_cursor *c,
                                                 const litryn_text_sequence *s, size_t i)
{
    /* As far as walking there costs less than the index's depth. */
    enum
    {
        NEAR = 8
    };

    if (c->at.of == s && c->run && i >= c->first && i < c->end && i + NEAR >= c->at.index &&
        i <= c->at.index + NEAR)
    {
        while (c->at.index < i)
        {
            litryn_text_cursor_step(c);
        }
        while (c->at.index > i)
        {
            step_back(c);
        }
        return &c->at;
    }
    litryn_blocks_place place;
    litryn_blocks_place_at(&s->entries, i, &place);
    return stand(c, s, &place);
}

const litryn_text_place *litryn_text_cursor_seek_paragraph(litryn_text_cursor *c,
                                                           const litryn_text_sequence *s, size_t i)
{
    if (!parts(s))
    {
        return litryn_text_cursor_seek(c, s, i);
    }
    if (c->at.of == s && c->run)
    {
        const litryn_text_part *part = c->at.part;
        if (c->at.paragraph == i && begins(part))
        {
            return &c->at;
        }
        if (c->at.paragraph + 1 == i && !(part->flags & LITRYN_TEXT_PART_PARTED) &&
            c->at.index + 1 < c->end)
        {
            litryn_text_cursor_step(c);
            return &c->at;
        }
    }
    litryn_blocks_place place;
    litryn_blocks_place_of(&s->entries, SUM_BEGUN, i, &place);
    return stand(c, s, &place);
}

/* An entry's units of a sum chunks are sought by. */
static size_t entry_units(const litryn_text_entry *e, size_t sum)
{
    return sum == SUM_BYTES ? e->bytes : sum == SUM_ITEMS ? e->items : e->mappings;
}

/* The cursor to the chunk holding unit `i` of a sum: its own, the next one or the one before when
 * that holds it, as a reader going forward or halving asks. */
static const litryn_text_place *seek_unit(litryn_text_cursor *c, const litryn_text_sequence *s,
                                          size_t sum, size_t i)
{
    if (c->at.of == s && c->run)
    {
        const litryn_text_entry *e = litryn_text_cursor_entry(c);
        const size_t from = sum == SUM_BYTES   ? c->at.logical
                            : sum == SUM_ITEMS ? c->at.item
                                               : c->at.mapping;
        const size_t next = from + entry_units(e, sum);
        if (i - from < next - from)
        {
            return &c->at;
        }
        if (c->at.index + 1 < c->end && i - next < entry_units(e + 1, sum))
        {
            litryn_text_cursor_step(c);
            return &c->at;
        }
        if (c->at.index > c->first && from - i - 1 < entry_units(e - 1, sum))
        {
            step_back(c);
            return &c->at;
        }
    }
    return stand_at_unit(c, s, sum, i);
}

const litryn_text_place *litryn_text_cursor_seek_item(litryn_text_cursor *c,
                                                      const litryn_text_sequence *s, size_t i)
{
    return seek_unit(c, s, SUM_ITEMS, i);
}

const litryn_text_place *litryn_text_cursor_seek_mapping(litryn_text_cursor *c,
                                                         const litryn_text_sequence *s, size_t i)
{
    return seek_unit(c, s, SUM_MAPPINGS, i);
}

const litryn_text_place *litryn_text_cursor_seek_byte(litryn_text_cursor *c,
                                                      const litryn_text_sequence *s, size_t at,
                                                      bool reaching)
{
    if (reaching && !at)
    {
        return litryn_text_cursor_seek(c, s, 0);
    }
    return seek_unit(c, s, SUM_BYTES, reaching ? at - 1 : at);
}

/* The digits `d` a text shows, told of its label in `told` behind what that holds and cut back to:
 * NULL where the label has none there. */
static litryn_result digits_shown(const litryn_text_sequence *s, const litryn_text_digits *d,
                                  litryn_vector *told, const unsigned char **out)
{
    const size_t before = told->length;
    TRY(s->labels.of ? s->labels.label(s->labels.of, d->element, told) : LITRYN_OK);
    const size_t length = told->length - before;
    *out = length >= d->from && length - d->from >= d->length
               ? (const unsigned char *)told->data + before + d->from
               : NULL;
    told->length = before;
    return LITRYN_OK;
}

size_t litryn_text_chunk_digits(const litryn_text_chunk *c, size_t at)
{
    size_t low = 0;
    size_t high = c->digits_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_text_digits *d = &c->digits[middle];
        if (d->start + d->length > at)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    return low;
}

const unsigned char *litryn_text_sequence_before(const litryn_text_sequence *s,
                                                 litryn_text_cursor *c, size_t from, size_t at,
                                                 size_t *held)
{
    const litryn_text_place *p = litryn_text_cursor_seek_byte(c, s, at, true);
    const size_t first = from > p->logical ? from : p->logical;
    *held = at > first ? at - first : 0;
    return p->chunk->bytes + (*held ? first - p->logical : 0);
}

void litryn_text_sequence_copy(const litryn_text_sequence *s, litryn_text_cursor *c, size_t at,
                               size_t length, unsigned char *out)
{
    while (length)
    {
        size_t held;
        const unsigned char *piece = litryn_text_sequence_piece(s, c, at, length, &held);
        memcpy(out, piece, held);
        out += held;
        at += held;
        length -= held;
    }
}

static bool has_bytes(const litryn_text_sequence *s, size_t at, size_t length)
{
    return s && length <= s->entries.total[SUM_BYTES] && at <= s->entries.total[SUM_BYTES] - length;
}

litryn_result litryn_text_sequence_append(const litryn_text_sequence *s, litryn_text_cursor *c,
                                          size_t at, size_t length, litryn_vector *out)
{
    if (!has_bytes(s, at, length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length)
    {
        TRY(litryn_vector_reserve(out, out->length + length));
        litryn_text_sequence_copy(s, c, at, length, (unsigned char *)out->data + out->length);
        out->length += length;
    }
    return LITRYN_OK;
}

/* The bytes [at, at + length) of the text, which it has, together in `held`. */
static litryn_result gather(const litryn_text_sequence *s, litryn_text_cursor *c, size_t at,
                            size_t length, litryn_vector *held)
{
    litryn_vector_clear(held);
    return litryn_text_sequence_append(s, c, at, length, held);
}

litryn_result litryn_text_sequence_read(const litryn_text_sequence *s, litryn_text_cursor *c,
                                        size_t at, size_t length, litryn_vector *held,
                                        const unsigned char **out)
{
    *out = litryn_text_sequence_text(s, c, at, length);
    if (*out || !has_bytes(s, at, length))
    {
        return LITRYN_OK;
    }
    TRY(gather(s, c, at, length, held));
    *out = held->data;
    return LITRYN_OK;
}

litryn_result litryn_text_sequence_around(const litryn_text_sequence *s, litryn_text_cursor *c,
                                          size_t start, size_t end, size_t *from, size_t *to,
                                          litryn_vector *held, const unsigned char **out)
{
    *out = NULL;
    if (*from > start || start > end || end > *to || !has_bytes(s, *from, *to - *from))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_text_sequence_text(s, c, start, end - start))
    {
        const litryn_text_place *p = &c->at;
        const size_t past = p->logical + p->chunk->byte_count;
        *from = *from > p->logical ? *from : p->logical;
        *to = *to < past ? *to : past;
        *out = p->chunk->bytes + (*from - p->logical);
        return LITRYN_OK;
    }

    /* Five characters on either side, all a shaper keeps. */
    enum
    {
        BESIDE = 5 * 4
    };

    size_t before;
    const unsigned char *bytes = litryn_text_sequence_before(s, c, *from, start, &before);
    size_t first = before > BESIDE ? before - BESIDE : 0;
    while (first < before && first && (bytes[first] & 0xc0u) == 0x80u)
    {
        ++first;
    }
    before -= first;
    size_t after;
    bytes = litryn_text_sequence_piece(s, c, end, *to - end, &after);
    size_t last = after > BESIDE ? BESIDE : after;
    while (last && last < after && (bytes[last] & 0xc0u) == 0x80u)
    {
        --last;
    }
    *from = start - before;
    *to = end + last;
    TRY(gather(s, c, *from, *to - *from, held));
    *out = held->data;
    return LITRYN_OK;
}

bool litryn_text_sequence_is(const litryn_text_sequence *s, litryn_text_cursor *c, size_t at,
                             const unsigned char *bytes, size_t length)
{
    if (!has_bytes(s, at, length))
    {
        return false;
    }
    size_t held;
    for (; length; at += held, bytes += held, length -= held)
    {
        const unsigned char *piece = litryn_text_sequence_piece(s, c, at, length, &held);
        if (memcmp(piece, bytes, held) != 0)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_text_sequence_shown(const litryn_text_sequence *s, litryn_text_cursor *c,
                                         size_t at, size_t length, litryn_vector *held,
                                         const unsigned char **out)
{
    *out = litryn_text_sequence_text(s, c, at, length);
    bool together = false; /* All of it in `held`, where digits can be put. */
    if (!*out)
    {
        if (!has_bytes(s, at, length))
        {
            return LITRYN_OK;
        }
        TRY(gather(s, c, at, length, held));
        together = true;
    }
    size_t in_chunk;
    for (size_t from = 0; from < length; from += in_chunk)
    {
        (void)litryn_text_sequence_piece(s, c, at + from, length - from, &in_chunk);
        const litryn_text_chunk *chunk = c->at.chunk;
        const size_t start = at + from - c->at.logical;
        const size_t end = start + in_chunk;
        for (size_t k = chunk->digits_count ? litryn_text_chunk_digits(chunk, start) : 0;
             k < chunk->digits_count && chunk->digits[k].start < end; ++k)
        {
            const litryn_text_digits *d = &chunk->digits[k];
            if (!together)
            {
                TRY(gather(s, c, at, length, held));
                together = true;
            }
            const unsigned char *digits = NULL;
            TRY(digits_shown(s, d, held, &digits));
            TRY(digits ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
            const size_t first = d->start > start ? d->start : start;
            const size_t past = d->start + d->length < end ? d->start + d->length : end;
            memcpy((unsigned char *)held->data + from + (first - start),
                   digits + (first - d->start), past - first);
        }
    }
    *out = together ? held->data : *out;
    return LITRYN_OK;
}

litryn_text_base litryn_text_sequence_end(const litryn_text_sequence *s)
{
    return s ? base_past(s->first, s->entries.total) : (litryn_text_base){0};
}

const litryn_text_nodes *litryn_text_sequence_nodes(const litryn_text_sequence *s,
                                                    litryn_text_cursor *c, size_t i,
                                                    const litryn_text_place **at)
{
    static const litryn_text_place scope = {0};
    if (i < s->first.occurrence)
    {
        *at = &scope;
        return s->scope;
    }
    if (i - s->first.occurrence >= s->entries.total[SUM_OCCURRENCES])
    {
        return NULL;
    }

    /* The chunks after one with no cut between hold the occurrences made since its base. */
    enum
    {
        NEAR = 3
    };

    bool here = c->at.of == s;
    for (size_t step = 0; here && step < NEAR; ++step)
    {
        const litryn_text_entry *e = litryn_text_cursor_entry(c);
        if (i - c->at.base.occurrence < e->advance.occurrence)
        {
            *at = &c->at;
            return e->nodes;
        }
        here = i >= c->at.base.occurrence && c->at.index + 1 < c->end;
        if (here)
        {
            litryn_text_cursor_step(c);
        }
    }
    litryn_blocks_place place;
    litryn_blocks_place_of(&s->entries, SUM_OCCURRENCES, i - s->first.occurrence, &place);
    *at = stand(c, s, &place);
    return litryn_text_cursor_entry(c)->nodes;
}

size_t litryn_text_sequence_called(const litryn_text_sequence *s, litryn_text_called what)
{
    return s ? s->called.total[what] : 0;
}

void litryn_text_sequence_called_before(const litryn_text_sequence *s, size_t at,
                                        size_t before[LITRYN_TEXT_CALLED])
{
    size_t sum[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&s->called, at, sum);
    memcpy(before, sum, LITRYN_TEXT_CALLED * sizeof(*before));
}

const litryn_text_nodes *litryn_text_sequence_caller(const litryn_text_sequence *s,
                                                     litryn_text_cursor *c, litryn_text_called what,
                                                     size_t i, size_t before[LITRYN_TEXT_CALLED])
{
    litryn_blocks_place place;
    litryn_blocks_place_of(&s->called, what, i, &place);
    memcpy(before, place.prefix, LITRYN_TEXT_CALLED * sizeof(*before));
    litryn_blocks_place_of(&s->entries, SUM_CALLED, place.index, &place);
    stand(c, s, &place);
    return litryn_text_cursor_entry(c)->nodes;
}

/* The place of the chunk that is next after `s`'s and those of the build it is of (NULL: none), its
 * paragraph the one that begins with it. */
static litryn_text_place place_past(const litryn_text_sequence *s, const litryn_text_build *b)
{
    litryn_text_place p = {.of = s, .build = b};
    if (s)
    {
        const size_t *sum = s->entries.total;
        p.index = s->entries.count;
        p.logical = sum[SUM_BYTES];
        p.item = sum[SUM_ITEMS];
        p.mapping = sum[SUM_MAPPINGS];
        p.paragraph = sum[SUM_BEGUN];
        p.base = base_past(s->first, sum);
    }
    const litryn_text_part *waiting[] = {b ? b->before.part : NULL, b ? b->last.part : NULL};
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_text_chunk *c = waiting[k] ? waiting[k]->chunk : NULL;
        if (c)
        {
            ++p.index;
            p.logical += c->byte_count;
            p.item += c->item_count;
            p.mapping += c->mapping_count;
            p.paragraph += begins(waiting[k]);
        }
    }
    p.base = b ? b->next : p.base;
    return p;
}

/* The place of the chunk paragraph `i` begins in, of the text `p` is of, or past them all. */
static litryn_text_place begun_at(const litryn_text_place *p, size_t i)
{
    if (i < p->of->entries.total[SUM_BEGUN])
    {
        litryn_blocks_place place;
        litryn_text_cursor c;
        litryn_blocks_place_of(&p->of->entries, SUM_BEGUN, i, &place);
        return *stand(&c, p->of, &place);
    }
    /* Of a build, one that waits. */
    litryn_text_place at = place_past(p->of, p->build);
    litryn_text_back k = {0};
    while ((at.paragraph > i || !begins(at.part)) && litryn_text_build_back(p->build, &k))
    {
        at = k.at;
    }
    return at;
}

litryn_text_paragraph litryn_text_place_parted(const litryn_text_place *p)
{
    const litryn_text_place first = begun_at(p, p->paragraph);
    const litryn_text_place past = begun_at(p, p->paragraph + 1);
    litryn_text_paragraph q = litryn_text_place_begun(&first);
    q.logical_length = past.logical - q.logical_start;
    q.item_count = past.item - q.first_item;
    q.mapping_count = past.mapping - q.first_mapping;
    return q;
}

/* The n-th chunk still waiting after the closed entries, counting from one.
 * A place in a completed sequence has no waiting chunks. */
static const litryn_text_waiting *waiting_at(const litryn_text_build *b, size_t n)
{
    if (!b)
    {
        return NULL;
    }
    if (n == 1 && b->before.part)
    {
        return &b->before;
    }
    return b->last.part && n == (b->before.part ? 2u : 1u) ? &b->last : NULL;
}

/* The nodes of the last chunk before `at` holding one that stands in no more than `level`, `at`
 * brought to that chunk; NULL for none. */
static const litryn_text_nodes *nodes_before(litryn_text_place *at, size_t level)
{
    const litryn_text_build *b = at->build;
    const litryn_blocks *entries = &at->of->entries;
    for (; at->index > entries->count; --at->index)
    {
        const litryn_text_waiting *w = waiting_at(b, at->index - entries->count);
        if (!w)
        {
            return NULL;
        }
        if (w->nodes && w->nodes->level <= level)
        {
            --at->index;
            at->base = w->at;
            return w->nodes;
        }
    }
    const size_t i = litryn_blocks_find_previous_minimum(entries, at->index, (uint64_t)level + 1);
    if (i == SIZE_MAX)
    {
        return NULL;
    }
    litryn_blocks_place place;
    litryn_blocks_place_at(entries, i, &place);
    at->index = i;
    at->base = base_past(at->of->first, place.prefix);
    return ((const litryn_text_entry *)place.run)[i - place.first].nodes;
}

const litryn_text_node *litryn_text_place_opener(const litryn_text_place *p, size_t level,
                                                 const litryn_text_nodes **nodes,
                                                 litryn_text_place *at)
{
    *at = *p;
    const litryn_text_nodes *n = at->of ? nodes_before(at, level) : NULL;
    *nodes = n;
    for (size_t k = n ? n->count : 0; k-- > 0;)
    {
        /* Every one made since the one still open is inside it. */
        if (n->nodes[k].level <= level)
        {
            return &n->nodes[k];
        }
    }
    return NULL;
}

/* The same (litryn_text_place_opener): its number and its context's. */
static litryn_text_level place_level(const litryn_text_place *p, size_t level)
{
    litryn_text_level out = {SIZE_MAX, SIZE_MAX};
    const litryn_text_nodes *nodes;
    litryn_text_place at = *p;
    litryn_text_place holder;
    for (;;)
    {
        const litryn_text_node *n = litryn_text_place_opener(&at, level, &nodes, &holder);
        if (!n)
        {
            return out;
        }
        if (out.occurrence == SIZE_MAX)
        {
            out.occurrence = holder.base.occurrence + (size_t)(n - nodes->nodes);
        }
        if (!litryn_text_number_outer(n->context))
        {
            out.context = litryn_text_number(n->context, holder.base.context);
            return out;
        }
        level = n->context - LITRYN_TEXT_NUMBER_LEVEL;
        at = holder;
    }
}

litryn_text_level litryn_text_place_outer(const litryn_text_place *p, size_t number)
{
    return place_level(p, number - LITRYN_TEXT_NUMBER_LEVEL);
}

litryn_text_level litryn_text_cursor_outer(litryn_text_cursor *c, size_t number)
{
    if (c->round == number && c->round_at + 1 == c->at.index && c->at.index > c->first)
    {
        /* The same, unless something was opened at its level or above since. */
        const litryn_text_nodes *made = litryn_text_cursor_entry(c)[-1].nodes;
        c->round_at += !made || made->level > number - LITRYN_TEXT_NUMBER_LEVEL;
    }
    if (c->round != number || c->round_at != c->at.index)
    {
        c->outer = litryn_text_place_outer(&c->at, number);
        c->round = number;
        c->round_at = c->at.index;
    }
    return c->outer;
}

/* The deeper of level `least` and the one an outer number names. */
static size_t deeper(size_t least, size_t number)
{
    const size_t level = litryn_text_number_outer(number) ? number - LITRYN_TEXT_NUMBER_LEVEL : 0;
    return level > least ? level : least;
}

litryn_result litryn_text_place_levels(const litryn_text_place *p, litryn_vector *levels)
{
    const litryn_text_part *part = p->part;
    size_t deepest = deeper(0, part->paragraph.identity.occurrence);
    deepest = deeper(deepest, part->paragraph.context);
    for (size_t k = 0; part->flags & LITRYN_TEXT_PART_OUTER && k < part->supplier_count; ++k)
    {
        deepest = deeper(deepest, part->suppliers[k].owner.occurrence);
        deepest = deeper(deepest, part->suppliers[k].context);
    }
    litryn_vector_clear(levels);
    for (size_t level = 1; level <= deepest; ++level)
    {
        const litryn_text_level at = place_level(p, level);
        TRY(litryn_vector_append(levels, &at, 1));
    }
    return LITRYN_OK;
}

/* A number that is neither none nor made since the base. */
static size_t number_before(litryn_text_numbering *n, size_t number, size_t scope, size_t level)
{
    if (number < scope)
    {
        return number + LITRYN_TEXT_NUMBER_SCOPE;
    }
    if (level != SIZE_MAX)
    {
        n->outer = true;
        return level + LITRYN_TEXT_NUMBER_LEVEL;
    }
    n->bound = true;
    return number + LITRYN_TEXT_NUMBER_SCOPE;
}

size_t litryn_text_number_occurrence(litryn_text_numbering *n, size_t occurrence)
{
    if (occurrence >= n->from.occurrence)
    {
        return occurrence == SIZE_MAX ? occurrence : occurrence - n->from.occurrence;
    }
    size_t level = n->open_count;
    while (level && n->open[level - 1].occurrence != occurrence)
    {
        --level;
    }
    return number_before(n, occurrence, n->scope.occurrence, level ? level : SIZE_MAX);
}

size_t litryn_text_number_context(litryn_text_numbering *n, size_t context)
{
    if (context >= n->from.context)
    {
        return context == SIZE_MAX ? context : context - n->from.context;
    }
    /* The outermost standing in it: the one it was made for. */
    size_t level = 1;
    while (level <= n->open_count && n->open[level - 1].context != context)
    {
        ++level;
    }
    return number_before(n, context, n->scope.context, level <= n->open_count ? level : SIZE_MAX);
}

/* The cursor to the first object from where it stands on, chunk after chunk of those with any. */
static void object_stand(litryn_text_object_cursor *c, const litryn_text_sequence *s)
{
    while (c->index == c->chunk.at.part->object_count)
    {
        const size_t next =
            litryn_blocks_find_flagged(&s->entries, c->chunk.at.index + 1, LITRYN_TEXT_PART_INLINE);
        if (next == SIZE_MAX)
        {
            c->object = NULL;
            return;
        }
        litryn_text_cursor_seek(&c->chunk, s, next);
        c->index = 0;
    }
    c->object = &c->chunk.at.part->objects[c->index];
    c->logical_start = c->chunk.at.logical + c->object->start;
}

litryn_text_object_cursor litryn_text_sequence_object(const litryn_text_sequence *s, size_t at)
{
    litryn_text_object_cursor c = {0};
    if (!litryn_text_sequence_has_objects(s) || at >= s->entries.total[SUM_BYTES])
    {
        return c;
    }
    const litryn_text_place *p = litryn_text_cursor_seek_byte(&c.chunk, s, at, false);
    while (c.index < p->part->object_count && p->logical + p->part->objects[c.index].start < at)
    {
        ++c.index;
    }
    object_stand(&c, s);
    return c;
}

void litryn_text_object_next(litryn_text_object_cursor *c)
{
    ++c->index;
    object_stand(c, c->chunk.at.of);
}

litryn_authored_origin litryn_text_object_origin(const litryn_text_object_cursor *c)
{
    litryn_authored_origin origin = c->object->origin;
    /* Modular: exact either way. */
    origin.start += origin.source_entry ? 0 : c->chunk.at.base.source;
    return origin;
}

const litryn_text_object *litryn_text_sequence_object_holding(const litryn_text_sequence *s,
                                                              size_t at, size_t *start)
{
    if (!litryn_text_sequence_has_objects(s) || at >= s->entries.total[SUM_BYTES])
    {
        return NULL;
    }
    litryn_text_cursor c = {0};
    const litryn_text_place *p = litryn_text_cursor_seek_byte(&c, s, at, false);
    for (size_t k = 0; k < p->part->object_count; ++k)
    {
        const litryn_text_object *o = &p->part->objects[k];
        const size_t from = p->logical + o->start;
        if (at - from < litryn_text_object_length(o)) /* Modular: none before it. */
        {
            if (start)
            {
                *start = from;
            }
            return o;
        }
    }
    return NULL;
}

bool litryn_text_sequence_has_objects(const litryn_text_sequence *s)
{
    return s && (s->entries.flags & LITRYN_TEXT_PART_INLINE);
}

bool litryn_text_sequence_has_soft_hyphens(const litryn_text_sequence *s)
{
    return s && (s->entries.flags & LITRYN_TEXT_PART_SOFT);
}

bool litryn_text_sequence_has_shares(const litryn_text_sequence *s)
{
    return s && (s->entries.flags & LITRYN_TEXT_PART_SHARES);
}

bool litryn_text_sequence_shares(const litryn_text_sequence *s, size_t i)
{
    return litryn_text_sequence_has_shares(s) &&
           litryn_text_sequence_find_paragraph(s, i, LITRYN_TEXT_PART_SHARES) == i;
}

static bool same_supplier(const litryn_text_supplier *a, const litryn_text_supplier *b)
{
    return litryn_flow_owner_same(a->owner, b->owner) &&
           litryn_authored_handle_equal(a->text, b->text) && a->context == b->context &&
           a->origin_base == b->origin_base;
}

static bool same_position(size_t a, size_t from_a, size_t b, size_t from_b)
{
    return a == SIZE_MAX || b == SIZE_MAX ? a == b : a + from_a == b + from_b;
}

static bool same_share(litryn_quantity_rational a, litryn_quantity_rational b)
{
    return a.numerator == b.numerator && a.denominator == b.denominator && a.negative == b.negative;
}

static bool same_name(const char *a, const char *b)
{
    return a == b || (a && b && !strcmp(a, b));
}

/* Field by field: padding is never written. */
bool litryn_text_paragraph_same(const litryn_text_paragraph *a, const litryn_text_paragraph *b)
{
    const litryn_text_paragraph_record *x = a->record;
    const litryn_text_paragraph_record *y = b->record;
    if (!x || !y)
    {
        return x == y;
    }
    return litryn_flow_owner_same(a->identity, b->identity) &&
           litryn_authored_handle_equal(a->owner, b->owner) && a->context == b->context &&
           a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->first_item == b->first_item && a->item_count == b->item_count &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           x->kind == y->kind && x->written_break == y->written_break &&
           litryn_composition_spec_same(&x->paragraph_composition, &y->paragraph_composition) &&
           x->lone_placement == y->lone_placement && x->heading_level == y->heading_level &&
           litryn_authored_origin_same(a->marker_origin, b->marker_origin) &&
           x->list_marker == y->list_marker && x->object == y->object &&
           x->continues == y->continues && x->separated_before == y->separated_before &&
           x->unindented == y->unindented && x->transient == y->transient &&
           litryn_quantity_length_same(x->object_width, y->object_width) &&
           litryn_quantity_length_same(x->object_height, y->object_height) &&
           same_share(x->object_share, y->object_share) &&
           same_name(x->object_resource, y->object_resource) &&
           !memcmp(x->object_digest, y->object_digest, sizeof(x->object_digest)) &&
           x->object_artwork == y->object_artwork && x->object_sized == y->object_sized &&
           x->object_fit == y->object_fit && x->object_align == y->object_align &&
           x->object_clip == y->object_clip && x->object_place == y->object_place &&
           x->edge == y->edge && x->object_nudged == y->object_nudged &&
           litryn_quantity_length_same(x->object_nudge[0], y->object_nudge[0]) &&
           litryn_quantity_length_same(x->object_nudge[1], y->object_nudge[1]) &&
           litryn_publishing_wrap_same(&x->object_wrap, &y->object_wrap);
}

/* Of two whose blocks are one pool's, so that equal ones are one. */
static bool same_paragraph(const litryn_text_paragraph *a, const litryn_text_paragraph *b)
{
    return litryn_text_paragraph_same(a, b) &&
           (!a->record || a->record->paragraph_defaults == b->record->paragraph_defaults);
}

bool litryn_text_object_same(const litryn_text_object *a, const litryn_text_object *b)
{
    const size_t notation = notation_bytes(a);
    return a->start == b->start && litryn_quantity_length_same(a->width, b->width) &&
           litryn_quantity_length_same(a->height, b->height) && same_share(a->share, b->share) &&
           same_name(a->resource, b->resource) &&
           !memcmp(a->digest, b->digest, sizeof(a->digest)) && a->artwork == b->artwork &&
           a->sized == b->sized && a->fit == b->fit && a->align == b->align &&
           a->nudged == b->nudged && litryn_quantity_length_same(a->nudge[0], b->nudge[0]) &&
           litryn_quantity_length_same(a->nudge[1], b->nudge[1]) && a->clip == b->clip &&
           a->margin == b->margin && a->math == b->math && a->display == b->display &&
           a->math_length == b->math_length && a->math_family_length == b->math_family_length &&
           a->math_breaks == b->math_breaks &&
           (!notation || !memcmp(a->notation, b->notation, notation));
}

/* Whether an object is the same with its origins, the bases theirs. */
static bool same_written(const litryn_text_object *a, size_t from_a, const litryn_text_object *b,
                         size_t from_b)
{
    litryn_authored_origin x = a->origin;
    litryn_authored_origin y = b->origin;
    /* Modular: exact either way. */
    x.start += x.source_entry ? 0 : from_a;
    y.start += y.source_entry ? 0 : from_b;
    return litryn_text_object_same(a, b) && litryn_authored_origin_same(x, y) &&
           litryn_publishing_wrap_same(&a->wrap, &b->wrap);
}

/* Whether two parts of one chunk are the same where they stand. */
static bool same_part(const litryn_text_place *p, const litryn_text_place *q)
{
    const litryn_text_part *a = p->part;
    const litryn_text_part *b = q->part;
    const size_t from_a = p->base.source;
    const size_t from_b = q->base.source;
    bool same = from_a == from_b && same_position(a->start, from_a, b->start, from_b) &&
                same_position(a->marker, from_a, b->marker, from_b) &&
                (a->end ? b->end && a->end + from_a == b->end + from_b : !b->end) &&
                a->object_count == b->object_count;
    for (size_t k = 0; same && k < a->supplier_count; ++k)
    {
        const litryn_text_supplier x = litryn_text_place_supplier(p, k);
        const litryn_text_supplier y = litryn_text_place_supplier(q, k);
        same = same_supplier(&x, &y);
    }
    for (size_t k = 0; same && k < a->object_count; ++k)
    {
        same = same_written(&a->objects[k], from_a, &b->objects[k], from_b);
    }
    const litryn_text_paragraph x = litryn_text_place_paragraph(p);
    const litryn_text_paragraph y = litryn_text_place_paragraph(q);
    return same && same_paragraph(&x, &y);
}

/* Whether two texts show the same for the digits `d` and `e`. */
static bool same_shown(const litryn_text_sequence *a, const litryn_text_digits *d,
                       const litryn_text_sequence *b, const litryn_text_digits *e)
{
    litryn_vector told[2] = {{0}, {0}};
    const unsigned char *of[2] = {NULL, NULL};
    const bool same = d->length == e->length &&
                      litryn_vector_init(&told[0], a->allocator, 1, 1) == LITRYN_OK &&
                      litryn_vector_init(&told[1], a->allocator, 1, 1) == LITRYN_OK &&
                      digits_shown(a, d, &told[0], &of[0]) == LITRYN_OK && of[0] &&
                      digits_shown(b, e, &told[1], &of[1]) == LITRYN_OK && of[1] &&
                      !memcmp(of[0], of[1], d->length);
    litryn_vector_destroy(&told[0]);
    litryn_vector_destroy(&told[1]);
    return same;
}

/* Whether `length` bytes of a chunk of each of two texts, from p and q on, show the same digits. */
static bool same_digits(const litryn_text_sequence *a, const litryn_text_chunk *x, size_t p,
                        const litryn_text_sequence *b, const litryn_text_chunk *y, size_t q,
                        size_t length)
{
    size_t i = litryn_text_chunk_digits(x, p);
    size_t j = litryn_text_chunk_digits(y, q);
    for (;; ++i, ++j)
    {
        const litryn_text_digits *d = i < x->digits_count ? &x->digits[i] : NULL;
        const litryn_text_digits *e = j < y->digits_count ? &y->digits[j] : NULL;
        d = d && d->start < p + length ? d : NULL;
        e = e && e->start < q + length ? e : NULL;
        if (!d || !e)
        {
            return d == e;
        }
        if (d->element != e->element || d->start - p != e->start - q || d->from != e->from ||
            !same_shown(a, d, b, e))
        {
            return false;
        }
    }
}

bool litryn_text_labels_same(const litryn_text_sequence *a, const litryn_text_sequence *b)
{
    const litryn_text_labels *x = &a->labels;
    const litryn_text_labels *y = &b->labels;
    return x->of == y->of || (x->of && y->of && x->same == y->same && x->same(x->of, y->of));
}

static size_t smaller(size_t a, size_t b)
{
    return a < b ? a : b;
}

/* The first byte from `at` on, before `past`, of a chunk that has digits; `past` for none. */
static size_t digits_from(const litryn_text_sequence *s, litryn_text_cursor *c, size_t at,
                          size_t past)
{
    const size_t held = litryn_text_cursor_seek_byte(c, s, at, false)->index;
    const size_t next = litryn_text_sequence_find(s, held, LITRYN_TEXT_PART_DIGITS);
    if (next == held)
    {
        return at;
    }
    const size_t start = next == SIZE_MAX ? past : litryn_text_place_at(c, s, next)->logical;
    return smaller(start, past);
}

bool litryn_text_digits_same(const litryn_text_sequence *a, size_t at,
                             const litryn_text_sequence *b, size_t to, size_t length, bool labels)
{
    litryn_text_cursor ca = {0};
    litryn_text_cursor cb = {0};
    while (length)
    {
        const size_t of_a = digits_from(a, &ca, at, at + length) - at;
        const size_t of_b = digits_from(b, &cb, to, to + length) - to;
        const size_t none = smaller(of_a, of_b);
        at += none;
        to += none;
        length -= none;
        if (!length)
        {
            return true;
        }
        const litryn_text_place *p = litryn_text_cursor_seek_byte(&ca, a, at, false);
        const litryn_text_place *q = litryn_text_cursor_seek_byte(&cb, b, to, false);
        const size_t in_p = at - p->logical;
        const size_t in_q = to - q->logical;
        size_t held =
            smaller(smaller(p->chunk->byte_count - in_p, q->chunk->byte_count - in_q), length);
        /* What the two texts share shows the same, read from the same labels. */
        if (labels && in_p == in_q && p->chunk == q->chunk)
        {
            const size_t shared =
                litryn_blocks_together(&a->entries, p->index, &b->entries, q->index);
            const size_t past = p->index + shared;
            const size_t end = past < a->entries.count ? litryn_text_place_at(&ca, a, past)->logical
                                                       : a->entries.total[SUM_BYTES];
            held = shared ? smaller(end - at, length) : held;
        }
        else if (!same_digits(a, p->chunk, in_p, b, q->chunk, in_q, held))
        {
            return false;
        }
        at += held;
        to += held;
        length -= held;
    }
    return true;
}

bool litryn_text_sequence_bytes_same(const litryn_text_sequence *a, litryn_text_cursor *ca,
                                     size_t at, const litryn_text_sequence *b,
                                     litryn_text_cursor *cb, size_t to, size_t length)
{
    while (length)
    {
        size_t held = length;
        const unsigned char *x = litryn_text_sequence_piece(a, ca, at, held, &held);
        const unsigned char *y = litryn_text_sequence_piece(b, cb, to, held, &held);
        if (!held || memcmp(x, y, held) != 0)
        {
            return false;
        }
        at += held;
        to += held;
        length -= held;
    }
    return true;
}

bool litryn_text_sequence_reads_same(const litryn_text_sequence *a, const litryn_text_sequence *b)
{
    const size_t bytes = a->entries.total[SUM_BYTES];
    if (bytes != b->entries.total[SUM_BYTES])
    {
        return false;
    }
    litryn_text_cursor ca = {0};
    litryn_text_cursor cb = {0};
    for (size_t at = 0; at < bytes;)
    {
        const litryn_text_place *p = litryn_text_cursor_seek_byte(&ca, a, at, false);
        const litryn_text_place *q = litryn_text_cursor_seek_byte(&cb, b, at, false);
        const size_t in_p = at - p->logical;
        const size_t in_q = at - q->logical;
        const size_t length = smaller(p->chunk->byte_count - in_p, q->chunk->byte_count - in_q);
        if (memcmp(p->chunk->bytes + in_p, q->chunk->bytes + in_q, length) != 0 ||
            !same_digits(a, p->chunk, in_p, b, q->chunk, in_q, length))
        {
            return false;
        }
        at += length;
    }
    return true;
}

bool litryn_text_sequence_equal(const litryn_text_sequence *a, const litryn_text_sequence *b)
{
    const size_t n = litryn_text_sequence_count(a);
    if (n != litryn_text_sequence_count(b))
    {
        return false;
    }
    litryn_text_cursor ca = {0};
    litryn_text_cursor cb = {0};
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_text_place *p = litryn_text_place_at(&ca, a, i);
        const litryn_text_place *q = litryn_text_place_at(&cb, b, i);
        if (p->chunk != q->chunk || p->logical != q->logical || p->item != q->item ||
            p->mapping != q->mapping ||
            !same_digits(a, p->chunk, 0, b, q->chunk, 0, p->chunk->byte_count))
        {
            return false;
        }
        if (p->part == q->part && !(p->part->flags & LITRYN_TEXT_PART_OUTER) &&
            p->base.source == q->base.source && p->base.occurrence == q->base.occurrence &&
            p->base.context == q->base.context)
        {
            continue;
        }
        if (!same_part(p, q))
        {
            return false;
        }
    }
    return !n || litryn_text_notes_equal(&a->notes, &b->notes);
}

bool litryn_text_sequence_placed_same(const litryn_text_sequence *a, const litryn_text_sequence *b)
{
    const size_t n = litryn_text_sequence_count(a);
    bool same = n == litryn_text_sequence_count(b);
    litryn_text_cursor ca = {0};
    litryn_text_cursor cb = {0};
    for (size_t i = 0; same && i < n; ++i)
    {
        same = litryn_text_place_at(&ca, a, i)->base.source ==
               litryn_text_place_at(&cb, b, i)->base.source;
    }
    return same;
}

static void lowest(size_t *least, size_t value)
{
    *least = value < *least ? value : *least;
}

/* Whether a paragraph has a place of its own in the document, its marker's. */
static bool marker_placed(const litryn_text_paragraph *p)
{
    return (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->record->transient) &&
           p->identity.domain == LITRYN_FLOW_AUTHORED && !p->marker_origin.source_entry;
}

/* The flags of an object standing beside its line or not, in the margin or not, by its wrap. */
static unsigned apart_flags(bool beside, bool margin, const litryn_publishing_wrap *wrap)
{
    const bool wraps = wrap->kind != LITRYN_PUBLISHING_WRAP_NONE;
    return (beside || wraps ? (unsigned)LITRYN_TEXT_PART_APART : 0) |
           (wraps ? (unsigned)LITRYN_TEXT_PART_WRAPS : 0) |
           (margin ? (unsigned)LITRYN_TEXT_PART_MARGINAL : 0) |
           (margin && wraps ? (unsigned)LITRYN_TEXT_PART_MARGIN_WRAP : 0);
}

/* The extents of a chunk's records in the document: the least position of a non-empty origin and of
 * any (SIZE_MAX: none), and the greatest end. */
typedef struct extents
{
    size_t start, least, end;
    bool known; /* litryn_text_chunk.reaches */
} extents;

static extents extents_of(const litryn_text_chunk *c, const litryn_text_supplier *suppliers)
{
    extents x = {.start = SIZE_MAX, .least = SIZE_MAX, .known = c->reaches || !c->supplier_count};
    for (size_t k = 0; c->reaches && k < c->supplier_count; ++k)
    {
        const litryn_text_chunk_reach *r = &c->reaches[k];
        if (!r->mapped || !litryn_text_supplier_positioned(&suppliers[k]))
        {
            continue;
        }
        /* Offsets from the base, modular as the mappings' are. */
        const size_t base = suppliers[k].origin_base;
        if (r->start != INT64_MAX)
        {
            lowest(&x.start, base + (size_t)r->start);
        }
        if (r->empty_start != INT64_MAX)
        {
            lowest(&x.least, base + (size_t)r->empty_start);
        }
        const size_t end = base + (size_t)r->end;
        x.end = end > x.end ? end : x.end;
    }
    for (size_t i = 0; !x.known && i < c->mapping_count; ++i)
    {
        const litryn_text_mapping_record m = litryn_text_chunk_mapping(c, i);
        const litryn_text_supplier *s = &suppliers[m.supplier];
        if (m.source_entry || !litryn_text_supplier_positioned(s))
        {
            continue;
        }
        const size_t start = s->origin_base + m.origin_start;
        lowest(m.origin_length ? &x.start : &x.least, start);
        const size_t end = start + m.origin_length;
        x.end = end > x.end ? end : x.end;
    }
    lowest(&x.least, x.start);
    return x;
}

/* Paragraph `q`, its numbers the text's, as a part's own: its record and the record's name copied
 * after the suppliers, its block held. */
static void part_paragraph(litryn_text_part *p, const litryn_text_paragraph *q,
                           const litryn_typography_result *typography,
                           litryn_text_numbering *numbers, bool placed)
{
    litryn_text_paragraph_record *record =
        (void *)((unsigned char *)p + record_offset(p->supplier_count));
    *record = *q->record;
    const size_t name = name_bytes(record);
    if (name)
    {
        record->object_resource = memcpy(record + 1, record->object_resource, name);
    }
    p->paragraph = *q;
    p->paragraph.record = record;
    p->paragraph.identity.occurrence =
        litryn_text_number_occurrence(numbers, q->identity.occurrence);
    p->paragraph.context = litryn_text_number_context(numbers, q->context);
    p->paragraph.marker_origin.start -= placed ? numbers->from.source : 0;
    p->flags |=
        (placed ? (unsigned)LITRYN_TEXT_PART_PLACED : 0) |
        (record->object ? (unsigned)LITRYN_TEXT_PART_OBJECT |
                              apart_flags(record->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE,
                                          record->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN,
                                          &record->object_wrap)
                        : 0) |
        (record->object_share.denominator ? (unsigned)LITRYN_TEXT_PART_SHARES : 0);
    const litryn_publishing_paragraph *block = record->paragraph_defaults;
    const bool spreads = block && (block->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS)) &&
                         block->hyphenate_across == 2;
    p->flags |= spreads ? (unsigned)LITRYN_TEXT_PART_SPREADS : 0;
    p->blocks = litryn_typography_records_hold(typography);
    if (p->blocks)
    {
        litryn_typography_paragraph_hold(block);
    }
}

/* The objects of `m` as a part's own from `at` in it, what they name after them all. */
static void part_objects(litryn_text_part *p, const litryn_text_made *m, size_t at, size_t source)
{
    litryn_text_object *into = (void *)((unsigned char *)p + at);
    unsigned char *text = (unsigned char *)(into + m->object_count);
    p->objects = into;
    p->object_count = m->object_count;
    p->flags |= LITRYN_TEXT_PART_INLINE;
    for (size_t k = 0; k < m->object_count; ++k)
    {
        litryn_text_object o = m->objects[k];
        p->flags |= litryn_text_edge_beside(o.margin)
                        ? apart_flags(true, o.margin != LITRYN_TEXT_EDGE_FREE, &o.wrap)
                        : 0;
        p->flags |= o.share.denominator ? (unsigned)LITRYN_TEXT_PART_SHARES : 0;
        /* Modular: exact either way. */
        o.origin.start -= o.origin.source_entry ? 0 : source;
        const size_t resource = resource_bytes(&o);
        o.resource = resource ? memcpy(text, o.resource, resource) : "";
        text += resource;
        const size_t notation = notation_bytes(&o);
        o.notation = notation ? memcpy(text, o.notation, notation) : (const unsigned char *)"";
        text += notation;
        into[k] = o;
    }
}

/* Where a part made of `m` keeps its objects, and all it takes; false past what a size holds. */
static bool part_extent(const litryn_text_made *m, size_t *objects, size_t *bytes)
{
    const size_t n = m->chunk->supplier_count;
    const size_t align = _Alignof(litryn_text_object);
    size_t total = sizeof(litryn_text_part) + _Alignof(litryn_text_paragraph_record) - 1;
    if (!grow(&total, n, sizeof(*m->suppliers)))
    {
        return false;
    }
    total = sizeof(litryn_text_part) + n * sizeof(*m->suppliers);
    if (m->paragraph)
    {
        total = record_offset(n);
        if (!grow(&total, 1, sizeof(litryn_text_paragraph_record)) ||
            !grow(&total, name_bytes(m->paragraph->record), 1))
        {
            return false;
        }
    }
    *objects = 0;
    if (m->object_count)
    {
        if (!grow(&total, align - 1, 1))
        {
            return false;
        }
        total = total / align * align;
        *objects = total;
        if (!grow(&total, m->object_count, sizeof(litryn_text_object)))
        {
            return false;
        }
    }
    for (size_t k = 0; k < m->object_count; ++k)
    {
        const litryn_text_object *o = &m->objects[k];
        if (!grow(&total, resource_bytes(o), 1) || !grow(&total, o->math_length, 1) ||
            !grow(&total, o->math_family_length, 1))
        {
            return false;
        }
    }
    *bytes = total;
    return true;
}

/* What a part's numbers were made of, among its flags. */
static unsigned numbering_flags(const litryn_text_numbering *n)
{
    return (n->bound ? (unsigned)LITRYN_TEXT_PART_BOUND : 0) |
           (n->outer ? (unsigned)LITRYN_TEXT_PART_OUTER : 0);
}

/* A part of `m`, its numbers made with `numbers`, whose base is given the part's position where it
 * has one. */
static litryn_result part_make(litryn_allocator allocator, const litryn_text_made *m,
                               litryn_text_numbering *numbers, litryn_text_part **out)
{
    const litryn_text_chunk *c = m->chunk;
    const litryn_text_supplier *suppliers = m->suppliers;
    const litryn_text_paragraph *paragraph = m->paragraph;
    const size_t n = c->supplier_count;
    size_t objects = 0;
    size_t bytes = 0;
    if (!part_extent(m, &objects, &bytes) ||
        numbers->from.occurrence >= LITRYN_TEXT_NUMBER_LEVEL - LITRYN_TEXT_NUMBER_SCOPE ||
        numbers->from.context >= LITRYN_TEXT_NUMBER_LEVEL - LITRYN_TEXT_NUMBER_SCOPE)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    extents x = extents_of(c, suppliers);
    size_t least = x.least;
    const bool placed = paragraph && marker_placed(paragraph);
    const size_t marker = placed ? paragraph->marker_origin.start : SIZE_MAX;
    if (placed)
    {
        lowest(&least, marker);
        x.end = marker >= x.end ? marker + 1 : x.end;
    }
    const bool positioned = least != SIZE_MAX;
    const size_t from = numbers->from.source = positioned ? least : numbers->from.source;
    litryn_text_part *p = NULL;
    TRY(litryn_allocate(allocator, bytes, PART_ALIGN, (void **)&p));
    *p = (litryn_text_part){
        .allocator = allocator,
        .references = 1,
        .chunk = c,
        .supplier_count = n,
        .start = x.start == SIZE_MAX ? SIZE_MAX : x.start - least,
        .end = positioned && x.end > least ? x.end - least : 0,
        .marker = placed && !paragraph->record->object ? marker - least : SIZE_MAX,
        .bytes = bytes,
        .flags = (x.known ? 0 : (unsigned)LITRYN_TEXT_PART_OPAQUE) |
                 (positioned ? (unsigned)LITRYN_TEXT_PART_POSITIONED : 0) |
                 (x.start != SIZE_MAX ? (unsigned)LITRYN_TEXT_PART_WRITTEN : 0) |
                 (c->soft_hyphen ? (unsigned)LITRYN_TEXT_PART_SOFT : 0) |
                 (c->malformed ? (unsigned)LITRYN_TEXT_PART_MALFORMED : 0) |
                 (c->digits_count ? (unsigned)LITRYN_TEXT_PART_DIGITS : 0) |
                 (c->goes_on ? (unsigned)LITRYN_TEXT_PART_GOES_ON : 0) |
                 (c->parted ? (unsigned)LITRYN_TEXT_PART_PARTED : 0)};
    litryn_text_chunk_hold(c);
    for (size_t k = 0; k < n; ++k)
    {
        litryn_text_supplier s = suppliers[k];
        s.owner.occurrence = litryn_text_number_occurrence(numbers, s.owner.occurrence);
        s.context = litryn_text_number_context(numbers, s.context);
        s.origin_base -= litryn_text_supplier_positioned(&s) ? from : 0;
        p->suppliers[k] = s;
    }
    if (paragraph)
    {
        part_paragraph(p, paragraph, m->typography, numbers, placed);
    }
    if (m->object_count)
    {
        part_objects(p, m, objects, from);
    }
    p->flags |= numbering_flags(numbers);
    *out = p;
    return LITRYN_OK;
}

static litryn_result build_begin(litryn_text_build *b, litryn_allocator allocator)
{
    if (b->made)
    {
        return LITRYN_OK;
    }
    litryn_text_sequence *s = NULL;
    TRY(litryn_allocate(allocator, sizeof(*s), _Alignof(litryn_text_sequence), (void **)&s));
    *s = (litryn_text_sequence){
        .allocator = allocator, .references = 1, .scope = b->scope, .labels = b->labels};
    litryn_result made = litryn_blocks_init_held(&s->entries, allocator, sizeof(litryn_text_entry),
                                                 entry_measure, entry_hold, entry_let_go);
    if (made == LITRYN_OK)
    {
        made = litryn_blocks_init_held(&s->called, allocator, sizeof(litryn_text_nodes *),
                                       called_measure, called_hold, called_let_go);
    }
    if (made != LITRYN_OK)
    {
        litryn_blocks_destroy(&s->entries);
        litryn_deallocate(allocator, s, sizeof(*s), _Alignof(litryn_text_sequence));
        return made;
    }
    b->scope = NULL; /* The sequence's now. */
    b->labels = (litryn_text_labels){0};
    b->made = s;
    return LITRYN_OK;
}

static void waiting_drop(litryn_text_waiting *w)
{
    part_drop(w->part);
    litryn_text_nodes_drop(w->nodes);
    *w = (litryn_text_waiting){0};
}

/* A waiting chunk into the sequence, the next one's base `next`. */
static litryn_result build_close(litryn_text_build *b, litryn_text_waiting *w,
                                 litryn_text_base next)
{
    if (!w->part)
    {
        return LITRYN_OK;
    }
    const litryn_text_chunk *c = w->part->chunk;
    /* Modular: exact either way. */
    const litryn_text_entry e = {.part = w->part,
                                 .bytes = c->byte_count,
                                 .items = c->item_count,
                                 .mappings = c->mapping_count,
                                 .advance = {.source = next.source - w->at.source,
                                             .occurrence = next.occurrence - w->at.occurrence,
                                             .context = next.context - w->at.context,
                                             .called = next.called - w->at.called},
                                 .nodes = w->nodes};
    const bool called = litryn_text_nodes_called(w->nodes);
    if ((w->nodes && w->nodes->count != e.advance.occurrence) || e.advance.called != called)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!b->made->entries.count)
    {
        b->made->first = w->at;
    }
    TRY(called ? litryn_blocks_append(&b->made->called, &w->nodes) : LITRYN_OK);
    TRY(litryn_blocks_append(&b->made->entries, &e));
    waiting_drop(w);
    return LITRYN_OK;
}

/* Every waiting chunk, the next one's base `next`. */
static litryn_result build_close_all(litryn_text_build *b, litryn_text_base next)
{
    TRY(build_close(b, &b->before, b->last.at));
    return build_close(b, &b->last, next);
}

/* The first chunk's base, `base` where there is none yet. */
static litryn_text_base build_first(const litryn_text_build *b, litryn_text_base base)
{
    return b->made && b->made->entries.count ? b->made->first
           : b->before.part                  ? b->before.at
           : b->last.part                    ? b->last.at
                                             : base;
}

size_t litryn_text_build_count(const litryn_text_build *b)
{
    return litryn_text_sequence_count(b->made) + (b->before.part != NULL) + (b->last.part != NULL);
}

size_t litryn_text_build_begun(const litryn_text_build *b)
{
    return litryn_text_build_end(b).paragraph;
}

bool litryn_text_build_goes_on(const litryn_text_build *b)
{
    return b->last.part && (b->last.part->flags & LITRYN_TEXT_PART_PARTED);
}

void litryn_text_build_label(litryn_text_build *b, const litryn_text_labels *labels)
{
    assert(!b->made && !b->labels.of);
    b->labels = *labels;
    if (labels->of)
    {
        labels->hold(labels->of);
    }
}

void litryn_text_build_cut(litryn_text_build *b, size_t occurrences, size_t contexts,
                           const litryn_text_nodes *nodes, const litryn_text_level *open,
                           size_t open_count)
{
    if (nodes)
    {
        const litryn_text_nodes **of = b->last.part ? &b->last.nodes
                                       : b->made    ? &b->made->scope
                                                    : &b->scope;
        litryn_text_nodes_drop(*of);
        *of = nodes;
    }
    b->next.occurrence = occurrences;
    b->next.context = contexts;
    b->next.called =
        b->last.part ? b->last.at.called + litryn_text_nodes_called(b->last.nodes) : b->next.called;
    b->open = open;
    b->open_count = open_count;
}

void litryn_text_build_written(litryn_text_build *b, size_t source)
{
    b->next.source = source;
}

void litryn_text_build_called(const litryn_text_build *b, size_t called[LITRYN_TEXT_CALLED])
{
    const litryn_text_nodes *waiting[] = {b->before.nodes, b->last.nodes};
    for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        called[k] = b->made ? b->made->called.total[k] : 0;
        for (size_t w = 0; w < 2; ++w)
        {
            called[k] += waiting[w] ? waiting[w]->called[k] : 0;
        }
    }
}

litryn_text_base litryn_text_build_next(const litryn_text_build *b)
{
    return b->next;
}

litryn_text_place litryn_text_build_end(const litryn_text_build *b)
{
    return place_past(b->made, b);
}

const litryn_text_nodes *litryn_text_build_scope(const litryn_text_build *b)
{
    return b->made ? b->made->scope : b->scope;
}

litryn_text_numbering litryn_text_build_numbering(const litryn_text_build *b, litryn_text_base from)
{
    return (litryn_text_numbering){
        .from = from, .scope = build_first(b, from), .open = b->open, .open_count = b->open_count};
}

/* Where the chunk that is next begins, as the text's footnotes are told. */
static litryn_text_note_place build_stands(const litryn_text_build *b)
{
    const litryn_text_place next = litryn_text_build_end(b);
    return (litryn_text_note_place){.paragraph = next.paragraph - litryn_text_build_goes_on(b),
                                    .byte = next.logical};
}

litryn_result litryn_text_build_note(litryn_text_build *b, litryn_allocator allocator, bool body,
                                     size_t at)
{
    TRY(build_begin(b, allocator));
    litryn_text_note_place stands = build_stands(b);
    stands.byte += at;
    return litryn_text_notes_add(&b->made->notes, allocator, body, stands);
}

litryn_result litryn_text_build_add(litryn_text_build *b, litryn_allocator allocator,
                                    const litryn_text_made *made)
{
    if (made->chunk->goes_on != litryn_text_build_goes_on(b) ||
        (made->chunk->goes_on && made->paragraph))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(build_begin(b, allocator));
    litryn_text_numbering numbers = litryn_text_build_numbering(b, b->next);
    litryn_text_part *part = NULL;
    TRY(part_make(allocator, made, &numbers, &part));
    const litryn_result closed = build_close(b, &b->before, b->last.at);
    if (closed != LITRYN_OK)
    {
        part_drop(part);
        return closed;
    }
    b->before = b->last;
    b->last = (litryn_text_waiting){.part = part, .at = numbers.from};
    return LITRYN_OK;
}

/* A range of a sequence being taken, and where its positions now stand. */
typedef struct taking
{
    litryn_text_build *b;
    const litryn_text_sequence *from;
    const litryn_edit_index *source;
    size_t next; /* The first chunk not taken yet. */
    size_t *restated;
    litryn_vector *edges; /* Of size_t, or NULL. */
    bool refused;
} taking;

/* The last chunk so far of the sequence being made stands otherwise from the next one than in the
 * one taken from. */
static litryn_result edge_after(taking *t, size_t chunk)
{
    return t->edges ? litryn_vector_append(t->edges, &chunk, 1) : LITRYN_OK;
}

/* Whether chunk `i` of `s`, at position `at`, stands outside what the edit `source` states
 * replaced, which holds none: at *now. */
static bool stands_now(const litryn_text_sequence *s, size_t i, size_t at,
                       const litryn_edit_index *source, size_t *now)
{
    const size_t end = entry_of(s, i)->part->end;
    *now = at;
    return litryn_edit_index_interval(source, at, end ? end : 1, now) != LITRYN_EDIT_INSIDE;
}

bool litryn_text_sequence_stands(const litryn_text_sequence *s, size_t i,
                                 const litryn_edit_index *source)
{
    size_t now;
    return stands_now(s, i, base_of(s, i).source, source, &now);
}

/* Where chunk `i`, at position `at`, stands now, refused where that is nowhere. */
static size_t position_now(taking *t, size_t i, size_t at)
{
    size_t now;
    t->refused |= !stands_now(t->from, i, at, t->source, &now);
    return now;
}

static litryn_result take_whole(taking *t, size_t end)
{
    litryn_blocks *into = &t->b->made->entries;
    const litryn_blocks *from = &t->from->entries;
    if (end == t->next)
    {
        return LITRYN_OK;
    }
    if (litryn_blocks_can_share(into, from))
    {
        TRY(litryn_blocks_share(into, from, t->next, end - t->next));
    }
    else
    {
        TRY(litryn_blocks_copy(into, from, t->next, end - t->next));
        *t->restated += end - t->next;
    }
    t->next = end;
    return LITRYN_OK;
}

/* The nodes that hold calls in `from`'s entries whose bases count [first, end) of them. */
static litryn_result take_called(litryn_text_build *b, const litryn_text_sequence *from,
                                 size_t first, size_t end)
{
    litryn_blocks *into = &b->made->called;
    return first == end ? LITRYN_OK
           : litryn_blocks_can_share(into, &from->called)
               ? litryn_blocks_share(into, &from->called, first, end - first)
               : litryn_blocks_copy(into, &from->called, first, end - first);
}

/* Where chunk `i` begins, or the text ends, as the text's footnotes are told. */
static litryn_text_note_place note_stands(const litryn_text_sequence *s, size_t i)
{
    size_t before[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&s->entries, i, before);
    const bool in = i < s->entries.count && !begins(entry_of(s, i)->part);
    return (litryn_text_note_place){.paragraph = before[SUM_BEGUN] - in, .byte = before[SUM_BYTES]};
}

/* The footnotes' places in chunks [first, end) of `from`, the first of which now is at `now`. */
static litryn_result take_notes(litryn_text_build *b, litryn_allocator allocator,
                                const litryn_text_sequence *from, size_t first, size_t end,
                                litryn_text_note_place now)
{
    return litryn_text_notes_take(&b->made->notes, allocator, &from->notes,
                                  note_stands(from, first), note_stands(from, end), now);
}

/* Chunk `i` taken with those before it, written again when what lies between it and the next one
 * changed. */
static litryn_result take_edge(taking *t, size_t i)
{
    const litryn_text_entry *e = entry_of(t->from, i);
    const size_t at = base_of(t->from, i).source;
    const size_t now = position_now(t, i, at);
    const size_t past = position_now(t, i + 1, at + e->advance.source);
    if (t->refused || past - now == e->advance.source)
    {
        return LITRYN_OK;
    }
    TRY(take_whole(t, i));
    TRY(edge_after(t, t->b->made->entries.count));
    litryn_text_entry again = *e;
    again.advance.source = past - now;
    TRY(litryn_blocks_append(&t->b->made->entries, &again));
    t->next = i + 1;
    ++*t->restated;
    return LITRYN_OK;
}

/* The first chunk of [lo, hi), whose positions ascend, standing at or past `at`, or past it. */
static size_t standing(const litryn_text_sequence *s, size_t lo, size_t hi, size_t at, bool past,
                       size_t *visited)
{
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t stands = base_of(s, mid).source;
        if (visited)
        {
            ++*visited;
        }
        if (stands < at || (past && stands == at))
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* Past the run of ascending positions chunk `i` begins, at most `end`. */
static size_t run_end(const litryn_text_sequence *s, size_t i, size_t end)
{
    const size_t turn = litryn_blocks_find_flagged(&s->entries, i, LITRYN_TEXT_PART_TURNS);
    return turn < end ? turn + 1 : end;
}

/* The edges of chunks [first, last] the edit changed: in each run of ascending positions, before
 * the first chunk past each change, and where a run ends. */
static litryn_result take_edges(taking *t, size_t first, size_t last)
{
    const litryn_edit_index *source = t->source;
    for (size_t run = first; !t->refused && run <= last;)
    {
        const size_t end = run_end(t->from, run, last + 1);
        const size_t low = base_of(t->from, run).source;
        const size_t high = base_of(t->from, end - 1).source;
        size_t k = 0;
        size_t past = source->count;
        while (k < past)
        {
            const size_t mid = k + (past - k) / 2;
            if (source->range[mid].start <= low)
            {
                k = mid + 1;
            }
            else
            {
                past = mid;
            }
        }
        /* The run's first chunk may stand inside what the change before the next one replaced. */
        k -= run + 1 < end && k && source->range[k - 1].end > low;
        size_t from = run + 1;
        for (; !t->refused && k < source->count && source->range[k].start <= high; ++k)
        {
            from = standing(t->from, from, end - 1, source->range[k].start, false, NULL);
            if (from - 1 >= t->next)
            {
                TRY(take_edge(t, from - 1));
            }
        }
        if (!t->refused && end <= last && end - 1 >= t->next)
        {
            TRY(take_edge(t, end - 1));
        }
        run = end;
    }
    return LITRYN_OK;
}

/* As far past `now` as it was past `was`. Modular: exact either way. */
static size_t moved_past(size_t n, size_t was, size_t now)
{
    return n - was + now;
}

/* Whether what the nodes at base `at` of `from` hold of calls is named by other numbers after those
 * given so far. */
static bool called_moved(const litryn_text_build *b, const litryn_text_sequence *from, size_t at)
{
    size_t was[LITRYN_TEXT_CALLED];
    size_t now[LITRYN_TEXT_CALLED];
    litryn_text_sequence_called_before(from, at, was);
    litryn_text_build_called(b, now);
    return memcmp(was, now, LITRYN_TEXT_NAMED * sizeof(*was)) != 0;
}

litryn_result litryn_text_build_take(litryn_text_build *b, litryn_allocator allocator,
                                     const litryn_text_sequence *from, size_t first, size_t end,
                                     const litryn_edit_index *source, size_t *restated,
                                     litryn_vector *edges, bool *refused)
{
    if (first > end || end > from->entries.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(build_begin(b, allocator));
    if (!litryn_text_build_count(b))
    {
        b->next = from->first;
        litryn_text_nodes_drop(b->made->scope);
        b->made->scope = nodes_hold(from->scope);
    }
    if (first == end)
    {
        return LITRYN_OK;
    }
    if (begins(entry_of(from, first)->part) == litryn_text_build_goes_on(b))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_base was = base_of(from, first);
    const litryn_text_note_place stands = build_stands(b);
    litryn_text_base base = b->next;
    const bool moved = base.occurrence != was.occurrence || base.context != was.context ||
                       called_moved(b, from, was.called);
    const uint64_t fixed = LITRYN_TEXT_PART_OPAQUE | (moved ? (unsigned)LITRYN_TEXT_PART_BOUND : 0);
    if (litryn_blocks_find_flagged(&from->entries, first, fixed) < end)
    {
        *refused = true;
        return LITRYN_OK;
    }
    taking t = {.b = b,
                .from = from,
                .source = source,
                .next = first,
                .restated = restated,
                .edges = edges};
    /* What reaches past the chunk after it stands on both sides of no change. */
    for (size_t i = litryn_blocks_find_flagged(&from->entries, first, LITRYN_TEXT_PART_REACHES);
         i < end && !t.refused;
         i = litryn_blocks_find_flagged(&from->entries, i + 1, LITRYN_TEXT_PART_REACHES))
    {
        (void)position_now(&t, i, base_of(from, i).source);
    }
    base.source = position_now(&t, first, was.source);
    if (!t.refused)
    {
        TRY(build_close_all(b, base));
        if (!b->made->entries.count)
        {
            b->made->first = base;
        }
        else
        {
            TRY(edge_after(&t, b->made->entries.count - 1));
        }
        TRY(take_edges(&t, first, end - 1));
    }
    if (!t.refused)
    {
        TRY(take_whole(&t, end - 1));
        const litryn_text_entry *last = entry_of(from, end - 1);
        const litryn_text_base then = base_of(from, end - 1);
        const litryn_text_base next = base_of(from, end);
        const litryn_text_base at = {
            .source = position_now(&t, end - 1, then.source),
            .occurrence = moved_past(then.occurrence, was.occurrence, base.occurrence),
            .context = moved_past(then.context, was.context, base.context),
            .called = moved_past(then.called, was.called, base.called)};
        TRY(take_called(b, from, was.called, then.called));
        TRY(take_notes(b, allocator, from, first, end, stands));
        ++writable(last->part)->references;
        b->last =
            (litryn_text_waiting){.part = last->part, .at = at, .nodes = nodes_hold(last->nodes)};
        b->next.occurrence = moved_past(next.occurrence, was.occurrence, base.occurrence);
        b->next.context = moved_past(next.context, was.context, base.context);
        b->next.called = moved_past(next.called, was.called, base.called);
        b->open = NULL;
        b->open_count = 0;
    }
    *refused = t.refused;
    return LITRYN_OK;
}

litryn_result litryn_text_build_finish(litryn_text_build *b)
{
    if (litryn_text_build_goes_on(b))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_base end = b->next;
    end.source = b->last.at.source;
    TRY(build_close_all(b, end));
    TRY(b->made ? litryn_blocks_finish(&b->made->called) : LITRYN_OK);
    TRY(b->made ? litryn_text_notes_finish(&b->made->notes) : LITRYN_OK);
    return b->made ? litryn_blocks_finish(&b->made->entries) : LITRYN_OK;
}

litryn_result litryn_text_build_place(litryn_text_build *b, litryn_text_cursor *c, size_t i,
                                      litryn_text_place *out)
{
    const size_t closed = litryn_text_sequence_count(b->made);
    if (i >= closed)
    {
        litryn_text_back waiting = {0};
        while (litryn_text_build_back(b, &waiting) && waiting.at.index > i)
        {
        }
        *out = waiting.at;
        return waiting.at.part && waiting.at.index == i ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_blocks_finish(&b->made->entries));
    *out = *litryn_text_place_at(c, b->made, i);
    return LITRYN_OK;
}

litryn_result litryn_text_build_place_begun(litryn_text_build *b, litryn_text_cursor *c, size_t i,
                                            litryn_text_place *out)
{
    if (i >= litryn_text_sequence_begun(b->made))
    {
        litryn_text_back waiting = {0};
        while (litryn_text_build_back(b, &waiting) &&
               (waiting.at.paragraph > i || !begins(waiting.at.part)))
        {
        }
        *out = waiting.at;
        return waiting.at.part && waiting.at.paragraph == i ? LITRYN_OK
                                                            : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_blocks_finish(&b->made->entries));
    *out = *litryn_text_cursor_seek_paragraph(c, b->made, i);
    return LITRYN_OK;
}

/* The last chunk, one the build made, stood at `from`, up to `end` at least: what is held of it
 * counts from there. */
static void last_stands(litryn_text_build *b, size_t from, size_t end)
{
    litryn_text_part *p = writable(b->last.part);
    litryn_text_base *at = &b->last.at;
    const size_t moved = at->source - from; /* Modular where it had no place. */
    const size_t past = p->flags & LITRYN_TEXT_PART_POSITIONED ? p->end + moved : 0;
    const size_t over = end > from ? end - from : 0;
    litryn_text_object *objects = (litryn_text_object *)(uintptr_t)p->objects;
    for (size_t k = 0; k < p->supplier_count; ++k)
    {
        p->suppliers[k].origin_base +=
            litryn_text_supplier_positioned(&p->suppliers[k]) ? moved : 0;
    }
    for (size_t k = 0; k < p->object_count; ++k)
    {
        objects[k].origin.start += objects[k].origin.source_entry ? 0 : moved;
    }
    p->start += p->start != SIZE_MAX ? moved : 0;
    p->marker += p->marker != SIZE_MAX ? moved : 0;
    p->paragraph.marker_origin.start += p->flags & LITRYN_TEXT_PART_PLACED ? moved : 0;
    p->end = past > over ? past : over;
    p->flags |= (unsigned)LITRYN_TEXT_PART_POSITIONED;
    if (b->last.nodes)
    {
        ((litryn_text_nodes *)(uintptr_t)b->last.nodes)->position += moved;
    }
    at->source = from;
}

bool litryn_text_build_caret(litryn_text_build *b, litryn_flow_owner identity,
                             litryn_authored_handle body, litryn_authored_origin origin)
{
    litryn_text_part *p = writable(b->last.part);
    if (!p || p->references != 1 || !p->paragraph.record || p->paragraph.record->object)
    {
        return false;
    }
    litryn_text_numbering numbers = litryn_text_build_numbering(b, b->last.at);
    p->paragraph.identity = identity;
    p->paragraph.identity.occurrence = litryn_text_number_occurrence(&numbers, identity.occurrence);
    p->paragraph.owner = body;
    p->paragraph.marker_origin = origin;
    writable_record(p)->transient = true;
    p->flags |= numbering_flags(&numbers);
    if (!marker_placed(&p->paragraph))
    {
        return true;
    }
    const size_t stands = b->last.at.source;
    last_stands(
        b, p->flags & LITRYN_TEXT_PART_POSITIONED && stands < origin.start ? stands : origin.start,
        origin.start + 1);
    p->marker = p->paragraph.marker_origin.start = origin.start - b->last.at.source;
    p->flags |= (unsigned)LITRYN_TEXT_PART_PLACED;
    return true;
}

/* The waiting chunk at `w`, after so many entries' records. */
static void back_to(litryn_text_back *k, const litryn_text_waiting *w)
{
    const litryn_text_chunk *c = w->part->chunk;
    k->at = (litryn_text_place){.of = k->at.of,
                                .build = k->at.build,
                                .part = w->part,
                                .chunk = c,
                                .index = k->at.index - 1,
                                .logical = k->at.logical - c->byte_count,
                                .item = k->at.item - c->item_count,
                                .mapping = k->at.mapping - c->mapping_count,
                                .paragraph = k->at.paragraph - begins(k->at.part),
                                .base = w->at};
}

bool litryn_text_build_back(const litryn_text_build *b, litryn_text_back *k)
{
    const size_t closed = litryn_text_sequence_count(b->made);
    if (!k->begun)
    {
        k->begun = true;
        k->at = litryn_text_build_end(b);
    }
    if (!k->at.index)
    {
        return false;
    }
    if (k->at.index > closed)
    {
        const litryn_text_waiting *w = waiting_at(b, k->at.index - closed);
        if (!w)
        {
            return false;
        }
        back_to(k, w);
        return true;
    }
    const litryn_text_entry *e = litryn_blocks_made(&b->made->entries, k->at.index - 1);
    /* The base past the last entry: a waiting chunk's where there is one. */
    const litryn_text_base past =
        k->at.part ? k->at.base : base_past(b->made->first, b->made->entries.total);
    k->at = (litryn_text_place){.of = b->made,
                                .part = e->part,
                                .chunk = e->part->chunk,
                                .index = k->at.index - 1,
                                .logical = k->at.logical - e->bytes,
                                .item = k->at.item - e->items,
                                .mapping = k->at.mapping - e->mappings,
                                .paragraph = k->at.paragraph - begins(k->at.part),
                                /* Modular: exact either way. */
                                .base = {.source = past.source - e->advance.source,
                                         .occurrence = past.occurrence - e->advance.occurrence,
                                         .context = past.context - e->advance.context,
                                         .called = past.called - e->advance.called}};
    return true;
}

bool litryn_text_build_back_begun(const litryn_text_build *b, litryn_text_back *k)
{
    while (litryn_text_build_back(b, k))
    {
        k->at = begins(k->at.part) ? k->at : begun_at(&k->at, k->at.paragraph);
        if (k->at.part && k->at.part->paragraph.record)
        {
            return true;
        }
    }
    return false;
}

/* The first chunk whose own paragraph may stand in context `context`: the one after the last cut at
 * or before it. */
static size_t first_after_cut(const litryn_text_sequence *s, size_t context)
{
    const litryn_blocks *entries = &s->entries;
    if (context <= s->first.context)
    {
        return 0;
    }
    const size_t unit = context - s->first.context;
    size_t before = entries->total[SUM_CONTEXTS];
    litryn_blocks_place place;
    if (unit < before)
    {
        litryn_blocks_place_of(entries, SUM_CONTEXTS, unit, &place);
        before = place.prefix[SUM_CONTEXTS];
    }
    if (!before)
    {
        return 0;
    }
    litryn_blocks_place_of(entries, SUM_CONTEXTS, before - 1, &place);
    return place.index + 1;
}

size_t litryn_text_sequence_first_in(const litryn_text_sequence *s, size_t context, size_t last)
{
    /* One that goes on there began before the cut, in a context made before it. */
    size_t sum[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&s->entries, first_after_cut(s, context), sum);
    size_t low = sum[SUM_BEGUN];
    for (bool lowest = true; low < last; lowest = false) /* Most often the lowest stands there. */
    {
        const size_t i = lowest ? low : low + (last - low) / 2;
        litryn_blocks_place place;
        litryn_text_cursor c;
        litryn_blocks_place_of(&s->entries, SUM_BEGUN, i, &place);
        const litryn_text_place *p = stand(&c, s, &place);
        if (litryn_text_place_context_of(p, p->part->paragraph.context) >= context)
        {
            last = i;
        }
        else
        {
            low = i + 1;
        }
    }
    return last;
}

litryn_text_paragraph_record *litryn_text_part_record(const litryn_text_part *p)
{
    /* A part of another sequence is its too. */
    return p->references == 1 ? writable_record(p) : NULL;
}

void litryn_text_build_destroy(litryn_text_build *b)
{
    waiting_drop(&b->before);
    waiting_drop(&b->last);
    litryn_text_nodes_drop(b->scope);
    labels_drop(&b->labels);
    litryn_text_sequence_drop(b->made);
    *b = (litryn_text_build){0};
}

/* The written mappings nearest a byte of the document, from those read so far. */
typedef struct nearest
{
    size_t at;
    /* The one starting last at or before it (of two alike, the one giving the greater position):
     * where it starts, its position for `at`, whether it holds `at` (at its start or end, or
     * inside it where its bytes are as many as its text's) and whether it has any text. */
    bool found, held, texts;
    size_t start, position;
    bool reaches; /* Some mapping ends at or after it. */
    /* The one starting first at or after it (of two alike, the earlier in the text). */
    bool later;
    size_t later_start, later_position;
    size_t *visited;
} nearest;

/* Reads a chunk's written mappings. */
static void read_chunk(nearest *n, const litryn_text_place *p)
{
    for (size_t m = 0; m < p->chunk->mapping_count; ++m)
    {
        const litryn_text_mapping_record r = litryn_text_chunk_mapping(p->chunk, m);
        if (n->visited)
        {
            ++*n->visited;
        }
        if (r.source_entry || !r.origin_length)
        {
            continue;
        }
        /* Modular, as the origins are. */
        const size_t from =
            p->part->suppliers[r.supplier].origin_base + r.origin_start + p->base.source;
        const size_t here = p->logical + r.logical_start;
        n->reaches = n->reaches || from >= n->at || r.origin_length >= n->at - from;
        if (from >= n->at && (!n->later || from < n->later_start ||
                              (from == n->later_start && here < n->later_position)))
        {
            n->later = true;
            n->later_start = from;
            n->later_position = here;
        }
        if (from > n->at)
        {
            continue;
        }
        const size_t into = n->at - from;
        const size_t stands = here + (into < r.logical_length ? into : r.logical_length);
        if (!n->found || from > n->start || (from == n->start && stands > n->position))
        {
            n->found = true;
            n->start = from;
            n->position = stands;
            /* A mapping of text written as it reads holds every byte of it; one written
             * otherwise (an atom's name, an escape) its edges alone. */
            n->held = into == 0 || into == r.origin_length ||
                      (into < r.origin_length && r.origin_length == r.logical_length);
            n->texts = r.logical_length != 0;
        }
    }
}

/* Reads chunk `i`'s written mappings but where it reaches past the next one, as those are read
 * together (nearest_to); whether one starts at or before `at`. */
static bool read_near(nearest *n, const litryn_text_sequence *s, litryn_text_cursor *c, size_t i)
{
    const litryn_text_place *p = litryn_text_place_at(c, s, i);
    if (!(entry_flags(&c->run[i - c->first]) & LITRYN_TEXT_PART_REACHES))
    {
        read_chunk(n, p);
    }
    return p->base.source + p->part->start <= n->at;
}

static nearest nearest_to(const litryn_text_sequence *s, size_t at, size_t *visited)
{
    nearest n = {.at = at, .visited = visited};
    const size_t count = litryn_text_sequence_count(s);
    litryn_text_cursor c = {0};
    for (size_t run = 0; run < count;)
    {
        const size_t end = run_end(s, run, count);
        const size_t past = standing(s, run, end, at, true, visited);
        for (size_t i = past; i > run;)
        {
            i = litryn_blocks_find_previous_flagged(&s->entries, i, LITRYN_TEXT_PART_WRITTEN);
            if (i == SIZE_MAX || i < run || read_near(&n, s, &c, i))
            {
                break;
            }
        }
        const size_t next = litryn_blocks_find_flagged(&s->entries, past, LITRYN_TEXT_PART_WRITTEN);
        if (next < end)
        {
            (void)read_near(&n, s, &c, next);
        }
        run = end;
    }
    for (size_t i = count ? litryn_blocks_find_flagged(&s->entries, 0, LITRYN_TEXT_PART_REACHES)
                          : SIZE_MAX;
         i != SIZE_MAX;
         i = litryn_blocks_find_flagged(&s->entries, i + 1, LITRYN_TEXT_PART_REACHES))
    {
        read_chunk(&n, litryn_text_place_at(&c, s, i));
    }
    return n;
}

bool litryn_text_source_position(const litryn_text_sequence *s, size_t at, size_t *position,
                                 size_t *visited)
{
    const nearest n = nearest_to(s, at, visited);
    *position = n.found ? n.position : *position;
    return n.found && n.reaches;
}

bool litryn_text_source_position_read_all(const litryn_text_sequence *s, size_t at,
                                          size_t *position)
{
    nearest n = {.at = at};
    litryn_text_cursor c = {0};
    for (size_t i = 0; i < litryn_text_sequence_count(s); ++i)
    {
        read_chunk(&n, litryn_text_place_at(&c, s, i));
    }
    *position = n.found ? n.position : *position;
    return n.found && n.reaches;
}

bool litryn_text_source_before(const litryn_text_sequence *s, size_t at, size_t *position,
                               bool *held, size_t *visited)
{
    const nearest n = nearest_to(s, at, visited);
    *position = n.found ? n.position : *position;
    *held = n.held;
    return n.found;
}

bool litryn_text_source_around(const litryn_text_sequence *s, size_t at, size_t *before, bool *held,
                               size_t *after, bool *later, size_t *visited)
{
    const nearest n = nearest_to(s, at, visited);
    *before = n.found ? n.position : *before;
    *held = n.held && (n.texts || n.start == at);
    *later = n.later && !(n.found && *held);
    *after = *later ? n.later_position : *after;
    return n.found;
}

/* Whether chunk `i` marks byte `at`, into *found: SIZE_MAX - 1 once two do. */
static bool marks(const litryn_text_sequence *s, size_t i, size_t at, size_t *found)
{
    const size_t marker = entry_of(s, i)->part->marker;
    const size_t stands = base_of(s, i).source;
    if (marker != SIZE_MAX && stands + marker == at && *found != i)
    {
        *found = *found == SIZE_MAX ? i : SIZE_MAX - 1;
    }
    return stands == at;
}

size_t litryn_text_source_marker(const litryn_text_sequence *s, size_t at, size_t *visited)
{
    size_t found = SIZE_MAX;
    const size_t count = litryn_text_sequence_count(s);
    for (size_t run = 0; run < count;)
    {
        const size_t end = run_end(s, run, count);
        size_t i = standing(s, run, end, at, true, visited);
        while (i > run && marks(s, i - 1, at, &found))
        {
            --i;
        }
        run = end;
    }
    for (size_t i = count ? litryn_blocks_find_flagged(&s->entries, 0, LITRYN_TEXT_PART_REACHES)
                          : SIZE_MAX;
         i != SIZE_MAX;
         i = litryn_blocks_find_flagged(&s->entries, i + 1, LITRYN_TEXT_PART_REACHES))
    {
        (void)marks(s, i, at, &found);
    }
    return found < SIZE_MAX - 1 ? paragraph_in(s, found) : SIZE_MAX;
}
