#include "linebreak.h"
#include "litryn/vector.h"
/* A qualified dependency path avoids colliding with our private header name. */
#include <libunibreak/src/linebreak.h>

struct litryn_linebreak_result
{
    litryn_allocator allocator;
    const litryn_typesetting_result *typesetting;
    litryn_u64 generation; /* Of typesetting, when analyzed. */
    litryn_vector paragraphs, opportunities;
};

typedef struct builder
{
    litryn_linebreak_result *result;
    litryn_typesetting_view input;
    litryn_linebreak_work work;
    litryn_vector scalars, breaks;
    size_t cluster;
} builder;

/* Both candidates and shaping clusters are in logical order, including RTL.
 * One monotone cursor spans run boundaries, without inspecting glyph metrics. */
static litryn_linebreak_shape_safety shape_safety(builder *b, size_t boundary)
{
    while (b->cluster < b->input.cluster_count)
    {
        const litryn_typesetting_cluster *c = &b->input.clusters[b->cluster];
        if (boundary < c->logical_start)
        {
            break;
        }
        if (boundary - c->logical_start < c->logical_length)
        {
            /* An inline object (LANGUAGE_12 §5) is no text: nothing is shaped across its edges. */
            const bool after_object =
                b->cluster && boundary == c->logical_start &&
                (b->input.clusters[b->cluster - 1].flags & LITRYN_TYPESETTING_CLUSTER_OBJECT);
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

static litryn_result append_boundary(builder *b, size_t paragraph, size_t boundary, bool mandatory,
                                     bool hard_break, bool terminal, bool uax_mandatory,
                                     size_t separator_start, size_t separator_length)
{
    const litryn_linebreak_shape_safety safety =
        hard_break || terminal ? LITRYN_LINEBREAK_SHAPE_SAFE : shape_safety(b, boundary);
    const litryn_linebreak_opportunity opportunity = {.paragraph = paragraph,
                                                      .logical_boundary = boundary,
                                                      .kind = mandatory ? LITRYN_LINEBREAK_MANDATORY
                                                                        : LITRYN_LINEBREAK_OPTIONAL,
                                                      .safety = safety,
                                                      .hard_break = hard_break,
                                                      .terminal = terminal,
                                                      .uax_mandatory = uax_mandatory,
                                                      .separator_start = separator_start,
                                                      .separator_length = separator_length};
    litryn_result status = litryn_vector_append(&b->result->opportunities, &opportunity, 1);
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

/* Whether item `item`'s text is inside \\nobreak. */
static bool nobreak_at(const builder *b, size_t item)
{
    litryn_text_itemization_view view;
    if (!b->input.itemization ||
        litryn_text_itemization_get(b->input.itemization, &view) != LITRYN_OK ||
        item >= view.item_count)
    {
        return false;
    }
    const litryn_typography_context *context =
        litryn_typography_context_at(view.typography, litryn_text_item_get(&view, item).context);
    return context && context->nobreak;
}

/* Inside one OBJECT item, inline maths with breaks (math_parse.h): a U+FFFC per piece and per
 * space between two. After a piece no break; after a space its formula's break, whatever UAX #14
 * says between two objects. -1 inside no such item, else 0 or 1. */
static int math_inside(const builder *b, const litryn_typesetting_scalar *s,
                       const litryn_typesetting_scalar *next)
{
    litryn_text_itemization_view view;
    if (s->kind != LITRYN_TEXT_ITEM_OBJECT || s->item != next->item || !b->input.itemization ||
        litryn_text_itemization_get(b->input.itemization, &view) != LITRYN_OK ||
        s->item >= view.item_count)
    {
        return -1;
    }
    const litryn_text_item item = litryn_text_item_get(&view, s->item);
    if (item.kind != LITRYN_TEXT_ITEM_OBJECT)
    {
        return -1;
    }
    return (int)((s->logical_start - item.logical_start) / 3u % 2u);
}

static litryn_result paragraph(builder *b, size_t index)
{
    const litryn_typesetting_paragraph *p = &b->input.paragraphs[index];
    litryn_linebreak_paragraph record = {.input_paragraph = index,
                                         .logical_start = p->logical_start,
                                         .logical_length = p->logical_length,
                                         .first_opportunity = b->result->opportunities.length};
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
    for (size_t i = 0; i < p->scalar_count; ++i)
    {
        scalars[i] = b->input.scalars[p->first_scalar + i].value;
    }
    /* Neutral default UAX #14: upstream's -strict selects LB1 CJ -> NS, with
     * no language tailoring. Use the batch API, including its LB25 lookahead. */
    if (p->scalar_count != 0)
    {
        set_linebreaks_utf32(scalars, p->scalar_count, "-strict", breaks);
    }
    for (size_t i = 0; i < p->scalar_count; ++i)
    {
        const litryn_typesetting_scalar *s = &b->input.scalars[p->first_scalar + i];
        bool terminal = i + 1 == p->scalar_count;
        bool hard = s->kind == LITRYN_TEXT_ITEM_HARD_BREAK;
        bool mandatory = terminal || hard || breaks[i] == LINEBREAK_MUSTBREAK;
        const int maths = terminal ? -1 : math_inside(b, s, s + 1);
        if (maths == 0 || (!mandatory && maths < 0 && breaks[i] != LINEBREAK_ALLOWBREAK))
        {
            continue;
        }
        mandatory = mandatory && maths < 0;
        if (!terminal && s->grapheme == b->input.scalars[p->first_scalar + i + 1].grapheme)
        {
            ++b->work.egc_restricted;
            continue;
        }
        if (!mandatory && nobreak_at(b, s->item))
        {
            continue; /* Inside \\nobreak: its text stays on one line. */
        }
        bool uax_mandatory = breaks[i] == LINEBREAK_MUSTBREAK;
        size_t separator_start = s->logical_start + s->logical_length;
        if (uax_mandatory || hard)
        {
            separator_start = s->logical_start;
            if (s->value == 0x0a && i != 0 &&
                b->input.scalars[p->first_scalar + i - 1].value == 0x0d)
            {
                separator_start = b->input.scalars[p->first_scalar + i - 1].logical_start;
            }
        }
        status = append_boundary(b, index, s->logical_start + s->logical_length, mandatory, hard,
                                 terminal, uax_mandatory, separator_start,
                                 s->logical_start + s->logical_length - separator_start);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (p->scalar_count == 0)
    {
        status = append_boundary(b, index, p->logical_start + p->logical_length, true, false, true,
                                 false, p->logical_start + p->logical_length, 0);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    record.opportunity_count = b->result->opportunities.length - record.first_opportunity;
    status = litryn_vector_append(&b->result->paragraphs, &record, 1);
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

/* Paragraph `from` of `old` as paragraph `at`: its opportunities moved by the change in its
 * start. */
static litryn_result copy_paragraph(builder *b, const litryn_linebreak_result *old, size_t from,
                                    size_t at)
{
    const litryn_linebreak_paragraph *was =
        &((const litryn_linebreak_paragraph *)old->paragraphs.data)[from];
    const litryn_typesetting_paragraph *p = &b->input.paragraphs[at];
    if (was->logical_length != p->logical_length ||
        was->first_opportunity + was->opportunity_count > old->opportunities.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t delta = p->logical_start - was->logical_start; /* Modulo: in range after. */
    const litryn_linebreak_paragraph record = {.input_paragraph = at,
                                               .logical_start = p->logical_start,
                                               .logical_length = p->logical_length,
                                               .first_opportunity = b->result->opportunities.length,
                                               .opportunity_count = was->opportunity_count};
    litryn_result status = litryn_vector_append(
        &b->result->opportunities,
        (const litryn_linebreak_opportunity *)old->opportunities.data + was->first_opportunity,
        was->opportunity_count);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_linebreak_opportunity *o =
        (litryn_linebreak_opportunity *)b->result->opportunities.data + record.first_opportunity;
    for (size_t i = 0; i < record.opportunity_count; ++i)
    {
        o[i].paragraph = at;
        o[i].logical_boundary += delta;
        o[i].separator_start += delta;
    }
    status = litryn_vector_append(&b->result->paragraphs, &record, 1);
    if (status == LITRYN_OK)
    {
        ++b->work.kept_paragraphs;
    }
    return status;
}

static litryn_result analyze(litryn_allocator allocator,
                             const litryn_typesetting_result *typesetting,
                             const litryn_typesetting_report *shaped,
                             const litryn_linebreak_result *old, litryn_linebreak_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || typesetting == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {0};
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
    litryn_vector *vectors[] = {&result->paragraphs, &result->opportunities, &b.scalars, &b.breaks};
    const size_t sizes[] = {sizeof(litryn_linebreak_paragraph),
                            sizeof(litryn_linebreak_opportunity), sizeof(utf32_t), sizeof(char)};
    const size_t alignments[] = {_Alignof(litryn_linebreak_paragraph),
                                 _Alignof(litryn_linebreak_opportunity), _Alignof(utf32_t),
                                 _Alignof(char)};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(*vectors) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], alignments[i]);
    }
    const size_t now = b.input.paragraph_count;
    const size_t front = old ? shaped->front : 0;
    const size_t back = old ? shaped->back : 0;
    const size_t was = old ? shaped->was : 0;
    if (status == LITRYN_OK && old)
    {
        status = litryn_vector_reserve_exact(&result->opportunities, old->opportunities.length);
    }
    for (size_t i = 0; i < now && status == LITRYN_OK; ++i)
    {
        if (i < front || i >= now - back)
        {
            status = copy_paragraph(&b, old, i < front ? i : i - now + was, i);
            continue;
        }
        /* The cluster cursor only ever lags: start it at the paragraph's own clusters. */
        const litryn_typesetting_paragraph *p = &b.input.paragraphs[i];
        if (old && p->run_count != 0)
        {
            b.cluster = b.input.runs[p->first_run].first_cluster;
        }
        status = paragraph(&b, i);
    }
    litryn_vector_destroy(&b.scalars);
    litryn_vector_destroy(&b.breaks);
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
                                       litryn_linebreak_report *out)
{
    return analyze(allocator, typesetting, NULL, NULL, out);
}

litryn_result litryn_linebreak_analyze_kept(litryn_allocator allocator,
                                            const litryn_typesetting_result *typesetting,
                                            const litryn_typesetting_report *shaped,
                                            const litryn_linebreak_result *previous,
                                            litryn_linebreak_report *out)
{
    const bool usable = shaped && previous && shaped->result == typesetting &&
                        shaped->work.kept_paragraphs && previous->typesetting == typesetting &&
                        previous->generation == shaped->previous_generation &&
                        previous->paragraphs.length == shaped->was &&
                        shaped->front + shaped->back <= shaped->was;
    return analyze(allocator, typesetting, usable ? shaped : NULL, usable ? previous : NULL, out);
}

void litryn_linebreak_destroy(litryn_linebreak_result *result)
{
    if (result == NULL)
    {
        return;
    }
    litryn_vector_destroy(&result->paragraphs);
    litryn_vector_destroy(&result->opportunities);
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
                                   .paragraphs = result->paragraphs.data,
                                   .paragraph_count = result->paragraphs.length,
                                   .opportunities = result->opportunities.data,
                                   .opportunity_count = result->opportunities.length};
    return LITRYN_OK;
}

bool litryn_linebreak_equal(const litryn_linebreak_result *a, const litryn_linebreak_result *c)
{
    if (!a || !c || a->paragraphs.length != c->paragraphs.length ||
        a->opportunities.length != c->opportunities.length)
    {
        return false;
    }
    for (size_t i = 0; i < a->paragraphs.length; ++i)
    {
        const litryn_linebreak_paragraph *x =
            &((const litryn_linebreak_paragraph *)a->paragraphs.data)[i];
        const litryn_linebreak_paragraph *y =
            &((const litryn_linebreak_paragraph *)c->paragraphs.data)[i];
        if (x->input_paragraph != y->input_paragraph || x->logical_start != y->logical_start ||
            x->logical_length != y->logical_length ||
            x->first_opportunity != y->first_opportunity ||
            x->opportunity_count != y->opportunity_count)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->opportunities.length; ++i)
    {
        const litryn_linebreak_opportunity *x =
            &((const litryn_linebreak_opportunity *)a->opportunities.data)[i];
        const litryn_linebreak_opportunity *y =
            &((const litryn_linebreak_opportunity *)c->opportunities.data)[i];
        if (x->paragraph != y->paragraph || x->logical_boundary != y->logical_boundary ||
            x->kind != y->kind || x->safety != y->safety || x->uax_mandatory != y->uax_mandatory ||
            x->separator_start != y->separator_start ||
            x->separator_length != y->separator_length || x->hard_break != y->hard_break ||
            x->terminal != y->terminal)
        {
            return false;
        }
    }
    return true;
}
