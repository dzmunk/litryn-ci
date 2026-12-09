#include "content_realize.h"
#include "content_assembly.h"
#include "text_flow.h"
#include "typography_build.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

_Static_assert(LITRYN_TYPOGRAPHY_OBJECT_ANCHORED == LITRYN_TEXT_OBJECT_ANCHORED,
               "an anchored visual's flag passes unchanged into its paragraph record");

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
};

typedef struct frame
{
    bool authored, entered, paragraph_seen, invocation;
    bool collected; /* An \\endnote where \\endnotes collects it. */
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
    /* The occurrence of the generated row being realized (doc.row, LANGUAGE_12 §8), or SIZE_MAX:
     * each of its children is one of its cells. */
    size_t generated_row;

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

/* Whether a Content is the body of a table's written \cell, an \item or a note (LANGUAGE_12 §8),
 * which holds a caret line when empty. */
static litryn_result holder_body(builder *b, const frame *f, bool *out)
{
    litryn_authored_core_form core;
    TRY(occurrence_core(b, f->parent, &core));
    *out = core == LITRYN_AUTHORED_CORE_CELL || core == LITRYN_AUTHORED_CORE_ITEM ||
           core == LITRYN_AUTHORED_CORE_NOTE;
    return LITRYN_OK;
}

/* A bare cell of a table's row that holds no text (LANGUAGE_12 §8) still takes its row's place:
 * one generated, read-only line of a no-break space, where its row's body (cell 0) or the `|`
 * before it begins. */
static litryn_result empty_cell(builder *b, const frame *f, litryn_content_occurrence occurrence)
{
    const litryn_typography_table_place place = litryn_typography_context_table(
        b->typography.result, litryn_typography_context_at(b->typography.result, f->context));
    const litryn_table_part *row = litryn_typography_table_part_at(b->typography.result, place.row);
    if (!row || place.cell || f->shape.info.kind == LITRYN_AUTHORED_PARAGRAPH ||
        place.ordinal >= row->cells || !(row->empty >> place.ordinal & 1u))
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
    static const unsigned char space[] = {0xc2, 0xa0};
    const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                 .text = litryn_authored_handle_null(),
                                                 .context = f->context};
    return litryn_text_flow_generated_paragraph(&b->flow, &fragment, space, sizeof(space),
                                                sizeof(space));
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
                                                 .context = f->context};
    const size_t before = b->report.work.flow.bytes;
    const litryn_result status = litryn_text_flow_generated_title(
        &b->flow, &fragment, (const unsigned char *)f->shape.generated, f->shape.generated_length,
        f->shape.generated_title ? 0 : f->shape.generated_length);
    b->report.work.generated_bytes += b->report.work.flow.bytes - before;
    return status;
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
    const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                 .text = litryn_authored_handle_null(),
                                                 .context = f->context};
    for (size_t i = 0; i < index->entries.length; ++i)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_semantic_entry *e = &entries[i];
        const bool tables = f->shape.contents_of == LITRYN_TYPOGRAPHY_CONTENTS_TABLES;
        const bool figures = f->shape.contents_of == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
        const litryn_semantic_kind listed = tables    ? LITRYN_SEMANTIC_TABLE
                                            : figures ? LITRYN_SEMANTIC_FIGURE
                                                      : LITRYN_SEMANTIC_HEADING;
        if (e->kind != listed || !e->reading || !e->listed ||
            (figures && (!e->numbered || strcmp(e->figure_kind, f->shape.contents_kind))) ||
            (!tables && !figures && e->level > f->shape.contents_depth))
        {
            continue;
        }
        char line[LITRYN_SEMANTIC_NUMBER_BYTES + LITRYN_SEMANTIC_TITLE_BYTES + 1];
        const int n =
            snprintf(line, sizeof(line), "%s%s%s", e->number, e->number[0] ? " " : "", e->title);
        if (n <= 0 || (size_t)n >= sizeof(line))
        {
            continue; /* An empty title has nothing to list. */
        }
        const size_t title = strlen(e->number) + (e->number[0] ? 1 : 0);
        const size_t before = b->report.work.flow.bytes;
        litryn_result status;
        if (f->shape.contents_page_numbers)
        {
            /* The page its heading was set on, settled like a page reference (LANGUAGE_12 §12),
             * after a tab its entry style's stops place. */
            char key[LITRYN_SEMANTIC_PAGE_KEY_BYTES];
            snprintf(key, sizeof(key), LITRYN_SEMANTIC_PAGE_ENTRY, i);
            litryn_authored_origin origin = {0};
            if (f->authored)
            {
                TRY(litryn_authored_result_origin(b->type_request.authored, f->node, 0, &origin));
            }
            const char *page;
            TRY(litryn_semantic_page_read(b->type_request.pages, key, origin, &page));
            const char *shown = page[0] ? page : "?";
            status = litryn_text_flow_generated_tabbed(
                &b->flow, &fragment, (const unsigned char *)line, (size_t)n, title,
                (const unsigned char *)shown, strlen(shown));
        }
        else
        {
            status = litryn_text_flow_generated_paragraph(
                &b->flow, &fragment, (const unsigned char *)line, (size_t)n, title);
        }
        b->report.work.generated_bytes += b->report.work.flow.bytes - before;
        TRY(status);
    }
    return LITRYN_OK;
}

/* The paragraph `back` from the last keeps with the one after it, if it is at `first` or later. */
static void keep_with_next(builder *b, size_t back, size_t first)
{
    if (b->flow.result->paragraphs.length >= back + first)
    {
        litryn_text_paragraph *p =
            &((litryn_text_paragraph *)
                  b->flow.result->paragraphs.data)[b->flow.result->paragraphs.length - back];
        p->paragraph_defaults.keep_with_next = true;
        p->paragraph_defaults.specified |= 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT;
    }
}

/* The object paragraph just made spans `span` columns (LANGUAGE_12 §5). */
static void object_spans(builder *b, unsigned char span)
{
    if (b->flow.result->paragraphs.length)
    {
        ((litryn_text_paragraph *)
             b->flow.result->paragraphs.data)[b->flow.result->paragraphs.length - 1]
            .object_span = span;
    }
}

/* An \\equation (LANGUAGE_12 §12): its notation, the exact bytes of its literal body, set as one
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
                                                  .context = f->context};
    const litryn_typography_fragment maths = {
        .owner = occurrence.owner, .text = f->node, .context = f->context};
    if (status == LITRYN_OK)
    {
        status = litryn_text_flow_equation(&b->flow, &generated, &maths, whole, bytes, length,
                                           (const unsigned char *)f->shape.generated,
                                           f->shape.generated_length);
    }
    if (bytes != held)
    {
        litryn_deallocate(b->flow.result->allocator, bytes, length, 1);
    }
    return status;
}

/* doc.math and doc.equation (LANGUAGE_12 §12): the notation of their one text child, laid out as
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
        return litryn_text_flow_equation(
            &b->flow, &generated, &generated, (litryn_authored_origin){0}, bytes, length,
            (const unsigned char *)f->shape.generated, f->shape.generated_length);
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
        .reference = f->reference};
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
    }
    else if (!f->authored && !occurrence.forward)
    {
        /* A generated row's cell (LANGUAGE_12 §8): its edge is its ordinal, each but the first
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
        TRY(litryn_typography_build_native(&b->typography, f->value, f->native, f->context, f->edge,
                                           &f->shape, &f->context));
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
        static const unsigned char space[] = {0xc2, 0xa0};
        const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                     .text = litryn_authored_handle_null(),
                                                     .context = f->context};
        TRY(litryn_text_flow_generated_paragraph(&b->flow, &fragment, space, sizeof(space),
                                                 sizeof(space)));
    }
    if (persistent_empty)
    {
        TRY(litryn_text_flow_persistent_empty(&b->flow, occurrence.owner, f->node, f->context,
                                              marker_origin));
    }
    else if (f->authored && !f->invocation && b->request->document &&
             b->request->document->publishing && f->shape.info.kind == LITRYN_AUTHORED_CONTENT &&
             !f->shape.info.child_count && !f->shape.info.issue_count)
    {
        /* A story with no Content offers one transient caret line, and so does the empty body
         * of the \block wrapping all of its text (LANGUAGE_12 §6), of a table's \cell, of an
         * \item and of a note (§8), whose marker or label stands before it. The braces hold no
         * marker; typing inserts between them through the ordinary gap planner. */
        litryn_authored_origin wrapper = {0};
        bool holder = false;
        TRY(holder_body(b, f, &holder));
        if (holder)
        {
            TRY(whole_origin(b, f->node, &wrapper));
        }
        else if (f->parent != SIZE_MAX)
        {
            litryn_publishing_view view;
            TRY(litryn_publishing_get(b->request->document->publishing, &view));
            if (b->request->document->story < view.story_count)
            {
                wrapper = view.stories[b->request->document->story].text_body;
            }
        }
        for (size_t i = 0;
             (f->parent == SIZE_MAX || wrapper.length) && i < f->shape.info.origin_count; ++i)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(b->type_request.authored, f->node, i, &origin));
            if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.length >= 2 &&
                (f->parent == SIZE_MAX ||
                 (origin.start == wrapper.start && origin.length == wrapper.length)))
            {
                marker_origin = (litryn_authored_origin){.source_entry = origin.source_entry,
                                                         .start = origin.start + 1,
                                                         .role = origin.role};
                TRY(litryn_text_flow_empty_story(&b->flow, occurrence.owner, f->node, f->context,
                                                 marker_origin));
                break;
            }
        }
    }
    else if (f->shape.heading_level)
    {
        TRY(litryn_text_flow_heading(&b->flow, f->shape.heading_level));
        TRY(generated_shape_text(b, f, occurrence));
    }
    else if (f->shape.marker[0])
    {
        const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                     .text = litryn_authored_handle_null(),
                                                     .context = f->context};
        TRY(litryn_text_flow_marker(&b->flow, &fragment, (const unsigned char *)f->shape.marker,
                                    strlen(f->shape.marker)));
    }
    else if (f->shape.inline_object)
    {
        /* An anchored visual in its line (LANGUAGE_12 §5): one object item of the open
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
        const litryn_typography_fragment fragment = {
            .owner = occurrence.owner, .text = f->node, .context = f->context};
        litryn_text_object object = {.width = f->shape.object_width,
                                     .height = f->shape.object_height,
                                     .artwork = f->shape.object_artwork,
                                     .fit = f->shape.object_fit,
                                     .align = f->shape.object_align,
                                     .clip = f->shape.object_clip};
        memcpy(object.resource, f->shape.object_resource, sizeof(object.resource));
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
        /* Inline maths (LANGUAGE_12 §12): one object item mapped to the whole `\\( ... \\)`, its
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
    else if (f->shape.figure)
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
        TRY(litryn_text_flow_object(&b->flow, occurrence.owner, f->node, f->context, whole_origin,
                                    f->shape.object_width, f->shape.object_height,
                                    f->shape.object_resource, f->shape.object_artwork,
                                    f->shape.object_fit, f->shape.object_align,
                                    f->shape.object_clip, f->shape.object_place));
        object_spans(b, f->shape.object_span);
        if (f->shape.figure_keep)
        {
            keep_with_next(b, 1, 0);
        }
    }
    else if (f->shape.figure_visual && b->late.pending)
    {
        /* The object of a figure whose caption is written first, owned by the figure as when it
         * comes first; the caption above keeps with it. */
        b->late.pending = false;
        const litryn_typography_shape *late = &b->late.shape;
        TRY(litryn_text_flow_context(&b->flow, b->late.context));
        TRY(litryn_text_flow_object(&b->flow, b->late.owner, b->late.node, b->late.context,
                                    b->late.origin, late->object_width, late->object_height,
                                    late->object_resource, late->object_artwork, late->object_fit,
                                    late->object_align, late->object_clip, late->object_place));
        object_spans(b, late->object_span);
        keep_with_next(b, 2, b->late.first);
    }
    else if (f->authored && f->shape.contents_of)
    {
        TRY(generated_contents(b, f, occurrence));
    }
    else if (f->shape.generated_length)
    {
        TRY(generated_shape_text(b, f, occurrence));
    }
    else if (!f->authored &&
             (f->content.kind == LITRYN_CONTENT_SPACE || f->content.kind == LITRYN_CONTENT_NEWLINE))
    {
        litryn_content_setting kind = {0};
        const bool named = litryn_content_setting_find(f->value, f->native, "kind", &kind);
        const litryn_typography_fragment fragment = {.owner = occurrence.owner,
                                                     .text = litryn_authored_handle_null(),
                                                     .context = f->context};
        TRY(litryn_text_flow_generated_space(&b->flow, &fragment,
                                             f->content.kind == LITRYN_CONTENT_NEWLINE,
                                             named ? kind.text : NULL, kind.text_length));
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
    return f->authored ? empty_cell(b, f, occurrence) : LITRYN_OK;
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
static void span_paragraph(litryn_text_paragraph *p, unsigned char span)
{
    p->paragraph_defaults.span = span;
    p->paragraph_defaults.specified |= 1u << LITRYN_PUBLISHING_SPAN;
}

static litryn_result mark_edges(builder *b)
{
    litryn_text_paragraph *ps = b->flow.result->paragraphs.data;
    const size_t count = b->flow.result->paragraphs.length;
    for (size_t i = 0; i < count; ++i)
    {
        if (ps[i].object && ps[i].object_span)
        {
            const unsigned char span = ps[i].object_span;
            span_paragraph(&ps[i], span);
            for (size_t j = i;
                 j > 0 && !ps[j - 1].object && within_context(b, ps[j - 1].context, ps[i].context);
                 --j)
            {
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                span_paragraph(&ps[j - 1], span);
            }
            for (size_t j = i + 1;
                 j < count && !ps[j].object && within_context(b, ps[j].context, ps[i].context); ++j)
            {
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                span_paragraph(&ps[j], span);
            }
        }
        const unsigned place = ps[i].object_place;
        if (!ps[i].object || !(place & (LITRYN_TEXT_OBJECT_TOP | LITRYN_TEXT_OBJECT_BOTTOM |
                                        LITRYN_TEXT_OBJECT_OUTSIDE | LITRYN_TEXT_OBJECT_INSIDE)))
        {
            continue;
        }
        const unsigned char edge = place & LITRYN_TEXT_OBJECT_TOP       ? LITRYN_TEXT_EDGE_TOP
                                   : place & LITRYN_TEXT_OBJECT_BOTTOM  ? LITRYN_TEXT_EDGE_BOTTOM
                                   : place & LITRYN_TEXT_OBJECT_OUTSIDE ? LITRYN_TEXT_EDGE_OUTSIDE
                                                                        : LITRYN_TEXT_EDGE_INSIDE;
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
                                         top->content.kind == LITRYN_CONTENT_EQUATION
                                     ? 0
                                     : top->content.child_count;
            if (top->next >= count)
            {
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
    TRY(litryn_text_flow_finish(&b->flow));
    return mark_edges(b);
}

static litryn_result build(builder *b, litryn_allocator allocator)
{
    TRY(litryn_vector_init(&b->bindings, allocator, sizeof(litryn_content_binding),
                           _Alignof(litryn_content_binding)));
    TRY(litryn_vector_init(&b->stack, allocator, sizeof(frame), _Alignof(frame)));
    TRY(bindings(b));
    b->typography.resolution.subject = litryn_authored_handle_null();
    b->typography.resolution.property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    b->typography.request = &b->type_request;
    b->typography.budget = &b->report.work.flow;
    b->typography.root_content = litryn_authored_handle_null();
    b->typography.configuration = litryn_authored_handle_null();
    TRY(litryn_typography_build_init(&b->typography, allocator));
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
                                           .cap = request->limits.storage_bytes};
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
    /* The chunks its itemization holds count as its storage, wherever they were made. */
    const size_t chunked = b.flow.result ? b.flow.result->chunk_bytes : 0;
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
    litryn_vector_destroy(&b.stack);
    litryn_vector_destroy(&b.bindings);
    litryn_vector_destroy(&b.flow.log);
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
