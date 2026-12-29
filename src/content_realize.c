#include "content_realize.h"
#include "authored_reuse.h"
#include "content_assembly.h"
#include "content_range.h"
#include "content_storage.h"
#include "text_flow.h"
#include "typography_build.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct litryn_content_realization
{
    litryn_content_storage storage;
    litryn_typography_result *typography;
    litryn_text_itemization *items; /* Its occurrences and calls in its chunks. */
    litryn_driver_sequence *chunks; /* litryn_content_realization_chunks, held. */
    size_t text_start;              /* litryn_content_realization_text_start. */
    /* litryn_content_realization_driven: the chunks made again, those the source moved otherwise
     * past, and what the edit did to every numbering. */
    bool driven;
    const litryn_text_sequence *from; /* The last realization's text, held. */
    litryn_vector made, edges;
    litryn_edit_map map;
    /* Driven, and no value a chunk read changed (litryn_content_realization_reads_kept). */
    bool reads_kept;
    litryn_stage_count work; /* litryn_content_realization_work. */
};

/* A value a chunk's generated text read (litryn_content_realization_chunks): its name (read_name),
 * the node that read it, for a call what the call made (zero for the chunk's own), and the value,
 * [value, value + length) of the builder's read bytes. */
typedef struct chunk_read
{
    size_t chunk;
    litryn_u64 name, reader;
    size_t value, length;
} chunk_read;

/* A style whose values were read (read_name's READ_STYLE or READ_TEXT_STYLE), by the node at
 * `depth` whose text stands in what they gave, zero for one a run read for itself. */
typedef struct style_read
{
    litryn_u64 name, reader;
    size_t depth;
} style_read;

typedef struct frame
{
    bool authored, entered, paragraph_seen, invocation;
    bool collected; /* A note where it is collected; a generated one's mark is `mark`. */
    size_t mark;
    litryn_semantic_made made; /* The name of one a call made; a null call for none. */
    const litryn_content_value *value;
    size_t call;
    litryn_content_handle native;
    litryn_authored_handle node;
    size_t parent, edge, context, occurrence, next, depth;
    litryn_typography_shape shape;
    litryn_authored_core_form core; /* An authored construct's, once entered. */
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

/* A body of the text a walk may stop in between two children (cut_at): the text's own, and in one
 * of these a paragraph, the body of a \\block, quote, list or item, an \\endnotes between two notes
 * or a \\contents between two entries. `whole`: its chunks are made from its own node, a
 * paragraph's or a \\contents', not from its children. `begins`: no paragraph of it stands before
 * what this walk made. */
typedef struct flow_body
{
    size_t occurrence, context, depth;
    bool whole, begins;
} flow_body;

/* The contents whose entries are being made, each a paragraph of its own (contents_entry): `next`
 * the one made next, NULL past its last, and `at` what follows it in the index; `least` the least
 * level it lists, which its headings' entries indent from; `first`: none was made before it. */
typedef struct open_contents
{
    litryn_authored_handle node;   /* Null for one Lua made. */
    litryn_authored_handle reader; /* Its node, or the call that made it: what its reads name. */
    litryn_flow_owner owner;       /* Its occurrence's, */
    litryn_u32 level;              /* and its level (litryn_content_occurrence). */
    size_t context;
    litryn_typography_shape shape;
    const litryn_semantic_index *index;
    litryn_semantic_cursor at;
    const litryn_semantic_entry *next;
    unsigned least;
    bool first;
} open_contents;

/* Which row and cell of the table being built come next (litryn_typography_builder), which reading
 * one moves on. */
typedef struct table_place
{
    unsigned rows_seen, cell_ordinal;
} table_place;

/* A level of the text a look reads in (look): what entered it, in its context, and the table's
 * place before it was read. `passed`: it stands in as its bytes now, or is a note whose mark is in
 * what does, so nothing in it is read. `known`: it can be read again, as all can but what a call
 * made and the walk entered. */
typedef struct look_level
{
    frame entered;
    table_place before;
    bool passed, known;
} look_level;

/* A text read on past a refusal, for what else it is refused for (litryn_content_refused_fn): by
 * what a refusal comes from alone, what is entered with its typography (read_entered) and the
 * contexts of a contents' entries (entry_context), so nothing is set, counted or declared of it.
 * `levels` are those open, the text's own first, `at` the one read last, and `initial` the context
 * the text stands in. `parted`: only parts of what the walk entered last were refused, told and
 * mended (part_refused), so the look, once `on`, begins with that. `told`: a refusal was told, the
 * first with this report and these outcomes, which are the builder's again at the end; `over`: the
 * last one told was not mended. */
typedef struct look
{
    litryn_vector levels; /* look_level */
    size_t at, initial;
    bool on, parted, told, over;
    litryn_content_realize_report report;
    litryn_typography_resolution resolution;
    litryn_text_itemize_outcome flow;
} look;

/* What a walk going on from a cut reads of all that came before it. At a cut every chunk before it
 * is closed and nothing of the text is open but its bodies, the flow in the innermost one's own
 * context as what came before leaves it. What follows reads of that only this: the place the walk
 * stopped at (litryn_assembly_place) and in how many levels of the text it stands (`depth`), which
 * the text tells (litryn_text_place_opener); the flow's flags but those of an open paragraph, which
 * begin with it; whether a paragraph beginning next in the body goes on from the block before it
 * (`continues`: 1, or 2 where text leads that block, litryn_text_flow_continues), and is unindented
 * by the walk back over the paragraphs before (litryn_text_flow_unindents); whether the text shows
 * nothing so far but free objects (`empty`, end_bodies); between two entries of the contents open
 * there, the least level it lists (`least`, open_contents); and how many gradients the store holds
 * (`gradients`), which what follows numbers its own after. None of its other values is a number an
 * edit before it moves, so the value is the same wherever the cut stands unless an edit before it
 * made more or fewer gradients. A block beginning next is never led by the
 * paragraph before: text it stood in is open until it begins, and no cut stands there. Compared and
 * kept as bytes: it has no padding. Zero bytes where no walk goes on. */
typedef struct resume_state
{
    unsigned char place, generated_cr, pending_break, unindent, continues, separated, empty,
        generated_lines;
    unsigned least, depth;
    size_t gradients;
} resume_state;

_Static_assert(sizeof(resume_state) == 8 + 2 * sizeof(unsigned) + sizeof(size_t),
               "compared as bytes");

/* The identity of the node the chunks of what stands in an occurrence are made from. */
typedef struct open_identity
{
    size_t occurrence;
    litryn_u64 identity;
} open_identity;

/* A note's body entered where it is collected: its own identity (note_identity), and the chunk it
 * begins in. */
typedef struct begun_note
{
    size_t chunk;
    litryn_u64 identity;
} begun_note;

/* A cut: the first chunk after it, what of the text comes before it (LITRYN_CONTENT_CHUNK_SOURCE
 * and the spaces after it), its run's flags, and where the styles its run read begin
 * (builder.styles). */
typedef struct text_cut
{
    resume_state state;
    size_t chunk, styles;
    size_t before[LITRYN_DRIVER_SPACES];
    litryn_u64 flags;
} text_cut;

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
    litryn_vector flows;  /* flow_body: those open, the text's own first. */
    litryn_content_occurrences occurrences;
    /* What its chunks are made from (litryn_content_realization_chunks): per occurrence from
     * `identified` on, the identity of the node its chunk is made from, and those of what stood
     * open where a walk went on (open_identity); the notes' bodies (begun_note); the numbers
     * generated texts read, with their bytes; and whether something in them is what no name gives:
     * what a generated text reads, a call written elsewhere, or one's part in the notes. */
    litryn_vector identities, above, begun, reads, read_bytes;
    size_t identified;
    bool undeclared;
    /* The styles read (style_read): what each run read, those of the runs before first
     * (text_cut.styles), each name once with those the text open at its cut stands in; and what the
     * nodes open read, the outermost first. */
    litryn_vector styles, worn;
    /* The story's number of the first call its assembly met: so many are in the chunks taken before
     * the walk began. */
    size_t called;
    /* The text's cuts (text_cut), ascending, the first before its first chunk; what of it was
     * passed (text_cut.before), where its body starts, and how long that is. */
    litryn_vector cuts;
    size_t passed[LITRYN_DRIVER_SPACES];
    size_t text_start, text_length;
    /* Whether its chunks so far, `shown` of them looked at, are free objects alone (text_blank). */
    bool blank;
    size_t shown;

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

    open_contents contents;
    /* How deep the heading open stands (frame.depth), 0 with none, its paragraph scope, and the
     * occurrence that ended its paragraph before the heading did, SIZE_MAX for none. */
    size_t heading, heading_scope, heading_ended;
    table_place before; /* The table's place before the node entered last was read. */
    look look;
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

static litryn_result part_refused(void *user, bool *again);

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
        b->type_request.answers = r->document->answers;
        b->type_request.pages = r->document->pages;
        b->type_request.story = r->document->story;
        b->type_request.is_problem = litryn_content_is_problem;
        b->type_request.problems = r->document;
        b->type_request.part_refused = r->refused ? part_refused : NULL;
        b->type_request.user = b;
        b->type_request.distinct_records = r->document->distinct_contexts;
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

/* Generated parts of native vocabulary carry generated ownership: no source
 * offset, no text handle and therefore no editing target. */
static litryn_flow_owner generated_owner(litryn_content_occurrence occurrence)
{
    return (litryn_flow_owner){.domain = LITRYN_FLOW_GENERATED,
                               .occurrence = occurrence.owner.occurrence};
}

/* The source that what is realized takes up, a construct on lines of its own those lines; zero for
 * what is generated. */
static litryn_result lines_origin(builder *b, litryn_authored_handle node,
                                  litryn_authored_origin *out)
{
    *out = (litryn_authored_origin){0};
    TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
    return litryn_authored_handle_is_valid(node)
               ? litryn_authored_result_lines(b->type_request.authored, node, out)
               : LITRYN_OK;
}

/* What a text's Content fills of its file: its body, or all of one with no braces of its own. */
litryn_result litryn_content_text_extent(const litryn_authored_result *authored,
                                         litryn_authored_handle text, litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_node(authored, text, &info);
    *out = (litryn_authored_origin){0};
    for (size_t i = 0; r == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        r = litryn_authored_result_origin(authored, text, i, &origin);
        if (r == LITRYN_OK && (origin.role == LITRYN_AUTHORED_ORIGIN_BODY ||
                               (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE &&
                                out->role != LITRYN_AUTHORED_ORIGIN_BODY)))
        {
            *out = origin;
        }
    }
    return r;
}

/* The core form of the authored construct an occurrence realizes, or NONE. */
static litryn_result occurrence_core(builder *b, size_t occurrence, litryn_authored_core_form *out)
{
    *out = LITRYN_AUTHORED_CORE_NONE;
    const litryn_content_occurrence *o =
        litryn_content_occurrences_get(&b->occurrences, occurrence);
    if (!o || !litryn_authored_handle_is_valid(o->authored))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->type_request.authored, o->authored, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(b->type_request.authored, o->authored, &construct));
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
           litryn_authored_core_note(core) || core == LITRYN_AUTHORED_CORE_CELL;
    return LITRYN_OK;
}

/* An occurrence entered that is such a body begins, the text so far at `mark`. */
static litryn_result begin_body(builder *b, const frame *f, litryn_flow_owner owner,
                                litryn_text_flow_mark mark)
{
    bool holds = false;
    TRY(holds_line(b, f, &holds));
    const open_body entered = {.owner = owner,
                               .node = f->node,
                               .context = f->context,
                               .depth = f->depth,
                               .mark = mark,
                               .story = f->parent == SIZE_MAX};
    return holds ? litryn_vector_append(&b->bodies, &entered, 1) : LITRYN_OK;
}

/* A paragraph that is an object standing free of the text, written in it: it takes no room there
 * and cannot own a caret. */
static bool free_object(const litryn_text_paragraph *p)
{
    return p->record->object && (p->record->object_place & LITRYN_TYPOGRAPHY_OBJECT_FREE) &&
           p->identity.domain == LITRYN_FLOW_AUTHORED && p->marker_origin.length;
}

/* The bodies entered at `depth` or deeper end: one that showed nothing holds the caret's place. */
static litryn_result end_bodies(builder *b, size_t depth)
{
    while (b->bodies.length &&
           ((const open_body *)b->bodies.data)[b->bodies.length - 1].depth >= depth)
    {
        open_body ended = ((const open_body *)b->bodies.data)[--b->bodies.length];
        /* A story holding only free objects still needs its first writing line. */
        size_t after = 0;
        if (ended.story && !ended.mark.open)
        {
            litryn_text_itemization *r = b->flow.result;
            litryn_text_cursor cursor = {0};
            while (ended.mark.paragraphs < litryn_text_build_count(&r->chunks))
            {
                litryn_text_paragraph p;
                TRY(litryn_text_itemization_paragraph(r, &cursor, ended.mark.paragraphs, &p, NULL));
                if (!free_object(&p))
                {
                    break;
                }
                TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
                after = p.marker_origin.start + p.marker_origin.length;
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
        litryn_authored_origin whole;
        TRY(lines_origin(b, ended.node, &whole));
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
    const litryn_typography_table_place place = litryn_typography_table_of(
        b->typography.result->store, &(litryn_typography_cursor){0}, f->context);
    const litryn_table_part *row = place.row;
    if (!row || place.cell || f->shape.info.kind == LITRYN_AUTHORED_PARAGRAPH ||
        place.ordinal >= row->cells || !litryn_table_row_cells(&place.in, row)[place.ordinal].empty)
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

/* What a chunk's generated text reads, by name (litryn_content_realization_chunks): what is read
 * of an element, above its number (litryn_semantic_element), whether it is written or a call made
 * it. READ_NUMBER is its own number (a heading's, an item's or a note's mark); what a reference
 * shows of it (litryn_typography_reference_shown) is one more than the show; a contents reads each
 * entry it lists (READ_ENTRY: its level, number and title), the page its heading was set on
 * (READ_ENTRY_PAGE) and which entries it lists (READ_LISTING, named by what it lists in place of
 * an element, listed_what). A \\let value shown as text (READ_VALUE) is named by one more than its
 * place among the graph's (litryn_typography_value_shown) in place of an element. A \\page-number
 * in the story's own text reads the page it was set on (READ_FIELD_PAGE); the document's title and
 * date are one name each (READ_TITLE, READ_DATE), of no element. A style of the document's whose
 * values what a run holds was made from is named by one more than its place among the graph's in
 * place of an element, in its first chunk: one read for what is made or stands open there
 * (READ_STYLE), and in the text's first chunk one the whole text stands in (READ_TEXT_STYLE); and
 * in place of a style's, zero names them all, read for a call that stands in as its bytes, which
 * may be refused for what any of them gives. Its value is nothing, and another where the document
 * states that it, or of them all one, changed (litryn_content_drive_request.styles). Above them
 * all, an id is named by its key (litryn_semantic_id_key): what it names, which every reference to
 * it reads, and READ_ID_PAGE above that the page it was set on, the page count being an id's
 * (LITRYN_SEMANTIC_PAGE_COUNT). */
enum
{
    READ_NUMBER = 0,
    READ_ENTRY = 6,
    READ_ENTRY_PAGE = 7,
    READ_LISTING = 8,
    READ_VALUE = 9,
    READ_FIELD_PAGE = 10,
    READ_TITLE = 11,
    READ_DATE = 12,
    READ_STYLE = 13,
    READ_TEXT_STYLE = 14
};

#define READ_ID_PAGE LITRYN_SEMANTIC_ID_KEY_COUNT
#define READ_ID_PAGES (LITRYN_SEMANTIC_ID_KEYS + READ_ID_PAGE)

_Static_assert((litryn_u64)(READ_TEXT_STYLE + 1) << LITRYN_SEMANTIC_ELEMENT_BITS <=
                   LITRYN_SEMANTIC_ID_KEYS,
               "no name is an id's key");

static litryn_u64 read_name(litryn_u64 element, unsigned what)
{
    return (litryn_u64)what << LITRYN_SEMANTIC_ELEMENT_BITS | element;
}

static unsigned read_what(litryn_u64 name)
{
    return (unsigned)(name >> LITRYN_SEMANTIC_ELEMENT_BITS);
}

static litryn_u64 read_element(litryn_u64 name)
{
    return name & ((UINT64_C(1) << LITRYN_SEMANTIC_ELEMENT_BITS) - 1);
}

static litryn_u64 entry_element(const litryn_semantic_entry *e)
{
    return litryn_semantic_element(e->node, e->made);
}

/* A frame's element: a note's body is its mark's. */
static litryn_u64 element_of(const frame *f)
{
    const litryn_semantic_made mark = {.call = f->made.call, .place = f->made.mark};
    return litryn_semantic_element(f->node, f->collected ? mark : f->made);
}

/* The call that made a generated node, for which it reads a page: null where no call did. */
static litryn_authored_handle caller_of(const builder *b, const frame *f)
{
    const litryn_content_call *call = litryn_content_calls_of(&b->occurrences.calls, f->call).call;
    return call ? call->invocation : litryn_authored_handle_null();
}

/* The semantic index the story's generated texts read. */
static const litryn_semantic_index *semantics_of(const builder *b)
{
    return b->type_request.semantics    ? b->type_request.semantics
           : b->type_request.publishing ? litryn_publishing_semantics(b->type_request.publishing)
                                        : NULL;
}

/* What a contents of a shape lists, as READ_LISTING names it: litryn_typography_contents_of and
 * the deepest level, headings' alone. */
static unsigned listed_what(const litryn_typography_shape *f)
{
    return f->contents_depth << 2 | f->contents_of;
}

static unsigned listed_of(unsigned what)
{
    return what & 3u;
}

static litryn_semantic_kind listed_kind(unsigned what)
{
    return listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_TABLES    ? LITRYN_SEMANTIC_TABLE
           : listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES ? LITRYN_SEMANTIC_FIGURE
                                                                   : LITRYN_SEMANTIC_HEADING;
}

/* Whether listing `what` has `e`, an entry of its kind: one read, listed and with something of it
 * to list. A heading with no text has no entry, numbered or not. */
static bool listing_has(unsigned what, const litryn_semantic_entry *e)
{
    const bool headings = listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    const bool figures = listed_of(what) == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
    return e->reading && e->listed && (e->title[0] || (e->number[0] && !headings)) &&
           (!figures || e->numbered) && (!headings || e->level <= what >> 2);
}

/* A contents entry's value (READ_ENTRY): its level, its number, a NUL and its title. */
static litryn_result entry_value(const litryn_semantic_entry *e, litryn_vector *out)
{
    const unsigned char level = (unsigned char)(e->level < 255 ? e->level : 255);
    litryn_result s = litryn_vector_append(out, &level, 1);
    s = s == LITRYN_OK ? litryn_vector_append(out, e->number, strlen(e->number) + 1) : s;
    return s == LITRYN_OK ? litryn_vector_append(out, e->title, strlen(e->title)) : s;
}

/* An entry's bytes in a listing's value: its element, its level, and a figure's kind after them. */
#define LISTED_BYTES (sizeof(litryn_u64) + 1)

/* Which entries a contents lists (READ_LISTING, `what` listed_what), in logical order: the figures
 * of every kind, for one kind's. */
static litryn_result listing_value(const litryn_semantic_index *index, unsigned what,
                                   litryn_vector *out)
{
    const litryn_semantic_kind kind = listed_kind(what);
    litryn_semantic_cursor at = litryn_semantic_from(index, 0, 1u << kind);
    for (const litryn_semantic_entry *e; (e = litryn_semantic_next(&at)) != NULL;)
    {
        if (!listing_has(what, e))
        {
            continue;
        }
        const litryn_u64 element = entry_element(e);
        unsigned char listed[LISTED_BYTES];
        memcpy(listed, &element, sizeof(element));
        listed[sizeof(element)] = (unsigned char)(e->level < 255 ? e->level : 255);
        litryn_result s = litryn_vector_append(out, listed, sizeof(listed));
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

/* A read of the chunk the flow made last, or with none made since `bytes_before`, the one open or
 * next, by `reader`: its value the builder's read bytes from `value` on. */
static litryn_result chunk_read_add(builder *b, size_t bytes_before, litryn_u64 name,
                                    litryn_u64 reader, size_t value)
{
    const litryn_text_itemization *items = b->flow.result;
    const chunk_read read = {.chunk = litryn_text_itemization_length(items) != bytes_before
                                          ? litryn_text_itemization_paragraphs(items) - 1
                                      : b->flow.paragraph != SIZE_MAX
                                          ? b->flow.paragraph
                                          : litryn_text_itemization_paragraphs(items),
                             .name = name,
                             .reader = reader,
                             .value = value,
                             .length = b->read_bytes.length - value};
    return litryn_vector_append(&b->reads, &read, 1);
}

/* Whether a contents of shape `f` lists `e`, an entry of its kind. */
static bool contents_lists(const litryn_typography_shape *f, const litryn_semantic_entry *e)
{
    return listing_has(listed_what(f), e) &&
           (f->contents_of != LITRYN_TYPOGRAPHY_CONTENTS_FIGURES ||
            !strcmp(e->figure_kind, f->contents_kind ? f->contents_kind : ""));
}

/* What the chunk of the open contents' entry `e` read (litryn_content_realization_chunks), its
 * paragraph made since `bytes_before`: which entries it lists, on the first one's chunk, or with
 * none, NULL, on the one open or next; the entry, and the page it was set on when it shows one,
 * each read by the contents' reader. An entry with no number (litryn_semantic_element) has no name:
 * then the story is realized whole. */
static litryn_result declare_entry(builder *b, const litryn_semantic_entry *e, const char *page,
                                   size_t bytes_before)
{
    const open_contents *c = &b->contents;
    if (!litryn_authored_handle_is_valid(c->reader) || (e && !entry_element(e)))
    {
        b->undeclared = true;
        return LITRYN_OK;
    }
    const litryn_u64 reader = (litryn_u64)c->reader.index + 1;
    size_t value = b->read_bytes.length;
    if (c->first)
    {
        const unsigned what = listed_what(&c->shape);
        TRY(listing_value(c->index, what, &b->read_bytes));
        TRY(chunk_read_add(b, bytes_before, read_name(what, READ_LISTING), reader, value));
    }
    if (!e)
    {
        return LITRYN_OK;
    }
    value = b->read_bytes.length;
    TRY(entry_value(e, &b->read_bytes));
    TRY(chunk_read_add(b, bytes_before, read_name(entry_element(e), READ_ENTRY), reader, value));
    if (page)
    {
        value = b->read_bytes.length;
        TRY(litryn_vector_append(&b->read_bytes, page, strlen(page)));
        TRY(chunk_read_add(b, bytes_before, read_name(entry_element(e), READ_ENTRY_PAGE), reader,
                           value));
    }
    return LITRYN_OK;
}

/* The open contents' next entry: the first it lists of those its cursor has. */
static litryn_result next_entry(builder *b)
{
    open_contents *c = &b->contents;
    while ((c->next = litryn_semantic_next(&c->at)) != NULL && !contents_lists(&c->shape, c->next))
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
    }
    return LITRYN_OK;
}

/* A contents entered, or one open where a walk goes on after its entry `after` (NULL for none):
 * its entries from the next one on, read-only paragraphs of generated text in logical order.
 * Headings of stories that are not read have none. */
static litryn_result open_entries(builder *b, const frame *f, litryn_flow_owner owner,
                                  const litryn_semantic_entry *after)
{
    const litryn_semantic_index *index = semantics_of(b);
    const unsigned kinds = 1u << listed_kind(listed_what(&f->shape));
    b->contents =
        (open_contents){.node = f->authored ? f->node : litryn_authored_handle_null(),
                        .reader = f->authored ? f->node : caller_of(b, f),
                        .owner = owner,
                        .level = (litryn_u32)(f->depth - 1),
                        .context = f->context,
                        .shape = f->shape,
                        .index = index,
                        .at = litryn_semantic_from(
                            index, after ? litryn_semantic_place(index, after) + 1 : 0, kinds),
                        .first = !after};
    TRY(next_entry(b));
    return b->contents.next || after
               ? LITRYN_OK
               : declare_entry(b, NULL, NULL, litryn_text_itemization_length(b->flow.result));
}

/* The context the open contents' entry `e` is set in: a heading's of its level (LANGUAGE §8). */
static litryn_result entry_context(builder *b, const litryn_semantic_entry *e, size_t *context)
{
    open_contents *c = &b->contents;
    *context = c->context;
    if (c->shape.contents_of != LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS)
    {
        return LITRYN_OK;
    }
    if (c->first)
    {
        c->least = e->level;
        litryn_semantic_cursor at = c->at;
        for (const litryn_semantic_entry *x; (x = litryn_semantic_next(&at)) != NULL;)
        {
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
            c->least = x->level < c->least && contents_lists(&c->shape, x) ? x->level : c->least;
        }
    }
    b->typography.owner = c->owner;
    b->typography.level = c->level + 1; /* One of what is made inside it. */
    return litryn_typography_contents_entry(&b->typography, c->node, c->context, &c->shape,
                                            e->level, e->level - c->least, context);
}

/* The open contents' next entry made: its number and its title, copied index text and never
 * markup, and after a tab its entry style's stops place, the page it was set on, settled like a
 * page reference (LANGUAGE §12). */
static litryn_result contents_entry(builder *b)
{
    open_contents *c = &b->contents;
    const litryn_semantic_entry *e = c->next;
    litryn_typography_fragment fragment = {
        .owner = {.domain = LITRYN_FLOW_GENERATED, .occurrence = c->owner.occurrence},
        .text = litryn_authored_handle_null()};
    TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(entry_context(b, e, &fragment.context));
    TRY(fragment.context == c->context ? LITRYN_OK
                                       : litryn_text_flow_context(&b->flow, fragment.context));
    const size_t title = strlen(e->number) + (e->number[0] ? 1 : 0);
    const size_t n = title + strlen(e->title);
    /* The line after the builder's generated text, which it leaves as it found it. */
    litryn_vector *text = &b->typography.generated;
    const size_t had = text->length;
    if (n > SIZE_MAX - had)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(text, had + n));
    TRY(litryn_vector_append(text, e->number, title ? title - 1 : 0));
    TRY(litryn_vector_append(text, " ", title ? 1 : 0));
    TRY(litryn_vector_append(text, e->title, n - title));
    const unsigned char *line = (const unsigned char *)text->data + had;
    const size_t before = b->report.work.flow.bytes;
    const size_t bytes_before = litryn_text_itemization_length(b->flow.result);
    const char *page = NULL;
    litryn_result status;
    if (c->shape.contents_page_numbers)
    {
        char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
        litryn_semantic_page_entry(e, key);
        litryn_authored_origin origin = {0};
        if (litryn_authored_handle_is_valid(c->reader))
        {
            TRY(litryn_authored_result_origin(b->type_request.authored, c->reader, 0, &origin));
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
    text->length = had;
    b->report.work.generated_bytes += b->report.work.flow.bytes - before;
    TRY(status);
    TRY(declare_entry(b, e, page, bytes_before));
    c->first = false;
    return next_entry(b);
}

/* Text paragraph `p`'s block made `block` (interned), the one it had released. */
static litryn_result set_paragraph(builder *b, litryn_text_paragraph_record *p,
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
    if (litryn_text_itemization_paragraphs(b->flow.result) >= back + first)
    {
        litryn_text_flow_back at = {0};
        for (size_t i = 0; i < back; ++i)
        {
            (void)litryn_text_flow_step_back(b->flow.result, &at);
        }
        litryn_text_paragraph_record *p = at.record;
        if (!p)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Its item's own. */
        }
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
    litryn_text_flow_back at = {0};
    if (litryn_text_flow_step_back(b->flow.result, &at) && at.record)
    {
        at.record->object_span = span;
    }
}

/* An \\equation (LANGUAGE §12): its notation, the exact bytes of its literal body, set as one
 * display-style maths object in a paragraph of its own, with its number if it has one. */
static litryn_result realize_equation(builder *b, const frame *f,
                                      litryn_content_occurrence occurrence)
{
    litryn_authored_origin whole;
    TRY(lines_origin(b, f->node, &whole));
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

/* What the values names read are read from. A page is read from `pages` as the table sets it. */
typedef struct readings
{
    const litryn_publishing *graph;
    const litryn_semantic_index *index;
    const litryn_semantic_pages *pages;
    const litryn_authored_result *authored;
    size_t story;
    litryn_u32 date;      /* The composition's (litryn_typography_date). */
    const size_t *styles; /* Those that changed (litryn_content_drive_request.styles). */
    size_t style_count;
} readings;

/* One id's part of an id_value. */
static litryn_result id_part(const readings *from, bool page, const litryn_semantic_entry *e,
                             const char *id, litryn_vector *out)
{
    litryn_result s;
    if (page)
    {
        const char *set = litryn_semantic_page_of(from->pages, id);
        s = litryn_vector_append(out, id, strlen(id) + 1);
        return s == LITRYN_OK ? litryn_vector_append(out, set, strlen(set) + 1) : s;
    }
    /* Whether an entry has it, and which. */
    const litryn_u64 element = e ? entry_element(e) : 0;
    unsigned char what[1 + sizeof(element)] = {e ? 1 : 0};
    memcpy(what + 1, &element, sizeof(element));
    s = litryn_vector_append(out, what, sizeof(what));
    return s == LITRYN_OK ? litryn_vector_append(out, id, strlen(id) + 1) : s;
}

/* What the ids of `key` name, or with `page` the page each was set on, NUL-ended after it: of
 * each id the first entry that has it, else a page, frame, story or paginate of the graph's.
 * Nothing for an id nothing has. */
static litryn_result id_value(const readings *from, litryn_u64 key, bool page, litryn_vector *out)
{
    litryn_vector entries = {0};
    litryn_vector names = {0};
    litryn_result s =
        litryn_vector_init(&entries, out->allocator, sizeof(const litryn_semantic_entry *),
                           _Alignof(const litryn_semantic_entry *));
    s = s == LITRYN_OK ? litryn_vector_init(&names, out->allocator, 1, 1) : s;
    if (s == LITRYN_OK && page && key == litryn_semantic_id_key(LITRYN_SEMANTIC_PAGE_COUNT))
    {
        s = id_part(from, true, NULL, LITRYN_SEMANTIC_PAGE_COUNT, out);
    }
    s = s == LITRYN_OK ? litryn_semantic_find_key(from->index, key, &entries) : s;
    for (size_t k = 0; s == LITRYN_OK && k < entries.length; ++k)
    {
        const litryn_semantic_entry *e = ((const litryn_semantic_entry *const *)entries.data)[k];
        s = id_part(from, page, e, e->label, out);
    }
    if (s == LITRYN_OK && !entries.length && from->graph)
    {
        s = litryn_publishing_element_names(from->graph, &names);
    }
    for (size_t at = 0; s == LITRYN_OK && at < names.length;)
    {
        const char *id = (const char *)names.data + at;
        s = litryn_semantic_id_key(id) == key ? id_part(from, page, NULL, id, out) : LITRYN_OK;
        at += strlen(id) + 1;
    }
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&names);
    return s;
}

/* The key of the page the field `node`, or with none what `made` names, was set on
 * (litryn_typography_field_key), appended to `out`: refused as an invalid argument when the text
 * holds no such node. */
static litryn_result field_key(const readings *from, litryn_authored_handle node,
                               litryn_semantic_made made, litryn_vector *out)
{
    const litryn_publishing_story *story =
        litryn_publishing_story_at(from->graph, from->story).definition;
    return story ? litryn_typography_field_key(story, from->authored, node, made, out)
                 : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The same, of the field whose number is `element`. */
static litryn_result element_field_key(const readings *from, litryn_u64 element, litryn_vector *out)
{
    litryn_u32 place;
    const litryn_authored_handle node = litryn_semantic_element_node(element, &place);
    const litryn_authored_handle none = litryn_authored_handle_null();
    if (!litryn_authored_handle_is_valid(node))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return place ? field_key(from, none, (litryn_semantic_made){.call = node, .place = place}, out)
                 : field_key(from, node, litryn_semantic_unmade(), out);
}

/* The value name `name` reads now (read_name), appended to `out`: false when the index has no
 * entry for it, or the graph no value. */
static litryn_result read_value(const readings *from, litryn_u64 name, litryn_vector *out,
                                bool *known)
{
    const litryn_semantic_index *index = from->index;
    *known = false;
    if (name >= LITRYN_SEMANTIC_ID_KEYS)
    {
        const bool page = name >= READ_ID_PAGES;
        *known = index != NULL;
        return *known ? id_value(from, page ? name - READ_ID_PAGE : name, page, out) : LITRYN_OK;
    }
    const litryn_u64 element = read_element(name);
    const unsigned what = read_what(name);
    if (what == READ_VALUE)
    {
        litryn_publishing_view view;
        char number[LITRYN_TYPOGRAPHY_NUMBER_SHOWN];
        const char *text = NULL;
        size_t length = 0;
        *known =
            from->graph && element && litryn_publishing_get(from->graph, &view) == LITRYN_OK &&
            litryn_typography_value_shown(&view, (size_t)(element - 1), number, &text, &length) &&
            (text != number || length < sizeof(number));
        return *known ? litryn_vector_append(out, text, length) : LITRYN_OK;
    }
    if (what == READ_STYLE || what == READ_TEXT_STYLE)
    {
        *known = true;
        bool changed = !element && from->style_count;
        for (size_t k = 0; !changed && k < from->style_count; ++k)
        {
            changed = from->styles[k] + 1 == element;
        }
        return changed ? litryn_vector_append(out, &(unsigned char){1}, 1) : LITRYN_OK;
    }
    if (what == READ_DATE)
    {
        const litryn_u32 date = litryn_typography_date(from->graph, from->date);
        *known = true;
        return litryn_vector_append(out, &date, sizeof(date));
    }
    if (what == READ_FIELD_PAGE)
    {
        /* Its key, then its page in the key's place. */
        const size_t had = out->length;
        const litryn_result s = element_field_key(from, element, out);
        if (s != LITRYN_OK)
        {
            return s == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : s;
        }
        *known = true;
        const char *page = litryn_semantic_page_of(from->pages, (const char *)out->data + had);
        out->length = had;
        return litryn_vector_append(out, page, strlen(page));
    }
    if (!index)
    {
        return LITRYN_OK;
    }
    if (what == READ_TITLE)
    {
        *known = true;
        return litryn_vector_append(out, index->title, strlen(index->title));
    }
    if (what == READ_LISTING)
    {
        *known = true;
        return listing_value(index, (unsigned)element, out);
    }
    const litryn_semantic_entry *e = litryn_semantic_find_element(index, element);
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
        char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
        litryn_semantic_page_entry(e, key);
        const char *page = litryn_semantic_page_of(from->pages, key);
        return litryn_vector_append(out, page, strlen(page));
    }
    size_t title_at;
    return what ? litryn_typography_reference_shown(e, what - 1, out, &title_at)
                : litryn_vector_append(out, e->number, strlen(e->number));
}

/* Whether name `name` reads a page, which its chunk's read names the reader of. */
static bool reads_page(litryn_u64 name)
{
    return name >= LITRYN_SEMANTIC_ID_KEYS
               ? name >= READ_ID_PAGES
               : read_what(name) == READ_ENTRY_PAGE || read_what(name) == READ_FIELD_PAGE;
}

/* The names of what the generated text or marker of `s`, `element`'s, read: at most two, 0 for
 * none. A \\let value's name read the value; an element's number or mark its own entry; a reference
 * what its id names, and of that what it shows, a page by the id; a generated item the item round
 * it. False for a text it cannot name what gives: what is read of an element with no number
 * (litryn_semantic_element). */
static bool names_read(litryn_u64 element, const litryn_typography_shape *s, litryn_u64 names[2])
{
    names[0] = names[1] = 0;
    if (s->shared_value)
    {
        names[0] = read_name(s->shared_value, READ_VALUE);
        return true;
    }
    switch (s->reads)
    {
        case LITRYN_TYPOGRAPHY_READS_NUMBER:
            names[0] = read_name(element, READ_NUMBER);
            return element != 0;
        case LITRYN_TYPOGRAPHY_READS_ID:
            names[0] = s->reference_key;
            names[1] = s->reference_show ? read_name(s->reference_target, s->reference_show) : 0;
            return !s->reference_show || s->reference_target;
        case LITRYN_TYPOGRAPHY_READS_ID_PAGE:
            names[0] = s->reference_key;
            names[1] = s->reference_key + READ_ID_PAGE;
            return true;
        case LITRYN_TYPOGRAPHY_READS_PAGE_COUNT:
            names[0] = litryn_semantic_id_key(LITRYN_SEMANTIC_PAGE_COUNT) + READ_ID_PAGE;
            return true;
        case LITRYN_TYPOGRAPHY_READS_PAGE:
            names[0] = read_name(element, READ_FIELD_PAGE);
            return element != 0;
        case LITRYN_TYPOGRAPHY_READS_TITLE:
            names[0] = read_name(0, READ_TITLE);
            return true;
        case LITRYN_TYPOGRAPHY_READS_DATE:
            names[0] = read_name(0, READ_DATE);
            return true;
        case LITRYN_TYPOGRAPHY_READS_OUTER:
            names[0] = read_name(s->reference_target, READ_NUMBER);
            return true;
        case LITRYN_TYPOGRAPHY_READS_ANSWER:
            return true; /* Recorded where it was asked. */
        default:
            return s->labelled; /* A generated item's marker, by its list's options alone. */
    }
}

/* What a node's generated text (its label, number or note mark, or a \\ref's text) read, as its
 * chunk's reads (names_read), which with the node's own options, or the call's that made it, alone
 * make the text. The chunk is the paragraph the text went to, or with none shown, the one open or
 * next. A text whose reads have no name declares nothing (litryn_content_realization_chunks). */
static litryn_result declare_read(builder *b, const frame *f, size_t bytes_before)
{
    const readings from = {.graph = b->type_request.publishing,
                           .index = semantics_of(b),
                           .pages = b->type_request.pages,
                           .authored = b->type_request.authored,
                           .story = b->type_request.story,
                           .date = b->type_request.baseline.date};
    litryn_u64 names[2] = {0};
    bool known = names_read(element_of(f), &f->shape, names);
    for (size_t k = 0; known && k < 2 && names[k]; ++k)
    {
        const size_t value = b->read_bytes.length;
        const bool page = reads_page(names[k]);
        const litryn_authored_handle reader = !page         ? litryn_authored_handle_null()
                                              : f->authored ? f->node
                                                            : caller_of(b, f);
        TRY(read_value(&from, names[k], &b->read_bytes, &known));
        known = known && (!page || litryn_authored_handle_is_valid(reader));
        TRY(known ? chunk_read_add(b, bytes_before, names[k],
                                   page ? (litryn_u64)reader.index + 1 : 0, value)
                  : LITRYN_OK);
    }
    b->undeclared |= !known;
    return LITRYN_OK;
}

/* The identity of a chunk made from an authored node, and of one made from a note's body where it
 * is collected, told by its kind, whose mark's node may make another. */
static litryn_u64 node_identity(litryn_authored_handle node)
{
    return (litryn_u64)node.index + 1;
}

static litryn_u64 note_identity(litryn_authored_handle node, bool endnote)
{
    return UINT64_C(1) << (endnote ? 34 : 33) | node_identity(node);
}

/* The identity of the node an occurrence's chunk is made from; zero for a body's own, and for one
 * the walks neither made nor stand in. */
static litryn_u64 identity_of(const builder *b, size_t occurrence)
{
    const size_t k = occurrence - b->identified; /* Modular: past them all before the first. */
    if (k < b->identities.length)
    {
        return ((const litryn_u64 *)b->identities.data)[k];
    }
    const open_identity *above = b->above.data;
    for (size_t i = 0; i < b->above.length; ++i)
    {
        if (above[i].occurrence == occurrence)
        {
            return above[i].identity;
        }
    }
    return 0;
}

/* The innermost body of the text open; NULL outside it. */
static const flow_body *flow_here(const builder *b)
{
    return b->flows.length ? (const flow_body *)b->flows.data + b->flows.length - 1 : NULL;
}

/* The space counting the marks of a note's kind, whose bodies the next one counts; the text's
 * bytes' for no note. */
static size_t note_space(const frame *f)
{
    const bool made = !f->authored;
    return f->core == LITRYN_AUTHORED_CORE_FOOTNOTE ||
                   (made && f->content.kind == LITRYN_CONTENT_FOOTNOTE)
               ? LITRYN_CONTENT_CHUNK_FOOTNOTE_MARKS
           : f->core == LITRYN_AUTHORED_CORE_ENDNOTE ||
                   (made && f->content.kind == LITRYN_CONTENT_ENDNOTE)
               ? LITRYN_CONTENT_CHUNK_ENDNOTE_MARKS
               : LITRYN_CONTENT_CHUNK_SOURCE;
}

/* The identity of the node the chunks of a node entered are made from: what stands in the innermost
 * body a walk may stop in is one, but for what another paragraph holds, and so is a collected note;
 * what stands inside any of them is made from that. */
static litryn_u64 made_from(const builder *b, const frame *f)
{
    if (f->authored && f->collected)
    {
        return note_identity(f->node, note_space(f) == LITRYN_CONTENT_CHUNK_ENDNOTE_MARKS);
    }
    const flow_body *in = flow_here(b);
    return f->authored && in && !in->whole && f->parent == in->occurrence
               ? node_identity(f->node)
               : identity_of(b, f->parent);
}

/* What a node entered counts for its run: a note's mark or its body, or that endnotes are
 * collected here, which one run does once, told apart from those before it. A note's body is told
 * by its mark's node alone, and what collects it by its own: neither names what stands in a
 * call. */
static litryn_result count_notes(builder *b, const frame *f, litryn_u64 identity)
{
    const size_t space = note_space(f);
    b->passed[space + f->collected] += space != LITRYN_CONTENT_CHUNK_SOURCE;
    b->undeclared |=
        f->call != SIZE_MAX &&
        (space != LITRYN_CONTENT_CHUNK_SOURCE || f->core == LITRYN_AUTHORED_CORE_ENDNOTES ||
         (!f->authored && f->content.kind == LITRYN_CONTENT_ENDNOTES));
    text_cut *run = b->cuts.length ? (text_cut *)b->cuts.data + b->cuts.length - 1 : NULL;
    if (run && f->core == LITRYN_AUTHORED_CORE_ENDNOTES)
    {
        b->undeclared |= (run->flags & LITRYN_CONTENT_CHUNK_COLLECTS) ||
                         run->state.place == LITRYN_ASSEMBLY_NOTE;
        run->flags |= LITRYN_CONTENT_CHUNK_COLLECTS;
    }
    const begun_note note = {.chunk = litryn_text_build_count(&b->flow.result->chunks),
                             .identity = identity};
    return f->authored && f->collected ? litryn_vector_append(&b->begun, &note, 1) : LITRYN_OK;
}

/* Whether bytes of the document are in the story's text where it is written. */
static bool in_text(const builder *b, const litryn_authored_origin *o)
{
    const size_t into = o->start - b->text_start; /* Modular: past its length before it. */
    return !o->source_entry && into <= b->text_length && o->length <= b->text_length - into;
}

/* Where the styles the run being made read begin (text_cut.styles). */
static size_t run_styles(const builder *b)
{
    return b->cuts.length ? ((const text_cut *)b->cuts.data)[b->cuts.length - 1].styles : 0;
}

/* The run being made reads style `name` (READ_STYLE), once. */
static litryn_result run_reads_style(builder *b, litryn_u64 name)
{
    const style_read own = {.name = name};
    const style_read *of = b->styles.data;
    size_t k = run_styles(b);
    while (k < b->styles.length && of[k].name != name)
    {
        ++k;
    }
    return k == b->styles.length ? litryn_vector_append(&b->styles, &own, 1) : LITRYN_OK;
}

/* The call an invocation entered is, met. What it made, or its stand-in, is made from its bytes and
 * what is declared of the names in them, which no edit elsewhere in the text changes
 * (litryn_content_drive_request.text), but for what styles give it: it may be refused for that. A
 * call written elsewhere is another text's to change, and one met before the last cut is an earlier
 * chunk's: neither is its chunk's alone. */
static litryn_result meet(builder *b, size_t number)
{
    litryn_content_calls *calls = &b->occurrences.calls;
    litryn_assembly_call call;
    litryn_content_node root;
    TRY(litryn_content_assembly_call(b->request->assembly, number - b->called, &call));
    TRY(litryn_content_inspect(call.value, litryn_content_root(call.value), &root));
    b->undeclared |= !in_text(b, &call.whole) || number < calls->before[LITRYN_TEXT_CALLS];
    const litryn_content_call_input input = {.generator = &root.generator,
                                             .inputs = call.inputs,
                                             .problem = call.problem,
                                             .issue = call.found ? &call.issue : NULL};
    const litryn_content_document_context *document = b->request->document;
    TRY(document && litryn_content_stand_in_of(document, call.invocation)
            ? run_reads_style(b, read_name(0, READ_STYLE))
            : LITRYN_OK);
    return litryn_content_calls_meet(calls, number, &input);
}

/* The problem of an object written at its column's edge where none stands, listed with what is made
 * here (litryn_typography_builder.edgeless). */
static litryn_result edgeless(builder *b)
{
    const litryn_typography_outcome why = b->typography.edgeless;
    if (why == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    b->typography.edgeless = LITRYN_TYPOGRAPHY_RESOLVED;
    litryn_content_issue issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                                  .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                          (unsigned)(why == LITRYN_TYPOGRAPHY_ANCHOR_CELL_SITE
                                                         ? LITRYN_PUBLISHING_HINT_ANCHOR_CELL
                                                         : LITRYN_PUBLISHING_HINT_ANCHOR_SITE),
                                  .label = ""};
    TRY(litryn_authored_result_whole(b->type_request.authored, b->typography.edgeless_at,
                                     &issue.origin));
    return litryn_content_calls_issue(&b->occurrences.calls, &issue);
}

/* Authored node `f` as its typography reads it. A \\blankline has nothing to read. */
static litryn_result read_authored(builder *b, frame *f)
{
    TRY(litryn_authored_result_node(b->type_request.authored, f->node, &f->shape.info));
    if (f->shape.info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info call;
        TRY(litryn_authored_result_construct(b->type_request.authored, f->node, &call));
        f->core = call.core_form;
        if (f->core == LITRYN_AUTHORED_CORE_BLANKLINE)
        {
            if (!call.complete || !call.has_name || f->shape.info.flags ||
                f->shape.info.issue_count || f->shape.info.child_count || f->shape.info.entry_count)
            {
                b->typography.resolution.outcome = LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE;
                b->typography.resolution.subject = f->node;
            }
            return LITRYN_OK;
        }
    }
    b->typography.note_collected = f->collected;
    const litryn_result built = litryn_typography_build_authored(
        &b->typography, f->node, f->context, &f->shape, &f->context);
    b->typography.note_collected = false;
    return built;
}

/* Whether a node made stands in the generated row being realized as one of its cells. */
static bool made_cell(const builder *b, const frame *f)
{
    return !f->authored && f->parent != SIZE_MAX && f->parent == b->generated_row &&
           f->content.kind != LITRYN_CONTENT_FORWARD;
}

/* The same of a node a call made: a generated row's cell (LANGUAGE §8), whose edge is its ordinal,
 * is one holding no text where *cell_blank. */
static litryn_result read_made(builder *b, frame *f, bool *cell_blank)
{
    TRY(made_cell(b, f)
            ? litryn_typography_build_cell(&b->typography, f->value, f->native, f->edge, cell_blank)
            : LITRYN_OK);
    b->typography.made = f->made;
    b->typography.caller = caller_of(b, f);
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
    return LITRYN_OK;
}

/* A node read where a heading is open, which is one paragraph: a block, a heading or what else has
 * a paragraph scope of its own, does not stand in it. One read in none may open it. */
static litryn_result read_in_heading(builder *b, const frame *f)
{
    const litryn_typography_context *own =
        litryn_typography_context_at(b->typography.result, f->context);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t scope = litryn_typography_scope(b->typography.result->store, own, f->context);
    if (b->heading && (f->shape.heading_level || scope != b->heading_scope))
    {
        b->flow.report.outcome = LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE;
    }
    else if (f->shape.heading_level)
    {
        b->heading = f->depth;
        b->heading_scope = scope;
        b->heading_ended = SIZE_MAX;
    }
    return LITRYN_OK;
}

static table_place table_now(const builder *b)
{
    return (table_place){.rows_seen = b->typography.rows_seen,
                         .cell_ordinal = b->typography.cell_ordinal};
}

/* A node entered read, before anything of the text is made of it: the occurrence it is, and its
 * shape and context as its typography gives them. All a document's text is refused for is refused
 * here, where a contents' entries are given their contexts (entry_context), or at the end of a
 * heading that is not one paragraph (heading_end). */
static litryn_result read_entered(builder *b, frame *f, litryn_content_occurrence *entered,
                                  bool *cell_blank)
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
    b->heading = f->depth > b->heading ? b->heading : 0;
    b->before = table_now(b);
    litryn_content_occurrence occurrence = {
        .owner = {.domain = f->authored ? LITRYN_FLOW_AUTHORED : LITRYN_FLOW_GENERATED,
                  .occurrence = f->occurrence},
        .parent = f->parent,
        .level = (litryn_u32)(f->depth - 1),
        .call = f->call,
        .invocation = f->invocation,
        .authored = f->node,
        .made = f->authored ? litryn_semantic_unmade() : f->made,
        .has_reference = f->has_reference,
        .placed = {.reference_call = f->has_reference ? f->reference_call : SIZE_MAX},
        .reference = f->reference};
    if (!f->authored)
    {
        ++b->report.work.native_visits;
        TRY(litryn_content_inspect(f->value, f->native, &f->content));
        occurrence.owner.construction = f->content.identity;
        occurrence.forward = f->content.kind == LITRYN_CONTENT_FORWARD;
        if (f->content.kind == LITRYN_CONTENT_AUTHORED || occurrence.forward)
        {
            occurrence.has_reference = true;
            occurrence.placed.reference_call = f->call;
            occurrence.reference = f->content.reference;
        }
    }
    else
    {
        ++b->report.work.authored_visits;
    }
    if (occurrence.placed.reference_call != SIZE_MAX)
    {
        /* Its call's number in the story, which its assembly may have counted from a cut. */
        occurrence.reference.identity = (litryn_u64)occurrence.placed.reference_call + 1;
    }
    b->report.subject = occurrence;
    b->report.has_occurrence = true;
    b->typography.owner = occurrence.owner;
    b->typography.level = occurrence.level;
    *entered = occurrence;
    if (!f->invocation && !occurrence.forward)
    {
        TRY(f->authored ? read_authored(b, f) : read_made(b, f, cell_blank));
        TRY(b->heading || f->shape.heading_level ? read_in_heading(b, f) : LITRYN_OK);
    }
    entered->context = f->context;
    return LITRYN_OK;
}

/* The styles whose values were read since the last asked (litryn_typography_builder.styles_read)
 * are the run's, and with node `f`, read then, what stands in it stands in them: in the text's own
 * node, all of the text. */
static litryn_result styles_read(builder *b, const frame *f)
{
    litryn_vector *read = &b->typography.styles_read;
    const bool text = f && f->parent == SIZE_MAX;
    for (size_t i = 0; i < read->length; ++i)
    {
        const size_t style = ((const size_t *)read->data)[i];
        const litryn_u64 name = read_name(style + 1, text ? READ_TEXT_STYLE : READ_STYLE);
        TRY(run_reads_style(b, name));
        if (f && f->authored && !text)
        {
            const style_read open = {
                .name = name, .reader = node_identity(f->node), .depth = f->depth};
            TRY(litryn_vector_append(&b->worn, &open, 1));
        }
    }
    litryn_vector_clear(read);
    return LITRYN_OK;
}

/* What the nodes at `depth` or deeper read of styles, which have ended, is no longer open. */
static void styles_ended(builder *b, size_t depth)
{
    const style_read *worn = b->worn.data;
    while (b->worn.length && worn[b->worn.length - 1].depth >= depth)
    {
        --b->worn.length;
    }
}

static litryn_result enter(builder *b, frame *f)
{
    litryn_content_occurrence occurrence = {0};
    litryn_authored_origin marker_origin = {0};
    bool cell_blank = false;
    f->occurrence = litryn_content_occurrences_count(&b->occurrences);
    TRY(f->parent == SIZE_MAX ? LITRYN_OK : styles_read(b, NULL));
    styles_ended(b, f->depth);
    TRY(read_entered(b, f, &occurrence, &cell_blank));
    TRY(styles_read(b, f));
    const bool persistent_empty = f->core == LITRYN_AUTHORED_CORE_BLANKLINE;
    if (persistent_empty)
    {
        TRY(litryn_authored_result_whole(b->type_request.authored, f->node, &marker_origin));
    }
    else if (f->authored && !f->invocation)
    {
        TRY(edgeless(b));
    }
    /* \\break(kind): the next paragraph of the text starts there (LANGUAGE "\\break"). */
    TRY(f->shape.break_kind ? litryn_text_flow_break(&b->flow, f->shape.break_kind) : LITRYN_OK);
    /* A generated row's cell but the first begins a paragraph, as a source row's `|` does, and one
     * holding no text is a generated no-break space line, as an empty bare cell of source is. */
    TRY(made_cell(b, f) && f->edge ? litryn_text_flow_boundary(&b->flow) : LITRYN_OK);
    if (f->invocation)
    {
        TRY(meet(b, f->call));
    }
    TRY(litryn_content_occurrences_add(&b->occurrences, &occurrence,
                                       !f->authored && f->collected ? f->mark : SIZE_MAX));
    if (!f->authored && !f->collected && note_space(f) != LITRYN_CONTENT_CHUNK_SOURCE)
    {
        TRY(litryn_content_occurrences_mark(&b->occurrences));
    }
    b->undeclared |= (occurrence.parent == SIZE_MAX) != (f->occurrence == 0);
    const litryn_u64 identity = made_from(b, f);
    TRY(litryn_vector_append(&b->identities, &identity, 1));
    TRY(count_notes(b, f, identity));
    b->flow.flow_context = f->context;
    b->flow.flow_owner = litryn_authored_handle_null();
    b->flow.identity = (litryn_flow_owner){.domain = LITRYN_FLOW_MIXED};
    TRY(litryn_text_flow_context(&b->flow, f->context));
    f->entered = true;
    if (cell_blank)
    {
        TRY(blank_line(b, occurrence.owner.occurrence, f->context));
    }
    const size_t bytes_before = litryn_text_itemization_length(b->flow.result);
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
        litryn_authored_origin whole;
        TRY(lines_origin(b, f->node, &whole));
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
        TRY(litryn_text_flow_inline_object(&b->flow, &fragment, whole, &object, NULL, 0));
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
        litryn_authored_origin whole;
        TRY(lines_origin(b, f->node, &whole));
        const unsigned place = f->shape.object_place;
        bool in_line = false;
        if (place & (LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE | LITRYN_TYPOGRAPHY_OBJECT_INSIDE |
                     LITRYN_TYPOGRAPHY_OBJECT_FREE))
        {
            TRY(litryn_text_flow_holds_text(&b->flow, &in_line));
            in_line = in_line || b->flow.heading_level;
        }
        if (in_line)
        {
            /* A margin note or a free object written after text of its paragraph (LANGUAGE §5), or
             * anywhere in a heading, which is one paragraph, stands in that line, its cell and box
             * empty, so it moves no text; it paints in the margin beside the line holding it, or a
             * free object at that line's column's left edge and top. One starting any other
             * paragraph is placed beside the line after it, as one on lines of its own is
             * (below). */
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
                .wrap = f->shape.object_wrap};
            object.resource = f->shape.object_resource;
            memcpy(object.digest, f->shape.object_digest, sizeof(object.digest));
            return litryn_text_flow_inline_object(&b->flow, &fragment, whole, &object, NULL, 0);
        }
        if (f->shape.figure_late)
        {
            /* Its caption comes first and is laid out above it. */
            b->late.pending = true;
            b->late.owner = occurrence.owner;
            b->late.node = f->node;
            b->late.context = f->context;
            b->late.origin = whole;
            b->late.shape = f->shape;
            b->late.first = litryn_text_itemization_paragraphs(b->flow.result);
            return LITRYN_OK;
        }
        TRY(litryn_text_flow_object(
            &b->flow, occurrence.owner, f->node, f->context, whole, f->shape.object_width,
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
        TRY(open_entries(b, f, occurrence.owner, NULL));
        /* A walk's authored one has them made after this (LITRYN_ASSEMBLY_ENTRIES). */
        while (b->contents.next && !(f->authored && b->request->assembly))
        {
            TRY(contents_entry(b));
        }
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
        TRY(litryn_text_flow_boundary(&b->flow));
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
    /* What it reads may give it no text now, and some later. */
    if (!f->shape.contents_of && (f->shape.generated_length || f->shape.marker_length ||
                                  f->shape.reads || f->shape.shared_value))
    {
        TRY(declare_read(b, f, bytes_before));
    }
    if (f->authored)
    {
        TRY(empty_cell(b, f, occurrence));
    }
    return begin_body(b, f, occurrence.owner, litryn_text_flow_mark_body(&b->flow));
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
        const size_t parent = c ? litryn_typography_parent(t->store, c, at) : at;
        if (parent != LITRYN_TYPOGRAPHY_NONE && parent >= at)
        {
            return false;
        }
        at = parent;
    }
    return false;
}

static litryn_result span_paragraph(builder *b, litryn_text_paragraph_record *p, unsigned span)
{
    litryn_publishing_paragraph spanned = *p->paragraph_defaults;
    spanned.span = span;
    spanned.specified |= 1u << LITRYN_PUBLISHING_SPAN;
    return set_paragraph(b, p, &spanned);
}

static void caption_nudge(litryn_text_paragraph_record *p,
                          const litryn_text_paragraph_record *object)
{
    p->object_nudged = true;
    p->object_nudge[0] = object->object_nudge[0];
    p->object_nudge[1] = object->object_nudge[1];
}

/* Of paragraphs [from, to), each object's made here and its caption's, the paragraphs beside it in
 * its figure's context, whichever comes first: they span its columns as one (a paragraph `span`),
 * and an object at its column's top or bottom, or in a margin, goes there with them
 * (litryn_text_paragraph.edge). */
static litryn_result mark_edges(builder *b, size_t from, size_t to)
{
    litryn_text_itemization *r = b->flow.result;
    const size_t count = litryn_text_itemization_paragraphs(r);
    litryn_text_cursor cursor = {0};
    for (size_t i = from;; ++i)
    {
        TRY(litryn_text_build_object(&r->chunks, i, &i));
        if (i >= to)
        {
            return LITRYN_OK;
        }
        litryn_text_paragraph object;
        litryn_text_paragraph_record *made = NULL;
        TRY(litryn_text_itemization_paragraph(r, &cursor, i, &object, &made));
        if (!made)
        {
            continue; /* Taken, marked with its caption when they were made. */
        }
        /* Its caption's paragraphs, [first, i) and (i, end). */
        size_t first = i;
        size_t end = i + 1;
        litryn_text_paragraph p;
        for (bool more = true; more && first > 0; first -= more)
        {
            TRY(litryn_text_itemization_paragraph(r, &cursor, first - 1, &p, NULL));
            more = !p.record->object && within_context(b, p.context, object.context);
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, more));
        }
        for (bool more = true; more && end < count; end += more)
        {
            TRY(litryn_text_itemization_paragraph(r, &cursor, end, &p, NULL));
            more = !p.record->object && within_context(b, p.context, object.context);
            TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, more));
        }
        const unsigned place = made->object_place;
        /* A figure's `x` and `y` move its caption's lines with its picture (LANGUAGE §5): each
         * paragraph of its caption, written before or after its picture, takes them. */
        const bool nudged = made->object_nudged && !(place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED);
        /* One at its column's top or bottom with a wrap takes no room in its text: no block of
         * its lines moves there, its box stands there (LANGUAGE "Text wrap"). */
        const bool wrapped =
            made->object_wrap.kind != LITRYN_PUBLISHING_WRAP_NONE &&
            (place & (LITRYN_TYPOGRAPHY_OBJECT_TOP | LITRYN_TYPOGRAPHY_OBJECT_BOTTOM));
        const unsigned char edge =
            wrapped                                    ? LITRYN_TEXT_EDGE_NONE
            : place & LITRYN_TYPOGRAPHY_OBJECT_TOP     ? LITRYN_TEXT_EDGE_TOP
            : place & LITRYN_TYPOGRAPHY_OBJECT_BOTTOM  ? LITRYN_TEXT_EDGE_BOTTOM
            : place & LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE ? LITRYN_TEXT_EDGE_OUTSIDE
            : place & LITRYN_TYPOGRAPHY_OBJECT_INSIDE  ? LITRYN_TEXT_EDGE_INSIDE
            : place & LITRYN_TYPOGRAPHY_OBJECT_FREE    ? LITRYN_TEXT_EDGE_FREE
                                                       : LITRYN_TEXT_EDGE_NONE;
        for (size_t j = first; j < end; ++j)
        {
            litryn_text_paragraph_record *q = NULL;
            TRY(litryn_text_itemization_paragraph(r, &cursor, j, &p, &q));
            if (!q)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* An object and its caption are one item's.
                                                       */
            }
            if (made->object_span)
            {
                TRY(span_paragraph(b, q, made->object_span));
            }
            if (nudged && j != i)
            {
                caption_nudge(q, made);
            }
            if (edge != LITRYN_TEXT_EDGE_NONE)
            {
                q->edge = edge;
            }
        }
    }
}

/* The chunks after this name nothing made before it but the story's own and what stands open in it
 * here, `depth` levels of it. */
static litryn_result cut_here(builder *b, size_t depth)
{
    litryn_text_itemization *r = b->flow.result;
    litryn_typography_store *store = b->typography.result->store;
    TRY(litryn_content_occurrences_cut(&b->occurrences, &r->chunks, r->chunk_allocator,
                                       litryn_typography_store_count(store), depth));
    return litryn_typography_store_cut(store, litryn_text_build_next(&r->chunks).occurrence);
}

static litryn_result walk(builder *b, size_t initial_context)
{
    const frame first = {.value = b->request->value,
                         .made = litryn_semantic_unmade(),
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
                      .made = litryn_semantic_unmade(),
                      .call = top->call,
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
                        TRY(litryn_text_flow_boundary(&b->flow));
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
    TRY(cut_here(b, 0));
    return mark_edges(b, 0, SIZE_MAX);
}

/* An occurrence entered that a walk may stop in begins (flow_body): the text's own, or what stands
 * in the innermost of them. A chunk is made from one of a body's children, but for one made whole
 * from its own: none is made from the other bodies' own node (*identity, made_from). */
static litryn_result open_flow(builder *b, const frame *f, litryn_u64 *identity)
{
    const flow_body *outer = flow_here(b);
    const litryn_authored_kind kind = f->shape.info.kind;
    flow_body entered = {
        .occurrence = f->occurrence, .context = f->context, .depth = f->depth, .begins = true};
    bool is = f->parent == SIZE_MAX;
    if (outer && f->authored && !f->invocation)
    {
        litryn_authored_core_form core = f->core;
        size_t in = f->parent;
        entered.whole = kind == LITRYN_AUTHORED_PARAGRAPH || core == LITRYN_AUTHORED_CORE_CONTENTS;
        if (kind == LITRYN_AUTHORED_CONTENT)
        {
            TRY(occurrence_core(b, in, &core));
            const litryn_content_occurrence *construct =
                litryn_content_occurrences_get(&b->occurrences, in);
            in = construct ? construct->parent : SIZE_MAX;
        }
        is = in == outer->occurrence &&
             (entered.whole ||
              (kind == LITRYN_AUTHORED_CONTENT &&
               (core == LITRYN_AUTHORED_CORE_BLOCK || core == LITRYN_AUTHORED_CORE_LIST ||
                core == LITRYN_AUTHORED_CORE_ITEM)) ||
              core == LITRYN_AUTHORED_CORE_ENDNOTES);
    }
    if (!is)
    {
        return LITRYN_OK;
    }
    *identity = entered.whole ? *identity : 0;
    return litryn_vector_append(&b->flows, &entered, 1);
}

/* The bodies entered at `depth` or deeper end (end_bodies). */
static litryn_result end_levels(builder *b, size_t depth)
{
    while (b->flows.length && flow_here(b)->depth >= depth)
    {
        --b->flows.length;
    }
    return end_bodies(b, depth);
}

/* Whether every body open but the text's own has shown something: the innermost, which is in the
 * others. What a body shows first stands with what it opened, its number or label. */
static bool bodies_shown(const builder *b)
{
    const open_body *last =
        b->bodies.length ? (const open_body *)b->bodies.data + b->bodies.length - 1 : NULL;
    return !last || last->story || !litryn_text_flow_body_empty(&b->flow, last->mark);
}

/* The chunks made since the last asked looked at: whether the text's are free objects alone. */
static litryn_result text_blank(builder *b)
{
    litryn_text_itemization *r = b->flow.result;
    litryn_text_cursor cursor = {0};
    for (const size_t count = litryn_text_build_count(&r->chunks); b->shown < count; ++b->shown)
    {
        if (!b->blank)
        {
            b->shown = count;
            break;
        }
        litryn_text_paragraph p;
        TRY(litryn_text_itemization_paragraph(r, &cursor, b->shown, &p, NULL));
        b->blank = free_object(&p);
    }
    return LITRYN_OK;
}

/* Whether a text shown as nothing after the last paragraph read for the one that is next. */
static bool read_ahead(const builder *b)
{
    const chunk_read *reads = b->reads.data;
    return b->reads.length &&
           reads[b->reads.length - 1].chunk >= litryn_text_build_count(&b->flow.result->chunks);
}

/* The state here, at a place of the innermost body, as a walk goes on from it (resume_state); none
 * unless every condition holds. A footnote's body goes on from nothing before it. */
static resume_state resume_here(const builder *b, litryn_assembly_place place, bool footnote)
{
    resume_state s;
    memset(&s, 0, sizeof(s));
    const litryn_text_flow_builder *f = &b->flow;
    const litryn_text_itemization *r = f->result;
    const flow_body *body = f->paragraph == SIZE_MAX ? flow_here(b) : NULL;
    const litryn_typography_store *store = b->typography.result->store;
    const litryn_typography_context *own =
        body ? litryn_typography_context_at(b->typography.result, body->context) : NULL;
    if (!own || b->undeclared || b->late.pending || b->generated_row != SIZE_MAX || f->pending ||
        f->group != SIZE_MAX || f->deferring || f->keepable || f->heading_level || f->list_marker ||
        f->inline_only || f->flow_context != body->context ||
        f->paragraph_scope != litryn_typography_scope(store, own, body->context) ||
        f->paragraph_defaults != own->paragraph_defaults ||
        !litryn_composition_spec_same(&f->paragraph_composition, &own->paragraph_composition) ||
        f->lone_placement != own->lone_placement || r->items.length || r->mappings.length ||
        r->bytes.length || r->open.record || r->ended || !bodies_shown(b) || read_ahead(b))
    {
        return s;
    }
    bool lead = false;
    const bool continues = !footnote && litryn_text_flow_continues(f, f->paragraph_scope, &lead);
    s.place = (unsigned char)place;
    s.generated_cr = f->generated_cr;
    s.pending_break = f->pending_break;
    s.continues = (unsigned char)(continues + lead);
    s.unindent = !footnote && litryn_text_flow_unindents(f, body->context);
    s.separated = f->separated;
    s.empty = b->blank;
    s.generated_lines = (unsigned char)f->generated_lines;
    s.least = place == LITRYN_ASSEMBLY_ENTRY ? b->contents.least : 0;
    s.depth = (unsigned)(body->depth - 1);
    s.gradients = litryn_typography_gradient_count(b->typography.result);
    return s;
}

/* Before what comes next in the innermost body: a paragraph left open in another scope than the
 * body's ends, as the next one's own context would end it, and the flow is in the body's. */
static litryn_result settle(builder *b)
{
    litryn_text_flow_builder *f = &b->flow;
    const flow_body *body = flow_here(b);
    const litryn_typography_context *own =
        litryn_typography_context_at(b->typography.result, body->context);
    if (!own || f->heading_level || f->inline_only ||
        (f->paragraph != SIZE_MAX &&
         f->paragraph_scope ==
             litryn_typography_scope(b->typography.result->store, own, body->context)))
    {
        return LITRYN_OK;
    }
    f->flow_context = body->context;
    return litryn_text_flow_context(f, body->context);
}

/* Before a note's body, or past the last, where context `index`'s body collects them: the paragraph
 * open complete and that body's scope taken again, with no boundary: the note's own scope then
 * gives the one it gives after any other (litryn_text_flow_rescope). A footnote's text is set apart
 * from what it is collected after, nothing of which goes on into it. */
static litryn_result before_note(builder *b, size_t index, bool footnote)
{
    TRY(litryn_text_flow_rescope(&b->flow, index));
    if (footnote)
    {
        b->flow.separated = b->flow.generated_cr = false;
        b->flow.generated_lines = 0;
        b->flow.pending_break = 0;
    }
    return LITRYN_OK;
}

/* Before event `e` at a place of the innermost body, one at `depth`: the text cut there where a
 * walk may stop (resume_here), once after each chunk, its first place met then. The bytes before
 * each cut are more than before the one ahead of it, but after a note's or an entry's, which stand
 * together at the end of what has them. *stands: a cut is at this place. */
static litryn_result cut_at(builder *b, const litryn_assembly_event *e, size_t depth, bool *stands)
{
    const size_t chunk = litryn_text_build_count(&b->flow.result->chunks);
    const size_t source = e->at - b->text_start;
    const text_cut *last =
        b->cuts.length ? (const text_cut *)b->cuts.data + b->cuts.length - 1 : NULL;
    if (!last || last->chunk == chunk)
    {
        *stands = last && last->state.place == e->place && last->state.depth + 1 == depth &&
                  last->before[LITRYN_CONTENT_CHUNK_SOURCE] == source;
        return LITRYN_OK;
    }
    const size_t before = last->before[LITRYN_CONTENT_CHUNK_SOURCE];
    if (source < before || (source == before && last->state.place != LITRYN_ASSEMBLY_NOTE &&
                            last->state.place != LITRYN_ASSEMBLY_ENTRY))
    {
        return LITRYN_OK;
    }
    TRY(text_blank(b));
    text_cut cut = {.state =
                        resume_here(b, e->place, e->kind == LITRYN_ASSEMBLY_NOTES && !e->endnotes),
                    .chunk = chunk,
                    .flags = LITRYN_CONTENT_CHUNK_CUT};
    if (cut.state.place == LITRYN_ASSEMBLY_NOWHERE)
    {
        return LITRYN_OK;
    }
    b->passed[LITRYN_CONTENT_CHUNK_SOURCE] = source;
    memcpy(cut.before, b->passed, sizeof(cut.before));
    TRY(cut_here(b, cut.state.depth));
    TRY(styles_read(b, NULL));
    styles_ended(b, depth + 1);
    cut.styles = b->styles.length;
    TRY(litryn_vector_append(&b->styles, b->worn.data, b->worn.length));
    *stands = true;
    return litryn_vector_append(&b->cuts, &cut, 1);
}

/* Before event `e`: the bodies it stands past end, and where it has a place in the innermost open
 * the text may be cut (cut_at). *stands: a cut is at its place. */
static litryn_result arrive(builder *b, const litryn_assembly_event *e, bool *stands)
{
    *stands = false;
    const bool entering = e->kind == LITRYN_ASSEMBLY_ENTER;
    /* A gap is in its parent's body, whose occurrence its event names. */
    TRY(end_levels(b,
                   entering || e->kind == LITRYN_ASSEMBLY_HEADING_END ? e->depth : e->depth + 1));
    const flow_body *body = flow_here(b);
    const bool here = body && e->parent == body->occurrence;
    const size_t depth = here ? body->depth : 0;
    if (e->kind == LITRYN_ASSEMBLY_NOTES)
    {
        const size_t marks =
            e->endnotes ? LITRYN_CONTENT_CHUNK_ENDNOTE_MARKS : LITRYN_CONTENT_CHUNK_FOOTNOTE_MARKS;
        const litryn_content_occurrence *in =
            litryn_content_occurrences_get(&b->occurrences, e->parent);
        if (!in)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (b->passed[marks] == b->passed[marks + 1])
        {
            return LITRYN_OK; /* None left. */
        }
        TRY(before_note(b, in->context, !e->endnotes));
        return here && e->place != LITRYN_ASSEMBLY_NOWHERE ? cut_at(b, e, depth, stands)
                                                           : LITRYN_OK;
    }
    /* The first entry stands with what came before its contents, which may list none. */
    if (!here || e->place == LITRYN_ASSEMBLY_NOWHERE ||
        (e->kind == LITRYN_ASSEMBLY_ENTRIES && (!b->contents.next || b->contents.first)))
    {
        return LITRYN_OK;
    }
    TRY(settle(b));
    return cut_at(b, e, depth, stands);
}

/* The story's number of a call its assembly numbers `index`, SIZE_MAX for none. */
static size_t called_at(const builder *b, size_t index)
{
    return index == SIZE_MAX ? index : b->called + index;
}

/* The node event `e` enters, to be read in `context`, that of what it stands in. */
static litryn_result event_frame(const builder *b, const litryn_assembly_event *e, size_t context,
                                 frame *out)
{
    *out = (frame){.authored = e->authored,
                   .collected = e->collected,
                   .mark = e->mark,
                   .made = e->made,
                   .node = e->node,
                   .native = e->native,
                   .invocation = e->invocation,
                   .call = called_at(b, e->call),
                   .parent = e->parent,
                   .edge = e->edge,
                   .depth = e->depth,
                   .context = context,
                   .occurrence = e->occurrence,
                   .has_reference = e->has_reference,
                   .reference_call = called_at(b, e->reference_call),
                   .reference = e->reference};
    if (e->authored)
    {
        return LITRYN_OK;
    }
    litryn_assembly_call call;
    TRY(litryn_content_assembly_call(b->request->assembly, e->value, &call));
    out->value = call.value;
    return LITRYN_OK;
}

/* What the typography or the text refused, told in the report. */
static void report_refusal(builder *b)
{
    const litryn_typography_resolution *t = &b->typography.resolution;
    b->report.authored_subject = t->subject;
    b->report.typography_outcome = t->outcome;
    b->report.quantity_outcome = t->quantity_outcome;
    b->report.property = t->property;
    if (t->outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b->report.outcome = t->outcome == LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE
                                ? LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT
                                : LITRYN_CONTENT_REALIZE_INVALID_PRESENTATION;
    }
    else if (b->flow.report.outcome != LITRYN_TEXT_ITEMIZED)
    {
        b->report.outcome = b->flow.report.outcome == LITRYN_TEXT_ITEMIZE_INLINE_ONLY
                                ? LITRYN_CONTENT_REALIZE_INLINE_ONLY
                                : LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT;
    }
}

/* Whether the builder refused what it was given, or parts of it. */
static bool refused(const builder *b)
{
    return b->look.parted || b->report.outcome != LITRYN_CONTENT_REALIZED ||
           b->typography.resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED ||
           b->flow.report.outcome != LITRYN_TEXT_ITEMIZED;
}

/* What was refused last told (litryn_content_refused_fn): mended, the builder goes on as if nothing
 * had been, though what it makes is never taken; else the look is over, and nothing more told. */
static litryn_result tell(builder *b)
{
    look *k = &b->look;
    if (k->over)
    {
        return LITRYN_OK;
    }
    report_refusal(b);
    if (!k->told)
    {
        k->told = true;
        k->report = b->report;
        k->resolution = b->typography.resolution;
        k->flow = b->flow.report.outcome;
    }
    litryn_content_realize_report told = b->report;
    told.work = (litryn_content_realize_work){0};
    if (told.has_occurrence && told.subject.call != SIZE_MAX)
    {
        told.subject.call -= b->called;
    }
    bool mended = false;
    const litryn_content_realize_request *q = b->request;
    const litryn_result s = q->refused(q->user, q->assembly, &told, &mended);
    k->over = !mended;
    if (s == LITRYN_OK && mended)
    {
        b->report.outcome = LITRYN_CONTENT_REALIZED;
        b->flow.report.outcome = LITRYN_TEXT_ITEMIZED;
        litryn_typography_go_on(&b->typography);
        b->type_request.publishing = q->document->publishing;
    }
    return s;
}

/* What the construct being read is refused for in one of its parts (litryn_typography_request). */
static litryn_result part_refused(void *user, bool *again)
{
    builder *b = user;
    litryn_typography_shape *const shape = b->typography.shape;
    const litryn_result s = tell(b);
    *again = s == LITRYN_OK && !b->look.over;
    b->look.parted = *again && !b->look.on;
    b->typography.shape = shape;
    return s;
}

/* A heading ended. One that is not one paragraph is refused at what ended its first (a shared
 * value's blank line), or at the last thing in it, and the text behind it is set on, for what else
 * it is refused for. */
static litryn_result heading_end(builder *b)
{
    const litryn_result s = litryn_text_flow_heading(&b->flow, 0);
    if (s != LITRYN_OK || !refused(b))
    {
        return s;
    }
    const litryn_content_occurrence *at =
        litryn_content_occurrences_get(&b->occurrences, b->heading_ended);
    b->report.subject = at ? *at : b->report.subject;
    return b->request->refused ? tell(b) : s;
}

/* An assembly event realized, once what it stands past has ended (arrive). */
static litryn_result realize_event(builder *b, const litryn_assembly_event *e, size_t initial)
{
    const litryn_content_occurrence *parent =
        litryn_content_occurrences_get(&b->occurrences, e->parent);
    if (e->parent != SIZE_MAX && !parent)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t parent_context = e->parent == SIZE_MAX ? initial : parent->context;
    if (e->kind == LITRYN_ASSEMBLY_NOTES)
    {
        return LITRYN_OK;
    }
    if (e->kind == LITRYN_ASSEMBLY_ENTRIES)
    {
        return b->contents.next ? contents_entry(b) : LITRYN_OK;
    }
    if (e->kind == LITRYN_ASSEMBLY_HEADING_END)
    {
        return heading_end(b);
    }
    if (e->kind != LITRYN_ASSEMBLY_ENTER)
    {
        /* A gap is its parent's: a paragraph it opens, as after a block, is in that context,
         * never in the last one entered (a table's cell). */
        b->flow.flow_context = parent_context;
        TRY(litryn_text_flow_context(&b->flow, parent_context));
        if (e->kind == LITRYN_ASSEMBLY_SEPARATOR)
        {
            return litryn_text_flow_boundary(&b->flow);
        }
        const litryn_typography_fragment fragment = {
            .owner = {.domain = LITRYN_FLOW_SOURCE_TRIVIA, .occurrence = e->parent},
            .text = litryn_authored_handle_null(),
            .context = parent_context,
            .authored = {
                .kind = LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE, .value = ' ', .origin = e->origin}};
        return litryn_text_flow_fragment(&b->flow, &fragment);
    }
    frame f;
    TRY(event_frame(b, e, parent_context, &f));
    if (e->occurrence != litryn_content_occurrences_count(&b->occurrences))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(enter(b, &f));
    if (b->flow.heading_level && b->heading_ended == SIZE_MAX &&
        b->flow.paragraph != b->flow.heading_first &&
        litryn_text_itemization_paragraphs(b->flow.result) > b->flow.heading_first)
    {
        b->heading_ended = e->occurrence;
    }
    return open_flow(b, &f, (litryn_u64 *)b->identities.data + b->identities.length - 1);
}

/* Whether event `e`, realized once, is to be again: a \\contents has entries left. */
static bool again(const builder *b, const litryn_assembly_event *e)
{
    return e->kind == LITRYN_ASSEMBLY_ENTRIES && b->contents.next;
}

/* The text entered: its first cut, from which a walk of all of it goes on, reading the gap before
 * its first child again. */
static litryn_result text_entered(builder *b)
{
    const litryn_content_occurrence *text = litryn_content_occurrences_get(&b->occurrences, 0);
    if (!text || !litryn_authored_handle_is_valid(text->authored))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin body;
    TRY(litryn_content_text_extent(b->type_request.authored, text->authored, &body));
    b->text_start = b->result->text_start = body.start;
    b->text_length = body.length;
    const text_cut first = {.state = resume_here(b, LITRYN_ASSEMBLY_GAP, false),
                            .flags = LITRYN_CONTENT_CHUNK_CUT};
    TRY(cut_here(b, 0));
    return litryn_vector_append(&b->cuts, &first, 1);
}

/* The flow's end, once every event is realized. */
static litryn_result walk_end(builder *b)
{
    TRY(end_levels(b, 0));
    TRY(styles_read(b, NULL));
    TRY(litryn_text_flow_finish(&b->flow));
    b->passed[LITRYN_CONTENT_CHUNK_SOURCE] = b->text_length;
    return cut_here(b, 0);
}

/* The document's own declarations read, and the context its text stands in. */
static litryn_result root_context(builder *b, size_t *out)
{
    TRY(litryn_typography_build_root(&b->typography));
    b->root = b->typography.root_content;
    b->configuration = b->typography.configuration;
    litryn_typography_shape shape;
    b->typography.owner =
        (litryn_flow_owner){.domain = LITRYN_FLOW_AUTHORED, .occurrence = SIZE_MAX};
    TRY(litryn_typography_build_authored(&b->typography, b->root, 0, &shape, out));
    b->typography.root_content =
        litryn_authored_handle_null(); /* Applied once, never on forwarding. */
    return LITRYN_OK;
}

static look_level *look_at(const builder *b, size_t i)
{
    return (look_level *)b->look.levels.data + i;
}

/* Whether what a frame entered stands in as its bytes now, or is written in what does: a body
 * collected apart from its mark is written where that is, and what a call made where the call is.
 */
static litryn_result stands_in(const builder *b, const frame *f, bool *out)
{
    litryn_authored_handle node = f->node;
    litryn_result s = LITRYN_OK;
    if (!f->authored)
    {
        litryn_assembly_call call;
        s = litryn_content_assembly_call(b->request->assembly, f->call - b->called, &call);
        node = s == LITRYN_OK ? call.invocation : node;
    }
    *out = false;
    while (s == LITRYN_OK && !*out && litryn_authored_handle_is_valid(node))
    {
        *out = litryn_content_stand_in_of(b->request->document, node) != NULL;
        const bool apart = !f->authored || f->collected;
        s = apart ? litryn_publishing_call_around(b->type_request.authored, node, &node)
                  : LITRYN_OK;
        node = apart ? node : litryn_authored_handle_null();
    }
    return s;
}

/* The levels open in occurrence `in`, as the walk entered them. */
static litryn_result look_open(builder *b, size_t in)
{
    look *k = &b->look;
    const litryn_content_occurrence *o = litryn_content_occurrences_get(&b->occurrences, in);
    const size_t count = o ? (size_t)o->level + 1 : 0;
    TRY(litryn_vector_reserve(&k->levels, count));
    k->levels.length = count;
    for (size_t i = count; i--;)
    {
        if (!o || o->level != i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_authored_core_form core;
        TRY(occurrence_core(b, o->owner.occurrence, &core));
        const bool authored = o->owner.domain == LITRYN_FLOW_AUTHORED;
        *look_at(b, i) = (look_level){.entered = {.authored = authored,
                                                  .invocation = o->invocation,
                                                  .collected = litryn_authored_core_note(core),
                                                  .node = o->authored,
                                                  .call = o->call,
                                                  .parent = o->parent,
                                                  .context = o->context,
                                                  .occurrence = o->owner.occurrence,
                                                  .depth = i + 1,
                                                  .has_reference = o->has_reference,
                                                  .reference_call = o->placed.reference_call,
                                                  .reference = o->reference},
                                      .before = table_now(b),
                                      .known = authored};
        o = litryn_content_occurrences_get(&b->occurrences, o->parent);
    }
    return LITRYN_OK;
}

/* The node event `e` enters, not read yet, the innermost level, the table's place `before` it. */
static litryn_result look_enter(builder *b, const litryn_assembly_event *e, table_place before)
{
    look *k = &b->look;
    TRY(litryn_vector_reserve(&k->levels, k->levels.length + 1));
    look_level *l = look_at(b, k->levels.length++);
    *l = (look_level){.before = before, .known = true};
    TRY(event_frame(b, e, 0, &l->entered));
    /* A call that stood in when the walk met it is entered as one that made its bytes. */
    return (e->authored && !e->invocation) || e->collected ? stands_in(b, &l->entered, &l->passed)
                                                           : LITRYN_OK;
}

/* The outermost level that stands in now passed, and with it all in it; *passed where there is
 * one. A row passed for what its own reading was refused for is counted as entered. */
static litryn_result look_pass(builder *b, bool *passed)
{
    look *k = &b->look;
    *passed = false;
    for (size_t i = 0; i < k->levels.length && !*passed; ++i)
    {
        look_level *l = look_at(b, i);
        TRY(l->passed ? LITRYN_OK : stands_in(b, &l->entered, &l->passed));
        *passed = l->passed;
        if (*passed && i == k->at && l->entered.core == LITRYN_AUTHORED_CORE_ROW)
        {
            litryn_typography_pass_row(&b->typography, l->before.rows_seen);
        }
        k->levels.length = *passed ? i + 1 : k->levels.length;
    }
    return LITRYN_OK;
}

/* The contexts of the entries a contents lists read, none of them made. */
static litryn_result look_entries(builder *b, const frame *f, litryn_flow_owner owner)
{
    TRY(open_entries(b, f, owner, NULL));
    while (b->contents.next)
    {
        size_t context;
        TRY(entry_context(b, b->contents.next, &context));
        b->contents.first = false;
        TRY(next_entry(b));
    }
    return LITRYN_OK;
}

/* The levels from `from` on read, each in the context of the one it stands in, the text's own in
 * the document's, until one is refused (look.at). What a call made of which the walk had entered
 * some is passed: only the call tells it. */
static litryn_result look_read(builder *b, size_t from)
{
    look *k = &b->look;
    k->at = SIZE_MAX;
    if (!from)
    {
        b->report.has_occurrence = false;
        TRY(root_context(b, &k->initial));
    }
    for (size_t i = from; i < k->levels.length; ++i)
    {
        look_level *l = look_at(b, i);
        if (!l->known)
        {
            l->passed = true;
            k->levels.length = i + 1;
            return LITRYN_OK;
        }
        k->at = i;
        b->typography.rows_seen = l->before.rows_seen;
        b->typography.cell_ordinal = l->before.cell_ordinal;
        l->entered.context = i ? look_at(b, i - 1)->entered.context : k->initial;
        l->entered.shape = (litryn_typography_shape){0};
        litryn_content_occurrence occurrence = {0};
        bool blank = false;
        TRY(read_entered(b, &l->entered, &occurrence, &blank));
        TRY(l->entered.shape.contents_of ? look_entries(b, &l->entered, occurrence.owner)
                                         : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* On once what was refused last is mended: the level that stands in for it is passed. With none
 * that does, an option the level refused read is left out, or what stands in is inside it (a
 * figure's caption): it is read again, and what is refused then is told, until nothing is. Those
 * round it were read without a refusal, so without that option. */
static litryn_result look_on(builder *b)
{
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && !b->look.over)
    {
        bool passed = false;
        s = look_pass(b, &passed);
        s = s == LITRYN_OK && !passed ? look_read(b, b->look.at) : s;
        if (s != LITRYN_OK || !refused(b))
        {
            break;
        }
        s = tell(b);
    }
    return s;
}

/* A look begun at event `e`, where the walk was refused, or parts of what it entered were. */
static litryn_result look_begin(builder *b, const litryn_assembly_event *e)
{
    look *k = &b->look;
    const table_place before = b->before;
    litryn_result s = litryn_vector_init(&k->levels, b->bodies.allocator, sizeof(look_level),
                                         _Alignof(look_level));
    s = s == LITRYN_OK && !k->parted ? tell(b) : s;
    k->on = true;
    k->parted = false;
    if (s != LITRYN_OK || k->over)
    {
        return s;
    }
    TRY(look_open(b, e->parent));
    TRY(e->kind == LITRYN_ASSEMBLY_ENTER ? look_enter(b, e, before) : LITRYN_OK);
    k->at = k->levels.length - 1; /* That, or the \\contents whose entry was refused. */
    return look_on(b);
}

/* The look on at the text's next event `e`. */
static litryn_result look_event(builder *b, const litryn_assembly_event *e)
{
    look *k = &b->look;
    if (e->kind != LITRYN_ASSEMBLY_ENTER)
    {
        return LITRYN_OK;
    }
    const size_t in = e->depth - 1;
    k->levels.length = k->levels.length < in ? k->levels.length : in;
    if (k->levels.length < in || (in && look_at(b, in - 1)->passed))
    {
        return LITRYN_OK; /* In what is passed. */
    }
    TRY(look_enter(b, e, table_now(b)));
    litryn_result s = look_at(b, in)->passed ? LITRYN_OK : look_read(b, in);
    if (s != LITRYN_OK || !refused(b))
    {
        return s;
    }
    s = tell(b);
    return s == LITRYN_OK ? look_on(b) : s;
}

/* A text ended with `s` of which something was told (tell): the builder's report and outcomes are
 * the first refusal's again. One that ran out of the realization's work or storage has told what it
 * met before. */
static litryn_result told_end(builder *b, litryn_result s)
{
    const look *k = &b->look;
    if (!k->told)
    {
        return s;
    }
    litryn_content_storage *held = &b->result->storage;
    const bool limited =
        !held->allocation_failed && (s == LITRYN_ERROR_LIMIT || held->storage_limit);
    held->storage_limit = held->storage_limit && !limited;
    b->report = k->report;
    b->typography.resolution = k->resolution;
    b->flow.report.outcome = k->flow;
    return limited ? LITRYN_OK : s;
}

/* The text's event `e` realized, its own Content standing in context `initial`. */
static litryn_result walk_event(builder *b, const litryn_assembly_event *e, size_t initial)
{
    bool stands = false;
    do
    {
        TRY(arrive(b, e, &stands));
        TRY(realize_event(b, e, initial));
    } while (again(b, e));
    return e->parent == SIZE_MAX && e->kind == LITRYN_ASSEMBLY_ENTER ? text_entered(b) : LITRYN_OK;
}

/* The text's events realized, and from one that is refused on only read (look). */
static litryn_result walk_assembly(builder *b, size_t initial)
{
    const litryn_content_assembly *assembly = b->request->assembly;
    const size_t count = litryn_content_assembly_event_count(assembly);
    litryn_assembly_event e = {0};
    litryn_result s = LITRYN_OK;
    size_t i = 0;
    for (; s == LITRYN_OK && i < count && !refused(b); ++i)
    {
        s = litryn_content_assembly_event(assembly, i, &e);
        s = s == LITRYN_OK ? walk_event(b, &e, initial) : s;
    }
    s = s == LITRYN_OK && !refused(b) ? walk_end(b) : s;
    const bool looks = s == LITRYN_OK && refused(b) && b->request->refused && !b->look.over;
    s = looks ? look_begin(b, &e) : s;
    for (; looks && s == LITRYN_OK && i < count && !b->look.over; ++i)
    {
        s = litryn_content_assembly_event(assembly, i, &e);
        s = s == LITRYN_OK ? look_event(b, &e) : s;
    }
    s = told_end(b, s);
    return s == LITRYN_OK && !refused(b) ? mark_edges(b, 0, SIZE_MAX) : s;
}

/* A realization's text and its contexts done: read alone from here. */
static litryn_result seal(litryn_content_realization *result)
{
    const size_t end = litryn_text_build_next(&result->items->chunks).occurrence;
    const litryn_result status = litryn_typography_store_finish(result->typography->store, end);
    return status == LITRYN_OK ? litryn_text_itemization_seal(result->items) : status;
}

static litryn_result build(builder *b, litryn_allocator allocator)
{
    TRY(litryn_vector_init(&b->bindings, allocator, sizeof(litryn_content_binding),
                           _Alignof(litryn_content_binding)));
    TRY(litryn_vector_init(&b->stack, allocator, sizeof(frame), _Alignof(frame)));
    TRY(litryn_vector_init(&b->bodies, allocator, sizeof(open_body), _Alignof(open_body)));
    TRY(litryn_vector_init(&b->flows, allocator, sizeof(flow_body), _Alignof(flow_body)));
    TRY(bindings(b));
    b->typography.resolution.subject = litryn_authored_handle_null();
    b->typography.resolution.property = LITRYN_TYPOGRAPHY_PROPERTY_COUNT;
    b->typography.request = &b->type_request;
    b->typography.budget = &b->report.work.flow;
    b->typography.root_content = litryn_authored_handle_null();
    b->typography.configuration = litryn_authored_handle_null();
    /* Its contexts may be held past this realization (a view): as for chunks below, never the
     * bounded allocator, and charged to it once built. */
    const litryn_allocator lasting = litryn_allocator_is_valid(b->request->text.chunks)
                                         ? b->request->text.chunks
                                         : b->result->storage.allocator;
    TRY(litryn_typography_build_init(&b->typography, allocator, lasting));
    TRY(litryn_typography_build_baseline(&b->typography));
    size_t initial = 0;
    if (b->request->document != NULL)
    {
        TRY(root_context(b, &initial));
    }
    if (b->context_only)
    {
        return LITRYN_OK;
    }
    b->flow.source = b->type_request.source;
    b->flow.budget = &b->report.work.flow;
    b->flow.inline_only = b->request->inline_only;
    litryn_allocator text;
    TRY(litryn_content_storage_text(&b->result->storage, lasting, &text));
    TRY(litryn_text_flow_init(&b->flow, text, b->typography.result));
    b->flow.locate = b->request->text.locate;
    b->flow.locate_user = b->request->text.locate_user;
    TRY(litryn_text_flow_offer(&b->flow, b->request->text.previous, 0,
                               litryn_text_sequence_count(b->request->text.previous)));
    TRY(litryn_text_itemization_lasting(b->flow.result, lasting));
    return b->request->assembly != NULL ? walk_assembly(b, initial) : walk(b, initial);
}

/* Whether a realization's records lie in its chunks alone. Its tables and gradients are its
 * contexts' (the typography's store), which a chunk made again shares. */
static bool chunked_alone(const builder *b, const litryn_content_realization *r)
{
    return !b->undeclared && r->items->ended;
}

/* An authored paragraph can own a place without any supplied text.
 * Its occurrence names both the node the driver should invalidate
 * and where to resume the walk that replaces it. */
static size_t paragraph_occurrence(const litryn_text_place *at)
{
    const litryn_text_paragraph p = litryn_text_place_paragraph(at);
    return p.record && p.identity.domain == LITRYN_FLOW_AUTHORED &&
                   (p.record->transient || p.record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
               ? p.identity.occurrence
               : SIZE_MAX;
}

/* The identity of the node the chunk at `at` is made from: the first its suppliers have in order
 * (what a body writes between its children is none's), else the one of its empty paragraph. */
static litryn_u64 chunk_identity(const builder *b, const litryn_text_place *at)
{
    litryn_u64 identity = 0;
    for (size_t k = 0; !identity && k < at->chunk->supplier_count; ++k)
    {
        identity = identity_of(b, litryn_text_place_supplier(at, k).owner.occurrence);
    }
    return identity ? identity : identity_of(b, paragraph_occurrence(at));
}

/* Which of a builder's cuts, notes, reads and styles read what is declared next is past; `refused`
 * where a chunk supplied by nodes does not know its extents, which no edit could move. */
typedef struct declare_cursor
{
    size_t cut, note, read, styles;
    bool refused;
} declare_cursor;

/* Chunk `i`, at `at`, declared: what it is made from, what its run counts when it is the first, its
 * flags, what it hands on (the state of a cut after it) and its reads. */
static litryn_result declare_chunk(const builder *b, litryn_driver_build *build,
                                   const litryn_text_place *at, size_t i, declare_cursor *c)
{
    c->refused = at->chunk->supplier_count && !at->chunk->reaches;
    if (c->refused)
    {
        return LITRYN_OK;
    }
    static const resume_state none = {0};
    const text_cut *cuts = b->cuts.data;
    while (c->cut + 1 < b->cuts.length && cuts[c->cut + 1].chunk <= i)
    {
        ++c->cut;
    }
    const text_cut *run = &cuts[c->cut];
    const text_cut *next = c->cut + 1 < b->cuts.length ? run + 1 : NULL;
    const bool first = run->chunk == i;
    size_t count[LITRYN_DRIVER_SPACES] = {0};
    for (size_t k = 0; first && k < LITRYN_DRIVER_SPACES; ++k)
    {
        count[k] = (next ? next->before : b->passed)[k] - run->before[k];
    }
    const litryn_u64 identity = chunk_identity(b, at);
    litryn_result status = litryn_driver_build_chunk(
        build, identity, count, next && next->chunk == i + 1 ? &next->state : &none);
    status =
        status == LITRYN_OK ? litryn_driver_build_flags(build, first ? run->flags : 0) : status;
    /* A note is found by its body's first chunk, which what stood before it may have begun. */
    const begun_note *notes = b->begun.data;
    for (; status == LITRYN_OK && c->note < b->begun.length && notes[c->note].chunk <= i; ++c->note)
    {
        status = notes[c->note].identity != identity
                     ? litryn_driver_build_identity(build, notes[c->note].identity)
                     : LITRYN_OK;
    }
    /* The styles its run read, whose value says only whether they changed. */
    const style_read *styles = b->styles.data;
    c->styles = first ? run->styles : c->styles;
    for (const size_t end = !first ? c->styles
                            : next ? next->styles
                                   : b->styles.length;
         status == LITRYN_OK && c->styles < end; ++c->styles)
    {
        status = litryn_driver_build_read(build, styles[c->styles].name, styles[c->styles].reader,
                                          NULL, 0);
    }
    const chunk_read *reads = b->reads.data;
    const unsigned char *values = b->read_bytes.data;
    for (; status == LITRYN_OK && c->read < b->reads.length && reads[c->read].chunk == i; ++c->read)
    {
        const chunk_read *r = &reads[c->read];
        /* Reads of no length leave the values without an array. */
        status = litryn_driver_build_read(build, r->name, r->reader,
                                          r->length ? values + r->value : NULL, r->length);
    }
    return status;
}

/* Whether every read and every note's body was of a chunk declared, in their order. Of a run with
 * no chunk yet only what stands open at its cut is read. */
static bool all_declared(const builder *b, const declare_cursor *c)
{
    const style_read *styles = b->styles.data;
    size_t k = c->styles;
    while (k < b->styles.length && styles[k].reader)
    {
        ++k;
    }
    return k == b->styles.length && c->read == b->reads.length && c->note == b->begun.length;
}

/* Its chunks as the driver walks them (litryn_content_realization_chunks), made with its chunks'
 * allocator, which outlives every view holding them; none when it declares none. */
static litryn_result record_chunks(const builder *b, litryn_content_realization *r)
{
    if (!chunked_alone(b, r) || !b->cuts.length)
    {
        return LITRYN_OK;
    }
    const litryn_text_itemization *items = r->items;
    litryn_driver_build build;
    TRY(litryn_driver_build_init(&build, items->chunk_allocator, sizeof(resume_state),
                                 &((const text_cut *)b->cuts.data)->state));
    litryn_result status = LITRYN_OK;
    declare_cursor declared = {0};
    const litryn_text_sequence *chunks = litryn_text_itemization_chunks(items);
    const size_t count = litryn_text_sequence_count(chunks);
    litryn_text_cursor at = {0};
    for (size_t i = 0; status == LITRYN_OK && !declared.refused && i < count; ++i)
    {
        status = declare_chunk(b, &build, litryn_text_place_at(&at, chunks, i), i, &declared);
    }
    if (status != LITRYN_OK || declared.refused || !all_declared(b, &declared))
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
    litryn_vector_destroy(&b->typography.styles_read);
    litryn_vector_destroy(&b->typography.box_layers);
    litryn_vector_destroy(&b->typography.box_order);
    litryn_vector_destroy(&b->typography.separators);
    litryn_vector_destroy(&b->typography.spanned[0]);
    litryn_vector_destroy(&b->typography.spanned[1]);
    litryn_vector_destroy(&b->typography.figure_alt);
    litryn_vector_destroy(&b->typography.generated);
    litryn_vector_destroy(&b->typography.text);
    litryn_held_text_destroy(&b->typography.names);
    litryn_vector_destroy(&b->typography.labels);
    litryn_vector_destroy(&b->stack);
    litryn_content_occurrences_destroy(&b->occurrences);
    litryn_vector_destroy(&b->bodies);
    litryn_vector_destroy(&b->flows);
    litryn_vector_destroy(&b->bindings);
    litryn_vector_destroy(&b->look.levels);
    litryn_text_flow_release(&b->flow);
}

/* What its chunks are declared from. */
static void release_declared(builder *b)
{
    litryn_vector_destroy(&b->identities);
    litryn_vector_destroy(&b->above);
    litryn_vector_destroy(&b->begun);
    litryn_vector_destroy(&b->reads);
    litryn_vector_destroy(&b->read_bytes);
    litryn_vector_destroy(&b->cuts);
    litryn_vector_destroy(&b->styles);
    litryn_vector_destroy(&b->worn);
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
    size_t calls = 0;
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
        calls = state.work.calls;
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
    *result = (litryn_content_realization){0};
    const litryn_allocator bounded = litryn_content_storage_init(
        &result->storage, allocator, sizeof(*result), request->limits.storage_bytes);
    builder b = {
        .request = request,
        .context_only = context_only,
        .result = result,
        .type_request = {.baseline = request->baseline},
        .configuration = litryn_authored_handle_null(),
        .root = litryn_authored_handle_null(),
        .generated_row = SIZE_MAX,
        .blank = true,
        .report = {.work = {.flow = {.max_visits = request->limits.visits,
                                     .max_bytes = request->limits.inspected_bytes,
                                     .max_records = request->limits.records,
                                     .max_persistent_empty = request->limits.persistent_empty,
                                     .max_depth = request->limits.depth,
                                     .max_logical = request->limits.logical_bytes}}}};
    status = litryn_content_occurrences_init(&b.occurrences, bounded);
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.identities, bounded, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.begun, bounded, sizeof(begun_note), _Alignof(begun_note));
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
        status = litryn_vector_init(&b.cuts, bounded, sizeof(text_cut), _Alignof(text_cut));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.styles, bounded, sizeof(style_read), _Alignof(style_read));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.worn, bounded, sizeof(style_read), _Alignof(style_read));
    }
    if (status == LITRYN_OK)
    {
        status = charge(&b, LITRYN_FLOW_LIMIT_RECORDS, 1 + calls);
    }
    if (status == LITRYN_OK)
    {
        status = build(&b, bounded);
    }
    result->typography = b.typography.result;
    result->items = b.flow.result;
    if (status == LITRYN_OK && b.report.outcome == LITRYN_CONTENT_REALIZED && result->items)
    {
        status = seal(result);
    }
    /* The chunks its itemization holds, and its typography's contexts, count as its storage,
     * wherever they were made. */
    const size_t chunked =
        (b.flow.result ? litryn_text_itemization_lasting_bytes(b.flow.result) : 0) +
        litryn_typography_store_bytes(litryn_typography_store_of(result->typography));
    if (chunked > result->storage.cap - result->storage.live)
    {
        result->storage.storage_limit = true;
    }
    else
    {
        result->storage.live += chunked;
        result->storage.peak = result->storage.live > result->storage.peak ? result->storage.live
                                                                           : result->storage.peak;
    }
    release_building(&b);
    b.report.work.allocations = result->storage.allocations;
    b.report.work.peak_bytes = result->storage.peak;
    b.report.work.source_bytes = b.flow.report.work.source_bytes;
    b.report.work.typography = b.typography.resolution.work;
    report_refusal(&b);
    if (!result->storage.allocation_failed &&
        (b.report.work.flow.exceeded != LITRYN_FLOW_LIMIT_NONE || result->storage.storage_limit))
    {
        status = LITRYN_OK;
        b.report.outcome = LITRYN_CONTENT_REALIZE_LIMIT;
        b.report.limit =
            result->storage.storage_limit ? LITRYN_FLOW_LIMIT_STORAGE : b.report.work.flow.exceeded;
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_CONTENT_REALIZED && !context_only &&
        request->assembly && request->document && request->document->publishing)
    {
        status = record_chunks(&b, result);
        /* Counted as its storage, as its chunks are. */
        const size_t held = litryn_driver_sequence_bytes(result->chunks);
        if (held > result->storage.cap - result->storage.live)
        {
            litryn_driver_sequence_drop(result->chunks);
            result->chunks = NULL;
        }
        else
        {
            result->storage.live += held;
            result->storage.peak = result->storage.live > result->storage.peak
                                       ? result->storage.live
                                       : result->storage.peak;
        }
    }
    release_declared(&b);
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
            result->work.made = result->items ? litryn_text_build_count(&result->items->chunks) : 0;
            b.report.result = result;
        }
    }
    else
    {
        litryn_content_realization_destroy(result);
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

litryn_sealed_text *litryn_content_realization_hold_text(const litryn_content_realization *r,
                                                         size_t *bytes)
{
    if (!r || !litryn_text_itemization_chunks(r->items))
    {
        return NULL;
    }
    return litryn_content_storage_hold(&r->storage, bytes);
}

void litryn_content_realization_destroy(litryn_content_realization *r)
{
    if (r == NULL)
    {
        return;
    }
    litryn_content_storage_finish(&r->storage, r->items);
    litryn_typography_destroy(r->typography);
    litryn_vector_destroy(&r->made);
    litryn_vector_destroy(&r->edges);
    litryn_edit_map_destroy(&r->map);
    litryn_driver_sequence_drop(r->chunks);
    litryn_text_sequence_drop(r->from);
    litryn_deallocate(r->storage.allocator, r, sizeof(*r), _Alignof(litryn_content_realization));
}

const litryn_driver_sequence *litryn_content_realization_chunks(const litryn_content_realization *r)
{
    return r ? r->chunks : NULL;
}

/* The place of the first style at or past `from` that a chunk reads as `what`; SIZE_MAX for none.
 */
static size_t style_from(const litryn_driver_sequence *chunks, size_t from, unsigned what)
{
    litryn_u64 name = 0;
    return litryn_driver_sequence_name_from(chunks, read_name(from + 1, what), &name) &&
                   name < read_name(0, what + 1)
               ? (size_t)read_element(name) - 1
               : SIZE_MAX;
}

litryn_result litryn_content_styles_read(const litryn_driver_sequence *chunks, litryn_vector *out)
{
    for (size_t from = 0;; ++from)
    {
        const size_t part = style_from(chunks, from, READ_STYLE);
        const size_t text = style_from(chunks, from, READ_TEXT_STYLE);
        from = part < text ? part : text;
        if (from == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        const litryn_result read = litryn_vector_append(out, &from, 1);
        if (read != LITRYN_OK)
        {
            return read;
        }
    }
}

bool litryn_content_reads_every_style(const litryn_driver_sequence *chunks)
{
    const litryn_u64 every = read_name(0, READ_STYLE);
    litryn_u64 name = 0;
    return litryn_driver_sequence_name_from(chunks, every, &name) && name == every;
}

bool litryn_content_reads_index(const litryn_driver_sequence *chunks)
{
    litryn_u64 name = 0;
    return (litryn_driver_sequence_name_from(chunks, 0, &name) &&
            name < read_name(0, READ_STYLE)) ||
           litryn_driver_sequence_name_from(chunks, LITRYN_SEMANTIC_ID_KEYS, &name);
}

size_t litryn_content_realization_text_start(const litryn_content_realization *r)
{
    return r ? r->text_start : 0;
}

size_t litryn_content_realized_length(const litryn_content_realized *r)
{
    size_t bases[LITRYN_DRIVER_SPACES] = {0};
    if (r->chunks)
    {
        litryn_driver_sequence_bases(r->chunks, litryn_driver_sequence_count(r->chunks), bases);
    }
    return bases[LITRYN_CONTENT_CHUNK_SOURCE];
}

bool litryn_content_realization_reads_kept(const litryn_content_realization *result)
{
    return result && result->driven && result->reads_kept;
}

litryn_stage_count litryn_content_realization_work(const litryn_content_realization *r)
{
    return r->work;
}

bool litryn_content_realization_driven(const litryn_content_realization *r,
                                       const litryn_text_sequence *from, litryn_content_driven *out)
{
    if (!r || !r->driven || r->from != from)
    {
        return false;
    }
    *out = (litryn_content_driven){.made = r->made.data,
                                   .made_count = r->made.length,
                                   .edges = r->edges.data,
                                   .edge_count = r->edges.length,
                                   .map = &r->map};
    return true;
}

const litryn_text_itemization *litryn_content_realization_items(const litryn_content_realization *r)
{
    return r == NULL ? NULL : r->items;
}

size_t litryn_content_realization_occurrence_count(const litryn_content_realization *r)
{
    return r ? litryn_text_sequence_end(litryn_text_itemization_chunks(r->items)).occurrence : 0;
}

litryn_result litryn_content_realization_occurrence(const litryn_content_realization *r,
                                                    litryn_content_cursor *cursor, size_t index,
                                                    litryn_content_occurrence *out)
{
    if (!cursor || !out || index >= litryn_content_realization_occurrence_count(r))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_content_occurrence_at(litryn_text_itemization_chunks(r->items), cursor, index);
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

/* The driver's walk of a story's last realization (PUBLISHING "Realization by chunk"). Of the last
 * realization's chunks each run begins at a cut, the place in the text where a walk may stop and
 * another go on, and holds the text from there to the next. */
typedef struct drive
{
    const litryn_content_drive_request *request;
    const litryn_content_realized *last;
    const litryn_text_itemization_view *was;
    litryn_content_drive_outcome outcome;
    litryn_allocator bounded, chunk_allocator;
    litryn_flow_budget budget;
    /* The bytes touched (litryn_content_drive_request.touched), what every record taken moves by:
     * runs of the result's map, those from `own` on. Before them, where the text begins at another
     * byte than it did, one run for all that stands before it. */
    litryn_edit_index touched;
    size_t own;
    /* The byte the text begins at now, and its length. */
    size_t text_start, text_length;
    size_t count; /* The last realization's chunks, */
    /* the first run of them that begins at a footnote's body, their count for none, */
    size_t footed;
    litryn_vector positions; /* and those the touched bytes make again, of size_t. */
    litryn_vector read;      /* A read's value (read_number). */
    litryn_vector readers;   /* The chunks reading a name (read_by), of size_t. */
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

/* The value name `name` reads now (read_value), appended to `out`. */
static litryn_result read_now(const drive *d, litryn_u64 name, litryn_vector *out, bool *known)
{
    const litryn_content_document_context *document = d->request->document;
    const readings from = {.graph = document ? document->publishing : NULL,
                           .index = d->request->semantics,
                           .pages = drive_pages(d),
                           .authored = d->request->authored,
                           .story = document ? document->story : 0,
                           .date = d->request->baseline.date,
                           .styles = d->request->styles,
                           .style_count = d->request->style_count};
    return read_value(&from, name, out, known);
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

/* The ranges of names whose values may have changed since the last realization, when the
 * request states the numbers' changes (litryn_driver_stage.changed): those of the elements whose
 * entries changed, in each way a chunk reads one; every entry's page, as the table at hand sets it
 * (READ_ENTRY_PAGE); and the listings, when any kind's changed. No \\let value (READ_VALUE) is
 * among them: those the text reads are the last realization's (litryn_content_drive_request). */
static litryn_result changed_names(drive *d)
{
    const litryn_semantic_changes *x = d->request->changes;
    if (!x || !x->stated)
    {
        return LITRYN_OK;
    }
    const litryn_u64 *elements = x->changed.data;
    for (unsigned what = READ_NUMBER; what < READ_ENTRY_PAGE; ++what)
    {
        for (size_t k = 0; k < x->changed.length; ++k)
        {
            DRIVE_TRY(changed_name(&d->changed, read_name(elements[k], what)));
        }
    }
    const unsigned listed =
        1u << LITRYN_SEMANTIC_HEADING | 1u << LITRYN_SEMANTIC_FIGURE | 1u << LITRYN_SEMANTIC_TABLE;
    const litryn_u64 pages[2] = {
        read_name(0, READ_ENTRY_PAGE),
        read_name(0, x->listings & listed ? READ_LISTING + 1 : READ_LISTING)};
    return litryn_vector_append(&d->changed, pages, 2);
}

/* A further range of names, past those stated. */
static litryn_result changed_range(drive *d, litryn_u64 low, litryn_u64 high)
{
    const litryn_u64 range[2] = {low, high};
    return litryn_vector_append(&d->changed, range, 2);
}

/* And of the names past changed_names': every page field's, the title and the date, few and
 * each found at once; the styles that changed; what an id names where the numbers state it may name
 * another, or the graph's elements have other ids; and every id's page. */
static litryn_result changed_ids(drive *d)
{
    const litryn_semantic_changes *x = d->request->changes;
    if (!x || !x->stated)
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(changed_range(d, read_name(0, READ_FIELD_PAGE), read_name(0, READ_DATE + 1)));
    DRIVE_TRY(d->request->style_count ? changed_name(&d->changed, read_name(0, READ_STYLE))
                                      : LITRYN_OK);
    for (size_t k = 0; k < d->request->style_count; ++k)
    {
        DRIVE_TRY(changed_name(&d->changed, read_name(d->request->styles[k] + 1, READ_STYLE)));
    }
    const litryn_u64 *ids = x->ids.data;
    for (size_t k = 0; !x->elements && k < x->ids.length; ++k)
    {
        DRIVE_TRY(changed_name(&d->changed, ids[k]));
    }
    return changed_range(d, x->elements ? LITRYN_SEMANTIC_ID_KEYS : READ_ID_PAGES,
                         READ_ID_PAGES + READ_ID_PAGE);
}

/* A chunk's read (litryn_driver_stage.read): what it names, now (read_value). */
static litryn_result read_number(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    drive *d = user;
    litryn_vector_clear(&d->read);
    DRIVE_TRY(read_now(d, name, &d->read, known));
    *value = d->read.data;
    *length = d->read.length;
    return LITRYN_OK;
}

/* The kinds of notes a text collects, each with a space counting its marks and the one after it
 * their bodies, and its numbering in the edit's map. */
#define NOTE_KINDS 2u

static size_t marks_of(unsigned kind)
{
    return LITRYN_CONTENT_CHUNK_FOOTNOTE_MARKS + 2 * (size_t)kind;
}

static size_t bodies_of(unsigned kind)
{
    return marks_of(kind) + 1;
}

static litryn_edit_space notes_of(unsigned kind)
{
    return kind ? LITRYN_EDIT_ENDNOTES : LITRYN_EDIT_FOOTNOTES;
}

/* What was handed into the last realization's chunk `j`, or on by its last: the state a walk goes
 * on from, its place none where `j` begins no run. */
static resume_state state_at(const drive *d, size_t j)
{
    resume_state s;
    memset(&s, 0, sizeof(s));
    litryn_driver_reader reader = {0};
    const void *handed = litryn_driver_handed_at(d->last->chunks, &reader, j);
    if (handed)
    {
        memcpy(&s, handed, sizeof(s));
    }
    return s;
}

/* The last realization's chunk that read `name` by `reader` (litryn_driver_read), its chunk count
 * for none, and what it read. */
static litryn_result read_by(drive *d, litryn_u64 name, litryn_u64 reader, size_t *chunk,
                             const unsigned char **value, size_t *length)
{
    *chunk = d->count;
    litryn_vector_clear(&d->readers);
    DRIVE_TRY(litryn_driver_sequence_readers(d->last->chunks, name, name + 1, &d->readers));
    for (size_t i = 0; i < d->readers.length; ++i)
    {
        const size_t at = ((const size_t *)d->readers.data)[i];
        litryn_driver_chunk c;
        DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, at, &c));
        for (size_t k = 0; k < c.read_count; ++k)
        {
            const litryn_driver_read *r = &c.reads[k];
            if (r->name == name && r->reader == reader)
            {
                *chunk = at;
                *value = c.values + r->value;
                *length = r->length;
                return LITRYN_OK;
            }
        }
    }
    return LITRYN_OK;
}

/* What its chunks before `j` count in `space`. */
static size_t counted_before(const drive *d, size_t space, size_t j)
{
    size_t bases[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_bases(d->last->chunks, j, bases);
    return bases[space];
}

/* The place in the text its run `j` begins at. */
static size_t source_at(const drive *d, size_t j)
{
    return counted_before(d, LITRYN_CONTENT_CHUNK_SOURCE, j);
}

/* The run its chunk `j` is in. */
static size_t run_of(const drive *d, size_t j)
{
    return litryn_driver_sequence_find_previous_flagged(d->last->chunks, j + 1,
                                                        LITRYN_CONTENT_CHUNK_CUT);
}

/* Its last run beginning before place `x` of its text. The footnotes', which begin where what
 * collects them ends, are after all the text of that body. */
static size_t run_before(const drive *d, size_t x)
{
    size_t j = litryn_driver_sequence_find(d->last->chunks, LITRYN_CONTENT_CHUNK_SOURCE, x);
    if (j < d->count && source_at(d, j) < x)
    {
        return j;
    }
    j = d->footed < d->count && source_at(d, d->footed) == x ? d->footed : j;
    return j ? run_of(d, j - 1) : 0;
}

/* Its first run that begins at a footnote's body, its chunk count for none: the first body may
 * share its run with the text before it. */
static litryn_result first_foot(const drive *d, size_t *out)
{
    const litryn_driver_sequence *s = d->last->chunks;
    const size_t j = litryn_driver_sequence_find(s, bodies_of(0), 0);
    *out = d->count;
    if (j >= d->count)
    {
        return LITRYN_OK;
    }
    litryn_driver_chunk run;
    DRIVE_TRY(litryn_driver_sequence_chunk(s, j, &run));
    *out = state_at(d, j).place == LITRYN_ASSEMBLY_NOTE && !run.count[bodies_of(1)]
               ? j
               : litryn_driver_sequence_find_flagged(s, j + 1, LITRYN_CONTENT_CHUNK_CUT);
    return LITRYN_OK;
}

/* Whether a walk may go on from its run `j` though bytes touched begin where it does: it begins
 * before a child of the body open there, and one of that body's still begins at byte `now`. */
static litryn_result child_stands(const drive *d, size_t j, size_t now, bool *out)
{
    const litryn_content_drive_request *q = d->request;
    const resume_state s = state_at(d, j);
    *out = false;
    if (s.place != LITRYN_ASSEMBLY_CHILD)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle body = q->text;
    if (s.depth)
    {
        litryn_text_cursor cursor = {0};
        const litryn_text_nodes *nodes = NULL;
        litryn_text_place at;
        const litryn_text_node *opener = litryn_text_place_opener(
            litryn_text_place_at(&cursor, d->was->chunks, j), s.depth, &nodes, &at);
        body = opener ? opener->authored : litryn_authored_handle_null();
    }
    litryn_authored_node_info info;
    if (litryn_authored_result_node(q->authored, body, &info) != LITRYN_OK)
    {
        return LITRYN_OK; /* Replaced. */
    }
    size_t index = 0;
    litryn_authored_handle child;
    bool skipped = true;
    DRIVE_TRY(litryn_authored_reuse_child_at(q->authored, body, now, &index, &child));
    DRIVE_TRY(litryn_authored_handle_is_valid(child)
                  ? litryn_content_assembly_skips(q->document, child, &skipped)
                  : LITRYN_OK);
    *out = !skipped;
    return LITRYN_OK;
}

/* The byte the text's footnotes are collected at now: the end of its body, or of the \\block's that
 * holds all of it. */
static litryn_result notes_end(const drive *d, size_t *out)
{
    const litryn_content_document_context *document = d->request->document;
    const litryn_publishing_story *story =
        litryn_publishing_story_at(document->publishing, document->story).definition;
    if (!story)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_origin *held = &story->text_body;
    *out = held->length ? held->start + held->length - 1 : d->text_start + d->text_length;
    return LITRYN_OK;
}

static litryn_result make_again(drive *d, size_t run)
{
    return litryn_vector_append(&d->positions, &run, 1);
}

/* With its footnotes collected by another body now, as once a paragraph follows the \\block that
 * held all the text: what they followed and what they follow now. The bodies that may collect
 * them end at bytes of their own. */
static litryn_result collector_changed(drive *d)
{
    if (!counted_before(d, bodies_of(0), d->count))
    {
        return LITRYN_OK;
    }
    size_t end = 0;
    DRIVE_TRY(notes_end(d, &end));
    const size_t was = litryn_edit_index_last(&d->touched, end, NULL);
    const size_t x = was - d->last->text_start;
    if (d->footed < d->count && was != SIZE_MAX && source_at(d, d->footed) == x)
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(make_again(d, run_of(d, d->footed - 1)));
    return was != SIZE_MAX ? make_again(d, run_before(d, x)) : LITRYN_OK;
}

static int by_position(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* The runs of the last realization the touched bytes make again, ascending: for each range the one
 * it begins in, or where it begins with one, that one if the child there still begins there, else
 * the one before it, as the place itself may be gone. */
static litryn_result touched_runs(drive *d)
{
    for (size_t k = d->own; k < d->touched.count; ++k)
    {
        const size_t start = d->touched.range[k].start;
        const size_t x = start - d->last->text_start;
        const size_t j =
            litryn_driver_sequence_find(d->last->chunks, LITRYN_CONTENT_CHUNK_SOURCE, x);
        bool stands = false;
        if (j < d->count && source_at(d, j) == x)
        {
            DRIVE_TRY(child_stands(d, j, start + d->touched.moved[k], &stands));
        }
        DRIVE_TRY(make_again(d, stands ? j : run_before(d, x)));
    }
    DRIVE_TRY(collector_changed(d));
    size_t *runs = d->positions.data;
    if (d->positions.length > 1)
    {
        qsort(runs, d->positions.length, sizeof(*runs), by_position);
    }
    size_t kept = 0;
    for (size_t k = 0; k < d->positions.length; ++k)
    {
        if (!kept || runs[kept - 1] != runs[k])
        {
            runs[kept++] = runs[k];
        }
    }
    d->positions.length = kept;
    return LITRYN_OK;
}

/* What a run of walks made: the last realization's numbers it replaced, from (`from`, at its
 * chunk `from_chunk`) to its end (`to`, chunk `to_chunk`), and the result's that stand there, from
 * (`now`, `now_chunk`) to their end (`made`, `made_chunk`). */
typedef struct walk_run
{
    litryn_content_base from, to, now, made;
    size_t from_chunk, to_chunk, now_chunk, made_chunk;
} walk_run;

/* A note whose mark a walk met: which of its kind it is in the text now. */
typedef struct met_note
{
    size_t ordinal;
    litryn_authored_handle node;
} met_note;

/* The walks of the text the driver makes chunks again with, each going on where a run of the last
 * realization begins (resume_state): one builder for all of them, writing the result's records, and
 * before each walk and after the last the last realization's records of the chunks the driver
 * takes, each number moved by what the walks made before them. */
typedef struct resumed
{
    drive *d;
    builder b;
    litryn_content_realize_request request;
    /* The page table the builder reads, recording nothing: the drive records every chunk's page
     * reads once it is done (record_page_reads). */
    litryn_semantic_pages quiet;
    litryn_content_assembly *assembly; /* The last walk's, */
    litryn_vector levels; /* and what is open where it began, of litryn_assembly_level. */
    /* The event the walk is at: with `walking`, the one it stopped before, arrived at. */
    litryn_assembly_event next;
    size_t end; /* The last realization's run it was to make chunks up to, or past. */
    bool started, walking, refused;
    size_t old;            /* The last realization's chunks before it are in the result, */
    size_t taken_chunks;   /* so many of them taken (take_to). */
    size_t gradients_from; /* The store's gradients where the walk began. */
    declare_cursor declared;
    litryn_vector met[NOTE_KINDS]; /* met_note, ascending. */
    litryn_vector runs;            /* walk_run: a walk going on from the last one's end is its. */
} resumed;

/* Where chunk `j` of the last realization starts in each numbering, its own cut's where a run
 * begins with it; past the last chunk, the counts. */
static litryn_content_base old_base_of(const drive *d, size_t j)
{
    const litryn_text_itemization_view *v = d->was;
    if (j >= d->count)
    {
        const litryn_text_base end = litryn_text_sequence_end(v->chunks);
        return (litryn_content_base){.logical = v->utf8_length,
                                     .item = v->item_count,
                                     .mapping = v->mapping_count,
                                     .occurrence = end.occurrence,
                                     .context = end.context};
    }
    litryn_text_cursor cursor = {0};
    const litryn_text_place *p = litryn_text_place_at(&cursor, v->chunks, j);
    return (litryn_content_base){.logical = p->logical,
                                 .item = p->item,
                                 .mapping = p->mapping,
                                 .occurrence = p->base.occurrence,
                                 .context = p->base.context};
}

/* The result's counts in each numbering, its chunks' as a base (litryn_content_base). */
static litryn_content_base new_base(const resumed *rd)
{
    const litryn_text_itemization *r = rd->b.flow.result;
    return (litryn_content_base){.logical = litryn_text_itemization_length(r),
                                 .item = r->item_count,
                                 .mapping = r->mapping_count,
                                 .occurrence = litryn_content_occurrences_count(&rd->b.occurrences),
                                 .context =
                                     litryn_typography_store_count(rd->b.typography.result->store)};
}

/* The last realization's chunks from where the result ends to its run `at`, or its end, taken, with
 * what is open there, `depth` levels of the text. */
static litryn_result take_to(resumed *rd, size_t at, size_t depth)
{
    drive *d = rd->d;
    builder *b = &rd->b;
    const litryn_content_base from = rd->old ? old_base_of(d, rd->old) : (litryn_content_base){0};
    const litryn_content_base to = old_base_of(d, at);
    /* The result's gradients are the last one's before chunk `rd->old`: the root's, or those a walk
     * stopped with as many of as the last one had there. */
    litryn_typography_store *store = b->typography.result->store;
    const resume_state there = state_at(d, at);
    const size_t gradients = at < d->count ? there.gradients : d->last->store->gradients.length;
    if (at < rd->old || at > d->count || to.occurrence < from.occurrence ||
        to.context < from.context || (at < d->count && there.place == LITRYN_ASSEMBLY_NOWHERE))
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    DRIVE_TRY(cut_here(b, 0)); /* The base of the first chunk taken. */
    DRIVE_TRY(litryn_typography_gradients_take(store, d->last->store, gradients, &rd->refused));
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    const litryn_content_range range = {.last = d->last,
                                        .source = d->touched,
                                        .from = from,
                                        .to = to,
                                        .first = rd->old,
                                        .end = at,
                                        .items = b->flow.result,
                                        .store = store,
                                        .restated = &d->result->work.copied,
                                        .edges = &d->result->edges};
    DRIVE_TRY(litryn_content_range_take(&range, &rd->refused));
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(litryn_content_occurrences_taken(&b->occurrences, &b->flow.result->chunks, depth));
    litryn_vector_clear(&b->identities);
    litryn_vector_clear(&b->above);
    b->identified = litryn_content_occurrences_count(&b->occurrences);
    rd->taken_chunks += at - rd->old;
    rd->old = at;
    return LITRYN_OK;
}

/* Whether the builder refused what it walked, or met what no chunk alone may hold. */
static bool walk_refused(const builder *b)
{
    return refused(b) || b->undeclared;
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
                                                   .text = q->reuse,
                                                   .refused = q->refused,
                                                   .user = q->user};
    rd->request.text.chunks = d->chunk_allocator;
    *b = (builder){
        .request = &rd->request,
        .result = d->result,
        .type_request = {.baseline = q->baseline},
        .configuration = litryn_authored_handle_null(),
        .root = litryn_authored_handle_null(),
        .generated_row = SIZE_MAX,
        .text_start = d->text_start,
        .text_length = d->text_length,
        .report = {.work = {.flow = d->budget}},
    };
    rd->started = true;
#define INIT(vector, type) \
    DRIVE_TRY(litryn_vector_init(&b->vector, bounded, sizeof(type), _Alignof(type)))
    DRIVE_TRY(litryn_content_occurrences_init(&b->occurrences, bounded));
    INIT(identities, litryn_u64);
    INIT(above, open_identity);
    INIT(begun, begun_note);
    INIT(reads, chunk_read);
    INIT(read_bytes, unsigned char);
    INIT(cuts, text_cut);
    INIT(styles, style_read);
    INIT(worn, style_read);
    INIT(bindings, litryn_content_binding);
    INIT(stack, frame);
    INIT(bodies, open_body);
    INIT(flows, flow_body);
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
    DRIVE_TRY(litryn_typography_store_derive(d->last->store, &store));
    DRIVE_TRY(litryn_typography_build_init_on(&b->typography, bounded, d->chunk_allocator, store));
    d->result->typography = b->typography.result;
    WALK_TRY(litryn_typography_build_root(&b->typography));
    b->root = b->typography.root_content;
    b->configuration = b->typography.configuration;
    b->typography.root_content = litryn_authored_handle_null();
    b->flow.source = b->type_request.source;
    b->flow.budget = &b->report.work.flow;
    litryn_allocator retained;
    DRIVE_TRY(litryn_content_storage_text(&d->result->storage, d->chunk_allocator, &retained));
    const litryn_result initialized =
        litryn_text_flow_init(&b->flow, retained, b->typography.result);
    d->result->items = b->flow.result;
    DRIVE_TRY(initialized);
    b->flow.locate = q->reuse.locate;
    b->flow.locate_user = q->reuse.locate_user;
    return litryn_text_itemization_lasting(b->flow.result, d->chunk_allocator);
}

/* The \\contents open where a walk goes on from the last realization's run `at`, as entering it
 * opened it, at the entry after the one made before that place. */
static litryn_result reopen_entries(resumed *rd, size_t at, const resume_state *s)
{
    const drive *d = rd->d;
    builder *b = &rd->b;
    const flow_body *body = flow_here(b);
    const litryn_content_occurrence *o =
        litryn_content_occurrences_level(&b->occurrences, body->depth - 1);
    litryn_driver_chunk last;
    if (!at || !o)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    frame f = {
        .authored = true, .node = o->authored, .context = body->context, .depth = body->depth};
    WALK_TRY(litryn_typography_shape_again(&b->typography, f.node, f.context, &f.shape));
    /* The one before it is of this contents. */
    const litryn_semantic_index *index = semantics_of(b);
    const litryn_semantic_entry *after = NULL;
    DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks, at - 1, &last));
    for (size_t k = 0; k < last.read_count && index && !after; ++k)
    {
        const litryn_driver_read *r = &last.reads[k];
        after = read_what(r->name) == READ_ENTRY && r->reader == node_identity(f.node)
                    ? litryn_semantic_find_element(index, read_element(r->name))
                    : NULL;
    }
    if (!f.shape.contents_of || !after)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    WALK_TRY(open_entries(b, &f, o->owner, after));
    b->contents.least = s->least;
    litryn_vector_clear(&b->typography.styles_read); /* Its own run's. */
    return LITRYN_OK;
}

/* The level of the text `level` deep, open where a walk goes on, as entering it opened it. */
static litryn_result reopen(resumed *rd, size_t level)
{
    builder *b = &rd->b;
    const litryn_content_occurrence *o = litryn_content_occurrences_level(&b->occurrences, level);
    frame f = {.authored = true, .depth = level + 1};
    if (!o || o->invocation || !litryn_authored_handle_is_valid(o->authored) ||
        litryn_authored_result_node(b->type_request.authored, o->authored, &f.shape.info) !=
            LITRYN_OK)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    f.node = o->authored;
    f.parent = o->parent;
    f.context = o->context;
    f.occurrence = o->owner.occurrence;
    const litryn_flow_owner owner = o->owner;
    if (f.shape.info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        DRIVE_TRY(litryn_authored_result_construct(b->type_request.authored, f.node, &construct));
        f.core = construct.core_form;
    }
    open_identity above = {.occurrence = f.occurrence, .identity = made_from(b, &f)};
    const size_t flows = b->flows.length;
    WALK_TRY(open_flow(b, &f, &above.identity));
    if (b->flows.length > flows)
    {
        /* Contexts are numbered as the text is walked: a paragraph of its own stands in one made
         * after its. */
        litryn_text_back back = {0};
        ((flow_body *)b->flows.data)[flows].begins =
            !litryn_text_build_back(&b->flow.result->chunks, &back) ||
            litryn_text_place_paragraph(&back.at).context < f.context;
    }
    DRIVE_TRY(litryn_vector_append(&b->above, &above, 1));
    const litryn_assembly_level open = {.node = f.node, .occurrence = f.occurrence};
    DRIVE_TRY(litryn_vector_append(&rd->levels, &open, 1));
    /* From the text's start: each has shown what follows it there. */
    WALK_TRY(begin_body(b, &f, owner, (litryn_text_flow_mark){0}));
    return LITRYN_OK;
}

/* The styles what is open where a walk goes on from the last realization's run `at` stands in, as
 * that run read them: none of them changed, or the walk would go on from before it was open. */
static litryn_result reopen_styles(resumed *rd, size_t at)
{
    builder *b = &rd->b;
    const litryn_assembly_level *levels = rd->levels.data;
    litryn_driver_chunk first;
    litryn_vector_clear(&b->typography.styles_read);
    litryn_vector_clear(&b->styles);
    litryn_vector_clear(&b->worn);
    DRIVE_TRY(litryn_driver_sequence_chunk(rd->d->last->chunks, at, &first));
    for (size_t k = 0; k < first.read_count; ++k)
    {
        const litryn_driver_read *r = &first.reads[k];
        style_read own = {.name = r->name, .reader = r->reader};
        if (r->name < LITRYN_SEMANTIC_ID_KEYS && read_what(r->name) == READ_TEXT_STYLE)
        {
            DRIVE_TRY(litryn_vector_append(&b->styles, &own, 1));
        }
        if (r->name >= LITRYN_SEMANTIC_ID_KEYS || read_what(r->name) != READ_STYLE || !r->reader)
        {
            continue;
        }
        while (own.depth < rd->levels.length && node_identity(levels[own.depth].node) != r->reader)
        {
            ++own.depth;
        }
        rd->refused |= own.depth++ == rd->levels.length;
        DRIVE_TRY(litryn_vector_append(&b->worn, &own, 1));
    }
    return litryn_vector_append(&b->styles, b->worn.data, b->worn.length);
}

/* A walk begun at the last realization's run `at`, the chunks before it taken, from what was handed
 * into it, `s`, `bases` of the text before it now. */
static litryn_result begin_walk(resumed *rd, size_t at, const resume_state *s, const size_t *bases)
{
    drive *d = rd->d;
    const litryn_content_drive_request *q = d->request;
    builder *b = &rd->b;
    if (s->place == LITRYN_ASSEMBLY_NOWHERE)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    DRIVE_TRY(take_to(rd, at, s->depth));
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    const litryn_typography_store *store = b->typography.result->store;
    if (store->gradients.length != s->gradients)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    litryn_text_flow_builder *f = &b->flow;
    f->paragraph = SIZE_MAX;
    /* At nothing of the text yet but what is open there. */
    rd->next = (litryn_assembly_event){.kind = LITRYN_ASSEMBLY_ENTRIES, .parent = SIZE_MAX};
    litryn_vector_clear(&b->bodies);
    litryn_vector_clear(&b->flows);
    litryn_vector_clear(&rd->levels);
    for (size_t level = 0; level <= s->depth && !rd->refused; ++level)
    {
        DRIVE_TRY(reopen(rd, level));
    }
    DRIVE_TRY(rd->refused ? LITRYN_OK : reopen_styles(rd, at));
    const flow_body *body = flow_here(b);
    const litryn_typography_context *own =
        body ? litryn_typography_context_at(b->typography.result, body->context) : NULL;
    if (rd->refused || !own || body->depth != (size_t)s->depth + 1)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
    f->pending = 0;
    f->group = SIZE_MAX;
    f->deferring = f->keepable = false;
    litryn_vector_clear(&f->log);
    f->heading_level = 0;
    f->heading_first = 0;
    f->flow_owner = litryn_authored_handle_null();
    f->identity = (litryn_flow_owner){.domain = LITRYN_FLOW_MIXED};
    f->flow_context = body->context;
    f->paragraph_scope = litryn_typography_scope(store, own, body->context);
    litryn_typography_paragraph_hold(own->paragraph_defaults);
    if (f->paragraph_defaults)
    {
        litryn_typography_paragraph_release(b->typography.result, f->paragraph_defaults);
    }
    f->paragraph_defaults = own->paragraph_defaults;
    f->paragraph_composition = own->paragraph_composition;
    f->lone_placement = own->lone_placement;
    f->separated = s->separated;
    f->list_marker = false;
    f->generated_cr = s->generated_cr;
    f->pending_break = s->pending_break;
    f->generated_lines = s->generated_lines;
    b->late.pending = false;
    b->contents.next = NULL;
    b->generated_row = SIZE_MAX;
    b->heading = 0;
    rd->next.parent = body->occurrence;
    b->typography.note_collected = false;
    b->typography.note_key = 0;
    b->called = b->occurrences.calls.before[LITRYN_TEXT_CALLS];
    b->report.has_occurrence = false;
    b->shown = litryn_text_build_count(&f->result->chunks);
    b->blank = s->empty;
    memcpy(b->passed, bases, sizeof(b->passed));
    text_cut here = {.state = *s, .chunk = b->shown, .flags = LITRYN_CONTENT_CHUNK_CUT};
    memcpy(here.before, bases, sizeof(here.before));
    litryn_vector_clear(&b->cuts);
    DRIVE_TRY(litryn_vector_append(&b->cuts, &here, 1));
    litryn_content_assembly_destroy(rd->assembly);
    rd->assembly = NULL;
    const litryn_assembly_request walk = {.document = *q->document,
                                          .revision = q->revision,
                                          .source_length = q->source_length,
                                          .identity = q->identity,
                                          .calls = q->calls,
                                          .limits = q->limits,
                                          .open = rd->levels.data,
                                          .open_count = rd->levels.length,
                                          .place = (litryn_assembly_place)s->place,
                                          .at = d->text_start + bases[LITRYN_CONTENT_CHUNK_SOURCE],
                                          .occurrence =
                                              litryn_content_occurrences_count(&b->occurrences)};
    DRIVE_TRY(litryn_content_assembly_create(d->bounded, &walk, &rd->assembly));
    rd->request.assembly = rd->assembly;
    DRIVE_TRY(s->place == LITRYN_ASSEMBLY_ENTRY ? reopen_entries(rd, at, s) : LITRYN_OK);
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    rd->walking = true;
    rd->gradients_from = s->gradients;
    const walk_run run = {
        .from = old_base_of(d, at), .from_chunk = at, .now = new_base(rd), .now_chunk = b->shown};
    return litryn_vector_append(&rd->runs, &run, 1);
}

/* A note's node as its body's identity gives it (note_identity), and whether an identity is a
 * note's of a kind. */
static litryn_authored_handle noted_node(litryn_u64 identity)
{
    return (litryn_authored_handle){.index =
                                        (litryn_u32)((identity & ((UINT64_C(1) << 33) - 1)) - 1)};
}

static bool notes_kind(litryn_u64 identity, unsigned kind)
{
    return identity >> 33 == (kind ? 2u : 1u);
}

/* The identities of the bodies of `kind` that last chunk `i` is the first of, those after `*last`
 * alone: whether there is another, *last it then. A run holds each body's chunks together. */
static bool body_begun(const litryn_driver_chunk *c, unsigned kind, size_t *k, litryn_u64 *last)
{
    while (*k < c->identity_count)
    {
        const litryn_u64 identity = *k ? c->identities[*k - 1] : c->identity;
        ++*k;
        if (notes_kind(identity, kind) && identity != *last)
        {
            *last = identity;
            return true;
        }
    }
    return false;
}

/* The identity of the body the last realization collected `ordinal`th of its kind, zero for none:
 * the bodies of a kind stand in the order of their marks. */
static litryn_result body_at(const drive *d, unsigned kind, size_t ordinal, litryn_u64 *out)
{
    const litryn_driver_sequence *s = d->last->chunks;
    size_t i = litryn_driver_sequence_find(s, bodies_of(kind), ordinal);
    *out = 0;
    size_t left = i < d->count ? ordinal - counted_before(d, bodies_of(kind), i) : 0;
    litryn_u64 last = 0;
    for (; i < d->count; ++i)
    {
        litryn_driver_chunk c;
        DRIVE_TRY(litryn_driver_sequence_chunk(s, i, &c));
        for (size_t k = 0; body_begun(&c, kind, &k, &last);)
        {
            if (!left--)
            {
                *out = last;
                return LITRYN_OK;
            }
        }
    }
    return LITRYN_OK;
}

/* Which of its kind a body of the last realization was collected, SIZE_MAX for one it had not. */
static litryn_result body_of(const drive *d, unsigned kind, litryn_u64 identity, size_t *out)
{
    const litryn_driver_sequence *s = d->last->chunks;
    const size_t first = litryn_driver_sequence_named(s, identity);
    *out = SIZE_MAX;
    if (first >= d->count)
    {
        return LITRYN_OK;
    }
    size_t i = run_of(d, first);
    size_t ordinal = counted_before(d, bodies_of(kind), i);
    litryn_u64 last = 0;
    for (; i <= first; ++i)
    {
        litryn_driver_chunk c;
        DRIVE_TRY(litryn_driver_sequence_chunk(s, i, &c));
        for (size_t k = 0; body_begun(&c, kind, &k, &last); ++ordinal)
        {
            if (last == identity)
            {
                *out = ordinal;
                return LITRYN_OK;
            }
        }
    }
    return LITRYN_OK;
}

/* The identity of the text's `ordinal`th note of a kind now, whose mark a walk met or the last
 * realization's, in a chunk taken; refused where neither knows it. */
static litryn_result note_at(resumed *rd, unsigned kind, size_t ordinal, litryn_u64 *out)
{
    const met_note *met = rd->met[kind].data;
    size_t lo = 0;
    size_t hi = rd->met[kind].length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (met[mid].ordinal < ordinal)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo < rd->met[kind].length && met[lo].ordinal == ordinal)
    {
        *out = note_identity(met[lo].node, kind == 1);
        return LITRYN_OK;
    }
    const litryn_edit_index index = litryn_edit_map_index(&rd->d->result->map, notes_of(kind));
    const size_t was = litryn_edit_index_last(&index, ordinal, NULL);
    *out = 0;
    DRIVE_TRY(was != SIZE_MAX ? body_at(rd->d, kind, was, out) : LITRYN_OK);
    rd->refused |= !*out;
    return LITRYN_OK;
}

/* The next note the body before event `next` collects, zero where none is left. */
static litryn_result next_note(resumed *rd, litryn_u64 *out)
{
    const unsigned kind = rd->next.endnotes;
    const size_t ordinal = rd->b.passed[bodies_of(kind)];
    *out = 0;
    return ordinal < rd->b.passed[marks_of(kind)] ? note_at(rd, kind, ordinal, out) : LITRYN_OK;
}

/* The last realization's run of those from `end` on that begins where the walk is, cut before event
 * `next`, at the same place, which no byte touched moved. SIZE_MAX for none. */
static litryn_result same_place(resumed *rd, size_t end, size_t *run)
{
    drive *d = rd->d;
    const litryn_assembly_event *e = &rd->next;
    *run = SIZE_MAX;
    /* What stands at the end of the \\endnotes or \\contents that has it: at its last byte's, as
     * what is written after it is none of its. */
    const bool within = e->kind == LITRYN_ASSEMBLY_ENTRIES || e->endnotes;
    const size_t last = litryn_edit_index_last(&d->touched, e->at - within, NULL);
    if (last == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const size_t was = last + within - d->last->text_start;
    /* The runs of notes, and of entries, stand at one place: told by the note or the entry. */
    size_t j = SIZE_MAX;
    if (e->kind == LITRYN_ASSEMBLY_NOTES)
    {
        litryn_u64 note = 0;
        DRIVE_TRY(next_note(rd, &note));
        j = note ? litryn_driver_sequence_named(d->last->chunks, note) : SIZE_MAX;
    }
    else if (e->kind == LITRYN_ASSEMBLY_ENTRIES)
    {
        const unsigned char *value;
        size_t length;
        DRIVE_TRY(read_by(d, read_name(entry_element(rd->b.contents.next), READ_ENTRY),
                          node_identity(rd->b.contents.reader), &j, &value, &length));
    }
    else
    {
        j = litryn_driver_sequence_find(d->last->chunks, LITRYN_CONTENT_CHUNK_SOURCE, was);
    }
    if (!rd->refused && j >= end && j < d->count && source_at(d, j) == was)
    {
        *run = j;
    }
    return LITRYN_OK;
}

/* The last realization's chunks from `from` to the first run beginning at or past `to`, offered to
 * the walk: what it makes there may be one of them (litryn_text_flow_offer). */
static litryn_result offer_last(resumed *rd, size_t from, size_t to)
{
    const drive *d = rd->d;
    return litryn_text_flow_offer(
        &rd->b.flow, d->was->chunks, from,
        litryn_driver_sequence_find_flagged(d->last->chunks, to, LITRYN_CONTENT_CHUNK_CUT));
}

/* Where the walk, cut before event `next`, may stop: before the last realization's run at the same
 * place (same_place), when all a walk goes on from there is as it was (resume_state): the driver
 * would ask for that run too, handed anything else, and the walk goes on into it. SIZE_MAX where it
 * may not. */
static litryn_result stops_before(resumed *rd, size_t end, size_t *run)
{
    const drive *d = rd->d;
    const builder *b = &rd->b;
    size_t j;
    *run = SIZE_MAX;
    DRIVE_TRY(same_place(rd, end, &j));
    if (j == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const resume_state then = state_at(d, j);
    const resume_state *here = &((const text_cut *)b->cuts.data)[b->cuts.length - 1].state;
    if (memcmp(&then, here, sizeof(then)))
    {
        return offer_last(rd, j, j + 1);
    }
    /* With as many gradients as the last one had there, those the walk kept are the last one's: a
     * gradient is kept once, so a later chunk may name one made before it. */
    rd->refused = !litryn_typography_gradients_equal(b->typography.result->store, d->last->store,
                                                     rd->gradients_from, here->gradients);
    *run = j;
    return LITRYN_OK;
}

/* The call the walk's assembly asks for supplied, or not (litryn_content_drive_request.answer). */
static litryn_result answer(const resumed *rd, bool *answered)
{
    const litryn_content_drive_request *q = rd->d->request;
    return q->answer ? q->answer(q->user, rd->assembly, answered) : LITRYN_OK;
}

/* The walk on, from the event it stopped before with `pending`, to where it may stop at or past
 * last chunk `end` (stops_before), or to the text's end: *to the last realization's chunk there.
 * It makes a chunk first, as one before it went: what lays the text out by the runs made then
 * finds each with something in it. */
static litryn_result walk_on(resumed *rd, bool pending, size_t end, size_t *to)
{
    builder *b = &rd->b;
    const size_t first = litryn_text_build_count(&b->flow.result->chunks);
    for (bool repeated = false;; pending = false)
    {
        if (!pending)
        {
            bool more = true;
            bool stands = false;
            WALK_TRY(repeated ? LITRYN_OK
                              : litryn_content_assembly_step(rd->assembly, &rd->next, &more));
            if (!more)
            {
                litryn_assembly_report report;
                bool answered = false;
                DRIVE_TRY(litryn_content_assembly_report(rd->assembly, &report));
                if (report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL)
                {
                    DRIVE_TRY(answer(rd, &answered));
                }
                if (answered)
                {
                    continue;
                }
                rd->refused = report.outcome != LITRYN_ASSEMBLY_COMPLETE;
                rd->walking = false;
                *to = rd->d->count;
                if (!rd->refused)
                {
                    WALK_TRY(walk_end(b));
                }
                return LITRYN_OK;
            }
            WALK_TRY(arrive(b, &rd->next, &stands));
            stands = stands && litryn_text_build_count(&b->flow.result->chunks) > first;
            DRIVE_TRY(stands ? stops_before(rd, end, to) : LITRYN_OK);
            if (rd->refused || (stands && *to != SIZE_MAX))
            {
                return LITRYN_OK;
            }
        }
        if (rd->next.kind == LITRYN_ASSEMBLY_NOTES)
        {
            litryn_u64 note = 0;
            DRIVE_TRY(next_note(rd, &note));
            if (rd->refused)
            {
                return LITRYN_OK;
            }
            DRIVE_TRY(litryn_content_assembly_note(
                rd->assembly, note ? noted_node(note) : litryn_authored_handle_null()));
        }
        size_t marks[NOTE_KINDS];
        for (unsigned kind = 0; kind < NOTE_KINDS; ++kind)
        {
            marks[kind] = b->passed[marks_of(kind)];
        }
        WALK_TRY(realize_event(b, &rd->next, 0));
        for (unsigned kind = 0; kind < NOTE_KINDS; ++kind)
        {
            const met_note met = {.ordinal = marks[kind], .node = rd->next.node};
            DRIVE_TRY(b->passed[marks_of(kind)] != marks[kind]
                          ? litryn_vector_append(&rd->met[kind], &met, 1)
                          : LITRYN_OK);
        }
        repeated = again(b, &rd->next);
    }
}

/* Last run `run` made again too, where it is after those a walk to `to` made. */
static litryn_result name_run(const drive *d, litryn_driver_build *build, size_t to, size_t run)
{
    return run >= to && run < d->count ? litryn_driver_build_name(build, run) : LITRYN_OK;
}

/* What follows a list, a quote or an \\endnotes reads how it began and what stood before that
 * (litryn_text_flow_continues): of those open where the walk stopped before `to`, each whose first
 * paragraph it made has the run it ends in made again. */
static litryn_result name_block_ends(resumed *rd, litryn_driver_build *build, size_t to)
{
    const drive *d = rd->d;
    builder *b = &rd->b;
    const litryn_typography_result *t = b->typography.result;
    for (size_t i = 0; i < b->flows.length; ++i)
    {
        flow_body *body = (flow_body *)b->flows.data + i;
        const bool begins = body->begins;
        body->begins = false;
        /* Its own context, or its construct's. */
        const litryn_typography_context *c = litryn_typography_context_at(t, body->context);
        if (begins && c && !c->inner_block)
        {
            c = litryn_typography_context_at(t,
                                             litryn_typography_parent(t->store, c, body->context));
        }
        if (!begins || !c || !c->inner_block || !litryn_authored_handle_is_valid(c->owner))
        {
            continue;
        }
        litryn_authored_origin call;
        DRIVE_TRY(litryn_authored_result_whole(d->request->authored, c->owner, &call));
        const size_t was = litryn_edit_index_last(&d->touched, call.start + call.length, NULL);
        DRIVE_TRY(was != SIZE_MAX ? name_run(d, build, to, run_before(d, was - d->last->text_start))
                                  : LITRYN_OK); /* Else what was touched there makes it again. */
    }
    return LITRYN_OK;
}

/* Where each entry of a listing's value begins (listing_value), and at last its length. */
static litryn_result listed_starts(const unsigned char *value, size_t length, bool kinds,
                                   litryn_vector *out)
{
    size_t at = 0;
    while (at < length)
    {
        DRIVE_TRY(litryn_vector_append(out, &at, 1));
        at += LISTED_BYTES;
        at += kinds ? strlen((const char *)value + at) + 1 : 0;
    }
    return litryn_vector_append(out, &at, 1);
}

/* Two listings' values, their entries' starts, and how many both begin and end with. */
typedef struct listings
{
    const unsigned char *was, *now;
    litryn_vector was_at, now_at;
    size_t leading, trailing;
} listings;

static bool same_listed(const listings *l, size_t i, size_t j)
{
    const size_t *x = (const size_t *)l->was_at.data + i;
    const size_t *y = (const size_t *)l->now_at.data + j;
    return x[1] - x[0] == y[1] - y[0] && !memcmp(l->was + x[0], l->now + y[0], x[1] - x[0]);
}

static litryn_result compare_listings(listings *l, size_t was_length, size_t now_length, bool kinds)
{
    DRIVE_TRY(listed_starts(l->was, was_length, kinds, &l->was_at));
    DRIVE_TRY(listed_starts(l->now, now_length, kinds, &l->now_at));
    const size_t n = l->was_at.length - 1;
    const size_t m = l->now_at.length - 1;
    const size_t both = n < m ? n : m;
    while (l->leading < both && same_listed(l, l->leading, l->leading))
    {
        ++l->leading;
    }
    while (l->trailing < both - l->leading &&
           same_listed(l, n - 1 - l->trailing, m - 1 - l->trailing))
    {
        ++l->trailing;
    }
    return LITRYN_OK;
}

/* The run of the entry `i` of what the \\contents `reader` listed made again; *named where it had
 * one, a figure of another kind none. */
static litryn_result name_entry(drive *d, litryn_driver_build *build, const listings *l, size_t i,
                                litryn_u64 reader, size_t to, bool *named)
{
    litryn_u64 element = 0;
    memcpy(&element, l->was + ((const size_t *)l->was_at.data)[i], sizeof(element));
    size_t chunk;
    const unsigned char *value;
    size_t length;
    DRIVE_TRY(read_by(d, read_name(element, READ_ENTRY), reader, &chunk, &value, &length));
    *named |= chunk < d->count;
    return chunk < d->count ? name_run(d, build, to, run_of(d, chunk)) : LITRYN_OK;
}

/* Whether the open contents lists any of what was read now from entry `from` on. */
static bool listed_from(const open_contents *c, const listings *l, size_t from)
{
    const size_t *starts = l->now_at.data;
    for (size_t j = from; j + 1 < l->now_at.length; ++j)
    {
        litryn_u64 element = 0;
        memcpy(&element, l->now + starts[j], sizeof(element));
        const litryn_semantic_entry *e = litryn_semantic_find_element(c->index, element);
        if (e && contents_lists(&c->shape, e))
        {
            return true;
        }
    }
    return false;
}

/* A \\contents a walk to `to` began and stopped in, read `now` of what it lists, that listed
 * others: made again are the runs of those that went or stand elsewhere, and where others only
 * came, that of the one they come before. With none listed there now, that of the last before them,
 * which goes on after the contents. A walk from any of them makes what is listed there now, to
 * where one follows that did. */
static litryn_result name_listed(resumed *rd, litryn_driver_build *build, const chunk_read *now,
                                 size_t to)
{
    drive *d = rd->d;
    const open_contents *c = &rd->b.contents;
    size_t chunk;
    size_t length = 0;
    listings l = {.now = (const unsigned char *)rd->b.read_bytes.data + now->value};
    if (!c->next || now->reader != node_identity(c->reader))
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(read_by(d, now->name, now->reader, &chunk, &l.was, &length));
    if (chunk == d->count || (length == now->length && (!length || !memcmp(l.was, l.now, length))))
    {
        return LITRYN_OK;
    }
    const bool kinds =
        listed_of((unsigned)read_element(now->name)) == LITRYN_TYPOGRAPHY_CONTENTS_FIGURES;
    DRIVE_TRY(litryn_vector_init(&l.was_at, d->bounded, sizeof(size_t), _Alignof(size_t)));
    DRIVE_TRY(litryn_vector_init(&l.now_at, d->bounded, sizeof(size_t), _Alignof(size_t)));
    litryn_result s = compare_listings(&l, length, now->length, kinds);
    const size_t count = l.was_at.length ? l.was_at.length - 1 : 0;
    const size_t after = count - l.trailing;
    bool named = false;
    for (size_t i = l.leading; s == LITRYN_OK && i < after; ++i)
    {
        s = name_entry(d, build, &l, i, now->reader, to, &named);
    }
    for (size_t i = after; s == LITRYN_OK && !named && i < count; ++i)
    {
        s = name_entry(d, build, &l, i, now->reader, to, &named);
    }
    named = named && s == LITRYN_OK && listed_from(c, &l, l.leading);
    for (size_t i = l.leading; s == LITRYN_OK && !named && i > 0; --i)
    {
        s = name_entry(d, build, &l, i - 1, now->reader, to, &named);
    }
    litryn_vector_destroy(&l.was_at);
    litryn_vector_destroy(&l.now_at);
    return s;
}

/* The runs of the \\contents a walk to `to` began, its reads those from `first` on, that hold
 * entries not listed there now. */
static litryn_result name_entries(resumed *rd, litryn_driver_build *build, size_t first, size_t to)
{
    for (size_t k = first; k < rd->b.reads.length; ++k)
    {
        const chunk_read *r = (const chunk_read *)rd->b.reads.data + k;
        DRIVE_TRY(read_what(r->name) == READ_LISTING ? name_listed(rd, build, r, to) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* What the notes of one kind collected after a walk's end were, and what they are now: of those
 * marked before it, the bodies from `was` to `was_end` stand after it, and those marked from `now`
 * to `now_end` belong there; `group` the end of the bodies collected with them, `collected` those
 * before the walk's end, and `entry` the run that enters what collects them. */
typedef struct note_lists
{
    size_t was, was_end, now, now_end, group, collected, entry;
} note_lists;

/* The run of the body collected `ordinal`th made again; past the last collected with it, that
 * one's, which goes on after it, or with none what collects them. */
static litryn_result name_body(const drive *d, litryn_driver_build *build, unsigned kind,
                               const note_lists *l, size_t ordinal, size_t to)
{
    const size_t last = ordinal < l->group ? ordinal : l->group - 1;
    return name_run(d, build, to,
                    l->group > l->collected
                        ? litryn_driver_sequence_find(d->last->chunks, bodies_of(kind), last)
                        : l->entry);
}

/* The bodies whose notes went or came, or hold a byte touched, made again: a walk from each asks
 * for the notes as they are now, so one that came is made from the run of the one after it. */
static litryn_result name_notes(resumed *rd, litryn_driver_build *build, unsigned kind,
                                const note_lists *l, size_t to)
{
    drive *d = rd->d;
    size_t next = l->was;
    for (size_t k = l->now; k < l->now_end; ++k)
    {
        litryn_u64 note = 0;
        size_t was = SIZE_MAX;
        DRIVE_TRY(note_at(rd, kind, k, &note));
        DRIVE_TRY(rd->refused ? LITRYN_OK : body_of(d, kind, note, &was));
        rd->refused |= was != SIZE_MAX && was >= l->was_end;
        if (rd->refused)
        {
            return LITRYN_OK;
        }
        if (was == SIZE_MAX || was < next)
        {
            DRIVE_TRY(name_body(d, build, kind, l, next, to));
            continue;
        }
        for (; next < was; ++next)
        {
            DRIVE_TRY(name_body(d, build, kind, l, next, to));
        }
        litryn_authored_origin whole;
        DRIVE_TRY(litryn_authored_result_whole(d->request->authored, noted_node(note), &whole));
        if (litryn_edit_index_meets(&d->touched, whole.start, whole.start + whole.length))
        {
            DRIVE_TRY(name_body(d, build, kind, l, was, to));
        }
        next = was + 1;
    }
    /* Where the last of them went, the one before goes on after them now. */
    if (next < l->was_end && l->was_end == l->group && next > l->collected)
    {
        DRIVE_TRY(name_body(d, build, kind, l, next - 1, to));
    }
    for (; next < l->was_end; ++next)
    {
        DRIVE_TRY(name_body(d, build, kind, l, next, to));
    }
    return LITRYN_OK;
}

/* The run that enters what collects the text's footnotes: the one before the first body's, or with
 * none the one before the place they are collected at now, the chunk count where a walk of what was
 * touched there passes it. */
static litryn_result foot_entry(const drive *d, bool bodies, size_t *out)
{
    if (bodies)
    {
        *out = run_of(d, d->footed - 1);
        return LITRYN_OK;
    }
    size_t end = 0;
    DRIVE_TRY(notes_end(d, &end));
    const size_t was = litryn_edit_index_last(&d->touched, end, NULL);
    *out = was != SIZE_MAX ? run_before(d, was - d->last->text_start) : d->count;
    return LITRYN_OK;
}

/* A walk made the last realization's chunks from `at` to `to` again, `began` counted before it:
 * what it did to the numbering of a kind's notes, and the runs after it that collect others now. */
static litryn_result follow_notes(resumed *rd, litryn_driver_build *build, unsigned kind, size_t at,
                                  size_t to, const size_t *began)
{
    drive *d = rd->d;
    const builder *b = &rd->b;
    const litryn_driver_sequence *s = d->last->chunks;
    const size_t marks = marks_of(kind);
    const size_t bodies = bodies_of(kind);
    const size_t *now = b->passed;
    size_t from[LITRYN_DRIVER_SPACES];
    size_t end[LITRYN_DRIVER_SPACES];
    size_t all[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_bases(s, at, from);
    litryn_driver_sequence_bases(s, to, end);
    litryn_driver_sequence_totals(s, all);
    if (from[marks] != end[marks] || began[marks] != now[marks])
    {
        DRIVE_TRY(litryn_edit_map_state(&d->result->map, notes_of(kind), from[marks], end[marks],
                                        now[marks] - began[marks]));
    }
    if (to == d->count)
    {
        return LITRYN_OK;
    }
    /* Among the bodies of this kind, or before the place that collects them. */
    const bool among = rd->next.kind == LITRYN_ASSEMBLY_NOTES && rd->next.endnotes == (kind == 1);
    note_lists l = {.was_end = end[marks],
                    .now_end = now[marks],
                    .group = all[bodies],
                    .collected = end[bodies],
                    .entry = d->count};
    /* Whether what follows collects others of those marked before the walk than it did: endnotes,
     * where the walk made an \\endnotes or passed one. */
    bool apart = false;
    if (kind == 1)
    {
        const litryn_u64 collects = LITRYN_CONTENT_CHUNK_COLLECTS;
        const size_t next = litryn_driver_sequence_find_flagged(s, to, collects);
        if (!among && next >= d->count)
        {
            return LITRYN_OK; /* None does. */
        }
        const size_t after =
            among ? next : litryn_driver_sequence_find_flagged(s, next + 1, collects);
        l.entry = next;
        l.group = after < d->count ? counted_before(d, bodies, after) : l.group;
        apart = !among && litryn_driver_sequence_find_flagged(s, at, collects) < to;
        const text_cut *cuts = b->cuts.data;
        for (size_t k = 0; !among && k < b->cuts.length; ++k)
        {
            apart |= (cuts[k].flags & collects) != 0;
        }
    }
    l.was = apart || from[marks] < l.collected ? l.collected : from[marks];
    l.now = apart || began[marks] < now[bodies] ? now[bodies] : began[marks];
    const bool were = l.group > l.collected;
    const bool are = l.group - l.was_end + (now[marks] - now[bodies]) != 0;
    if (!among && were != are)
    {
        DRIVE_TRY(kind == 0 ? foot_entry(d, were, &l.entry) : LITRYN_OK);
        DRIVE_TRY(name_run(d, build, to, l.entry));
    }
    return name_notes(rd, build, kind, &l, to);
}

/* The chunks a walk made, from `first` on, declared to the driver's build. */
static litryn_result declare_walked(resumed *rd, litryn_driver_build *build, size_t first)
{
    builder *b = &rd->b;
    litryn_text_build *chunks = &b->flow.result->chunks;
    const size_t count = litryn_text_build_count(chunks);
    litryn_text_cursor cursor = {0};
    rd->declared.cut = 0;
    rd->declared.styles = ((const text_cut *)b->cuts.data)->styles;
    for (size_t k = first; k < count; ++k)
    {
        litryn_text_place place;
        DRIVE_TRY(litryn_text_build_place(chunks, &cursor, k, &place));
        DRIVE_TRY(declare_chunk(b, build, &place, k, &rd->declared));
        if (rd->declared.refused)
        {
            break;
        }
        DRIVE_TRY(litryn_vector_append(&rd->d->result->made, &k, 1));
    }
    rd->refused = rd->declared.refused || !all_declared(b, &rd->declared);
    return LITRYN_OK;
}

/* The last realization's chunks from its run `at` on made again (litryn_driver_stage.make): the
 * text walked from the place the run begins at, on from the walk that stopped there or by a new
 * one, to a place where a run at or past `*end` begins and all that is handed on is as it was
 * (stops_before), or to the text's end; and the later runs this one changes named. */
static litryn_result walk_chunks(void *user, litryn_driver_build *build, size_t at, size_t *end,
                                 unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    (void)why;
    resumed *rd = user;
    drive *d = rd->d;
    builder *b = &rd->b;
    *made = false;
    if (!rd->started)
    {
        DRIVE_TRY(start(rd));
    }
    const bool on = rd->walking && rd->old == at;
    if (on)
    {
        text_cut *cuts = b->cuts.data;
        cuts[0] = cuts[b->cuts.length - 1];
        b->cuts.length = 1;
    }
    else if (!rd->refused)
    {
        resume_state s;
        memcpy(&s, prefix, sizeof(s));
        DRIVE_TRY(begin_walk(rd, at, &s, bases));
    }
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    const size_t first = litryn_text_build_count(&b->flow.result->chunks);
    const size_t first_read = b->reads.length;
    size_t to = SIZE_MAX;
    rd->end = *end;
    DRIVE_TRY(offer_last(rd, at, *end));
    DRIVE_TRY(walk_on(rd, on, *end, &to));
    DRIVE_TRY(rd->refused ? LITRYN_OK : declare_walked(rd, build, first));
    if (rd->refused)
    {
        return LITRYN_OK;
    }
    walk_run *run = (walk_run *)rd->runs.data + rd->runs.length - 1;
    run->to_chunk = to;
    run->to = old_base_of(d, to);
    run->made = new_base(rd);
    run->made_chunk = litryn_text_build_count(&b->flow.result->chunks);
    rd->old = to;
    DRIVE_TRY(to < d->count ? name_block_ends(rd, build, to) : LITRYN_OK);
    DRIVE_TRY(to < d->count ? name_entries(rd, build, first_read, to) : LITRYN_OK);
    for (unsigned kind = 0; kind < NOTE_KINDS && !rd->refused; ++kind)
    {
        DRIVE_TRY(follow_notes(rd, build, kind, at, to, bases));
    }
    *end = to;
    *made = !rd->refused;
    return LITRYN_OK;
}

static litryn_result walk_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    return read_number(((resumed *)user)->d, name, value, length, known);
}

/* A chunk a changed value makes again (litryn_driver_stage.first): with all of its run. */
static litryn_result walk_first(void *user, size_t chunk, size_t *first)
{
    *first = run_of(((const resumed *)user)->d, chunk);
    return LITRYN_OK;
}

/* What the walks made, stated in every numbering, a range for each run of them. */
static litryn_result state_runs(const resumed *rd, litryn_edit_map *map)
{
    const walk_run *runs = rd->runs.data;
    for (size_t k = 0; k < rd->runs.length; ++k)
    {
        const walk_run *run = &runs[k];
#define RANGE(space, field) \
    DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_##space, run->from.field, run->to.field, \
                                    run->made.field - run->now.field))
        RANGE(LOGICAL, logical);
        RANGE(ITEMS, item);
        RANGE(MAPPINGS, mapping);
        RANGE(OCCURRENCES, occurrence);
        RANGE(CONTEXTS, context);
#undef RANGE
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_CHUNKS, run->from_chunk, run->to_chunk,
                                        run->made_chunk - run->now_chunk));
    }
    return LITRYN_OK;
}

static litryn_result init_walks(resumed *rd)
{
    const litryn_allocator bounded = rd->d->bounded;
    DRIVE_TRY(litryn_vector_init(&rd->levels, bounded, sizeof(litryn_assembly_level),
                                 _Alignof(litryn_assembly_level)));
    for (unsigned kind = 0; kind < NOTE_KINDS; ++kind)
    {
        DRIVE_TRY(
            litryn_vector_init(&rd->met[kind], bounded, sizeof(met_note), _Alignof(met_note)));
    }
    return litryn_vector_init(&rd->runs, bounded, sizeof(walk_run), _Alignof(walk_run));
}

static void end_walks(resumed *rd)
{
    litryn_content_assembly_destroy(rd->assembly);
    litryn_vector_destroy(&rd->levels);
    for (unsigned kind = 0; kind < NOTE_KINDS; ++kind)
    {
        litryn_vector_destroy(&rd->met[kind]);
    }
    litryn_vector_destroy(&rd->runs);
    if (rd->started)
    {
        release_building(&rd->b);
        release_declared(&rd->b);
    }
}

/* Whether the text shows no more than `most` calls, which each walk's assembly counts its own of
 * alone. */
static bool calls_within(const builder *b, size_t most)
{
    size_t called[LITRYN_TEXT_CALLED];
    litryn_text_build_called(&b->flow.result->chunks, called);
    return called[LITRYN_TEXT_CALLS] <= most;
}

/* The look (look) on at the next event of the text a walk was refused in, *on where it may have one
 * after: up to a place where the walk might have stopped, or to the notes the text collects, which
 * only what it walked counts. */
static litryn_result look_walk(resumed *rd, bool *on)
{
    const litryn_assembly_event *e = &rd->next;
    DRIVE_TRY(litryn_content_assembly_step(rd->assembly, &rd->next, on));
    if (!*on)
    {
        litryn_assembly_report report;
        DRIVE_TRY(litryn_content_assembly_report(rd->assembly, &report));
        return report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL ? answer(rd, on) : LITRYN_OK;
    }
    size_t run = SIZE_MAX;
    if (e->place != LITRYN_ASSEMBLY_NOWHERE && e->kind != LITRYN_ASSEMBLY_NOTES &&
        e->kind != LITRYN_ASSEMBLY_ENTRIES)
    {
        DRIVE_TRY(same_place(rd, rd->end, &run));
    }
    *on = run == SIZE_MAX && e->kind != LITRYN_ASSEMBLY_NOTES;
    return *on ? look_event(&rd->b, e) : LITRYN_OK;
}

/* What a walk was refused for told (litryn_content_drive_request.refused), unless its text is not
 * declared or it ran out of its work, which a full realization decides. */
static litryn_result tell_refused(resumed *rd)
{
    builder *b = &rd->b;
    bool on = rd->refused && rd->assembly && rd->request.refused && refused(b) && !b->undeclared &&
              b->report.work.flow.exceeded == LITRYN_FLOW_LIMIT_NONE && !b->look.over;
    rd->refused = false; /* The walk has ended: what is asked from here on is the look's. */
    litryn_result s = on ? look_begin(b, &rd->next) : LITRYN_OK;
    while (s == LITRYN_OK && on && !b->look.over)
    {
        s = look_walk(rd, &on);
    }
    rd->d->outcome = b->look.told ? LITRYN_CONTENT_DRIVE_REFUSED : rd->d->outcome;
    return told_end(b, s);
}

/* The realization the driver's walk of the last one makes (walk_chunks): after it the chunks past
 * the last walk taken, and its records finished as a full realization's. */
static litryn_result drive_walks(drive *d, litryn_content_realization *result)
{
    resumed rd = {.d = d};
    builder *b = &rd.b;
    litryn_driver_sequence *chunks = NULL;
    litryn_driver_report walked = {0};
    const litryn_driver_change change = {.positions = d->positions.data,
                                         .position_count = d->positions.length};
    const litryn_driver_stage stage = {.user = &rd,
                                       .read = walk_read,
                                       .first = walk_first,
                                       .make = walk_chunks,
                                       .changed = stated_ranges(d),
                                       .changed_count = d->changed.length / 2};
    litryn_result status = init_walks(&rd);
    if (status == LITRYN_OK)
    {
        status = litryn_driver_walk(d->bounded, d->last->chunks, &change, &stage, &walked, &chunks);
    }
    bool taken = status == LITRYN_OK && walked.outcome == LITRYN_DRIVER_TAKEN;
    if (taken && !rd.started)
    {
        status = start(&rd); /* No chunk made: all of them taken. */
    }
    if (taken && status == LITRYN_OK && !rd.refused && rd.old < d->count)
    {
        status = take_to(&rd, d->count, 0);
    }
    taken = taken && !rd.refused;
    const walk_run *runs = rd.runs.data;
    for (size_t k = 0; status == LITRYN_OK && taken && k < rd.runs.length; ++k)
    {
        status = mark_edges(b, runs[k].now_chunk, runs[k].made_chunk);
    }
    const litryn_text_itemization *r = rd.started ? b->flow.result : NULL;
    taken = taken && r && status == LITRYN_OK && !walk_refused(b) &&
            b->report.work.flow.exceeded == LITRYN_FLOW_LIMIT_NONE &&
            litryn_driver_sequence_count(chunks) == litryn_text_build_count(&r->chunks) &&
            r->ended && calls_within(b, d->request->calls) && !b->look.told;
    if (taken)
    {
        status = state_runs(&rd, &result->map);
        litryn_edit_map_settle(&result->map);
    }
    if (status == LITRYN_OK && taken)
    {
        result->chunks = chunks;
        chunks = NULL;
        /* Every chunk not taken was made by a walk; each read asked compared with what was. */
        result->work.made = litryn_text_build_count(&r->chunks) - rd.taken_chunks;
        result->work.compared = walked.reads;
        result->reads_kept = !walked.read_dirty;
    }
    d->outcome = taken ? LITRYN_CONTENT_DRIVE_TAKEN : LITRYN_CONTENT_DRIVE_CHUNK;
    status = status == LITRYN_OK ? tell_refused(&rd) : status;
    litryn_driver_sequence_drop(chunks);
    end_walks(&rd);
    return status;
}

/* The bytes touched, and where the text begins, stated in the last realization's source
 * (drive.touched): *inside where all of them are in the text, and it is as long now as they leave
 * it. */
static litryn_result state_touched(drive *d, bool *inside)
{
    const litryn_content_drive_request *q = d->request;
    const litryn_edit_range *touched = q->touched;
    const size_t count = q->touched_count;
    const size_t from = q->last->text_start;
    litryn_edit_map *map = &d->result->map;
    litryn_authored_origin body;
    DRIVE_TRY(litryn_content_text_extent(q->authored, q->text, &body));
    d->text_start = d->result->text_start = body.start;
    d->text_length = body.length;
    d->own = body.start != from;
    DRIVE_TRY(d->own ? litryn_edit_map_state(map, LITRYN_EDIT_SOURCE, 0, from, body.start)
                     : LITRYN_OK);
    size_t grown = 0; /* Modular: exact either way. */
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_edit_range *r = &touched[k];
        DRIVE_TRY(litryn_edit_map_state(map, LITRYN_EDIT_SOURCE, r->start, r->end, r->length));
        grown += r->length - (r->end - r->start);
    }
    const size_t was = counted_before(d, LITRYN_CONTENT_CHUNK_SOURCE, d->count);
    *inside = !body.source_entry && was + grown == body.length &&
              (!count || (touched[0].start >= from && touched[count - 1].end <= from + was));
    if (!*inside)
    {
        return LITRYN_OK;
    }
    /* The runs say nothing of what stands after the text: it ends where they leave it. */
    const litryn_edit_runs *runs = &map->space[LITRYN_EDIT_SOURCE];
    size_t kept = 0;
    return litryn_edit_index_build(runs->range, runs->count, from + was, body.start + body.length,
                                   runs->moved, &d->touched, &kept);
}

static litryn_result drive_build(drive *d, litryn_content_realization *result)
{
    const litryn_content_drive_request *q = d->request;
    const litryn_text_itemization_view *v = d->was;
    d->count = v->chunk_count;
    if (!d->last->chunks || !litryn_text_sequence_end(v->chunks).occurrence ||
        v->chunk_count != v->paragraph_count + 1 || !q->document || !q->document->publishing ||
        litryn_authored_result_source_count(q->authored) != 1 ||
        litryn_driver_sequence_count(d->last->chunks) != v->chunk_count ||
        litryn_driver_sequence_find_flagged(d->last->chunks, 0, LITRYN_CONTENT_CHUNK_CUT))
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_STORY);
    }
    for (size_t k = 0; k < q->style_count; ++k)
    {
        if (style_from(d->last->chunks, q->styles[k], READ_TEXT_STYLE) == q->styles[k])
        {
            return refuse_drive(d, LITRYN_CONTENT_DRIVE_STORY); /* All of it stands in it. */
        }
    }
    litryn_content_cursor cursor = {0};
    const litryn_content_occurrence text = litryn_content_occurrence_at(v->chunks, &cursor, 0);
    bool inside = text.parent == SIZE_MAX && litryn_authored_handle_equal(text.authored, q->text);
    DRIVE_TRY(inside ? state_touched(d, &inside) : LITRYN_OK);
    if (!inside)
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_TEXT);
    }
    DRIVE_TRY(first_foot(d, &d->footed));
    DRIVE_TRY(touched_runs(d));
    return drive_walks(d, result);
}

/* What a chunk's read of a page (reads_page) read, recorded by its reader's origin; its key is
 * made in `text`. */
static litryn_result record_page_read(const drive *d, const litryn_semantic_pages *pages,
                                      const litryn_driver_read *r, litryn_vector *text)
{
    const litryn_content_drive_request *q = d->request;
    if (!r->reader || r->reader - 1 > UINT32_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_handle reader = {.index = (litryn_u32)(r->reader - 1)};
    const readings from = {.graph = q->document->publishing,
                           .index = q->semantics,
                           .pages = pages,
                           .authored = q->authored,
                           .story = q->document->story};
    litryn_authored_origin origin = {0};
    DRIVE_TRY(litryn_authored_result_origin(q->authored, reader, 0, &origin));
    const char *page;
    litryn_vector_clear(text);
    if (r->name >= READ_ID_PAGES)
    {
        /* Its id, and any other of that key: each with its page after it. */
        DRIVE_TRY(id_value(&from, r->name - READ_ID_PAGE, true, text));
        for (size_t at = 0; at < text->length;)
        {
            const char *id = (const char *)text->data + at;
            DRIVE_TRY(litryn_semantic_page_read(pages, id, origin, &page));
            at += strlen(id) + 1;
            at += strlen((const char *)text->data + at) + 1;
        }
        return LITRYN_OK;
    }
    if (read_what(r->name) == READ_FIELD_PAGE)
    {
        DRIVE_TRY(element_field_key(&from, read_element(r->name), text));
        return litryn_semantic_page_read(pages, text->data, origin, &page);
    }
    const litryn_semantic_entry *e =
        q->semantics ? litryn_semantic_find_element(q->semantics, read_element(r->name)) : NULL;
    if (!e)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES];
    litryn_semantic_page_entry(e, key);
    return litryn_semantic_page_read(pages, key, origin, &page);
}

static int by_place(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* The page reads of a driven realization's chunks, recorded with the pages read as a full
 * realization records them and in its order, chunk by chunk, each by its reader: the chunks are
 * found by name in the sequence's index, none walked. */
static litryn_result record_page_reads(drive *d, const litryn_content_realization *result)
{
    const litryn_semantic_pages *pages = drive_pages(d);
    if (!pages || !pages->reads)
    {
        return LITRYN_OK;
    }
    litryn_vector chunks = {0};
    litryn_vector text = {0};
    const litryn_u64 ranges[][2] = {
        {read_name(0, READ_ENTRY_PAGE), read_name(0, READ_ENTRY_PAGE + 1)},
        {read_name(0, READ_FIELD_PAGE), read_name(0, READ_FIELD_PAGE + 1)},
        {READ_ID_PAGES, READ_ID_PAGES + READ_ID_PAGE}};
    litryn_result s = litryn_vector_init(&chunks, d->bounded, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_init(&text, d->bounded, 1, 1) : s;
    for (size_t i = 0; s == LITRYN_OK && i < sizeof(ranges) / sizeof(*ranges); ++i)
    {
        s = litryn_driver_sequence_readers(result->chunks, ranges[i][0], ranges[i][1], &chunks);
    }
    size_t *at = chunks.data;
    if (s == LITRYN_OK && chunks.length > 1)
    {
        qsort(at, chunks.length, sizeof(*at), by_place);
    }
    for (size_t i = 0; s == LITRYN_OK && i < chunks.length; ++i)
    {
        if (i && at[i] == at[i - 1])
        {
            continue; /* It reads pages of more than one kind. */
        }
        litryn_driver_chunk c;
        s = litryn_driver_sequence_chunk(result->chunks, at[i], &c);
        for (size_t k = 0; s == LITRYN_OK && k < c.read_count; ++k)
        {
            s = reads_page(c.reads[k].name) ? record_page_read(d, pages, &c.reads[k], &text)
                                            : LITRYN_OK;
        }
    }
    litryn_vector_destroy(&chunks);
    litryn_vector_destroy(&text);
    return s;
}

/* The page fields of chunk `chunk`'s text, their keys made in `text`. */
static litryn_result chunk_fields(const readings *from, const litryn_text_itemization_view *items,
                                  size_t chunk, litryn_vector *text, litryn_held_text *names,
                                  litryn_vector *out)
{
    litryn_text_cursor read = {0};
    litryn_content_cursor made = {0};
    const litryn_text_place place = *litryn_text_cursor_seek(&read, items->chunks, chunk);
    size_t last = SIZE_MAX; /* Its text may be more than one contribution. */
    for (size_t m = place.mapping; m < place.mapping + place.chunk->mapping_count; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(items, &read, m);
        if (!mapping.generated_length || mapping.owner.occurrence == last ||
            !litryn_text_context_at(items, mapping.context)->page_field)
        {
            continue;
        }
        last = mapping.owner.occurrence;
        const litryn_content_occurrence field =
            litryn_content_occurrence_at(items->chunks, &made, last);
        litryn_content_page_field set = {.paragraph = chunk,
                                         .logical_start = mapping.logical_start};
        litryn_vector_clear(text);
        DRIVE_TRY(field_key(from, field.authored, field.made, text));
        DRIVE_TRY(litryn_held_text_copy(names, text->data, &set.key));
        DRIVE_TRY(litryn_vector_append(out, &set, 1));
    }
    return LITRYN_OK;
}

litryn_result
litryn_content_realization_page_fields(const litryn_content_realization *result,
                                       const litryn_content_document_context *document,
                                       litryn_held_text *names, litryn_vector *out)
{
    litryn_text_itemization_view items;
    if (!result || !document || !names || !out ||
        litryn_text_itemization_get(result->items, &items) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const readings from = {
        .graph = document->publishing, .authored = document->authored, .story = document->story};
    litryn_vector chunks = {0};
    litryn_vector text = {0};
    litryn_result s = litryn_vector_init(&chunks, out->allocator, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_init(&text, out->allocator, 1, 1) : s;
    if (s == LITRYN_OK && result->chunks)
    {
        s = litryn_driver_sequence_readers(result->chunks, read_name(0, READ_FIELD_PAGE),
                                           read_name(0, READ_FIELD_PAGE + 1), &chunks);
    }
    const size_t *at = chunks.data;
    const size_t count = result->chunks ? chunks.length : items.chunk_count;
    for (size_t k = 0; s == LITRYN_OK && k < count; ++k)
    {
        s = chunk_fields(&from, &items, result->chunks ? at[k] : k, &text, names, out);
    }
    litryn_vector_destroy(&chunks);
    litryn_vector_destroy(&text);
    return s;
}

litryn_result litryn_content_realize_driven(litryn_allocator allocator,
                                            const litryn_content_drive_request *request,
                                            litryn_content_drive_outcome *outcome,
                                            litryn_content_realization **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->last || !request->source ||
        !request->authored || !outcome || !out || (request->touched_count && !request->touched) ||
        (request->style_count && !request->styles) ||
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
    *result = (litryn_content_realization){0};
    const litryn_allocator bounded = litryn_content_storage_init(
        &result->storage, allocator, sizeof(*result), request->limits.storage_bytes);
    const litryn_content_realize_limits *l = &request->limits;
    drive d = {.request = request,
               .result = result,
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
                          .max_logical = l->logical_bytes}};
    litryn_edit_map_init(&result->map, bounded);
#define INIT(vector, type) \
    status = status == LITRYN_OK \
                 ? litryn_vector_init(&(vector), bounded, sizeof(type), _Alignof(type)) \
                 : status
    INIT(result->made, size_t);
    INIT(result->edges, size_t);
    INIT(d.positions, size_t);
    INIT(d.read, unsigned char);
    INIT(d.readers, size_t);
    INIT(d.changed, litryn_u64);
#undef INIT
    status = status == LITRYN_OK ? changed_names(&d) : status;
    status = status == LITRYN_OK ? changed_ids(&d) : status;
    status = status == LITRYN_OK ? drive_build(&d, result) : status;
    litryn_vector_destroy(&d.positions);
    litryn_vector_destroy(&d.read);
    litryn_vector_destroy(&d.readers);
    litryn_vector_destroy(&d.changed);
    if (status == LITRYN_OK && d.outcome == LITRYN_CONTENT_DRIVE_TAKEN)
    {
        status = seal(result);
    }
    const size_t chunked =
        (result->items ? litryn_text_itemization_lasting_bytes(result->items) : 0) +
        (result->typography ? litryn_typography_store_bytes(result->typography->store) : 0) +
        litryn_driver_sequence_bytes(result->chunks);
    if (status == LITRYN_OK && d.outcome == LITRYN_CONTENT_DRIVE_TAKEN)
    {
        if (chunked > result->storage.cap - result->storage.live)
        {
            result->storage.storage_limit = true;
        }
        else
        {
            result->storage.live += chunked;
            result->storage.peak = result->storage.live > result->storage.peak
                                       ? result->storage.live
                                       : result->storage.peak;
        }
    }
    if (status == LITRYN_OK && d.outcome == LITRYN_CONTENT_DRIVE_TAKEN && !result->typography)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status != LITRYN_OK || d.outcome != LITRYN_CONTENT_DRIVE_TAKEN ||
        result->storage.storage_limit)
    {
        /* Not taken, or past its storage, which the full realization then reports: it decides. */
        const bool limited = result->storage.storage_limit && !result->storage.allocation_failed;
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
    result->from = d.was->chunks;
    litryn_text_sequence_hold(result->from);
    *outcome = LITRYN_CONTENT_DRIVE_TAKEN;
    *out = result;
    return LITRYN_OK;
}
