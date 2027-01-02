#include "typesetting_rows.h"
#include "typesetting_analysis.h"

#include <string.h>
#include <utf8proc.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* A paragraph of more clusters than ROW_MOST is cut at the first place apart (litryn_shape_apart)
 * after ROW_CLUSTERS of them, and again, a row's last ROW_LEAST left whole. */
#define ROW_CLUSTERS 512u
#define ROW_LEAST 256u
#define ROW_MOST 1024u

/* A row owns its arrays together. Their record numbers remain the shaping's, so those of its
 * records can be copied without visiting individual ones. */
struct litryn_shape_chunk
{
    litryn_typesetting_packed packed; /* First: its columns count from here. */
    litryn_allocator allocator;
    size_t references;
    size_t size;                                                 /* Of the allocation. */
    litryn_shape_advance *advances;                              /* litryn_shape_row_advances. */
    const litryn_paragraph_result *read[LITRYN_ROW_READ_STAGES]; /* litryn_shape_row_read. */
};

/* The largest alignment of the chunk and what follows it. */
#define CHUNK_ALIGN \
    (_Alignof(litryn_shape_chunk) > _Alignof(litryn_shape_advance) \
         ? _Alignof(litryn_shape_chunk) \
         : _Alignof(litryn_shape_advance))

const litryn_column litryn_typesetting_array_columns[LITRYN_TYPESETTING_FIELDS] = {
    [LITRYN_SCALAR_VALUE] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, value),
    [LITRYN_SCALAR_START] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, logical_start),
    [LITRYN_SCALAR_LENGTH] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, logical_length),
    [LITRYN_SCALAR_ITEM] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, item),
    [LITRYN_SCALAR_GRAPHEME] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, grapheme),
    [LITRYN_SCALAR_KIND] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, kind),
    [LITRYN_SCALAR_LEVEL] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, level),
    [LITRYN_SCALAR_PAIRED] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, paired),
    [LITRYN_SCALAR_DIGITS] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, digits),
    [LITRYN_SCALAR_SCRIPT] = LITRYN_COLUMN_OF(litryn_typesetting_scalar, script),
    [LITRYN_GRAPHEME_FACE] = {.at = offsetof(litryn_typesetting_grapheme, face),
                              .mask = UINT32_MAX,
                              .stride = sizeof(litryn_typesetting_grapheme)},
    [LITRYN_GRAPHEME_FACE + 1] = {.at = offsetof(litryn_typesetting_grapheme, face) +
                                        sizeof(litryn_u32),
                                  .mask = UINT32_MAX,
                                  .stride = sizeof(litryn_typesetting_grapheme)},
    [LITRYN_GRAPHEME_START] = LITRYN_COLUMN_OF(litryn_typesetting_grapheme, logical_start),
    [LITRYN_GRAPHEME_LENGTH] = LITRYN_COLUMN_OF(litryn_typesetting_grapheme, logical_length),
    [LITRYN_GRAPHEME_SCALAR] = LITRYN_COLUMN_OF(litryn_typesetting_grapheme, first_scalar),
    [LITRYN_GRAPHEME_SCALARS] = LITRYN_COLUMN_OF(litryn_typesetting_grapheme, scalar_count),
    [LITRYN_GRAPHEME_BREAK] = LITRYN_COLUMN_OF(litryn_typesetting_grapheme, hard_break),
    [LITRYN_GRAPHEME_LANGUAGE] = LITRYN_COLUMN_OF(litryn_typesetting_grapheme, language_count),
    [LITRYN_GLYPH_ID] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, glyph),
    [LITRYN_GLYPH_X_ADVANCE] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, x_advance),
    [LITRYN_GLYPH_Y_ADVANCE] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, y_advance),
    [LITRYN_GLYPH_X_OFFSET] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, x_offset),
    [LITRYN_GLYPH_Y_OFFSET] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, y_offset),
    [LITRYN_GLYPH_FLAGS] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, flags),
    [LITRYN_GLYPH_CLUSTER] = LITRYN_COLUMN_OF(litryn_typesetting_glyph, cluster),
    [LITRYN_CLUSTER_RUN] = LITRYN_COLUMN_OF(litryn_typesetting_cluster, run),
    [LITRYN_CLUSTER_START] = LITRYN_COLUMN_OF(litryn_typesetting_cluster, logical_start),
    [LITRYN_CLUSTER_LENGTH] = LITRYN_COLUMN_OF(litryn_typesetting_cluster, logical_length),
    [LITRYN_CLUSTER_GLYPH] = LITRYN_COLUMN_OF(litryn_typesetting_cluster, first_glyph),
    [LITRYN_CLUSTER_GLYPHS] = LITRYN_COLUMN_OF(litryn_typesetting_cluster, glyph_count),
    [LITRYN_CLUSTER_FLAGS] = LITRYN_COLUMN_OF(litryn_typesetting_cluster, flags)};

/* The kind of record a field is of. */
static unsigned kind_of(unsigned field)
{
    return field < LITRYN_GRAPHEME_FACE ? LITRYN_TYPESETTING_SCALARS
           : field < LITRYN_GLYPH_ID    ? LITRYN_TYPESETTING_GRAPHEMES
           : field < LITRYN_CLUSTER_RUN ? LITRYN_TYPESETTING_GLYPHS
                                        : LITRYN_TYPESETTING_CLUSTERS;
}

static const unsigned char *bytes_of(const litryn_shape_chunk *c)
{
    return (const unsigned char *)c;
}

/* Record i of the chunk. */
static litryn_typesetting_scalar scalar_of(const litryn_shape_chunk *c, size_t i)
{
    return litryn_stored_scalar(bytes_of(c), c->packed.columns, i);
}

static void chunk_drop(litryn_shape_chunk *c)
{
    if (c && !--c->references)
    {
        for (size_t k = 0; k < LITRYN_ROW_READ_STAGES; ++k)
        {
            litryn_paragraph_result_drop(c->read[k]);
        }
        litryn_deallocate(c->allocator, c, c->size, CHUNK_ALIGN);
    }
}

void litryn_typesetting_chunk_hold(const void *held)
{
    ++((litryn_shape_chunk *)held)->references;
}

void litryn_typesetting_chunk_let_go(const void *held)
{
    chunk_drop((litryn_shape_chunk *)held);
}

/* Room for `count` records of `size` bytes aligned to `align`, after `*at` bytes. */
static bool chunk_room(size_t *at, size_t count, size_t size, size_t align, size_t *place)
{
    const size_t start = (*at + align - 1) / align * align;
    if (start < *at || (size && count > (SIZE_MAX - start) / size))
    {
        return false;
    }
    *place = start;
    *at = start + count * size;
    return true;
}

/* Whether the first of the row's clusters, its run numbered `run`, is of one that started before
 * the row. */
static bool goes_on(const litryn_shape_row *row, litryn_u32 run)
{
    return row->count[LITRYN_TYPESETTING_CLUSTERS] && run + 1 == row->run;
}

const litryn_shape_advance *litryn_shape_row_advances(const litryn_shape_row *row, bool *on)
{
    const litryn_shape_chunk *c = row->chunk;
    *on = goes_on(row, litryn_column_at(bytes_of(c), &c->packed.columns[LITRYN_CLUSTER_RUN], 0));
    return c->advances;
}

const litryn_paragraph_result **litryn_shape_row_read(const litryn_shape_row *row,
                                                      litryn_row_read_stage stage,
                                                      litryn_allocator *allocator)
{
    *allocator = row->chunk->allocator;
    return &row->chunk->read[stage];
}

/* Whether what `count` records of two chunks have in a field is the same, but for where the numbers
 * of each count from: a column is made in one way of the same values (litryn_column_fit). */
static bool same_column(const litryn_shape_chunk *a, const litryn_shape_chunk *b, unsigned field,
                        size_t count, litryn_u32 moved)
{
    const litryn_column *x = &a->packed.columns[field];
    const litryn_column *y = &b->packed.columns[field];
    return x->base + moved == y->base && x->step == y->step && x->stride == y->stride &&
           !memcmp(bytes_of(a) + x->at, bytes_of(b) + y->at, count * x->stride);
}

/* A row made of the text of row `was`, but for which digits it has (litryn_shape_part), keeps what
 * was made of its characters, where its clusters can be parted as they could. Another digit is of
 * the same class to every rule that divides lines, and of no word. */
static void keep_read(const litryn_shape_row *was, litryn_shape_row *row)
{
    const unsigned kind = LITRYN_TYPESETTING_CLUSTERS;
    const litryn_shape_chunk *a = was->chunk;
    const litryn_shape_chunk *b = row->chunk;
    if (was->bytes == row->bytes && was->count[kind] == row->count[kind] &&
        same_column(a, b, LITRYN_CLUSTER_START, row->count[kind], row->logical - was->logical) &&
        same_column(a, b, LITRYN_CLUSTER_FLAGS, row->count[kind], 0))
    {
        for (unsigned k = LITRYN_PARAGRAPH_OWN; k < LITRYN_PARAGRAPH_SET; ++k)
        {
            row->results[k] = was->results[k];
        }
    }
}

/* The row and its chunk of those records; `was` is the earlier row of its text, NULL for none. */
static litryn_result append_row(litryn_blocks *rows, const litryn_shape_records *from,
                                const litryn_shape_row *was, litryn_shape_row *row)
{
    const litryn_allocator allocator = rows->allocator;
    const litryn_u32 *lengths = row->count;
    const litryn_typesetting_cluster *clusters =
        from->clusters + row->first[LITRYN_TYPESETTING_CLUSTERS];
    const bool on = lengths[LITRYN_TYPESETTING_CLUSTERS] && goes_on(row, clusters->run);
    const size_t runs = row->run_count + (size_t)on;
    const void *const arrays[] = {from->scalars, from->graphemes, from->glyphs, from->clusters};
    litryn_typesetting_packed packed;
    size_t at = sizeof(litryn_shape_chunk);
    size_t advances;
    if (!chunk_room(&at, runs, sizeof(litryn_shape_advance), _Alignof(litryn_shape_advance),
                    &advances))
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (unsigned f = 0; f < LITRYN_TYPESETTING_FIELDS; ++f)
    {
        const unsigned kind = kind_of(f);
        size_t size;
        packed.columns[f] = litryn_column_fit(arrays[kind], &litryn_typesetting_array_columns[f],
                                              row->first[kind], lengths[kind], &size);
        size_t place = 0;
        if (size && (!chunk_room(&at, size, 1, 1, &place) || at > UINT32_MAX - sizeof(litryn_u32)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        packed.columns[f].at = (litryn_u32)place;
    }
    at += sizeof(litryn_u32) - 1; /* A read takes four bytes. */
    void *block = NULL;
    TRY(litryn_allocate(allocator, at, CHUNK_ALIGN, &block));
    unsigned char *bytes = block;
    memset(bytes + at - (sizeof(litryn_u32) - 1), 0, sizeof(litryn_u32) - 1);
    litryn_shape_chunk *c = block;
    *c = (litryn_shape_chunk){.packed = packed,
                              .allocator = allocator,
                              .references = 1,
                              .size = at,
                              .advances = (litryn_shape_advance *)(void *)(bytes + advances)};
    for (unsigned f = 0; f < LITRYN_TYPESETTING_FIELDS; ++f)
    {
        const unsigned kind = kind_of(f);
        litryn_column_write(bytes, &packed.columns[f], arrays[kind],
                            &litryn_typesetting_array_columns[f], row->first[kind], lengths[kind]);
    }
    for (size_t i = 0; i < runs; ++i)
    {
        c->advances[i] = (litryn_shape_advance){0};
    }
    for (size_t i = 0; i < lengths[LITRYN_TYPESETTING_CLUSTERS]; ++i)
    {
        /* No more than 2^32 glyphs, each within 2^31 units. */
        int64_t advance = 0;
        for (size_t g = 0; g < clusters[i].glyph_count; ++g)
        {
            advance += from->glyphs[clusters[i].first_glyph + g].x_advance;
        }
        litryn_shape_advance *of = &c->advances[clusters[i].run - (row->run - on)];
        of->sum += advance;
        of->backward |= advance < 0;
    }
    row->chunk = c;
    if (was)
    {
        keep_read(was, row);
    }
    const litryn_result result = litryn_blocks_append(rows, row);
    chunk_drop(c);
    return result;
}

litryn_result litryn_shape_take_runs(litryn_vector *runs, litryn_shape_run_block **out)
{
    if (!runs->length)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    litryn_shape_run_block *block = NULL;
    TRY(litryn_allocate(runs->allocator, sizeof(*block), _Alignof(litryn_shape_run_block),
                        (void **)&block));
    *block = (litryn_shape_run_block){.records = *runs, .references = 1};
    *runs = (litryn_vector){0};
    *out = block;
    return LITRYN_OK;
}

void litryn_shape_drop_runs(litryn_shape_run_block *block)
{
    if (block && !--block->references)
    {
        const litryn_allocator allocator = block->records.allocator;
        litryn_vector_destroy(&block->records);
        litryn_deallocate(allocator, block, sizeof(*block), _Alignof(litryn_shape_run_block));
    }
}

static litryn_block_metric measure(const void *entry)
{
    const litryn_shape_row *r = entry;
    litryn_block_metric m = {.flags = r->flags | r->faces << LITRYN_SHAPE_FACE_SHIFT};
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        m.sum[k] = r->count[k];
    }
    m.sum[LITRYN_SHAPE_RUNS] = r->run_count;
    m.sum[LITRYN_SHAPE_BYTES] = r->bytes;
    m.sum[LITRYN_SHAPE_PARAGRAPHS] = r->flags & LITRYN_SHAPE_ROW_BEGINS;
    m.sum[LITRYN_SHAPE_ITEMS] = r->step;
    for (unsigned k = r->flags & LITRYN_SHAPE_ROW_BEGINS ? 0 : LITRYN_PARAGRAPH_OWN;
         k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        const litryn_paragraph_result *x = r->results[k];
        m.flags |= !x ? LITRYN_SHAPE_EMPTY(k)
                      : (x->lacked ? LITRYN_SHAPE_LACKING(k) : 0) | (litryn_u64)x->flags
                                                                        << LITRYN_SHAPE_MARK_SHIFT;
    }
    return m;
}

static void hold(void *entry)
{
    const litryn_shape_row *r = entry;
    ++r->chunk->references;
    if (r->runs)
    {
        ++r->runs->references;
    }
    for (size_t k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        litryn_paragraph_result_hold(r->results[k]);
    }
}

static void let_go(void *entry)
{
    const litryn_shape_row *r = entry;
    chunk_drop(r->chunk);
    litryn_shape_drop_runs(r->runs);
    for (size_t k = 0; k < LITRYN_PARAGRAPH_SLOTS; ++k)
    {
        litryn_paragraph_result_drop(r->results[k]);
    }
}

litryn_result litryn_shape_rows_init(litryn_blocks *rows, litryn_allocator allocator)
{
    return litryn_blocks_init_held(rows, allocator, sizeof(litryn_shape_row), measure, hold,
                                   let_go);
}

/* ---- Rows made. ---- */

static bool ideograph(litryn_u32 c)
{
    return (c >= 0x4e00 && c <= 0x9fff) || (c >= 0x3400 && c <= 0x4dbf) ||
           (c >= 0x20000 && c <= 0x3ffff && (c & 0xffffu) < 0xfffeu);
}

bool litryn_shape_apart(litryn_u32 before, litryn_u32 c)
{
    if (ideograph(c) || (before != ' ' && before != '\t'))
    {
        return ideograph(c) && (before == ' ' || before == '\t' || ideograph(before));
    }
    /* Where a letter is read by itself. Elsewhere, as among Hangul's parts and in the southern
     * Brahmic scripts, one can wait for the next. */
    static const litryn_u32 blocks[][2] = {
        {0x41, 0x10ff}, {0x1200, 0x16ff}, {0x1780, 0x18ff}, {0x1e00, 0x1fff}, {0xac00, 0xd7a3}};
    for (size_t i = 0; i < sizeof(blocks) / sizeof(*blocks); ++i)
    {
        if (c >= blocks[i][0] && c <= blocks[i][1])
        {
            const utf8proc_category_t kind = utf8proc_category((utf8proc_int32_t)c);
            return kind == UTF8PROC_CATEGORY_LL || kind == UTF8PROC_CATEGORY_LU ||
                   kind == UTF8PROC_CATEGORY_LO || kind == UTF8PROC_CATEGORY_LT;
        }
    }
    return false;
}

/* The first of the clusters [j, last] that starts a grapheme and stands apart from the text before
 * it, and the scalar it starts with, after `from`; false for none. */
static bool place_apart(const litryn_shape_records *c, size_t j, size_t last, size_t from,
                        size_t *cluster, size_t *scalar)
{
    size_t s = from + 1;
    for (; j <= last; ++j)
    {
        const size_t byte = c->clusters[j].logical_start;
        while (c->scalars[s].logical_start < byte)
        {
            ++s;
        }
        const litryn_typesetting_scalar *x = &c->scalars[s];
        if (x->logical_start == byte && c->graphemes[x->grapheme].first_scalar == s &&
            x->kind == LITRYN_TEXT_ITEM_TEXT && litryn_shape_apart(x[-1].value, x->value))
        {
            *cluster = j;
            *scalar = s;
            return true;
        }
    }
    return false;
}

/* How many more bracket pairs are open after a character than before it, modular. */
static size_t turn(const litryn_typesetting_scalar *s)
{
    return !s->paired ? 0 : litryn_shape_reach_of(s->value) == LITRYN_SHAPE_OPENS ? 1 : SIZE_MAX;
}

/* What of a row's text is loose, *open pairs being open where it starts, then where it ends. */
static void read_brackets(const litryn_typesetting_scalar *s, size_t count, size_t *open,
                          litryn_shape_row *row)
{
    size_t openers = 0;
    size_t most = *open;
    row->open = (litryn_u16)(*open < UINT16_MAX ? *open : UINT16_MAX);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_shape_reach reach = litryn_shape_reach_of(s[i].value);
        if (s[i].paired)
        {
            *open += turn(&s[i]);
            most = *open > most ? *open : most;
        }
        else if (reach != LITRYN_SHAPE_NEAR)
        {
            row->flags |= reach == LITRYN_SHAPE_FAR      ? LITRYN_SHAPE_ROW_FAR
                          : reach == LITRYN_SHAPE_CLOSES ? LITRYN_SHAPE_ROW_UNOPENED
                                                         : LITRYN_SHAPE_ROW_UNCLOSED;
            openers += reach == LITRYN_SHAPE_OPENS;
        }
    }
    row->openers = (litryn_u16)(openers < UINT16_MAX ? openers : UINT16_MAX);
    row->flags |= most >= LITRYN_SHAPE_NESTED ? LITRYN_SHAPE_ROW_FAR : 0;
}

/* A run reaching into a row: the bit of its face, which joins the list when it is new. */
static litryn_result reach(litryn_vector *faces, const litryn_typesetting_run *run,
                           litryn_shape_row *row)
{
    const litryn_u64 *known = faces->data;
    size_t i = 0;
    while (i < faces->length && known[i] != run->face.value)
    {
        ++i;
    }
    if (i == faces->length)
    {
        TRY(litryn_vector_append(faces, &run->face.value, 1));
    }
    row->faces |= UINT64_C(1) << i % LITRYN_SHAPE_FACES;
    return LITRYN_OK;
}

/* The rows of a part's records made, `open` bracket pairs being open where they start. */
static litryn_result add_made(litryn_blocks *rows, const litryn_blocks *old,
                              const litryn_shape_records *c, litryn_shape_run_block *block,
                              const litryn_shape_part *part, size_t open, litryn_vector *faces)
{
    const litryn_typesetting_paragraph *p = &part->made;
    const litryn_typesetting_run *runs = block ? block->records.data : NULL;
    const size_t runs_end = p->first_run + p->run_count;
    const size_t scalars_end = p->first_scalar + p->scalar_count;
    const size_t graphemes_end = p->first_grapheme + p->grapheme_count;
    const size_t clusters_end = p->first_cluster + p->cluster_count;
    const size_t glyphs_end = p->first_glyph + p->glyph_count;
    size_t scalar = p->first_scalar;
    size_t grapheme = p->first_grapheme;
    size_t run = p->first_run;
    size_t cluster = p->first_cluster;
    size_t glyph = p->first_glyph;
    size_t logical = p->logical_start;
    /* Rows follow one another without a gap, and records made have their runs. */
    if (logical != rows->total[LITRYN_SHAPE_BYTES] || (p->run_count && !runs))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool begins = part->before.from == part->before.to;
    size_t said = part->said_from;
    for (bool last = false; !last;)
    {
        size_t next = clusters_end;
        size_t scalar_end = scalars_end;
        last = clusters_end - cluster <= ROW_MOST ||
               !place_apart(c, cluster + ROW_CLUSTERS, clusters_end - ROW_LEAST, scalar, &next,
                            &scalar_end);
        const size_t grapheme_end = last ? graphemes_end : c->scalars[scalar_end].grapheme;
        const size_t glyph_end = last ? glyphs_end : c->clusters[next].first_glyph;
        const size_t end =
            last ? p->logical_start + p->logical_length : c->scalars[scalar_end].logical_start;
        const size_t item = begins ? p->first_item : c->scalars[scalar].item;
        litryn_shape_row row = {
            .first = {(litryn_u32)scalar, (litryn_u32)grapheme, (litryn_u32)glyph,
                      (litryn_u32)cluster},
            .count = {(litryn_u32)(scalar_end - scalar), (litryn_u32)(grapheme_end - grapheme),
                      (litryn_u32)(glyph_end - glyph), (litryn_u32)(next - cluster)},
            .run = (litryn_u32)(run + 1),
            .run_at = (litryn_u32)run,
            .logical = (litryn_u32)logical,
            .bytes = (litryn_u32)(end - logical),
            .item = (litryn_u32)item,
            .step = (litryn_u32)(item - rows->total[LITRYN_SHAPE_ITEMS]),
            .first_line = UINT32_MAX,
            .policy = (unsigned char)p->policy,
            .base_level = p->base_level};
        read_brackets(c->scalars + scalar, scalar_end - scalar, &open, &row);
        if (begins)
        {
            row.flags |= LITRYN_SHAPE_ROW_BEGINS;
            row.flags |= p->has_cap ? LITRYN_SHAPE_ROW_CAP : 0;
            if (p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE)
            {
                row.first_line = (litryn_u32)p->first_line;
                row.flags |= LITRYN_SHAPE_ROW_LINED;
                row.flags |= p->first_line_probe ? LITRYN_SHAPE_ROW_PROBE : 0;
                row.flags |= p->first_line_face_kept ? LITRYN_SHAPE_ROW_KEPT : 0;
            }
        }
        /* The run going on into it, then those starting in it. */
        if (next > cluster && c->clusters[cluster].run == run)
        {
            const litryn_typesetting_run *on = run > p->first_run ? &runs[run - 1] : part->on;
            if (!on)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(reach(faces, on, &row));
        }
        for (size_t i = run; i < runs_end && (last || runs[i].first_cluster < next); ++i)
        {
            TRY(reach(faces, &runs[i], &row));
            row.flags |= runs[i].opens ? LITRYN_SHAPE_ROW_OPENS : 0;
            row.flags |=
                runs[i].face.value & LITRYN_TYPESETTING_FACE_TOLD ? LITRYN_SHAPE_ROW_TOLD : 0;
            ++row.run_count;
        }
        row.runs = row.run_count ? block : NULL;
        const litryn_shape_row *was = said < part->said_to ? litryn_blocks_get(old, said) : NULL;
        TRY(append_row(rows, c, was, &row));
        said = was && was->bytes == row.bytes ? said + 1 : part->said_to; /* Else cut elsewhere. */
        scalar = scalar_end;
        grapheme = grapheme_end;
        run += row.run_count;
        cluster = next;
        glyph = glyph_end;
        logical = end;
        begins = false;
    }
    return LITRYN_OK;
}

litryn_result litryn_shape_rows_add(litryn_blocks *rows, const litryn_blocks *old,
                                    const litryn_shape_records *records,
                                    litryn_shape_run_block *runs, const litryn_shape_part *part,
                                    litryn_vector *faces)
{
    const litryn_shape_kept *before = &part->before;
    const litryn_shape_kept *after = &part->after;
    if (before->from < before->to)
    {
        litryn_shape_row row = *(const litryn_shape_row *)litryn_blocks_get(old, before->from);
        row.step = (litryn_u32)(before->item - rows->total[LITRYN_SHAPE_ITEMS]);
        for (size_t k = 0; k < LITRYN_PARAGRAPH_OWN; ++k)
        {
            row.results[k] = NULL; /* Made of the paragraph as it was. */
        }
        TRY(litryn_blocks_append(rows, &row));
        if (before->from + 1 < before->to)
        {
            TRY(litryn_blocks_share(rows, old, before->from + 1, before->to - before->from - 1));
        }
    }
    if (part->made.scalar_count || (before->from == before->to && after->from == after->to))
    {
        /* The pairs of the text before stand, and so do as many of them open at its end. */
        const litryn_shape_row *next = before->from < before->to && before->to < old->count
                                           ? litryn_blocks_get(old, before->to)
                                           : NULL;
        TRY(add_made(rows, old, records, runs, part, next ? next->open : 0, faces));
    }
    return litryn_shape_rows_share(rows, old, after->from, after->to, after->item, NULL, 0);
}

litryn_result litryn_shape_rows_share(litryn_blocks *rows, const litryn_blocks *old, size_t from,
                                      size_t to, size_t item, litryn_shape_run_block *keys,
                                      size_t at)
{
    if (from == to)
    {
        return LITRYN_OK;
    }
    /* Its rows but the first say what they said, unless every one reads its runs elsewhere. */
    litryn_shape_row row = *(const litryn_shape_row *)litryn_blocks_get(old, from);
    const litryn_u32 step = (litryn_u32)(item - rows->total[LITRYN_SHAPE_ITEMS]);
    const size_t copied = keys ? to : from + (step != row.step);
    row.step = step;
    while (from < copied)
    {
        if (keys && row.run_count)
        {
            row.runs = keys;
            row.run_at = (litryn_u32)at;
            at += row.run_count;
        }
        TRY(litryn_blocks_append(rows, &row));
        if (++from < copied)
        {
            row = *(const litryn_shape_row *)litryn_blocks_get(old, from);
        }
    }
    return from < to ? litryn_blocks_share(rows, old, from, to - from) : LITRYN_OK;
}

size_t litryn_shape_rows_paragraph(const litryn_blocks *rows, size_t i)
{
    return litryn_blocks_find(rows, LITRYN_SHAPE_PARAGRAPHS, i);
}

/* ---- Rows read. ---- */

/* The cut row i starts at, past the last one that where the rows end. */
static litryn_shape_cut row_cut(const litryn_blocks *rows, size_t i)
{
    const size_t *before = rows->total;
    litryn_blocks_place place;
    size_t step = 0;
    if (i < rows->count)
    {
        litryn_blocks_place_at(rows, i, &place);
        before = place.prefix;
        step = litryn_shape_row_in(&place)->step;
    }
    litryn_shape_cut cut = {.byte = before[LITRYN_SHAPE_BYTES],
                            .item = before[LITRYN_SHAPE_ITEMS] + step,
                            .run = before[LITRYN_SHAPE_RUNS]};
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        cut.record[k] = before[k];
    }
    return cut;
}

void litryn_shape_rows_around(const litryn_blocks *old, const litryn_shape_cut *head, size_t first,
                              const litryn_shape_cut *tail, size_t last, litryn_shape_part *part,
                              litryn_shape_cut copied[2])
{
    const unsigned kind = LITRYN_TYPESETTING_CLUSTERS;
    litryn_shape_kept *before = &part->before;
    litryn_shape_kept *after = &part->after;
    size_t clusters = 0;
    /* A row kept stands before a cluster kept, and after one: not beside the cuts. */
    if (head)
    {
        before->from = litryn_shape_rows_paragraph(old, first);
        before->to = litryn_blocks_find(old, kind, head->record[kind] - 1);
        copied[0] = row_cut(old, before->to);
        clusters += head->record[kind] - copied[0].record[kind];
    }
    if (tail)
    {
        after->from = litryn_blocks_find(old, kind, tail->record[kind]) + 1;
        after->to = litryn_shape_rows_paragraph(old, last + 1);
        copied[1] = row_cut(old, after->from);
        clusters += copied[1].record[kind] - tail->record[kind];
    }
    if (clusters < ROW_LEAST && before->from < before->to)
    {
        copied[0] = row_cut(old, --before->to);
    }
    else if (clusters < ROW_LEAST && after->from < after->to)
    {
        copied[1] = row_cut(old, ++after->from);
    }
    before->item = head ? row_cut(old, before->from).item : 0;
    after->item = tail ? copied[1].item : 0;
}

size_t litryn_shape_rows_settled(const litryn_blocks *rows, unsigned char base, size_t from,
                                 size_t to, bool back, size_t *open)
{
    const size_t start = back ? to : from;
    litryn_blocks_place p;
    litryn_blocks_place_of(rows, LITRYN_SHAPE_BYTES, start - back, &p);
    const litryn_shape_row *r = litryn_shape_row_in(&p);
    size_t depth = r->open;
    size_t at = 0;
    for (; at < r->count[LITRYN_TYPESETTING_SCALARS]; ++at)
    {
        const litryn_typesetting_scalar s = scalar_of(r->chunk, at);
        if (p.prefix[LITRYN_SHAPE_BYTES] + (s.logical_start - r->logical) >= start)
        {
            break;
        }
        depth += turn(&s);
    }
    for (;;)
    {
        *open = depth < *open ? depth : *open;
        while (back ? at > 0 : at < r->count[LITRYN_TYPESETTING_SCALARS])
        {
            const size_t i = back ? --at : at++;
            const litryn_typesetting_scalar c = scalar_of(r->chunk, i);
            const size_t byte = p.prefix[LITRYN_SHAPE_BYTES] + (c.logical_start - r->logical);
            depth += back ? 0 - turn(&c) : turn(&c);
            *open = depth < *open ? depth : *open;
            if (depth == *open && (back ? byte < from : byte >= to) &&
                (!depth || c.level == base) && litryn_shape_settles(c.value))
            {
                return p.prefix[LITRYN_TYPESETTING_SCALARS] + i;
            }
        }
        if (back ? r->flags & LITRYN_SHAPE_ROW_BEGINS : p.index + 1 == rows->count)
        {
            break;
        }
        litryn_blocks_place_at(rows, back ? p.index - 1 : p.index + 1, &p);
        r = litryn_shape_row_in(&p);
        if (!back && r->flags & LITRYN_SHAPE_ROW_BEGINS)
        {
            break;
        }
        at = back ? r->count[LITRYN_TYPESETTING_SCALARS] : 0;
    }
    *open = 0;
    return SIZE_MAX;
}

litryn_shape_loose litryn_shape_rows_loose(const litryn_blocks *rows, size_t i)
{
    const size_t from = litryn_shape_rows_paragraph(rows, i);
    const size_t to = litryn_shape_rows_paragraph(rows, i + 1);
    litryn_shape_loose out = {
        .closes = litryn_blocks_find_flagged(rows, from, LITRYN_SHAPE_ROW_UNOPENED) < to,
        .far = litryn_blocks_find_flagged(rows, from, LITRYN_SHAPE_ROW_FAR) < to};
    for (size_t k = from; out.open <= LITRYN_SHAPE_OPEN_MOST; ++k)
    {
        k = litryn_blocks_find_flagged(rows, k, LITRYN_SHAPE_ROW_UNCLOSED);
        if (k >= to)
        {
            break;
        }
        out.open += ((const litryn_shape_row *)litryn_blocks_get(rows, k))->openers;
        out.opens = true;
    }
    return out;
}

/* Whether a place's row holds `unit` of a sum. */
static bool holds(const litryn_blocks_place *p, unsigned sum, size_t unit)
{
    const litryn_shape_row *r = litryn_shape_row_in(p);
    const size_t count = sum < LITRYN_TYPESETTING_KINDS ? r->count[sum]
                         : sum == LITRYN_SHAPE_RUNS     ? r->run_count
                         : sum == LITRYN_SHAPE_BYTES    ? r->bytes
                                                        : r->flags & LITRYN_SHAPE_ROW_BEGINS;
    return unit >= p->prefix[sum] && unit - p->prefix[sum] < count;
}

static void piece_at(litryn_typesetting_stand *s)
{
    const litryn_shape_row *r = litryn_shape_row_in(&s->place);
    const size_t *before = s->place.prefix;
    litryn_typesetting_piece *p = &s->piece;
    p->packed = &r->chunk->packed;
    p->columns = p->packed->columns;
    for (size_t k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        p->bytes[k] = bytes_of(r->chunk);
        p->first[k] = before[k];
        p->end[k] = before[k] + r->count[k];
        p->delta[k] = before[k] - r->first[k];
    }
    p->runs = before[LITRYN_SHAPE_RUNS] - r->run;
    p->logical = before[LITRYN_SHAPE_BYTES] - r->logical;
    p->items = before[LITRYN_SHAPE_ITEMS] + r->step - r->item;
}

/* Moves `s`, standing anywhere or nowhere (an empty place), to the row holding `unit` of a sum. */
static void stand_at(const litryn_typesetting_view *v, litryn_typesetting_stand *s, unsigned sum,
                     size_t unit)
{
    if (s->place.run && s->piece.packed && holds(&s->place, sum, unit))
    {
        return;
    }
    litryn_blocks_place_near(v->rows, sum, unit, &s->place);
    piece_at(s);
}

void litryn_typesetting_stand_at(const litryn_typesetting_view *v, litryn_typesetting_stand *s,
                                 unsigned kind, size_t i)
{
    if (v->only)
    {
        s->piece = *v->only;
        return;
    }
    stand_at(v, s, kind, i);
}

#define RUN_STAND LITRYN_TYPESETTING_KINDS
#define PARAGRAPH_STAND (LITRYN_TYPESETTING_KINDS + 1u)

/* The paragraph a place's row is of. */
static size_t paragraph_of(const litryn_blocks_place *p)
{
    return p->prefix[LITRYN_SHAPE_PARAGRAPHS] +
           (litryn_shape_row_in(p)->flags & LITRYN_SHAPE_ROW_BEGINS) - 1;
}

static const litryn_typesetting_run *runs_of(const litryn_shape_row *r)
{
    return (const litryn_typesetting_run *)r->runs->records.data + r->run_at;
}

/* The byte after cluster i, read near `s`, which stays where it is. */
static size_t cluster_end(const litryn_typesetting_view *v, const litryn_typesetting_stand *s,
                          size_t i)
{
    litryn_typesetting_cluster c;
    if (litryn_typesetting_piece_holds(&s->piece, LITRYN_TYPESETTING_CLUSTERS, i))
    {
        c = litryn_typesetting_cluster_in(&s->piece, i);
    }
    else
    {
        litryn_typesetting_stand other = {.place = s->place};
        stand_at(v, &other, LITRYN_TYPESETTING_CLUSTERS, i);
        c = litryn_typesetting_cluster_in(&other.piece, i);
    }
    return (size_t)c.logical_start + c.logical_length;
}

const litryn_typesetting_run *litryn_typesetting_run_record(const litryn_typesetting_view *v,
                                                            size_t i)
{
    litryn_typesetting_stand own;
    own.place.run = NULL;
    litryn_typesetting_stand *s = v->near ? &v->near->rows[RUN_STAND] : &own;
    stand_at(v, s, LITRYN_SHAPE_RUNS, i);
    return runs_of(litryn_shape_row_in(&s->place)) + (i - s->place.prefix[LITRYN_SHAPE_RUNS]);
}

litryn_typesetting_run_view litryn_typesetting_run_at(const litryn_typesetting_view *v, size_t i)
{
    litryn_typesetting_near *near = v->near;
    for (size_t k = 0; near && k < near->runs; ++k)
    {
        if (near->run[k].index == i)
        {
            return near->run[k];
        }
    }
    litryn_typesetting_stand own;
    own.place.run = NULL;
    litryn_typesetting_stand *s = near ? &near->rows[RUN_STAND] : &own;
    stand_at(v, s, LITRYN_SHAPE_RUNS, i);
    const litryn_shape_row *r = litryn_shape_row_in(&s->place);
    const size_t at = i - s->place.prefix[LITRYN_SHAPE_RUNS];
    const litryn_typesetting_run *record = runs_of(r) + at;
    litryn_typesetting_run_view run = {
        .record = record,
        .index = i,
        .paragraph = paragraph_of(&s->place),
        .logical_start = record->logical_start + s->piece.logical,
        .first_glyph = record->first_glyph + s->piece.delta[LITRYN_TYPESETTING_GLYPHS],
        .first_cluster = record->first_cluster + s->piece.delta[LITRYN_TYPESETTING_CLUSTERS]};
    /* It ends where the next one starts, but for a hard break between them, which is in no
     * cluster. */
    size_t glyph = v->glyph_count;
    size_t cluster = v->cluster_count;
    if (at + 1 < r->run_count)
    {
        glyph = record[1].first_glyph + s->piece.delta[LITRYN_TYPESETTING_GLYPHS];
        cluster = record[1].first_cluster + s->piece.delta[LITRYN_TYPESETTING_CLUSTERS];
    }
    else if (i + 1 < v->run_count)
    {
        litryn_typesetting_stand after = {.place = s->place};
        stand_at(v, &after, LITRYN_SHAPE_RUNS, i + 1);
        const litryn_typesetting_run *next = runs_of(litryn_shape_row_in(&after.place));
        glyph = next->first_glyph + after.piece.delta[LITRYN_TYPESETTING_GLYPHS];
        cluster = next->first_cluster + after.piece.delta[LITRYN_TYPESETTING_CLUSTERS];
    }
    run.glyph_count = glyph - run.first_glyph;
    run.cluster_count = cluster - run.first_cluster;
    run.logical_length = cluster_end(v, s, cluster - 1) - run.logical_start;
    if (near)
    {
        near->last_run = near->runs < 2 ? near->runs++ : near->last_run ^ 1u;
        near->run[near->last_run] = run;
    }
    return run;
}

litryn_typesetting_start litryn_typesetting_start_at(const litryn_typesetting_view *v, size_t i)
{
    litryn_typesetting_stand own;
    own.place.run = NULL;
    litryn_typesetting_stand *s = v->near ? &v->near->rows[PARAGRAPH_STAND] : &own;
    stand_at(v, s, LITRYN_SHAPE_PARAGRAPHS, i);
    const litryn_shape_row *r = litryn_shape_row_in(&s->place);
    return (litryn_typesetting_start){.logical_start = s->place.prefix[LITRYN_SHAPE_BYTES],
                                      .first_run = s->place.prefix[LITRYN_SHAPE_RUNS],
                                      .base_level = r->base_level,
                                      .results = r->results};
}

litryn_typesetting_paragraph litryn_typesetting_paragraph_at(const litryn_typesetting_view *v,
                                                             size_t i)
{
    litryn_typesetting_near *near = v->near;
    for (size_t k = 0; near && k < near->paragraphs; ++k)
    {
        if (near->paragraph[k].input_paragraph == i)
        {
            return near->paragraph[k];
        }
    }
    litryn_typesetting_stand own;
    own.place.run = NULL;
    litryn_typesetting_stand *s = near ? &near->rows[PARAGRAPH_STAND] : &own;
    stand_at(v, s, LITRYN_SHAPE_PARAGRAPHS, i);
    const litryn_shape_row *r = litryn_shape_row_in(&s->place);
    /* The sums before the next paragraph, which most often starts in the next row or two. */
    litryn_blocks_place next = s->place;
    const size_t *end = v->rows->total;
    if (i + 1 < v->paragraph_count)
    {
        litryn_blocks_place_near(v->rows, LITRYN_SHAPE_PARAGRAPHS, i + 1, &next);
        end = next.prefix;
    }
    const size_t *start = s->place.prefix;
    litryn_typesetting_paragraph p = {
        .input_paragraph = i,
        .logical_start = start[LITRYN_SHAPE_BYTES],
        .policy = (litryn_typesetting_direction)r->policy,
        .base_level = r->base_level,
        .first_item = start[LITRYN_SHAPE_ITEMS] + r->step,
        .first_scalar = start[LITRYN_TYPESETTING_SCALARS],
        .scalar_count = end[LITRYN_TYPESETTING_SCALARS] - start[LITRYN_TYPESETTING_SCALARS],
        .first_grapheme = start[LITRYN_TYPESETTING_GRAPHEMES],
        .grapheme_count = end[LITRYN_TYPESETTING_GRAPHEMES] - start[LITRYN_TYPESETTING_GRAPHEMES],
        .first_run = start[LITRYN_SHAPE_RUNS],
        .run_count = end[LITRYN_SHAPE_RUNS] - start[LITRYN_SHAPE_RUNS],
        .first_glyph = start[LITRYN_TYPESETTING_GLYPHS],
        .glyph_count = end[LITRYN_TYPESETTING_GLYPHS] - start[LITRYN_TYPESETTING_GLYPHS],
        .first_cluster = start[LITRYN_TYPESETTING_CLUSTERS],
        .cluster_count = end[LITRYN_TYPESETTING_CLUSTERS] - start[LITRYN_TYPESETTING_CLUSTERS],
        .first_line =
            r->flags & LITRYN_SHAPE_ROW_LINED ? r->first_line : LITRYN_TYPESETTING_FIRST_LINE_NONE,
        .first_line_probe = (r->flags & LITRYN_SHAPE_ROW_PROBE) != 0,
        .first_line_face_kept = (r->flags & LITRYN_SHAPE_ROW_KEPT) != 0,
        .has_cap = (r->flags & LITRYN_SHAPE_ROW_CAP) != 0};
    p.logical_length = end[LITRYN_SHAPE_BYTES] - p.logical_start;
    memcpy(p.results, r->results, sizeof(p.results));
    if (near)
    {
        near->last_paragraph =
            near->paragraphs < 2 ? near->paragraphs++ : near->last_paragraph ^ 1u;
        near->paragraph[near->last_paragraph] = p;
    }
    return p;
}

litryn_shape_row_text litryn_shape_row_text_at(const litryn_typesetting_view *v, size_t row)
{
    litryn_blocks_place place;
    litryn_blocks_place_at(v->rows, row, &place);
    const litryn_shape_row *r = litryn_shape_row_in(&place);
    const litryn_shape_row *next =
        row + 1 < v->rows->count ? litryn_blocks_get(v->rows, row + 1) : NULL;
    return (litryn_shape_row_text){.paragraph = paragraph_of(&place),
                                   .logical_start = place.prefix[LITRYN_SHAPE_BYTES],
                                   .logical_length = r->bytes,
                                   .first_scalar = place.prefix[LITRYN_TYPESETTING_SCALARS],
                                   .scalar_count = r->count[LITRYN_TYPESETTING_SCALARS],
                                   .first_grapheme = place.prefix[LITRYN_TYPESETTING_GRAPHEMES],
                                   .grapheme_count = r->count[LITRYN_TYPESETTING_GRAPHEMES],
                                   .first_cluster = place.prefix[LITRYN_TYPESETTING_CLUSTERS],
                                   .ends = !next || (next->flags & LITRYN_SHAPE_ROW_BEGINS)};
}

void litryn_typesetting_cap_runs(const litryn_typesetting_view *v,
                                 const litryn_typesetting_paragraph *p, size_t *first, size_t *end)
{
    *first = *end = p->first_run;
    for (size_t i = p->first_run; p->has_cap && i < p->first_run + p->run_count; ++i)
    {
        if (litryn_typesetting_run_record(v, i)->drop_cap)
        {
            *first = *end > p->first_run ? *first : i;
            *end = i + 1;
        }
        else if (*end > p->first_run)
        {
            return;
        }
    }
}

bool litryn_typesetting_joins_next(const litryn_typesetting_view *v, size_t i)
{
    return i + 1 < v->run_count && litryn_typesetting_run_record(v, i + 1)->joined;
}

litryn_typesetting_context litryn_typesetting_context_at(const litryn_typesetting_view *v, size_t i)
{
    litryn_typesetting_near *near = v->near;
    if (near && i >= near->context.run && i < near->context.past)
    {
        return near->context;
    }
    /* Back to the run that opens it, on to the next one that opens another: in their rows by
     * record, between rows by flag. A paragraph's first run always opens one. */
    litryn_typesetting_stand s = {.place.run = NULL};
    stand_at(v, &s, LITRYN_SHAPE_RUNS, i);
    size_t row = s.place.index;
    size_t at = i - s.place.prefix[LITRYN_SHAPE_RUNS];
    size_t past = at + 1;
    const litryn_shape_row *r = litryn_shape_row_in(&s.place);
    while (past < r->run_count && !runs_of(r)[past].opens)
    {
        ++past;
    }
    size_t end = s.place.prefix[LITRYN_SHAPE_RUNS] + past;
    if (past == r->run_count)
    {
        const size_t next = litryn_blocks_find_flagged(v->rows, row + 1, LITRYN_SHAPE_ROW_OPENS);
        end = v->run_count;
        if (next != SIZE_MAX)
        {
            litryn_blocks_place other;
            litryn_blocks_place_at(v->rows, next, &other);
            end = other.prefix[LITRYN_SHAPE_RUNS];
            for (const litryn_typesetting_run *run = runs_of(litryn_shape_row_in(&other));
                 !run->opens; ++run)
            {
                ++end;
            }
        }
    }
    while (at && !runs_of(r)[at].opens)
    {
        --at;
    }
    if (!runs_of(r)[at].opens)
    {
        row = litryn_blocks_find_previous_flagged(v->rows, row, LITRYN_SHAPE_ROW_OPENS);
        litryn_blocks_place_at(v->rows, row, &s.place);
        piece_at(&s);
        r = litryn_shape_row_in(&s.place);
        for (at = r->run_count - 1; !runs_of(r)[at].opens;)
        {
            --at;
        }
    }
    litryn_typesetting_context c = {.start = runs_of(r)[at].logical_start + s.piece.logical,
                                    .run = s.place.prefix[LITRYN_SHAPE_RUNS] + at,
                                    .past = end};
    const litryn_typesetting_run_view last = litryn_typesetting_run_at(v, end - 1);
    c.length = last.logical_start + last.logical_length - c.start;
    if (near)
    {
        near->context = c;
    }
    return c;
}

bool litryn_typesetting_next_face(const litryn_typesetting_view *v, size_t *at,
                                  litryn_typesetting_face *out)
{
    while (*at < v->face_count)
    {
        const size_t i = (*at)++;
        const litryn_u64 bit = UINT64_C(1) << (LITRYN_SHAPE_FACE_SHIFT + i % LITRYN_SHAPE_FACES);
        bool found = (v->rows->flags & bit) != 0;
        if (found && v->face_count > LITRYN_SHAPE_FACES)
        {
            /* Several faces may have its bit: look for a run of its own. */
            found = false;
            for (size_t row = litryn_blocks_find_flagged(v->rows, 0, bit);
                 !found && row != SIZE_MAX; row = litryn_blocks_find_flagged(v->rows, row + 1, bit))
            {
                const litryn_shape_row *r = litryn_blocks_get(v->rows, row);
                for (size_t k = 0; k < r->run_count; ++k)
                {
                    found |= runs_of(r)[k].face.value == v->faces[i];
                }
            }
        }
        if (found)
        {
            *out = (litryn_typesetting_face){v->faces[i]};
            return true;
        }
    }
    return false;
}

size_t litryn_shape_row_paragraph(const litryn_blocks *rows, size_t row)
{
    litryn_blocks_place p;
    litryn_blocks_place_at(rows, row, &p);
    return paragraph_of(&p);
}

size_t litryn_shape_rows_flagged(const litryn_blocks *rows, size_t from, litryn_u64 flags)
{
    const size_t row =
        rows->flags & flags ? litryn_blocks_find_flagged(rows, from, flags) : SIZE_MAX;
    return row == SIZE_MAX ? SIZE_MAX : litryn_shape_row_paragraph(rows, row);
}

size_t litryn_typesetting_next_told(const litryn_typesetting_view *v, size_t i)
{
    if (i >= v->run_count || !(v->rows->flags & LITRYN_SHAPE_ROW_TOLD))
    {
        return v->run_count;
    }
    /* In the row run i is in, which in text all told of is where the last one was, or by flag. */
    litryn_typesetting_stand own;
    own.place.run = NULL;
    litryn_typesetting_stand *s = v->near ? &v->near->rows[RUN_STAND] : &own;
    stand_at(v, s, LITRYN_SHAPE_RUNS, i);
    litryn_blocks_place p = s->place;
    for (;;)
    {
        const litryn_shape_row *r = litryn_shape_row_in(&p);
        const size_t first = p.prefix[LITRYN_SHAPE_RUNS];
        for (size_t k = first < i ? i - first : 0; k < r->run_count; ++k)
        {
            if (runs_of(r)[k].face.value & LITRYN_TYPESETTING_FACE_TOLD)
            {
                return first + k;
            }
        }
        const size_t row = litryn_blocks_find_flagged(v->rows, p.index + 1, LITRYN_SHAPE_ROW_TOLD);
        if (row == SIZE_MAX)
        {
            return v->run_count;
        }
        litryn_blocks_place_at(v->rows, row, &p);
    }
}

static size_t record_start(const litryn_typesetting_piece *p, unsigned kind, size_t i,
                           size_t *probes)
{
    if (probes)
    {
        ++*probes;
    }
    if (kind == LITRYN_TYPESETTING_GRAPHEMES)
    {
        return litryn_typesetting_grapheme_in(p, i).logical_start;
    }
    return kind == LITRYN_TYPESETTING_SCALARS ? litryn_typesetting_scalar_in(p, i).logical_start
                                              : litryn_typesetting_cluster_in(p, i).logical_start;
}

/* The first scalar, grapheme or cluster (`kind`) starting at `byte` or later: in the row whose text
 * holds the byte, or the next row's first. */
static size_t record_lower(const litryn_typesetting_view *v, unsigned kind, size_t count,
                           size_t byte, size_t *probes)
{
    if (byte >= v->rows->total[LITRYN_SHAPE_BYTES])
    {
        return count;
    }
    litryn_typesetting_stand own;
    own.place.run = NULL;
    litryn_typesetting_stand *s = v->near ? &v->near->rows[kind] : &own;
    stand_at(v, s, LITRYN_SHAPE_BYTES, byte);
    size_t lo = s->piece.first[kind];
    size_t hi = s->piece.end[kind];
    /* Each record has a byte at least, so no more of them start before `byte` than the row has
     * bytes there, and in most text as many do: from that many on back, each step twice the last.
     */
    const size_t bytes = byte - s->place.prefix[LITRYN_SHAPE_BYTES];
    hi = bytes < hi - lo ? lo + bytes : hi;
    for (size_t step = 1; lo < hi; step *= 2)
    {
        const size_t back = hi - lo > step ? hi - step : lo;
        if (record_start(&s->piece, kind, back, probes) < byte)
        {
            lo = back + 1;
            break;
        }
        hi = back;
    }
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (record_start(&s->piece, kind, mid, probes) < byte)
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

size_t litryn_typesetting_cluster_lower(const litryn_typesetting_view *view, size_t byte)
{
    return record_lower(view, LITRYN_TYPESETTING_CLUSTERS, view->cluster_count, byte, NULL);
}

size_t litryn_typesetting_scalar_lower(const litryn_typesetting_view *view, size_t byte)
{
    return record_lower(view, LITRYN_TYPESETTING_SCALARS, view->scalar_count, byte, NULL);
}

size_t litryn_typesetting_run_cluster_lower(const litryn_typesetting_view *view,
                                            const litryn_typesetting_run_view *run, size_t byte)
{
    const size_t i = litryn_typesetting_cluster_lower(view, byte);
    const size_t end = run->first_cluster + run->cluster_count;
    return i < run->first_cluster ? run->first_cluster : i < end ? i : end;
}

size_t litryn_typesetting_reset_start(const litryn_typesetting_view *view, size_t from, size_t to,
                                      bool *keeps)
{
    size_t start = to;
    *keeps = false;
    for (size_t i = litryn_typesetting_scalar_lower(view, to); i-- > 0 && !*keeps;)
    {
        const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(view, i);
        if (s.logical_start < from)
        {
            break;
        }
        const litryn_typesetting_line_end end = s.kind == LITRYN_TEXT_ITEM_HARD_BREAK
                                                    ? LITRYN_TYPESETTING_END_RESETS
                                                    : litryn_typesetting_line_end_of(s.value);
        *keeps = end != LITRYN_TYPESETTING_END_RESETS && end != LITRYN_TYPESETTING_END_FOLLOWS;
        start = end == LITRYN_TYPESETTING_END_RESETS ? s.logical_start : start;
    }
    return start;
}

bool litryn_typesetting_cluster_whole(const litryn_typesetting_view *view, size_t scalar,
                                      const litryn_typesetting_cluster *c)
{
    const size_t end = (size_t)c->logical_start + c->logical_length;
    size_t at = c->logical_start;
    for (size_t i = scalar; i < view->scalar_count && at < end; ++i)
    {
        const litryn_typesetting_scalar s = litryn_typesetting_scalar_at(view, i);
        if (s.logical_start != at ||
            (s.logical_length != c->logical_length && s.kind != LITRYN_TEXT_ITEM_TEXT))
        {
            return false;
        }
        at += s.logical_length;
    }
    return at == end && c->logical_length;
}

size_t litryn_typesetting_grapheme_boundary(const litryn_typesetting_view *view, size_t byte,
                                            size_t *probes)
{
    const size_t i =
        record_lower(view, LITRYN_TYPESETTING_GRAPHEMES, view->grapheme_count, byte, probes);
    if (i == view->grapheme_count)
    {
        return byte == view->rows->total[LITRYN_SHAPE_BYTES] ? i : SIZE_MAX;
    }
    if (probes)
    {
        ++*probes;
    }
    return litryn_typesetting_grapheme_at(view, i).logical_start == byte ? i : SIZE_MAX;
}

size_t litryn_typesetting_run_lower(const litryn_typesetting_view *view, size_t byte)
{
    /* The last cluster starting at or before the byte holds it, or a hard break after it does. */
    size_t i = litryn_typesetting_cluster_lower(view, byte + 1);
    if (i)
    {
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(view, i - 1);
        if ((size_t)c.logical_start + c.logical_length > byte)
        {
            return c.run;
        }
    }
    return i < view->cluster_count ? litryn_typesetting_cluster_at(view, i).run : view->run_count;
}
