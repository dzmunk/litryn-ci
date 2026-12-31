#include "test.h"
#include "text_notes.h"
#include "text_sequence.h"

#include <stdlib.h>
#include <string.h>

/* A model text and its edits. Each paragraph is a run of source bytes, some in several chunks, some
 * with a note's body standing inside them whose chunk comes after every paragraph's, half of those
 * bodies showing none of their own bytes, with one that never does behind it, some only a marker. A
 * sequence made by taking what an edit left from the last one is compared with one made from the
 * model alone, chunk after chunk. */
enum
{
    PARAGRAPHS = 400,
    ROUNDS = 60,
    CHUNKS = 200000,
    MORE = 3 /* A paragraph goes on in so many chunks at most. */
};

typedef struct made_chunk
{
    litryn_text_chunk chunk;
    litryn_text_chunk_reach reach[2];
    litryn_text_mapping_record mapping[2];
    litryn_text_item_record item;
} made_chunk;

static made_chunk *pool;
static size_t pooled;

/* A chunk of a first written run, and a second one when `second`; `written` false: of one byte the
 * source does not hold. Neither run: no record at all. */
static const litryn_text_chunk *chunk_new(size_t first, size_t second, bool written)
{
    made_chunk *m = pooled < CHUNKS ? &pool[pooled++] : NULL;
    if (!m)
    {
        return NULL;
    }
    const size_t lengths[] = {first, second};
    const size_t n = second ? 2 : first ? 1 : 0;
    size_t at = 0;
    for (size_t k = 0; k < n; ++k)
    {
        const bool holds = written && lengths[k];
        m->reach[k] = (litryn_text_chunk_reach){.start = holds ? 0 : INT64_MAX,
                                                .empty_start = INT64_MAX,
                                                .end = holds ? (int64_t)lengths[k] : INT64_MIN,
                                                .mapped = true,
                                                .itemed = k == 0};
        m->mapping[k] = (litryn_text_mapping_record){.supplier = k,
                                                     .source_entry = written ? 0 : 1,
                                                     .origin_length = written ? lengths[k] : 0,
                                                     .logical_start = at,
                                                     .logical_length = lengths[k]};
        at += lengths[k];
    }
    m->item = (litryn_text_item_record){.logical_length = at, .mapping_count = n};
    m->chunk = (litryn_text_chunk){.references = 1,
                                   .item_count = n != 0,
                                   .mapping_count = n,
                                   .byte_count = at,
                                   .supplier_count = n,
                                   .wide_items = &m->item,
                                   .wide_mappings = m->mapping,
                                   .reaches = m->reach};
    return &m->chunk;
}

/* One of a paragraph that goes on with it, or that the next one does. */
static const litryn_text_chunk *chunk_part(size_t bytes, bool goes_on, bool parted)
{
    const litryn_text_chunk *c = chunk_new(bytes, 0, true);
    if (c)
    {
        pool[pooled - 1].chunk.goes_on = goes_on;
        pool[pooled - 1].chunk.parted = parted;
    }
    return c;
}

/* A chunk a paragraph goes on in, and where it stood in the last text, SIZE_MAX a new one. */
typedef struct paragraph_part
{
    size_t bytes;
    const litryn_text_chunk *chunk;
    size_t was;
} paragraph_part;

/* Whether it shows bytes the source holds, or none at all. */
static bool holds_source(const litryn_text_chunk *c)
{
    return !c->mapping_count || !c->wide_mappings[0].source_entry;
}

typedef struct paragraph
{
    size_t before, note, after; /* Its bytes, a note's body between them (0: none). */
    const litryn_text_chunk *own, *body, *tail;
    size_t was; /* Its place in the last model, SIZE_MAX a new one's. */
    size_t parts;
    paragraph_part more[MORE];
} paragraph;

/* Chunk `k` of a paragraph's text made again. */
static void remake(paragraph *p, size_t k)
{
    if (k)
    {
        paragraph_part *m = &p->more[k - 1];
        m->chunk = chunk_part(m->bytes, true, k < p->parts);
        m->was = SIZE_MAX;
    }
    else
    {
        p->own =
            p->parts ? chunk_part(p->before, false, true) : chunk_new(p->before, p->after, true);
    }
}

typedef struct model
{
    paragraph at[2 * PARAGRAPHS];
    size_t count;
} model;

/* A chunk where it stands in a model's text. */
typedef struct standing
{
    const litryn_text_chunk *chunk;
    litryn_text_supplier suppliers[2];
    bool caret;       /* The caret stands in its paragraph, which holds nothing. */
    size_t low, high; /* The source bytes it is written over, or its marker's. */
    size_t occurrence;
    size_t paragraph; /* The text's, a note's body and what is behind it one each. */
} standing;

enum
{
    GAP = 2,
    SCOPE = 3, /* The occurrences and contexts of the scope around every chunk. */
    STANDINGS = 2 * PARAGRAPHS * (MORE + 1)
};

typedef struct flat
{
    standing at[STANDINGS];
    size_t count;
    size_t begun[STANDINGS]; /* The chunk each of the text's paragraphs begins in. */
    size_t paragraphs;
    size_t own[2 * PARAGRAPHS], body[2 * PARAGRAPHS]; /* Each of the model's chunks. */
} flat;

static size_t first_bytes(const paragraph *p)
{
    return p->before + p->note + p->after;
}

static size_t paragraph_bytes(const paragraph *p)
{
    size_t bytes = first_bytes(p);
    for (size_t k = 0; k < p->parts; ++k)
    {
        bytes += p->more[k].bytes;
    }
    return bytes;
}

static litryn_text_supplier supplier_of(size_t occurrence, bool written, size_t at)
{
    return (litryn_text_supplier){
        .owner = {.domain = written ? LITRYN_FLOW_AUTHORED : LITRYN_FLOW_GENERATED,
                  .occurrence = written ? occurrence : 1},
        .context = written ? occurrence : 2,
        .origin_base = written ? at : 7};
}

/* One more chunk. */
static void stand(flat *f, standing s)
{
    if (!s.chunk->goes_on)
    {
        f->begun[f->paragraphs++] = f->count;
    }
    s.paragraph = f->paragraphs - 1;
    f->at[f->count++] = s;
}

static void flatten(const model *m, flat *f)
{
    f->count = f->paragraphs = 0;
    size_t at = 10;
    size_t occurrence = SCOPE;
    for (size_t pass = 0; pass < 2; ++pass)
    {
        at = 10;
        for (size_t i = 0; i < m->count; ++i)
        {
            const paragraph *p = &m->at[i];
            const size_t inside = at + p->before;
            if (pass == 0)
            {
                f->own[i] = f->count;
                const bool empty = !paragraph_bytes(p);
                stand(f, (standing){.chunk = p->own,
                                    .suppliers = {supplier_of(occurrence, true, at),
                                                  supplier_of(occurrence, true, inside + p->note)},
                                    .caret = empty,
                                    .low = at,
                                    .high = at + (empty ? 1 : first_bytes(p)),
                                    .occurrence = occurrence});
                ++occurrence;
                size_t part = at + first_bytes(p);
                for (size_t k = 0; k < p->parts; ++k)
                {
                    const size_t past = part + p->more[k].bytes;
                    stand(f, (standing){.chunk = p->more[k].chunk,
                                        .suppliers = {supplier_of(occurrence, true, part)},
                                        .low = part,
                                        .high = past,
                                        .occurrence = occurrence});
                    ++occurrence;
                    part = past;
                }
            }
            else if (p->note)
            {
                f->body[i] = f->count;
                stand(f, (standing){
                             .chunk = p->body,
                             .suppliers = {supplier_of(occurrence, holds_source(p->body), inside)},
                             .low = inside,
                             .high = inside + p->note,
                             .occurrence = occurrence});
                stand(f, (standing){.chunk = p->tail,
                                    .suppliers = {supplier_of(occurrence, false, 0)},
                                    .low = inside + p->note,
                                    .high = inside + p->note + 1,
                                    .occurrence = occurrence + 1});
                occurrence += 2;
            }
            at += paragraph_bytes(p) + GAP + (paragraph_bytes(p) == 0);
        }
    }
}

/* The inline objects of a chunk: as many as its bytes say, each where it is written. */
static size_t objects_of(const standing *s, litryn_text_object out[2])
{
    const size_t bytes = s->chunk->byte_count;
    const size_t count = !holds_source(s->chunk) || s->caret || bytes < 6 ? 0 : bytes % 3;
    for (size_t k = 0; k < count; ++k)
    {
        const bool math = (bytes + k) % 2 != 0;
        out[k] = (litryn_text_object){.start = 3 * k,
                                      .resource = math ? "" : "picture",
                                      .artwork = !math,
                                      .math = math,
                                      .notation = (const unsigned char *)(math ? "x^2Font" : ""),
                                      .math_length = math ? 3 : 0,
                                      .math_family_length = math && k ? 4 : 0,
                                      .origin = {.start = s->low + 3 * k, .length = 1}};
    }
    return count;
}

/* A cut before the chunk naming occurrence `n` first, which its context is as well. */
static void cut(litryn_text_build *b, size_t n)
{
    litryn_text_build_cut(b, n, n, NULL, NULL, 0);
}

static litryn_result add(litryn_text_build *b, litryn_allocator a, const standing *s)
{
    litryn_text_object objects[2];
    const size_t object_count = objects_of(s, objects);
    cut(b, s->occurrence);
    litryn_text_build_written(b, s->low);
    const litryn_text_paragraph_record record = {
        .kind = s->caret ? LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY : LITRYN_TEXT_PARAGRAPH_TEXT,
        .paragraph_defaults = &litryn_typography_no_paragraph};
    const litryn_text_paragraph p = {
        .record = &record,
        .identity = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = s->occurrence},
        .context = s->occurrence,
        .logical_length = s->chunk->byte_count,
        .item_count = s->chunk->item_count,
        .mapping_count = s->chunk->mapping_count,
        .marker_origin = {.start = s->caret ? s->low : 0}};
    return litryn_text_build_add(b, a,
                                 &(litryn_text_made){.chunk = s->chunk,
                                                     .suppliers = s->suppliers,
                                                     .paragraph = s->chunk->goes_on ? NULL : &p,
                                                     .objects = objects,
                                                     .object_count = object_count});
}

static litryn_result build_whole(litryn_allocator a, const flat *f, litryn_text_build *b)
{
    cut(b, SCOPE);
    for (size_t i = 0; i < f->count; ++i)
    {
        const litryn_result r = add(b, a, &f->at[i]);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return litryn_text_build_finish(b);
}

/* The chunk of `now` a chunk of `f` was, untouched by the edit: SIZE_MAX for none. */
static size_t untouched(const flat *was, const flat *f, size_t i, const size_t *from,
                        const litryn_edit_index *source)
{
    const size_t j = from[i];
    size_t now = 0;
    if (j == SIZE_MAX || was->at[j].chunk != f->at[i].chunk)
    {
        return SIZE_MAX;
    }
    const standing *s = &was->at[j];
    return litryn_edit_index_interval(source, s->low, s->high - s->low, &now) != LITRYN_EDIT_INSIDE
               ? j
               : SIZE_MAX;
}

static litryn_result build_edited(litryn_allocator a, const litryn_text_sequence *last,
                                  const flat *was, const flat *f, const size_t *from,
                                  const litryn_edit_index *source, litryn_text_build *b,
                                  size_t *restated, litryn_vector *edges, bool *refused)
{
    cut(b, SCOPE);
    for (size_t i = 0; i < f->count;)
    {
        const size_t first = untouched(was, f, i, from, source);
        litryn_result r;
        if (first == SIZE_MAX)
        {
            r = add(b, a, &f->at[i++]);
        }
        else
        {
            if (i)
            {
                cut(b, f->at[i].occurrence);
            }
            size_t end = first;
            while (i < f->count && untouched(was, f, i, from, source) == end)
            {
                ++i;
                ++end;
            }
            r = litryn_text_build_take(b, a, last, first, end, source, restated, edges, refused);
        }
        if (r != LITRYN_OK || *refused)
        {
            return r;
        }
    }
    return litryn_text_build_finish(b);
}

static unsigned long long random_state = 88172645463325252ull;

static size_t below(size_t n)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (size_t)(random_state % n);
}

static paragraph paragraph_new(void)
{
    const size_t kind = below(6);
    const bool note = kind == 0;
    paragraph p = {.before = kind == 1 ? 0 : 3 + below(40),
                   .note = note ? 4 + below(20) : 0,
                   .after = note ? 3 + below(40) : 0,
                   .was = SIZE_MAX,
                   .parts = kind == 2 ? 1 + below(MORE) : 0};
    p.body = note ? chunk_new(p.note, 0, below(2)) : NULL;
    p.tail = note ? chunk_new(1, 0, false) : NULL;
    remake(&p, 0);
    for (size_t k = 0; k < p.parts; ++k)
    {
        p.more[k].bytes = 2 + below(30);
        remake(&p, k + 1);
    }
    return p;
}

/* A chunk that paragraph `p`, at byte `low` of the source, goes on in grown, or made the first of
 * another one, `rest`, with those after it: what that edits. */
static litryn_edit_range part_edited(paragraph *p, size_t low, paragraph *rest)
{
    const size_t k = below(p->parts);
    paragraph_part *const part = &p->more[k];
    size_t at = low + first_bytes(p);
    for (size_t i = 0; i < k; ++i)
    {
        at += p->more[i].bytes;
    }
    if (below(2))
    {
        const size_t length = 1 + below(5);
        part->bytes += length;
        remake(p, k + 1);
        return (litryn_edit_range){at + 1, at + 1, length};
    }
    *rest = (paragraph){.before = part->bytes, .was = SIZE_MAX, .parts = p->parts - k - 1};
    memcpy(rest->more, part + 1, rest->parts * sizeof(*part));
    remake(rest, 0);
    p->parts = k;
    remake(p, k);
    return (litryn_edit_range){at, at, GAP};
}

/* Whether paragraph `p` can go on with the next one's text. */
static bool joins(const paragraph *p, const paragraph *with)
{
    return p->before && !p->note && with->before && !with->note && p->parts + with->parts < MORE;
}

static void join(paragraph *p, const paragraph *with)
{
    const size_t k = p->parts;
    p->more[p->parts++] = (paragraph_part){.bytes = with->before};
    memcpy(p->more + p->parts, with->more, with->parts * sizeof(*with->more));
    p->parts += with->parts;
    remake(p, k);
    remake(p, k + 1);
}

/* `m` edited in `edits` places or fewer, each stated in `map`: a paragraph's text or its note's
 * grown, a run of paragraphs replaced as one, one taken out, one put in, one parted where a chunk
 * of it begins and one joined with the next. */
static bool edit(model *m, const flat *was, size_t edits, litryn_edit_map *map)
{
    static model next;
    next.count = 0;
    const size_t each = m->count / edits + 1;
    for (size_t i = 0; i < m->count; ++i)
    {
        for (size_t k = 0; k < m->at[i].parts; ++k)
        {
            m->at[i].more[k].was = was->own[i] + 1 + k;
        }
    }
    for (size_t i = 0; i < m->count; ++i)
    {
        paragraph p = m->at[i];
        paragraph rest = {0};
        p.was = i;
        const size_t low = was->at[was->own[i]].low;
        const size_t size = paragraph_bytes(&p);
        const size_t whole = size + GAP + !size;
        const size_t op = below(each) == 0 && next.count + 8 < 2 * PARAGRAPHS ? 1 + below(6) : 0;
        litryn_edit_range r = {low, low, 0};
        if (op == 1 && p.before)
        {
            r = (litryn_edit_range){low + 1, low + 1, 1 + below(5)};
            p.before += r.length;
            remake(&p, 0);
        }
        else if (op == 2 && p.parts)
        {
            r = part_edited(&p, low, &rest);
        }
        else if (op == 2 && p.note)
        {
            const size_t at = low + p.before + 1;
            r = (litryn_edit_range){at, at + 1, below(6)};
            p.note += r.length - 1;
            p.body = chunk_new(p.note, 0, true);
        }
        else if (op == 3 && i + 4 < m->count && next.count + 4 < 2 * PARAGRAPHS)
        {
            /* Every chunk of these is made again: none stands where it was replaced. */
            const size_t last = i + below(4);
            r.end = was->at[was->own[last] + m->at[last].parts].high;
            for (size_t k = i; k <= last; ++k)
            {
                paragraph q = m->at[k];
                q.was = k;
                q.before += 1;
                for (size_t part = 0; part <= q.parts; ++part)
                {
                    remake(&q, part);
                }
                q.body = q.note ? chunk_new(q.note, 0, true) : NULL;
                r.length += paragraph_bytes(&q) + (k < last ? GAP : 0);
                next.at[next.count++] = q;
            }
            i = last;
        }
        else if (op == 4 && m->count > PARAGRAPHS / 2)
        {
            r.end = low + whole;
        }
        else if (op == 5)
        {
            const paragraph made = paragraph_new();
            const size_t bytes = paragraph_bytes(&made);
            r.length = bytes + GAP + !bytes;
            next.at[next.count++] = made;
        }
        else if (op == 6 && i + 1 < m->count && joins(&p, &m->at[i + 1]))
        {
            r = (litryn_edit_range){low + size, low + size + GAP, 0};
            join(&p, &m->at[++i]);
        }
        if (r.end > r.start || r.length)
        {
            CHECK(litryn_edit_map_state(map, LITRYN_EDIT_SOURCE, r.start, r.end, r.length) ==
                  LITRYN_OK);
        }
        if (op != 3 || !(r.end > r.start))
        {
            if (op != 4 || !(r.end > r.start))
            {
                next.at[next.count++] = p;
            }
        }
        if (rest.before)
        {
            next.at[next.count++] = rest;
        }
    }
    *m = next;
    return pooled < CHUNKS;
}

/* Each chunk of `f` in the last text. */
static void origins(const model *m, const flat *was, const flat *f, size_t *from)
{
    for (size_t i = 0; i < f->count; ++i)
    {
        from[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < m->count; ++i)
    {
        const paragraph *p = &m->at[i];
        for (size_t k = 0; k < p->parts; ++k)
        {
            from[f->own[i] + 1 + k] = p->more[k].was;
        }
        if (p->was == SIZE_MAX)
        {
            continue;
        }
        from[f->own[i]] = was->own[p->was];
        if (p->note)
        {
            from[f->body[i]] = was->body[p->was];
            from[f->body[i] + 1] = was->body[p->was] + 1;
        }
    }
}

/* Its inline objects against the model's: one after another, from any byte and at any. */
static bool objects_agree(const litryn_text_sequence *s, const flat *f)
{
    litryn_text_object_cursor o = litryn_text_sequence_object(s, 0);
    const size_t probe = below(400);
    size_t logical = 0;
    size_t from = SIZE_MAX;
    const litryn_text_object *held = NULL;
    for (size_t i = 0; i < f->count; ++i)
    {
        litryn_text_object expected[2];
        const size_t count = objects_of(&f->at[i], expected);
        for (size_t k = 0; k < count; ++k)
        {
            const size_t start = logical + 3 * k;
            CHECK(o.object && o.logical_start == start &&
                  litryn_text_object_same(o.object, &expected[k]) &&
                  litryn_text_object_origin(&o).start == expected[k].origin.start &&
                  (expected[k].math ? o.object->notation != expected[k].notation
                                    : o.object->resource != expected[k].resource));
            from = start >= probe && from == SIZE_MAX ? start : from;
            held = probe >= start && probe < start + 3 ? o.object : held;
            litryn_text_object_next(&o);
        }
        logical += f->at[i].chunk->byte_count;
    }
    const litryn_text_object_cursor at = litryn_text_sequence_object(s, probe);
    CHECK(!o.object && (at.object ? at.logical_start == from : from == SIZE_MAX));
    CHECK(litryn_text_sequence_object_holding(s, probe, NULL) == held);
    return true;
}

/* What the text's chunks before one hold. */
typedef struct chunk_sums
{
    size_t logical, item, mapping;
} chunk_sums;

/* The place of a chunk of text `f`, `before` what each chunk stands behind, and its paragraph. */
static bool place_agrees(const litryn_text_place *p, const flat *f, const chunk_sums *before)
{
    const size_t i = p->index;
    const standing *x = &f->at[i];
    CHECK(p->chunk == x->chunk && p->logical == before[i].logical && p->item == before[i].item &&
          p->mapping == before[i].mapping && p->paragraph == x->paragraph);
    const size_t next = x->paragraph + 1;
    const chunk_sums *first = &before[f->begun[x->paragraph]];
    const chunk_sums *past = &before[next < f->paragraphs ? f->begun[next] : f->count];
    const standing *b = &f->at[f->begun[x->paragraph]];
    const litryn_text_paragraph q = litryn_text_place_paragraph(p);
    CHECK(q.record && q.identity.occurrence == b->occurrence && q.context == b->occurrence &&
          q.logical_start == first->logical && q.first_item == first->item &&
          q.first_mapping == first->mapping && q.logical_length == past->logical - first->logical &&
          q.item_count == past->item - first->item &&
          q.mapping_count == past->mapping - first->mapping &&
          q.marker_origin.start == (b->caret ? b->low : 0));
    return true;
}

/* The first paragraph from `from` on with a chunk that goes on. */
static size_t parted_from(const flat *f, size_t from)
{
    for (size_t i = from < f->paragraphs ? f->begun[from] : f->count; i < f->count; ++i)
    {
        if (f->at[i].chunk->goes_on)
        {
            return f->at[i].paragraph;
        }
    }
    return SIZE_MAX;
}

/* What the sequence says against the model: places, suppliers, markers and source positions. */
static bool agrees(const litryn_text_sequence *s, const flat *f)
{
    static chunk_sums before[STANDINGS + 1];
    for (size_t i = 0; i < f->count; ++i)
    {
        const litryn_text_chunk *c = f->at[i].chunk;
        before[i + 1] = (chunk_sums){.logical = before[i].logical + c->byte_count,
                                     .item = before[i].item + c->item_count,
                                     .mapping = before[i].mapping + c->mapping_count};
    }
    CHECK(litryn_text_sequence_count(s) == f->count &&
          litryn_text_sequence_begun(s) == f->paragraphs);
    litryn_text_cursor forward = {0};
    litryn_text_cursor any = {0};
    litryn_text_cursor near = {0};
    litryn_text_cursor in_order = {0};
    CHECK(objects_agree(s, f));
    for (size_t i = 0; i < f->count; ++i)
    {
        const standing *x = &f->at[i];
        const chunk_sums sum = before[i];
        const litryn_text_place *p = litryn_text_place_at(&forward, s, i);
        CHECK(p->index == i && place_agrees(p, f, before) && p->base.source == x->low);
        for (size_t k = 0; k < x->chunk->supplier_count; ++k)
        {
            const litryn_text_supplier got = litryn_text_place_supplier(p, k);
            CHECK(got.owner.occurrence == x->suppliers[k].owner.occurrence &&
                  got.context == x->suppliers[k].context &&
                  got.context == litryn_text_place_context(p, k) &&
                  got.origin_base == x->suppliers[k].origin_base);
        }
        CHECK(litryn_text_place_paragraph(p).record ==
              litryn_text_cursor_paragraph(&any, s, x->paragraph));
        CHECK(litryn_text_place_of_paragraph(&in_order, s, x->paragraph)->index ==
              f->begun[x->paragraph]);
        if (x->chunk->item_count)
        {
            CHECK(litryn_text_place_of_item(&any, s, sum.item)->index == i &&
                  litryn_text_place_of_mapping(&any, s, sum.mapping)->index == i);
        }
        CHECK(place_agrees(litryn_text_place_at(&any, s, below(f->count)), f, before));
        const size_t begun = below(f->paragraphs);
        CHECK(litryn_text_place_of_paragraph(&any, s, begun)->index == f->begun[begun]);
        /* One a few chunks away, on either side, is where a cursor from nothing finds it. */
        const size_t shifted = i + below(25);
        const size_t beside = shifted < 12               ? 0
                              : shifted - 12 >= f->count ? f->count - 1
                                                         : shifted - 12;
        const litryn_text_place *walked = litryn_text_place_at(&near, s, beside);
        litryn_text_cursor alone = {0};
        const litryn_text_place *found = litryn_text_place_at(&alone, s, walked->index);
        CHECK(walked->part == found->part && walked->logical == found->logical &&
              walked->item == found->item && walked->mapping == found->mapping &&
              walked->paragraph == found->paragraph && walked->base.source == found->base.source &&
              walked->base.occurrence == found->base.occurrence &&
              walked->base.context == found->base.context);
    }
    for (size_t k = 0; k < 200; ++k)
    {
        const standing *x = &f->at[below(f->count)];
        const size_t at = x->low + below(x->high - x->low + 2);
        size_t found = 0;
        size_t read = 0;
        size_t visited = 0;
        const bool here = litryn_text_source_position(s, at, &found, &visited);
        CHECK(here == litryn_text_source_position_read_all(s, at, &read) &&
              (!here || found == read) && visited < 200);
        size_t marked = SIZE_MAX;
        for (size_t i = 0; i < f->count; ++i)
        {
            marked = f->at[i].caret && f->at[i].low == at ? f->at[i].paragraph : marked;
        }
        CHECK(litryn_text_source_marker(s, at, &visited) == marked);
        const size_t from = below(f->paragraphs + 1);
        CHECK(litryn_text_sequence_find_paragraph(s, from, LITRYN_TEXT_PART_GOES_ON) ==
              parted_from(f, from));
    }
    return true;
}

/* How far chunk `i` of `made` starts from where chunk `was` of `last` did, in the source. */
static size_t source_moved(const litryn_text_sequence *last, size_t was,
                           const litryn_text_sequence *made, size_t i)
{
    litryn_text_cursor at = {0};
    const size_t now = litryn_text_place_at(&at, made, i)->base.source;
    at = (litryn_text_cursor){0};
    return now - litryn_text_place_at(&at, last, was)->base.source;
}

/* Chunks taken one after another moved alike in the source, but past an edge. */
static bool edges_tell(const litryn_text_sequence *last, const flat *was,
                       const litryn_text_sequence *made, const flat *now, const size_t *from,
                       const litryn_edit_index *source, const litryn_vector *edges)
{
    const size_t *edge = edges->data;
    size_t k = 0;
    for (size_t i = 0; i + 1 < now->count; ++i)
    {
        const size_t a = untouched(was, now, i, from, source);
        const size_t b = untouched(was, now, i + 1, from, source);
        if (k < edges->length && edge[k] == i)
        {
            ++k;
            CHECK(k == edges->length || edge[k] > i);
            continue;
        }
        CHECK(a == SIZE_MAX || b != a + 1 ||
              source_moved(last, a, made, i) == source_moved(last, b, made, i + 1));
    }
    return k == edges->length;
}

static bool random_edits(void)
{
    static model m;
    static flat was;
    static flat now;
    static size_t from[STANDINGS];
    m.count = 0;
    while (m.count < PARAGRAPHS)
    {
        m.at[m.count++] = paragraph_new();
    }
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    flatten(&m, &was);
    litryn_text_build last = {0};
    CHECK(build_whole(a, &was, &last) == LITRYN_OK && agrees(last.made, &was));
    for (size_t round = 0; round < ROUNDS; ++round)
    {
        litryn_edit_map map;
        litryn_edit_map_init(&map, litryn_allocator_system());
        CHECK(edit(&m, &was, round % 3 == 0 ? 1 : round % 3 == 1 ? 5 : 80, &map));
        map.known |= 1u << LITRYN_EDIT_SOURCE;
        const litryn_edit_index source = litryn_edit_map_index(&map, LITRYN_EDIT_SOURCE);
        flatten(&m, &now);
        origins(&m, &was, &now, from);
        litryn_text_build cold = {0};
        CHECK(build_whole(litryn_allocator_system(), &now, &cold) == LITRYN_OK);
        litryn_text_build warm = {0};
        size_t restated = 0;
        bool refused = false;
        litryn_vector edges = {0};
        CHECK(litryn_vector_init(&edges, litryn_allocator_system(), sizeof(size_t),
                                 _Alignof(size_t)) == LITRYN_OK);
        const size_t attempts = state.attempts;
        const size_t live = state.live_count;
        CHECK(build_edited(a, last.made, &was, &now, from, &source, &warm, &restated, &edges,
                           &refused) == LITRYN_OK &&
              !refused);
        CHECK(edges_tell(last.made, &was, warm.made, &now, from, &source, &edges));
        litryn_vector_destroy(&edges);
        CHECK(agrees(warm.made, &now) && litryn_text_sequence_equal(warm.made, cold.made) &&
              litryn_text_sequence_bytes(warm.made) == litryn_text_sequence_bytes(cold.made));
        /* Every allocation refused in turn leaves the last sequence and nothing else. */
        const size_t taken = state.attempts - attempts;
        litryn_text_build_destroy(&warm);
        CHECK(state.live_count == live);
        for (size_t fail = 1; round < 4 && fail <= taken; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            CHECK(build_edited(a, last.made, &was, &now, from, &source, &warm, &restated, NULL,
                               &refused) == LITRYN_ERROR_OUT_OF_MEMORY);
            litryn_text_build_destroy(&warm);
            CHECK(state.live_count == live && agrees(last.made, &was));
        }
        state.fail_on_attempt = 0;
        CHECK(build_edited(a, last.made, &was, &now, from, &source, &warm, &restated, NULL,
                           &refused) == LITRYN_OK);
        litryn_text_build_destroy(&last);
        CHECK(agrees(warm.made, &now));
        last = warm;
        litryn_text_build_destroy(&cold);
        litryn_edit_map_destroy(&map);
        was = now;
    }
    litryn_text_build_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS a text's chunks taken past edits are those made from the text alone, at every "
         "allocation refused");
    return true;
}

/* One insertion in a text of `count` paragraphs, each third with a note: the entries written again
 * do not grow with it, nor do the chunks held twice. */
static bool one_insertion(size_t count, size_t *restated, size_t *allocated)
{
    static standing at[3 * 20000];
    const litryn_text_chunk *own = chunk_new(20, 0, true);
    const litryn_text_chunk *noted = chunk_new(10, 5, true);
    const litryn_text_chunk *body = chunk_new(5, 0, true);
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t low = 10 + i * 22;
        const bool note = i % 3 == 0;
        at[n] = (standing){.chunk = note ? noted : own,
                           .suppliers = {supplier_of(SCOPE + n, true, low),
                                         supplier_of(SCOPE + n, true, low + 15)},
                           .low = low,
                           .high = low + 20,
                           .occurrence = SCOPE + n};
        ++n;
    }
    for (size_t i = 0; i < count; i += 3)
    {
        const size_t low = 20 + i * 22;
        at[n] = (standing){.chunk = body,
                           .suppliers = {supplier_of(SCOPE + n, true, low)},
                           .low = low,
                           .high = low + 5,
                           .occurrence = SCOPE + n};
        ++n;
    }
    litryn_text_build last = {0};
    cut(&last, SCOPE);
    for (size_t i = 0; i < n; ++i)
    {
        CHECK(add(&last, a, &at[i]) == LITRYN_OK);
    }
    CHECK(litryn_text_build_finish(&last) == LITRYN_OK);
    /* Paragraph 4 made again two bytes longer. */
    litryn_edit_range range = {at[4].low + 1, at[4].low + 1, 2};
    size_t moved = 0;
    const litryn_edit_index source = {&range, &moved, 1};
    litryn_text_build next = {0};
    bool refused = false;
    *restated = 0;
    const size_t attempts = state.attempts;
    CHECK(litryn_text_build_take(&next, a, last.made, 0, 4, &source, restated, NULL, &refused) ==
          LITRYN_OK);
    at[4].chunk = chunk_new(22, 0, true);
    CHECK(add(&next, a, &at[4]) == LITRYN_OK);
    cut(&next, at[5].occurrence);
    CHECK(litryn_text_build_take(&next, a, last.made, 5, n, &source, restated, NULL, &refused) ==
              LITRYN_OK &&
          !refused && litryn_text_build_finish(&next) == LITRYN_OK);
    *allocated = state.attempts - attempts;
    for (size_t i = 0; i < n; ++i)
    {
        const litryn_text_place *p = litryn_text_place_at(&(litryn_text_cursor){0}, next.made, i);
        CHECK(litryn_text_place_supplier(p, 0).origin_base ==
              at[i].suppliers[0].origin_base + (at[i].low > at[4].low ? 2 : 0));
    }
    litryn_text_build_destroy(&next);
    litryn_text_build_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool locality(void)
{
    size_t restated[3];
    size_t allocated[3];
    static const size_t counts[] = {300, 2000, 20000};
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(one_insertion(counts[k], &restated[k], &allocated[k]));
    }
    /* The index is deeper by a few levels, and each place it is put together at makes one path to
     * the end of the part before it and two to the start of the part after it again. */
    CHECK(restated[0] == restated[1] && restated[1] == restated[2] && restated[0] <= 2 &&
          allocated[2] <= allocated[0] + 40);
    puts("PASS an insertion writes the same entries again at 300, 2,000 and 20,000 paragraphs");
    return true;
}

/* A chunk naming what another one made stands only where that did not move, one inside what the
 * edit replaced nowhere, and one of unknown extent never. */
static bool refusals(void)
{
    const litryn_text_chunk *own = chunk_new(20, 0, true);
    made_chunk *opaque = (made_chunk *)(uintptr_t)chunk_new(20, 0, true);
    const litryn_text_chunk *unwritten = chunk_new(20, 0, false);
    CHECK(own && opaque && unwritten);
    opaque->chunk.reaches = NULL;
    const litryn_allocator a = litryn_allocator_system();
    for (size_t kind = 0; kind < 4; ++kind)
    {
        standing at[3];
        for (size_t i = 0; i < 3; ++i)
        {
            const bool written = i < 2 || kind != 3;
            const size_t low = 10 + 22 * i;
            at[i] = (standing){.chunk = !written              ? unwritten
                                        : kind == 2 && i == 2 ? &opaque->chunk
                                                              : own,
                               .suppliers = {supplier_of(SCOPE + i, written, low)},
                               .low = low,
                               .occurrence = SCOPE + i};
        }
        if (kind == 0)
        {
            at[2].suppliers[0].owner.occurrence = SCOPE;
        }
        litryn_text_build last = {0};
        cut(&last, SCOPE);
        CHECK(add(&last, a, &at[0]) == LITRYN_OK && add(&last, a, &at[1]) == LITRYN_OK &&
              add(&last, a, &at[2]) == LITRYN_OK && litryn_text_build_finish(&last) == LITRYN_OK);
        CHECK(litryn_text_place_supplier(
                  litryn_text_place_at(&(litryn_text_cursor){0}, last.made, 2), 0)
                  .owner.occurrence == at[2].suppliers[0].owner.occurrence);
        for (size_t t = 0; t < 2; ++t)
        {
            /* Nothing before it moved, then what this kind refuses: for the first, the chunk before
             * it left out. */
            const size_t from = kind == 1 ? 60 : kind == 3 ? 54 : 31;
            litryn_edit_range range = {from, from + (kind == 1 || kind == 3), 3};
            size_t moved = 0;
            const litryn_edit_index source = {&range, &moved, t && kind != 0};
            litryn_text_build next = {0};
            size_t restated = 0;
            bool refused = false;
            CHECK(litryn_text_build_take(&next, a, last.made, 0, t && kind == 0 ? 1 : 2, &source,
                                         &restated, NULL, &refused) == LITRYN_OK &&
                  !refused);
            CHECK(litryn_text_build_take(&next, a, last.made, 2, 3, &source, &restated, NULL,
                                         &refused) == LITRYN_OK &&
                  refused == (kind == 2 || t));
            litryn_text_build_destroy(&next);
        }
        litryn_text_build_destroy(&last);
    }
    puts("PASS a chunk bound to its place, inside a replacement or of unknown extent is refused");
    return true;
}

/* A label's paragraph whose body turns out empty holds the caret at the body's place, whether or
 * not the label has a position of its own and whatever stands before it: the text is the one made
 * knowing it. A walk back over what is made so far reads each paragraph where it stands. */
static bool carets(void)
{
    static const litryn_text_paragraph_record plain = {.paragraph_defaults =
                                                           &litryn_typography_no_paragraph};
    static const litryn_text_paragraph_record held = {
        .paragraph_defaults = &litryn_typography_no_paragraph, .transient = true};
    static const litryn_text_paragraph_record object = {
        .kind = LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY,
        .paragraph_defaults = &litryn_typography_no_paragraph,
        .object = true};
    const litryn_text_chunk *own = chunk_new(20, 0, true);
    const litryn_text_chunk *none = chunk_new(0, 0, true);
    const litryn_text_chunk *label[] = {chunk_new(2, 0, false), chunk_new(2, 0, true)};
    CHECK(own && none && label[0] && label[1]);
    const litryn_allocator a = litryn_allocator_system();
    for (size_t kind = 0; kind < 2 * 3 * 4; ++kind)
    {
        const bool written = kind % 2;
        const size_t before =
            kind / 2 % 4; /* So many paragraphs before it, each third an object. */
        const size_t place = kind / 8 ? kind / 8 == 1 ? 25 : 500 : 200;
        litryn_text_build made[2] = {0};
        for (size_t warm = 0; warm < 2; ++warm)
        {
            litryn_text_build *b = &made[warm];
            cut(b, SCOPE);
            for (size_t i = 0; i < before + 2; ++i)
            {
                const bool here = i == before;
                const bool picture = i < before && i % 3 == 1;
                const litryn_text_chunk *c = here ? label[written] : picture ? none : own;
                const litryn_text_supplier s =
                    supplier_of(SCOPE + i, !here || written, 100 + 22 * i);
                litryn_text_paragraph p = {
                    .record = picture         ? &object
                              : here && !warm ? &held
                                              : &plain,
                    .identity = {.domain = LITRYN_FLOW_AUTHORED,
                                 .occurrence = here && !warm ? SCOPE : SCOPE + i},
                    .logical_length = c->byte_count,
                    .item_count = c->item_count,
                    .mapping_count = c->mapping_count,
                    .marker_origin = {.start = picture         ? 100 + 22 * i
                                               : here && !warm ? place
                                                               : 0}};
                litryn_text_build_written(b, 100 + 22 * i);
                CHECK(
                    litryn_text_build_add(
                        b, a, &(litryn_text_made){.chunk = c, .suppliers = &s, .paragraph = &p}) ==
                    LITRYN_OK);
                if (here && warm)
                {
                    CHECK(litryn_text_build_caret(
                        b, (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED, .occurrence = SCOPE},
                        (litryn_authored_handle){0}, (litryn_authored_origin){.start = place}));
                }
                litryn_text_back back = {0};
                for (size_t k = i + 1; k-- > 0;)
                {
                    CHECK(litryn_text_build_back(b, &back) && back.at.index == k &&
                          litryn_text_place_paragraph(&back.at).logical_start == back.at.logical &&
                          litryn_text_part_record(back.at.part));
                    const bool other = k != before;
                    CHECK(!other || back.at.base.source == 100 + 22 * k);
                    CHECK(other ||
                          litryn_text_place_paragraph(&back.at).marker_origin.start == place);
                }
                CHECK(!litryn_text_build_back(b, &back));
            }
            CHECK(litryn_text_build_finish(b) == LITRYN_OK);
        }
        size_t visited = 0;
        CHECK(litryn_text_sequence_equal(made[0].made, made[1].made) &&
              litryn_text_source_marker(made[1].made, place, &visited) == before);
        litryn_text_build_destroy(&made[0]);
        litryn_text_build_destroy(&made[1]);
    }
    puts("PASS a label ended before its empty body holds the caret as one made knowing it");
    return true;
}

/* The first paragraph inside an element round a later one is found where stepping back chunk by
 * chunk finds it, wherever the text was cut between. */
static bool first_inside(void)
{
    enum
    {
        MADE = 2000,
        DEEP = 6
    };

    static const litryn_text_paragraph_record plain = {.paragraph_defaults =
                                                           &litryn_typography_no_paragraph};

    static struct
    {
        size_t open[DEEP + 1]; /* The contexts of the elements round it, the scope's first. */
        size_t depth;
    } at[MADE];

    const litryn_text_chunk *own = chunk_new(20, 0, true);
    CHECK(own);
    litryn_text_build b = {0};
    size_t contexts = SCOPE;
    size_t far = 0;
    cut(&b, SCOPE);
    for (size_t i = 0; i < MADE; ++i)
    {
        at[i] = at[i ? i - 1 : 0];
        size_t *const depth = &at[i].depth;
        if (below(3) == 0 && *depth < DEEP)
        {
            at[i].open[++*depth] = contexts++;
        }
        else if (*depth && below(*depth == 1 ? 400 : 3) == 0)
        {
            --*depth;
        }
        if (below(4) == 0)
        {
            cut(&b, contexts);
        }
        const litryn_text_supplier s = supplier_of(SCOPE + i, true, 100 + 22 * i);
        const litryn_text_paragraph p = {
            .record = &plain,
            .identity = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = SCOPE + i},
            .context = at[i].open[*depth],
            .logical_length = own->byte_count,
            .item_count = own->item_count,
            .mapping_count = own->mapping_count};
        CHECK(litryn_text_build_add(
                  &b, litryn_allocator_system(),
                  &(litryn_text_made){.chunk = own, .suppliers = &s, .paragraph = &p}) ==
              LITRYN_OK);
    }
    CHECK(litryn_text_build_finish(&b) == LITRYN_OK);
    for (size_t i = 0; i < MADE; ++i)
    {
        for (size_t d = 1; d <= at[i].depth; ++d)
        {
            size_t first = i;
            while (first && at[first - 1].open[at[first - 1].depth] >= at[i].open[d])
            {
                --first;
            }
            CHECK(litryn_text_sequence_first_in(b.made, at[i].open[d], i) == first);
            far = i - first > far ? i - first : far;
        }
    }
    CHECK(far > MADE / 8);
    litryn_text_build_destroy(&b);
    puts("PASS the first paragraph inside an element is found where steps back would lead");
    return true;
}

/* A model of where a text's footnotes stand: each paragraph's bytes, the marks in it, ascending,
 * and whether the body of one begins with it. The bodies' paragraphs, from `bodies` on, are last.
 */
enum
{
    NOTED = 60,
    NOTE_MARKS = 2
};

typedef struct noted_paragraph
{
    size_t bytes, marks[NOTE_MARKS], mark_count;
    bool begins;
} noted_paragraph;

typedef struct noted_text
{
    noted_paragraph at[2 * NOTED];
    size_t count, bodies;
} noted_text;

static noted_paragraph noted_new(bool of_body)
{
    noted_paragraph p = {.bytes = 1 + below(5), .begins = of_body && below(2)};
    for (size_t at = 0; !of_body && at < p.bytes && p.mark_count < NOTE_MARKS; ++at)
    {
        if (!below(4))
        {
            p.marks[p.mark_count++] = at;
        }
    }
    return p;
}

/* The bytes before paragraph i. */
static size_t noted_byte(const noted_text *t, size_t i)
{
    size_t bytes = 0;
    for (size_t p = 0; p < i; ++p)
    {
        bytes += t->at[p].bytes;
    }
    return bytes;
}

/* Tells the list of the places in paragraphs [first, end). */
static litryn_result noted_tell(litryn_text_notes *n, litryn_allocator a, const noted_text *t,
                                size_t first, size_t end)
{
    litryn_result status = LITRYN_OK;
    for (size_t i = first; status == LITRYN_OK && i < end; ++i)
    {
        const noted_paragraph *p = &t->at[i];
        const litryn_text_note_place at = {i, noted_byte(t, i)};
        status = p->begins ? litryn_text_notes_add(n, a, true, at) : LITRYN_OK;
        for (size_t k = 0; status == LITRYN_OK && k < p->mark_count; ++k)
        {
            status = litryn_text_notes_add(n, a, false,
                                           (litryn_text_note_place){i, at.byte + p->marks[k]});
        }
    }
    return status;
}

/* Every question of the list, as reading the whole model answers it: asked in the text's order,
 * and from its end to its start in turn with that. */
static bool noted_agrees(const litryn_text_notes *n, const noted_text *t)
{
    litryn_blocks_place mark = {0};
    litryn_blocks_place body = {0};
    litryn_blocks_place back = {0};
    const size_t end = noted_byte(t, t->count);
    size_t marks = 0;
    size_t bodies = 0;
    size_t start = 0;
    for (size_t i = 0; i < t->count; ++i)
    {
        const noted_paragraph *p = &t->at[i];
        if (p->begins)
        {
            const litryn_text_note_place at = litryn_text_notes_body(n, bodies++);
            CHECK(at.paragraph == i && at.byte == start);
        }
        CHECK(litryn_text_notes_begins(n, i, &body) == p->begins &&
              litryn_text_notes_of(n, i, &body) == bodies);
        litryn_blocks_place alone = {0};
        CHECK(litryn_text_notes_of(n, t->count - 1 - i, &back) ==
              litryn_text_notes_of(n, t->count - 1 - i, &alone));
        for (size_t byte = 0, k = 0; byte < p->bytes; ++byte)
        {
            const size_t other = end - (start + byte);
            alone = (litryn_blocks_place){0};
            CHECK(litryn_text_notes_before(n, start + byte, &mark) == marks);
            CHECK(litryn_text_notes_before(n, other, &back) ==
                  litryn_text_notes_before(n, other, &alone));
            if (k < p->mark_count && p->marks[k] == byte)
            {
                const litryn_text_note_place at = litryn_text_notes_mark(n, marks++);
                CHECK(at.paragraph == i && at.byte == start + byte);
                ++k;
            }
        }
        start += p->bytes;
    }
    CHECK(litryn_text_notes_before(n, start, &mark) == marks &&
          litryn_text_notes_before(n, SIZE_MAX, &mark) == marks &&
          litryn_text_notes_count(n) == marks);
    CHECK(litryn_text_notes_paired(n) == (marks == bodies));
    return true;
}

/* How far the bodies of two texts, from body j of the one and body k of the other on, are parted
 * alike, as a walk over their paragraphs finds it. */
static bool noted_alike(const litryn_text_notes *a, const noted_text *t, const litryn_text_notes *b,
                        const noted_text *u)
{
    litryn_blocks_place before = {0};
    litryn_blocks_place after = {0};
    for (size_t x = t->bodies; x < t->count; ++x)
    {
        for (size_t y = u->bodies; y < u->count; ++y)
        {
            const size_t left = t->count - x < u->count - y ? t->count - x : u->count - y;
            if (!t->at[x].begins || !u->at[y].begins)
            {
                continue;
            }
            size_t alike = 1;
            while (alike < left && t->at[x + alike].begins == u->at[y + alike].begins)
            {
                ++alike;
            }
            const size_t j = litryn_text_notes_of(a, x, &before) - 1;
            const size_t k = litryn_text_notes_of(b, y, &after) - 1;
            for (size_t most = 0; most <= left; ++most)
            {
                CHECK(litryn_text_notes_alike(a, j, b, k, most) == (most < alike ? most : alike));
            }
        }
    }
    return true;
}

/* The list of `now`, which has paragraphs [from, from + made) in place of [from, past) of `was`,
 * whose list is `last`: what stands before and after them taken in parts, theirs told. */
static litryn_result noted_edited(litryn_text_notes *n, litryn_allocator a,
                                  const litryn_text_notes *last, const noted_text *was,
                                  const noted_text *now, size_t from, size_t past, size_t made)
{
    litryn_result status = LITRYN_OK;
    for (size_t after = 0; status == LITRYN_OK && after < 2; ++after)
    {
        const size_t first = after ? past : 0;
        const size_t end = after ? was->count : from;
        const size_t moved = after ? from + made - past : 0; /* Modular. */
        /* The two parts are cut inside a paragraph, where it has room for that. */
        const size_t cut_in = first + (end - first) / 2;
        const size_t inside = cut_in < end ? was->at[cut_in].bytes / 2 : 0;
        const litryn_text_note_place middle = {cut_in, noted_byte(was, cut_in) + inside};
        status = after ? noted_tell(n, a, now, from, from + made) : LITRYN_OK;
        status =
            status == LITRYN_OK
                ? litryn_text_notes_take(
                      n, a, last, (litryn_text_note_place){first, noted_byte(was, first)}, middle,
                      (litryn_text_note_place){first + moved, noted_byte(now, first + moved)})
                : status;
        status = status == LITRYN_OK
                     ? litryn_text_notes_take(
                           n, a, last, middle, (litryn_text_note_place){end, noted_byte(was, end)},
                           (litryn_text_note_place){cut_in + moved,
                                                    noted_byte(now, cut_in + moved) + inside})
                     : status;
    }
    return status == LITRYN_OK ? litryn_text_notes_finish(n) : status;
}

static bool noted_edits(void)
{
    static noted_text was;
    static noted_text now;
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    const litryn_allocator system = litryn_allocator_system();
    was.count = NOTED;
    was.bodies = NOTED / 2;
    for (size_t i = 0; i < was.count; ++i)
    {
        was.at[i] = noted_new(i >= was.bodies);
    }
    litryn_text_notes last = {0};
    CHECK(noted_tell(&last, a, &was, 0, was.count) == LITRYN_OK &&
          litryn_text_notes_finish(&last) == LITRYN_OK && noted_agrees(&last, &was));
    for (size_t round = 0; round < 400; ++round)
    {
        /* Paragraphs of the text, or of the bodies, or none: put, taken out or both. */
        const bool of_body = below(2) != 0;
        const size_t low = of_body ? was.bodies : 0;
        const size_t high = of_body ? was.count : was.bodies;
        const size_t from = low + below(high - low + 1);
        size_t past = from + below(4);
        past = past < high ? past : high;
        const size_t made = was.count < NOTED + 20 ? below(4) : 0;
        now = was;
        memmove(&now.at[from + made], &was.at[past], (was.count - past) * sizeof(*now.at));
        for (size_t i = from; i < from + made; ++i)
        {
            now.at[i] = noted_new(of_body);
        }
        now.count = was.count - (past - from) + made;
        now.bodies = of_body ? was.bodies : was.bodies - (past - from) + made;
        const size_t live = state.live_count;
        litryn_text_notes next = {0};
        const size_t attempts = state.attempts;
        CHECK(noted_edited(&next, a, &last, &was, &now, from, past, made) == LITRYN_OK);
        const size_t taken = state.attempts - attempts;
        litryn_text_notes cold = {0};
        CHECK(noted_tell(&cold, system, &now, 0, now.count) == LITRYN_OK &&
              litryn_text_notes_finish(&cold) == LITRYN_OK);
        CHECK(noted_agrees(&next, &now) && litryn_text_notes_equal(&next, &cold) &&
              litryn_text_notes_equal(&next, &last) == litryn_text_notes_equal(&cold, &last));
        CHECK(noted_alike(&last, &was, &next, &now) && noted_alike(&cold, &now, &last, &was));
        litryn_text_notes_destroy(&cold);
        /* Every allocation refused in turn leaves the last list and nothing else. */
        litryn_text_notes_destroy(&next);
        CHECK(state.live_count == live);
        for (size_t fail = 1; round < 20 && fail <= taken; ++fail)
        {
            state.fail_on_attempt = state.attempts + fail;
            CHECK(noted_edited(&next, a, &last, &was, &now, from, past, made) ==
                  LITRYN_ERROR_OUT_OF_MEMORY);
            state.fail_on_attempt = 0;
            litryn_text_notes_destroy(&next);
            next = (litryn_text_notes){0};
            CHECK(state.live_count == live && noted_agrees(&last, &was));
        }
        CHECK(noted_edited(&next, a, &last, &was, &now, from, past, made) == LITRYN_OK);
        litryn_text_notes_destroy(&last);
        CHECK(noted_agrees(&next, &now));
        last = next;
        was = now;
    }
    litryn_text_notes shared;
    CHECK(litryn_text_notes_share(&shared, &last) == LITRYN_OK);
    litryn_text_notes_destroy(&last);
    CHECK(noted_agrees(&shared, &was));
    litryn_text_notes_destroy(&shared);
    CHECK(state.live_count == 0 && !state.metadata_error);
    puts("PASS a text's footnotes stand past edits where the text alone has them");
    return true;
}

/* What an edit in a text of `count` footnotes, one in each paragraph, allocates for their list. */
static bool noted_insertion(size_t count, size_t *allocated)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_text_notes last = {0};
    for (size_t k = 0; k < 2 * count; ++k)
    {
        CHECK(litryn_text_notes_add(&last, a, k >= count, (litryn_text_note_place){k, 10 * k}) ==
              LITRYN_OK);
    }
    CHECK(litryn_text_notes_finish(&last) == LITRYN_OK);
    /* A paragraph without a mark, five bytes long, put before paragraph 4. */
    const size_t attempts = state.attempts;
    litryn_text_notes next = {0};
    const litryn_text_note_place at = {4, 40};
    CHECK(litryn_text_notes_take(&next, a, &last, (litryn_text_note_place){0}, at,
                                 (litryn_text_note_place){0}) == LITRYN_OK &&
          litryn_text_notes_take(&next, a, &last, at,
                                 (litryn_text_note_place){2 * count, 20 * count},
                                 (litryn_text_note_place){5, 45}) == LITRYN_OK &&
          litryn_text_notes_finish(&next) == LITRYN_OK);
    *allocated = state.attempts - attempts;
    CHECK(litryn_text_notes_mark(&next, 3).paragraph == 3 &&
          litryn_text_notes_mark(&next, 4).paragraph == 5 &&
          litryn_text_notes_mark(&next, count - 1).byte == 10 * count - 5 &&
          litryn_text_notes_body(&next, count - 1).paragraph == 2 * count);
    CHECK(litryn_text_notes_alike(&last, 0, &next, 0, count) == count);
    litryn_text_notes_destroy(&next);
    litryn_text_notes_destroy(&last);
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

static bool noted_lists(void)
{
    size_t few;
    size_t many;
    CHECK(noted_insertion(300, &few) && noted_insertion(20000, &many) && many <= few + 20);

    /* No two marks at one byte, no body in the paragraph of another place, none before the last. */
    static const struct
    {
        bool body[2];
        litryn_text_note_place at[2];
        bool stands;
    } pairs[] = {
        {{false, false}, {{1, 9}, {1, 9}}, false},  {{false, false}, {{1, 9}, {1, 10}}, true},
        {{false, false}, {{1, 9}, {0, 10}}, false}, {{false, false}, {{1, 9}, {2, 8}}, false},
        {{false, true}, {{1, 9}, {1, 9}}, false},   {{false, true}, {{1, 9}, {2, 9}}, true},
        {{true, true}, {{1, 9}, {1, 12}}, false},   {{true, true}, {{1, 9}, {2, 12}}, true},
        {{true, false}, {{1, 9}, {1, 9}}, true}};

    for (size_t k = 0; k < sizeof(pairs) / sizeof(*pairs); ++k)
    {
        litryn_text_notes n = {0};
        const litryn_allocator a = litryn_allocator_system();
        CHECK(litryn_text_notes_add(&n, a, pairs[k].body[0], pairs[k].at[0]) == LITRYN_OK);
        CHECK(litryn_text_notes_add(&n, a, pairs[k].body[1], pairs[k].at[1]) ==
              (pairs[k].stands ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
        litryn_text_notes_destroy(&n);
    }
    puts("PASS an insertion writes no more of the list of 20,000 footnotes than of 300");
    return noted_edits();
}

/* A build tells of each paragraph so far where it begins, back from the last and by its number, and
 * takes no chunk that goes on with none, nor another one after a chunk whose paragraph goes on. */
static bool paragraphs_built(void)
{
    static model m;
    static flat f;
    m.count = 0;
    while (m.count < 40)
    {
        m.at[m.count++] = paragraph_new();
    }
    flatten(&m, &f);
    const litryn_text_chunk *plain = chunk_new(5, 0, true);
    const litryn_text_chunk *going = chunk_part(5, true, false);
    const litryn_text_supplier supplier = supplier_of(SCOPE, true, 10);
    const litryn_allocator a = litryn_allocator_system();
    CHECK(plain && going);
    litryn_text_build b = {0};
    cut(&b, SCOPE);
    for (size_t i = 0; i < f.count; ++i)
    {
        const size_t begun = f.at[i].paragraph + 1;
        CHECK(add(&b, a, &f.at[i]) == LITRYN_OK && litryn_text_build_begun(&b) == begun &&
              litryn_text_build_end(&b).paragraph == begun);
        litryn_text_back back = {0};
        for (size_t k = i + 1; k-- > 0;)
        {
            CHECK(litryn_text_build_back(&b, &back) && back.at.index == k &&
                  back.at.paragraph == f.at[k].paragraph);
        }
        CHECK(!litryn_text_build_back(&b, &back));
        back = (litryn_text_back){0};
        for (size_t k = begun; k-- > 0;)
        {
            CHECK(litryn_text_build_back_begun(&b, &back) && back.at.index == f.begun[k] &&
                  back.at.paragraph == k);
        }
        CHECK(!litryn_text_build_back_begun(&b, &back));
        litryn_text_cursor at = {0};
        litryn_text_place place;
        const size_t k = below(begun);
        CHECK(litryn_text_build_place_begun(&b, &at, k, &place) == LITRYN_OK &&
              place.index == f.begun[k] && place.paragraph == k);
        CHECK(litryn_text_build_place_begun(&b, &at, begun, &place) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        const bool parted = f.at[i].chunk->parted;
        CHECK(litryn_text_build_add(
                  &b, a,
                  &(litryn_text_made){.chunk = parted ? plain : going, .suppliers = &supplier}) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(!parted || litryn_text_build_finish(&b) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_text_build_finish(&b) == LITRYN_OK && agrees(b.made, &f));
    const size_t goes_on = litryn_text_sequence_find(b.made, 0, LITRYN_TEXT_PART_GOES_ON);
    const litryn_edit_index unmoved = {0};
    size_t restated = 0;
    bool refused = false;
    litryn_text_build next = {0};
    cut(&next, SCOPE);
    CHECK(goes_on < f.count &&
          litryn_text_build_take(&next, a, b.made, goes_on, goes_on + 1, &unmoved, &restated, NULL,
                                 &refused) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_text_build_destroy(&next);
    litryn_text_build_destroy(&b);
    puts("PASS a build tells where each paragraph begins and keeps those in several chunks whole");
    return true;
}

/* A paragraph with numbers of labels, which stand in it as 0s (litryn_text_digits), in chunks cut
 * anywhere but in those, and the labels each text of it reads them from. */
enum
{
    NUMBERS = 3,
    CUTS = 3
};

static const char numbered[] =
    "Typography 00 begins (000) with words and spaces, and with 0 spaces it ends.";

static const char *const numbers_of[2][NUMBERS] = {{"36", "a240", "7"}, {"36", "a241", "7"}};

static void labels_kept(const void *of)
{
    (void)of;
}

static litryn_result label_of(const void *of, litryn_u64 element, litryn_vector *out)
{
    const char *const *labels = of;
    return element < NUMBERS ? litryn_vector_append(out, labels[element], strlen(labels[element]))
                             : LITRYN_OK;
}

static bool labels_alike(const void *of, const void *other)
{
    return of == other;
}

/* Its numbers: where each stands, and what of its label it shows. */
static void numbers_stand(litryn_text_digits out[NUMBERS])
{
    out[0] = (litryn_text_digits){
        .element = 0, .start = (size_t)(strstr(numbered, "00") - numbered), .length = 2};
    out[1] = (litryn_text_digits){.element = 1,
                                  .start = (size_t)(strstr(numbered, "000") - numbered),
                                  .length = 3,
                                  .from = 1};
    out[2] = (litryn_text_digits){
        .element = 2, .start = (size_t)(strrchr(numbered, '0') - numbered), .length = 1};
}

/* The paragraph cut at random, with the numbers of `labels`; `at` its chunks' digits. */
static bool numbered_cut(litryn_text_build *b, const char *const *labels,
                         litryn_text_digits at[NUMBERS])
{
    const size_t length = sizeof(numbered) - 1;
    const litryn_text_labels of = {.of = labels,
                                   .hold = labels_kept,
                                   .drop = labels_kept,
                                   .label = label_of,
                                   .same = labels_alike};
    numbers_stand(at);
    litryn_text_build_label(b, &of);
    cut(b, SCOPE);
    size_t number = 0;
    for (size_t start = 0, i = 0; start < length; ++i)
    {
        const size_t most = start + 1 + below(12);
        size_t end = most < length ? most : length;
        size_t past = number;
        for (; past < NUMBERS && at[past].start < end; ++past)
        {
            const size_t shown = at[past].start + at[past].length;
            end = end < shown ? shown : end;
            at[past].start -= start;
        }
        const litryn_text_chunk *c = chunk_part(end - start, i != 0, end < length);
        CHECK(c);
        litryn_text_chunk *made = &pool[pooled - 1].chunk;
        made->bytes = (const unsigned char *)numbered + start;
        made->digits = &at[number];
        made->digits_count = past - number;
        number = past;
        CHECK(add(b, litryn_allocator_system(),
                  &(standing){.chunk = c,
                              .suppliers = {supplier_of(SCOPE + i, true, 10 + start)},
                              .low = SIZE_MAX,
                              .occurrence = SCOPE + i}) == LITRYN_OK);
        start = end;
    }
    return litryn_text_build_finish(b) == LITRYN_OK && litryn_text_sequence_begun(b->made) == 1;
}

/* Whether a number stands in [from, from + length), or, `other`, the one two labels differ in. */
static bool numbers_in(size_t from, size_t length, bool other)
{
    litryn_text_digits at[NUMBERS];
    numbers_stand(at);
    bool any = false;
    for (size_t k = other ? 1 : 0; k < (other ? 2 : NUMBERS); ++k)
    {
        any |= length && at[k].start < from + length && at[k].start + at[k].length > from;
    }
    return any;
}

/* Bytes [at, at + length) of the paragraph read in every way from one text of it. */
static bool numbered_read(const litryn_text_sequence *s, litryn_text_cursor *c,
                          const char *const *labels, size_t at, size_t length, litryn_vector *held)
{
    const unsigned char *const text = (const unsigned char *)numbered;
    size_t part;
    size_t read = 0;
    for (part = 1; part; read += part)
    {
        const unsigned char *piece =
            litryn_text_sequence_piece(s, c, at + read, length - read, &part);
        CHECK(part <= length - read && !memcmp(piece, text + at + read, part));
    }
    CHECK(read == length);
    for (part = 1; part; read -= part)
    {
        const unsigned char *piece = litryn_text_sequence_before(s, c, at, at + read, &part);
        CHECK(part <= read && !memcmp(piece, text + at + read - part, part));
    }
    CHECK(!read);
    unsigned char copied[sizeof(numbered)];
    litryn_text_sequence_copy(s, c, at, length, copied);
    CHECK(!memcmp(copied, text + at, length));
    const unsigned char *out;
    CHECK(litryn_text_sequence_read(s, c, at, length, held, &out) == LITRYN_OK && out &&
          !memcmp(out, text + at, length));

    /* A run of it with what stands beside. */
    const size_t start = at + below(length + 1);
    const size_t end = start + below(at + length - start + 1);
    size_t from = at;
    size_t to = at + length;
    CHECK(litryn_text_sequence_around(s, c, start, end, &from, &to, held, &out) == LITRYN_OK &&
          from >= at && from <= start && to >= end && to <= at + length &&
          !memcmp(out, text + from, to - from));

    char shown[sizeof(numbered)];
    litryn_text_digits number[NUMBERS];
    memcpy(shown, numbered, sizeof(numbered));
    numbers_stand(number);
    for (size_t k = 0; k < NUMBERS; ++k)
    {
        memcpy(shown + number[k].start, labels[k] + number[k].from, number[k].length);
    }
    CHECK(litryn_text_sequence_shown(s, c, at, length, held, &out) == LITRYN_OK &&
          !memcmp(out, shown + at, length));
    return true;
}

/* A paragraph's bytes read across its chunks and compared with those of others cut elsewhere, and
 * the numbers in it. */
static bool bytes_across_chunks(void)
{
    const size_t length = sizeof(numbered) - 1;
    litryn_text_build made[CUTS] = {0};
    litryn_text_digits digits[CUTS][NUMBERS];
    for (size_t t = 0; t < CUTS; ++t)
    {
        CHECK(numbered_cut(&made[t], numbers_of[t == 2], digits[t]));
    }
    litryn_vector held;
    CHECK(litryn_vector_init(&held, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_text_cursor c[CUTS] = {0};
    for (size_t k = 0; k < 4000; ++k)
    {
        const size_t bytes = below(length + 1);
        const size_t at = below(length - bytes + 1);
        const size_t to = below(4) ? at : below(length - bytes + 1);
        const size_t t = below(CUTS);
        const litryn_text_sequence *one = made[0].made;
        const litryn_text_sequence *other = made[t].made;
        const bool same = !memcmp(numbered + at, numbered + to, bytes);
        CHECK(numbered_read(other, &c[t], numbers_of[t == 2], at, bytes, &held));
        CHECK(litryn_text_sequence_bytes_same(one, &c[0], at, other, &c[t], to, bytes) == same &&
              litryn_text_sequence_is(other, &c[t], to, (const unsigned char *)numbered + at,
                                      bytes) == same);
        const bool alike = litryn_text_labels_same(one, other);
        CHECK(alike == (t != 2) &&
              litryn_text_digits_same(one, at, other, to, bytes, alike) ==
                  (at == to ? alike || !numbers_in(at, bytes, true)
                            : !numbers_in(at, bytes, false) && !numbers_in(to, bytes, false)));
    }
    CHECK(litryn_text_sequence_reads_same(made[0].made, made[1].made) &&
          !litryn_text_sequence_reads_same(made[0].made, made[2].made));
    const unsigned char *out;
    CHECK(
        litryn_text_sequence_read(made[0].made, &c[0], 1, length, &held, &out) == LITRYN_OK &&
        !out &&
        !litryn_text_sequence_is(made[0].made, &c[0], 1, (const unsigned char *)numbered, length));
    litryn_vector_destroy(&held);
    for (size_t t = 0; t < CUTS; ++t)
    {
        litryn_text_build_destroy(&made[t]);
    }
    puts(
        "PASS a paragraph in several chunks reads as its bytes and its numbers, however it is cut");
    return true;
}

int main(void)
{
    pool = calloc(CHUNKS, sizeof(*pool));
    const bool good = pool && refusals() && carets() && locality() && paragraphs_built() &&
                      random_edits() && bytes_across_chunks() && first_inside() && noted_lists();
    free(pool);
    return good ? EXIT_SUCCESS : EXIT_FAILURE;
}
