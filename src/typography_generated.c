/* Generated text: references and running heads, page reads, contents, counter styles, notes and
 * endnotes, shared text, page numbers and counts, and links. */
#include "authored_value.h"
#include "date_names.h"
#include "litryn/vector.h"
#include "typography_build.h"
#include "typography_internal.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* What a reference reads of its target: its label, its number, its title, or its label and title.
 * A label, number or title asked of a target with none stands as `?`, a problem of its own
 * (LANGUAGE §8 "\ref"). */
/* A label as a reference reads it (LANGUAGE §8): a `{tab}` at either end left out and one
 * between its parts a space, then `after`. */
static litryn_result read_label(builder *b, shape *out, const char *label, const char *after)
{
    size_t start = 0, end = strlen(label);
    for (; start < end && label[start] == '\t'; ++start)
    {
    }
    for (; end > start && label[end - 1] == '\t'; --end)
    {
    }
    TRY(litryn_typography_generated_bytes(b, out, label + start, end - start, after));
    char *const held = (char *)b->generated.data + out->generated_at;
    for (size_t k = 0; k < end - start; ++k)
    {
        held[k] = held[k] == '\t' ? ' ' : held[k];
    }
    return LITRYN_OK;
}

static litryn_result entry_text(builder *b, const litryn_semantic_entry *target,
                                reference_show show, shape *out)
{
    if (show == SHOW_LABEL_TITLE)
    {
        const char *const label = target->number[0] ? target->number : "?";
        const char *const title = target->title[0] ? target->title : "?";
        const size_t title_length = strlen(title);
        TRY(read_label(b, out, label, " "));
        const size_t label_length = out->generated_length;
        TRY(litryn_vector_append(&b->generated, title, title_length));
        out->generated_length += title_length;
        out->generated_title = true;
        out->generated_title_start = label_length;
        return LITRYN_OK;
    }
    if (show != SHOW_TITLE && !target->number[0])
    {
        return litryn_typography_generated_text(b, out, "", "?");
    }
    if (show != SHOW_TITLE)
    {
        if (show == SHOW_LABEL)
        {
            return read_label(b, out, target->number, ""); /* "1.2", "Figure 3". */
        }
        const size_t start = target->number_start;
        const size_t end = target->number_end;
        if (start > end || end > strlen(target->number))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_typography_generated_bytes(b, out, target->number + start, end - start, "");
    }
    if (!target->title[0])
    {
        return litryn_typography_generated_text(b, out, "", "?");
    }
    out->generated_title = true;
    out->generated_title_start = 0;
    return litryn_typography_generated_text(b, out, "", target->title);
}

/* What a reference to label reads. A missing target stands as `?` (LANGUAGE "Problems and their
 * stand-ins"), the problem listed by the semantic index (2001). */
litryn_result litryn_typography_reference_text(builder *b, const char *label, reference_show show,
                                               shape *out)
{
    const litryn_semantic_entry *target = litryn_semantic_find_label(index_of(b), label);
    if (!target)
    {
        return litryn_typography_generated_text(b, out, "", "?");
    }
    return entry_text(b, target, show, out);
}

/* The heading kind a running head reads: `\\heading`, any level, or `\\heading(level: k)`. Zero
 * in *level for any; a refusal at the value otherwise. */
static litryn_result heading_kind(builder *b, litryn_authored_handle value, unsigned *level)
{
    *level = 0;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, value, &info));
    char command[16] = {0};
    bool fits = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(info))
    {
        TRY(litryn_typography_name(b, value, command, sizeof(command), &fits));
    }
    if (!fits || strcmp(command, "heading"))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, value, i, &entry));
        if (litryn_publishing_omits(b->request->publishing, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        char key[8] = {0};
        bool key_fits = false;
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            argument.kind == LITRYN_AUTHORED_BINDING && argument.entry_count == 1 &&
            !own_issue(argument))
        {
            TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &key_fits));
        }
        if (!key_fits || strcmp(key, "level") || *level)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry level_value;
        TRY(litryn_authored_result_entry(b->request->authored, entry.target, 0, &level_value));
        litryn_quantity_evaluation q;
        TRY(litryn_typography_evaluate_named(b, level_value.target, &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, level_value.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *level = (unsigned)q.value.as.scalar.numerator;
    }
    return LITRYN_OK;
}

/* \\ref(\\heading(level: k), show:, which:, from:) (LANGUAGE §8): a running head, the heading
 * of that kind current on the page of the repeated text that holds it. `which: first | last` is
 * the first or last such heading on the page; without it, or with none on the page, the last one
 * on an earlier page. `from:` names the text owner whose headings are read (a paginate or story);
 * by default the paginate whose page it is (a page written in a paginate's text is that
 * paginate's), and on any other designed page every text owner, in reading order. No heading
 * qualifying shows nothing. Admitted in repeated text only, which is composed after the text
 * owners and cannot change their layout; in a text owner it would make pagination depend on its
 * own result, so it is refused there, at the heading kind, until page references settle. */
static litryn_result running_head(builder *b, const litryn_authored_handle *values,
                                  reference_show show, shape *out)
{
    unsigned level = 0;
    TRY(heading_kind(b, values[0], &level));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    unsigned which = 0; /* 1 first, 2 last. */
    if (litryn_authored_handle_is_valid(values[2]))
    {
        char word[WORD_BYTES];
        TRY(litryn_typography_value_word(b, values[2], word));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        which = !strcmp(word, "first") ? 1u : !strcmp(word, "last") ? 2u : 0u;
        if (!which)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[2],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    if (b->request->story >= view.story_count || !view.stories[b->request->story].instance ||
        !b->request->placements)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[0],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const size_t instance = view.stories[b->request->story].instance - 1;
    const size_t page = instance < view.instance_count ? view.instances[instance].page : SIZE_MAX;
    if (page >= view.page_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t owner = SIZE_MAX; /* Every text owner. */
    if (litryn_authored_handle_is_valid(values[3]))
    {
        const char *id;
        TRY(litryn_typography_value_symbol(b, values[3], &id));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        for (size_t i = 0; i < view.source_story_count && owner == SIZE_MAX; ++i)
        {
            owner = !view.stories[i].own && !strcmp(view.stories[i].id, id) ? i : SIZE_MAX;
        }
        for (size_t i = 0; i < view.sequence_count && owner == SIZE_MAX; ++i)
        {
            owner = !strcmp(view.sequences[i].id, id) ? view.sequences[i].story : SIZE_MAX;
        }
        if (owner == SIZE_MAX)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[3],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    else
    {
        const litryn_publishing_page *p = &view.pages[page];
        const size_t sequence = p->sequence != SIZE_MAX ? p->sequence
                                : p->inserted           ? p->inserted - 1
                                                        : SIZE_MAX;
        owner = sequence < view.sequence_count ? view.sequences[sequence].story : SIZE_MAX;
    }
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entries = index->entries.data;
    const litryn_semantic_placement *placed = b->request->placements->items;
    size_t first = SIZE_MAX, last = SIZE_MAX, before = SIZE_MAX;
    for (size_t k = 0; k < b->request->placements->count; ++k)
    {
        if (placed[k].entry >= index->entries.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_semantic_entry *e = &entries[placed[k].entry];
        if (e->kind != LITRYN_SEMANTIC_HEADING || (level && e->level != level) ||
            (owner != SIZE_MAX && e->story != owner))
        {
            continue;
        }
        if (placed[k].page == page)
        {
            first = first == SIZE_MAX ? k : first;
            last = k;
        }
        else if (placed[k].page < page)
        {
            before = k;
        }
    }
    size_t chosen = which == 1 ? first : which == 2 ? last : SIZE_MAX;
    chosen = chosen == SIZE_MAX ? before : chosen;
    out->leaf = true;
    out->generated_length = 0;
    return chosen == SIZE_MAX ? LITRYN_OK
                              : entry_text(b, &entries[placed[chosen].entry], show, out);
}

static litryn_result page_read(builder *b, litryn_authored_handle node, const char *label,
                               shape *out);

/* A page field's key (litryn_semantic_page): its place, `place` (`n` bytes), then its text
 * owner's id, whole, held in the builder's names. */
static litryn_result page_key(builder *b, const char *place, int n, const char *id,
                              const char **out)
{
    const size_t length = strlen(id);
    if (n < 0 || length > SIZE_MAX - (size_t)n)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *key = NULL;
    TRY(litryn_held_text_make(&b->names, (size_t)n + length, &key));
    memcpy(key, place, (size_t)n);
    memcpy(key + (size_t)n, id, length);
    *out = key;
    return LITRYN_OK;
}

/* \\ref(id, show: page) (LANGUAGE §12): the label of the page its target was set on, as the
 * last settle pass placed it (the fixed assumption on the first), recorded with the reference's
 * origin so composition can repeat until every value read is where its target was set. A target
 * set on no page (overset, or in no frame) shows `?`. */
static litryn_result page_reference(builder *b, litryn_authored_handle node, const char *label,
                                    shape *out)
{
    if (!litryn_semantic_find_label(index_of(b), label))
    {
        return litryn_typography_reference_text(b, label, SHOW_PAGE, out); /* `?`, reads no page. */
    }
    return page_read(b, node, label, out);
}

static litryn_result page_read(builder *b, litryn_authored_handle node, const char *label,
                               shape *out)
{
    litryn_authored_origin origin;
    TRY(litryn_authored_result_origin(b->request->authored, node, 0, &origin));
    return litryn_typography_page_read_at(b, origin, label, out);
}

/* As page_read, the reading origin given: a generated field's is its call's. */
litryn_result litryn_typography_page_read_at(builder *b, litryn_authored_origin origin,
                                             const char *label, shape *out)
{
    const char *page;
    TRY(litryn_semantic_page_read(b->request->pages, label, origin, &page));
    return litryn_typography_generated_text(b, out, "", page[0] ? page : "?");
}

/* \\ref(id, show: label|number|title|label-title|page), the target its subject: resolved before
 * layout from the semantic index. A missing target stays visible as generated text, reported by
 * preflight. With a heading kind as its subject it is a running head (running_head). */
litryn_result litryn_typography_reference_shape(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"target", "show", "which", "from", NULL};
    litryn_authored_handle values[4];
    TRY(litryn_typography_native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]) || !b->request->publishing)
    {
        return structure_error(b, node);
    }
    reference_show show = SHOW_LABEL;
    if (litryn_authored_handle_is_valid(values[1]))
    {
        char word[WORD_BYTES];
        TRY(litryn_typography_value_word(b, values[1], word));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        if (!strcmp(word, "title"))
        {
            show = SHOW_TITLE;
        }
        else if (!strcmp(word, "label-title"))
        {
            show = SHOW_LABEL_TITLE;
        }
        else if (!strcmp(word, "number"))
        {
            show = SHOW_NUMBER;
        }
        else if (!strcmp(word, "page"))
        {
            show = SHOW_PAGE;
        }
        else if (strcmp(word, "label"))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_node_info target;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &target));
    char command[8] = {0};
    bool fits = false;
    if (target.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(target) &&
        !target.entry_count)
    {
        TRY(litryn_typography_name(b, values[0], command, sizeof(command), &fits));
    }
    if (fits && !strcmp(command, "title"))
    {
        /* \\ref(\\title): the plain text of the document's first \\title, nothing without one
         * (LANGUAGE "\\title, \\author"); it has no page, label or number. */
        for (size_t i = 1; i < 4; ++i)
        {
            if (litryn_authored_handle_is_valid(values[i]) && (i > 1 || show != SHOW_TITLE))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[i],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
        out->leaf = true;
        return litryn_typography_generated_text(b, out, "", index_of(b)->title);
    }
    if (target.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        if (show == SHOW_PAGE)
        {
            /* A heading kind is read on a page; it has no page of its own to show. */
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        return running_head(b, values, show, out);
    }
    for (size_t i = 2; i < 4; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            /* `which:` and `from:` choose among headings of a kind, never an id's one target. */
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[i],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    const char *label;
    TRY(litryn_typography_value_symbol(b, values[0], &label));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->leaf = true;
    size_t row;
    if (!litryn_semantic_find_label(index_of(b), label) &&
        litryn_publishing_element_find(b->request->publishing, label, &row))
    {
        /* A page, frame, story or paginate has no label, number or title of its own: a
         * reference to one shows its page, "continued on page 34" (LANGUAGE §8, §12), the
         * page a page is, a frame's page or where a story's first line was set. */
        if (show == SHOW_NUMBER || show == SHOW_TITLE || show == SHOW_LABEL_TITLE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        return page_read(b, node, label, out);
    }
    if (show == SHOW_PAGE)
    {
        return page_reference(b, node, label, out);
    }
    return litryn_typography_reference_text(b, label, show, out);
}

litryn_result litryn_typography_collect_contents(builder *b, litryn_authored_handle node,
                                                 shape *out)
{
    static const char *const keys[] = {"of", "depth", "style", "page-numbers", NULL};
    litryn_authored_handle values[4];
    out->takes_indent_after = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, false));
    out->own_style = values[2];
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return structure_error(b, node);
    }
    if (litryn_authored_handle_is_valid(values[0]))
    {
        /* A selector call with no options: `\\heading`. */
        litryn_authored_node_info of;
        TRY(litryn_authored_result_node(b->request->authored, values[0], &of));
        char command[16] = {0};
        bool fits = false;
        if (of.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !own_issue(of))
        {
            TRY(litryn_typography_name(b, values[0], command, sizeof(command), &fits));
        }
        if (of.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || own_issue(of))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        const bool figures = fits && !strcmp(command, "figure");
        if (!fits || (strcmp(command, "heading") && strcmp(command, "table") && !figures) ||
            of.entry_count > (figures ? 1u : 0u))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!strcmp(command, "table"))
        {
            out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_TABLES;
        }
        if (figures)
        {
            /* `\\contents(\\figure(kind: plate))`: one kind's figures (LANGUAGE §8). */
            out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
            static const char *const kind_key[] = {"kind", NULL};
            litryn_authored_handle kind[1];
            shape selector = {.info = of,
                              .body_entry = LITRYN_TYPOGRAPHY_NONE,
                              .label_value = litryn_authored_handle_null()};
            TRY(litryn_typography_native_options(b, values[0], &selector, kind_key, kind, false));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
            if (litryn_authored_handle_is_valid(kind[0]))
            {
                TRY(litryn_typography_value_symbol(b, kind[0], &out->contents_kind));
                if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
                if (!strcmp(out->contents_kind, "figure"))
                {
                    out->contents_kind = "";
                }
            }
        }
    }
    if (!out->contents_of)
    {
        out->contents_of = LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    }
    out->contents_depth = 6;
    if (litryn_authored_handle_is_valid(values[1]) &&
        out->contents_of != LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS)
    {
        /* Tables and figures have no levels. */
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, values[1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (litryn_authored_handle_is_valid(values[1]))
    {
        litryn_quantity_evaluation q;
        TRY(litryn_typography_evaluate_named(b, values[1], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            q.value.as.scalar.negative || q.value.as.scalar.denominator != 1 ||
            q.value.as.scalar.numerator < 1 || q.value.as.scalar.numerator > 6)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[1],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->contents_depth = (unsigned)q.value.as.scalar.numerator;
    }
    out->contents_page_numbers = true;
    if (litryn_authored_handle_is_valid(values[3]))
    {
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, values[3], &v));
        if (v.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL || own_issue(v))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[3],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_u32 truth = 0;
        TRY(litryn_authored_result_scalar(b->request->authored, values[3], &truth));
        out->contents_page_numbers = truth != 0;
    }
    return litryn_typography_contents_paragraph(b, node, 0, out);
}

/* The paragraph of a \\contents' entries (LANGUAGE §8), of headings of `level` or zero for any: its
 * `for: \\contents` styles and its own, an authored `style:` (own_style) or a generated one's
 * (contents_style), over its look: page numbers at the line's end after dots, and 2pt between
 * entries. */
litryn_result litryn_typography_contents_paragraph(builder *b, litryn_authored_handle node,
                                                   unsigned level, shape *out)
{
    out->leaf = out->paragraph = true;
    TRY(litryn_typography_collect_for_id(b, "contents", level, "", node, out->own_style,
                                         out->contents_style, &out->paragraph_defaults,
                                         &out->paragraph_style, NULL));
    TRY(litryn_typography_indent_after_of(b, node, "contents", 0, "", out->own_style,
                                          out->contents_style, out));
    litryn_typography_space_look(&out->paragraph_defaults, 0, 36);
    const unsigned stops = 1u << LITRYN_PUBLISHING_TAB_STOPS;
    if (out->contents_page_numbers && !(out->paragraph_defaults.specified & stops))
    {
        out->paragraph_defaults.tab_stops = LITRYN_TAB_LIST_LINE_END_DOTS;
        out->paragraph_defaults.specified |= stops;
    }
    return LITRYN_OK;
}

static litryn_result counter_style(builder *b, litryn_authored_handle node,
                                   litryn_authored_handle own, litryn_authored_handle written,
                                   counted_kind kind, bool label, const char **id)
{
    *id = "";
    if (litryn_authored_handle_is_valid(written))
    {
        return litryn_typography_style_reference(b, written, id);
    }
    const char *named = "";
    if (litryn_authored_handle_is_valid(own))
    {
        TRY(litryn_typography_style_reference(b, own, &named));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    return litryn_typography_counter_style_of(b, node, own, named, kind, label, id);
}

/* The counter property `which` a style sets, NULL when it sets none. */
static const char *counter_style_set(const litryn_publishing_style *style, unsigned which)
{
    const char *set = which == COUNTER_SEPARATOR     ? style->label_separator
                      : which == COUNTER_LABEL_STYLE ? style->label_style
                                                     : style->mark_style;
    return set && (which == COUNTER_SEPARATOR || set[0]) ? set : NULL;
}

/* The style (or for COUNTER_SEPARATOR the separator) an element's `style:` chain (`named`, ""
 * for none) or its kind's `for:` styles set, "" (a separator NULL) when none does; `own`
 * locates an unknown style, null for a generated element's. */
litryn_result litryn_typography_counter_style_of(builder *b, litryn_authored_handle node,
                                                 litryn_authored_handle own, const char *named,
                                                 counted_kind kind, unsigned which, const char **id)
{
    *id = which == COUNTER_SEPARATOR ? NULL : "";
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, node);
    }
    if (named[0])
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 2 * view.style_count));
        size_t at = 0;
        while (at < view.style_count && strcmp(view.styles[at].id, named))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, own,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        while (at != SIZE_MAX) /* An acyclic chain of any length. */
        {
            if (counter_style_set(&view.styles[at], which))
            {
                *id = counter_style_set(&view.styles[at], which);
                return LITRYN_OK;
            }
            at = view.styles[at].base;
        }
    }
    /* Every style matching it, most specific first (litryn_typography_matching_styles). */
    size_t small[16], *matched = small, count = 0;
    bool read = false;
    TRY(litryn_typography_matching_styles(b, kind.command, kind.level, kind.variant, 0, small,
                                          sizeof(small) / sizeof(*small), &matched, &count, &read));
    if (!read)
    {
        return structure_error(b, node);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, count));
    for (size_t m = 0; m < count; ++m)
    {
        if (counter_style_set(&view.styles[matched[m]], which))
        {
            *id = counter_style_set(&view.styles[matched[m]], which);
            break;
        }
    }
    return LITRYN_OK;
}

/* A numbered element's label style (counter_style), held for the context its label is set in
 * (shape.litryn_typography_label_style). */
litryn_result litryn_typography_label_style(builder *b, litryn_authored_handle node,
                                            litryn_authored_handle own,
                                            litryn_authored_handle written, counted_kind kind,
                                            shape *out)
{
    const char *id = "";
    TRY(counter_style(b, node, own, written, kind, true, &id));
    out->label_style = id;
    out->label_value = written;
    return LITRYN_OK;
}

counted_kind litryn_typography_note_kind(bool footnote)
{
    return (counted_kind){footnote ? "footnote" : "endnote", 0, ""};
}

/* \\footnote{…} and \\endnote{…} (LANGUAGE §8). Where written: its mark, the note's label as
 * generated read-only text in the surrounding text's style with `mark-style:` over it, raised as a
 * superscript is; its body is set elsewhere. Where \\endnotes collects an endnote (note_collected):
 * an item, a paragraph scope of `for: \\endnote` styles and its own `style:`, its label the hanging
 * marker. */
litryn_result litryn_typography_collect_note(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "numbering",   "start", "mark-style",
                                       "id",    "label-style", NULL};
    litryn_authored_handle values[6];
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    for (size_t i = 1; i < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++i)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            TRY(litryn_typography_counter_value(b, values[i], i == 2));
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    const litryn_semantic_index *index = b->request->publishing ? index_of(b) : NULL;
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (!entry || entry->kind != LITRYN_SEMANTIC_NOTE)
    {
        return structure_error(b, node);
    }
    const bool footnote = entry->level == 1;
    if (b->note_collected)
    {
        /* An endnote's body where \\endnotes stands, an item of its list; a footnote's at the
         * end of its text, which layout sets at the foot of its reference's column. */
        TRY(litryn_typography_marker_hold(b, out, entry->number, strlen(entry->number), false));
        out->style = out->paragraph = out->list_item = true;
        out->semantic =
            footnote ? LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE : LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        TRY(litryn_typography_label_style(b, node, out->own_style, values[5],
                                          litryn_typography_note_kind(footnote), out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        out->look = (litryn_typography_look){.size = {17, 20}};
        return litryn_typography_collect_for(b, footnote ? "footnote" : "endnote", 0, "", node,
                                             out->own_style, &out->paragraph_defaults,
                                             &out->paragraph_style, out->look_set);
    }
    if (litryn_authored_handle_is_valid(values[5]))
    {
        const char *unused;
        TRY(litryn_typography_style_reference(b, values[5],
                                              &unused)); /* Its label's, where it is collected. */
    }
    const char *mark = "";
    TRY(counter_style(b, node, values[0], values[3], litryn_typography_note_kind(footnote), false,
                      &mark));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (mark[0])
    {
        TRY(litryn_typography_collect_named_id(
            b, mark, litryn_authored_handle_is_valid(values[3]) ? values[3] : node, NULL));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    out->leaf = true;
    out->position = LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT;
    if (!footnote)
    {
        return entry->number[0] ? litryn_typography_generated_text(b, out, entry->number, "")
                                : LITRYN_OK;
    }
    /* A footnote's reference has a place even with no label (one its numbering cannot write): a
     * word joiner, which shows nothing, stands there for layout to find. */
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    return litryn_typography_generated_text(b, out,
                                            entry->number[0] ? entry->number : "\xe2\x81\xa0", "");
}

/* \\endnotes (LANGUAGE §8): where the endnotes of its text written since the last one are set,
 * in order, each an item whose label hangs before its body; the assembly enters them under it. */
litryn_result litryn_typography_collect_endnotes(builder *b, litryn_authored_handle node,
                                                 shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(litryn_typography_native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return structure_error(b, node);
    }
    out->list = true;
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_LIST;
    return LITRYN_OK;
}

/* \\page-number and \\page-count: the label of the field's page, or of the last page. In repeated
 * text, the page it is painted on; in a text owner's own text, settled (page_read). */
/* A \\let string or number written as a command is shown as text (LANGUAGE §12, "Names in
 * use"): `\\edition`, a generated read-only leaf with no options and no body. A value of any other
 * kind written so is refused where it stands. */
litryn_result litryn_typography_collect_shared_text(builder *b, litryn_authored_handle node,
                                                    const litryn_authored_construct_info *construct,
                                                    shape *out, bool *shown)
{
    *shown = false;
    size_t segments = 0;
    litryn_authored_origin spelled;
    const char *name = "";
    litryn_publishing_view view;
    if (!construct->has_name)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment_count(b->request->authored, construct->name,
                                                  &segments));
    /* `\\edition`, a library's `\\house.edition` and a record's field `\\card.title`, whole. */
    size_t length = 0;
    for (size_t k = 0; k < segments; ++k)
    {
        TRY(litryn_authored_result_name_segment(b->request->authored, construct->name, k,
                                                &spelled));
        if (spelled.length > SIZE_MAX - 1 - length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        length += (k != 0) + spelled.length;
    }
    if (!segments || !length)
    {
        return LITRYN_OK;
    }
    char *held = NULL;
    TRY(litryn_held_text_make(&b->names, length, &held));
    size_t used = 0;
    for (size_t k = 0; k < segments; ++k)
    {
        TRY(litryn_authored_result_name_segment(b->request->authored, construct->name, k,
                                                &spelled));
        if (k)
        {
            held[used++] = '.';
        }
        TRY(litryn_typography_copy_origin(b, spelled, (unsigned char *)held + used));
        used += spelled.length;
    }
    name = held;
    /* In a library's artwork, `\\edition` is the library's (LANGUAGE §7). */
    if (segments == 1)
    {
        TRY(litryn_typography_library_qualified(b, spelled, &name));
    }
    TRY(litryn_publishing_get(b->request->publishing, &view));
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v = NULL;
    for (size_t i = 0; !v && i < view.value_count + view.field_count; ++i)
    {
        const litryn_publishing_value *at =
            i < view.value_count ? &view.values[i] : &view.fields[i - view.value_count];
        v = strcmp(at->id, name) ? NULL : at;
    }
    if (!v)
    {
        return LITRYN_OK;
    }
    *shown = true;
    for (size_t i = 0; i < out->info.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &e));
        if (!litryn_publishing_omits(b->request->publishing, e.target))
        {
            return structure_error(b, node); /* An option or a body, `{}` included. */
        }
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_STRING)
    {
        out->leaf = true;
        return litryn_typography_generated_text(b, out, view.strings + v->string, "");
    }
    char text[256]; /* A number's exact spelling. */
    const int n =
        v->kind == LITRYN_PUBLISHING_VALUE_QUANTITY && v->value.kind == LITRYN_QUANTITY_SCALAR
            ? litryn_publishing_value_spell(&v->value, text, sizeof(text))
            : -1;
    if (n < 0)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if ((size_t)n >= sizeof(text))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->leaf = true;
    return litryn_typography_generated_bytes(b, out, text, (size_t)n, "");
}

/* The date \\today and doc.today write (LANGUAGE "\\today"): the document's `date:`, else the
 * date given to the composition; and its `format`, NULL for none, held in `generated`. Its text
 * is written once its context's language is known (litryn_typography_today_text). Without a date,
 * or with a format longer than 64 bytes or naming no part of one, it is refused at `at`. */
litryn_result litryn_typography_today(builder *b, litryn_authored_handle at, const void *format,
                                      size_t length, shape *out)
{
    litryn_publishing_view view;
    litryn_u32 date = b->request->baseline.date;
    if (b->request->publishing &&
        litryn_publishing_get(b->request->publishing, &view) == LITRYN_OK && view.date)
    {
        date = view.date;
    }
    if (!litryn_date_valid(date))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, at,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->leaf = true;
    out->today = date;
    if (!format)
    {
        return LITRYN_OK;
    }
    char room[1];
    size_t written = 0;
    bool named = false;
    if (length > 64 || litryn_date_text(date, NULL, 0, format, length, room, 0, &written, &named) ==
                           LITRYN_DATE_TEXT_FORMAT)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, at,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->today_format = true;
    out->today_format_at = b->generated.length;
    out->today_format_length = length;
    return litryn_vector_append(&b->generated, format, length);
}

/* \\today(format) (LANGUAGE "\\today"), its format a String. */
litryn_result litryn_typography_collect_today(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"format", NULL};
    litryn_authored_handle values[1];
    TRY(litryn_typography_native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]))
    {
        return litryn_typography_today(b, node, NULL, 0, out);
    }
    litryn_authored_node_info format;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &format));
    if (format.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, values[0],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    bool valid = false;
    size_t read = 0;
    litryn_vector spelled;
    TRY(litryn_vector_init(&spelled, b->result->allocator, 1, 1));
    litryn_result r = litryn_authored_decode_string(b->request->source, b->request->source_id,
                                                    b->request->authored, values[0], b->budget,
                                                    &spelled, &read, &valid);
    if (r == LITRYN_OK)
    {
        r = valid ? litryn_typography_today(b, values[0], spelled.data, spelled.length, out)
                  : refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                           LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_vector_destroy(&spelled);
    return r;
}

/* A \\today's text, in the language of its context: its format's, or that language's long date
 * (LANGUAGE "\\today"). */
litryn_result litryn_typography_today_text(builder *b, shape *out, size_t context)
{
    const litryn_typography_text language =
        ((const litryn_typography_context *)b->result->store->contexts.data)[context]
            .values->language;
    char text[1024]; /* A 64-byte format's twelve placeholders, each a month's longest name. */
    size_t length = 0;
    bool named = false;
    const char *format =
        out->today_format ? (const char *)b->generated.data + out->today_format_at : NULL;
    const litryn_date_text_outcome written = litryn_date_text(
        out->today, (const char *)b->result->store->text.data + language.offset, language.length,
        format, out->today_format_length, text, sizeof(text), &length, &named);
    if (written != LITRYN_DATE_TEXT_OK)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, litryn_authored_handle_null(),
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return litryn_typography_generated_bytes(b, out, text, length, "");
}

/* A page's label as generated text: its number in its numbering, prefix included. */
static litryn_result page_label_text(builder *b, const litryn_publishing_view *view, size_t page,
                                     shape *out)
{
    return litryn_typography_generated_text(
        b, out, page < view->page_count ? view->pages[page].label : "", "");
}

litryn_result litryn_typography_collect_page_number(builder *b, litryn_authored_handle node,
                                                    bool count, shape *out)
{
    static const char *const keys[] = {NULL};
    litryn_authored_handle values[1];
    TRY(litryn_typography_native_options(b, node, out, keys, values, false));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_publishing_story *story = &view.stories[b->request->story];
    if (!story->instance)
    {
        /* In a text owner's own text the value can move the text it stands in, so it settles
         * like a page reference (LANGUAGE §12): the last page's label, or the page of this
         * field's line, named by its place in its owner's declaration. Without a page table
         * (no publication composes it) there is nothing to settle against. */
        if (!b->request->pages)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE, node,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->leaf = true;
        if (count)
        {
            return page_read(b, node, LITRYN_SEMANTIC_PAGE_COUNT, out);
        }
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(b->request->authored, node, 0, &at));
        if (at.start < story->declaration.start)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        char place[sizeof("@:") + 20];
        const int n = snprintf(place, sizeof(place), "@%zu:", at.start - story->declaration.start);
        const char *key = "";
        TRY(page_key(b, place, n, story->id, &key));
        return page_read(b, node, key, out);
    }
    out->leaf = true;
    /* The page's label (LANGUAGE §7): its number in its numbering, prefix included; with
     * \\page-count, the last page's. */
    const size_t page = count ? view.page_count - 1
                              : view.instances[view.stories[b->request->story].instance - 1].page;
    return page_label_text(b, &view, page, out);
}

/* doc.page_count() (LANGUAGE §9), as \\page-count is set (litryn_typography_collect_page_number),
 * its reading origin the call's. */
litryn_result litryn_typography_generated_page_count(builder *b, shape *out)
{
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count ||
        (!view.stories[b->request->story].instance && !b->request->pages))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
                      litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->leaf = true;
    if (!view.stories[b->request->story].instance)
    {
        return litryn_typography_page_read_at(b, b->generated_origin, LITRYN_SEMANTIC_PAGE_COUNT,
                                              out);
    }
    return page_label_text(b, &view, view.page_count - 1, out);
}

/* doc.page_number() in a text owner's own text (LANGUAGE §9), as \\page-number is set
 * there (litryn_typography_collect_page_number): the page of its line, read under a key named by
 * its call's place in its owner's declaration, and its call recorded, by which that line is found.
 */
litryn_result litryn_typography_generated_page_number(builder *b, shape *out)
{
    litryn_publishing_view view;
    if (!b->request->publishing ||
        litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK ||
        b->request->story >= view.story_count)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
                      litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_publishing_story *story = &view.stories[b->request->story];
    out->leaf = true;
    if (story->instance)
    {
        return page_label_text(b, &view, view.instances[story->instance - 1].page, out);
    }
    if (!b->request->pages)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE,
                      litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* One call may return several fields, each its own page: the key names the call's place and
     * the field's ordinal among its call's, `@offset+ordinal:story`. */
    const litryn_authored_origin at = b->generated_origin;
    field_call *calls = b->field_calls.data;
    size_t ordinal = 0, k = 0;
    while (k < b->field_calls.length &&
           (calls[k].start != at.start || calls[k].length != at.length ||
            calls[k].entry != at.source_entry))
    {
        ++k;
    }
    if (k == b->field_calls.length)
    {
        const field_call first = {at.source_entry, at.start, at.length, 1};
        TRY(litryn_vector_append(&b->field_calls, &first, 1));
    }
    else
    {
        ordinal = calls[k].count++;
    }
    if (at.start < story->declaration.start)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char place[sizeof("@+:") + 40];
    const int n =
        snprintf(place, sizeof(place), "@%zu+%zu:", at.start - story->declaration.start, ordinal);
    const char *key = "";
    TRY(page_key(b, place, n, story->id, &key));
    out->field_call_set = true;
    out->field_call = at;
    out->field_ordinal = ordinal;
    return litryn_typography_page_read_at(b, at, key, out);
}

/* \\link("scheme:...") or \\link(id), the target its subject, around inline prose; appearance is
 * the declared `link` text style. Targets stay semantic data, not presentation. */
litryn_result litryn_typography_collect_link(builder *b, litryn_authored_handle node, shape *out)
{
    /* The target is the subject: an id, \\link(intro), or an address, \\link("https://…"). */
    static const char *const keys[] = {"target", "style", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_TEXT;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    out->own_style = values[1];
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_node_info target;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &target));
    if (target.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        /* An address names its scheme (`https:`, `mailto:`), so a string never reads as an id
         * and Lua's rule, a colon means an address, holds in source too. */
        bool valid = false;
        size_t read = 0;
        litryn_vector address = {0};
        TRY(litryn_vector_init(&address, b->result->allocator, 1, 1));
        litryn_result decoded = litryn_authored_decode_string(
            b->request->source, b->request->source_id, b->request->authored, values[0], b->budget,
            &address, &read, &valid);
        const char *bytes = address.data;
        size_t colon = 0;
        while (decoded == LITRYN_OK && valid && colon < address.length && bytes[colon] != ':')
        {
            ++colon;
        }
        const bool scheme = valid && colon != 0 && colon < address.length;
        litryn_vector_destroy(&address);
        TRY(decoded);
        if (!scheme)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[0],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    else
    {
        const char *label;
        TRY(litryn_typography_value_symbol(b, values[0], &label));
    }
    out->style = true;
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(litryn_typography_collect_for(b, "link", 0, "", node, out->own_style, NULL, NULL,
                                          NULL));
    }
    return LITRYN_OK;
}
