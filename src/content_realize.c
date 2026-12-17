#include "content_realize.h"
#include "content_assembly.h"
#include "text_flow.h"
#include "typography_build.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct command_copy
{
    litryn_content_command *value;
    size_t bytes;
} command_copy;

struct litryn_content_realization
{
    litryn_allocator allocator;
    size_t live, peak, allocations, cap;
    bool storage_limit, allocation_failed;
    litryn_typography_result *typography;
    litryn_text_itemization *items;
    litryn_vector occurrences;
    litryn_vector commands;
    bool plain; /* litryn_content_realization_plain */
    /* litryn_content_realization_takeable, and the paragraphs before its collected notes. */
    bool takeable;
    size_t text_paragraphs;
    /* litryn_content_realization_spliced: the paragraph made anew, SIZE_MAX for none, and what
     * the edit did to every numbering. */
    size_t spliced;
    litryn_edit_map spliced_map;
};

typedef struct frame
{
    bool authored, entered, paragraph_seen, invocation;
    bool collected; /* A note where it is collected; a generated one's mark is `mark`. */
    size_t mark;
    const litryn_content_value *value;
    litryn_u64 identity;
    size_t value_index, call;
    litryn_content_handle native;
    litryn_authored_handle node;
    size_t parent, edge, context, occurrence, next, depth;
    litryn_typography_shape shape;
    litryn_content_node content;
    bool has_reference;
    size_t reference_call;
    litryn_content_reference reference;
} frame;

/* A block's body being realized (LANGUAGE "Empty blocks"). */
typedef struct open_body
{
    litryn_flow_owner owner;
    litryn_authored_handle node; /* Null for one Lua made. */
    size_t context, depth;
    litryn_text_flow_mark mark;
    bool story;
} open_body;

typedef struct builder
{
    const litryn_content_realize_request *request;
    litryn_content_realization *result;
    litryn_content_realize_report report;
    litryn_typography_request type_request;
    litryn_typography_builder typography;
    litryn_text_flow_builder flow;
    litryn_vector stack, bindings;
    litryn_authored_handle configuration, root;
    bool context_only;
    /* The occurrence of the generated row being realized (doc.row, LANGUAGE §8), or SIZE_MAX:
     * each of its children is one of its cells. */
    size_t generated_row;
    litryn_vector bodies; /* The open bodies that hold a line when they show nothing. */

    /* A figure whose caption is written first: its object, placed when its picture is reached. */
    struct
    {
        bool pending;
        litryn_flow_owner owner;
        litryn_authored_handle node;
        size_t context;
        litryn_authored_origin origin;
        litryn_typography_shape shape;
        size_t first; /* Its first paragraph: the caption's, unless that is empty. */
    } late;
} builder;

#define TRY(expr) \
    do \
    { \
        litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK || b->report.outcome != LITRYN_CONTENT_REALIZED || \
            b->typography.resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED || \
            b->flow.report.outcome != LITRYN_TEXT_ITEMIZED) \
            return s_; \
    } while (0)

/* A shape's generated text, in its builder's arena (litryn_typography_shape). */
static const unsigned char *shape_generated(const builder *b, const litryn_typography_shape *shape)
{
    return shape->generated_length
               ? (const unsigned char *)b->typography.generated.data + shape->generated_at
               : (const unsigned char *)"";
}

/* A `\\style` call: at the root, the declaration of the document's style. */
static litryn_result root_style(const builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    const litryn_authored_result *authored = b->type_request.authored;
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &count));
    if (count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin o;
    TRY(litryn_authored_result_name_segment(authored, name, 0, &o));
    char spelled[5];
    if (o.length != sizeof(spelled))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(authored, &o, b->type_request.source_id,
                                           b->type_request.source, spelled));
    *out = !memcmp(spelled, "style", sizeof(spelled));
    return LITRYN_OK;
}

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_content_realization *r = user;
    if (size > r->cap - r->live)
    {
        r->storage_limit = true;
        return NULL;
    }
    void *memory = NULL;
    if (litryn_allocate(r->allocator, size, alignment, &memory) != LITRYN_OK)
    {
        r->allocation_failed = true;
        return NULL;
    }
    ++r->allocations;
    r->live += size;
    if (r->live > r->peak)
    {
        r->peak = r->live;
    }
    return memory;
}

static void release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_content_realization *r = user;
    if (memory != NULL)
    {
        r->live -= size;
        litryn_deallocate(r->allocator, memory, size, alignment);
    }
}

static litryn_result refuse(builder *b, litryn_content_realize_outcome outcome)
{
    b->report.outcome = outcome;
    return LITRYN_OK;
}

static litryn_result charge(builder *b, litryn_flow_limit kind, size_t count)
{
    return litryn_flow_charge(&b->report.work.flow, kind, count);
}

static const litryn_content_binding *binding_for(builder *b, size_t ordinal)
{
    const litryn_content_binding *items = b->bindings.data;
    size_t lo = 0;
    size_t hi = b->bindings.length;
    while (lo < hi)
    {
        size_t m = lo + (hi - lo) / 2;
        if (items[m].reference.input_ordinal < ordinal)
        {
            lo = m + 1;
        }
        else
        {
            hi = m;
        }
    }
    return lo < b->bindings.length && items[lo].reference.input_ordinal == ordinal ? &items[lo]
                                                                                   : NULL;
}

static bool same_reference(litryn_content_reference a, litryn_content_reference z)
{
    return a.input_ordinal == z.input_ordinal && a.identity == z.identity &&
           a.version == z.version && a.source_id.value == z.source_id.value &&
           a.revision == z.revision && a.source_length == z.source_length &&
           litryn_authored_handle_equal(a.content, z.content);
}

static litryn_result bindings(builder *b)
{
    const litryn_content_realize_request *r = b->request;
    if (r->document != NULL)
    {
        b->type_request.source = r->document->source;
        b->type_request.authored = r->document->authored;
        b->type_request.source_id = r->document->source_id;
        b->type_request.publishing = r->document->publishing;
        b->type_request.semantics = r->document->semantics;
        b->type_request.placements = r->document->placements;
        b->type_request.pages = r->document->pages;
        b->type_request.story = r->document->story;
        b->type_request.distinct_records = r->document->distinct_contexts;
        b->type_request.stand_in = r->document->stand_in;
        b->type_request.stand_in_count = r->document->stand_in_count;
        if (r->document->source == NULL || r->document->authored == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_authored_result_validate_source(r->document->authored, 0, r->document->source_id,
                                                   r->document->source));
    }
    for (size_t i = 0; i < r->binding_count; ++i)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_content_binding binding = r->bindings[i];
        TRY(litryn_content_check_binding(&binding));
        if (b->type_request.authored == NULL)
        {
            b->type_request.authored = binding.authored;
            b->type_request.source = binding.source;
            b->type_request.source_id = binding.reference.source_id;
        }
        if (binding.authored != b->type_request.authored ||
            binding.source != b->type_request.source ||
            binding.reference.source_id.value != b->type_request.source_id.value)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(&b->bindings, &binding, 1));
        ++b->report.work.bindings;
    }
    if (b->bindings.length > 1)
    {
        litryn_content_sort_bindings(b->bindings.data, b->bindings.length);
    }
    const litryn_content_binding *items = b->bindings.data;
    for (size_t i = 1; i < b->bindings.length; ++i)
    {
        if (items[i - 1].reference.input_ordinal == items[i].reference.input_ordinal)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

static litryn_result boundary(builder *b, litryn_authored_handle node, litryn_flow_owner owner)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->type_request.authored, node, &info));
    litryn_text_boundary event = {.owner = owner};
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(b->type_request.authored, node, i, &origin));
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            event.origin = origin;
            break;
        }
    }
    return litryn_text_flow_boundary(&b->flow, event);
}

/* Generated parts of native vocabulary carry generated ownership: no source
 * offset, no text handle and therefore no editing target. */
static litryn_flow_owner generated_owner(litryn_content_occurrence occurrence)
{
    return (litryn_flow_owner){.domain = LITRYN_FLOW_GENERATED,
                               .occurrence = occurrence.owner.occurrence};
}

static litryn_result whole_origin(builder *b, litryn_authored_handle node,
                                  litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->type_request.authored, node, &info));
    *out = (litryn_authored_origin){0};
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(b->type_request.authored, node, i, &origin));
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
        }
    }
    return LITRYN_OK;
}

/* The core form of the authored construct an occurrence realizes, or NONE. */
static litryn_result occurrence_core(builder *b, size_t occurrence, litryn_authored_core_form *out)
{
    *out = LITRYN_AUTHORED_CORE_NONE;
    if (occurrence >= b->result->occurrences.length)
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle node =
        ((const litryn_content_occurrence *)b->result->occurrences.data)[occurrence].authored;
    if (!litryn_authored_handle_is_valid(node))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->type_request.authored, node, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(b->type_request.authored, node, &construct));
        *out = construct.core_form;
    }
    return LITRYN_OK;
}

/* One generated, read-only line of a no-break space. */
static litryn_result blank_line(builder *b, size_t occurrence, size_t context)
{
    static const unsigned char space[] = {0xc2, 0xa0};
    const litryn_typography_fragment fragment = {
        .owner = {.domain = LITRYN_FLOW_GENERATED, .occurrence = occurrence},
        .text = litryn_authored_handle_null(),
        .context = context};
    return litryn_text_flow_generated_paragraph(&b->flow, &fragment, space, sizeof(space),
                                                sizeof(space));
}

/* Whether an occurrence is the body of a block that holds one line when it shows nothing
 * (LANGUAGE "Empty blocks"): a story's Content, the body of a heading, caption, item, quote,
 * \\block, note or written \\cell, or a heading or item Lua made. */
static litryn_result holds_line(builder *b, const frame *f, bool *out)
{
    *out = false;
    if (!f->authored)
    {
        *out = f->content.kind == LITRYN_CONTENT_HEADING || f->content.kind == LITRYN_CONTENT_ITEM;
        return LITRYN_OK;
    }
    if (f->invocation || f->shape.info.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_OK;
    }
    if (f->parent == SIZE_MAX)
    {
        *out =
            b->request->document && b->request->document->publishing && !f->shape.info.issue_count;
        return LITRYN_OK;
    }
    litryn_authored_core_form core;
    TRY(occurrence_core(b, f->parent, &core));
    *out = core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_CAPTION ||
           core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_BLOCK ||
           core == LITRYN_AUTHORED_CORE_NOTE || core == LITRYN_AUTHORED_CORE_CELL;
    return LITRYN_OK;
}

/* The bodies entered at `depth` or deeper end: one that showed nothing holds the caret's place. */
static litryn_result end_bodies(builder *b, size_t depth)
{
    while (b->bodies.length &&
           ((const open_body *)b->bodies.data)[b->bodies.length - 1].depth >= depth)
    {
        open_body ended = ((const open_body *)b->bodies.data)[--b->bodies.length];
        /* Free objects take no text space. Their own records cannot own a caret, so a
         * story containing only those records still needs its first writing line. */
        size_t after = 0;
        if (ended.story && !ended.mark.open)
        {
            const litryn_text_itemization *r = b->flow.result;
            const litryn_text_paragraph *ps = r->paragraphs.data;
            while (ended.mark.paragraphs < r->paragraphs.length)
            {
                const litryn_text_paragraph *p = &ps[ended.mark.paragraphs];
                if (!p->object || !(p->object_place & LITRYN_TYPOGRAPHY_OBJECT_FREE) ||
                    p->identity.domain != LITRYN_FLOW_AUTHORED || !p->marker_origin.length)
                {
                    break;
                }
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                after = p->marker_origin.start + p->marker_origin.length;
                ++ended.mark.paragraphs;
            }
        }
        if (!litryn_text_flow_body_empty(&b->flow, ended.mark))
        {
            continue;
        }
        b->flow.flow_context = ended.context;
        b->flow.flow_owner = litryn_authored_handle_null();
        b->flow.identity = (litryn_flow_owner){.domain = LITRYN_FLOW_MIXED};
        TRY(litryn_text_flow_context(&b->flow, ended.context));
        litryn_authored_origin whole = {0};
        if (litryn_authored_handle_is_valid(ended.node))
        {
            TRY(whole_origin(b, ended.node, &whole));
        }
        if (whole.length >= 2)
        {
            const litryn_authored_origin inside = {.source_entry = whole.source_entry,
                                                   .start = after ? after : whole.start + 1,
                                                   .role = LITRYN_AUTHORED_ORIGIN_WHOLE};
            TRY(litryn_text_flow_empty_body(&b->flow, ended.mark, ended.owner, ended.node,
                                            ended.context, inside));
        }
        else if (!ended.mark.open)
        {
            TRY(blank_line(b, ended.owner.occurrence, ended.context));
        }
    }
    return LITRYN_OK;
}

/* A bare cell of a table's row that holds no text (LANGUAGE §8) still takes its row's place:
 * one generated, read-only line of a no-break space, where its row's body (cell 0) or the `|`
 * before it begins. */
static litryn_result empty_cell(builder *b, const frame *f, litryn_content_occurrence occurrence)
{
    const litryn_typography_table_place place = litryn_typography_context_table(
        b->typography.result, litryn_typography_context_at(b->typography.result, f->context));
    const litryn_table_part *row = litryn_typography_table_part_at(b->typography.result, place.row);
    if (!row || place.cell || f->shape.info.kind == LITRYN_AUTHORED_PARAGRAPH ||
        place.ordinal >= row->cells ||
        !litryn_typography_row_cells(b->typography.result, row)[place.ordinal].empty)
    {
        return LITRYN_OK;
    }
    bool starts = f->shape.info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    if (!starts && f->shape.info.kind == LITRYN_AUTHORED_CONTENT && !place.ordinal)
    {
        litryn_authored_core_form core;
        TRY(occurrence_core(b, f->parent, &core));
        starts = core == LITRYN_AUTHORED_CORE_ROW;
    }
    if (!starts)
    {
        return LITRYN_OK;
    }
    return blank_line(b, occurrence.owner.occurrence, f->context);
}

/* The context a numbered element's generated label is set in: its label style's (LANGUAGE §8),
 * else its own. */
static size_t label_context(const frame *f)
{
    return f->shape.label_context ? f->shape.label_context - 1 : f->context;
}

static litryn_result generated_shape_text(builder *b, const frame *f,
                                          litryn_content_occurrence occurrence)
{
    if (!f->shape.generated_length)
    {
        return LITRYN_OK;
    }
    const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                 .text = litryn_authored_handle_null(),
                                                 .context = label_context(f)};
    const size_t before = b->report.work.flow.bytes;
    const litryn_result status = litryn_text_flow_generated_title(
        &b->flow, &fragment, shape_generated(b, &f->shape), f->shape.generated_length,
        f->shape.generated_title ? f->shape.generated_title_start : f->shape.generated_length);
    b->report.work.generated_bytes += b->report.work.flow.bytes - before;
    return status;
}

/* Whether a contents of shape `f` lists `e`, and something of it to list. */
static bool contents_lists(const litryn_typography_shape *f, const litryn_semantic_entry *e)
{
    const bool tables = f->contents_of == LITRYN_TYPOGRAPHY_CONTENTS_TABLES;
    const bool figures = f->contents_of == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
    const litryn_semantic_kind listed = tables    ? LITRYN_SEMANTIC_TABLE
                                        : figures ? LITRYN_SEMANTIC_FIGURE
                                                  : LITRYN_SEMANTIC_HEADING;
    /* A heading with no text has no entry, numbered or not. */
    return e->kind == listed && e->reading && e->listed && (e->number[0] || e->title[0]) &&
           (listed != LITRYN_SEMANTIC_HEADING || e->title[0]) &&
           (!figures ||
            (e->numbered && !strcmp(e->figure_kind, f->contents_kind ? f->contents_kind : ""))) &&
           (tables || figures || e->level <= f->contents_depth);
}

/* One generated paragraph per reading-order heading, or table, in logical order. Non-reading
 * stories take no contents entry; the bytes are copied index text, never markup. */
static litryn_result generated_contents(builder *b, const frame *f,
                                        litryn_content_occurrence occurrence)
{
    const litryn_semantic_index *index =
        b->type_request.semantics ? b->type_request.semantics
                                  : litryn_publishing_semantics(b->type_request.publishing);
    const litryn_semantic_entry *entries = index->entries.data;
    const litryn_typography_fragment whole = {.owner = generated_owner(occurrence),
                                              .text = litryn_authored_handle_null(),
                                              .context = f->context};
    /* Headings' entries indent from the first level listed. */
    const bool levels = f->shape.contents_of == LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    unsigned first = 0;
    TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, levels ? index->entries.length : 0));
    for (size_t i = 0; levels && i < index->entries.length; ++i)
    {
        if (contents_lists(&f->shape, &entries[i]) && (!first || entries[i].level < first))
        {
            first = entries[i].level;
        }
    }
    size_t contexts[7] = {0}; /* Each level's, made where first listed; zero, the root's, none. */
    for (size_t i = 0; i < index->entries.length; ++i)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_semantic_entry *e = &entries[i];
        if (!contents_lists(&f->shape, e))
        {
            continue;
        }
        litryn_typography_fragment fragment = whole;
        if (levels && e->level < sizeof(contexts) / sizeof(*contexts))
        {
            if (!contexts[e->level])
            {
                TRY(litryn_typography_contents_entry(
                    &b->typography, f->authored ? f->node : litryn_authored_handle_null(),
                    f->context, &f->shape, e->level, e->level - first, &contexts[e->level]));
                if (b->typography.resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
                {
                    return LITRYN_OK;
                }
            }
            fragment.context = contexts[e->level];
            TRY(litryn_text_flow_context(&b->flow, fragment.context));
        }
        const size_t title = strlen(e->number) + (e->number[0] ? 1 : 0);
        const size_t n = title + strlen(e->title);
        /* The line, its number then its title, after the builder's generated text, which it
         * leaves as it found it. */
        litryn_vector *text = &b->typography.generated;
        const size_t at = text->length;
        if (n > SIZE_MAX - at)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_vector_reserve(text, at + n));
        TRY(litryn_vector_append(text, e->number, title ? title - 1 : 0));
        TRY(litryn_vector_append(text, " ", title ? 1 : 0));
        TRY(litryn_vector_append(text, e->title, n - title));
        const unsigned char *line = (const unsigned char *)text->data + at;
        const size_t before = b->report.work.flow.bytes;
        litryn_result status;
        if (f->shape.contents_page_numbers)
        {
            /* The page its heading was set on, settled like a page reference (LANGUAGE §12),
             * after a tab its entry style's stops place. */
            char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
            snprintf(key, sizeof(key), LITRYN_SEMANTIC_PAGE_ENTRY, i);
            litryn_authored_origin origin = {0};
            if (f->authored)
            {
                TRY(litryn_authored_result_origin(b->type_request.authored, f->node, 0, &origin));
            }
            const char *page;
            TRY(litryn_semantic_page_read(b->type_request.pages, key, origin, &page));
            const char *shown = page[0] ? page : "?";
            status = litryn_text_flow_generated_tabbed(&b->flow, &fragment, line, n, title,
                                                       (const unsigned char *)shown, strlen(shown));
        }
        else
        {
            status = litryn_text_flow_generated_paragraph(&b->flow, &fragment, line, n, title);
        }
        text->length = at;
        b->report.work.generated_bytes += b->report.work.flow.bytes - before;
        TRY(status);
    }
    return LITRYN_OK;
}

/* Text paragraph `p`'s block made `block` (interned), the one it had released. */
static litryn_result set_paragraph(builder *b, litryn_text_paragraph *p,
                                   const litryn_publishing_paragraph *block)
{
    const litryn_publishing_paragraph *made = NULL;
    TRY(litryn_typography_paragraph_intern(b->typography.result, block, &made));
    litryn_typography_paragraph_release(b->typography.result, p->paragraph_defaults);
    p->paragraph_defaults = made;
    return LITRYN_OK;
}

/* The paragraph `back` from the last keeps with the one after it, if it is at `first` or later,
 * with its own space after when `spaced`. */
static litryn_result keep_with_next(builder *b, size_t back, size_t first, bool spaced)
{
    if (b->flow.result->paragraphs.length >= back + first)
    {
        litryn_text_paragraph *p =
            &((litryn_text_paragraph *)
                  b->flow.result->paragraphs.data)[b->flow.result->paragraphs.length - back];
        litryn_publishing_paragraph kept = *p->paragraph_defaults;
        kept.keep_with_next = 1;
        kept.specified |= 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT;
        if (!spaced)
        {
            kept.lengths[LITRYN_PUBLISHING_SPACE_AFTER] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            kept.specified |= 1u << LITRYN_PUBLISHING_SPACE_AFTER;
        }
        return set_paragraph(b, p, &kept);
    }
    return LITRYN_OK;
}

/* The object paragraph just made spans `span` columns (LANGUAGE §5). */
static void object_spans(builder *b, unsigned span)
{
    if (b->flow.result->paragraphs.length)
    {
        ((litryn_text_paragraph *)
             b->flow.result->paragraphs.data)[b->flow.result->paragraphs.length - 1]
            .object_span = span;
    }
}

/* An \\equation (LANGUAGE §12): its notation, the exact bytes of its literal body, set as one
 * display-style maths object in a paragraph of its own, with its number if it has one. */
static litryn_result realize_equation(builder *b, const frame *f,
                                      litryn_content_occurrence occurrence)
{
    litryn_authored_origin whole = {0};
    TRY(whole_origin(b, f->node, &whole));
    const litryn_authored_result *authored = b->type_request.authored;
    size_t start = 0;
    size_t end = 0;
    litryn_u32 entry = 0;
    bool any = false;
    litryn_authored_node_info body;
    TRY(litryn_authored_result_node(authored, f->shape.body, &body));
    if (body.child_count)
    {
        litryn_authored_handle text;
        TRY(litryn_authored_result_child(authored, f->shape.body, 0, &text));
        size_t count = 0;
        TRY(litryn_authored_result_text_fragment_count(authored, text, &count));
        for (size_t i = 0; i < count; ++i)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            litryn_authored_text_fragment fragment;
            TRY(litryn_authored_result_text_fragment(authored, text, i, &fragment));
            /* Its body is one file's bytes, an included file's too. */
            if (any && fragment.origin.source_entry != entry)
            {
                return refuse(b, LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT);
            }
            entry = fragment.origin.source_entry;
            start = any && start < fragment.origin.start ? start : fragment.origin.start;
            end = fragment.origin.start + fragment.origin.length > end
                      ? fragment.origin.start + fragment.origin.length
                      : end;
            any = true;
        }
    }
    const size_t length = any ? end - start : 0;
    unsigned char held[256];
    unsigned char *bytes = held;
    if (length > sizeof(held))
    {
        TRY(litryn_allocate(b->flow.result->allocator, length, 1, (void **)&bytes));
    }
    const litryn_authored_origin notation = {
        .source_entry = entry, .start = start, .length = length};
    litryn_result status =
        length ? litryn_authored_result_copy_origin(authored, &notation, b->type_request.source_id,
                                                    b->type_request.source, bytes)
               : LITRYN_OK;
    const litryn_typography_fragment generated = {.owner = generated_owner(occurrence),
                                                  .text = litryn_authored_handle_null(),
                                                  .context = label_context(f)};
    const litryn_typography_fragment maths = {
        .owner = occurrence.owner, .text = f->node, .context = f->context};
    if (status == LITRYN_OK)
    {
        status = litryn_text_flow_equation(&b->flow, &generated, &maths, whole, bytes, length,
                                           shape_generated(b, &f->shape), f->shape.generated_length,
                                           f->shape.equation_start);
    }
    if (bytes != held)
    {
        litryn_deallocate(b->flow.result->allocator, bytes, length, 1);
    }
    return status;
}

/* doc.math and doc.equation (LANGUAGE §12): the notation of their one text child, laid out as
 * the source forms' are, generated and read-only: an object item of its line, or an equation's
 * paragraph with its number. */
static litryn_result realize_generated_maths(builder *b, const frame *f,
                                             litryn_content_occurrence occurrence)
{
    litryn_content_handle child;
    TRY(litryn_content_child(f->value, f->native, 0, &child));
    const unsigned char *bytes;
    size_t length;
    TRY(litryn_content_bytes(f->value, child, &bytes, &length));
    const litryn_typography_fragment generated = {.owner = generated_owner(occurrence),
                                                  .text = litryn_authored_handle_null(),
                                                  .context = f->context};
    if (f->content.kind == LITRYN_CONTENT_EQUATION)
    {
        const litryn_typography_fragment number = {.owner = generated.owner,
                                                   .text = litryn_authored_handle_null(),
                                                   .context = label_context(f)};
        return litryn_text_flow_equation(&b->flow, &number, &generated, (litryn_authored_origin){0},
                                         bytes, length, shape_generated(b, &f->shape),
                                         f->shape.generated_length, false);
    }
    const litryn_text_object object = {.math = true};
    return litryn_text_flow_inline_object(&b->flow, &generated, (litryn_authored_origin){0},
                                          &object, bytes, length);
}

static litryn_result enter(builder *b, frame *f)
{
    TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(charge(b, LITRYN_FLOW_LIMIT_RECORDS, 1));
    if (f->depth > b->request->limits.depth)
    {
        b->report.work.flow.exceeded = LITRYN_FLOW_LIMIT_DEPTH;
        return LITRYN_ERROR_LIMIT;
    }
    if (f->depth > b->report.work.depth)
    {
        b->report.work.depth = f->depth;
    }
    f->occurrence = b->result->occurrences.length;
    litryn_content_occurrence occurrence = {
        .owner = {.domain = f->authored ? LITRYN_FLOW_AUTHORED : LITRYN_FLOW_GENERATED,
                  .occurrence = f->occurrence},
        .parent = f->parent,
        .edge = f->edge,
        .value_identity = f->identity,
        .call = f->call,
        .invocation = f->invocation,
        .authored = f->node,
        .has_reference = f->has_reference,
        .reference_call = f->has_reference ? f->reference_call : SIZE_MAX,
        .reference = f->reference,
        .note_mark = !f->authored && f->collected ? f->mark + 1 : 0};
    if (!f->authored)
    {
        ++b->report.work.native_visits;
        TRY(litryn_content_inspect(f->value, f->native, &f->content));
        occurrence.owner.construction = f->content.identity;
        occurrence.generator = f->content.generator;
        if (occurrence.generator.command != NULL)
        {
            command_copy *copies = b->result->commands.data;
            if (f->value_index >= b->result->commands.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            command_copy *copy = &copies[f->value_index];
            if (copy->value == NULL)
            {
                const litryn_result copied = litryn_content_command_copy(
                    b->result->commands.allocator, occurrence.generator.command,
                    b->result->cap - b->result->live, &copy->value, &copy->bytes);
                if (copied == LITRYN_ERROR_LIMIT)
                {
                    b->result->storage_limit = true;
                }
                TRY(copied);
            }
            occurrence.generator.command = copy->value;
        }
        occurrence.forward = f->content.kind == LITRYN_CONTENT_FORWARD;
        if (f->content.kind == LITRYN_CONTENT_AUTHORED || occurrence.forward)
        {
            occurrence.has_reference = true;
            occurrence.reference_call = f->call;
            occurrence.reference = f->content.reference;
        }
    }
    else
    {
        ++b->report.work.authored_visits;
    }
    b->report.subject = occurrence;
    b->report.has_occurrence = true;
    b->typography.owner = occurrence.owner;
    bool persistent_empty = false, cell_blank = false;
    litryn_authored_origin marker_origin = {0};
    if (f->authored && !f->invocation)
    {
        TRY(litryn_authored_result_node(b->type_request.authored, f->node, &f->shape.info));
        if (f->shape.info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info call;
            TRY(litryn_authored_result_construct(b->type_request.authored, f->node, &call));
            persistent_empty = call.core_form == LITRYN_AUTHORED_CORE_BLANKLINE;
            if (persistent_empty)
            {
                if (!call.complete || !call.has_name || f->shape.info.flags ||
                    f->shape.info.issue_count || f->shape.info.child_count ||
                    f->shape.info.entry_count)
                {
                    return refuse(b, LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT);
                }
                for (size_t i = 0; i < f->shape.info.origin_count; ++i)
                {
                    TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                    litryn_authored_origin origin;
                    TRY(litryn_authored_result_origin(b->type_request.authored, f->node, i,
                                                      &origin));
                    if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && !marker_origin.length)
                    {
                        marker_origin = origin;
                    }
                }
            }
        }
    }
    if (f->authored && !f->invocation && !persistent_empty)
    {
        b->typography.note_collected = f->collected;
        const litryn_result built = litryn_typography_build_authored(
            &b->typography, f->node, f->context, &f->shape, &f->context);
        b->typography.note_collected = false;
        TRY(built);
        if (f->shape.break_kind)
        {
            /* \\break(kind): the next paragraph of the text starts there (LANGUAGE "\\break"). */
            TRY(litryn_text_flow_break(&b->flow, f->shape.break_kind));
        }
    }
    else if (!f->authored && !occurrence.forward)
    {
        /* Its call: the command's invocation, whose origin a field it holds reads a page at. */
        b->typography.generated_origin =
            occurrence.generator.command && occurrence.generator.command->whole.length
                ? occurrence.generator.command->whole
                : occurrence.generator.whole;
        /* A generated row's cell (LANGUAGE §8): its edge is its ordinal, each but the first
         * begins a paragraph, as a source row's `|` does, and one holding no text is a generated
         * no-break space line, as an empty bare cell of source is. */
        if (f->parent != SIZE_MAX && f->parent == b->generated_row)
        {
            TRY(litryn_typography_build_cell(&b->typography, f->value, f->native, f->edge,
                                             &cell_blank));
            if (f->edge)
            {
                TRY(litryn_text_flow_boundary(&b->flow,
                                              (litryn_text_boundary){.owner = occurrence.owner}));
            }
        }
        b->typography.note_collected = f->collected;
        b->typography.note_mark = f->mark;
        const litryn_result built = litryn_typography_build_native(
            &b->typography, f->value, f->native, f->context, f->edge, &f->shape, &f->context);
        b->typography.note_collected = false;
        TRY(built);
        if (f->content.kind == LITRYN_CONTENT_ROW)
        {
            b->generated_row = f->occurrence;
        }
    }
    occurrence.context = f->context;
    TRY(litryn_vector_append(&b->result->occurrences, &occurrence, 1));
    b->flow.flow_context = f->context;
    b->flow.flow_owner = litryn_authored_handle_null();
    b->flow.identity = (litryn_flow_owner){.domain = LITRYN_FLOW_MIXED};
    TRY(litryn_text_flow_context(&b->flow, f->context));
    f->entered = true;
    if (cell_blank)
    {
        TRY(blank_line(b, occurrence.owner.occurrence, f->context));
    }
    if (persistent_empty)
    {
        /* First in an item or a labelled block it is that label's line, where the first letter
         * typed goes. */
        const open_body *body =
            b->bodies.length ? &((const open_body *)b->bodies.data)[b->bodies.length - 1] : NULL;
        const bool labelled = body && body->mark.open && body->mark.paragraphs &&
                              b->flow.paragraph != SIZE_MAX &&
                              litryn_text_flow_body_empty(&b->flow, body->mark);
        TRY(labelled ? litryn_text_flow_empty_body(&b->flow, body->mark, occurrence.owner, f->node,
                                                   f->context, marker_origin)
                     : litryn_text_flow_persistent_empty(&b->flow, occurrence.owner, f->node,
                                                         f->context, marker_origin));
    }
    else if (f->shape.heading_level)
    {
        TRY(litryn_text_flow_heading(&b->flow, f->shape.heading_level));
        TRY(generated_shape_text(b, f, occurrence));
    }
    else if (f->shape.marker_length)
    {
        const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                     .text = litryn_authored_handle_null(),
                                                     .context = label_context(f)};
        TRY(litryn_text_flow_marker(&b->flow, &fragment,
                                    (const unsigned char *)b->typography.generated.data +
                                        f->shape.marker_at,
                                    f->shape.marker_length));
    }
    else if (f->shape.inline_object)
    {
        /* An anchored visual in its line (LANGUAGE §5): one object item of the open
         * paragraph, mapped to the whole construct, which is its one source atom. */
        litryn_authored_origin whole_origin = {0};
        for (size_t i = 0; i < f->shape.info.origin_count; ++i)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(b->type_request.authored, f->node, i, &origin));
            if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            {
                whole_origin = origin;
            }
        }
        /* One Lua set in text is its call's, generated and read-only, as its maths is. */
        const litryn_typography_fragment fragment = {
            .owner = f->authored ? occurrence.owner : generated_owner(occurrence),
            .text = f->authored ? f->node : litryn_authored_handle_null(),
            .context = f->context};
        litryn_text_object object = {.width = f->shape.object_width,
                                     .height = f->shape.object_height,
                                     .artwork = f->shape.object_artwork,
                                     .sized = f->shape.object_sized,
                                     .fit = f->shape.object_fit,
                                     .align = f->shape.object_align,
                                     .clip = f->shape.object_clip,
                                     .nudged = f->shape.object_nudged,
                                     .nudge = {f->shape.object_nudge[0], f->shape.object_nudge[1]}};
        object.resource = f->shape.object_resource;
        memcpy(object.digest, f->shape.object_digest, sizeof(object.digest));
        TRY(litryn_text_flow_inline_object(&b->flow, &fragment, whole_origin, &object, NULL, 0));
    }
    else if (!f->authored &&
             (f->content.kind == LITRYN_CONTENT_MATH || f->content.kind == LITRYN_CONTENT_EQUATION))
    {
        TRY(realize_generated_maths(b, f, occurrence));
    }
    else if (f->shape.equation)
    {
        TRY(realize_equation(b, f, occurrence));
    }
    else if (f->shape.math)
    {
        /* Inline maths (LANGUAGE §12): one object item mapped to the whole `\\( ... \\)`, its
         * one source atom, holding a copy of its notation for shaping to lay out. */
        litryn_authored_origin whole_origin = {0};
        litryn_authored_origin payload = {0};
        for (size_t i = 0; i < f->shape.info.origin_count; ++i)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(b->type_request.authored, f->node, i, &origin));
            if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            {
                whole_origin = origin;
            }
            else if (origin.role == LITRYN_AUTHORED_ORIGIN_PAYLOAD)
            {
                payload = origin;
            }
        }
        unsigned char held[256];
        unsigned char *bytes = held;
        if (payload.length > sizeof(held))
        {
            TRY(litryn_allocate(b->flow.result->allocator, payload.length, 1, (void **)&bytes));
        }
        /* From its own file's bytes: an included file's maths is read where it is written. */
        litryn_result status =
            payload.length ? litryn_authored_result_copy_origin(b->type_request.authored, &payload,
                                                                b->type_request.source_id,
                                                                b->type_request.source, bytes)
                           : LITRYN_OK;
        const litryn_typography_fragment fragment = {
            .owner = occurrence.owner, .text = f->node, .context = f->context};
        const litryn_text_object object = {.math = true};
        if (status == LITRYN_OK)
        {
            status = litryn_text_flow_inline_object(&b->flow, &fragment, whole_origin, &object,
                                                    bytes, payload.length);
        }
        if (bytes != held)
        {
            litryn_deallocate(b->flow.result->allocator, bytes, payload.length, 1);
        }
        TRY(status);
    }
    else if (f->shape.figure && !f->shape.pictureless)
    {
        litryn_authored_origin whole_origin = {0};
        for (size_t i = 0; i < f->shape.info.origin_count; ++i)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(b->type_request.authored, f->node, i, &origin));
            if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            {
                whole_origin = origin;
            }
        }
        const unsigned place = f->shape.object_place;
        bool in_line = false;
        if (place & (LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE | LITRYN_TYPOGRAPHY_OBJECT_INSIDE |
                     LITRYN_TYPOGRAPHY_OBJECT_FREE))
        {
            TRY(litryn_text_flow_holds_text(&b->flow, &in_line));
        }
        if (in_line)
        {
            /* A margin note or a free object written after text of its paragraph (LANGUAGE §5)
             * stands in that line, its cell and box empty, so it moves no text; it paints in the
             * margin beside the line holding it, or a free object at that line's column's left
             * edge and top. One starting its paragraph is placed beside the line after it, as one
             * on lines of its own is (below). */
            const litryn_typography_fragment fragment = {
                .owner = f->authored ? occurrence.owner : generated_owner(occurrence),
                .text = f->authored ? f->node : litryn_authored_handle_null(),
                .context = f->context};
            litryn_text_object object = {
                .width = f->shape.object_width,
                .height = f->shape.object_height,
                .artwork = f->shape.object_artwork,
                .sized = f->shape.object_sized,
                .fit = f->shape.object_fit,
                .align = f->shape.object_align,
                .clip = f->shape.object_clip,
                .nudged = f->shape.object_nudged,
                .nudge = {f->shape.object_nudge[0], f->shape.object_nudge[1]},
                .margin = place & LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE  ? LITRYN_TEXT_EDGE_OUTSIDE
                          : place & LITRYN_TYPOGRAPHY_OBJECT_INSIDE ? LITRYN_TEXT_EDGE_INSIDE
                                                                    : LITRYN_TEXT_EDGE_FREE,
                .margin_origin = whole_origin,
                .wrap = f->shape.object_wrap};
            object.resource = f->shape.object_resource;
            memcpy(object.digest, f->shape.object_digest, sizeof(object.digest));
            return litryn_text_flow_inline_object(&b->flow, &fragment, whole_origin, &object, NULL,
                                                  0);
        }
        if (f->shape.figure_late)
        {
            /* Its caption comes first and is laid out above it. */
            b->late.pending = true;
            b->late.owner = occurrence.owner;
            b->late.node = f->node;
            b->late.context = f->context;
            b->late.origin = whole_origin;
            b->late.shape = f->shape;
            b->late.first = b->flow.result->paragraphs.length;
            return LITRYN_OK;
        }
        TRY(litryn_text_flow_object(
            &b->flow, occurrence.owner, f->node, f->context, whole_origin, f->shape.object_width,
            f->shape.object_height, f->shape.object_resource, f->shape.object_digest,
            f->shape.object_artwork, f->shape.object_sized, f->shape.object_fit,
            f->shape.object_align, f->shape.object_clip, f->shape.object_place,
            f->shape.object_nudged ? f->shape.object_nudge : NULL, &f->shape.object_wrap));
        object_spans(b, f->shape.object_span);
        if (f->shape.figure_keep)
        {
            TRY(keep_with_next(b, 1, 0, false));
        }
    }
    else if (f->shape.figure_visual && b->late.pending)
    {
        /* The object of a figure whose caption is written first, owned by the figure as when it
         * comes first; the caption above keeps with it. */
        b->late.pending = false;
        const litryn_typography_shape *late = &b->late.shape;
        TRY(litryn_text_flow_context(&b->flow, b->late.context));
        TRY(litryn_text_flow_object(
            &b->flow, b->late.owner, b->late.node, b->late.context, b->late.origin,
            late->object_width, late->object_height, late->object_resource, late->object_digest,
            late->object_artwork, late->object_sized, late->object_fit, late->object_align,
            late->object_clip, late->object_place, late->object_nudged ? late->object_nudge : NULL,
            &late->object_wrap));
        object_spans(b, late->object_span);
        TRY(keep_with_next(b, 2, b->late.first, true));
    }
    else if (f->shape.contents_of)
    {
        TRY(generated_contents(b, f, occurrence));
    }
    else if (f->shape.generated_length)
    {
        TRY(generated_shape_text(b, f, occurrence));
    }
    else if (!f->authored &&
             (f->content.kind == LITRYN_CONTENT_SPACE ||
              f->content.kind == LITRYN_CONTENT_NEWLINE || f->content.kind == LITRYN_CONTENT_TAB))
    {
        litryn_content_setting kind = {0};
        const bool named = litryn_content_setting_find(f->value, f->native, "kind", &kind);
        const litryn_typography_fragment fragment = {.owner = occurrence.owner,
                                                     .text = litryn_authored_handle_null(),
                                                     .context = f->context};
        const litryn_u32 scalar = f->content.kind == LITRYN_CONTENT_NEWLINE ? '\n'
                                  : f->content.kind == LITRYN_CONTENT_TAB   ? '\t'
                                                                            : ' ';
        TRY(litryn_text_flow_generated_space(&b->flow, &fragment, scalar, named ? kind.text : NULL,
                                             kind.text_length));
    }
    else if (!f->authored && f->content.kind == LITRYN_CONTENT_TEXT)
    {
        const unsigned char *bytes;
        size_t length;
        TRY(litryn_content_bytes(f->value, f->native, &bytes, &length));
        const litryn_typography_fragment fragment = {.owner = occurrence.owner,
                                                     .text = litryn_authored_handle_null(),
                                                     .context = f->context};
        const size_t before = b->report.work.flow.bytes;
        const litryn_result status = litryn_text_flow_generated(&b->flow, &fragment, bytes, length);
        b->report.work.generated_bytes += b->report.work.flow.bytes - before;
        TRY(status);
    }
    else if (f->authored && f->shape.info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
    {
        TRY(boundary(b, f->node, occurrence.owner));
    }
    else if (f->authored && f->shape.info.kind == LITRYN_AUTHORED_TEXT)
    {
        size_t count;
        TRY(litryn_authored_result_text_fragment_count(b->type_request.authored, f->node, &count));
        for (size_t i = 0; i < count; ++i)
        {
            litryn_typography_fragment fragment = {.owner = occurrence.owner,
                                                   .text = f->node,
                                                   .fragment_index = i,
                                                   .context = f->context};
            TRY(litryn_authored_result_text_fragment(b->type_request.authored, f->node, i,
                                                     &fragment.authored));
            TRY(litryn_text_flow_fragment(&b->flow, &fragment));
            ++b->report.work.fragments;
        }
    }
    if (f->authored)
    {
        TRY(empty_cell(b, f, occurrence));
    }
    bool holds = false;
    TRY(holds_line(b, f, &holds));
    if (holds)
    {
        const open_body entered = {.owner = occurrence.owner,
                                   .node = f->node,
                                   .context = f->context,
                                   .depth = f->depth,
                                   .mark = litryn_text_flow_mark_body(&b->flow),
                                   .story = f->parent == SIZE_MAX};
        TRY(litryn_vector_append(&b->bodies, &entered, 1));
    }
    return LITRYN_OK;
}

/* Whether a paragraph's context is `context` or within it. */
static bool within_context(const builder *b, size_t at, size_t context)
{
    const litryn_typography_result *t = b->typography.result;
    for (size_t depth = 0; at != LITRYN_TYPOGRAPHY_NONE && depth < 64; ++depth)
    {
        if (at == context)
        {
            return true;
        }
        const litryn_typography_context *c = litryn_typography_context_at(t, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
        {
            return false;
        }
        at = c->parent;
    }
    return false;
}

/* An object's paragraph and its caption's, the paragraphs beside it in its figure's context,
 * whichever comes first: they span its columns as one (a paragraph `span`), and an object at its
 * column's top or bottom, or in a margin, goes there with them (litryn_text_paragraph.edge). */
static litryn_result span_paragraph(builder *b, litryn_text_paragraph *p, unsigned span)
{
    litryn_publishing_paragraph spanned = *p->paragraph_defaults;
    spanned.span = span;
    spanned.specified |= 1u << LITRYN_PUBLISHING_SPAN;
    return set_paragraph(b, p, &spanned);
}

static void caption_nudge(litryn_text_paragraph *p, const litryn_text_paragraph *object)
{
    p->object_nudged = true;
    p->object_nudge[0] = object->object_nudge[0];
    p->object_nudge[1] = object->object_nudge[1];
}

static litryn_result mark_edges(builder *b)
{
    litryn_text_paragraph *ps = b->flow.result->paragraphs.data;
    const size_t count = b->flow.result->paragraphs.length;
    for (size_t i = 0; i < count; ++i)
    {
        if (ps[i].object && ps[i].object_span)
        {
            const unsigned span = ps[i].object_span;
            TRY(span_paragraph(b, &ps[i], span));
            for (size_t j = i;
                 j > 0 && !ps[j - 1].object && within_context(b, ps[j - 1].context, ps[i].context);
                 --j)
            {
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                TRY(span_paragraph(b, &ps[j - 1], span));
            }
            for (size_t j = i + 1;
                 j < count && !ps[j].object && within_context(b, ps[j].context, ps[i].context); ++j)
            {
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                TRY(span_paragraph(b, &ps[j], span));
            }
        }
        if (ps[i].object && ps[i].object_nudged &&
            !(ps[i].object_place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED))
        {
            /* A figure's `x` and `y` move its caption's lines with its picture (LANGUAGE §5):
             * each paragraph of its caption, written before or after its picture, takes them. */
            for (size_t j = i;
                 j > 0 && !ps[j - 1].object && within_context(b, ps[j - 1].context, ps[i].context);
                 --j)
            {
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                caption_nudge(&ps[j - 1], &ps[i]);
            }
            for (size_t j = i + 1;
                 j < count && !ps[j].object && within_context(b, ps[j].context, ps[i].context); ++j)
            {
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                caption_nudge(&ps[j], &ps[i]);
            }
        }
        const unsigned place = ps[i].object_place;
        /* One at its column's top or bottom with a wrap takes no room in its text: no block of
         * its lines moves there, its box stands there (LANGUAGE "Text wrap"). */
        const bool wrapped =
            ps[i].object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE &&
            (place & (LITRYN_TYPOGRAPHY_OBJECT_TOP | LITRYN_TYPOGRAPHY_OBJECT_BOTTOM));
        if (!ps[i].object || wrapped ||
            !(place & (LITRYN_TYPOGRAPHY_OBJECT_TOP | LITRYN_TYPOGRAPHY_OBJECT_BOTTOM |
                       LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE | LITRYN_TYPOGRAPHY_OBJECT_INSIDE |
                       LITRYN_TYPOGRAPHY_OBJECT_FREE)))
        {
            continue;
        }
        const unsigned char edge =
            place & LITRYN_TYPOGRAPHY_OBJECT_TOP       ? LITRYN_TEXT_EDGE_TOP
            : place & LITRYN_TYPOGRAPHY_OBJECT_BOTTOM  ? LITRYN_TEXT_EDGE_BOTTOM
            : place & LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE ? LITRYN_TEXT_EDGE_OUTSIDE
            : place & LITRYN_TYPOGRAPHY_OBJECT_INSIDE  ? LITRYN_TEXT_EDGE_INSIDE
                                                       : LITRYN_TEXT_EDGE_FREE;
        const size_t context = ps[i].context;
        ps[i].edge = edge;
        for (size_t j = i;
             j > 0 && !ps[j - 1].object && within_context(b, ps[j - 1].context, context); --j)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            ps[j - 1].edge = edge;
        }
        for (size_t j = i + 1;
             j < count && !ps[j].object && within_context(b, ps[j].context, context); ++j)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            ps[j].edge = edge;
        }
    }
    return LITRYN_OK;
}

static litryn_result walk(builder *b, size_t initial_context)
{
    const frame first = {.value = b->request->value,
                         .identity = b->request->identity,
                         .call = SIZE_MAX,
                         .native = b->request->root,
                         .node = litryn_authored_handle_null(),
                         .parent = SIZE_MAX,
                         .context = initial_context,
                         .depth = 1};
    TRY(litryn_vector_append(&b->stack, &first, 1));
    while (b->stack.length != 0)
    {
        frame *top = &((frame *)b->stack.data)[b->stack.length - 1];
        if (!top->entered)
        {
            TRY(enter(b, top));
        }
        frame next = {.value = top->value,
                      .identity = top->identity,
                      .call = top->call,
                      .value_index = top->value_index,
                      .parent = top->occurrence,
                      .edge = top->next,
                      .context = top->context,
                      .node = litryn_authored_handle_null(),
                      .has_reference = top->has_reference,
                      .reference_call = top->reference_call,
                      .reference = top->reference};
        if (!top->authored && top->content.kind == LITRYN_CONTENT_AUTHORED && top->next == 0)
        {
            const litryn_content_reference ref = top->content.reference;
            const litryn_content_binding *binding = binding_for(b, ref.input_ordinal);
            if (binding == NULL)
            {
                return refuse(b, LITRYN_CONTENT_REALIZE_UNAVAILABLE_REFERENCE);
            }
            if (!same_reference(ref, binding->reference))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            next.authored = true;
            next.node = ref.content;
            next.has_reference = true;
            next.reference_call = top->call;
            next.reference = ref;
            ++b->report.work.references;
        }
        else
        {
            /* Generated maths holds its notation, which is no text of the flow. */
            const size_t count = top->authored
                                     ? (top->shape.style ? 1 : top->shape.info.child_count)
                                 : top->content.kind == LITRYN_CONTENT_MATH ||
                                         top->content.kind == LITRYN_CONTENT_EQUATION ||
                                         top->content.kind == LITRYN_CONTENT_VISUAL
                                     ? 0
                                     : top->content.child_count;
            if (top->next >= count)
            {
                TRY(end_bodies(b, top->depth));
                if ((!top->authored && top->content.kind == LITRYN_CONTENT_HEADING) ||
                    (top->authored && top->shape.heading_level))
                {
                    TRY(litryn_text_flow_heading(&b->flow, 0));
                }
                --b->stack.length;
                continue;
            }
            if (top->authored)
            {
                next.authored = true;
                if (top->shape.style)
                {
                    next.node = top->shape.body;
                }
                else
                {
                    TRY(litryn_authored_result_child(b->type_request.authored, top->node, top->next,
                                                     &next.node));
                }
                litryn_authored_node_info info;
                TRY(litryn_authored_result_node(b->type_request.authored, next.node, &info));
                if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
                {
                    litryn_authored_construct_info call;
                    TRY(litryn_authored_result_construct(b->type_request.authored, next.node,
                                                         &call));
                    bool style = false;
                    if (call.core_form == LITRYN_AUTHORED_CORE_NONE &&
                        litryn_authored_handle_equal(top->node, b->root))
                    {
                        TRY(root_style(b, next.node, &style));
                    }
                    if (style)
                    {
                        /* The document's style declaration: read as its defaults, not laid out. */
                        ++top->next;
                        continue;
                    }
                    if (call.core_form == LITRYN_AUTHORED_CORE_DOCUMENT)
                    {
                        /* A refused declaration is not entered as renderable flow,
                         * but diagnostics still identify its actual supplier. */
                        b->typography.resolution.subject = next.node;
                        if (info.flags != 0)
                        {
                            return refuse(b, LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT);
                        }
                        if (b->request->document == NULL)
                        {
                            return refuse(b, LITRYN_CONTENT_REALIZE_DOCUMENT_REQUIRED);
                        }
                        if (!litryn_authored_handle_equal(next.node, b->configuration) ||
                            !litryn_authored_handle_equal(top->node, b->root))
                        {
                            return refuse(b, LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT);
                        }
                        b->typography.resolution.subject = litryn_authored_handle_null();
                        ++top->next;
                        continue;
                    }
                }
                if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
                {
                    if (top->paragraph_seen)
                    {
                        TRY(boundary(b, next.node,
                                     (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED,
                                                         .occurrence = top->occurrence}));
                    }
                    top->paragraph_seen = true;
                }
            }
            else
            {
                TRY(litryn_content_child(top->value, top->native, top->next, &next.native));
            }
        }
        ++top->next;
        if (top->depth >= b->request->limits.depth)
        {
            b->report.work.flow.exceeded = LITRYN_FLOW_LIMIT_DEPTH;
            return LITRYN_ERROR_LIMIT;
        }
        next.depth = top->depth + 1;
        TRY(litryn_vector_append(&b->stack, &next, 1));
    }
    TRY(litryn_text_flow_finish(&b->flow));
    return mark_edges(b);
}

static litryn_result walk_assembly(builder *b, size_t initial)
{
    const litryn_content_assembly *assembly = b->request->assembly;
    const size_t count = litryn_content_assembly_event_count(assembly);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_assembly_event e;
        TRY(litryn_content_assembly_event(assembly, i, &e));
        /* A gap is in its parent's body, whose occurrence its event names. */
        TRY(end_bodies(b, e.kind == LITRYN_ASSEMBLY_ENTER || e.kind == LITRYN_ASSEMBLY_HEADING_END
                              ? e.depth
                              : e.depth + 1));
        const litryn_content_occurrence *occurrences = b->result->occurrences.data;
        if (e.parent != SIZE_MAX && e.parent >= b->result->occurrences.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t parent_context =
            e.parent == SIZE_MAX ? initial : occurrences[e.parent].context;
        if (e.kind == LITRYN_ASSEMBLY_HEADING_END)
        {
            TRY(litryn_text_flow_heading(&b->flow, 0));
            continue;
        }
        if (e.kind != LITRYN_ASSEMBLY_ENTER)
        {
            /* A gap is its parent's: a paragraph it opens, as after a block, is in that context,
             * never in the last one entered (a table's cell). */
            b->flow.flow_context = parent_context;
            TRY(litryn_text_flow_context(&b->flow, parent_context));
            const litryn_flow_owner owner = {.domain = LITRYN_FLOW_SOURCE_TRIVIA,
                                             .occurrence = e.parent};
            if (e.kind == LITRYN_ASSEMBLY_SEPARATOR)
            {
                TRY(litryn_text_flow_boundary(
                    &b->flow, (litryn_text_boundary){.owner = owner, .origin = e.origin}));
            }
            else
            {
                const litryn_typography_fragment fragment = {
                    .owner = owner,
                    .text = litryn_authored_handle_null(),
                    .context = parent_context,
                    .authored = {.kind = LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE,
                                 .value = ' ',
                                 .origin = e.origin}};
                TRY(litryn_text_flow_fragment(&b->flow, &fragment));
            }
            continue;
        }
        frame f = {.authored = e.authored,
                   .collected = e.collected,
                   .mark = e.mark,
                   .node = e.node,
                   .native = e.native,
                   .invocation = e.invocation,
                   .call = e.call,
                   .parent = e.parent,
                   .edge = e.edge,
                   .depth = e.depth,
                   .context = parent_context,
                   .has_reference = e.has_reference,
                   .reference_call = e.reference_call,
                   .reference = e.reference,
                   .identity = b->request->identity};
        if (!e.authored)
        {
            litryn_assembly_call call;
            TRY(litryn_content_assembly_call(assembly, e.value, &call));
            f.value = call.value;
            f.identity = call.identity;
            f.value_index = e.value + 1;
        }
        if (e.occurrence != b->result->occurrences.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(enter(b, &f));
    }
    TRY(end_bodies(b, 0));
    TRY(litryn_text_flow_finish(&b->flow));
    return mark_edges(b);
}

static litryn_result build(builder *b, litryn_allocator allocator)
{
    TRY(litryn_vector_init(&b->bindings, allocator, sizeof(litryn_content_binding),
                           _Alignof(litryn_content_binding)));
    TRY(litryn_vector_init(&b->stack, allocator, sizeof(frame), _Alignof(frame)));
    TRY(litryn_vector_init(&b->bodies, allocator, sizeof(open_body), _Alignof(open_body)));
    TRY(bindings(b));
    b->typography.resolution.subject = litryn_authored_handle_null();
    b->typography.resolution.property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    b->typography.request = &b->type_request;
    b->typography.budget = &b->report.work.flow;
    b->typography.root_content = litryn_authored_handle_null();
    b->typography.configuration = litryn_authored_handle_null();
    /* Its contexts may be held past this realization (a view): as for chunks below, never the
     * bounded allocator, and charged to it once built. */
    TRY(litryn_typography_build_init(&b->typography, allocator,
                                     litryn_allocator_is_valid(b->request->text.chunks)
                                         ? b->request->text.chunks
                                         : b->result->allocator));
    TRY(litryn_typography_build_baseline(&b->typography));
    size_t initial = 0;
    if (b->request->document != NULL)
    {
        TRY(litryn_typography_build_root(&b->typography));
        b->root = b->typography.root_content;
        b->configuration = b->typography.configuration;
        litryn_typography_shape shape;
        b->typography.owner =
            (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED, .occurrence = SIZE_MAX};
        TRY(litryn_typography_build_authored(&b->typography, b->root, 0, &shape, &initial));
        b->typography.root_content =
            litryn_authored_handle_null(); /* Applied once, never on forwarding. */
    }
    if (b->context_only)
    {
        return LITRYN_OK;
    }
    b->flow.source = b->type_request.source;
    b->flow.budget = &b->report.work.flow;
    b->flow.inline_only = b->request->inline_only;
    TRY(litryn_text_flow_init(&b->flow, allocator, b->typography.result));
    b->flow.previous = b->request->text.previous;
    b->flow.locate = b->request->text.locate;
    b->flow.locate_user = b->request->text.locate_user;
    /* Never the bounded allocator, whose state is this realization: a view may hold a chunk
     * past it. The chunks are charged to it below, as it holds them. */
    b->flow.result->chunk_allocator = litryn_allocator_is_valid(b->request->text.chunks)
                                          ? b->request->text.chunks
                                          : b->result->allocator;
    return b->request->assembly != NULL ? walk_assembly(b, initial) : walk(b, initial);
}

/* Whether a paragraph's context stands in a footnote: its own or one it is inside. */
static bool in_note(const litryn_typography_result *t, size_t context)
{
    size_t count = 0;
    const litryn_typography_context *contexts = litryn_typography_store_contexts(t->store, &count);
    for (size_t up = 0; context < count && up < count; ++up)
    {
        if (contexts[context].semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return true;
        }
        context = contexts[context].parent;
    }
    return false;
}

/* litryn_content_realization_plain and _takeable, decided once a realization is complete: a
 * takeable one is plain but for its boxes and the footnotes collected after its text, each note a
 * marker paragraph and the paragraphs of its body; `text_paragraphs` counts those before them. */
static bool takeable(const litryn_content_realization *r, bool *plain, size_t *text_paragraphs)
{
    const litryn_typography_result *t = r->typography;
    const litryn_text_itemization *items = r->items;
    *plain = false;
    *text_paragraphs = 0;
    if (t->tables.length || t->table_parts.length || t->gradients.length || items->objects.length ||
        items->math_bytes.length)
    {
        return false;
    }
    const command_copy *copies = r->commands.data;
    for (size_t i = 0; i < r->commands.length; ++i)
    {
        if (copies[i].value)
        {
            return false;
        }
    }
    const litryn_content_occurrence *o = r->occurrences.data;
    for (size_t i = 0; i < r->occurrences.length; ++i)
    {
        if (o[i].owner.domain != LITRYN_FLOW_AUTHORED || o[i].call != SIZE_MAX || o[i].invocation ||
            o[i].forward || o[i].has_reference || o[i].note_mark || o[i].generator.command)
        {
            return false;
        }
    }
    const litryn_text_paragraph *p = items->paragraphs.data;
    const litryn_text_chunk_place *c = items->chunks.data;
    const size_t n = items->paragraphs.length;
    if (items->chunks.length != n + 1)
    {
        return false;
    }
    size_t text = n;
    for (size_t i = 0; i < items->chunks.length; ++i)
    {
        if (!c[i].chunk->reaches)
        {
            return false;
        }
        if (i == n)
        {
            break;
        }
        const bool note = in_note(t, p[i].context);
        text = note && text == n ? i : text;
        if (p[i].kind != LITRYN_TEXT_PARAGRAPH_TEXT || p[i].heading_level ||
            (p[i].list_marker && !note) || p[i].object || p[i].continues || p[i].transient ||
            note != (i >= text))
        {
            return false;
        }
    }
    *plain = text == n && !litryn_typography_box_count(t);
    *text_paragraphs = text;
    return true;
}

static litryn_result realize(litryn_allocator allocator,
                             const litryn_content_realize_request *request,
                             litryn_content_realize_report *out, bool context_only)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out == NULL ||
        (!context_only && ((request->value == NULL) == (request->assembly == NULL))) ||
        (request->binding_count != 0 && request->bindings == NULL) ||
        request->binding_count > SIZE_MAX / sizeof(litryn_content_binding) ||
        (request->baseline.font_family_length != 0 && request->baseline.font_family == NULL) ||
        (request->baseline.language_length != 0 && request->baseline.language == NULL) ||
        request->limits.visits == 0 || request->limits.inspected_bytes == 0 ||
        request->limits.persistent_empty == 0 || request->limits.records == 0 ||
        request->limits.logical_bytes == 0 || request->limits.depth == 0 ||
        request->limits.storage_bytes == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = LITRYN_OK;
    size_t command_slots = 1;
    if (request->assembly != NULL)
    {
        litryn_assembly_report state;
        litryn_assembly_request association;
        status = litryn_content_assembly_report(request->assembly, &state);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (state.outcome != LITRYN_ASSEMBLY_COMPLETE || state.work.calls == SIZE_MAX ||
            request->document == NULL || request->binding_count != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        status = litryn_content_assembly_request(request->assembly, &association);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (association.document.source != request->document->source ||
            association.document.authored != request->document->authored ||
            association.document.source_id.value != request->document->source_id.value ||
            association.document.publishing != request->document->publishing ||
            (association.document.publishing &&
             association.document.story != request->document->story))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        command_slots += state.work.calls;
    }
    else if (!context_only)
    {
        litryn_content_node checked;
        status = litryn_content_inspect(request->value, request->root, &checked);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    litryn_content_realize_report report = {.outcome = LITRYN_CONTENT_REALIZE_LIMIT,
                                            .limit = LITRYN_FLOW_LIMIT_STORAGE};
    if (request->limits.storage_bytes < sizeof(litryn_content_realization))
    {
        *out = report;
        return LITRYN_OK;
    }
    litryn_content_realization *result = NULL;
    status = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_content_realization),
                             (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_content_realization){.allocator = allocator,
                                           .live = sizeof(*result),
                                           .peak = sizeof(*result),
                                           .allocations = 1,
                                           .cap = request->limits.storage_bytes,
                                           .spliced = SIZE_MAX};
    const litryn_allocator bounded = {.user = result, .allocate = allocate, .deallocate = release};
    builder b = {
        .request = request,
        .context_only = context_only,
        .result = result,
        .type_request = {.baseline = request->baseline},
        .configuration = litryn_authored_handle_null(),
        .root = litryn_authored_handle_null(),
        .generated_row = SIZE_MAX,
        .report = {.work = {.flow = {.max_visits = request->limits.visits,
                                     .max_bytes = request->limits.inspected_bytes,
                                     .max_records = request->limits.records,
                                     .max_persistent_empty = request->limits.persistent_empty,
                                     .max_depth = request->limits.depth,
                                     .max_logical = request->limits.logical_bytes}}}};
    status = litryn_vector_init(&result->occurrences, bounded, sizeof(litryn_content_occurrence),
                                _Alignof(litryn_content_occurrence));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->commands, bounded, sizeof(command_copy),
                                    _Alignof(command_copy));
    }
    if (status == LITRYN_OK)
    {
        status = charge(&b, LITRYN_FLOW_LIMIT_RECORDS, command_slots);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&result->commands, command_slots);
    }
    if (status == LITRYN_OK)
    {
        memset(result->commands.data, 0, command_slots * sizeof(command_copy));
        result->commands.length = command_slots;
        status = build(&b, bounded);
    }
    result->typography = b.typography.result;
    result->items = b.flow.result;
    /* The chunks its itemization holds, and its typography's contexts, count as its storage,
     * wherever they were made. */
    const size_t chunked =
        (b.flow.result ? b.flow.result->chunk_bytes : 0) +
        litryn_typography_store_bytes(litryn_typography_store_of(result->typography));
    if (chunked > result->cap - result->live)
    {
        result->storage_limit = true;
    }
    else
    {
        result->live += chunked;
        result->peak = result->live > result->peak ? result->live : result->peak;
    }
    litryn_vector_destroy(&b.typography.candidates);
    litryn_vector_destroy(&b.typography.matching);
    litryn_vector_destroy(&b.typography.box_layers);
    litryn_vector_destroy(&b.typography.box_order);
    litryn_vector_destroy(&b.typography.separators);
    litryn_vector_destroy(&b.typography.spanned[0]);
    litryn_vector_destroy(&b.typography.spanned[1]);
    litryn_vector_destroy(&b.typography.figure_alt);
    litryn_vector_destroy(&b.typography.generated);
    litryn_held_text_destroy(&b.typography.names);
    litryn_vector_destroy(&b.typography.field_calls);
    litryn_vector_destroy(&b.stack);
    litryn_vector_destroy(&b.bodies);
    litryn_vector_destroy(&b.bindings);
    litryn_vector_destroy(&b.flow.log);
    litryn_vector_destroy(&b.flow.ends);
    b.report.work.allocations = result->allocations;
    b.report.work.peak_bytes = result->peak;
    b.report.work.source_bytes = b.flow.report.work.source_bytes;
    b.report.work.typography = b.typography.resolution.work;
    b.report.authored_subject = b.typography.resolution.subject;
    b.report.typography_outcome = b.typography.resolution.outcome;
    b.report.quantity_outcome = b.typography.resolution.quantity_outcome;
    b.report.property = b.typography.resolution.property;
    if (!result->allocation_failed &&
        (b.report.work.flow.exceeded != LITRYN_FLOW_LIMIT_NONE || result->storage_limit))
    {
        status = LITRYN_OK;
        b.report.outcome = LITRYN_CONTENT_REALIZE_LIMIT;
        b.report.limit =
            result->storage_limit ? LITRYN_FLOW_LIMIT_STORAGE : b.report.work.flow.exceeded;
    }
    else if (b.typography.resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b.report.outcome =
            b.typography.resolution.outcome == LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE
                ? LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT
                : LITRYN_CONTENT_REALIZE_INVALID_PRESENTATION;
    }
    else if (b.flow.report.outcome != LITRYN_TEXT_ITEMIZED)
    {
        b.report.outcome = b.flow.report.outcome == LITRYN_TEXT_ITEMIZE_INLINE_ONLY
                               ? LITRYN_CONTENT_REALIZE_INLINE_ONLY
                               : LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT;
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_CONTENT_REALIZED)
    {
        /* Materialized realization is detached: only copied source metadata and
         * result-local context/mapping records survive the request. */
        result->typography->authored = NULL;
        result->takeable =
            !context_only && takeable(result, &result->plain, &result->text_paragraphs);
        if (context_only)
        {
            litryn_content_realization_destroy(result);
        }
        else
        {
            b.report.result = result;
        }
    }
    else
    {
        b.report.subject.generator.command = NULL;
        litryn_content_realization_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_content_realization_destroy(litryn_content_realization *r)
{
    if (r == NULL)
    {
        return;
    }
    litryn_text_itemization_destroy(r->items);
    litryn_typography_destroy(r->typography);
    const command_copy *copies = r->commands.data;
    for (size_t i = 0; i < r->commands.length; ++i)
    {
        litryn_deallocate(r->commands.allocator, copies[i].value, copies[i].bytes,
                          _Alignof(max_align_t));
    }
    litryn_vector_destroy(&r->commands);
    litryn_vector_destroy(&r->occurrences);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_content_realization));
}

bool litryn_content_realization_plain(const litryn_content_realization *r)
{
    return r && r->plain;
}

bool litryn_content_realization_takeable(const litryn_content_realization *r,
                                         size_t *text_paragraphs)
{
    *text_paragraphs = r && r->takeable ? r->text_paragraphs : 0;
    return r && r->takeable;
}

bool litryn_content_realization_spliced(const litryn_content_realization *r, size_t *paragraph,
                                        litryn_edit_map *map)
{
    if (!r || r->spliced == SIZE_MAX)
    {
        return false;
    }
    *paragraph = r->spliced;
    *map = r->spliced_map;
    return true;
}

const litryn_text_itemization *litryn_content_realization_items(const litryn_content_realization *r)
{
    return r == NULL ? NULL : r->items;
}

size_t litryn_content_realization_occurrence_count(const litryn_content_realization *r)
{
    return r == NULL ? 0 : r->occurrences.length;
}

litryn_result litryn_content_realization_occurrence(const litryn_content_realization *r,
                                                    size_t index, litryn_content_occurrence *out)
{
    if (r == NULL || out == NULL || index >= r->occurrences.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_content_occurrence *)r->occurrences.data)[index];
    return LITRYN_OK;
}

litryn_result litryn_content_realize(litryn_allocator allocator,
                                     const litryn_content_realize_request *request,
                                     litryn_content_realize_report *out)
{
    return realize(allocator, request, out, false);
}

litryn_result litryn_content_context_validate(litryn_allocator allocator,
                                              const litryn_content_document_context *document,
                                              litryn_typography_baseline baseline,
                                              litryn_content_realize_limits limits,
                                              litryn_content_realize_report *out)
{
    const litryn_content_realize_request request = {
        .document = document, .baseline = baseline, .limits = limits};
    return realize(allocator, &request, out, true);
}

/* A realization taking the story's last one but for one item of its text (PUBLISHING "The
 * paragraph-local edit"). */
typedef struct splice
{
    const litryn_content_splice_request *request;
    const litryn_content_realized *last;
    const litryn_text_itemization_view *was;
    litryn_content_splice_outcome outcome;
    size_t paragraph, occurrence, texts; /* Its paragraph, node's occurrence and Texts. */
    litryn_vector fragments;             /* The paragraph's, as its flow logs them. */
    litryn_vector ends;  /* Per fragment, as bool: litryn_text_fragment_record.ends. */
    litryn_edit_map map; /* What the splice did to every numbering. */
} splice;

static const litryn_content_occurrence *last_occurrence(const splice *k, size_t i)
{
    return (const litryn_content_occurrence *)(const void *)(k->last->occurrences +
                                                             i * k->last->stride);
}

#define SPLICE_TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

static litryn_result refuse_splice(splice *k, litryn_content_splice_outcome outcome)
{
    k->outcome = outcome;
    return LITRYN_OK;
}

/* The occurrence of the text's item that paragraph `i` stands for: its context's node, or the
 * item above it (the paragraph's context is its first Text's), or for the first paragraph, whose
 * context is the story's where its text begins, the story's first item. SIZE_MAX when it is
 * none. */
static size_t paragraph_item(const splice *k, size_t i)
{
    size_t count = 0;
    const litryn_typography_context *contexts =
        litryn_typography_store_contexts(k->last->store, &count);
    const size_t context = k->was->paragraphs[i].context;
    if (context >= count || contexts[context].identity.domain != LITRYN_FLOW_AUTHORED)
    {
        return SIZE_MAX;
    }
    size_t o = contexts[context].identity.occurrence;
    if (o == 0 && i == 0)
    {
        return k->last->occurrence_count > 1 && last_occurrence(k, 1)->parent == 0 ? 1 : SIZE_MAX;
    }
    for (size_t up = 0; up < 2 && o < k->last->occurrence_count; ++up)
    {
        const size_t parent = last_occurrence(k, o)->parent;
        if (parent == 0)
        {
            return o;
        }
        o = parent;
    }
    return SIZE_MAX;
}

/* The item's paragraph in the last realization: the paragraphs before its collected notes stand
 * in their items' order, each the paragraph of a text item (takeable), so the item's is found by
 * its node's place among them. */
static litryn_result find_item(splice *k)
{
    const size_t item = k->request->item;
    const size_t text = k->last->text_paragraphs;
    size_t lo = 0;
    size_t hi = text;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t o = paragraph_item(k, mid);
        if (o == SIZE_MAX)
        {
            return refuse_splice(k, LITRYN_CONTENT_SPLICE_STORY);
        }
        if (last_occurrence(k, o)->edge < item)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t o = lo < text ? paragraph_item(k, lo) : SIZE_MAX;
    if (o == SIZE_MAX || last_occurrence(k, o)->edge != item ||
        (lo + 1 < text && paragraph_item(k, lo + 1) == o))
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    k->paragraph = lo;
    k->occurrence = o;
    return LITRYN_OK;
}

/* The item now: a paragraph of Texts, the same nodes as the last one's occurrences name. */
static litryn_result same_nodes(splice *k, litryn_authored_handle *node)
{
    const litryn_content_splice_request *q = k->request;
    const litryn_content_occurrence *first = last_occurrence(k, 0);
    if (first->parent != SIZE_MAX || !litryn_authored_handle_equal(first->authored, q->text))
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    litryn_authored_node_info info;
    SPLICE_TRY(litryn_authored_result_child(q->authored, q->text, q->item, node));
    SPLICE_TRY(litryn_authored_result_node(q->authored, *node, &info));
    const size_t o = k->occurrence;
    if (info.kind != LITRYN_AUTHORED_PARAGRAPH ||
        !litryn_authored_handle_equal(last_occurrence(k, o)->authored, *node) ||
        o + info.child_count >= k->last->occurrence_count)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    for (size_t j = 0; j < info.child_count; ++j)
    {
        litryn_authored_handle child;
        litryn_authored_node_info text;
        SPLICE_TRY(litryn_authored_result_child(q->authored, *node, j, &child));
        SPLICE_TRY(litryn_authored_result_node(q->authored, child, &text));
        const litryn_content_occurrence *c = last_occurrence(k, o + 1 + j);
        if (text.kind != LITRYN_AUTHORED_TEXT || text.child_count || c->parent != o ||
            c->edge != j || !litryn_authored_handle_equal(c->authored, child))
        {
            return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
        }
    }
    /* Nothing more was under it. */
    const size_t after = o + 1 + info.child_count;
    if (after < k->last->occurrence_count && last_occurrence(k, after)->parent >= o)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    k->texts = info.child_count;
    return LITRYN_OK;
}

/* The paragraph's Texts' fragments now, each Text's extent holding no byte but its own: the
 * edited bytes in one Text's, and the Texts beginning where they began and ending where they ended
 * but for the edit. Then the bytes around them are the bytes that were, their gaps' spaces too. */
static litryn_result paragraph_texts(splice *k, litryn_authored_handle node, size_t old_start,
                                     size_t old_end)
{
    const litryn_content_splice_request *q = k->request;
    bool within = false;
    size_t start = SIZE_MAX;
    size_t end = 0;
    for (size_t j = 0; j < k->texts; ++j)
    {
        const size_t o = k->occurrence + 1 + j;
        litryn_authored_handle text;
        size_t count = 0;
        size_t from = SIZE_MAX;
        size_t to = 0;
        SPLICE_TRY(litryn_authored_result_child(q->authored, node, j, &text));
        SPLICE_TRY(litryn_authored_result_text_fragment_count(q->authored, text, &count));
        for (size_t f = 0; f < count; ++f)
        {
            litryn_typography_fragment fragment = {
                .owner = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = o},
                .text = text,
                .fragment_index = f,
                .context = last_occurrence(k, o)->context};
            SPLICE_TRY(
                litryn_authored_result_text_fragment(q->authored, text, f, &fragment.authored));
            const litryn_authored_origin *at = &fragment.authored.origin;
            if (at->source_entry || at->start > SIZE_MAX - at->length)
            {
                return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
            }
            from = at->start < from ? at->start : from;
            to = at->start + at->length > to ? at->start + at->length : to;
            SPLICE_TRY(litryn_vector_append(&k->fragments, &fragment, 1));
        }
        within |= count && from <= q->edited_start && q->edited_end <= to;
        start = from < start ? from : start;
        end = to > end ? to : end;
    }
    if (!within || start != old_start ||
        (litryn_i64)end != (litryn_i64)old_end + q->source_difference)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    return LITRYN_OK;
}

/* A gap's space in the last chunk as its flow logged it, at its origin now: after the Texts moved
 * by the edit. */
static litryn_typography_fragment gap_space(const splice *k, const litryn_text_fragment_record *x,
                                            const litryn_text_supplier *supplier, bool after)
{
    size_t start = supplier->origin_base + x->origin_start;
    start += after ? (size_t)k->request->source_difference : 0; /* Modular: exact either way. */
    return (litryn_typography_fragment){
        .owner = supplier->owner,
        .text = litryn_authored_handle_null(),
        .fragment_index = x->fragment_index,
        .context = supplier->context,
        .authored = {.kind = x->kind,
                     .value = x->value,
                     .origin = {.start = start,
                                .length = x->origin_length,
                                .role = LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT}}};
}

/* The paragraph's fragments as its flow logs them: the last chunk's gap spaces before its Texts,
 * as they stood, with the empty paragraphs before it they ended (a story's first paragraph); its
 * Texts' fragments now; then its gap spaces after them, moved by the edit. The edited bytes are
 * none of the spaces'. */
static litryn_result paragraph_fragments(splice *k, litryn_authored_handle node)
{
    const litryn_content_splice_request *q = k->request;
    const litryn_text_chunk_place *place = &k->was->chunks[k->paragraph];
    const litryn_text_chunk *c = place->chunk;
    const litryn_text_supplier *suppliers = k->was->suppliers + place->supplier;
    if (!c->keepable || !c->fragments || litryn_authored_result_source_count(q->authored) != 1)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    /* [space*][authored+][space*], every authored fragment the paragraph's Texts', every one with
     * its supplier (a kept chunk's are). */
    size_t texts_at = SIZE_MAX;
    size_t texts_end = 0;
    size_t old_start = SIZE_MAX;
    size_t old_end = 0;
    const litryn_i64 edited_was = (litryn_i64)q->edited_end - q->source_difference;
    for (size_t i = 0; i < c->fragment_count; ++i)
    {
        const litryn_text_fragment_record *x = &c->fragments[i];
        if (x->supplier >= c->supplier_count || (x->ends && texts_at != SIZE_MAX))
        {
            return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
        }
        const litryn_text_supplier *t = &suppliers[x->supplier];
        const size_t start = t->origin_base + x->origin_start;
        if (x->domain == LITRYN_FLOW_SOURCE_TRIVIA)
        {
            const bool before = texts_at == SIZE_MAX;
            if (before ? start + x->origin_length > q->edited_start
                       : (litryn_i64)start < edited_was)
            {
                return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
            }
            continue;
        }
        if (x->domain != LITRYN_FLOW_AUTHORED || t->owner.domain != LITRYN_FLOW_AUTHORED ||
            t->owner.occurrence <= k->occurrence ||
            t->owner.occurrence > k->occurrence + k->texts ||
            (texts_at != SIZE_MAX && texts_end != i))
        {
            return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
        }
        texts_at = texts_at == SIZE_MAX ? i : texts_at;
        texts_end = i + 1;
        old_start = start < old_start ? start : old_start;
        old_end = start + x->origin_length > old_end ? start + x->origin_length : old_end;
    }
    if (texts_at == SIZE_MAX)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_ITEM);
    }
    for (size_t i = 0; i < texts_at; ++i)
    {
        const litryn_typography_fragment space =
            gap_space(k, &c->fragments[i], &suppliers[c->fragments[i].supplier], false);
        SPLICE_TRY(litryn_vector_append(&k->fragments, &space, 1));
    }
    SPLICE_TRY(paragraph_texts(k, node, old_start, old_end));
    for (size_t i = texts_end; k->outcome == LITRYN_CONTENT_SPLICE_NONE && i < c->fragment_count;
         ++i)
    {
        const litryn_typography_fragment space =
            gap_space(k, &c->fragments[i], &suppliers[c->fragments[i].supplier], true);
        SPLICE_TRY(litryn_vector_append(&k->fragments, &space, 1));
    }
    if (k->outcome != LITRYN_CONTENT_SPLICE_NONE)
    {
        return LITRYN_OK;
    }
    SPLICE_TRY(litryn_vector_reserve_exact(&k->ends, k->fragments.length));
    for (size_t i = 0; i < k->fragments.length; ++i)
    {
        const bool ends = i < texts_at && c->fragments[i].ends;
        SPLICE_TRY(litryn_vector_append(&k->ends, &ends, 1));
    }
    return LITRYN_OK;
}

/* The new itemization: the last one's records with the paragraph's made anew (`one`), every one
 * after it moved by its differences. */
static litryn_result splice_items(splice *k, litryn_allocator bounded,
                                  const litryn_typography_result *typography,
                                  const litryn_text_itemization *one, litryn_text_itemization *r)
{
    const litryn_content_splice_request *q = k->request;
    const litryn_text_itemization_view *v = k->was;
    const size_t p = k->paragraph;
    const litryn_text_chunk_place *old = &v->chunks[p];
    const litryn_text_chunk_place *made = one->chunks.data;
    const litryn_text_chunk *c = made[0].chunk;
    const litryn_text_paragraph *was = &v->paragraphs[p];
    /* The paragraph made, after the records of the empty paragraphs before it that its chunk holds
     * (a story's first): as many of them as before. */
    const litryn_text_paragraph *now = one->paragraphs.data;
    if (!c->keepable || !c->reaches || c->byte_count == 0 ||
        now->logical_start != was->logical_start - old->logical ||
        now->first_item != was->first_item - old->item ||
        now->first_mapping != was->first_mapping - old->mapping)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_TEXT);
    }
    const size_t old_end = was->logical_start + was->logical_length;
    const size_t logical = c->byte_count - old->chunk->byte_count;
    const size_t items = c->item_count - old->chunk->item_count;
    const size_t mappings = c->mapping_count - old->chunk->mapping_count;
    const size_t suppliers = one->suppliers.length - old->chunk->supplier_count;
    /* The edit, in every numbering: the paragraph's records and the source the item spans. */
    litryn_edit_map *map = &k->map;
    *map = (litryn_edit_map){0};
    litryn_edit_map_state(map, LITRYN_EDIT_SOURCE, q->edited_start,
                          q->edited_end - (size_t)q->source_difference,
                          q->edited_end - q->edited_start);
    litryn_edit_map_state(map, LITRYN_EDIT_LOGICAL, was->logical_start, old_end, c->byte_count);
    litryn_edit_map_state(map, LITRYN_EDIT_ITEMS, old->item, old->item + old->chunk->item_count,
                          c->item_count);
    litryn_edit_map_state(map, LITRYN_EDIT_MAPPINGS, old->mapping,
                          old->mapping + old->chunk->mapping_count, c->mapping_count);
    litryn_edit_map_state(map, LITRYN_EDIT_SUPPLIERS, old->supplier,
                          old->supplier + old->chunk->supplier_count, one->suppliers.length);
    litryn_edit_map_state(map, LITRYN_EDIT_CHUNKS, p, p + 1, 1);
    *r = (litryn_text_itemization){
        .allocator = bounded, .typography = typography, .chunk_allocator = one->chunk_allocator};
    SPLICE_TRY(litryn_typography_source(typography, &r->source));
    r->has_source = true;
#define INIT(name, type) \
    SPLICE_TRY(litryn_vector_init(&r->name, bounded, sizeof(type), _Alignof(type)))
    INIT(bytes, unsigned char);
    INIT(paragraphs, litryn_text_paragraph);
    INIT(items, litryn_text_item);
    INIT(mappings, litryn_text_mapping);
    INIT(boundaries, litryn_text_boundary);
    INIT(chunks, litryn_text_chunk_place);
    INIT(suppliers, litryn_text_supplier);
    INIT(objects, litryn_text_object);
    INIT(math_bytes, unsigned char);
#undef INIT
    /* Bytes. */
    SPLICE_TRY(litryn_vector_reserve_exact(&r->bytes, v->utf8_length + logical));
    SPLICE_TRY(litryn_vector_append(&r->bytes, v->utf8, was->logical_start));
    SPLICE_TRY(litryn_vector_append(&r->bytes, c->bytes, c->byte_count));
    SPLICE_TRY(litryn_vector_append(&r->bytes, v->utf8 + old_end, v->utf8_length - old_end));
    /* Paragraphs: the same records, its counts those made, those after it moved. */
    SPLICE_TRY(litryn_vector_reserve_exact(&r->paragraphs, v->paragraph_count));
    SPLICE_TRY(litryn_vector_append(&r->paragraphs, v->paragraphs, v->paragraph_count));
    litryn_text_paragraph *paragraphs = r->paragraphs.data;
    paragraphs[p].logical_length = now->logical_length;
    paragraphs[p].item_count = now->item_count;
    paragraphs[p].mapping_count = now->mapping_count;
    for (size_t i = p + 1; i < v->paragraph_count; ++i)
    {
        paragraphs[i].logical_start += logical;
        paragraphs[i].first_item += items;
        paragraphs[i].first_mapping += mappings;
    }
    /* Boundaries past it in the flow, through the map: each number where the edit moved it; a
     * collected note after it in the flow may stand before it in the source. */
    SPLICE_TRY(litryn_vector_reserve_exact(&r->boundaries, v->boundary_count));
    SPLICE_TRY(litryn_vector_append(&r->boundaries, v->boundaries, v->boundary_count));
    litryn_text_boundary *boundaries = r->boundaries.data;
    for (size_t i = 0; i < v->boundary_count; ++i)
    {
        if (boundaries[i].logical_offset >= old_end)
        {
            boundaries[i].logical_offset += logical;
            if (boundaries[i].owner.domain != LITRYN_FLOW_GENERATED &&
                boundaries[i].origin.source_entry == 0 &&
                litryn_edit_map_side(map, LITRYN_EDIT_SOURCE, boundaries[i].origin.start,
                                     &boundaries[i].origin.start) == LITRYN_EDIT_INSIDE)
            {
                return refuse_splice(k, LITRYN_CONTENT_SPLICE_TEXT); /* Made again by the edit. */
            }
        }
    }
    /* Chunks, each held, and suppliers, those after it at their origins moved. */
    SPLICE_TRY(litryn_vector_reserve_exact(&r->chunks, v->chunk_count));
    SPLICE_TRY(litryn_vector_reserve_exact(&r->suppliers, v->supplier_count + suppliers));
    SPLICE_TRY(litryn_vector_append(&r->suppliers, v->suppliers, old->supplier));
    SPLICE_TRY(litryn_vector_append(&r->suppliers, one->suppliers.data, one->suppliers.length));
    const size_t rest = old->supplier + old->chunk->supplier_count;
    SPLICE_TRY(litryn_vector_append(&r->suppliers, v->suppliers + rest, v->supplier_count - rest));
    litryn_text_supplier *moved = r->suppliers.data;
    for (size_t i = p + 1; i < v->chunk_count; ++i)
    {
        /* A supplier with records in the document itself: its base through the map. */
        const litryn_text_chunk_place *place = &v->chunks[i];
        if (place->chunk->supplier_count && !place->chunk->reaches)
        {
            return refuse_splice(k,
                                 LITRYN_CONTENT_SPLICE_TEXT); /* Its suppliers' places unknown. */
        }
        for (size_t j = 0; j < place->chunk->supplier_count; ++j)
        {
            litryn_text_supplier *t = &moved[place->supplier + suppliers + j];
            if (place->chunk->reaches[j].mapped &&
                litryn_edit_map_side(map, LITRYN_EDIT_SOURCE, t->origin_base, &t->origin_base) ==
                    LITRYN_EDIT_INSIDE)
            {
                return refuse_splice(k, LITRYN_CONTENT_SPLICE_TEXT);
            }
        }
    }
    for (size_t i = 0; i < v->chunk_count; ++i)
    {
        litryn_text_chunk_place place = v->chunks[i];
        if (i == p)
        {
            place.chunk = c;
        }
        else if (i > p)
        {
            place.logical += logical;
            place.item += items;
            place.mapping += mappings;
            place.supplier += suppliers;
        }
        litryn_text_chunk_hold(place.chunk);
        r->chunk_bytes += place.chunk->bytes_held;
        SPLICE_TRY(litryn_vector_append(&r->chunks, &place, 1));
    }
    r->item_count = v->item_count + items;
    r->mapping_count = v->mapping_count + mappings;
    r->chunk_logical = r->bytes.length;
    return LITRYN_OK;
}

static litryn_result splice_build(splice *k, litryn_content_realization *result,
                                  litryn_allocator bounded)
{
    const litryn_content_splice_request *q = k->request;
    if (!k->last->takeable || !k->last->occurrence_count ||
        k->was->chunk_count != k->was->paragraph_count + 1 ||
        k->last->text_paragraphs > k->was->paragraph_count)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_STORY);
    }
    SPLICE_TRY(find_item(k));
    litryn_authored_handle node = litryn_authored_handle_null();
    if (k->outcome == LITRYN_CONTENT_SPLICE_NONE)
    {
        SPLICE_TRY(same_nodes(k, &node));
    }
    if (k->outcome == LITRYN_CONTENT_SPLICE_NONE)
    {
        SPLICE_TRY(litryn_vector_init(&k->fragments, bounded, sizeof(litryn_typography_fragment),
                                      _Alignof(litryn_typography_fragment)));
        SPLICE_TRY(litryn_vector_init(&k->ends, bounded, sizeof(bool), _Alignof(bool)));
        SPLICE_TRY(paragraph_fragments(k, node));
    }
    if (k->outcome != LITRYN_CONTENT_SPLICE_NONE)
    {
        return LITRYN_OK;
    }
    /* Its typography: the last one's contexts, held, with this revision's source. */
    litryn_typography_result *t = NULL;
    SPLICE_TRY(
        litryn_allocate(bounded, sizeof(*t), _Alignof(litryn_typography_result), (void **)&t));
    *t = (litryn_typography_result){.allocator = bounded,
                                    .authored = q->authored,
                                    .has_source = true,
                                    .store = (litryn_typography_store *)(void *)k->last->store};
    litryn_typography_store_hold(k->last->store);
    result->typography = t;
#define INIT(name, type) \
    SPLICE_TRY(litryn_vector_init(&t->name, bounded, sizeof(type), _Alignof(type)))
    INIT(fragments, litryn_typography_fragment);
    INIT(tables, litryn_table);
    INIT(table_parts, litryn_table_part);
    INIT(gradients, litryn_gradient);
#undef INIT
    SPLICE_TRY(litryn_authored_result_source(q->authored, 0, &t->source));
    litryn_flow_budget budget = {.max_visits = q->limits.visits,
                                 .max_bytes = q->limits.inspected_bytes,
                                 .max_records = q->limits.records,
                                 .max_persistent_empty = q->limits.persistent_empty,
                                 .max_depth = q->limits.depth,
                                 .max_logical = q->limits.logical_bytes};
    litryn_text_itemization *one = NULL;
    const litryn_allocator chunks =
        litryn_allocator_is_valid(q->reuse.chunks) ? q->reuse.chunks : result->allocator;
    SPLICE_TRY(litryn_text_flow_paragraph(bounded, t, q->source, k->fragments.data, k->ends.data,
                                          k->fragments.length, q->reuse.locate,
                                          q->reuse.locate_user, chunks, &budget, &one));
    if (!one)
    {
        return refuse_splice(k, LITRYN_CONTENT_SPLICE_TEXT);
    }
    litryn_text_itemization *items = NULL;
    litryn_result status = litryn_allocate(bounded, sizeof(*items),
                                           _Alignof(litryn_text_itemization), (void **)&items);
    if (status == LITRYN_OK)
    {
        result->items = items;
        status = splice_items(k, bounded, t, one, items);
    }
    litryn_text_itemization_destroy(one);
    SPLICE_TRY(status);
    if (k->outcome != LITRYN_CONTENT_SPLICE_NONE)
    {
        return LITRYN_OK;
    }
    /* Its occurrences: the last ones', the same nodes in the same places. */
    SPLICE_TRY(litryn_vector_reserve_exact(&result->occurrences, k->last->occurrence_count));
    for (size_t i = 0; i < k->last->occurrence_count; ++i)
    {
        SPLICE_TRY(litryn_vector_append(&result->occurrences, last_occurrence(k, i), 1));
    }
    k->outcome = LITRYN_CONTENT_SPLICE_TAKEN;
    return LITRYN_OK;
}

litryn_result litryn_content_realize_splice(litryn_allocator allocator,
                                            const litryn_content_splice_request *request,
                                            litryn_content_splice_outcome *outcome,
                                            litryn_content_realization **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->last || !request->source ||
        !request->authored || !outcome || !out || !request->reuse.locate ||
        request->last->stride < sizeof(litryn_content_occurrence) ||
        request->limits.storage_bytes < sizeof(litryn_content_realization))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    litryn_content_realization *result = NULL;
    litryn_result status = litryn_allocate(allocator, sizeof(*result),
                                           _Alignof(litryn_content_realization), (void **)&result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *result = (litryn_content_realization){.allocator = allocator,
                                           .live = sizeof(*result),
                                           .peak = sizeof(*result),
                                           .allocations = 1,
                                           .cap = request->limits.storage_bytes,
                                           .spliced = SIZE_MAX};
    const litryn_allocator bounded = {.user = result, .allocate = allocate, .deallocate = release};
    splice k = {.request = request, .last = request->last, .was = &request->last->records};
    status = litryn_vector_init(&result->occurrences, bounded, sizeof(litryn_content_occurrence),
                                _Alignof(litryn_content_occurrence));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->commands, bounded, sizeof(command_copy),
                                    _Alignof(command_copy));
    }
    if (status == LITRYN_OK)
    {
        status = splice_build(&k, result, bounded);
    }
    litryn_vector_destroy(&k.fragments);
    litryn_vector_destroy(&k.ends);
    const size_t chunked =
        (result->items ? result->items->chunk_bytes : 0) +
        (result->typography ? litryn_typography_store_bytes(result->typography->store) : 0);
    if (status == LITRYN_OK && k.outcome == LITRYN_CONTENT_SPLICE_TAKEN)
    {
        if (chunked > result->cap - result->live)
        {
            result->storage_limit = true;
        }
        else
        {
            result->live += chunked;
            result->peak = result->live > result->peak ? result->live : result->peak;
        }
    }
    if (status != LITRYN_OK || k.outcome != LITRYN_CONTENT_SPLICE_TAKEN || result->storage_limit)
    {
        /* Not taken, or past its storage, which the full realization then reports: it decides. */
        const bool limited = result->storage_limit && !result->allocation_failed;
        litryn_content_realization_destroy(result);
        *outcome =
            k.outcome == LITRYN_CONTENT_SPLICE_TAKEN || k.outcome == LITRYN_CONTENT_SPLICE_NONE
                ? LITRYN_CONTENT_SPLICE_STORY
                : k.outcome;
        return limited ? LITRYN_OK : status;
    }
    if (!result->typography || !result->items)
    {
        litryn_content_realization_destroy(result);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result->typography->authored = NULL;
    result->plain = request->last->plain;
    result->takeable = true;
    result->text_paragraphs = request->last->text_paragraphs;
    result->spliced = k.paragraph;
    result->spliced_map = k.map;
    *outcome = LITRYN_CONTENT_SPLICE_TAKEN;
    *out = result;
    return LITRYN_OK;
}
