#include "native_page_targets.h"

#include "hash_slot.h"
#include "native_semantics.h"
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

/* The id a placed heading, figure or table carries, its index entry's or, generated, its
 * typography context's, as where references to it go: its first line, held once in `p`'s names. */
static litryn_result label_name(const litryn_typography_result *typography,
                                const litryn_semantic_entry *entry, size_t generated,
                                const char **named, size_t *length)
{
    *named = entry ? entry->label : "";
    *length = strlen(*named);
    if (!entry && generated != SIZE_MAX)
    {
        litryn_typography_context made;
        TRY(litryn_typography_get_context(typography, generated, &made));
        *named = litryn_typography_semantic_label(typography, &made, length);
    }
    return LITRYN_OK;
}

static litryn_result add_label(litryn_native_presentation *p,
                               const litryn_typography_result *typography,
                               const litryn_semantic_entry *entry, size_t generated, size_t line)
{
    const char *named;
    size_t length;
    TRY(label_name(typography, entry, generated, &named, &length));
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

/* A figure's label written in a margin note in its line (LANGUAGE §5): set on the line holding
 * its object, which reads its page, as a figure on lines of its own is on its first line. */
static litryn_result margin_labels(litryn_native_presentation *p,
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
            TRY(add_label(p, items->typography, entry, generated, line));
            break;
        }
    }
    return LITRYN_OK;
}

/* Each heading's, figure's or table's (`form`) first placed line (litryn_native_heading), for
 * running heads and contents page numbers: found by the construct the paragraph sits in, as labels
 * are, and named by its rank among the story's entries of the index its text read. A table's first
 * line is its caption's when written above its rows. */
static litryn_result placed_entries(litryn_vector *out, litryn_authored_core_form form,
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

litryn_result litryn_native_places_whole(const litryn_native_presentation *p,
                                         litryn_native_presentation *out,
                                         const litryn_text_itemization_view *items,
                                         const litryn_text_display_view *display,
                                         const litryn_authored_result *authored,
                                         const litryn_live_native_policy *policy)
{
    litryn_text_display_reader display_read = litryn_text_display_read(display);
    /* Each label's first placed line, in the story's source order. */
    litryn_native_label_reader labels_at = {0};
    for (size_t k = 0; k < display->line_count; ++k)
    {
        const size_t line = litryn_text_display_source_line(display, k);
        const size_t paragraph = litryn_text_display_read_paragraph(&display_read, line);
        const size_t before = !k ? SIZE_MAX : litryn_text_display_source_line(display, k - 1);
        if (paragraph >= items->paragraph_count ||
            (before != SIZE_MAX &&
             litryn_text_display_read_paragraph(&display_read, before) == paragraph))
        {
            continue;
        }
        /* Its heading or figure, then its list item or note. */
        const char *labels[2];
        TRY(litryn_native_semantics_paragraph_labels(p, paragraph, &labels_at, labels));
        for (unsigned pass = 0; pass < 2; ++pass)
        {
            const char *label = labels[pass];
            const litryn_native_label *seen = out->labels.data;
            bool known = !label[0];
            for (size_t i = 0; !known && i < out->labels.length; ++i)
            {
                known = !strcmp(seen[i].label, label);
            }
            if (!known)
            {
                const litryn_native_label added = {.line = line, .label = label};
                TRY(litryn_vector_append(&out->labels, &added, 1));
            }
        }
    }
    TRY(margin_labels(out, items, display, authored,
                      litryn_publishing_semantics(policy->publishing)));
    TRY(placed_entries(&out->headings, LITRYN_AUTHORED_CORE_HEADING, items, display, authored,
                       policy));
    TRY(placed_entries(&out->placed_figures, LITRYN_AUTHORED_CORE_FIGURE, items, display, authored,
                       policy));
    return placed_entries(&out->placed_tables, LITRYN_AUTHORED_CORE_TABLE, items, display, authored,
                          policy);
}

/* What a page places (placed_item.kind): a paragraph's label, a margin figure's, and a heading's,
 * figure's or table's first line (PLACED_FORM plus its form's number). */
enum
{
    PLACED_LABEL,
    PLACED_MARGIN,
    PLACED_FORM
};

#define PLACED_FORMS 3u

static const litryn_authored_core_form placed_forms[PLACED_FORMS] = {
    LITRYN_AUTHORED_CORE_HEADING, LITRYN_AUTHORED_CORE_FIGURE, LITRYN_AUTHORED_CORE_TABLE};
static const litryn_typography_semantic placed_made_by[PLACED_FORMS] = {
    LITRYN_TYPOGRAPHY_SEMANTIC_HEADING, LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
    LITRYN_TYPOGRAPHY_SEMANTIC_TABLE};
static const litryn_semantic_kind placed_kinds[PLACED_FORMS] = {
    LITRYN_SEMANTIC_HEADING, LITRYN_SEMANTIC_FIGURE, LITRYN_SEMANTIC_TABLE};

/* One thing a page places, among its lines of flow `flow` (src/page_view.h): its line less the
 * page's first (SIZE_MAX: a paragraph of no line, whose heading is placed nowhere) and its
 * paragraph less the page's base; a paragraph's label, in the story's semantic chunk of that
 * paragraph; for a margin figure, its object's logical offset less its paragraph's. Constructs are
 * found again from the paragraph each time the lists are put together: a context's number is its
 * capture's. */
typedef struct placed_item
{
    unsigned kind, flow;
    size_t line, paragraph, offset;
    const char *label;
} placed_item;

/* A page's lines of one flow, read in the story's source order (composition order), which is the
 * flows in turn and each flow's lines page after page: the paragraphs [start, last] are its to
 * read, those whose first line it holds or, with none, that stand before its first line's; `lead`
 * its first line's paragraph less `start` plus one (zero: the paragraph read last goes on). */
typedef struct placed_flow
{
    size_t start, last, lead;
    bool lines;
} placed_flow;

/* What one page places (placed_item, [first, first + count) of the presentation's), flow by flow.
 * `base` is its first line's paragraph (zero past the last page). `id` is its line chunk's (zero,
 * as for a page of no lines or the paragraphs past the last page: taken by none); `forms` what it
 * was read with: a bit for each form, and one more (bit PLACED_FORMS) for margin figures. */
typedef struct placed_page
{
    litryn_u64 id;
    size_t base;
    size_t first, count;
    unsigned forms;
    placed_flow flows[LITRYN_PAGE_FLOWS];
} placed_page;

/* A capture's places being made page by page (litryn_native_page_places). */
typedef struct places
{
    litryn_native_presentation *p;
    const litryn_text_itemization_view *items;
    const litryn_text_display_view *display;
    const litryn_authored_result *authored;
    const litryn_live_native_policy *policy;
    const litryn_semantic_index *margins; /* The index margin figures' labels are found in. */
    const litryn_semantic_index *ranked;  /* The one headings, figures and tables are ranked in. */
    size_t first;                         /* The story's first entry in `ranked`. */
    unsigned forms;                       /* Bit f: the story has an entry of placed_forms[f]. */
    /* The notes follow all body text in source order, even on a page holding both. */
    litryn_native_label_reader labels_at[LITRYN_PAGE_FLOWS];
    litryn_stage_count *counted;
} places;

/* Page n's runs of lines by flow (src/page_view.h), in flow order and in composition order within
 * a flow: its chunk's, or with none stated one of the text holding every line. */
static const litryn_page_flow_view *page_runs(const litryn_text_display_view *d, size_t n,
                                              litryn_page_flow_view *whole, size_t *count)
{
    const litryn_text_display_line_chunk *k = d->page_lines[n].chunk;
    if (k->flows && k->flow_count)
    {
        *count = k->flow_count;
        return k->flows;
    }
    *whole = (litryn_page_flow_view){.count = k->count, .flow = LITRYN_PAGE_FLOW_TEXT};
    *count = 1;
    return whole;
}

/* The paragraphs of the first and last of page n's lines of flow f in composition order: false
 * when it has none. */
static bool flow_paragraphs(const litryn_text_display_view *d, size_t n, unsigned f, size_t *least,
                            size_t *most)
{
    litryn_page_flow_view whole;
    size_t count = 0;
    const litryn_page_flow_view *runs = page_runs(d, n, &whole, &count);
    const size_t first_line = litryn_text_display_page_at(d, n).first_line;
    bool found = false;
    for (size_t r = 0; r < count; ++r)
    {
        if (runs[r].flow != f || !runs[r].count)
        {
            continue;
        }
        if (!found)
        {
            *least = litryn_text_display_page_paragraph(d, n, first_line + runs[r].line);
        }
        *most =
            litryn_text_display_page_paragraph(d, n, first_line + runs[r].line + runs[r].count - 1);
        found = true;
    }
    return found;
}

static litryn_result place(places *pl, unsigned kind, unsigned flow, size_t line, size_t paragraph,
                           size_t offset, const char *label, placed_page *page)
{
    const placed_item item = {.kind = kind,
                              .flow = flow,
                              .line = line,
                              .paragraph = paragraph - page->base, /* Modular: exact. */
                              .offset = offset,
                              .label = label};
    ++page->count;
    return litryn_vector_append(&pl->p->placed_items, &item, 1);
}

/* The construct of form placed_forms[f] paragraph `paragraph` (a text one) sits in, authored or
 * generated (its context). */
static litryn_result form_owner(const places *pl, unsigned f, size_t paragraph,
                                litryn_authored_handle *owner, size_t *generated)
{
    return litryn_native_enclosing(
        pl->items->typography, pl->authored, pl->items->paragraphs[paragraph].context,
        placed_forms[f], placed_forms[f], placed_made_by[f], placed_made_by[f], owner, generated);
}

/* The figure a margin object at logical offset `at` of paragraph `paragraph` stands in, from the
 * mapping starting there: *found false when none does. */
static litryn_result margin_owner(const places *pl, size_t paragraph, size_t at,
                                  litryn_authored_handle *owner, size_t *generated, bool *found)
{
    const litryn_text_itemization_view *items = pl->items;
    const litryn_text_paragraph *q = &items->paragraphs[paragraph];
    *found = false;
    size_t mapping_at = paragraph;
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        if (m.logical_start != at || !m.logical_length)
        {
            continue;
        }
        *found = true;
        return litryn_native_enclosing(items->typography, pl->authored, m.context,
                                       LITRYN_AUTHORED_CORE_FIGURE, LITRYN_AUTHORED_CORE_FIGURE,
                                       LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
                                       LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE, owner, generated);
    }
    return LITRYN_OK;
}

/* Page lines of one flow in composition order, read one after another (flow_next). */
typedef struct flow_cursor
{
    const litryn_page_flow_view *runs;
    size_t run_count, run, at;
    unsigned flow;
} flow_cursor;

/* The next of the flow's lines (its page line less the page's first), false past the last. */
static bool flow_next(flow_cursor *c, size_t *line)
{
    while (c->run < c->run_count &&
           (c->runs[c->run].flow != c->flow || c->at >= c->runs[c->run].count))
    {
        ++c->run;
        c->at = 0;
    }
    if (c->run == c->run_count)
    {
        return false;
    }
    *line = c->runs[c->run].line + c->at++;
    return true;
}

/* The places of paragraphs [from, to] (below the paragraph count) that are headings', figures' or
 * tables': each construct once, on the first line of its first paragraph among flow `flow`'s lines
 * of page `page_index` (SIZE_MAX: none, the paragraphs past the last page). */
static litryn_result place_forms(places *pl, size_t from, size_t to, size_t page_index,
                                 unsigned flow, placed_page *page)
{
    const litryn_text_itemization_view *items = pl->items;
    litryn_authored_handle previous[PLACED_FORMS];
    size_t previous_generated[PLACED_FORMS];
    for (unsigned f = 0; f < PLACED_FORMS; ++f)
    {
        previous[f] = litryn_authored_handle_null();
        previous_generated[f] = SIZE_MAX;
    }
    flow_cursor lines = {.flow = flow};
    litryn_page_flow_view whole;
    size_t first_line = 0;
    if (page_index != SIZE_MAX)
    {
        lines.runs = page_runs(pl->display, page_index, &whole, &lines.run_count);
        first_line = litryn_text_display_page_at(pl->display, page_index).first_line;
    }
    size_t line = SIZE_MAX; /* The flow's line read last, its paragraphs ascending. */
    size_t paragraph = 0;
    bool more = page_index != SIZE_MAX && flow_next(&lines, &line);
    if (more)
    {
        paragraph = litryn_text_display_page_paragraph(pl->display, page_index, first_line + line);
    }
    for (size_t i = from; pl->forms && i <= to && i < items->paragraph_count; ++i)
    {
        const litryn_text_paragraph *q = &items->paragraphs[i];
        if (q->kind != LITRYN_TEXT_PARAGRAPH_TEXT)
        {
            continue;
        }
        while (more && paragraph < i)
        {
            more = flow_next(&lines, &line);
            paragraph = more ? litryn_text_display_page_paragraph(pl->display, page_index,
                                                                  first_line + line)
                             : 0;
        }
        const size_t at = more && paragraph == i ? line : SIZE_MAX;
        for (unsigned f = 0; f < PLACED_FORMS; ++f)
        {
            if (!(pl->forms & 1u << f) || (!f && !q->heading_level))
            {
                continue;
            }
            litryn_authored_handle owner;
            size_t generated;
            TRY(form_owner(pl, f, i, &owner, &generated));
            const bool authored_owner = litryn_authored_handle_is_valid(owner);
            if ((!authored_owner && generated == SIZE_MAX) ||
                (authored_owner && litryn_authored_handle_equal(owner, previous[f])) ||
                (generated != SIZE_MAX && generated == previous_generated[f]))
            {
                continue; /* None, or the same construct's next paragraph. */
            }
            previous[f] = owner;
            previous_generated[f] = generated;
            TRY(place(pl, PLACED_FORM + f, flow, at, i, 0, NULL, page));
        }
    }
    return LITRYN_OK;
}

/* The first object at or past logical offset `at` (objects are in logical order). */
static size_t object_from(const litryn_text_itemization_view *items, size_t at)
{
    size_t lo = 0;
    size_t hi = items->object_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (items->objects[mid].logical_start < at)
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

/* The margin figures whose objects stand on page `page_index`'s lines of flow `flow`, among
 * paragraphs [least, most]: each on the line holding it, as margin_labels finds it. */
static litryn_result place_margins(places *pl, size_t page_index, unsigned flow, size_t least,
                                   size_t most, placed_page *page)
{
    const litryn_text_itemization_view *items = pl->items;
    if (!pl->margins || !items->object_count || least >= items->paragraph_count)
    {
        return LITRYN_OK;
    }
    const size_t first_line = litryn_text_display_page_at(pl->display, page_index).first_line;
    litryn_page_flow_view whole;
    size_t run_count = 0;
    const litryn_page_flow_view *runs = page_runs(pl->display, page_index, &whole, &run_count);
    const size_t end =
        most + 1 < items->paragraph_count ? items->paragraphs[most + 1].logical_start : SIZE_MAX;
    size_t paragraph = least;
    for (size_t o = object_from(items, items->paragraphs[least].logical_start);
         o < items->object_count && items->objects[o].logical_start < end; ++o)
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
        flow_cursor lines = {.runs = runs, .run_count = run_count, .flow = flow};
        size_t line = SIZE_MAX;
        size_t k = 0;
        while (line == SIZE_MAX && flow_next(&lines, &k))
        {
            const litryn_glyph_geometry_line l =
                litryn_text_display_page_line(pl->display, page_index, first_line + k);
            if (l.paragraph == paragraph && at >= l.logical_start &&
                at - l.logical_start < l.logical_length)
            {
                line = k;
            }
        }
        if (line != SIZE_MAX)
        {
            TRY(place(pl, PLACED_MARGIN, flow, line, paragraph,
                      at - items->paragraphs[paragraph].logical_start, NULL, page));
        }
    }
    return LITRYN_OK;
}

/* Page `page_index`'s places read from its lines, flow by flow: the labels of each paragraph its
 * lines start, the forms of its paragraphs to read and the margin figures on its lines. `before`
 * holds, per flow, the paragraph read last before the page's lines of that flow. False in
 * *ordered when a flow's paragraphs descend somewhere on it. */
static litryn_result page_read(places *pl, size_t page_index, const size_t *before,
                               placed_page *page, bool *ordered)
{
    const litryn_glyph_geometry_page g = litryn_text_display_page_at(pl->display, page_index);
    litryn_page_flow_view whole;
    size_t run_count = 0;
    const litryn_page_flow_view *runs = page_runs(pl->display, page_index, &whole, &run_count);
    *ordered = false;
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        if (!page->flows[f].lines)
        {
            continue;
        }
        flow_cursor lines = {.runs = runs, .run_count = run_count, .flow = f};
        size_t last = before[f];
        size_t k = 0;
        while (flow_next(&lines, &k))
        {
            ++pl->counted->walked;
            const size_t paragraph =
                litryn_text_display_page_paragraph(pl->display, page_index, g.first_line + k);
            if (paragraph == last)
            {
                continue;
            }
            if (last != SIZE_MAX && paragraph < last)
            {
                return LITRYN_OK;
            }
            last = paragraph;
            if (paragraph >= pl->items->paragraph_count)
            {
                continue;
            }
            const char *labels[2];
            TRY(litryn_native_semantics_paragraph_labels(pl->p, paragraph, &pl->labels_at[f],
                                                         labels));
            for (unsigned pass = 0; pass < 2; ++pass)
            {
                TRY(labels[pass][0]
                        ? place(pl, PLACED_LABEL, f, k, paragraph, 0, labels[pass], page)
                        : LITRYN_OK);
            }
        }
    }
    *ordered = true;
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        const placed_flow *at = &page->flows[f];
        if (at->lines)
        {
            TRY(place_forms(pl, at->start, at->last, page_index, f, page));
        }
    }
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        const placed_flow *at = &page->flows[f];
        if (at->lines)
        {
            TRY(place_margins(pl, page_index, f, at->start + at->lead - 1, at->last, page));
        }
    }
    return LITRYN_OK;
}

/* Whether the last capture's paragraphs [from, to] were taken as they were, none of them in a run
 * made again, and the paragraph `from` is now in *now. Runs ascend and stand apart; an empty one
 * (paragraphs added) counts as reaching the paragraph after it. */
static bool remade_maps(const litryn_vector *remade, size_t from, size_t to, size_t *now)
{
    const litryn_native_remade *r = remade->data;
    size_t lo = 0;
    size_t hi = remade->length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t reach =
            r[mid].was_end > r[mid].was_first ? r[mid].was_end : r[mid].was_first + 1;
        if (reach <= from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo < remade->length && r[lo].was_first <= to)
    {
        return false;
    }
    *now =
        lo ? from + (r[lo - 1].first + r[lo - 1].count - r[lo - 1].was_end) : from; /* Modular. */
    return true;
}

/* Whether page `then` of the last capture places what `page` would: its lines are these, read
 * with the same, and each flow's paragraphs to read are that page's, which the semantic lists took
 * from it unmade (`remade`). */
static bool page_kept(const placed_page *then, const placed_page *page, const litryn_vector *remade)
{
    if (then->forms != page->forms)
    {
        return false;
    }
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        const placed_flow *a = &then->flows[f];
        const placed_flow *b = &page->flows[f];
        size_t now = 0;
        if (a->lines != b->lines ||
            (b->lines && (a->lead != b->lead || a->last - a->start != b->last - b->start ||
                          !remade_maps(remade, a->start, a->last, &now) || now != b->start)))
        {
            return false;
        }
    }
    return true;
}

/* The last capture's page whose line chunk's id is `id`, found in its pages by id (`table`, a
 * power of two of slots, each a page's number plus one, zero empty); NULL for none. */
static const placed_page *was_page(const litryn_native_presentation *was, const size_t *table,
                                   size_t mask, litryn_u64 id)
{
    const placed_page *pages = was->placed_pages.data;
    for (size_t slot = litryn_hash_slot(id, mask); table[slot]; slot = (slot + 1) & mask)
    {
        if (pages[table[slot] - 1].id == id)
        {
            return &pages[table[slot] - 1];
        }
    }
    return NULL;
}

/* A label's bytes hashed (FNV-1a), for the set the labels are put together with. */
static litryn_u64 label_hash(const char *label, size_t length)
{
    litryn_u64 h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < length; ++i)
    {
        h = (h ^ (unsigned char)label[i]) * UINT64_C(0x100000001b3);
    }
    return h;
}

/* Whether `label` (length bytes) is already among p's labels, the set `seen` holding each one's
 * number plus one; when not, it is added to the set as label number `adding`. */
static bool label_seen(const litryn_native_presentation *p, size_t *seen, size_t mask,
                       const char *label, size_t length, size_t adding)
{
    const litryn_native_label *labels = p->labels.data;
    size_t slot = litryn_hash_slot(label_hash(label, length), mask);
    for (; seen[slot]; slot = (slot + 1) & mask)
    {
        const char *at = labels[seen[slot] - 1].label;
        if (!strncmp(at, label, length) && !at[length])
        {
            return true;
        }
    }
    seen[slot] = adding + 1;
    return false;
}

/* The first line of page n (zero past the last page). */
static size_t page_first_line(const places *pl, size_t n)
{
    return n < pl->display->page_count ? litryn_text_display_page_at(pl->display, n).first_line : 0;
}

/* The labels put together from the pages' places, in source order (each flow's lines page after
 * page): paragraphs' labels, then margin figures' (each label once, at its first). */
static litryn_result join_labels(places *pl, litryn_allocator a)
{
    litryn_native_presentation *p = pl->p;
    const placed_page *pages = p->placed_pages.data;
    const placed_item *items = p->placed_items.data;
    size_t labelled = 0;
    for (size_t i = 0; i < p->placed_items.length; ++i)
    {
        labelled += items[i].kind < PLACED_FORM;
    }
    size_t slots = 4;
    while (slots / 2 < labelled)
    {
        slots *= 2;
    }
    size_t *seen = NULL;
    TRY(litryn_allocate(a, slots * sizeof(*seen), _Alignof(size_t), (void **)&seen));
    memset(seen, 0, slots * sizeof(*seen));
    litryn_result s = LITRYN_OK;
    for (unsigned kind = PLACED_LABEL; labelled && kind <= PLACED_MARGIN; ++kind)
    {
        for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
        {
            for (size_t n = 0; s == LITRYN_OK && n < p->placed_pages.length; ++n)
            {
                const size_t end = pages[n].first + pages[n].count;
                for (size_t i = pages[n].first; s == LITRYN_OK && i < end; ++i)
                {
                    if (items[i].kind != kind || items[i].flow != f)
                    {
                        continue;
                    }
                    const char *named = items[i].label;
                    size_t length = 0;
                    if (kind == PLACED_MARGIN)
                    {
                        const size_t paragraph = pages[n].base + items[i].paragraph;
                        litryn_authored_handle owner;
                        size_t generated = SIZE_MAX;
                        bool found = false;
                        s = margin_owner(pl, paragraph,
                                         pl->items->paragraphs[paragraph].logical_start +
                                             items[i].offset,
                                         &owner, &generated, &found);
                        const litryn_semantic_entry *entry =
                            found && litryn_authored_handle_is_valid(owner)
                                ? litryn_semantic_find_node(pl->margins, owner)
                                : NULL;
                        named = "";
                        s = s == LITRYN_OK && found ? label_name(pl->items->typography, entry,
                                                                 generated, &named, &length)
                                                    : s;
                    }
                    else
                    {
                        length = strlen(named);
                    }
                    if (s != LITRYN_OK || !length ||
                        label_seen(p, seen, slots - 1, named, length, p->labels.length))
                    {
                        continue;
                    }
                    litryn_native_label label = {.line = page_first_line(pl, n) + items[i].line,
                                                 .label = named};
                    s = kind == PLACED_MARGIN
                            ? litryn_held_text_hold(&p->names, named, length, &label.label)
                            : s;
                    s = s == LITRYN_OK ? litryn_vector_append(&p->labels, &label, 1) : s;
                }
            }
        }
    }
    litryn_deallocate(a, seen, slots * sizeof(*seen), _Alignof(size_t));
    return s;
}

/* Each form's constructs put together from the pages' places in paragraph order (each flow's
 * pages in turn, then the paragraphs past the last page), one whose first paragraph goes on from
 * the paragraph read before it (the same construct) left out. */
static litryn_result join_forms(places *pl)
{
    litryn_native_presentation *p = pl->p;
    const placed_page *pages = p->placed_pages.data;
    const placed_item *items = p->placed_items.data;
    litryn_vector *out[PLACED_FORMS] = {&p->headings, &p->placed_figures, &p->placed_tables};
    const litryn_semantic_entry *entries = pl->ranked ? pl->ranked->entries.data : NULL;
    for (unsigned f = 0; f < PLACED_FORMS; ++f)
    {
        litryn_authored_handle previous = litryn_authored_handle_null();
        size_t previous_generated = SIZE_MAX;
        for (unsigned flow = 0; pl->forms & 1u << f && flow < LITRYN_PAGE_FLOWS; ++flow)
        {
            for (size_t n = 0; n < p->placed_pages.length; ++n)
            {
                bool first = true;
                for (size_t i = pages[n].first; i < pages[n].first + pages[n].count; ++i)
                {
                    const placed_item *item = &items[i];
                    if (item->kind != PLACED_FORM + f || item->flow != flow)
                    {
                        continue;
                    }
                    litryn_authored_handle owner;
                    size_t generated;
                    TRY(form_owner(pl, f, pages[n].base + item->paragraph, &owner, &generated));
                    const bool authored_owner = litryn_authored_handle_is_valid(owner);
                    const bool same =
                        (authored_owner && litryn_authored_handle_equal(owner, previous)) ||
                        (generated != SIZE_MAX && generated == previous_generated);
                    previous = owner;
                    previous_generated = generated;
                    if (first && same)
                    {
                        first = false;
                        continue; /* The construct of the paragraph read before. */
                    }
                    first = false;
                    const litryn_semantic_entry *entry = NULL;
                    if (authored_owner)
                    {
                        entry = litryn_semantic_find_node(pl->ranked, owner);
                    }
                    else
                    {
                        litryn_typography_context made;
                        TRY(litryn_typography_get_context(pl->items->typography, generated, &made));
                        entry = litryn_semantic_find_generated(pl->ranked, pl->policy->story,
                                                               made.identity.occurrence);
                    }
                    if (!entry || entry->story != pl->policy->story ||
                        entry->kind != placed_kinds[f] || (size_t)(entry - entries) < pl->first)
                    {
                        continue;
                    }
                    const litryn_native_heading placed = {
                        .rank = (size_t)(entry - entries) - pl->first,
                        .line = item->line == SIZE_MAX ? SIZE_MAX
                                                       : page_first_line(pl, n) + item->line};
                    TRY(litryn_vector_append(out[f], &placed, 1));
                }
            }
        }
    }
    return LITRYN_OK;
}

/* Whether two presentations' labels and placed entries are equal. */
static bool places_equal(const litryn_native_presentation *x, const litryn_native_presentation *y)
{
    const litryn_vector *xs[3] = {&x->headings, &x->placed_figures, &x->placed_tables};
    const litryn_vector *ys[3] = {&y->headings, &y->placed_figures, &y->placed_tables};
    for (unsigned f = 0; f < 3; ++f)
    {
        if (xs[f]->length != ys[f]->length ||
            (xs[f]->length &&
             memcmp(xs[f]->data, ys[f]->data, xs[f]->length * sizeof(litryn_native_heading))))
        {
            return false;
        }
    }
    if (x->labels.length != y->labels.length)
    {
        return false;
    }
    const litryn_native_label *a = x->labels.data;
    const litryn_native_label *b = y->labels.data;
    for (size_t i = 0; i < x->labels.length; ++i)
    {
        if (a[i].line != b[i].line || strcmp(a[i].label, b[i].label))
        {
            return false;
        }
    }
    return true;
}

/* The oracle: the lists made by walking every line equal the ones put together from pages. */
static litryn_result places_verify(const litryn_native_presentation *p,
                                   const litryn_text_itemization_view *items,
                                   const litryn_text_display_view *display,
                                   const litryn_authored_result *authored,
                                   const litryn_live_native_policy *policy, litryn_allocator a)
{
    litryn_native_presentation whole = {0};
    litryn_held_text_init(&whole.names, a);
    litryn_result s = LITRYN_OK;
#define INIT(name, type) \
    s = s == LITRYN_OK ? litryn_vector_init(&whole.name, a, sizeof(type), _Alignof(type)) : s
    INIT(labels, litryn_native_label);
    INIT(headings, litryn_native_heading);
    INIT(placed_figures, litryn_native_heading);
    INIT(placed_tables, litryn_native_heading);
#undef INIT
    s = s == LITRYN_OK ? litryn_native_places_whole(p, &whole, items, display, authored, policy)
                       : s;
    s = s == LITRYN_OK && !places_equal(p, &whole) ? LITRYN_ERROR_INVALID_ARGUMENT : s;
    litryn_vector_destroy(&whole.labels);
    litryn_vector_destroy(&whole.headings);
    litryn_vector_destroy(&whole.placed_figures);
    litryn_vector_destroy(&whole.placed_tables);
    litryn_held_text_destroy(&whole.names);
    return s;
}

litryn_result litryn_native_page_places_init(litryn_native_presentation *p, litryn_allocator a)
{
    TRY(litryn_vector_init(&p->placed_pages, a, sizeof(placed_page), _Alignof(placed_page)));
    return litryn_vector_init(&p->placed_items, a, sizeof(placed_item), _Alignof(placed_item));
}

/* The pages' records, each flow's paragraphs to read set in source order: false in *ordered
 * unless that order is each flow's lines page after page, every composition line from the first
 * placed in turn. The paragraph read last stands in *carried. */
static void pages_plan(places *pl, placed_page *pages, size_t *carried, bool *ordered)
{
    const litryn_text_display_view *display = pl->display;
    *carried = SIZE_MAX;
    *ordered = true;
    size_t next = 0; /* The composition line the next run must start at. */
    for (size_t n = 0; n < display->page_count; ++n)
    {
        const litryn_text_display_page_lines *e = &display->page_lines[n];
        const bool lines = e->chunk && e->chunk->count;
        pages[n] = (placed_page){.id = lines ? e->chunk->id : 0,
                                 .base = lines ? e->paragraph : 0,
                                 .forms = pl->forms | (pl->margins ? 1u << PLACED_FORMS : 0u)};
    }
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        for (size_t n = 0; n < display->page_count; ++n)
        {
            placed_flow *at = &pages[n].flows[f];
            size_t least = 0;
            size_t most = 0;
            if (!display->page_lines[n].chunk || !display->page_lines[n].chunk->count ||
                !flow_paragraphs(display, n, f, &least, &most))
            {
                continue;
            }
            litryn_page_flow_view whole;
            size_t run_count = 0;
            const litryn_page_flow_view *runs = page_runs(display, n, &whole, &run_count);
            for (size_t r = 0; r < run_count; ++r)
            {
                if (runs[r].flow != f)
                {
                    continue;
                }
                if (display->page_lines[n].composition_line + runs[r].first != next)
                {
                    *ordered = false;
                    return;
                }
                next += runs[r].count;
            }
            if (*carried != SIZE_MAX && least < *carried)
            {
                *ordered = false;
                return;
            }
            *at = (placed_flow){.start = *carried + 1,
                                .last = most,
                                .lead = least - *carried, /* Modular: zero when it goes on. */
                                .lines = true};
            *carried = most;
        }
    }
}

litryn_result litryn_native_page_places(
    litryn_allocator a, litryn_native_presentation *p, const litryn_text_itemization_view *items,
    const litryn_text_display_view *display, const litryn_authored_result *authored,
    const litryn_live_native_policy *policy, const litryn_native_presentation *was,
    const litryn_vector *remade, bool verify, litryn_stage_count *counted, bool *by_page)
{
    *by_page = false;
    places pl = {.p = p,
                 .items = items,
                 .display = display,
                 .authored = authored,
                 .policy = policy,
                 .margins = litryn_publishing_semantics(policy->publishing),
                 .counted = counted};
    pl.ranked =
        policy->semantics ? policy->semantics : litryn_publishing_semantics(policy->publishing);
    const litryn_semantic_entry *entries = pl.ranked ? pl.ranked->entries.data : NULL;
    while (pl.ranked && pl.first < pl.ranked->entries.length &&
           entries[pl.first].story != policy->story)
    {
        ++pl.first;
    }
    /* A story's entries are one stretch: a form with none there is placed nowhere. */
    for (size_t k = pl.first;
         pl.ranked && k < pl.ranked->entries.length && entries[k].story == policy->story; ++k)
    {
        for (unsigned f = 0; f < PLACED_FORMS; ++f)
        {
            pl.forms |= entries[k].kind == placed_kinds[f] ? 1u << f : 0u;
        }
    }
    TRY(litryn_vector_reserve_exact(&p->placed_pages, display->page_count + 1));
    placed_page *pages = p->placed_pages.data;
    size_t carried = SIZE_MAX;
    bool ordered = true;
    pages_plan(&pl, pages, &carried, &ordered);
    if (!ordered)
    {
        return LITRYN_OK;
    }
    /* The last capture's pages by their lines' ids, when its paragraphs' chunks were taken. */
    const bool taking = was && remade && was->placed_pages.length;
    size_t mask = 0;
    size_t *table = NULL;
    if (taking)
    {
        size_t slots = 4;
        while (slots / 2 < was->placed_pages.length)
        {
            slots *= 2;
        }
        mask = slots - 1;
        TRY(litryn_allocate(a, slots * sizeof(*table), _Alignof(size_t), (void **)&table));
        memset(table, 0, slots * sizeof(*table));
        const placed_page *held = was->placed_pages.data;
        for (size_t n = 0; n < was->placed_pages.length; ++n)
        {
            if (!held[n].id)
            {
                continue;
            }
            size_t slot = litryn_hash_slot(held[n].id, mask);
            while (table[slot])
            {
                slot = (slot + 1) & mask;
            }
            table[slot] = n + 1;
        }
    }
    /* Per flow, the paragraph read last before the page's lines of it. */
    size_t before[LITRYN_PAGE_FLOWS];
    for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        before[f] = SIZE_MAX;
    }
    for (unsigned f = 1; f < LITRYN_PAGE_FLOWS; ++f)
    {
        for (size_t n = 0; n < display->page_count; ++n)
        {
            before[f] = pages[n].flows[f - 1].lines ? pages[n].flows[f - 1].last : before[f];
        }
        before[f] = before[f] == SIZE_MAX ? before[f - 1] : before[f];
    }
    litryn_result s = LITRYN_OK;
    bool run = false; /* The page before was taken. */
    for (size_t n = 0; s == LITRYN_OK && ordered && n < display->page_count; ++n)
    {
        placed_page *page = &pages[n];
        page->first = p->placed_items.length;
        const placed_page *then = taking && page->id ? was_page(was, table, mask, page->id) : NULL;
        if (then && page_kept(then, page, remade))
        {
            const placed_item *held = was->placed_items.data;
            s = litryn_vector_append(&p->placed_items, held + then->first, then->count);
            page->count = then->count;
            counted->copied += then->count;
            counted->walked += !run;
            run = true;
        }
        else if (page->id || (display->page_lines[n].chunk && display->page_lines[n].chunk->count))
        {
            run = false;
            ++counted->made;
            s = page_read(&pl, n, before, page, &ordered);
        }
        for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
        {
            before[f] = page->flows[f].lines ? page->flows[f].last : before[f];
        }
    }
    if (policy->work)
    {
        for (unsigned f = 0; f < LITRYN_PAGE_FLOWS; ++f)
        {
            policy->work->label_seeks =
                litryn_stage_sum(policy->work->label_seeks, pl.labels_at[f].seeks);
        }
    }
    if (table)
    {
        litryn_deallocate(a, table, (mask + 1) * sizeof(*table), _Alignof(size_t));
    }
    if (s == LITRYN_OK && !ordered)
    {
        p->placed_items.length = 0;
        return LITRYN_OK;
    }
    p->placed_pages.length = display->page_count;
    /* The paragraphs past the last page's: placed nowhere. */
    placed_page tail = {.first = p->placed_items.length};
    if (s == LITRYN_OK && pl.forms && carried + 1 < items->paragraph_count)
    {
        counted->walked += items->paragraph_count - (carried + 1);
        s = place_forms(&pl, carried + 1, items->paragraph_count - 1, SIZE_MAX,
                        LITRYN_PAGE_FLOWS - 1, &tail);
    }
    s = s == LITRYN_OK ? litryn_vector_append(&p->placed_pages, &tail, 1) : s;
    s = s == LITRYN_OK ? join_labels(&pl, a) : s;
    s = s == LITRYN_OK ? join_forms(&pl) : s;
    s = s == LITRYN_OK && verify ? places_verify(p, items, display, authored, policy, a) : s;
    *by_page = s == LITRYN_OK;
    return s;
}

/* The view supplies the editor's sorted list of paragraphs to check.
 * Test each target once, even when many paragraphs were replaced. */
litryn_result litryn_native_hold_paragraphs(const litryn_native_presentation *was,
                                            const litryn_evaluated_taken *taken, size_t paragraphs,
                                            const litryn_evaluated_run *runs, size_t run_count,
                                            size_t *count)
{
    *count = 0;
    if (!was || !was->frame || !run_count || !taken->made_count)
    {
        return LITRYN_OK;
    }
    for (size_t r = 0; r < run_count; ++r)
    {
        if (runs[r].first != runs[r].was_first || runs[r].count != runs[r].was_count)
        {
            return LITRYN_OK;
        }
    }
    /* The driver may also have made the unit past the last paragraph. */
    const size_t n = taken->made_count - (taken->made[taken->made_count - 1] == paragraphs);
    if (!n || taken->made[n - 1] >= paragraphs)
    {
        return LITRYN_OK;
    }
    litryn_text_display_view display;
    TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &display));
    const litryn_native_label *at = was->labels.data;
    for (size_t i = 0; i < was->labels.length; ++i)
    {
        if (at[i].line >= display.line_count)
        {
            return LITRYN_OK;
        }
        const size_t p = litryn_text_display_line_paragraph(&display, at[i].line);
        size_t lo = 0;
        size_t hi = n;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (taken->made[mid] < p)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo < n && taken->made[lo] == p)
        {
            return LITRYN_OK;
        }
    }
    *count = n;
    return LITRYN_OK;
}
