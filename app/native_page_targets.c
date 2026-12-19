#include "native_page_targets.h"

#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

litryn_result litryn_native_enclosing(const litryn_typography_result *typography,
                                      const litryn_authored_result *authored, size_t context,
                                      litryn_authored_core_form first,
                                      litryn_authored_core_form second,
                                      litryn_typography_semantic generated_first,
                                      litryn_typography_semantic generated_second,
                                      litryn_authored_handle *out, size_t *out_generated)
{
    *out = litryn_authored_handle_null();
    *out_generated = SIZE_MAX;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_typography_context *c = litryn_typography_context_at(typography, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == generated_first || c->semantic == generated_second)
        {
            *out_generated = context;
            return LITRYN_OK;
        }
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_node_info info;
            TRY(litryn_authored_result_node(authored, c->owner, &info));
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                litryn_authored_construct_info construct;
                TRY(litryn_authored_result_construct(authored, c->owner, &construct));
                if (construct.core_form == first || construct.core_form == second)
                {
                    *out = c->owner;
                    return LITRYN_OK;
                }
            }
        }
        context = c->parent;
    }
    return LITRYN_OK;
}

litryn_result litryn_native_add_label(litryn_native_presentation *p,
                                      const litryn_typography_result *typography,
                                      const litryn_semantic_entry *entry, size_t generated,
                                      size_t line)
{
    const char *named = entry ? entry->label : "";
    size_t length = strlen(named);
    if (!entry && generated != SIZE_MAX)
    {
        litryn_typography_context made;
        TRY(litryn_typography_get_context(typography, generated, &made));
        named = litryn_typography_semantic_label(typography, &made, &length);
    }
    if (!length)
    {
        return LITRYN_OK;
    }
    const litryn_native_label *seen = p->labels.data;
    for (size_t i = 0; i < p->labels.length; ++i)
    {
        if (strlen(seen[i].label) == length && !memcmp(seen[i].label, named, length))
        {
            return LITRYN_OK;
        }
    }
    litryn_native_label label = {.line = line};
    TRY(litryn_held_text_hold(&p->names, named, length, &label.label));
    return litryn_vector_append(&p->labels, &label, 1);
}

/* The paint index of the display line of paragraph `paragraph` holding logical offset `at`, read on
 * the pages whose paragraphs reach it; SIZE_MAX when none shows it. */
static size_t line_holding(const litryn_text_display_view *display,
                           litryn_text_display_reader *read, size_t paragraph, size_t at)
{
    for (size_t p = 0; p < display->page_count; ++p)
    {
        size_t least = 0;
        size_t most = 0;
        litryn_text_display_page_paragraphs(display, p, &least, &most);
        if (least > paragraph || most < paragraph)
        {
            continue;
        }
        const size_t first = litryn_text_display_page_at(display, p).first_line;
        for (size_t line = first; line < first + litryn_text_display_page_at(display, p).line_count;
             ++line)
        {
            const litryn_glyph_geometry_line l = litryn_text_display_read_line(read, line);
            if (l.paragraph == paragraph && at >= l.logical_start &&
                at - l.logical_start < l.logical_length)
            {
                return line;
            }
        }
    }
    return SIZE_MAX;
}

litryn_result litryn_native_margin_labels(litryn_native_presentation *p,
                                          const litryn_text_itemization_view *items,
                                          const litryn_text_display_view *display,
                                          const litryn_authored_result *authored,
                                          const litryn_semantic_index *index)
{
    litryn_text_display_reader display_read = litryn_text_display_read(display);
    /* Each margin object by its line, in the objects' logical order, which is the lines' source
     * order: only the pages reaching its paragraph are read. */
    size_t paragraph = 0;
    for (size_t o = 0; index && o < items->object_count; ++o)
    {
        if (!items->objects[o].margin)
        {
            continue;
        }
        const size_t at = items->objects[o].logical_start;
        while (paragraph + 1 < items->paragraph_count &&
               items->paragraphs[paragraph + 1].logical_start <= at)
        {
            ++paragraph;
        }
        const size_t line = paragraph < items->paragraph_count
                                ? line_holding(display, &display_read, paragraph, at)
                                : SIZE_MAX;
        if (line == SIZE_MAX)
        {
            continue;
        }
        const litryn_text_paragraph *q = &items->paragraphs[paragraph];
        size_t mapping_at = paragraph;
        for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
            if (m.logical_start != at || !m.logical_length)
            {
                continue;
            }
            litryn_authored_handle owner;
            size_t generated;
            TRY(litryn_native_enclosing(items->typography, authored, m.context,
                                        LITRYN_AUTHORED_CORE_FIGURE, LITRYN_AUTHORED_CORE_FIGURE,
                                        LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
                                        LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE, &owner, &generated));
            const litryn_semantic_entry *entry = litryn_authored_handle_is_valid(owner)
                                                     ? litryn_semantic_find_node(index, owner)
                                                     : NULL;
            TRY(litryn_native_add_label(p, items->typography, entry, generated, line));
            break;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_placed_entries(litryn_vector *out, litryn_authored_core_form form,
                                           const litryn_text_itemization_view *items,
                                           const litryn_text_display_view *display,
                                           const litryn_authored_result *authored,
                                           const litryn_live_native_policy *policy)
{
    const bool tables = form != LITRYN_AUTHORED_CORE_HEADING;
    const litryn_typography_semantic made_by =
        form == LITRYN_AUTHORED_CORE_TABLE    ? LITRYN_TYPOGRAPHY_SEMANTIC_TABLE
        : form == LITRYN_AUTHORED_CORE_FIGURE ? LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE
                                              : LITRYN_TYPOGRAPHY_SEMANTIC_HEADING;
    const litryn_semantic_kind kind = form == LITRYN_AUTHORED_CORE_TABLE ? LITRYN_SEMANTIC_TABLE
                                      : form == LITRYN_AUTHORED_CORE_FIGURE
                                          ? LITRYN_SEMANTIC_FIGURE
                                          : LITRYN_SEMANTIC_HEADING;
    const litryn_semantic_index *index =
        policy->semantics ? policy->semantics : litryn_publishing_semantics(policy->publishing);
    const litryn_semantic_entry *entries = index ? index->entries.data : NULL;
    size_t first = 0;
    while (index && first < index->entries.length && entries[first].story != policy->story)
    {
        ++first;
    }
    /* A story with no entry of the form has none placed: its paragraphs are not read. */
    bool any = false;
    for (size_t k = first; index && !any && k < index->entries.length; ++k)
    {
        any = entries[k].story == policy->story && entries[k].kind == kind;
    }
    if (!any)
    {
        index = NULL;
    }
    litryn_authored_handle previous = litryn_authored_handle_null();
    size_t previous_generated = SIZE_MAX;
    for (size_t i = 0; index && i < items->paragraph_count; ++i)
    {
        const litryn_text_paragraph *q = &items->paragraphs[i];
        if (q->kind != LITRYN_TEXT_PARAGRAPH_TEXT || (!tables && !q->heading_level))
        {
            continue;
        }
        litryn_authored_handle owner;
        size_t generated;
        TRY(litryn_native_enclosing(items->typography, authored, q->context, form, form, made_by,
                                    made_by, &owner, &generated));
        const bool authored_owner = litryn_authored_handle_is_valid(owner);
        if (!authored_owner && generated == SIZE_MAX)
        {
            continue; /* No heading's, or table's, paragraph. */
        }
        if ((authored_owner && litryn_authored_handle_equal(owner, previous)) ||
            (generated != SIZE_MAX && generated == previous_generated))
        {
            continue; /* The same heading's, or table's, next paragraph. */
        }
        previous = owner;
        previous_generated = generated;
        const litryn_semantic_entry *entry = NULL;
        if (authored_owner)
        {
            entry = litryn_semantic_find_node(index, owner);
        }
        else if (generated != SIZE_MAX)
        {
            litryn_typography_context made;
            TRY(litryn_typography_get_context(items->typography, generated, &made));
            entry = litryn_semantic_find_generated(index, policy->story, made.identity.occurrence);
        }
        if (!entry || entry->story != policy->story || entry->kind != kind ||
            (size_t)(entry - entries) < first)
        {
            continue;
        }
        const litryn_native_heading heading = {.rank = (size_t)(entry - entries) - first,
                                               .line = i};
        TRY(litryn_vector_append(out, &heading, 1));
    }
    /* Each one's paragraph (held in line) becomes its first placed line, in source order. */
    litryn_native_heading *headings = out->data;
    size_t h = 0;
    for (size_t k = 0; k < display->line_count && h < out->length; ++k)
    {
        const size_t line = litryn_text_display_source_line(display, k);
        const size_t paragraph = litryn_text_display_line_paragraph(display, line);
        while (h < out->length && headings[h].line < paragraph)
        {
            headings[h++].line = SIZE_MAX; /* Not placed: overset. */
        }
        if (h < out->length && headings[h].line == paragraph)
        {
            headings[h++].line = line;
        }
    }
    for (; h < out->length; ++h)
    {
        headings[h].line = SIZE_MAX;
    }
    return LITRYN_OK;
}

litryn_result litryn_native_labelled(const litryn_native_presentation *was, size_t p, bool *found)
{
    *found = false;
    litryn_text_display_view display;
    TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &display));
    const litryn_native_label *at = was->labels.data;
    for (size_t i = 0; i < was->labels.length && !*found; ++i)
    {
        *found = at[i].line >= display.line_count ||
                 litryn_text_display_line_paragraph(&display, at[i].line) == p;
    }
    return LITRYN_OK;
}
