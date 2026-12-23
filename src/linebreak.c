#include "linebreak.h"
#include "blocks.h"
#include "litryn/vector.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
/* A qualified dependency path avoids colliding with our private header name. */
#include <libunibreak/src/linebreak.h>
/* The UAX #14 class of a scalar, for the runs a dictionary divides (class SA). */
#include <libunibreak/src/linebreakdef.h>

struct litryn_linebreak_result
{
    litryn_allocator allocator;
    const litryn_typesetting_result *typesetting;
    litryn_u64 generation; /* Of typesetting, when analyzed. */
    /* Each paragraph holds one reference to its chunk. */
    litryn_blocks paragraphs;
    litryn_vector undivided;
};

typedef struct builder
{
    litryn_allocator allocator;
    litryn_linebreak_result *result;
    litryn_typesetting_view input;
    litryn_linebreak_work work;
    const litryn_linebreak_dictionaries *dictionaries;
    /* The paragraph's records, relative to its start, before they become its chunk. */
    litryn_vector records, scalars, breaks, run, starts, marks;
    size_t cluster, start;
    litryn_text_cursor items;
    litryn_typography_cursor contexts; /* Near the last item read. */
} builder;

/* The block takes a reference on successful append. Drop the builder's on either outcome. */
static litryn_result chunk_make(builder *b, litryn_linebreak_paragraph *record)
{
    const size_t count = b->records.length;
    const size_t head = offsetof(litryn_linebreak_chunk, records);
    if (count > (SIZE_MAX - head) / sizeof(litryn_linebreak_record))
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_linebreak_chunk *c = NULL;
    const litryn_result status =
        litryn_allocate(b->allocator, head + count * sizeof(litryn_linebreak_record),
                        _Alignof(litryn_linebreak_chunk), (void **)&c);
    if (status != LITRYN_OK)
    {
        return status;
    }
    c->allocator = b->allocator;
    c->references = 1;
    c->count = count;
    if (count)
    {
        memcpy(c->records, b->records.data, count * sizeof(litryn_linebreak_record));
    }
    record->chunk = c;
    const litryn_result added = litryn_blocks_append(&b->result->paragraphs, record);
    litryn_linebreak_chunk_let_go(c);
    return added;
}

static litryn_block_metric measure(const void *entry)
{
    const litryn_linebreak_paragraph *p = entry;
    return (litryn_block_metric){.sum = {p->logical_length, p->opportunity_count}};
}

static void hold(void *entry)
{
    litryn_linebreak_chunk_hold(((litryn_linebreak_paragraph *)entry)->chunk);
}

static void drop(void *entry)
{
    litryn_linebreak_chunk_let_go(((litryn_linebreak_paragraph *)entry)->chunk);
}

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

/* An opportunity at logical `boundary`, its separator the `separator_length` bytes before it. */
static litryn_result append_boundary(builder *b, size_t boundary, bool mandatory, bool hard_break,
                                     bool terminal, bool uax_mandatory, size_t separator_length)
{
    const litryn_linebreak_shape_safety safety =
        hard_break || terminal ? LITRYN_LINEBREAK_SHAPE_SAFE : shape_safety(b, boundary);
    const litryn_linebreak_record record = {.logical_boundary = boundary - b->start,
                                            .kind = mandatory ? LITRYN_LINEBREAK_MANDATORY
                                                              : LITRYN_LINEBREAK_OPTIONAL,
                                            .safety = safety,
                                            .hard_break = hard_break,
                                            .terminal = terminal,
                                            .uax_mandatory = uax_mandatory,
                                            .separator_length = separator_length};
    litryn_result status = litryn_vector_append(&b->records, &record, 1);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (mandatory)
    {
        ++b->work.mandatory;
    }
    else
    {
        ++b->work.optional;
    }
    if (safety == LITRYN_LINEBREAK_SHAPE_SAFE)
    {
        ++b->work.shape_safe;
    }
    else
    {
        ++b->work.requires_reshape;
    }
    return LITRYN_OK;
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
    const struct LineBreakContext neutral = {.lbpLang = NULL};
    return lb_get_char_class(&neutral, value) == LBP_SA;
}

static bool joiner(litryn_u32 value)
{
    return value == 0x200c || value == 0x200d;
}

/* Scalar `i` of paragraph `p`. */
static litryn_typesetting_scalar scalar(const builder *b, const litryn_typesetting_paragraph *p,
                                        size_t i)
{
    return litryn_typesetting_scalar_at(&b->input, p->first_scalar + i);
}

/* The runs of a script with a word list in paragraph `index` (docs/TEXT_COMPOSITION.md "Dictionary
 * line breaking"): each maximal stretch of SA scalars of one such script, with the joiners
 * inside it. Each run its script's dictionary divides gains an opportunity between its words;
 * each it cannot is recorded undivided. The run's edges keep UAX #14's answer. */
static litryn_result dictionary_runs(builder *b, size_t index, char *breaks)
{
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&b->input, index);
    const litryn_typesetting_paragraph *p = &p_shaped;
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
            const litryn_linebreak_undivided record = {
                .paragraph = index,
                .logical_start = scalar(b, p, i).logical_start,
                .logical_end =
                    scalar(b, p, end - 1).logical_start + scalar(b, p, end - 1).logical_length,
                .pack = pack};
            litryn_result status = litryn_vector_append(&b->result->undivided, &record, 1);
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
            if (marks[k] && breaks[i + k - 1] != LINEBREAK_ALLOWBREAK &&
                breaks[i + k - 1] != LINEBREAK_MUSTBREAK)
            {
                breaks[i + k - 1] = LINEBREAK_ALLOWBREAK;
                ++b->work.dictionary_breaks;
            }
        }
        i = end;
    }
    return LITRYN_OK;
}

static litryn_result paragraph(builder *b, size_t index)
{
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&b->input, index);
    const litryn_typesetting_paragraph *p = &p_shaped;
    litryn_linebreak_paragraph record = {.input_paragraph = index,
                                         .logical_start = p->logical_start,
                                         .logical_length = p->logical_length,
                                         .first_opportunity = b->result->paragraphs.total[1]};
    if (p->logical_start != b->result->paragraphs.total[0])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->records.length = 0;
    b->start = p->logical_start;
    litryn_result status = litryn_vector_reserve(&b->scalars, p->scalar_count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_reserve(&b->breaks, p->scalar_count);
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
    for (size_t i = 0; i < p->scalar_count; ++i)
    {
        const litryn_typesetting_scalar s_value =
            litryn_typesetting_scalar_at(&b->input, p->first_scalar + i);
        const litryn_typesetting_scalar *s = &s_value;
        scalars[i] = s->value;
        /* A margin note in its line (litryn_text_object.margin) is no part of its text's breaks:
         * read as a combining mark (UAX #14 LB9 and LB10), the text breaks as without it, and
         * where a break falls before it the note goes with the text after it. */
        const litryn_text_object *o = objects && s->kind == LITRYN_TEXT_ITEM_OBJECT
                                          ? litryn_text_object_at(&view, s->logical_start)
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
        set_linebreaks_utf32(scalars, p->scalar_count, "-strict", breaks);
        status = dictionary_runs(b, index, breaks);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    for (size_t i = 0; i < p->scalar_count; ++i)
    {
        const litryn_typesetting_scalar s_value =
            litryn_typesetting_scalar_at(&b->input, p->first_scalar + i);
        const litryn_typesetting_scalar *s = &s_value;
        bool terminal = i + 1 == p->scalar_count;
        const litryn_typesetting_scalar next =
            terminal ? s_value : litryn_typesetting_scalar_at(&b->input, p->first_scalar + i + 1);
        bool hard = s->kind == LITRYN_TEXT_ITEM_HARD_BREAK;
        bool mandatory = terminal || hard || breaks[i] == LINEBREAK_MUSTBREAK;
        const int maths = terminal ? -1 : math_inside(b, s, &next);
        if (maths == 0 || (!mandatory && maths < 0 && breaks[i] != LINEBREAK_ALLOWBREAK))
        {
            continue;
        }
        mandatory = mandatory && maths < 0;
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
        bool uax_mandatory = breaks[i] == LINEBREAK_MUSTBREAK;
        size_t separator_start = s->logical_start + s->logical_length;
        if (uax_mandatory || hard)
        {
            separator_start = s->logical_start;
            if (s->value == 0x0a && i != 0 &&
                litryn_typesetting_scalar_at(&b->input, p->first_scalar + i - 1).value == 0x0d)
            {
                separator_start =
                    litryn_typesetting_scalar_at(&b->input, p->first_scalar + i - 1).logical_start;
            }
        }
        status =
            append_boundary(b, s->logical_start + s->logical_length, mandatory, hard, terminal,
                            uax_mandatory, s->logical_start + s->logical_length - separator_start);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (p->scalar_count == 0)
    {
        status =
            append_boundary(b, p->logical_start + p->logical_length, true, false, true, false, 0);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    record.opportunity_count = b->records.length;
    litryn_linebreak_record *o = b->records.data;
    for (size_t i = 0, through = 0; i < record.opportunity_count; ++i)
    {
        through = o[i].kind == LITRYN_LINEBREAK_MANDATORY ? i + 1 : through;
        o[i].mandatory_through = through;
    }
    for (size_t i = record.opportunity_count, from = record.opportunity_count; i-- > 0;)
    {
        from = o[i].separator_length ? i : from;
        o[i].separator_from = from;
    }
    status = chunk_make(b, &record);
    if (status != LITRYN_OK)
    {
        return status;
    }
    ++b->work.paragraphs;
    b->work.scalars += p->scalar_count;
    b->work.dependency_boundaries += p->scalar_count;
    if (p->scalar_count > b->work.peak_temporary_scalars)
    {
        b->work.peak_temporary_scalars = p->scalar_count;
    }
    return LITRYN_OK;
}

/* The edit walk visits old paragraphs in order. The missing word list runs
 * are also in order, even when a paragraph contains several. */
static bool undivided_in(const litryn_linebreak_result *old, size_t from, size_t *at,
                         size_t *comparisons)
{
    const litryn_linebreak_undivided *runs = old->undivided.data;
    while (*at < old->undivided.length)
    {
        ++*comparisons;
        if (runs[*at].paragraph >= from)
        {
            return runs[*at].paragraph == from;
        }
        ++*at;
    }
    return false;
}

/* Share up to the next changed paragraph or missing dictionary. An allocator
 * with a different lifetime holds the same chunks in its own descriptors. */
static litryn_result keep_range(builder *b, const litryn_linebreak_result *old, size_t from,
                                size_t count)
{
    litryn_blocks *to = &b->result->paragraphs;
    const size_t at = to->count;
    if (from >= old->paragraphs.count || !count || count > old->paragraphs.count - from ||
        litryn_typesetting_paragraph_at(&b->input, at).logical_start != to->total[0])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = LITRYN_OK;
    if (litryn_blocks_can_share(to, &old->paragraphs))
    {
        status = litryn_blocks_share(to, &old->paragraphs, from, count);
        ++b->work.shared_ranges;
    }
    else
    {
        for (size_t j = 0; j < count && status == LITRYN_OK; ++j)
        {
            const litryn_linebreak_paragraph *old_p = litryn_blocks_get(&old->paragraphs, from + j);
            litryn_linebreak_paragraph p = *old_p;
            p.input_paragraph = at + j;
            p.logical_start = to->total[0];
            p.first_opportunity = to->total[1];
            status = litryn_blocks_append(to, &p);
        }
        b->work.copied_paragraphs += count;
    }
    const litryn_typesetting_paragraph last_shaped =
        litryn_typesetting_paragraph_at(&b->input, at + count - 1);
    const litryn_typesetting_paragraph *last = &last_shaped;
    if (status == LITRYN_OK && to->total[0] != last->logical_start + last->logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->work.kept_paragraphs += count;
    return status;
}

static litryn_result analyze(litryn_allocator allocator,
                             const litryn_typesetting_result *typesetting,
                             const litryn_linebreak_dictionaries *dictionaries,
                             const litryn_typesetting_report *shaped,
                             const litryn_linebreak_result *old, litryn_linebreak_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || typesetting == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.allocator = allocator, .dictionaries = dictionaries};
    litryn_result status = litryn_typesetting_get(typesetting, &b.input);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_linebreak_result *result = NULL;
    status = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_linebreak_result),
                             (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_linebreak_result){.allocator = allocator,
                                        .typesetting = typesetting,
                                        .generation = litryn_typesetting_generation(typesetting)};
    b.result = result;
    status = litryn_blocks_init_held(&result->paragraphs, allocator,
                                     sizeof(litryn_linebreak_paragraph), measure, hold, drop);
    litryn_vector *vectors[] = {&b.records, &result->undivided, &b.scalars, &b.breaks,
                                &b.run,     &b.starts,          &b.marks};
    const size_t sizes[] = {sizeof(litryn_linebreak_record),
                            sizeof(litryn_linebreak_undivided),
                            sizeof(utf32_t),
                            sizeof(char),
                            sizeof(litryn_u32),
                            sizeof(size_t),
                            1};
    const size_t alignments[] = {_Alignof(litryn_linebreak_record),
                                 _Alignof(litryn_linebreak_undivided),
                                 _Alignof(utf32_t),
                                 _Alignof(char),
                                 _Alignof(litryn_u32),
                                 _Alignof(size_t),
                                 1};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(*vectors) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], alignments[i]);
    }
    const size_t now = b.input.paragraph_count;
    size_t undivided = 0;
    litryn_edit_walk walk =
        litryn_edit_walk_of(old ? shaped->changes : NULL, old ? shaped->change_count : 0);
    for (size_t i = 0; i < now && status == LITRYN_OK;)
    {
        /* A kept paragraph is held, unless a run of it went undivided: it is analyzed again,
         * since its word list may have come since. */
        const size_t from = old ? litryn_edit_walk_from(&walk, i) : SIZE_MAX;
        if (from != SIZE_MAX && !undivided_in(old, from, &undivided, &b.work.undivided_comparisons))
        {
            size_t count = litryn_edit_walk_kept(&walk, from, now - i);
            if (undivided < old->undivided.length)
            {
                const litryn_linebreak_undivided *runs = old->undivided.data;
                const size_t until = runs[undivided].paragraph - from;
                count = until < count ? until : count;
            }
            status = keep_range(&b, old, from, count);
            i += count;
            continue;
        }
        /* The cluster cursor only ever lags: start it at the paragraph's own clusters. */
        const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&b.input, i);
        const litryn_typesetting_paragraph *p = &p_shaped;
        if (old && p->run_count != 0)
        {
            b.cluster = litryn_typesetting_run_at(&b.input, p->first_run).first_cluster;
        }
        status = paragraph(&b, i);
        ++i;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_blocks_finish(&result->paragraphs);
    }
    litryn_vector_destroy(&b.records);
    litryn_vector_destroy(&b.scalars);
    litryn_vector_destroy(&b.breaks);
    litryn_vector_destroy(&b.run);
    litryn_vector_destroy(&b.starts);
    litryn_vector_destroy(&b.marks);
    if (status != LITRYN_OK)
    {
        litryn_linebreak_destroy(result);
        return status;
    }
    *out = (litryn_linebreak_report){.result = result, .work = b.work};
    return LITRYN_OK;
}

litryn_result litryn_linebreak_analyze(litryn_allocator allocator,
                                       const litryn_typesetting_result *typesetting,
                                       const litryn_linebreak_dictionaries *dictionaries,
                                       litryn_linebreak_report *out)
{
    return analyze(allocator, typesetting, dictionaries, NULL, NULL, out);
}

litryn_result litryn_linebreak_analyze_kept(litryn_allocator allocator,
                                            const litryn_typesetting_result *typesetting,
                                            const litryn_linebreak_dictionaries *dictionaries,
                                            const litryn_typesetting_report *shaped,
                                            const litryn_linebreak_result *previous,
                                            litryn_linebreak_report *out)
{
    const bool usable = shaped && previous && shaped->result == typesetting &&
                        shaped->work.kept_paragraphs && previous->typesetting == typesetting &&
                        previous->generation == shaped->previous_generation &&
                        previous->paragraphs.count == shaped->was;
    return analyze(allocator, typesetting, dictionaries, usable ? shaped : NULL,
                   usable ? previous : NULL, out);
}

void litryn_linebreak_destroy(litryn_linebreak_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_blocks_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->undivided);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_linebreak_result));
}

litryn_result litryn_linebreak_get(const litryn_linebreak_result *result,
                                   litryn_linebreak_view *out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_linebreak_view){.typesetting = result->typesetting,
                                   .paragraphs = &result->paragraphs,
                                   .paragraph_count = result->paragraphs.count,
                                   .opportunity_count = result->paragraphs.total[1],
                                   .undivided = result->undivided.data,
                                   .undivided_count = result->undivided.length};
    return LITRYN_OK;
}
