#include "forward_rows.h"
#include <string.h>

/* `count` elements of `size` bytes after *bytes, where their type lies: *at. */
static litryn_result laid(size_t *bytes, size_t count, size_t size, size_t alignment, size_t *at)
{
    if (*bytes > SIZE_MAX - (alignment - 1))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *at = (*bytes + alignment - 1) / alignment * alignment;
    if (count > (SIZE_MAX - *at) / size)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *bytes = *at + count * size;
    return LITRYN_OK;
}

/* A target's source positions moved by `by`, modular: its construct's where it is written in the
 * document itself, and an empty body's place in it. A gap's are the document's. */
static void shift(litryn_forward_target *x, size_t by)
{
    const bool written =
        x->kind != LITRYN_FORWARD_TARGET_TEXT && x->kind != LITRYN_FORWARD_TARGET_GAP;
    x->marker_origin.start += written && !x->marker_origin.source_entry ? by : 0;
    x->gap_position += x->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY ? by : 0;
}

litryn_result litryn_forward_row_make(litryn_allocator a, const litryn_text_place *place,
                                      size_t inputs, bool in_note,
                                      const litryn_forward_target *targets, size_t count,
                                      const litryn_u32 *mapped, const litryn_forward_row **out)
{
    const size_t mappings = place->chunk->mapping_count;
    size_t bytes = sizeof(litryn_forward_row);
    size_t at[2];
    litryn_result s =
        laid(&bytes, count, sizeof(litryn_forward_target), _Alignof(litryn_forward_target), &at[0]);
    s = s == LITRYN_OK ? laid(&bytes, mappings, sizeof(litryn_u32), _Alignof(litryn_u32), &at[1])
                       : s;
    unsigned char *memory = NULL;
    s = s == LITRYN_OK ? litryn_allocate(a, bytes, _Alignof(max_align_t), (void **)&memory) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_forward_target *held = (litryn_forward_target *)(void *)(memory + at[0]);
    litryn_u32 *holding = (litryn_u32 *)(void *)(memory + at[1]);
    litryn_u64 in = 0;
    for (size_t k = 0; k < count; ++k)
    {
        litryn_forward_target x = targets[k];
        /* Modular: exact either way. */
        x.authority = x.forwarded ? x.authority - inputs : 0;
        x.logical_start -= place->logical;
        x.paragraph = 0;
        shift(&x, 0 - place->base.source);
        in |= x.noted       ? LITRYN_FORWARD_ROW_OF_NOTE
              : x.forwarded ? LITRYN_FORWARD_ROW_OF_INPUT
                            : LITRYN_FORWARD_ROW_OF_TEXT;
        held[k] = x;
    }
    if (mappings)
    {
        memcpy(holding, mapped, mappings * sizeof(*holding));
    }
    litryn_forward_row *row = (litryn_forward_row *)(void *)memory;
    *row = (litryn_forward_row){.allocator = a,
                                .references = 1,
                                .bytes = bytes,
                                .target_count = count,
                                .mapping_count = mappings,
                                .in_note = count && in_note,
                                .held = in,
                                .targets = held,
                                .mappings = holding};
    *out = row;
    return LITRYN_OK;
}

static void row_hold(void *user, const void *record)
{
    (void)user;
    ++((litryn_forward_row *)record)->references;
}

void litryn_forward_row_drop(const litryn_forward_row *held)
{
    litryn_forward_row *row = (litryn_forward_row *)held;
    if (row && !--row->references)
    {
        litryn_deallocate(row->allocator, row, row->bytes, _Alignof(max_align_t));
    }
}

static void row_drop(void *user, const void *record)
{
    (void)user;
    litryn_forward_row_drop(record);
}

static size_t row_bytes(void *user, const void *record)
{
    (void)user;
    return ((const litryn_forward_row *)record)->bytes;
}

static void row_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const litryn_forward_row *row = chunk->record;
    *shape = (litryn_u64)row->mapping_count << 32 ^ row->target_count;
    for (size_t k = 0; k < row->target_count; ++k)
    {
        *shape = *shape * UINT64_C(11400714819323198485) + row->targets[k].owner.index;
    }
}

static bool target_equal(const litryn_forward_target *a, const litryn_forward_target *b)
{
    return a->authority == b->authority && a->logical_start == b->logical_start &&
           a->logical_length == b->logical_length &&
           litryn_authored_handle_equal(a->owner, b->owner) && a->kind == b->kind &&
           a->paragraph == b->paragraph && a->gap_position == b->gap_position &&
           a->marker_origin.source_entry == b->marker_origin.source_entry &&
           a->marker_origin.start == b->marker_origin.start &&
           a->marker_origin.length == b->marker_origin.length &&
           a->marker_origin.role == b->marker_origin.role &&
           a->marker_origin.occurrence == b->marker_origin.occurrence &&
           litryn_authored_handle_equal(a->scope, b->scope) && a->scoped == b->scoped &&
           a->forwarded == b->forwarded && a->noted == b->noted && a->parted == b->parted;
}

static litryn_result row_equal(void *user, const litryn_driver_chunk *made,
                               const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const litryn_forward_row *a = made->record;
    const litryn_forward_row *b = candidate->record;
    *equal = a->in_note == b->in_note && a->target_count == b->target_count &&
             a->mapping_count == b->mapping_count &&
             (!a->mapping_count ||
              !memcmp(a->mappings, b->mappings, a->mapping_count * sizeof(*a->mappings)));
    for (size_t k = 0; *equal && k < a->target_count; ++k)
    {
        *equal = target_equal(&a->targets[k], &b->targets[k]);
    }
    return LITRYN_OK;
}

static const litryn_driver_records row_records = {.hold = row_hold,
                                                  .drop = row_drop,
                                                  .charge = row_bytes};

litryn_row_stage litryn_forward_row_stage(litryn_allocator scratch, litryn_allocator store,
                                          size_t count, bool verify)
{
    return (litryn_row_stage){
        .scratch = scratch,
        .store = store,
        .count = count,
        .records = &row_records,
        .stage = {.shape = row_shape, .equal = row_equal, .verify = verify},
    };
}

size_t litryn_forward_target_count(const litryn_forward_targets *t)
{
    return t->row_targets + t->gaps.length;
}

/* The reader's cursor, or for a single read `own`, at no place yet. */
static litryn_forward_cursor *cursor_of(const litryn_forward_targets *t,
                                        litryn_forward_cursor *given, litryn_forward_cursor *own)
{
    if (given)
    {
        return given;
    }
    *own = (litryn_forward_cursor){.of = t, .row = SIZE_MAX};
    return own;
}

/* The row the cursor's place is at, read. */
static const litryn_forward_row *row_read(const litryn_forward_targets *t, litryn_forward_cursor *c)
{
    const litryn_forward_row *row = c->place.record;
    const litryn_text_place *at = litryn_text_place_at(&c->text, t->text, c->place.index);
    c->of = t;
    c->row = c->place.index;
    c->first = c->place.base[LITRYN_FORWARD_ROW_TARGETS];
    c->count = row->target_count;
    c->targets = row->targets;
    c->logical = at->logical;
    c->source = at->base.source;
    c->inputs = c->place.base[LITRYN_FORWARD_ROW_INPUTS];
    return row;
}

/* Row `row`, the cursor brought to it; NULL where there is none. */
static const litryn_forward_row *row_at(const litryn_forward_targets *t, litryn_forward_cursor *c,
                                        size_t row)
{
    if (c->of == t && c->row == row && row != SIZE_MAX)
    {
        return c->place.record;
    }
    const bool found = litryn_driver_place_at(t->rows.sequence, &c->place, row);
    c->of = found ? t : NULL;
    return found ? row_read(t, c) : NULL;
}

bool litryn_forward_read_row(const litryn_forward_targets *t, litryn_forward_cursor *c, size_t row,
                             litryn_forward_row_view *out)
{
    if (!row_at(t, c, row))
    {
        return false;
    }
    *out = (litryn_forward_row_view){.logical = c->logical,
                                     .length = c->text.at.chunk->byte_count,
                                     .inputs = c->inputs,
                                     .input_count = c->place.count[LITRYN_FORWARD_ROW_INPUTS],
                                     .first = c->first,
                                     .count = c->count};
    return true;
}

/* Target `id` as it is held, the cursor brought to its row, or to the gaps. */
static const litryn_forward_target *target_in(const litryn_forward_targets *t,
                                              litryn_forward_cursor *c, size_t id)
{
    if (c->of != t || id - c->first >= c->count)
    {
        if (id < t->row_targets)
        {
            (void)litryn_driver_place_of(t->rows.sequence, &c->place, LITRYN_FORWARD_ROW_TARGETS,
                                         id);
            (void)row_read(t, c);
        }
        else
        {
            c->of = t;
            c->row = SIZE_MAX;
            c->first = t->row_targets;
            c->count = t->gaps.length;
            c->targets = t->gaps.data;
            c->logical = c->source = c->inputs = 0;
        }
    }
    return &c->targets[id - c->first];
}

/* The capture's authority of a target where the cursor is: the text's own is after the inputs. */
static size_t authority_of(const litryn_forward_targets *t, const litryn_forward_cursor *c,
                           const litryn_forward_target *x)
{
    return x->forwarded ? c->inputs + x->authority : t->authorities.length - 1;
}

litryn_forward_target litryn_forward_target_at(const litryn_forward_targets *t,
                                               litryn_forward_cursor *cursor, size_t id)
{
    litryn_forward_cursor own;
    litryn_forward_cursor *c = cursor_of(t, cursor, &own);
    litryn_forward_target x = *target_in(t, c, id);
    x.authority = authority_of(t, c, &x);
    x.logical_start += c->logical;
    x.paragraph = c->row;
    shift(&x, c->source);
    return x;
}

litryn_forward_interval litryn_forward_interval_at(const litryn_forward_targets *t,
                                                   litryn_forward_cursor *cursor, size_t id)
{
    litryn_forward_cursor own;
    litryn_forward_cursor *c = cursor_of(t, cursor, &own);
    const litryn_forward_target *x = target_in(t, c, id);
    return (litryn_forward_interval){.authority = authority_of(t, c, x),
                                     .logical_start = c->logical + x->logical_start,
                                     .logical_length = x->logical_length};
}

/* Its note is the last one begun in or before this row. */
static size_t note_of(const litryn_forward_cursor *c)
{
    return c->row == SIZE_MAX
               ? 0
               : c->place.base[LITRYN_FORWARD_ROW_NOTES] + c->place.count[LITRYN_FORWARD_ROW_NOTES];
}

size_t litryn_forward_target_note(const litryn_forward_targets *t, size_t id)
{
    litryn_forward_cursor c;
    (void)target_in(t, cursor_of(t, NULL, &c), id);
    const litryn_forward_row *row = c.place.record;
    return row && row->in_note ? note_of(&c) : 0;
}

/* The group of target `x` where the cursor is: its row's note's, or its authority's words. */
static size_t group_of(const litryn_forward_targets *t, const litryn_forward_cursor *c,
                       const litryn_forward_target *x)
{
    return x->noted ? t->authorities.length - 1 + note_of(c) : authority_of(t, c, x);
}

size_t litryn_forward_target_group(const litryn_forward_targets *t, litryn_forward_cursor *cursor,
                                   size_t id)
{
    litryn_forward_cursor own;
    litryn_forward_cursor *c = cursor_of(t, cursor, &own);
    const litryn_forward_target *x = target_in(t, c, id);
    return group_of(t, c, x);
}

size_t litryn_forward_group_count(const litryn_forward_targets *t)
{
    return t->authorities.length ? t->authorities.length + t->notes : 0;
}

size_t litryn_forward_mapping_target(const litryn_forward_targets *t, litryn_forward_cursor *cursor,
                                     size_t mapping)
{
    if (!t->text || !t->rows.sequence || mapping >= t->mapping_count)
    {
        return SIZE_MAX;
    }
    litryn_forward_cursor own;
    litryn_forward_cursor *c = cursor_of(t, cursor, &own);
    const litryn_text_place *at = litryn_text_place_of_mapping(&c->text, t->text, mapping);
    const size_t held = mapping - at->mapping;
    const litryn_forward_row *row = row_at(t, c, at->index);
    const litryn_u32 k = row ? row->mappings[held] : LITRYN_FORWARD_ROW_NONE;
    return k == LITRYN_FORWARD_ROW_NONE ? SIZE_MAX : c->first + k;
}

size_t litryn_forward_target_mapping(const litryn_forward_targets *t, size_t id)
{
    litryn_forward_cursor c;
    (void)target_in(t, cursor_of(t, NULL, &c), id);
    const litryn_forward_row *row = c.row == SIZE_MAX ? NULL : c.place.record;
    for (size_t k = 0; row && k < row->mapping_count; ++k)
    {
        if (row->mappings[k] == id - c.first)
        {
            return litryn_text_place_at(&c.text, t->text, c.row)->mapping + k;
        }
    }
    return SIZE_MAX;
}

size_t litryn_forward_paragraph_target(const litryn_forward_targets *t,
                                       litryn_forward_cursor *cursor, size_t paragraph)
{
    litryn_forward_cursor own;
    litryn_forward_cursor *c = cursor_of(t, cursor, &own);
    return row_at(t, c, paragraph) && c->place.count[LITRYN_FORWARD_ROW_OWN]
               ? c->first + c->count - 1
               : SIZE_MAX;
}

size_t litryn_forward_chunk_first(const litryn_forward_targets *t, size_t chunk)
{
    size_t bases[LITRYN_DRIVER_SPACES] = {0};
    if (chunk < litryn_driver_sequence_count(t->rows.sequence))
    {
        (void)litryn_driver_sequence_bases(t->rows.sequence, chunk, bases);
        return bases[LITRYN_FORWARD_ROW_TARGETS];
    }
    return t->row_targets;
}

bool litryn_forward_rows_moved(const litryn_forward_targets *t, size_t i,
                               const litryn_forward_targets *was, size_t j, size_t *first,
                               size_t *end, litryn_forward_moved *out)
{
    const litryn_driver_sequence *s = t->rows.sequence;
    *out = (litryn_forward_moved){0};
    if (!s || !was->rows.sequence)
    {
        return s == was->rows.sequence; /* Neither has a target. */
    }
    litryn_driver_place x = {0};
    litryn_driver_place y = {0};
    if (!litryn_driver_place_at(s, &x, i) || !litryn_driver_place_at(was->rows.sequence, &y, j) ||
        x.record != y.record)
    {
        return false;
    }
    out->target = x.base[LITRYN_FORWARD_ROW_TARGETS] - y.base[LITRYN_FORWARD_ROW_TARGETS];
    /* Modular, by what a group is numbered after (group_of): the authorities before it, and for a
     * note's the notes. */
    const size_t text = t->authorities.length - was->authorities.length;
    const size_t moved[] = {
        text, x.base[LITRYN_FORWARD_ROW_INPUTS] - y.base[LITRYN_FORWARD_ROW_INPUTS],
        text + x.base[LITRYN_FORWARD_ROW_NOTES] - y.base[LITRYN_FORWARD_ROW_NOTES]};
    out->group = moved[0];
    if (moved[1] == moved[0] && moved[2] == moved[0])
    {
        return true;
    }
    /* A chunk with no target goes with the next that has one. */
    const litryn_u64 every =
        LITRYN_FORWARD_ROW_OF_TEXT | LITRYN_FORWARD_ROW_OF_INPUT | LITRYN_FORWARD_ROW_OF_NOTE;
    litryn_driver_place next = x;
    const bool held = x.flags || litryn_driver_place_at(
                                     s, &next, litryn_driver_sequence_find_flagged(s, i, every));
    for (unsigned k = 3; held && k--;)
    {
        out->group = next.flags >> k & 1 ? moved[k] : out->group;
    }
    litryn_u64 others = 0;
    for (unsigned k = 0; k < 3; ++k)
    {
        others |= moved[k] == out->group ? 0 : UINT64_C(1) << k;
    }
    if (x.flags & others)
    {
        return false;
    }
    const size_t after = litryn_driver_sequence_find_flagged(s, i, others);
    const size_t before = litryn_driver_sequence_find_previous_flagged(s, i, others);
    *end = after < *end ? after : *end;
    *first = before != SIZE_MAX && before >= *first ? before + 1 : *first;
    return true;
}
