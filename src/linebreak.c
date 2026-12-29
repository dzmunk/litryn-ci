#include "linebreak.h"
#include "litryn/vector.h"
#include "typesetting_rows.h"
#include <stdint.h>
#include <string.h>
/* A qualified dependency path avoids colliding with our private header name. */
#include <libunibreak/src/linebreak.h>
/* The UAX #14 class of a scalar, for the runs a dictionary divides (class SA). */
#include <libunibreak/src/linebreakdef.h>

typedef struct builder
{
    litryn_allocator allocator;
    litryn_typesetting_view input;
    litryn_linebreak_work work;
    const litryn_linebreak_dictionaries *dictionaries;
    /* The row's records, and its runs no dictionary divided, before they become its result. */
    litryn_vector records, undivided, scalars, breaks, run, starts, marks;
    size_t cluster, start;
    litryn_u32 flags; /* litryn_linebreak_mark. */
    litryn_text_cursor items;
    litryn_typography_cursor contexts; /* Near the last item read. */
} builder;

/* Both candidates and shaping clusters are in logical order, including RTL.
 * One monotone cursor spans run boundaries, without inspecting glyph metrics. */
static litryn_linebreak_shape_safety shape_safety(builder *b, size_t boundary)
{
    while (b->cluster < b->input.cluster_count)
    {
        const litryn_typesetting_cluster c_value =
            litryn_typesetting_cluster_at(&b->input, b->cluster);
        const litryn_typesetting_cluster *c = &c_value;
        if (boundary < c->logical_start)
        {
            break;
        }
        if (boundary - c->logical_start < c->logical_length)
        {
            /* An inline object (LANGUAGE §5) is no text: nothing is shaped across its edges. */
            const bool after_object =
                b->cluster && boundary == c->logical_start &&
                (litryn_typesetting_cluster_at(&b->input, b->cluster - 1).flags &
                 LITRYN_TYPESETTING_CLUSTER_OBJECT);
            return boundary != c->logical_start ||
                           ((c->flags & LITRYN_TYPESETTING_UNSAFE_TO_BREAK) && !after_object)
                       ? LITRYN_LINEBREAK_REQUIRES_RESHAPE
                       : LITRYN_LINEBREAK_SHAPE_SAFE;
        }
        ++b->cluster;
        ++b->work.clusters_advanced;
    }
    return LITRYN_LINEBREAK_SHAPE_SAFE;
}

/* An opportunity at logical `boundary` in the itemized text. */
static litryn_result append_boundary(builder *b, size_t boundary, bool mandatory, bool hard_break,
                                     bool terminal)
{
    const litryn_linebreak_shape_safety safety =
        mandatory ? LITRYN_LINEBREAK_SHAPE_SAFE : shape_safety(b, boundary);
    const bool unsafe = safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE;
    const litryn_linebreak_record record = {.boundary = (litryn_u32)(boundary - b->start),
                                            .kind = mandatory ? LITRYN_LINEBREAK_MANDATORY
                                                              : LITRYN_LINEBREAK_OPTIONAL,
                                            .safety = (unsigned char)safety,
                                            .hard_break = hard_break,
                                            .terminal = terminal};
    b->flags |= unsafe ? LITRYN_LINEBREAK_UNSAFE : 0u;
    b->work.mandatory += mandatory;
    b->work.optional += !mandatory;
    b->work.requires_reshape += unsafe;
    b->work.shape_safe += !unsafe;
    return litryn_vector_append(&b->records, &record, 1);
}

/* Whether a break after `c` is a break at a space (a word space, a tab, a breaking space of
 * another width, a zero-width space), the line ending in it instead of setting it. */
static bool breaking_space(litryn_u32 c)
{
    return c == '\t' || c == ' ' || c == 0x1680u ||
           (c >= 0x2000u && c <= 0x200Bu && c != 0x2007u) || c == 0x205Fu || c == 0x3000u;
}

/* Whether the text of items `item` and `next` is inside one \\nobreak body, whose edges are free
 * (LANGUAGE "its edges stay as they are"). */
static bool nobreak_at(builder *b, size_t item, size_t next)
{
    litryn_text_itemization_view view;
    if (!b->input.itemization ||
        litryn_text_itemization_get(b->input.itemization, &view) != LITRYN_OK ||
        item >= view.item_count || next >= view.item_count)
    {
        return false;
    }
    const size_t before = litryn_text_item_at(&view, &b->items, item).context;
    return litryn_typography_nobreak_joins(view.typography, &b->contexts, before,
                                           litryn_text_item_at(&view, &b->items, next).context);
}

/* Inside one OBJECT item, inline maths with breaks (math_parse.h): a U+FFFC per piece and per
 * space between two. After a piece no break; after a space its formula's break, whatever UAX #14
 * says between two objects. -1 inside no such item, else 0 or 1. */
static int math_inside(builder *b, const litryn_typesetting_scalar *s,
                       const litryn_typesetting_scalar *next)
{
    litryn_text_itemization_view view;
    if (s->kind != LITRYN_TEXT_ITEM_OBJECT || s->item != next->item || !b->input.itemization ||
        litryn_text_itemization_get(b->input.itemization, &view) != LITRYN_OK ||
        s->item >= view.item_count)
    {
        return -1;
    }
    const litryn_text_item item = litryn_text_item_at(&view, &b->items, s->item);
    if (item.kind != LITRYN_TEXT_ITEM_OBJECT)
    {
        return -1;
    }
    return (int)((s->logical_start - item.logical_start) / 3u % 2u);
}

/* Whether the scalar is of class SA (UAX #14 LB1: South East Asian, its words found by a
 * dictionary). */
static bool complex_context(litryn_u32 value)
{
    if (value < 0x10000)
    {
        return lb_prop_bmp[value] == LBP_SA;
    }
    /* The table's last entry only ends it. */
    const struct LineBreakProperties *found =
        ub_bsearch(value, lb_prop_supplementary, lb_prop_supplementary_len - 1, sizeof(*found));
    return found && found->prop == LBP_SA;
}

static bool joiner(litryn_u32 value)
{
    return value == 0x200c || value == 0x200d;
}

/* Scalar `i` of row `p`. */
static litryn_typesetting_scalar scalar(const builder *b, const litryn_shape_row_text *p, size_t i)
{
    return litryn_typesetting_scalar_at(&b->input, p->first_scalar + i);
}

/* The runs of a script with a word list in row `p` (docs/TEXT_COMPOSITION.md "Dictionary line
 * breaking"): each maximal stretch of SA scalars of one such script, with the joiners inside it;
 * none goes on over a space, so none into the next row. Each run its script's dictionary divides
 * gains an opportunity between its words; each it cannot is recorded undivided. The run's edges
 * keep UAX #14's answer. */
static litryn_result dictionary_runs(builder *b, const litryn_shape_row_text *p, char *breaks)
{
    for (size_t i = 0; i < p->scalar_count;)
    {
        const char *pack =
            scalar(b, p, i).kind == LITRYN_TEXT_ITEM_TEXT && complex_context(scalar(b, p, i).value)
                ? litryn_line_dictionary_pack(scalar(b, p, i).script.tag)
                : NULL;
        if (!pack)
        {
            ++i;
            continue;
        }
        size_t end = i + 1;
        while (end < p->scalar_count && scalar(b, p, end).kind == LITRYN_TEXT_ITEM_TEXT &&
               (joiner(scalar(b, p, end).value) ||
                (complex_context(scalar(b, p, end).value) &&
                 !memcmp(scalar(b, p, end).script.tag, scalar(b, p, i).script.tag, 4))))
        {
            ++end;
        }
        const litryn_line_dictionary *dictionary = NULL;
        if (b->dictionaries && b->dictionaries->get)
        {
            litryn_result status = b->dictionaries->get(b->dictionaries->user, pack, &dictionary);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (!dictionary)
        {
            const size_t from = scalar(b, p, i).logical_start;
            const litryn_typesetting_scalar last = scalar(b, p, end - 1);
            const litryn_paragraph_stretch run = {
                .start = (litryn_u32)(from - p->logical_start),
                .length = (litryn_u32)(last.logical_start + last.logical_length - from)};
            const litryn_result status = litryn_vector_append(&b->undivided, &run, 1);
            if (status != LITRYN_OK)
            {
                return status;
            }
            i = end;
            continue;
        }
        const size_t count = end - i;
        b->run.length = b->starts.length = b->marks.length = 0;
        litryn_result status = litryn_vector_reserve(&b->run, count);
        status = status == LITRYN_OK ? litryn_vector_reserve(&b->starts, count) : status;
        status = status == LITRYN_OK ? litryn_vector_reserve(&b->marks, count) : status;
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_u32 *run = b->run.data;
        size_t *starts = b->starts.data;
        size_t graphemes = 0;
        for (size_t k = 0; k < count; ++k)
        {
            run[k] = scalar(b, p, i + k).value;
            if (!k || scalar(b, p, i + k).grapheme != scalar(b, p, i + k - 1).grapheme)
            {
                starts[graphemes++] = k;
            }
        }
        unsigned char *marks = b->marks.data;
        status = litryn_line_dictionary_segment(dictionary, b->allocator, run, count, starts,
                                                graphemes, marks, &b->work.dictionary);
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t k = 1; k < count; ++k)
        {
            if (marks[k] && breaks[i + k - 1] != LINEBREAK_ALLOWBREAK)
            {
                breaks[i + k - 1] = LINEBREAK_ALLOWBREAK;
                ++b->work.dictionary_breaks;
            }
        }
        i = end;
    }
    return LITRYN_OK;
}

/* A row's opportunities. The rules read its text and the first character of the next row alone:
 * what is before a row says nothing of the breaks in it, and no more than that character is needed
 * for the one after its last (litryn_shape_apart). */
static litryn_result row(void *user, size_t index, litryn_allocator allocator,
                         litryn_paragraph_result **out)
{
    builder *b = user;
    const litryn_shape_row_text text = litryn_shape_row_text_at(&b->input, index);
    const litryn_shape_row_text *p = &text;
    const size_t read = p->scalar_count + !p->ends;
    b->cluster = p->first_cluster;
    b->start = p->logical_start;
    b->flags = 0;
    b->records.length = b->undivided.length = 0;
    litryn_result status = litryn_vector_reserve(&b->scalars, read);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_reserve(&b->breaks, read);
    if (status != LITRYN_OK)
    {
        return status;
    }
    utf32_t *scalars = b->scalars.data;
    char *breaks = b->breaks.data;
    litryn_text_itemization_view view = {0};
    const bool objects = b->input.itemization &&
                         litryn_text_itemization_get(b->input.itemization, &view) == LITRYN_OK &&
                         litryn_text_sequence_has_objects(view.chunks);
    for (size_t i = 0; i < read; ++i)
    {
        const litryn_typesetting_scalar s = scalar(b, p, i);
        scalars[i] = s.value;
        /* A margin note in its line (litryn_text_object.margin) is no part of its text's breaks:
         * read as a combining mark (UAX #14 LB9 and LB10), the text breaks as without it, and
         * where a break falls before it the note goes with the text after it. */
        const litryn_text_object *o = objects && s.kind == LITRYN_TEXT_ITEM_OBJECT
                                          ? litryn_text_object_at(&view, s.logical_start)
                                          : NULL;
        if (o && o->margin && i)
        {
            scalars[i] = 0x0300;
        }
    }
    /* Neutral default UAX #14: upstream's -strict selects LB1 CJ -> NS, with
     * no language tailoring. Use the batch API, including its LB25 lookahead. */
    if (p->scalar_count != 0)
    {
        set_linebreaks_utf32(scalars, read, "-strict", breaks);
        status = dictionary_runs(b, p, breaks);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < p->scalar_count; ++i)
    {
        const litryn_typesetting_scalar s_value = scalar(b, p, i);
        const litryn_typesetting_scalar *s = &s_value;
        const bool terminal = i + 1 == read;
        const litryn_typesetting_scalar next = terminal ? s_value : scalar(b, p, i + 1);
        /* Itemization turns every forced separator into one HardBreak. */
        const bool hard = s->kind == LITRYN_TEXT_ITEM_HARD_BREAK;
        const bool mandatory = terminal || hard;
        const int maths = terminal ? -1 : math_inside(b, s, &next);
        if (maths == 0 || (!mandatory && maths < 0 && breaks[i] != LINEBREAK_ALLOWBREAK))
        {
            continue;
        }
        if (!terminal && s->grapheme == next.grapheme)
        {
            ++b->work.egc_restricted;
            continue;
        }
        /* Inside \\nobreak its text stays on one line: a break between two of its characters,
         * or at one of its spaces, is removed; one at its edge is not. */
        if (!mandatory && nobreak_at(b, s->item, breaking_space(s->value) ? s->item : next.item))
        {
            continue;
        }
        status =
            append_boundary(b, s->logical_start + s->logical_length, mandatory, hard, terminal);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (p->scalar_count == 0)
    {
        status = append_boundary(b, p->logical_start + p->logical_length, true, false, true);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    b->work.scalars += read;
    b->work.dependency_boundaries += read;
    if (read > b->work.peak_temporary_scalars)
    {
        b->work.peak_temporary_scalars = read;
    }
    status = litryn_paragraph_result_make(allocator, &b->records, &b->undivided, out);
    if (status == LITRYN_OK)
    {
        (*out)->flags = b->flags;
    }
    return status;
}

litryn_result litryn_linebreak_fill(const litryn_typesetting_report *shaped,
                                    const litryn_linebreak_dictionaries *dictionaries,
                                    litryn_vector *changes, bool *verified,
                                    litryn_linebreak_work *work)
{
    if (shaped == NULL || shaped->result == NULL || work == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.dictionaries = dictionaries};
    litryn_result status = litryn_typesetting_get(shaped->result, &b.input);
    if (status != LITRYN_OK)
    {
        return status;
    }
    b.allocator = b.input.rows->allocator;

    const struct
    {
        litryn_vector *v;
        size_t size, alignment;
    } scratch[] = {
        {&b.records, sizeof(litryn_linebreak_record), _Alignof(litryn_linebreak_record)},
        {&b.undivided, sizeof(litryn_paragraph_stretch), _Alignof(litryn_paragraph_stretch)},
        {&b.scalars, sizeof(utf32_t), _Alignof(utf32_t)},
        {&b.breaks, sizeof(char), _Alignof(char)},
        {&b.run, sizeof(litryn_u32), _Alignof(litryn_u32)},
        {&b.starts, sizeof(size_t), _Alignof(size_t)},
        {&b.marks, 1, 1}};

    const size_t count = sizeof(scratch) / sizeof(*scratch);
    for (size_t i = 0; i < count && status == LITRYN_OK; ++i)
    {
        status =
            litryn_vector_init(scratch[i].v, b.allocator, scratch[i].size, scratch[i].alignment);
    }
    const litryn_paragraph_result_stage stage = {.slot = LITRYN_PARAGRAPH_BREAKS,
                                                 .tables =
                                                     dictionaries ? dictionaries->generation : 0,
                                                 .make = row,
                                                 .maker = &b};
    if (status == LITRYN_OK)
    {
        status = litryn_paragraphs_fill(shaped->result, shaped, &stage, changes, &b.work.filled);
    }
    const litryn_linebreak_work done = b.work;
    if (status == LITRYN_OK && verified)
    {
        status = litryn_paragraphs_filled(shaped->result, &stage, verified);
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_vector_destroy(scratch[i].v);
    }
    if (status == LITRYN_OK)
    {
        *work = done;
    }
    return status;
}

/* Where a record of a row that starts at `start` stands. */
static bool opportunity(const litryn_linebreak_record *r, size_t start,
                        litryn_linebreak_opportunity *out)
{
    if (!r)
    {
        return false;
    }
    const size_t boundary = start + r->boundary;
    *out = (litryn_linebreak_opportunity){.logical_boundary = boundary,
                                          .kind = (litryn_linebreak_kind)r->kind,
                                          .safety = (litryn_linebreak_shape_safety)r->safety,
                                          .visible_end = boundary - r->hard_break,
                                          .hard_break = r->hard_break != 0,
                                          .terminal = r->terminal != 0};
    return true;
}

bool litryn_linebreak_next(litryn_row_records *at, litryn_linebreak_opportunity *out)
{
    size_t start = 0;
    const litryn_linebreak_record *r = litryn_row_records_next(at, &start);
    return opportunity(r, start, out);
}

bool litryn_linebreak_previous(litryn_row_records *at, litryn_linebreak_opportunity *out)
{
    size_t start = 0;
    const litryn_linebreak_record *r = litryn_row_records_previous(at, &start);
    return opportunity(r, start, out);
}

bool litryn_linebreak_at(const litryn_typesetting_view *v, size_t i, size_t byte,
                         litryn_linebreak_opportunity *out)
{
    litryn_row_records at = litryn_linebreak_from(v, i, byte);
    return litryn_linebreak_next(&at, out) && out->logical_boundary == byte;
}
