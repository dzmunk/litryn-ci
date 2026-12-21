#include "content_realize.h"
#include "content_assembly.h"
#include "text_flow.h"
#include "typography_build.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
    litryn_driver_sequence *chunks; /* litryn_content_realization_chunks, held. */
    /* litryn_content_realization_driven: the chunks made again, and what the edit did to every
     * numbering. */
    bool driven;
    litryn_vector made;
    litryn_edit_map map;
    /* Driven, and no value a chunk read changed (litryn_content_realization_reads_kept). */
    bool reads_kept;
    /* Its text's notes are collected after it (a footnote's body): a walk to the text's end
     * enters again only the bodies of the marks it met. */
    bool collected;
    litryn_stage_count work; /* litryn_content_realization_work. */
};

/* A value a chunk's generated text read (litryn_content_realization_chunks): its name (read_name),
 * the node that read it (zero for the chunk's own), and the value, [value, value + length) of the
 * builder's read bytes. */
typedef struct chunk_read
{
    size_t chunk;
    litryn_u64 name, reader;
    size_t value, length;
} chunk_read;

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
    /* What its chunks are made from (litryn_content_realization_chunks): per occurrence, the
     * identity of the node its chunk is made from; the numbers generated texts read, with their
     * bytes; and whether some generated text read what no number declares. */
    litryn_vector identities, reads, read_bytes;
    bool undeclared;
    /* What each chunk hands on to the next (resume_state), the first handed into the first chunk;
     * and whether a note's body was entered after the text, which a walk resumed in it would not
     * enter again. */
    litryn_vector handed;
    size_t handed_base; /* The chunk the first handed on value is handed into. */
    bool notes;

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

/* What a chunk's generated text reads, by name (litryn_content_realization_chunks): a node's
 * semantic entry, named 1 + the node's handle with what it reads above it. READ_NUMBER is its own
 * number (a heading's, an item's or a note's mark); what a reference shows of it
 * (litryn_typography_reference_shown) is one more than the show; a contents reads each entry it
 * lists (READ_ENTRY: its level, number and title), the page its heading was set on
 * (READ_ENTRY_PAGE) and which entries of its kind the index holds (READ_LISTING, named by the
 * kind listed in place of a node). */
enum
{
    READ_NUMBER = 0,
    READ_ENTRY = 6,
    READ_ENTRY_PAGE = 7,
    READ_LISTING = 8
};

static litryn_u64 read_name(litryn_authored_handle node, unsigned what)
{
    return (litryn_u64)what << 33 | ((litryn_u64)node.index + 1);
}

static unsigned read_what(litryn_u64 name)
{
    return (unsigned)(name >> 33);
}

static litryn_u64 read_node(litryn_u64 name)
{
    return name & ((UINT64_C(1) << 33) - 1);
}

/* The kind of entry a contents of `contents_of` lists. */
static litryn_semantic_kind listed_kind(unsigned contents_of)
{
    return contents_of == LITRYN_TYPOGRAPHY_CONTENTS_TABLES    ? LITRYN_SEMANTIC_TABLE
           : contents_of == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES ? LITRYN_SEMANTIC_FIGURE
                                                               : LITRYN_SEMANTIC_HEADING;
}

/* A contents entry's value (READ_ENTRY): its level, its number, a NUL and its title. */
static litryn_result entry_value(const litryn_semantic_entry *e, litryn_vector *out)
{
    const unsigned char level = (unsigned char)(e->level < 255 ? e->level : 255);
    litryn_result s = litryn_vector_append(out, &level, 1);
    s = s == LITRYN_OK ? litryn_vector_append(out, e->number, strlen(e->number) + 1) : s;
    return s == LITRYN_OK ? litryn_vector_append(out, e->title, strlen(e->title)) : s;
}

/* What a contents of `contents_of` reads of which entries there are (READ_LISTING): of each entry
 * of the kind it lists, in logical order, its node, level, what of it contents_lists reads, and a
 * figure's kind. */
static litryn_result listing_value(const litryn_semantic_index *index, unsigned contents_of,
                                   litryn_vector *out)
{
    const litryn_semantic_kind kind = listed_kind(contents_of);
    const litryn_semantic_entry *entries = index->entries.data;
    for (size_t i = 0; i < index->entries.length; ++i)
    {
        const litryn_semantic_entry *e = &entries[i];
        if (e->kind != kind)
        {
            continue;
        }
        const litryn_u32 node = e->generated ? UINT32_MAX : e->node.index;
        unsigned char record[6];
        memcpy(record, &node, sizeof(node));
        record[4] = (unsigned char)(e->level < 255 ? e->level : 255);
        record[5] = (unsigned char)(e->reading | e->listed << 1 | e->numbered << 2 |
                                    (e->number[0] != 0) << 3 | (e->title[0] != 0) << 4);
        litryn_result s = litryn_vector_append(out, record, sizeof(record));
        if (s == LITRYN_OK && kind == LITRYN_SEMANTIC_FIGURE)
        {
            s = litryn_vector_append(out, e->figure_kind, strlen(e->figure_kind) + 1);
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* The page table's key for the page entry `e` of `index` was set on (LANGUAGE §12). */
static void entry_page_key(const litryn_semantic_index *index, const litryn_semantic_entry *e,
                           char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20])
{
    snprintf(key, sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20, LITRYN_SEMANTIC_PAGE_ENTRY,
             (size_t)(e - (const litryn_semantic_entry *)index->entries.data));
}

/* A read of the chunk the flow made last, or with none made since `bytes_before`, the one open or
 * next, by `reader`: its value the builder's read bytes from `value` on. */
static litryn_result chunk_read_add(builder *b, size_t bytes_before, litryn_u64 name,
                                    litryn_u64 reader, size_t value)
{
    const litryn_text_itemization *items = b->flow.result;
    const chunk_read read = {.chunk = items->bytes.length != bytes_before
                                          ? items->paragraphs.length - 1
                                      : b->flow.paragraph != SIZE_MAX ? b->flow.paragraph
                                                                      : items->paragraphs.length,
                             .name = name,
                             .reader = reader,
                             .value = value,
                             .length = b->read_bytes.length - value};
    return litryn_vector_append(&b->reads, &read, 1);
}

/* Whether a contents of shape `f` lists `e`, and something of it to list. */
static bool contents_lists(const litryn_typography_shape *f, const litryn_semantic_entry *e)
{
    const bool tables = f->contents_of == LITRYN_TYPOGRAPHY_CONTENTS_TABLES;
    const bool figures = f->contents_of == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
    const litryn_semantic_kind listed = listed_kind(f->contents_of);
    /* A heading with no text has no entry, numbered or not. */
    return e->kind == listed && e->reading && e->listed && (e->number[0] || e->title[0]) &&
           (listed != LITRYN_SEMANTIC_HEADING || e->title[0]) &&
           (!figures ||
            (e->numbered && !strcmp(e->figure_kind, f->contents_kind ? f->contents_kind : ""))) &&
           (tables || figures || e->level <= f->contents_depth);
}

/* What the chunk of a contents' entry `e` read (litryn_content_realization_chunks), its
 * paragraph made since `bytes_before`: which entries there are (`listing`, on the first entry's
 * chunk, or the one open or next with none listed), the entry, and the page it was set on when it
 * shows one. Each read by the contents' node, which an entry without one, or a contents without
 * one, cannot name: then the story is realized whole. */
static litryn_result declare_entry(builder *b, const frame *f, const litryn_semantic_index *index,
                                   const litryn_semantic_entry *e, const char *page,
                                   size_t bytes_before, bool listing)
{
    if (!f->authored || (e && e->generated))
    {
        b->undeclared = true;
        return LITRYN_OK;
    }
    const litryn_u64 reader = (litryn_u64)f->node.index + 1;
    size_t value = b->read_bytes.length;
    if (listing)
    {
        TRY(listing_value(index, f->shape.contents_of, &b->read_bytes));
        const litryn_u64 name = (litryn_u64)READ_LISTING << 33 | f->shape.contents_of;
        TRY(chunk_read_add(b, bytes_before, name, reader, value));
    }
    if (!e)
    {
        return LITRYN_OK;
    }
    value = b->read_bytes.length;
    TRY(entry_value(e, &b->read_bytes));
    TRY(chunk_read_add(b, bytes_before, read_name(e->node, READ_ENTRY), reader, value));
    if (page)
    {
        value = b->read_bytes.length;
        TRY(litryn_vector_append(&b->read_bytes, page, strlen(page)));
        TRY(chunk_read_add(b, bytes_before, read_name(e->node, READ_ENTRY_PAGE), reader, value));
    }
    return LITRYN_OK;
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
    bool listed_any = false;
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
        const size_t bytes_before = b->flow.result->bytes.length;
        const char *page = NULL;
        litryn_result status;
        if (f->shape.contents_page_numbers)
        {
            /* The page its heading was set on, settled like a page reference (LANGUAGE §12),
             * after a tab its entry style's stops place. */
            char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
            entry_page_key(index, e, key);
            litryn_authored_origin origin = {0};
            if (f->authored)
            {
                TRY(litryn_authored_result_origin(b->type_request.authored, f->node, 0, &origin));
            }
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
        TRY(declare_entry(b, f, index, e, page, bytes_before, !listed_any));
        listed_any = true;
    }
    return listed_any ? LITRYN_OK
                      : declare_entry(b, f, index, NULL, NULL, b->flow.result->bytes.length, true);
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

/* The semantic index the story's generated texts read. */
static const litryn_semantic_index *semantics_of(const builder *b)
{
    return b->type_request.semantics    ? b->type_request.semantics
           : b->type_request.publishing ? litryn_publishing_semantics(b->type_request.publishing)
                                        : NULL;
}

/* The value name `name` reads now (read_name), appended to `out`: false when the index has no
 * entry for it. A page is read from `pages` as the table sets it. */
static litryn_result read_value(const litryn_semantic_index *index,
                                const litryn_semantic_pages *pages, litryn_u64 name,
                                litryn_vector *out, bool *known)
{
    const litryn_u64 node = read_node(name);
    const unsigned what = read_what(name);
    *known = false;
    if (!index)
    {
        return LITRYN_OK;
    }
    if (what == READ_LISTING)
    {
        *known = true;
        return listing_value(index, (unsigned)node, out);
    }
    const litryn_semantic_entry *e =
        node && node - 1 <= UINT32_MAX
            ? litryn_semantic_find_node(index,
                                        (litryn_authored_handle){.index = (litryn_u32)(node - 1)})
            : NULL;
    *known = e != NULL;
    if (!e)
    {
        return LITRYN_OK;
    }
    if (what == READ_ENTRY)
    {
        return entry_value(e, out);
    }
    if (what == READ_ENTRY_PAGE)
    {
        char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
        entry_page_key(index, e, key);
        const char *page = litryn_semantic_page_of(pages, key);
        return litryn_vector_append(out, page, strlen(page));
    }
    size_t title_at;
    return what ? litryn_typography_reference_shown(e, what - 1, out, &title_at)
                : litryn_vector_append(out, e->number, strlen(e->number));
}

/* What a node's generated text (its label, number or note mark, or a \\ref's text) read, as its
 * chunk's read: its own semantic entry's number, or what a reference shows of its target's entry,
 * either of which with the node's own options alone makes the text. The chunk is the paragraph the
 * text went to, or with none shown, the one open or next. A text no entry gives (a page a
 * reference reads, a missing target, a running head) declares nothing
 * (litryn_content_realization_chunks). */
static litryn_result declare_read(builder *b, const frame *f, size_t bytes_before)
{
    const litryn_semantic_index *index = semantics_of(b);
    const litryn_u64 name =
        !f->authored                                         ? 0
        : index && litryn_semantic_find_node(index, f->node) ? read_name(f->node, 0)
        : f->shape.reference_show ? read_name(f->shape.reference_target, f->shape.reference_show)
                                  : 0;
    const size_t value = b->read_bytes.length;
    bool known = false;
    TRY(name ? read_value(index, b->type_request.pages, name, &b->read_bytes, &known) : LITRYN_OK);
    if (!known)
    {
        b->undeclared = true;
        return LITRYN_OK;
    }
    return chunk_read_add(b, bytes_before, name, 0, value);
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
    /* The node its chunk is made from: an item of the story's text, or a note collected after
     * it, whose body is its own; what stands inside either is the item's or the note's. */
    const litryn_u64 *identities = b->identities.data;
    const litryn_u64 identity = f->parent == SIZE_MAX || f->parent >= b->identities.length ? 0
                                : f->authored && (f->parent == 0 || f->collected)
                                    ? (litryn_u64)f->node.index + 1
                                    : identities[f->parent];
    TRY(litryn_vector_append(&b->identities, &identity, 1));
    b->flow.flow_context = f->context;
    b->flow.flow_owner = litryn_authored_handle_null();
    b->flow.identity = (litryn_flow_owner){.domain = LITRYN_FLOW_MIXED};
    TRY(litryn_text_flow_context(&b->flow, f->context));
    f->entered = true;
    if (cell_blank)
    {
        TRY(blank_line(b, occurrence.owner.occurrence, f->context));
    }
    const size_t bytes_before = b->flow.result->bytes.length;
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
    if (!f->shape.contents_of && (f->shape.generated_length || f->shape.marker_length))
    {
        TRY(declare_read(b, f, bytes_before));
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

/* Where a walk of the story's text may resume (litryn_content_realization_chunks' prefix values):
 * before an item of the text or a footnote's body collected after it (`collected`), every chunk
 * before it closed, either before the next gap or after the gap's boundaries.
 * The driver counts contexts and boundaries at each cut. The flow is in the text's own context
 * as that line (or the text's start) leaves it, and only the text's body open (`story_body`). What
 * follows reads of what came before only this: the flow's flags, whether a paragraph beginning
 * next is unindented by the walk back over the paragraphs before (litryn_text_flow_unindents), and
 * how many boxes, tables and gradients the store holds (`numbered`), which what follows numbers its
 * own after. None of its other values is a number an edit before it moves, so the value a chunk
 * hands on is the same wherever the chunk stands unless an edit before it made more or fewer boxes,
 * tables or gradients. Zero bytes, `resumable` among them, where no walk resumes. */
typedef struct resume_state
{
    unsigned char resumable, leading, after_break, after_tab, after_fixed, fixed_space, list_marker,
        generated_cr, pending_break, taken_break, unindent, story_body, separated, collected,
        before_gap;
    unsigned generated_lines;
    size_t paragraph_scope;
    size_t initial_boundaries; /* Only the story's initial prefix, before its first item. */
    litryn_typography_numbered numbered;
} resume_state;

/* The story's text's occurrence (the first) and context. */
static const litryn_content_occurrence *story_of(const builder *b)
{
    return b->result->occurrences.length
               ? (const litryn_content_occurrence *)b->result->occurrences.data
               : NULL;
}

/* The state here, before an item of the story's text, as a walk resumes from it (resume_state);
 * not resumable unless every condition holds. */
static resume_state resume_here(const builder *b)
{
    resume_state s;
    memset(&s, 0, sizeof(s));
    const litryn_text_flow_builder *f = &b->flow;
    const litryn_text_itemization *r = f->result;
    const litryn_content_occurrence *story = story_of(b);
    const litryn_typography_context *text =
        story ? litryn_typography_context_at(b->typography.result, story->context) : NULL;
    const open_body *bodies = b->bodies.data;
    const bool story_body =
        story && b->bodies.length == 1 && bodies[0].story && bodies[0].depth == 1 &&
        bodies[0].context == story->context && bodies[0].owner.occurrence == 0 &&
        bodies[0].owner.domain == LITRYN_FLOW_AUTHORED &&
        litryn_authored_handle_equal(bodies[0].node, story->authored) &&
        bodies[0].mark.paragraphs == 0 && bodies[0].mark.bytes == 0 && !bodies[0].mark.open;
    const litryn_typography_store *store = b->typography.result->store;
    if (!text || b->undeclared || b->late.pending || b->generated_row != SIZE_MAX ||
        (b->bodies.length && !story_body) || f->paragraph != SIZE_MAX || f->pending ||
        f->group != SIZE_MAX || f->lead || f->deferring || f->keepable || f->replayable ||
        f->log.length || f->heading_level || f->inline_only || f->flow_context != story->context ||
        f->paragraph_scope != text->paragraph_scope ||
        f->paragraph_defaults != text->paragraph_defaults ||
        !litryn_composition_spec_same(&f->paragraph_composition, &text->paragraph_composition) ||
        f->lone_placement != text->lone_placement || r->items.length || r->mappings.length ||
        r->bytes.length != r->chunk_logical || r->chunks.length != r->paragraphs.length ||
        b->typography.note_key || b->typography.field_calls.length)
    {
        return s;
    }
    s.resumable = 1;
    s.leading = f->leading;
    s.after_break = f->after_break;
    s.after_tab = f->after_tab;
    s.after_fixed = f->after_fixed;
    s.fixed_space = f->fixed_space;
    s.list_marker = f->list_marker;
    s.generated_cr = f->generated_cr;
    s.pending_break = f->pending_break;
    s.taken_break = f->taken_break;
    s.unindent = litryn_text_flow_unindents(f, story->context);
    s.story_body = story_body;
    s.separated = f->separated;
    s.generated_lines = f->generated_lines;
    s.paragraph_scope = f->paragraph_scope;
    s.numbered = litryn_typography_store_numbered(store);
    s.collected = b->notes;
    return s;
}

/* Counts at a pause belong to the sequence's sums, not the state
 * compared at the join. Several pauses can have the same logical
 * offset, and an item can inherit an earlier context. */
typedef struct positions
{
    size_t contexts, boundaries;
} positions;

typedef struct pause_point
{
    resume_state state;
    positions at;
} pause_point;

static positions positions_now(const builder *b)
{
    return (positions){.contexts = b->typography.result->store->contexts.length,
                       .boundaries = b->flow.result->boundaries.length};
}

/* Before an item of the story's text: what the last chunk closed hands on, the first time a chunk
 * closed is met (each chunk's from the first, those none was met for not resumable). */
static litryn_result hand_on(builder *b, bool before_gap)
{
    const size_t at = b->flow.result->chunks.length - b->handed_base;
    if (b->handed.length > at)
    {
        return LITRYN_OK;
    }
    pause_point none = {0};
    while (b->handed.length < at)
    {
        TRY(litryn_vector_append(&b->handed, &none, 1));
    }
    resume_state here = resume_here(b);
    if (before_gap && !here.resumable)
    {
        return LITRYN_OK;
    }
    here.before_gap = before_gap;
    const pause_point point = {.state = here, .at = positions_now(b)};
    return litryn_vector_append(&b->handed, &point, 1);
}

/* Before a note's body collected after the text: the paragraph open complete and the text's scope
 * taken again, as a gap after its last item takes it, with no boundary: the body's own scope then
 * gives the one it gives after any other (litryn_text_flow_rescope). Where a walk resumes before a
 * body, the flow is as the text's own items leave it. */
static litryn_result before_body(builder *b)
{
    const litryn_content_occurrence *story = story_of(b);
    return story ? litryn_text_flow_rescope(&b->flow, story->context)
                 : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Assembly events [from, to): each realized in turn. */
static litryn_result walk_events(builder *b, size_t from, size_t to, size_t initial)
{
    const litryn_content_assembly *assembly = b->request->assembly;
    for (size_t i = from; i < to; ++i)
    {
        litryn_assembly_event e;
        TRY(litryn_content_assembly_event(assembly, i, &e));
        /* A gap is in its parent's body, whose occurrence its event names. */
        TRY(end_bodies(b, e.kind == LITRYN_ASSEMBLY_ENTER || e.kind == LITRYN_ASSEMBLY_HEADING_END
                              ? e.depth
                              : e.depth + 1));
        if (e.kind == LITRYN_ASSEMBLY_ENTER && e.parent == 0)
        {
            b->notes |= e.collected;
            TRY(e.collected ? before_body(b) : LITRYN_OK);
            TRY(hand_on(b, false));
        }
        else if (e.gap_first && e.parent == 0 && b->flow.result->chunks.length)
        {
            TRY(hand_on(b, true));
        }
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
        if (e.parent == SIZE_MAX && !b->handed.length && b->handed_base == 0)
        {
            /* The text entered: what its first chunk is handed, a walk from the text's start
             * reading the gap before its first item again (litryn_assembly_request.resume). */
            pause_point first = {.state = resume_here(b), .at = positions_now(b)};
            first.state.initial_boundaries = first.at.boundaries;
            TRY(litryn_vector_append(&b->handed, &first, 1));
        }
    }
    return LITRYN_OK;
}

/* The flow's end, once every event is realized. */
static litryn_result walk_end(builder *b)
{
    TRY(end_bodies(b, 0));
    return litryn_text_flow_finish(&b->flow);
}

static litryn_result walk_assembly(builder *b, size_t initial)
{
    TRY(walk_events(b, 0, litryn_content_assembly_event_count(b->request->assembly), initial));
    TRY(walk_end(b));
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
    TRY(litryn_text_itemization_lasting(
        b->flow.result, litryn_allocator_is_valid(b->request->text.chunks) ? b->request->text.chunks
                                                                           : b->result->allocator));
    return b->request->assembly != NULL ? walk_assembly(b, initial) : walk(b, initial);
}

/* Whether a realization's records lie in its chunks alone: no call made any of it, and no block
 * object's paragraph names its picture in its itemization's names. An inline object's or maths'
 * record lies in its chunk's bytes, its notation and name copied with it (take_objects). Its
 * tables and gradients are its contexts' (the typography's store), which a chunk made again
 * shares. */
static bool chunked_alone(const builder *b, const litryn_content_realization *r)
{
    const litryn_text_itemization *items = r->items;
    if (b->undeclared || items->chunks.length != items->paragraphs.length + 1 ||
        b->identities.length != r->occurrences.length)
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
            o[i].forward || o[i].has_reference || o[i].note_mark || o[i].generator.command ||
            (i == 0) != (o[i].parent == SIZE_MAX))
        {
            return false;
        }
    }
    const litryn_text_paragraph *p = items->paragraphs.data;
    for (size_t i = 0; i < items->paragraphs.length; ++i)
    {
        /* A block picture's paragraph lies in its chunk too: an artwork's, which names it in the
         * itemization's names, does not. */
        if (p[i].object && p[i].object_resource && p[i].object_resource[0])
        {
            return false;
        }
    }
    return true;
}

/* An authored paragraph can own a place without any supplied text.
 * Its occurrence names both the node the driver should invalidate
 * and where to resume the walk that replaces it. */
static size_t paragraph_occurrence(const litryn_text_paragraph *paragraphs, size_t count,
                                   size_t index)
{
    if (index >= count || paragraphs[index].identity.domain != LITRYN_FLOW_AUTHORED)
    {
        return SIZE_MAX;
    }
    const litryn_text_paragraph *p = &paragraphs[index];
    return p->transient || p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY
               ? p->identity.occurrence
               : SIZE_MAX;
}

/* Declare the chunk's reads and inputs. Count records from the last
 * cut through this one. Where no cut is available the next one will
 * account for the whole interval. */
static litryn_result declare_chunk(const builder *b, litryn_driver_build *build, size_t i,
                                   const pause_point *cut, litryn_vector *met, positions *before,
                                   size_t *read, bool *declared)
{
    const litryn_text_itemization *items = b->flow.result;
    const litryn_text_chunk_place *places = items->chunks.data;
    const litryn_text_supplier *suppliers = items->suppliers.data;
    const resume_state *prefix = &cut->state;
    const litryn_u64 *identities = b->identities.data;
    const chunk_read *reads = b->reads.data;
    const unsigned char *values = b->read_bytes.data;
    const litryn_text_chunk *c = places[i].chunk;
    *declared = c->reaches || !c->supplier_count;
    size_t count[LITRYN_DRIVER_SPACES] = {0};
    if (cut->at.contexts)
    {
        if (cut->at.contexts < before->contexts || cut->at.boundaries < before->boundaries)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        count[LITRYN_CONTENT_CHUNK_CONTEXTS] = cut->at.contexts - before->contexts;
        count[LITRYN_CONTENT_CHUNK_BOUNDARIES] = cut->at.boundaries - before->boundaries;
        *before = cut->at;
    }
    count[LITRYN_CONTENT_CHUNK_BYTES] = c->byte_count;
    count[LITRYN_CONTENT_CHUNK_ITEMS] = c->item_count;
    count[LITRYN_CONTENT_CHUNK_MAPPINGS] = c->mapping_count;
    count[LITRYN_CONTENT_CHUNK_SUPPLIERS] = c->supplier_count;
    /* Made from the items its suppliers are of, in order met (a separator item before its
     * paragraph's): the story's own trivia, between its items, is no item's. */
    litryn_vector_clear(met);
    litryn_result status = LITRYN_OK;
    const size_t own_occurrence =
        paragraph_occurrence(items->paragraphs.data, items->paragraphs.length, i);
    const size_t inputs = c->supplier_count + (own_occurrence != SIZE_MAX);
    for (size_t k = 0; status == LITRYN_OK && *declared && k < inputs; ++k)
    {
        const size_t o = k == c->supplier_count
                             ? own_occurrence
                             : suppliers[places[i].supplier + k].owner.occurrence;
        const litryn_u64 own = o < b->identities.length ? identities[o] : 0;
        bool seen = !own;
        for (size_t j = 0; !seen && j < met->length; ++j)
        {
            seen = ((const litryn_u64 *)met->data)[j] == own;
        }
        status = seen || !build ? LITRYN_OK
                 : met->length  ? litryn_driver_build_identity(build, own)
                                : litryn_driver_build_chunk(build, own, count, prefix);
        status = status == LITRYN_OK && !seen ? litryn_vector_append(met, &own, 1) : status;
    }
    if (status == LITRYN_OK && *declared && !met->length && build)
    {
        status = litryn_driver_build_chunk(build, 0, count, prefix);
    }
    for (; status == LITRYN_OK && *declared && *read < b->reads.length && reads[*read].chunk == i;
         ++*read)
    {
        /* Reads of no length leave the values without an array. */
        status = build ? litryn_driver_build_read(build, reads[*read].name, reads[*read].reader,
                                                  reads[*read].length ? values + reads[*read].value
                                                                      : NULL,
                                                  reads[*read].length)
                       : LITRYN_OK;
    }
    return status;
}

/* Its chunks as the driver walks them (litryn_content_realization_chunks), made with its chunks'
 * allocator, which outlives every view holding them; none when it declares none. */
static litryn_result record_chunks(const builder *b, litryn_content_realization *r)
{
    r->collected = b->notes;
    if (!chunked_alone(b, r))
    {
        return LITRYN_OK;
    }
    const litryn_text_itemization *items = r->items;
    const pause_point *points = b->handed.data;
    const pause_point none = {0};
    const pause_point last = {.at = positions_now(b)};
    litryn_driver_build build;
    TRY(litryn_driver_build_init(&build, items->chunk_allocator, sizeof(resume_state),
                                 b->handed.length ? &points[0].state : &none.state));
    litryn_vector met = {0}; /* The nodes of the chunk being declared. */
    litryn_result status =
        litryn_vector_init(&met, b->identities.allocator, sizeof(litryn_u64), _Alignof(litryn_u64));
    bool declared = true;
    positions before = {0};
    size_t read = 0;
    for (size_t i = 0; status == LITRYN_OK && declared && i < items->chunks.length; ++i)
    {
        const pause_point *cut = i + 1 == items->chunks.length ? &last
                                 : i + 1 < b->handed.length    ? points + i + 1
                                                               : &none;
        status = declare_chunk(b, &build, i, cut, &met, &before, &read, &declared);
    }
    litryn_vector_destroy(&met);
    /* Every read a chunk's, in their order. */
    if (status != LITRYN_OK || !declared || read != b->reads.length)
    {
        litryn_driver_build_destroy(&build);
        return status;
    }
    return litryn_driver_build_commit(&build, &r->chunks);
}

/* What a builder holds while it builds, its results aside. */
static void release_building(builder *b)
{
    litryn_vector_destroy(&b->typography.candidates);
    litryn_vector_destroy(&b->typography.matching);
    litryn_vector_destroy(&b->typography.box_layers);
    litryn_vector_destroy(&b->typography.box_order);
    litryn_vector_destroy(&b->typography.separators);
    litryn_vector_destroy(&b->typography.spanned[0]);
    litryn_vector_destroy(&b->typography.spanned[1]);
    litryn_vector_destroy(&b->typography.figure_alt);
    litryn_vector_destroy(&b->typography.generated);
    litryn_held_text_destroy(&b->typography.names);
    litryn_vector_destroy(&b->typography.field_calls);
    litryn_vector_destroy(&b->stack);
    litryn_vector_destroy(&b->bodies);
    litryn_vector_destroy(&b->bindings);
    litryn_vector_destroy(&b->flow.log);
    litryn_vector_destroy(&b->flow.ends);
    litryn_vector_destroy(&b->flow.generated);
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
        status =
            litryn_vector_init(&b.identities, bounded, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.reads, bounded, sizeof(chunk_read), _Alignof(chunk_read));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.read_bytes, bounded, 1, 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.handed, bounded, sizeof(pause_point), _Alignof(pause_point));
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
    if (status == LITRYN_OK && b.report.outcome == LITRYN_CONTENT_REALIZED && result->items)
    {
        status = litryn_text_itemization_seal(result->items);
    }
    /* The chunks its itemization holds, and its typography's contexts, count as its storage,
     * wherever they were made. */
    const size_t chunked =
        (b.flow.result ? litryn_text_itemization_lasting_bytes(b.flow.result) : 0) +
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
    release_building(&b);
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
    if (status == LITRYN_OK && b.report.outcome == LITRYN_CONTENT_REALIZED && !context_only &&
        request->assembly && request->document && request->document->publishing)
    {
        status = record_chunks(&b, result);
        /* Counted as its storage, as its chunks are. */
        const size_t held = litryn_driver_sequence_bytes(result->chunks);
        if (held > result->cap - result->live)
        {
            litryn_driver_sequence_drop(result->chunks);
            result->chunks = NULL;
        }
        else
        {
            result->live += held;
            result->peak = result->live > result->peak ? result->live : result->peak;
        }
    }
    litryn_vector_destroy(&b.identities);
    litryn_vector_destroy(&b.reads);
    litryn_vector_destroy(&b.read_bytes);
    litryn_vector_destroy(&b.handed);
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
            result->work.made = result->items ? result->items->chunks.length : 0;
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
    litryn_vector_destroy(&r->made);
    litryn_edit_map_destroy(&r->map);
    litryn_driver_sequence_drop(r->chunks);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_content_realization));
}

const litryn_driver_sequence *litryn_content_realization_chunks(const litryn_content_realization *r)
{
    return r ? r->chunks : NULL;
}

bool litryn_content_realization_collected(const litryn_content_realization *r)
{
    return r && r->collected;
}

bool litryn_content_realization_reads_kept(const litryn_content_realization *result)
{
    return result && result->driven && result->reads_kept;
}

litryn_stage_count litryn_content_realization_work(const litryn_content_realization *r)
{
    return r->work;
}

bool litryn_content_realization_driven(const litryn_content_realization *r, const size_t **made,
                                       size_t *count, const litryn_edit_map **map)
{
    if (!r || !r->driven)
    {
        return false;
    }
    *made = r->made.data;
    *count = r->made.length;
    *map = &r->map;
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

/* A paragraph the driver made again (litryn_content_realize_driven): chunk `at`, `one` the
 * itemization of that paragraph alone. */
typedef struct made_chunk
{
    size_t at;
    litryn_text_itemization *one;
} made_chunk;

/* Where a splice of the request (litryn_content_splice) stands now: its first made item and its
 * first byte, each moved by the growth of the splices before it. */
typedef struct splice_now
{
    size_t item, start;
} splice_now;

/* The driver's walk of a story's last realization (PUBLISHING "Realization by chunk"). */
typedef struct drive
{
    const litryn_content_drive_request *request;
    const litryn_content_realized *last;
    const litryn_text_itemization_view *was;
    litryn_content_drive_outcome outcome;
    litryn_allocator bounded, chunk_allocator;
    const litryn_typography_result *typography;
    litryn_flow_budget budget;
    const litryn_content_splice *splices;
    size_t splice_count;
    litryn_vector now;  /* Of splice_now, each splice's. */
    litryn_vector held; /* Of bool, each splice's: a Text made again holds its bytes, */
    size_t held_count;  /* of how many. */
    litryn_vector made;
    litryn_vector fragments, ends; /* A chunk's, as its flow logged them, read now. */
    litryn_vector read;            /* A read's value (read_number). */
    /* With the numbers' changes stated (litryn_content_drive_request.changes): the ranges of
     * names whose values may have changed (litryn_driver_stage.changed), else empty. */
    litryn_vector changed;
    litryn_content_realization *result;
} drive;

#define DRIVE_TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

static litryn_result refuse_drive(drive *d, litryn_content_drive_outcome outcome)
{
    d->outcome = d->outcome == LITRYN_CONTENT_DRIVE_NONE ? outcome : d->outcome;
    return LITRYN_OK;
}

/* The page table the story's page reads read now. */
static const litryn_semantic_pages *drive_pages(const drive *d)
{
    return d->request->document ? d->request->document->pages : NULL;
}

static const litryn_content_occurrence *last_occurrence(const drive *d, size_t i)
{
    return (const litryn_content_occurrence *)(const void *)(d->last->occurrences +
                                                             i * d->last->stride);
}

static bool positioned(const litryn_text_supplier *t)
{
    return t->owner.domain == LITRYN_FLOW_AUTHORED || t->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA;
}

/* How many splices begin at or before last source byte `at`. */
static size_t splices_to(const drive *d, size_t at)
{
    size_t lo = 0;
    size_t hi = d->splice_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (d->splices[mid].start <= at)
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

/* Where last source byte `at` is now, moved by the growth of the splices before it; false for one
 * a splice changed. An empty splice is an insertion: a byte at it is after it. */
static bool source_now(const drive *d, size_t at, size_t *now)
{
    const size_t k = splices_to(d, at);
    if (!k)
    {
        *now = at;
        return true;
    }
    const litryn_content_splice *x = &d->splices[k - 1];
    if (at < x->end)
    {
        return false;
    }
    /* Modular: exact either way. */
    *now = at - x->end + ((const splice_now *)d->now.data)[k - 1].start + x->length;
    return true;
}

/* The first splice ending past last source byte `at` (or at it, with `at_end`). */
static size_t splice_ending(const drive *d, int64_t at, bool at_end)
{
    size_t lo = 0;
    size_t hi = d->splice_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const int64_t end = (int64_t)d->splices[mid].end;
        if (end < at || (end == at && !at_end))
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

/* Whether the last source's bytes [low, high) hold a byte a splice changed or a place one inserted
 * at: inclusive of both ends with `closed`. */
static bool edited_between(const drive *d, int64_t low, int64_t high, bool closed)
{
    const size_t k = splice_ending(d, low, closed);
    if (k == d->splice_count)
    {
        return false;
    }
    const int64_t start = (int64_t)d->splices[k].start;
    return closed ? start <= high : start < high;
}

/* Where item `child` of the text's last items is now, moved by the growth of the splices before
 * it; false for one a splice replaced. An item at an empty splice is after it. */
static bool item_now(const drive *d, size_t child, size_t *now)
{
    size_t lo = 0;
    size_t hi = d->splice_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (d->splices[mid].first <= child)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        *now = child;
        return true;
    }
    const litryn_content_splice *x = &d->splices[lo - 1];
    if (child - x->first < x->was)
    {
        return false;
    }
    /* Modular: exact either way. */
    *now = child - x->first - x->was + ((const splice_now *)d->now.data)[lo - 1].item + x->made;
    return true;
}

/* The splice replacing items from the text's last item `child` on, which a walk named there makes
 * (walk_chunks); SIZE_MAX for none. */
static size_t splice_from(const drive *d, size_t child)
{
    size_t lo = 0;
    size_t hi = d->splice_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (d->splices[mid].first <= child)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo && d->splices[lo - 1].first == child && d->splices[lo - 1].was ? lo - 1 : SIZE_MAX;
}

/* Whether item `child` of the text now is one a splice made. */
static bool item_made(const drive *d, size_t child)
{
    const splice_now *now = d->now.data;
    size_t lo = 0;
    size_t hi = d->splice_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (now[mid].item <= child)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo && child - now[lo - 1].item < d->splices[lo - 1].made;
}

/* The edit in the source, a run of the map's for each splice. */
static litryn_result state_source(const drive *d, litryn_edit_map *map)
{
    litryn_edit_map_clear(map);
    for (size_t k = 0; k < d->splice_count; ++k)
    {
        const litryn_content_splice *x = &d->splices[k];
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_SOURCE, x->start, x->end, x->length));
    }
    return LITRYN_OK;
}

/* The ranges a stage states (litryn_driver_stage.changed): NULL when the request states no
 * change, else the drive's, which may be none. */
static const litryn_u64 *stated_ranges(const drive *d)
{
    static const litryn_u64 none[2] = {0, 0};
    const litryn_semantic_changes *x = d->request->changes;
    return !x || !x->stated ? NULL : d->changed.length ? d->changed.data : none;
}

/* A range of one name, appended to `ranges` or joined to the one before it. */
static litryn_result changed_name(litryn_vector *ranges, litryn_u64 name)
{
    litryn_u64 *r = ranges->data;
    const size_t n = ranges->length;
    if (n && r[n - 1] == name)
    {
        r[n - 1] = name + 1;
        return LITRYN_OK;
    }
    if (n && r[n - 1] > name)
    {
        return LITRYN_OK; /* Within the range before (a node listed twice). */
    }
    const litryn_u64 range[2] = {name, name + 1};
    return litryn_vector_append(ranges, range, 2);
}

static int by_node_index(const void *a, const void *b)
{
    const litryn_u32 x = *(const litryn_u32 *)a;
    const litryn_u32 y = *(const litryn_u32 *)b;
    return (x > y) - (x < y);
}

/* The ranges of names whose values may have changed since the last realization, when the
 * request states the numbers' changes (litryn_driver_stage.changed): those of the nodes whose
 * entries changed, in each way a chunk reads one; the page of each of those and of each entry
 * whose page the settle pass states changed (READ_ENTRY_PAGE), or every page when it states
 * none; and the listings, when any kind's changed. */
static litryn_result changed_names(drive *d)
{
    const litryn_content_drive_request *q = d->request;
    const litryn_semantic_changes *x = q->changes;
    if (!x || !x->stated)
    {
        return LITRYN_OK;
    }
    const litryn_u32 *nodes = x->changed.data;
    for (unsigned what = READ_NUMBER; what < READ_ENTRY_PAGE; ++what)
    {
        for (size_t k = 0; k < x->changed.length; ++k)
        {
            DRIVE_TRY(changed_name(&d->changed,
                                   read_name((litryn_authored_handle){.index = nodes[k]}, what)));
        }
    }
    if (q->pages_stated && q->semantics)
    {
        /* The nodes whose entries' pages changed or whose entries did, by handle. */
        litryn_vector paged;
        DRIVE_TRY(litryn_vector_init(&paged, d->bounded, sizeof(litryn_u32), _Alignof(litryn_u32)));
        litryn_result s =
            x->changed.length ? litryn_vector_append(&paged, nodes, x->changed.length) : LITRYN_OK;
        const litryn_semantic_entry *entries = q->semantics->entries.data;
        for (size_t k = 0; s == LITRYN_OK && k < q->pages_changed_count; ++k)
        {
            const size_t e = q->pages_changed[k];
            if (e < q->semantics->entries.length && !entries[e].generated)
            {
                s = litryn_vector_append(&paged, &entries[e].node.index, 1);
            }
        }
        if (s == LITRYN_OK && paged.length > 1)
        {
            qsort(paged.data, paged.length, sizeof(litryn_u32), by_node_index);
        }
        const litryn_u32 *p = paged.data;
        for (size_t k = 0; s == LITRYN_OK && k < paged.length; ++k)
        {
            s = changed_name(&d->changed,
                             read_name((litryn_authored_handle){.index = p[k]}, READ_ENTRY_PAGE));
        }
        litryn_vector_destroy(&paged);
        DRIVE_TRY(s);
        if (x->listings & (1u << LITRYN_SEMANTIC_HEADING | 1u << LITRYN_SEMANTIC_FIGURE |
                           1u << LITRYN_SEMANTIC_TABLE))
        {
            const litryn_u64 listings[2] = {(litryn_u64)READ_LISTING << 33,
                                            (litryn_u64)(READ_LISTING + 1) << 33};
            DRIVE_TRY(litryn_vector_append(&d->changed, listings, 2));
        }
        return LITRYN_OK;
    }
    const unsigned listed =
        1u << LITRYN_SEMANTIC_HEADING | 1u << LITRYN_SEMANTIC_FIGURE | 1u << LITRYN_SEMANTIC_TABLE;
    const litryn_u64 pages[2] = {
        (litryn_u64)READ_ENTRY_PAGE << 33,
        (x->listings & listed ? (litryn_u64)READ_LISTING + 1 : (litryn_u64)READ_LISTING) << 33};
    return litryn_vector_append(&d->changed, pages, 2);
}

/* A chunk's read (litryn_driver_stage.read): what it names, now (read_value). */
static litryn_result read_number(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    drive *d = user;
    litryn_vector_clear(&d->read);
    DRIVE_TRY(read_value(d->request->semantics, drive_pages(d), name, &d->read, known));
    *value = d->read.data;
    *length = d->read.length;
    return LITRYN_OK;
}

/* Whether a chunk's records reach the edited bytes: a supplier of the source's whose origins, from
 * the least start to the greatest end, meet them. */
static bool touches(const drive *d, const litryn_text_chunk *c,
                    const litryn_text_supplier *suppliers)
{
    if (!c->reaches)
    {
        return c->supplier_count != 0;
    }
    for (size_t k = 0; k < c->supplier_count; ++k)
    {
        const litryn_text_chunk_reach *r = &c->reaches[k];
        const litryn_text_supplier *t = &suppliers[k];
        if (!r->mapped || !positioned(t))
        {
            continue;
        }
        if (t->origin_base > (size_t)INT64_MAX / 2)
        {
            return true;
        }
        const int64_t base = (int64_t)t->origin_base;
        const int64_t low = r->start < r->empty_start ? r->start : r->empty_start;
        const int64_t high = r->end == INT64_MIN ? low : r->end;
        if (edited_between(d, base + low, base + high, true))
        {
            return true;
        }
    }
    return false;
}

/* A Text's fragments now, in its supplier's place: and whether it holds every byte of a splice,
 * each such splice held (drive.held). */
static litryn_result text_now(drive *d, const litryn_text_supplier *t, bool *edited)
{
    const litryn_content_drive_request *q = d->request;
    litryn_authored_node_info info;
    if (t->owner.occurrence >= d->last->occurrence_count ||
        !litryn_authored_handle_equal(last_occurrence(d, t->owner.occurrence)->authored, t->text) ||
        litryn_authored_result_node(q->authored, t->text, &info) != LITRYN_OK ||
        info.kind != LITRYN_AUTHORED_TEXT)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_ITEM);
    }
    size_t count = 0;
    DRIVE_TRY(litryn_authored_result_text_fragment_count(q->authored, t->text, &count));
    size_t from = SIZE_MAX;
    size_t to = 0;
    static const bool ends = false;
    for (size_t f = 0; f < count; ++f)
    {
        litryn_typography_fragment fragment = {
            .owner = t->owner, .text = t->text, .fragment_index = f, .context = t->context};
        DRIVE_TRY(
            litryn_authored_result_text_fragment(q->authored, t->text, f, &fragment.authored));
        const litryn_authored_origin *at = &fragment.authored.origin;
        if (at->source_entry || at->start > SIZE_MAX - at->length)
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        from = at->start < from ? at->start : from;
        to = at->start + at->length > to ? at->start + at->length : to;
        DRIVE_TRY(litryn_vector_append(&d->fragments, &fragment, 1));
        DRIVE_TRY(litryn_vector_append(&d->ends, &ends, 1));
    }
    *edited = false;
    if (!count)
    {
        return LITRYN_OK;
    }
    const splice_now *now = d->now.data;
    bool *held = d->held.data;
    size_t lo = 0;
    size_t hi = d->splice_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (now[mid].start < from)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t k = lo;
         k < d->splice_count && now[k].start <= to && d->splices[k].length <= to - now[k].start;
         ++k)
    {
        *edited = true;
        d->held_count += !held[k];
        held[k] = true;
    }
    return LITRYN_OK;
}

/* The fragments a chunk's paragraph was made from, read now (litryn_text_chunk.replayable): each
 * Text's as it is, the edited one's with its bytes; each space between, which the edit changed
 * none of, at its origin moved past the edit; each generated text as it was, its number read the
 * same (litryn_driver_stage.read). */
static litryn_result chunk_fragments(drive *d, const litryn_text_chunk *c,
                                     const litryn_text_supplier *suppliers)
{
    litryn_vector_clear(&d->fragments);
    litryn_vector_clear(&d->ends);
    size_t run = SIZE_MAX; /* The supplier of the Text just read, */
    size_t first = 0;      /* its first fragment's place, */
    bool edited = false;   /* and whether it holds the edit. */
    for (size_t i = 0; d->outcome == LITRYN_CONTENT_DRIVE_NONE && i < c->fragment_count; ++i)
    {
        const litryn_text_fragment_record *x = &c->fragments[i];
        if (x->supplier >= c->supplier_count)
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        const litryn_text_supplier *t = &suppliers[x->supplier];
        if (x->domain == LITRYN_FLOW_AUTHORED)
        {
            /* A Text's fragments stand together from its first: read whole at the first. */
            if (!litryn_authored_handle_is_valid(t->text) ||
                (x->supplier != run && x->fragment_index != 0))
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
            }
            if (x->supplier != run)
            {
                run = x->supplier;
                first = d->fragments.length;
                DRIVE_TRY(text_now(d, t, &edited));
            }
            /* An empty paragraph it ended (a space between a table's rows): where it ended still,
             * the Text not edited. */
            if (x->ends && (edited || x->fragment_index >= d->fragments.length - first))
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
            }
            if (x->ends)
            {
                ((bool *)d->ends.data)[first + x->fragment_index] = true;
            }
            continue;
        }
        run = SIZE_MAX;
        litryn_typography_fragment f = {.owner = t->owner,
                                        .text = litryn_authored_handle_null(),
                                        .fragment_index = x->fragment_index,
                                        .context = t->context};
        if (x->domain == LITRYN_FLOW_GENERATED)
        {
            if (x->origin_start > c->generated_length ||
                x->origin_length > c->generated_length - x->origin_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f.authored.origin =
                (litryn_authored_origin){.start = x->origin_start, .length = x->origin_length};
        }
        else if (x->domain == LITRYN_FLOW_SOURCE_TRIVIA)
        {
            const size_t start = t->origin_base + x->origin_start;
            size_t now = start;
            if (start > (size_t)INT64_MAX - x->origin_length ||
                edited_between(d, (int64_t)start, (int64_t)(start + x->origin_length), false) ||
                !source_now(d, start, &now))
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_ITEM); /* The edit changed a space. */
            }
            f.authored = (litryn_authored_text_fragment){
                .kind = x->kind,
                .value = x->value,
                .origin = {.start = now,
                           .length = x->origin_length,
                           .role = LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT}};
        }
        else
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        DRIVE_TRY(litryn_vector_append(&d->fragments, &f, 1));
        DRIVE_TRY(litryn_vector_append(&d->ends, &x->ends, 1));
    }
    return LITRYN_OK;
}

/* Chunk `at`, a contents' entry (declare_entry), made again because a value it read changed: its
 * paragraph made alone from the entry as the index holds it now, in the context and for the
 * occurrence it had, and its reads read now. Refused when it reads anything else, which entries
 * there are changed, its entry is gone or its level changed (its context is its level's). */
static litryn_result make_entry(drive *d, litryn_driver_build *build, size_t at,
                                const litryn_driver_chunk *was, bool *made)
{
    const litryn_content_drive_request *q = d->request;
    const litryn_semantic_entry *e = NULL;
    bool tabbed = false;
    for (size_t k = 0; k < was->read_count; ++k)
    {
        const litryn_driver_read *r = &was->reads[k];
        const unsigned what = read_what(r->name);
        if (what == READ_LISTING)
        {
            bool known = false;
            litryn_vector_clear(&d->read);
            DRIVE_TRY(read_value(q->semantics, drive_pages(d), r->name, &d->read, &known));
            if (d->read.length != r->length ||
                (r->length && memcmp(d->read.data, was->values + r->value, r->length)))
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
            }
            continue;
        }
        const litryn_u64 node = read_node(r->name);
        if ((what != READ_ENTRY && what != READ_ENTRY_PAGE) || !node || node - 1 > UINT32_MAX ||
            (e && e->node.index != node - 1))
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        if (what == READ_ENTRY)
        {
            e = q->semantics
                    ? litryn_semantic_find_node(
                          q->semantics, (litryn_authored_handle){.index = (litryn_u32)(node - 1)})
                    : NULL;
            if (!e || !r->length || was->values[r->value] != (e->level < 255 ? e->level : 255))
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
            }
        }
        tabbed |= what == READ_ENTRY_PAGE;
    }
    if (!e || at >= d->was->paragraph_count)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
    }
    const litryn_text_chunk_place *place = &d->was->chunks[at];
    const litryn_text_paragraph *then = &d->was->paragraphs[at];
    if (!place->chunk->supplier_count || place->chunk->item_count == 0)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
    }
    const litryn_text_supplier *supplier = &d->was->suppliers[place->supplier];
    const litryn_typography_fragment fragment = {.owner = supplier->owner,
                                                 .text = litryn_authored_handle_null(),
                                                 .context = supplier->context};
    /* Its line, as generated_contents writes it: its number, a space, its title. */
    litryn_vector_clear(&d->read);
    const size_t title = strlen(e->number) + (e->number[0] ? 1 : 0);
    DRIVE_TRY(litryn_vector_append(&d->read, e->number, title ? title - 1 : 0));
    DRIVE_TRY(litryn_vector_append(&d->read, " ", title ? 1 : 0));
    DRIVE_TRY(litryn_vector_append(&d->read, e->title, strlen(e->title)));
    const char *page = NULL;
    char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
    if (tabbed)
    {
        entry_page_key(q->semantics, e, key);
        page = litryn_semantic_page_of(drive_pages(d), key);
    }
    const char *shown = page && page[0] ? page : "?";
    litryn_text_itemization *one = NULL;
    DRIVE_TRY(litryn_text_flow_generated_alone(
        d->bounded, d->typography, q->source, then->context, &fragment, d->read.data,
        d->read.length, title, page ? (const unsigned char *)shown : NULL, page ? strlen(shown) : 0,
        d->chunk_allocator, &d->budget, &one));
    if (!one)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
    }
    const made_chunk m = {.at = at, .one = one};
    const litryn_result held = litryn_vector_append(&d->made, &m, 1);
    if (held != LITRYN_OK)
    {
        litryn_text_itemization_destroy(one);
        return held;
    }
    const litryn_text_chunk *k = ((const litryn_text_chunk_place *)one->chunks.data)[0].chunk;
    const litryn_text_paragraph *now = one->paragraphs.data;
    if (!k->byte_count || one->boundaries.length || one->objects.length || one->math_bytes.length ||
        now->kind != then->kind || now->logical_start != then->logical_start - place->logical ||
        now->first_item != then->first_item - place->item ||
        now->first_mapping != then->first_mapping - place->mapping ||
        one->suppliers.length != place->chunk->supplier_count)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
    }
    size_t count[LITRYN_DRIVER_SPACES];
    memcpy(count, was->count, sizeof(count));
    count[LITRYN_CONTENT_CHUNK_BYTES] = k->byte_count;
    count[LITRYN_CONTENT_CHUNK_ITEMS] = k->item_count;
    count[LITRYN_CONTENT_CHUNK_MAPPINGS] = k->mapping_count;
    count[LITRYN_CONTENT_CHUNK_SUPPLIERS] = one->suppliers.length;
    DRIVE_TRY(litryn_driver_build_chunk(build, was->identity, count, was->prefix));
    for (size_t i = 1; i < was->identity_count; ++i)
    {
        DRIVE_TRY(litryn_driver_build_identity(build, was->identities[i - 1]));
    }
    for (size_t r = 0; r < was->read_count; ++r)
    {
        const litryn_driver_read *x = &was->reads[r];
        bool known = false;
        litryn_vector_clear(&d->read);
        DRIVE_TRY(read_value(q->semantics, drive_pages(d), x->name, &d->read, &known));
        DRIVE_TRY(litryn_driver_build_read(build, x->name, x->reader,
                                           d->read.length ? d->read.data : NULL, d->read.length));
    }
    *made = true;
    return LITRYN_OK;
}

/* Chunk `at` made again: taken as it was when none of its records reach
 * the edited bytes, which then moved none of them but in its suppliers' origins; else its
 * paragraph made from its fragments read now. A chunk a changed value reads (a number, a title)
 * is not made alone: its generated text is the typography's to make. */
static litryn_result make_one(drive *d, litryn_driver_build *build, size_t at, unsigned why,
                              bool *made)
{
    const litryn_content_drive_request *q = d->request;
    *made = false;
    if ((why != LITRYN_DRIVER_NAMED && why != LITRYN_DRIVER_READ) || at >= d->was->chunk_count)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
    }
    litryn_driver_chunk was;
    DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, at, &was));
    if (why == LITRYN_DRIVER_READ)
    {
        return make_entry(d, build, at, &was, made);
    }
    /* A chunk made again keeps its generated text: each value it read must read the same now (a
     * title a reference in the edited item's note shows, its heading in the item). */
    for (size_t k = 0; k < was.read_count; ++k)
    {
        bool known = false;
        litryn_vector_clear(&d->read);
        DRIVE_TRY(read_value(q->semantics, drive_pages(d), was.reads[k].name, &d->read, &known));
        if (!known || d->read.length != was.reads[k].length ||
            (d->read.length &&
             memcmp(d->read.data, was.values + was.reads[k].value, d->read.length)))
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
    }
    const litryn_text_chunk_place *place = &d->was->chunks[at];
    const litryn_text_chunk *c = place->chunk;
    const litryn_text_supplier *suppliers = d->was->suppliers + place->supplier;
    size_t count[LITRYN_DRIVER_SPACES];
    memcpy(count, was.count, sizeof(count));
    if (touches(d, c, suppliers))
    {
        if (!c->replayable || at >= d->was->paragraph_count)
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        DRIVE_TRY(chunk_fragments(d, c, suppliers));
        if (d->outcome != LITRYN_CONTENT_DRIVE_NONE)
        {
            return LITRYN_OK;
        }
        litryn_text_itemization *one = NULL;
        DRIVE_TRY(litryn_text_flow_paragraph(d->bounded, d->typography, q->source,
                                             d->fragments.data, d->ends.data, d->fragments.length,
                                             c->generated, q->reuse.locate, q->reuse.locate_user,
                                             d->chunk_allocator, &d->budget, &one));
        if (!one)
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        const made_chunk m = {.at = at, .one = one};
        const litryn_result held = litryn_vector_append(&d->made, &m, 1);
        if (held != LITRYN_OK)
        {
            litryn_text_itemization_destroy(one);
            return held;
        }
        /* The paragraph made, after the records of the empty paragraphs before it that its chunk
         * holds (a story's first): as many of them as before. */
        const litryn_text_chunk *k = ((const litryn_text_chunk_place *)one->chunks.data)[0].chunk;
        const litryn_text_paragraph *now = one->paragraphs.data;
        const litryn_text_paragraph *then = &d->was->paragraphs[at];
        if (!k->reaches || !k->byte_count || one->boundaries.length || one->objects.length ||
            one->math_bytes.length || now->kind != then->kind ||
            now->logical_start != then->logical_start - place->logical ||
            now->first_item != then->first_item - place->item ||
            now->first_mapping != then->first_mapping - place->mapping)
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
        }
        count[LITRYN_CONTENT_CHUNK_BYTES] = k->byte_count;
        count[LITRYN_CONTENT_CHUNK_ITEMS] = k->item_count;
        count[LITRYN_CONTENT_CHUNK_MAPPINGS] = k->mapping_count;
        count[LITRYN_CONTENT_CHUNK_SUPPLIERS] = one->suppliers.length;
    }
    DRIVE_TRY(litryn_driver_build_chunk(build, was.identity, count, was.prefix));
    DRIVE_TRY(litryn_driver_build_reads(build, d->last->chunks, at));
    *made = true;
    return LITRYN_OK;
}

/* Chunks [at, end) made again (litryn_driver_stage.make), each in its place (make_one): a run of
 * named chunks (a paragraph and its note's body after it) one by one. */
static litryn_result make_chunk(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    const size_t end = *to;
    (void)prefix;
    (void)bases;
    *made = true;
    for (size_t i = at; *made && i < end; ++i)
    {
        DRIVE_TRY(make_one(user, build, i, why, made));
    }
    return LITRYN_OK;
}

litryn_result litryn_content_item_nodes(const litryn_authored_result *authored,
                                        litryn_authored_handle item, litryn_vector *out)
{
    litryn_vector stack;
    litryn_result s = litryn_vector_init(&stack, out->allocator, sizeof(litryn_authored_handle),
                                         _Alignof(litryn_authored_handle));
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_vector_append(&stack, &item, 1);
    while (s == LITRYN_OK && stack.length)
    {
        const litryn_authored_handle node =
            ((const litryn_authored_handle *)stack.data)[--stack.length];
        const litryn_u64 identity = (litryn_u64)node.index + 1;
        litryn_authored_node_info info;
        s = litryn_authored_result_node(authored, node, &info);
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(out, &identity, 1);
        }
        for (size_t i = 0; s == LITRYN_OK && i < info.child_count; ++i)
        {
            litryn_authored_handle child;
            s = litryn_authored_result_child(authored, node, i, &child);
            s = s == LITRYN_OK ? litryn_vector_append(&stack, &child, 1) : s;
        }
        for (size_t i = 0; s == LITRYN_OK && i < info.entry_count; ++i)
        {
            litryn_authored_entry e;
            s = litryn_authored_result_entry(authored, node, i, &e);
            if (s == LITRYN_OK && litryn_authored_handle_is_valid(e.target))
            {
                s = litryn_vector_append(&stack, &e.target, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    return s;
}

/* The new itemization: chunk by chunk, the last one's records but for the chunks made again, each
 * at the bases the driver derived, its suppliers', boundaries' and paragraphs' numbers moved to
 * them and its source origins past the edit moved by it. */
/* The bases the driver derived for the chunks of the last itemization, in order: each the last
 * chunk's own, moved by what the chunks made again before it added in each numbering. The
 * sequence's chunk (litryn_driver_sequence_chunk) gives the same in logarithmic time; read in order
 * past every chunk, they cost a sum each. */
typedef struct shift
{
    size_t logical, item, mapping, supplier, next;
} shift;

/* Past chunk `i`: when it was made again, what it added since. Modular: exact either way. */
static void move_past(const drive *d, shift *s, size_t i)
{
    const made_chunk *made = d->made.data;
    if (s->next < d->made.length && made[s->next].at == i)
    {
        const litryn_text_chunk *now =
            ((const litryn_text_chunk_place *)made[s->next].one->chunks.data)[0].chunk;
        const litryn_text_chunk *was = d->was->chunks[i].chunk;
        s->logical += now->byte_count - was->byte_count;
        s->item += now->item_count - was->item_count;
        s->mapping += now->mapping_count - was->mapping_count;
        s->supplier += made[s->next].one->suppliers.length - was->supplier_count;
        ++s->next;
    }
}

static litryn_result assemble(drive *d, const litryn_driver_sequence *chunks,
                              litryn_text_itemization *r)
{
    const litryn_text_itemization_view *v = d->was;
    const size_t n = v->chunk_count;
    if (litryn_driver_sequence_count(chunks) != n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const made_chunk *made = d->made.data;
    const size_t m = d->made.length;
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(chunks, totals);
    shift past = {0};
#define TOTAL(k) totals[LITRYN_CONTENT_CHUNK_##k]
    litryn_edit_map *map = &d->result->map;
    DRIVE_TRY(state_source(d, map));
    /* Bytes: the last ones in runs between the paragraphs made again. */
    DRIVE_TRY(litryn_vector_reserve_exact(&r->bytes, TOTAL(BYTES)));
    size_t from = 0;
    for (size_t j = 0; j <= m; ++j)
    {
        const size_t at = j < m ? made[j].at : n;
        const size_t end = at < n ? v->chunks[at].logical : v->utf8_length;
        DRIVE_TRY(litryn_vector_append(&r->bytes, v->utf8 + v->chunks[from].logical,
                                       end - v->chunks[from].logical));
        if (j < m)
        {
            const litryn_text_chunk *k =
                ((const litryn_text_chunk_place *)made[j].one->chunks.data)[0].chunk;
            DRIVE_TRY(litryn_vector_append(&r->bytes, k->bytes, k->byte_count));
            from = at + 1;
        }
    }
    /* Paragraphs: the same records at their chunks' bases, a made one's counts its own. */
    DRIVE_TRY(litryn_vector_reserve_exact(&r->paragraphs, v->paragraph_count));
    DRIVE_TRY(litryn_vector_append(&r->paragraphs, v->paragraphs, v->paragraph_count));
    litryn_text_paragraph *paragraphs = r->paragraphs.data;
    for (size_t i = 0; i < v->paragraph_count; move_past(d, &past, i++))
    {
        /* A block picture's paragraph names no artwork (chunked_alone): its empty name, held by
         * the last itemization, is the static one, which no itemization's release can take. */
        paragraphs[i].object_resource = paragraphs[i].object ? "" : paragraphs[i].object_resource;
        /* Modular: exact either way. */
        paragraphs[i].logical_start += past.logical;
        paragraphs[i].first_item += past.item;
        paragraphs[i].first_mapping += past.mapping;
    }
    for (size_t j = 0; j < m; ++j)
    {
        const litryn_text_paragraph *one = made[j].one->paragraphs.data;
        litryn_text_paragraph *p = &paragraphs[made[j].at];
        p->logical_length = one->logical_length;
        p->item_count = one->item_count;
        p->mapping_count = one->mapping_count;
        p->malformed = one->malformed;
    }
    /* An empty body's marker, a place in the source: through the map. */
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        litryn_authored_origin *o = &paragraphs[i].marker_origin;
        if ((paragraphs[i].transient ||
             paragraphs[i].kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY) &&
            o->source_entry == 0 && !source_now(d, o->start, &o->start))
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK); /* Made again by the edit. */
        }
    }
    /* Boundaries, each its chunk's: at its chunk's base, its origin through the map. */
    DRIVE_TRY(litryn_vector_reserve_exact(&r->boundaries, v->boundary_count));
    DRIVE_TRY(litryn_vector_append(&r->boundaries, v->boundaries, v->boundary_count));
    litryn_text_boundary *boundaries = r->boundaries.data;
    past = (shift){0};
    size_t b = 0;
    for (size_t i = 0; i < n; move_past(d, &past, i++))
    {
        /* Those its last chunk held, before the next one's start: a made one holds none more. */
        const size_t end = i + 1 < n ? v->chunks[i + 1].logical : SIZE_MAX;
        for (; b < v->boundary_count && v->boundaries[b].logical_offset < end; ++b)
        {
            litryn_text_boundary *x = &boundaries[b];
            x->logical_offset += past.logical;
            if (x->owner.domain != LITRYN_FLOW_GENERATED && x->origin.source_entry == 0 &&
                !source_now(d, x->origin.start, &x->origin.start))
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK); /* Made again by the edit. */
            }
        }
    }
    /* Chunks, each held, and suppliers, a taken one's origins through the map. */
    DRIVE_TRY(litryn_vector_reserve_exact(&r->suppliers, TOTAL(SUPPLIERS)));
    DRIVE_TRY(litryn_vector_reserve_exact(&r->chunks, n));
    size_t j = 0;
    past = (shift){0};
    for (size_t i = 0; i < n; move_past(d, &past, i++))
    {
        const litryn_text_chunk_place *was = &v->chunks[i];
        const bool again = j < m && made[j].at == i;
        const litryn_text_chunk *k =
            again ? ((const litryn_text_chunk_place *)made[j].one->chunks.data)[0].chunk
                  : was->chunk;
        const size_t first = r->suppliers.length;
        if (again)
        {
            DRIVE_TRY(litryn_vector_append(&r->suppliers, made[j].one->suppliers.data,
                                           made[j].one->suppliers.length));
            ++j;
        }
        else if (k->supplier_count)
        {
            if (!k->reaches)
            {
                return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK); /* Its origins unknown. */
            }
            DRIVE_TRY(litryn_vector_append(&r->suppliers, v->suppliers + was->supplier,
                                           k->supplier_count));
            litryn_text_supplier *moved = (litryn_text_supplier *)r->suppliers.data + first;
            for (size_t s = 0; s < k->supplier_count; ++s)
            {
                if (k->reaches[s].mapped && positioned(&moved[s]) &&
                    !source_now(d, moved[s].origin_base, &moved[s].origin_base))
                {
                    return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
                }
            }
        }
        const litryn_text_chunk_place place = {.chunk = k,
                                               .logical = was->logical + past.logical,
                                               .item = was->item + past.item,
                                               .mapping = was->mapping + past.mapping,
                                               .supplier = first};
        if (first != was->supplier + past.supplier)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_text_chunk_hold(k);
        r->chunk_bytes += k->bytes_held;
        DRIVE_TRY(litryn_vector_append(&r->chunks, &place, 1));
    }
    /* The last bases, the driver's sums. */
    if (b != v->boundary_count || r->bytes.length != TOTAL(BYTES) ||
        v->item_count + past.item != TOTAL(ITEMS) ||
        v->mapping_count + past.mapping != TOTAL(MAPPINGS) ||
        r->suppliers.length != TOTAL(SUPPLIERS))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r->item_count = TOTAL(ITEMS);
    r->mapping_count = TOTAL(MAPPINGS);
    r->chunk_logical = r->bytes.length;
    for (size_t c = 0; c < m; ++c)
    {
        /* Each chunk made, a run in every numbering. */
        const size_t p = made[c].at;
        const litryn_text_chunk_place *old = &v->chunks[p];
        const litryn_text_chunk *k = ((const litryn_text_chunk_place *)r->chunks.data)[p].chunk;
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_LOGICAL, old->logical,
                                        old->logical + old->chunk->byte_count, k->byte_count));
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_ITEMS, old->item,
                                        old->item + old->chunk->item_count, k->item_count));
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_MAPPINGS, old->mapping,
                                        old->mapping + old->chunk->mapping_count,
                                        k->mapping_count));
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_SUPPLIERS, old->supplier,
                                        old->supplier + old->chunk->supplier_count,
                                        k->supplier_count));
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_CHUNKS, p, p + 1, 1));
    }
#undef TOTAL
    return LITRYN_OK;
}

/* Where chunk `j` of the last realization starts in each numbering, and with an item of the text
 * first in it, that item's occurrence, place among the text's items and first context: the
 * contexts each item appends follow the ones before it, its own first. Past the last chunk, the
 * counts. False when the chunk begins with no item. */
typedef struct old_base
{
    size_t logical, item, mapping, supplier, boundary, occurrence, context, edge;
} old_base;

/* What a run of walks made: the last realization's numbers it replaced, from (`from`, at its
 * chunk `from_chunk`) to its end (`to`, chunk `to_chunk`), and the result's that stand there, from
 * (`now`) to their end (`made`). */
typedef struct walk_run
{
    old_base from, to, now, made;
    size_t from_chunk, to_chunk;
} walk_run;

/* A walk of the story's text resumed where a chunk begins (resume_state), for the realization the
 * driver makes when an edit replaced items of the text by other items: one builder for every walk,
 * writing the result's records, and before each walk and after the last the last realization's
 * records of the chunks the driver takes, each number moved by what the walks made before them. */
typedef struct resumed
{
    drive *d;
    size_t taken_chunks; /* Chunks of the last realization taken (take_to). */
    builder b;
    litryn_content_realize_request request;
    /* The page table the walk's builder reads, recording nothing: the drive records every
     * chunk's page reads once it is done (record_page_reads). */
    litryn_semantic_pages quiet;
    litryn_content_assembly *assembly; /* The walk's, paused or done. */
    bool started, walking, refused, before_gap;
    size_t old; /* The last realization's chunks before it are in the result. */
    positions declared;
    size_t child;          /* With `walking`: the item of the text the walk paused before. */
    size_t gradients_from; /* The store's gradients where the walk began. */
    /* The text's children now and before the edit: a chunk of the last realization whose item
     * stands at `old_children` is a footnote's body, collected after the text. */
    size_t children, old_children;
    /* The footnotes whose marks the items the edit made hold, met by the walks in order and not
     * yet entered (`placed` once they are), and how many footnotes the walk's assembly met. */
    litryn_vector waiting;
    size_t placed, met_notes;
    litryn_vector notes; /* The footnotes whose bodies a walk enters. */
    size_t covered;      /* The splices whose items the walks made, the first ones. */
    size_t events;       /* The walk's events realized. */
    size_t read;
    size_t walks;
    litryn_vector met;
    /* What each run of walks made, each walk of a run going on from the last (walk_run). */
    litryn_vector runs;
} resumed;

/* The run of walks going on. */
static walk_run *current_run(resumed *rd)
{
    return (walk_run *)rd->runs.data + rd->runs.length - 1;
}

/* A run of walks begun. */
static litryn_result begin_run(resumed *rd)
{
    const walk_run run = {0};
    return litryn_vector_append(&rd->runs, &run, 1);
}

static bool old_base_of(const drive *d, size_t j, old_base *out)
{
    const litryn_text_itemization_view *v = d->was;
    size_t contexts = 0;
    const litryn_typography_context *cs =
        litryn_typography_store_contexts(d->last->store, &contexts);
    if (j >= v->chunk_count)
    {
        *out = (old_base){.logical = v->utf8_length,
                          .item = v->item_count,
                          .mapping = v->mapping_count,
                          .supplier = v->supplier_count,
                          .boundary = v->boundary_count,
                          .occurrence = d->last->occurrence_count,
                          .context = contexts,
                          .edge = SIZE_MAX};
        return true;
    }
    const litryn_text_chunk_place *p = &v->chunks[j];
    litryn_driver_chunk chunk;
    if (litryn_driver_sequence_chunk(d->last->chunks, j, &chunk) != LITRYN_OK)
    {
        return false;
    }
    *out = (old_base){.logical = p->logical,
                      .item = p->item,
                      .mapping = p->mapping,
                      .supplier = p->supplier,
                      .boundary = chunk.base[LITRYN_CONTENT_CHUNK_BOUNDARIES]};
    if (!j)
    {
        /* Entering the story can establish a scope boundary. The first
         * chunk counts it, but a resumed walk starts after that entry. */
        const void *prefix = litryn_driver_sequence_prefix(d->last->chunks);
        if (!prefix)
        {
            return false;
        }
        resume_state initial;
        memcpy(&initial, prefix, sizeof(initial));
        out->boundary = initial.initial_boundaries;
    }
    size_t o = SIZE_MAX;
    for (size_t k = 0; o == SIZE_MAX && k < p->chunk->supplier_count; ++k)
    {
        const litryn_flow_owner *t = &v->suppliers[p->supplier + k].owner;
        if ((t->domain == LITRYN_FLOW_AUTHORED || t->domain == LITRYN_FLOW_GENERATED) &&
            t->occurrence && t->occurrence < d->last->occurrence_count)
        {
            o = t->occurrence;
        }
    }
    if (o == SIZE_MAX)
    {
        o = paragraph_occurrence(v->paragraphs, v->paragraph_count, j);
        if (!o || o >= d->last->occurrence_count)
        {
            return false;
        }
    }
    /* Each occurrence's parent comes before it. */
    while (last_occurrence(d, o)->parent != 0)
    {
        const size_t parent = last_occurrence(d, o)->parent;
        if (parent == SIZE_MAX || parent >= o)
        {
            return false;
        }
        o = parent;
    }
    const litryn_content_occurrence *item = last_occurrence(d, o);
    const size_t c =
        j ? chunk.base[LITRYN_CONTENT_CHUNK_CONTEXTS] : last_occurrence(d, 0)->context + 1;
    if (!c || c > contexts || item->context >= contexts ||
        (item->context >= c && (item->context != c || cs[c].identity.occurrence != o)) ||
        (cs[c - 1].identity.occurrence >= o && cs[c - 1].identity.occurrence != SIZE_MAX))
    {
        return false;
    }
    out->occurrence = o;
    out->context = c;
    out->edge = item->edge;
    return true;
}

/* What the walks made before a taken run moved: its occurrences from `occurrence` on, its
 * contexts from `context` on, and its items' places among the text's. */
typedef struct moving
{
    size_t occurrence, occurrences, context, contexts, edges;
} moving;

static size_t moved_occurrence(const moving *m, size_t o)
{
    return o != SIZE_MAX && o >= m->occurrence ? o + m->occurrences : o; /* Modular. */
}

static size_t moved_context(const moving *m, size_t c)
{
    return c != LITRYN_TYPOGRAPHY_NONE && c >= m->context ? c + m->contexts : c; /* Modular. */
}

/* A paragraph block naming a context a taken run's contexts move: not moved with it. */
static bool names_context(const moving *m, const litryn_publishing_paragraph *p)
{
    return m->contexts && p &&
           ((p->drop_cap_context && p->drop_cap_context >= m->context) ||
            (p->first_line_context && p->first_line_context >= m->context));
}

/* A source position of a taken record, moved past the edit; false inside it. */
static bool moved_source(const drive *d, size_t *at)
{
    return source_now(d, *at, at);
}

/* How many boxes, tables and gradients the last realization held before its chunk `j`: what the
 * value the chunk before it handed on states (the sequence's first for the first), the store's
 * counts at the text's end. False where no walk resumes. */
static bool numbered_at(const drive *d, size_t j, litryn_typography_numbered *out)
{
    if (j >= d->was->chunk_count)
    {
        *out = litryn_typography_store_numbered(d->last->store);
        return true;
    }
    const void *handed = litryn_driver_sequence_prefix(d->last->chunks);
    litryn_driver_chunk before;
    if (j > 0)
    {
        if (litryn_driver_sequence_chunk(d->last->chunks, j - 1, &before) != LITRYN_OK)
        {
            return false;
        }
        handed = before.prefix;
    }
    resume_state s;
    if (!handed)
    {
        return false;
    }
    memcpy(&s, handed, sizeof(s));
    *out = s.numbered;
    return s.resumable != 0;
}

/* The inline objects of `v` from logical byte `from` to `to`, appended to `r`'s, each moved by
 * `logical` (modular) and its notation and artwork name copied: an object's record is its
 * chunk's. */
static litryn_result take_objects(litryn_text_itemization *r, const litryn_text_itemization_view *v,
                                  size_t from, size_t to, size_t logical)
{
    for (size_t i = litryn_text_object_from(v, from);
         i < v->object_count && v->objects[i].logical_start < to; ++i)
    {
        litryn_text_object x = v->objects[i];
        x.logical_start += logical;
        DRIVE_TRY(litryn_held_names_copy(&r->names, x.artwork ? x.resource : NULL, &x.resource));
        if (x.math)
        {
            const size_t start = r->math_bytes.length;
            DRIVE_TRY(litryn_vector_append(&r->math_bytes, v->math_bytes + x.math_start,
                                           x.math_length + x.math_family_length));
            x.math_start = start;
        }
        DRIVE_TRY(litryn_vector_append(&r->objects, &x, 1));
    }
    return LITRYN_OK;
}

/* Take chunks [rd->old, at) through the exact boundary count at the
 * driver's cut. Multiple consecutive cuts can have the same logical byte. */
static litryn_result take_to(resumed *rd, size_t at)
{
    drive *d = rd->d;
    builder *b = &rd->b;
    const litryn_text_itemization_view *v = d->was;
    old_base from = {0};
    old_base to;
    if ((rd->old && !old_base_of(d, rd->old, &from)) || !old_base_of(d, at, &to) || at < rd->old ||
        to.occurrence < from.occurrence || to.context < from.context ||
        to.boundary < from.boundary || to.boundary > v->boundary_count)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    litryn_text_itemization *r = b->flow.result;
    litryn_typography_store *store = b->typography.result->store;
    /* The result's numbered records are the last one's before chunk `rd->old`: the root's, or
     * those a walk paused with as many of as the last one had there. */
    const litryn_typography_numbered taken_from = litryn_typography_store_numbered(store);
    litryn_typography_numbered taken_to;
    if (!numbered_at(d, at, &taken_to) ||
        litryn_typography_store_take(store, d->last->store, &taken_from, &taken_to) != LITRYN_OK)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    litryn_vector *occurrences = &d->result->occurrences;
    const moving m = {.occurrence = from.occurrence,
                      .occurrences = occurrences->length - from.occurrence,
                      .context = from.context,
                      .contexts = store->contexts.length - from.context,
                      .edges = rd->old ? rd->child - from.edge : 0};
    /* Modular: exact either way. */
    const size_t logical = r->bytes.length - from.logical;
    const size_t items = r->item_count - from.item;
    const size_t mappings = r->mapping_count - from.mapping;
    /* Contexts. */
    size_t count = 0;
    const litryn_typography_context *cs = litryn_typography_store_contexts(d->last->store, &count);
    DRIVE_TRY(litryn_vector_reserve(&store->contexts,
                                    store->contexts.length + to.context - from.context));
    for (size_t c = from.context; c < to.context; ++c)
    {
        litryn_typography_context x = cs[c];
        if (x.note || names_context(&m, x.paragraph_defaults))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        litryn_typography_context_hold(&x);
        x.parent = moved_context(&m, x.parent);
        x.paragraph_scope = moved_context(&m, x.paragraph_scope);
        x.first_line = x.first_line ? 1 + moved_context(&m, x.first_line - 1) : 0;
        x.identity.occurrence = moved_occurrence(&m, x.identity.occurrence);
        DRIVE_TRY(litryn_vector_append(&store->contexts, &x, 1));
    }
    /* Occurrences, and their chunks' nodes, which no walk reads. */
    DRIVE_TRY(
        litryn_vector_reserve(occurrences, occurrences->length + to.occurrence - from.occurrence));
    static const litryn_u64 no_node = 0;
    for (size_t o = from.occurrence; o < to.occurrence; ++o)
    {
        litryn_content_occurrence x = *last_occurrence(d, o);
        if (x.note_mark)
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        x.owner.occurrence = moved_occurrence(&m, x.owner.occurrence);
        x.edge = x.parent == 0 ? x.edge + m.edges : x.edge; /* Modular. */
        x.parent = moved_occurrence(&m, x.parent);
        x.context = moved_context(&m, x.context);
        DRIVE_TRY(litryn_vector_append(occurrences, &x, 1));
        DRIVE_TRY(litryn_vector_append(&b->identities, &no_node, 1));
    }
    /* Bytes, paragraphs, boundaries, suppliers and chunks. */
    if (to.logical > from.logical)
    {
        DRIVE_TRY(
            litryn_vector_append(&r->bytes, v->utf8 + from.logical, to.logical - from.logical));
    }
    DRIVE_TRY(take_objects(r, v, from.logical, to.logical, logical));
    const size_t paragraphs = at < v->paragraph_count ? at : v->paragraph_count;
    for (size_t i = rd->old; i < paragraphs; ++i)
    {
        litryn_text_paragraph x = v->paragraphs[i];
        litryn_authored_origin *o = &x.marker_origin;
        if (names_context(&m, x.paragraph_defaults) ||
            ((x.transient || x.kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY) &&
             o->source_entry == 0 && !moved_source(d, &o->start)))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        x.identity.occurrence = moved_occurrence(&m, x.identity.occurrence);
        x.context = moved_context(&m, x.context);
        x.object_resource = x.object ? "" : x.object_resource; /* As assemble's. */
        x.logical_start += logical;
        x.first_item += items;
        x.first_mapping += mappings;
        DRIVE_TRY(litryn_vector_append(&r->paragraphs, &x, 1));
        /* Held as a paragraph the flow makes holds its block, released as that one is. */
        litryn_typography_paragraph_hold(x.paragraph_defaults);
    }
    for (size_t i = from.boundary; i < to.boundary; ++i)
    {
        litryn_text_boundary x = v->boundaries[i];
        if (x.owner.domain != LITRYN_FLOW_GENERATED && x.origin.source_entry == 0 &&
            !moved_source(d, &x.origin.start))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        x.owner.occurrence = moved_occurrence(&m, x.owner.occurrence);
        x.logical_offset += logical;
        DRIVE_TRY(litryn_vector_append(&r->boundaries, &x, 1));
    }
    const size_t taken = (at < v->chunk_count ? at : v->chunk_count) - rd->old;
    rd->taken_chunks += taken;
    d->result->work.copied +=
        taken + (to.occurrence - from.occurrence) + (to.context - from.context);
    for (size_t i = rd->old; i < at && i < v->chunk_count; ++i)
    {
        const litryn_text_chunk_place *was = &v->chunks[i];
        const litryn_text_chunk *k = was->chunk;
        if (k->supplier_count && !k->reaches)
        {
            rd->refused = true; /* Its origins unknown. */
            return LITRYN_OK;
        }
        const size_t first = r->suppliers.length;
        for (size_t s = 0; s < k->supplier_count; ++s)
        {
            litryn_text_supplier x = v->suppliers[was->supplier + s];
            if (k->reaches[s].mapped && positioned(&x) && !moved_source(d, &x.origin_base))
            {
                rd->refused = true;
                return LITRYN_OK;
            }
            x.owner.occurrence = moved_occurrence(&m, x.owner.occurrence);
            x.context = moved_context(&m, x.context);
            DRIVE_TRY(litryn_vector_append(&r->suppliers, &x, 1));
        }
        const litryn_text_chunk_place place = {.chunk = k,
                                               .logical = was->logical + logical,
                                               .item = was->item + items,
                                               .mapping = was->mapping + mappings,
                                               .supplier = first};
        DRIVE_TRY(litryn_vector_append(&r->chunks, &place, 1));
        litryn_text_chunk_hold(k);
        r->chunk_bytes += k->bytes_held;
    }
    r->item_count += to.item - from.item;
    r->mapping_count += to.mapping - from.mapping;
    r->chunk_logical = r->bytes.length;
    rd->old = at;
    rd->declared = at ? positions_now(b) : (positions){0};
    return LITRYN_OK;
}

/* Whether the builder refused what it walked, or met what no chunk alone may hold. */
static bool walk_refused(const builder *b)
{
    return b->report.outcome != LITRYN_CONTENT_REALIZED ||
           b->typography.resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED ||
           b->flow.report.outcome != LITRYN_TEXT_ITEMIZED || b->undeclared;
}

#define WALK_TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
        if (walk_refused(&rd->b)) \
        { \
            rd->refused = true; \
            return LITRYN_OK; \
        } \
    } while (0)

/* The one builder, on a store reading the last one's records (litryn_typography_store_derive),
 * its root's configuration read as a full realization reads it. */
static litryn_result start(resumed *rd)
{
    drive *d = rd->d;
    const litryn_content_drive_request *q = d->request;
    builder *b = &rd->b;
    const litryn_allocator bounded = d->bounded;
    rd->request = (litryn_content_realize_request){.identity = q->identity,
                                                   .baseline = q->baseline,
                                                   .document = q->document,
                                                   .limits = q->limits,
                                                   .text = q->reuse};
    rd->request.text.chunks = d->chunk_allocator;
    *b = (builder){
        .request = &rd->request,
        .result = d->result,
        .type_request = {.baseline = q->baseline},
        .configuration = litryn_authored_handle_null(),
        .root = litryn_authored_handle_null(),
        .generated_row = SIZE_MAX,
        .report = {.work = {.flow = d->budget}},
    };
    rd->started = true;
#define INIT(vector, type) \
    DRIVE_TRY(litryn_vector_init(&b->vector, bounded, sizeof(type), _Alignof(type)))
    INIT(identities, litryn_u64);
    INIT(reads, chunk_read);
    INIT(read_bytes, unsigned char);
    INIT(handed, pause_point);
    INIT(bindings, litryn_content_binding);
    INIT(stack, frame);
    INIT(bodies, open_body);
#undef INIT
    WALK_TRY(bindings(b));
    if (b->type_request.pages)
    {
        rd->quiet = *b->type_request.pages;
        rd->quiet.reads = NULL;
        b->type_request.pages = &rd->quiet;
    }
    b->typography.resolution.subject = litryn_authored_handle_null();
    b->typography.resolution.property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    b->typography.request = &b->type_request;
    b->typography.budget = &b->report.work.flow;
    b->typography.root_content = litryn_authored_handle_null();
    b->typography.configuration = litryn_authored_handle_null();
    litryn_typography_store *store = NULL;
    DRIVE_TRY(litryn_typography_store_derive(d->last->store, 0, &store));
    DRIVE_TRY(litryn_typography_build_init_on(&b->typography, bounded, d->chunk_allocator, store));
    d->result->typography = b->typography.result;
    WALK_TRY(litryn_typography_build_root(&b->typography));
    b->root = b->typography.root_content;
    b->configuration = b->typography.configuration;
    b->typography.root_content = litryn_authored_handle_null();
    b->flow.source = b->type_request.source;
    b->flow.budget = &b->report.work.flow;
    DRIVE_TRY(litryn_text_flow_init(&b->flow, bounded, b->typography.result));
    d->result->items = b->flow.result;
    b->flow.previous = q->reuse.previous;
    b->flow.locate = q->reuse.locate;
    b->flow.locate_user = q->reuse.locate_user;
    DRIVE_TRY(litryn_text_itemization_lasting(b->flow.result, d->chunk_allocator));
    litryn_authored_node_info text;
    DRIVE_TRY(litryn_authored_result_node(q->authored, q->text, &text));
    rd->children = text.child_count;
    /* Modular: exact either way. */
    rd->old_children = text.child_count;
    for (size_t k = 0; k < d->splice_count; ++k)
    {
        rd->old_children -= d->splices[k].made - d->splices[k].was;
    }
    return LITRYN_OK;
}

/* A walk resumed before item `child` of the text, chunk `at`'s, from what chunk `at - 1` handed
 * on: the chunks before it taken first. */
static litryn_result fresh(resumed *rd, size_t at, const resume_state *s, size_t child)
{
    builder *b = &rd->b;
    DRIVE_TRY(take_to(rd, at));
    const litryn_content_occurrence *story = story_of(b);
    const litryn_typography_context *text =
        story ? litryn_typography_context_at(b->typography.result, story->context) : NULL;
    const litryn_typography_numbered numbered =
        litryn_typography_store_numbered(b->typography.result->store);
    if (rd->refused || !text || s->paragraph_scope != text->paragraph_scope ||
        memcmp(&numbered, &s->numbered, sizeof(numbered)))
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    litryn_text_flow_builder *f = &b->flow;
    f->paragraph = SIZE_MAX;
    f->pending = 0;
    f->group = SIZE_MAX;
    f->lead = f->deferring = f->keepable = f->replayable = false;
    litryn_vector_clear(&f->log);
    litryn_vector_clear(&f->ends);
    litryn_vector_clear(&f->generated);
    f->heading_level = 0;
    f->heading_first = 0;
    f->flow_owner = litryn_authored_handle_null();
    f->identity = (litryn_flow_owner){.domain = LITRYN_FLOW_MIXED};
    f->flow_context = story->context;
    f->paragraph_scope = text->paragraph_scope;
    litryn_typography_paragraph_hold(text->paragraph_defaults);
    if (f->paragraph_defaults)
    {
        litryn_typography_paragraph_release(b->typography.result, f->paragraph_defaults);
    }
    f->paragraph_defaults = text->paragraph_defaults;
    f->paragraph_composition = text->paragraph_composition;
    f->lone_placement = text->lone_placement;
    f->separated = s->separated;
    f->leading = s->leading;
    f->after_break = s->after_break;
    f->after_tab = s->after_tab;
    f->after_fixed = s->after_fixed;
    f->fixed_space = s->fixed_space;
    f->list_marker = s->list_marker;
    f->generated_cr = s->generated_cr;
    f->pending_break = s->pending_break;
    f->taken_break = s->taken_break;
    f->generated_lines = s->generated_lines;
    litryn_vector_clear(&b->bodies);
    if (s->story_body)
    {
        const open_body body = {.owner = story->owner,
                                .node = story->authored,
                                .context = story->context,
                                .depth = 1,
                                .story = true};
        DRIVE_TRY(litryn_vector_append(&b->bodies, &body, 1));
    }
    b->late.pending = false;
    b->generated_row = SIZE_MAX;
    b->notes = s->collected;
    b->typography.note_collected = false;
    b->typography.note_key = 0;
    litryn_vector_clear(&b->handed);
    b->handed_base = f->result->chunks.length;
    litryn_content_assembly_destroy(rd->assembly);
    rd->assembly = NULL;
    rd->events = 0;
    rd->walking = true;
    rd->before_gap = s->before_gap;
    rd->child = child;
    rd->gradients_from = s->numbered.gradients;
    return LITRYN_OK;
}

/* The walk on to the text's item `pause` (SIZE_MAX: its end). */
static litryn_result walk_on(resumed *rd, size_t pause)
{
    drive *d = rd->d;
    const litryn_content_drive_request *q = d->request;
    builder *b = &rd->b;
    /* The splices whose items it makes, from the item it resumes before on: one it passed, made by
     * no walk, leaves the realization to be made whole. */
    const size_t end = pause == SIZE_MAX ? rd->children : pause;
    const splice_now *now = d->now.data;
    for (; rd->covered < d->splice_count &&
           now[rd->covered].item + d->splices[rd->covered].made <= end;
         ++rd->covered)
    {
        if (now[rd->covered].item < rd->child)
        {
            rd->refused = true;
            return LITRYN_OK;
        }
    }
    if (!rd->assembly)
    {
        const litryn_assembly_request ar = {.document = *q->document,
                                            .revision = q->revision,
                                            .source_length = q->source_length,
                                            .identity = q->identity,
                                            .calls = q->calls,
                                            .limits = q->limits,
                                            .resume = true,
                                            .resume_gap = rd->before_gap,
                                            .resume_child = rd->child,
                                            .resume_occurrence = d->result->occurrences.length,
                                            .pause = pause};
        DRIVE_TRY(litryn_content_assembly_create(d->bounded, &ar, &rd->assembly));
        rd->met_notes = 0;
    }
    else
    {
        DRIVE_TRY(litryn_content_assembly_pause_at(rd->assembly, pause));
    }
    litryn_assembly_report report;
    DRIVE_TRY(litryn_content_assembly_next(rd->assembly, &report));
    const bool paused = litryn_content_assembly_paused(rd->assembly);
    const size_t footnotes = litryn_content_assembly_footnotes(rd->assembly);
    if ((report.outcome != LITRYN_ASSEMBLY_COMPLETE &&
         !(report.outcome == LITRYN_ASSEMBLY_READY && paused)) ||
        litryn_content_assembly_notes(rd->assembly) != footnotes || paused != (pause != SIZE_MAX) ||
        (footnotes && !paused && d->last->collected))
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    /* The footnotes whose marks the items the edit made hold wait for their bodies, entered after
     * the text in place of the bodies of those they replace (walk_chunks); another's body is the
     * last one's. A walk to the text's end entered the bodies of those it met itself. */
    for (size_t k = rd->met_notes; k < footnotes; ++k)
    {
        litryn_authored_handle node;
        size_t child = SIZE_MAX;
        if (!litryn_content_assembly_footnote(rd->assembly, k, &node, &child))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        if (paused && item_made(d, child))
        {
            DRIVE_TRY(litryn_vector_append(&rd->waiting, &node, 1));
        }
    }
    rd->met_notes = footnotes;
    rd->request.assembly = rd->assembly;
    const size_t count = litryn_content_assembly_event_count(rd->assembly);
    rd->before_gap = false;
    if (paused && pause < rd->children)
    {
        for (size_t i = count; i > rd->events; --i)
        {
            litryn_assembly_event e;
            DRIVE_TRY(litryn_content_assembly_event(rd->assembly, i - 1, &e));
            if (e.parent ||
                (e.kind != LITRYN_ASSEMBLY_SPACE && e.kind != LITRYN_ASSEMBLY_SEPARATOR))
            {
                break;
            }
            if (e.gap_first)
            {
                WALK_TRY(walk_events(b, rd->events, i - 1, 0));
                rd->events = i - 1;
                WALK_TRY(end_bodies(b, 2));
                if (resume_here(b).resumable)
                {
                    rd->before_gap = true;
                    return LITRYN_OK;
                }
                break;
            }
        }
    }
    WALK_TRY(walk_events(b, rd->events, count, 0));
    rd->events = count;
    if (!paused)
    {
        WALK_TRY(walk_end(b));
    }
    else
    {
        /* Where the next item's event would close what the items before left open. */
        WALK_TRY(end_bodies(b, 2));
    }
    return LITRYN_OK;
}

/* The result's counts in each numbering, its chunks' as a base (old_base). */
static old_base new_base(const resumed *rd)
{
    const litryn_text_itemization *r = rd->b.flow.result;
    return (old_base){.logical = r->bytes.length,
                      .item = r->item_count,
                      .mapping = r->mapping_count,
                      .supplier = r->suppliers.length,
                      .boundary = r->boundaries.length,
                      .occurrence = rd->d->result->occurrences.length,
                      .context = rd->b.typography.result->store->contexts.length,
                      .edge = r->chunks.length};
}

/* Whether chunk `at` of the last realization begins where a walk resumes: what the one before it
 * handed on. */
static bool resumes_at(const drive *d, size_t at)
{
    litryn_driver_chunk before;
    resume_state s;
    if (at == 0 || litryn_driver_sequence_chunk(d->last->chunks, at - 1, &before) != LITRYN_OK ||
        !before.prefix)
    {
        return false;
    }
    memcpy(&s, before.prefix, sizeof(s));
    return s.resumable;
}

/* Last chunks [at, *end) made again by walking the text (litryn_driver_stage.make): the items
 * a splice replaced, or one chunk whose read or handed value changed, from the walk paused at
 * its start or one resumed there; on to the next chunk of the last that begins where a walk
 * resumes with an item no splice replaced, its item's, or to the text's end. */
/* The walk's chunks from `made_from` on declared to the build, each handing on what was met where
 * the next began, those before `at` (walked again from `from`) the driver's already; it ends
 * before the last realization's chunk `to`, handed `here` (NULL: at the text's end), before the
 * text's item `child`. */
static litryn_result walked(resumed *rd, litryn_driver_build *build, size_t at, size_t from,
                            size_t to, size_t made_from, const resume_state *here, size_t child,
                            size_t *end, bool *made)
{
    drive *d = rd->d;
    builder *b = &rd->b;
    const litryn_text_itemization *r = b->flow.result;
    const litryn_text_chunk_place *places = r->chunks.data;
    const pause_point none = {0};
    pause_point finish = {.at = positions_now(b)};
    if (here)
    {
        finish.state = *here;
    }
    for (size_t k = made_from; k < r->chunks.length; ++k)
    {
        const size_t h = k + 1 - b->handed_base;
        const pause_point *cut = k + 1 == r->chunks.length ? &finish
                                 : h < b->handed.length    ? (const pause_point *)b->handed.data + h
                                                           : &none;
        /* One before `at`, made again as it was, is the driver's already. */
        const bool again = k < made_from + (at - from);
        litryn_driver_chunk was;
        if (again && (litryn_driver_sequence_chunk(d->last->chunks, from + (k - made_from), &was) !=
                          LITRYN_OK ||
                      was.count[LITRYN_CONTENT_CHUNK_BYTES] != places[k].chunk->byte_count ||
                      was.count[LITRYN_CONTENT_CHUNK_ITEMS] != places[k].chunk->item_count ||
                      was.count[LITRYN_CONTENT_CHUNK_MAPPINGS] != places[k].chunk->mapping_count ||
                      was.count[LITRYN_CONTENT_CHUNK_SUPPLIERS] != places[k].chunk->supplier_count))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        const positions before = rd->declared;
        bool declared = false;
        DRIVE_TRY(declare_chunk(b, again ? NULL : build, k, cut, &rd->met, &rd->declared, &rd->read,
                                &declared));
        /* A replayed prefix keeps its old chunk in the driver. Its counts
         * must still name the same cuts in the records we just rebuilt. */
        if (!declared || (again && (rd->declared.boundaries - before.boundaries !=
                                        was.count[LITRYN_CONTENT_CHUNK_BOUNDARIES] ||
                                    rd->declared.contexts - before.contexts !=
                                        was.count[LITRYN_CONTENT_CHUNK_CONTEXTS])))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        DRIVE_TRY(litryn_vector_append(&d->result->made, &k, 1));
    }
    ++rd->walks;
    walk_run *run = current_run(rd);
    run->to_chunk = to;
    run->made = new_base(rd);
    if (!old_base_of(d, to, &run->to))
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    *end = to;
    rd->old = to;
    rd->walking = here != NULL;
    rd->child = child;
    *made = true;
    return LITRYN_OK;
}

/* Whether chunk `j` of the last realization begins with an item of the text a splice replaced. */
static bool replaced_chunk(const drive *d, size_t j)
{
    old_base ob;
    size_t now;
    return old_base_of(d, j, &ob) && ob.edge != SIZE_MAX && !item_now(d, ob.edge, &now);
}

/* Whether chunk `j` of the last realization is a footnote's body, collected after the text. */
static bool body_chunk(const resumed *rd, size_t j)
{
    old_base ob;
    return j + 1 < rd->d->was->chunk_count && old_base_of(rd->d, j, &ob) &&
           ob.edge == rd->old_children;
}

/* Whether the authored update replaced the node a chunk is made from. */
static bool replaced_identity(const drive *d, litryn_u64 identity)
{
    for (size_t i = 0; i < d->request->replaced_count; ++i)
    {
        if (d->request->replaced[i] == identity)
        {
            return true;
        }
    }
    return false;
}

/* The bodies of `notes` (`count` footnotes, in order), entered after the text as a full walk enters
 * them; `last`: the text's last, its walk ended. */
static litryn_result walk_bodies(resumed *rd, const litryn_authored_handle *notes, size_t count,
                                 bool last)
{
    drive *d = rd->d;
    const litryn_content_drive_request *q = d->request;
    builder *b = &rd->b;
    litryn_content_assembly_destroy(rd->assembly);
    rd->assembly = NULL;
    rd->events = 0;
    const litryn_assembly_request ar = {.document = *q->document,
                                        .revision = q->revision,
                                        .source_length = q->source_length,
                                        .identity = q->identity,
                                        .calls = q->calls,
                                        .limits = q->limits,
                                        .resume = true,
                                        .resume_child = rd->children,
                                        .resume_occurrence = d->result->occurrences.length,
                                        .pause = SIZE_MAX,
                                        .footnotes = notes,
                                        .footnote_count = count};
    DRIVE_TRY(litryn_content_assembly_create(d->bounded, &ar, &rd->assembly));
    litryn_assembly_report report;
    DRIVE_TRY(litryn_content_assembly_next(rd->assembly, &report));
    if (report.outcome != LITRYN_ASSEMBLY_COMPLETE ||
        litryn_content_assembly_notes(rd->assembly) != count)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    rd->request.assembly = rd->assembly;
    const size_t events = litryn_content_assembly_event_count(rd->assembly);
    WALK_TRY(walk_events(b, 0, events, 0));
    rd->events = events;
    if (last)
    {
        WALK_TRY(walk_end(b));
    }
    else
    {
        /* Where the next body's event would close what this one left open. */
        WALK_TRY(end_bodies(b, 2));
        WALK_TRY(before_body(b));
    }
    return LITRYN_OK;
}

/* The note whose body chunk `j` of the last realization is, by its handle now, and its entry in the
 * semantic index, which holds the notes in the order of their marks; false for one the update
 * replaced, *entry NULL where none is known. */
static bool body_note(const resumed *rd, size_t j, litryn_authored_handle *node,
                      const litryn_semantic_entry **entry)
{
    const drive *d = rd->d;
    litryn_driver_chunk c;
    *entry = NULL;
    if (litryn_driver_sequence_chunk(d->last->chunks, j, &c) != LITRYN_OK || !c.identity ||
        c.identity - 1 > UINT32_MAX)
    {
        return true;
    }
    if (replaced_identity(d, c.identity))
    {
        return false;
    }
    *node = (litryn_authored_handle){.index = (litryn_u32)(c.identity - 1)};
    *entry = d->request->semantics ? litryn_semantic_find_node(d->request->semantics, *node) : NULL;
    return true;
}

/* The waiting footnote `k`'s entry (resumed.waiting). */
static const litryn_semantic_entry *waiting_entry(const resumed *rd, size_t k)
{
    const litryn_semantic_index *index = rd->d->request->semantics;
    return index ? litryn_semantic_find_node(index,
                                             ((const litryn_authored_handle *)rd->waiting.data)[k])
                 : NULL;
}

/* Chunks of footnotes' bodies, collected after the text, from chunk `at` of the last realization
 * on made again (walk_chunks): a walk resumed after the text's last item entering the bodies of
 * the notes of those chunks the update kept and, in order of their marks, of the notes the items
 * it made hold that stand before the next kept body's; its own body for each note, whose number is
 * a read of the semantic index. */
static litryn_result walk_body(resumed *rd, litryn_driver_build *build, size_t at, size_t *end,
                               unsigned why, const void *prefix, bool *made)
{
    drive *d = rd->d;
    builder *b = &rd->b;
    const size_t n = d->was->chunk_count;
    size_t from = at;
    const bool continued = rd->walking && rd->old == at;
    if (!continued)
    {
        resume_state s;
        memcpy(&s, prefix, sizeof(s));
        while (!s.resumable && from > rd->old && body_chunk(rd, from - 1))
        {
            litryn_driver_chunk before;
            --from;
            DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, from - 1, &before));
            if (!before.prefix)
            {
                return LITRYN_OK;
            }
            memcpy(&s, before.prefix, sizeof(s));
        }
        if (!s.resumable || !s.collected)
        {
            return LITRYN_OK;
        }
        DRIVE_TRY(fresh(rd, from, &s, rd->children));
        if (rd->refused)
        {
            return LITRYN_OK;
        }
    }
    size_t to = why == LITRYN_DRIVER_NAMED ? *end : at + 1;
    while (to + 1 < n && !resumes_at(d, to))
    {
        ++to;
    }
    const bool last = to + 1 >= n;
    to = last ? n : to;
    /* The notes, each once (a body of more than one paragraph is as many chunks), the waiting
     * ones merged by the order of their marks; none placed before a kept body whose mark follows
     * theirs. */
    litryn_vector_clear(&rd->notes);
    const litryn_authored_handle *waiting = rd->waiting.data;
    litryn_authored_handle node;
    const litryn_semantic_entry *entry;
    if (rd->placed < rd->waiting.length && from > 0 && body_chunk(rd, from - 1) &&
        body_note(rd, from - 1, &node, &entry) &&
        (!entry || !waiting_entry(rd, rd->placed) || waiting_entry(rd, rd->placed) < entry))
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    /* The chunks made and, past them, the next kept body, before which the waiting go. */
    litryn_u64 previous = 0;
    for (size_t j = from; j <= to && j < n && body_chunk(rd, j); ++j)
    {
        litryn_driver_chunk c;
        DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, j, &c));
        if (c.identity == previous)
        {
            continue;
        }
        previous = c.identity;
        if (!body_note(rd, j, &node, &entry))
        {
            continue;
        }
        if (!entry)
        {
            rd->refused = true;
            return LITRYN_OK;
        }
        while (rd->placed < rd->waiting.length && waiting_entry(rd, rd->placed) &&
               waiting_entry(rd, rd->placed) < entry)
        {
            DRIVE_TRY(litryn_vector_append(&rd->notes, &waiting[rd->placed++], 1));
        }
        if (j < to)
        {
            DRIVE_TRY(litryn_vector_append(&rd->notes, &node, 1));
        }
    }
    while (last && rd->placed < rd->waiting.length)
    {
        DRIVE_TRY(litryn_vector_append(&rd->notes, &waiting[rd->placed++], 1));
    }
    const size_t made_from = b->flow.result->chunks.length;
    if (!continued)
    {
        DRIVE_TRY(begin_run(rd));
        walk_run *run = current_run(rd);
        run->from_chunk = from;
        run->now = new_base(rd);
        if (!old_base_of(d, from, &run->from))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
    }
    DRIVE_TRY(walk_bodies(rd, rd->notes.data, rd->notes.length, last));
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    resume_state here;
    memset(&here, 0, sizeof(here));
    if (!last)
    {
        here = resume_here(b);
        litryn_typography_numbered then;
        if (!here.resumable ||
            (numbered_at(d, to, &then) && then.gradients == here.numbered.gradients &&
             !litryn_typography_gradients_equal(b->typography.result->store, d->last->store,
                                                rd->gradients_from, then.gradients)))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
    }
    return walked(rd, build, at, from, to, made_from, last ? NULL : &here, rd->children, end, made);
}

static litryn_result walk_chunks(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                 unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    (void)bases;
    resumed *rd = user;
    drive *d = rd->d;
    const litryn_content_drive_request *q = d->request;
    const size_t n = d->was->chunk_count;
    *made = false;
    if (!rd->refused && !rd->started)
    {
        DRIVE_TRY(start(rd));
    }
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    if (body_chunk(rd, at))
    {
        return walk_body(rd, build, at, end, why, prefix, made);
    }
    builder *b = &rd->b;
    litryn_text_itemization *r = b->flow.result;
    const bool continued = rd->walking && rd->old == at;
    /* A walk resumed: before chunk `at`, or the nearest chunk before it a walk resumes at, those
     * between made again as they were. */
    size_t from = at;
    if (!continued)
    {
        resume_state s;
        memcpy(&s, prefix, sizeof(s));
        while (!s.resumable && from > rd->old && from > 0)
        {
            litryn_driver_chunk before;
            --from;
            const void *handed = litryn_driver_sequence_prefix(d->last->chunks);
            if (from > 0)
            {
                DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, from - 1, &before));
                handed = before.prefix;
            }
            if (!handed)
            {
                return LITRYN_OK;
            }
            memcpy(&s, handed, sizeof(s));
        }
        old_base ob;
        litryn_driver_chunk chunk;
        if (!s.resumable || !old_base_of(d, from, &ob) ||
            litryn_driver_sequence_chunk(d->last->chunks, from, &chunk) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        /* The item it begins with, now: the first of those a splice made in place of the items
         * from the named one on, else the same node moved past the items the splices before it
         * made. */
        size_t child = ob.edge;
        const bool named = why == LITRYN_DRIVER_NAMED && from == at;
        const size_t splice = named ? splice_from(d, child) : SIZE_MAX;
        if (named ? splice == SIZE_MAX : !item_now(d, ob.edge, &child))
        {
            return LITRYN_OK;
        }
        if (named)
        {
            child = ((const splice_now *)d->now.data)[splice].item;
        }
        litryn_authored_handle node;
        if (!named &&
            (litryn_authored_result_child(q->authored, q->text, child, &node) != LITRYN_OK ||
             (litryn_u64)node.index + 1 != chunk.identity))
        {
            return LITRYN_OK;
        }
        DRIVE_TRY(fresh(rd, from, &s, child));
        if (rd->refused)
        {
            return LITRYN_OK;
        }
    }
    /* Where it pauses: before the item the next chunk of the last that begins where a walk
     * resumes starts with, found among the items after the made ones; else at the end. A run
     * named on into the footnotes' bodies goes on there once the text is walked (walk_body). */
    const size_t run_end = why == LITRYN_DRIVER_NAMED ? *end : at + 1;
    size_t to = run_end;
    while (to > at + 1 && body_chunk(rd, to - 1))
    {
        --to;
    }
    while (to + 1 < n && !body_chunk(rd, to) && (!resumes_at(d, to) || replaced_chunk(d, to)))
    {
        ++to;
    }
    if (to + 1 < n && body_chunk(rd, to) && !resumes_at(d, to))
    {
        return LITRYN_OK;
    }
    size_t pause = SIZE_MAX;
    if (to + 1 < n)
    {
        litryn_driver_chunk next;
        old_base kept;
        litryn_authored_handle node;
        DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, to, &next));
        if (!old_base_of(d, to, &kept) || !item_now(d, kept.edge, &pause) || pause < rd->child)
        {
            return LITRYN_OK;
        }
        /* Before an item of the text, or after its last before the footnotes' bodies. */
        if (kept.edge == rd->old_children
                ? pause != rd->children
                : litryn_authored_result_child(q->authored, q->text, pause, &node) != LITRYN_OK ||
                      (litryn_u64)node.index + 1 != next.identity)
        {
            return LITRYN_OK;
        }
    }
    else if (d->last->collected)
    {
        /* The bodies of the notes marked before the walk are among the chunks it would replace. */
        rd->refused = true;
        return LITRYN_OK;
    }
    else
    {
        to = n;
    }
    const size_t made_from = r->chunks.length;
    if (!continued)
    {
        DRIVE_TRY(begin_run(rd));
        walk_run *run = current_run(rd);
        run->from_chunk = from;
        run->now = new_base(rd);
        if (!old_base_of(d, from, &run->from))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
    }
    DRIVE_TRY(walk_on(rd, pause));
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    resume_state here;
    memset(&here, 0, sizeof(here));
    if (pause != SIZE_MAX)
    {
        /* Paused before the footnotes' bodies, as a full walk is as it enters the first. */
        if (pause == rd->children)
        {
            b->notes = true;
            WALK_TRY(before_body(b));
        }
        here = resume_here(b);
        here.before_gap = rd->before_gap;
        /* With as many gradients as the last one had there, those the walk kept are the last
         * one's: a gradient is kept once, so a later chunk may name one made before it. */
        litryn_typography_numbered then;
        if (!here.resumable ||
            (numbered_at(d, to, &then) && then.gradients == here.numbered.gradients &&
             !litryn_typography_gradients_equal(b->typography.result->store, d->last->store,
                                                rd->gradients_from, then.gradients)))
        {
            rd->refused = true;
            return LITRYN_OK;
        }
    }
    DRIVE_TRY(walked(rd, build, at, from, to, made_from, pause != SIZE_MAX ? &here : NULL, pause,
                     end, made));
    if (*made && run_end > *end)
    {
        size_t body_end = run_end;
        DRIVE_TRY(walk_body(rd, build, *end, &body_end, LITRYN_DRIVER_NAMED, NULL, made));
        *end = body_end;
    }
    return LITRYN_OK;
}

static litryn_result walk_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    return read_number(((resumed *)user)->d, name, value, length, known);
}

/* The realization the driver makes when the update replaced items of the text by other items
 * (walk_chunks): after it, the chunks past the last walk taken, every splice's items made by a
 * walk, the edit stated in every numbering, a run for each run of walks, and its records finished
 * as a full realization's. */
static litryn_result drive_resumed(drive *d, litryn_content_realization *result)
{
    const litryn_content_drive_request *q = d->request;
    resumed rd = {.d = d};
    /* The edit in the source, which every record taken moves past. */
    litryn_edit_map *map = &d->result->map;
    litryn_result status = state_source(d, map);
    status = status == LITRYN_OK
                 ? litryn_vector_init(&rd.met, d->bounded, sizeof(litryn_u64), _Alignof(litryn_u64))
                 : status;
    status = status == LITRYN_OK
                 ? litryn_vector_init(&rd.runs, d->bounded, sizeof(walk_run), _Alignof(walk_run))
                 : status;
    status = status == LITRYN_OK
                 ? litryn_vector_init(&rd.waiting, d->bounded, sizeof(litryn_authored_handle),
                                      _Alignof(litryn_authored_handle))
                 : status;
    status = status == LITRYN_OK
                 ? litryn_vector_init(&rd.notes, d->bounded, sizeof(litryn_authored_handle),
                                      _Alignof(litryn_authored_handle))
                 : status;
    litryn_driver_sequence *chunks = NULL;
    litryn_driver_report walked = {0};
    const litryn_driver_change change = {.identities = q->replaced, .count = q->replaced_count};
    const litryn_driver_stage stage = {.user = &rd,
                                       .read = walk_read,
                                       .make = walk_chunks,
                                       .changed = stated_ranges(d),
                                       .changed_count = d->changed.length / 2};
    if (status == LITRYN_OK)
    {
        status = litryn_driver_walk(d->bounded, d->last->chunks, &change, &stage, &walked, &chunks);
    }
    if (status == LITRYN_OK && walked.outcome == LITRYN_DRIVER_TAKEN && !rd.refused && rd.walks &&
        rd.old < d->was->chunk_count)
    {
        status = take_to(&rd, d->was->chunk_count);
    }
    builder *b = &rd.b;
    if (status == LITRYN_OK && walked.outcome == LITRYN_DRIVER_TAKEN && !rd.refused && rd.walks)
    {
        status = mark_edges(b);
    }
    const litryn_text_itemization *r = rd.started ? b->flow.result : NULL;
    if (status == LITRYN_OK &&
        (walked.outcome != LITRYN_DRIVER_TAKEN || rd.refused || !rd.walks || !r ||
         walk_refused(b) || rd.placed != rd.waiting.length || rd.covered != d->splice_count ||
         b->report.work.flow.exceeded != LITRYN_FLOW_LIMIT_NONE ||
         litryn_driver_sequence_count(chunks) != r->chunks.length ||
         r->chunks.length != r->paragraphs.length + 1 ||
         b->identities.length != result->occurrences.length))
    {
        refuse_drive(d, rd.refused || walked.outcome == LITRYN_DRIVER_TAKEN
                            ? LITRYN_CONTENT_DRIVE_ITEM
                            : LITRYN_CONTENT_DRIVE_CHUNK);
    }
    if (status == LITRYN_OK && d->outcome == LITRYN_CONTENT_DRIVE_NONE)
    {
        /* Each run made: the edit in every numbering. */
        for (size_t k = 0; status == LITRYN_OK && k < rd.runs.length; ++k)
        {
            const walk_run *run = (const walk_run *)rd.runs.data + k;
#define RANGE(space, field) \
    status = status == LITRYN_OK \
                 ? litryn_edit_map_state(map, LITRYN_EDIT_##space, run->from.field, run->to.field, \
                                         run->made.field - run->now.field) \
                 : status
            RANGE(LOGICAL, logical);
            RANGE(ITEMS, item);
            RANGE(MAPPINGS, mapping);
            RANGE(SUPPLIERS, supplier);
            RANGE(OCCURRENCES, occurrence);
            RANGE(CONTEXTS, context);
#undef RANGE
            status = status == LITRYN_OK
                         ? litryn_edit_map_state(map, LITRYN_EDIT_CHUNKS, run->from_chunk,
                                                 run->to_chunk, run->made.edge - run->now.edge)
                         : status;
        }
    }
    if (status == LITRYN_OK && d->outcome == LITRYN_CONTENT_DRIVE_NONE)
    {
        result->chunks = chunks;
        chunks = NULL;
        /* Every chunk not taken was made by a walk; each read asked compared with what was. */
        result->work.made = r->chunks.length - rd.taken_chunks;
        result->work.compared = walked.reads;
        result->reads_kept = !walked.read_dirty;
        d->outcome = LITRYN_CONTENT_DRIVE_TAKEN;
    }
    litryn_driver_sequence_drop(chunks);
    litryn_content_assembly_destroy(rd.assembly);
    litryn_vector_destroy(&rd.runs);
    litryn_vector_destroy(&rd.met);
    litryn_vector_destroy(&rd.waiting);
    litryn_vector_destroy(&rd.notes);
    if (rd.started)
    {
        release_building(b);
        litryn_vector_destroy(&b->identities);
        litryn_vector_destroy(&b->reads);
        litryn_vector_destroy(&b->read_bytes);
        litryn_vector_destroy(&b->handed);
    }
    return status;
}

static void drop_replayed(drive *d)
{
    const made_chunk *made = d->made.data;
    for (size_t i = 0; i < d->made.length; ++i)
    {
        litryn_text_itemization_destroy(made[i].one);
    }
    litryn_vector_clear(&d->made);
}

static litryn_result drive_build(drive *d, litryn_content_realization *result,
                                 litryn_allocator bounded)
{
    const litryn_content_drive_request *q = d->request;
    if (!d->last->chunks || !d->last->occurrence_count ||
        d->was->chunk_count != d->was->paragraph_count + 1 ||
        litryn_authored_result_source_count(q->authored) != 1)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_STORY);
    }
    const litryn_content_occurrence *first = last_occurrence(d, 0);
    if (litryn_driver_sequence_count(d->last->chunks) != d->was->chunk_count ||
        first->parent != SIZE_MAX)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_ITEM);
    }
    d->result = result;
    /* Items made again node for node, one for one, each then remade in place; else walked, as
     * is any edit in a story holding inline objects or maths: a chunk holding one replays no
     * fragment log, and the walk takes each object with its chunk (take_objects). */
    for (size_t k = 0; k < d->splice_count; ++k)
    {
        if (!d->splices[k].paired || d->splices[k].made != 1 || d->was->object_count)
        {
            return drive_resumed(d, result);
        }
    }
    if (!litryn_authored_handle_equal(first->authored, q->text))
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_ITEM);
    }
    /* Its typography: the last one's contexts, held, with this revision's source. */
    litryn_typography_result *t = NULL;
    DRIVE_TRY(
        litryn_allocate(bounded, sizeof(*t), _Alignof(litryn_typography_result), (void **)&t));
    *t = (litryn_typography_result){.allocator = bounded,
                                    .authored = q->authored,
                                    .has_source = true,
                                    .store = (litryn_typography_store *)(void *)d->last->store};
    litryn_typography_store_hold(d->last->store);
    result->typography = t;
#define INIT(name, type) \
    DRIVE_TRY(litryn_vector_init(&t->name, bounded, sizeof(type), _Alignof(type)))
    INIT(fragments, litryn_typography_fragment);
#undef INIT
    DRIVE_TRY(litryn_authored_result_source(q->authored, 0, &t->source));
    d->typography = t;
    /* The walk over what the update replaced. */
    litryn_driver_sequence *chunks = NULL;
    litryn_driver_report walked = {0};
    const litryn_driver_change change = {.identities = q->replaced, .count = q->replaced_count};
    const litryn_driver_stage stage = {.user = d,
                                       .read = read_number,
                                       .make = make_chunk,
                                       .changed = stated_ranges(d),
                                       .changed_count = d->changed.length / 2};
    DRIVE_TRY(litryn_driver_walk(bounded, d->last->chunks, &change, &stage, &walked, &chunks));
    const bool within = d->held_count == d->splice_count;
    if (walked.outcome != LITRYN_DRIVER_TAKEN || d->outcome != LITRYN_CONTENT_DRIVE_NONE)
    {
        litryn_driver_sequence_drop(chunks);
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_CHUNK);
    }
    if (!within)
    {
        /* Node pairing alone does not prove a text edit. A value may have
         * changed outside the fragments. Give up the replay and resume at
         * the enclosing item, rebuilding its contexts and checking the
         * ranges and prefix exactly as for an unpaired edit. */
        const litryn_stage_count replay = {
            .made = d->made.length, .compared = walked.reads, .walked = walked.runs};
        litryn_driver_sequence_drop(chunks);
        drop_replayed(d);
        litryn_typography_destroy(result->typography);
        result->typography = NULL;
        d->typography = NULL;
        litryn_result status = drive_resumed(d, result);
        litryn_stage_count_add(&result->work, &replay);
        return status;
    }
    result->chunks = chunks;
    /* The new itemization. */
    litryn_text_itemization *r = NULL;
    DRIVE_TRY(litryn_allocate(bounded, sizeof(*r), _Alignof(litryn_text_itemization), (void **)&r));
    *r = (litryn_text_itemization){
        .allocator = bounded, .typography = t, .chunk_allocator = d->chunk_allocator};
    result->items = r;
    DRIVE_TRY(litryn_typography_source(t, &r->source));
    r->has_source = true;
#define INIT(name, type) \
    DRIVE_TRY(litryn_vector_init(&r->name, bounded, sizeof(type), _Alignof(type)))
    INIT(bytes, unsigned char);
    INIT(paragraphs, litryn_text_paragraph);
    INIT(items, litryn_text_item);
    INIT(mappings, litryn_text_mapping);
    INIT(boundaries, litryn_text_boundary);
    INIT(objects, litryn_text_object);
    INIT(math_bytes, unsigned char);
#undef INIT
    /* Where the display that holds its source index may keep them (litryn_text_source_index). */
    DRIVE_TRY(litryn_vector_init(&r->chunks, d->chunk_allocator, sizeof(litryn_text_chunk_place),
                                 _Alignof(litryn_text_chunk_place)));
    DRIVE_TRY(litryn_vector_init(&r->suppliers, d->chunk_allocator, sizeof(litryn_text_supplier),
                                 _Alignof(litryn_text_supplier)));
    DRIVE_TRY(assemble(d, chunks, r));
    if (d->outcome != LITRYN_CONTENT_DRIVE_NONE)
    {
        return LITRYN_OK;
    }
    /* Its occurrences: the last ones', the same nodes in the same places. */
    DRIVE_TRY(litryn_vector_reserve_exact(&result->occurrences, d->last->occurrence_count));
    for (size_t i = 0; i < d->last->occurrence_count; ++i)
    {
        DRIVE_TRY(litryn_vector_append(&result->occurrences, last_occurrence(d, i), 1));
    }
    /* The chunks made again, by index. */
    const made_chunk *made = d->made.data;
    DRIVE_TRY(litryn_vector_reserve_exact(&result->made, d->made.length));
    for (size_t i = 0; i < d->made.length; ++i)
    {
        DRIVE_TRY(litryn_vector_append(&result->made, &made[i].at, 1));
    }
    result->work = (litryn_stage_count){.made = d->made.length,
                                        .copied = r->chunks.length - d->made.length +
                                                  d->last->occurrence_count,
                                        .compared = walked.reads};
    result->reads_kept = !walked.read_dirty;
    d->outcome = LITRYN_CONTENT_DRIVE_TAKEN;
    return LITRYN_OK;
}

/* The page reads of a driven realization's chunks, recorded with the pages read as a full
 * realization records them and in its order, chunk by chunk, each by its reader: the chunks are
 * found by name in the sequence's index, none walked. */
static litryn_result record_page_reads(drive *d, const litryn_content_realization *result)
{
    const litryn_content_drive_request *q = d->request;
    const litryn_semantic_pages *pages = drive_pages(d);
    if (!pages || !pages->reads)
    {
        return LITRYN_OK;
    }
    litryn_vector chunks;
    DRIVE_TRY(litryn_vector_init(&chunks, d->bounded, sizeof(size_t), _Alignof(size_t)));
    litryn_result s =
        litryn_driver_sequence_readers(result->chunks, (litryn_u64)READ_ENTRY_PAGE << 33,
                                       (litryn_u64)(READ_ENTRY_PAGE + 1) << 33, &chunks);
    for (size_t i = 0; s == LITRYN_OK && i < chunks.length; ++i)
    {
        litryn_driver_chunk c;
        s = litryn_driver_sequence_chunk(result->chunks, ((const size_t *)chunks.data)[i], &c);
        for (size_t k = 0; s == LITRYN_OK && k < c.read_count; ++k)
        {
            const litryn_driver_read *r = &c.reads[k];
            const litryn_u64 node = read_node(r->name);
            if (read_what(r->name) != READ_ENTRY_PAGE)
            {
                continue;
            }
            const litryn_semantic_entry *e =
                q->semantics && node && node - 1 <= UINT32_MAX
                    ? litryn_semantic_find_node(
                          q->semantics, (litryn_authored_handle){.index = (litryn_u32)(node - 1)})
                    : NULL;
            if (!e || !r->reader || r->reader - 1 > UINT32_MAX)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            char key[sizeof(LITRYN_SEMANTIC_PAGE_ENTRY) + 20];
            entry_page_key(q->semantics, e, key);
            litryn_authored_origin origin = {0};
            s = litryn_authored_result_origin(
                q->authored, (litryn_authored_handle){.index = (litryn_u32)(r->reader - 1)}, 0,
                &origin);
            const char *page;
            s = s == LITRYN_OK ? litryn_semantic_page_read(pages, key, origin, &page) : s;
        }
    }
    litryn_vector_destroy(&chunks);
    return s;
}

litryn_result litryn_content_realize_driven(litryn_allocator allocator,
                                            const litryn_content_drive_request *request,
                                            litryn_content_drive_outcome *outcome,
                                            litryn_content_realization **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->last || !request->source ||
        !request->authored || !outcome || !out ||
        request->last->stride < sizeof(litryn_content_occurrence) ||
        (request->splice_count && !request->splices) ||
        request->limits.storage_bytes < sizeof(litryn_content_realization))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In order and apart. */
    for (size_t k = 0; k < request->splice_count; ++k)
    {
        const litryn_content_splice *x = &request->splices[k];
        const litryn_content_splice *before = k ? x - 1 : NULL;
        if (x->end < x->start || x->was > SIZE_MAX - x->first ||
            (before && (x->start < before->end || x->first < before->first + before->was)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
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
                                           .cap = request->limits.storage_bytes};
    const litryn_allocator bounded = {.user = result, .allocate = allocate, .deallocate = release};
    const litryn_content_realize_limits *l = &request->limits;
    drive d = {.request = request,
               .last = request->last,
               .was = &request->last->records,
               .bounded = bounded,
               .chunk_allocator = litryn_allocator_is_valid(request->reuse.chunks)
                                      ? request->reuse.chunks
                                      : allocator,
               .budget = {.max_visits = l->visits,
                          .max_bytes = l->inspected_bytes,
                          .max_records = l->records,
                          .max_persistent_empty = l->persistent_empty,
                          .max_depth = l->depth,
                          .max_logical = l->logical_bytes},
               .splices = request->splices,
               .splice_count = request->splice_count};
    status = litryn_vector_init(&result->occurrences, bounded, sizeof(litryn_content_occurrence),
                                _Alignof(litryn_content_occurrence));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->commands, bounded, sizeof(command_copy),
                                    _Alignof(command_copy));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&result->made, bounded, sizeof(size_t), _Alignof(size_t));
    }
    litryn_edit_map_init(&result->map, bounded);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&d.made, bounded, sizeof(made_chunk), _Alignof(made_chunk));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&d.fragments, bounded, sizeof(litryn_typography_fragment),
                                    _Alignof(litryn_typography_fragment));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&d.ends, bounded, sizeof(bool), _Alignof(bool));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&d.read, bounded, 1, 1);
    }
    status = status == LITRYN_OK
                 ? litryn_vector_init(&d.changed, bounded, sizeof(litryn_u64), _Alignof(litryn_u64))
                 : status;
    status = status == LITRYN_OK ? changed_names(&d) : status;
    status = status == LITRYN_OK
                 ? litryn_vector_init(&d.now, bounded, sizeof(splice_now), _Alignof(splice_now))
                 : status;
    status = status == LITRYN_OK
                 ? litryn_vector_init(&d.held, bounded, sizeof(bool), _Alignof(bool))
                 : status;
    /* Where each splice stands now. Modular: exact either way. */
    splice_now here = {0};
    for (size_t k = 0; status == LITRYN_OK && k < d.splice_count; ++k)
    {
        const litryn_content_splice *x = &d.splices[k];
        const splice_now at = {.item = x->first + here.item, .start = x->start + here.start};
        static const bool no = false;
        status = litryn_vector_append(&d.now, &at, 1);
        status = status == LITRYN_OK ? litryn_vector_append(&d.held, &no, 1) : status;
        here.item += x->made - x->was;
        here.start += x->length - (x->end - x->start);
    }
    if (status == LITRYN_OK)
    {
        status = drive_build(&d, result, bounded);
    }
    drop_replayed(&d);
    litryn_vector_destroy(&d.made);
    litryn_vector_destroy(&d.fragments);
    litryn_vector_destroy(&d.ends);
    litryn_vector_destroy(&d.read);
    litryn_vector_destroy(&d.changed);
    litryn_vector_destroy(&d.now);
    litryn_vector_destroy(&d.held);
    if (status == LITRYN_OK && d.outcome == LITRYN_CONTENT_DRIVE_TAKEN)
    {
        status = litryn_text_itemization_seal(result->items);
    }
    const size_t chunked =
        (result->items ? litryn_text_itemization_lasting_bytes(result->items) : 0) +
        (result->typography ? litryn_typography_store_bytes(result->typography->store) : 0) +
        litryn_driver_sequence_bytes(result->chunks);
    if (status == LITRYN_OK && d.outcome == LITRYN_CONTENT_DRIVE_TAKEN)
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
    if (status == LITRYN_OK && d.outcome == LITRYN_CONTENT_DRIVE_TAKEN && !result->typography)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status != LITRYN_OK || d.outcome != LITRYN_CONTENT_DRIVE_TAKEN || result->storage_limit)
    {
        /* Not taken, or past its storage, which the full realization then reports: it decides. */
        const bool limited = result->storage_limit && !result->allocation_failed;
        litryn_content_realization_destroy(result);
        *outcome = d.outcome == LITRYN_CONTENT_DRIVE_TAKEN || d.outcome == LITRYN_CONTENT_DRIVE_NONE
                       ? LITRYN_CONTENT_DRIVE_STORY
                       : d.outcome;
        return limited ? LITRYN_OK : status;
    }
    status = record_page_reads(&d, result);
    if (status != LITRYN_OK)
    {
        litryn_content_realization_destroy(result);
        *outcome = LITRYN_CONTENT_DRIVE_STORY;
        return status;
    }
    result->typography->authored = NULL;
    result->driven = true;
    result->collected = request->last->collected;
    *outcome = LITRYN_CONTENT_DRIVE_TAKEN;
    *out = result;
    return LITRYN_OK;
}
