#include "content_realize.h"
#include "authored_reuse.h"
#include "content_assembly.h"
#include "content_page_reads.h"
#include "content_range.h"
#include "content_reads.h"
#include "content_storage.h"
#include "hash_slot.h"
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

/* A value a chunk's generated text read (litryn_content_realization_chunks): its name
 * (litryn_read_name), the node that read it, for a call what the call made (zero for the chunk's
 * own), and the value, [value, value + length) of the builder's read bytes: of a text with a label
 * (LITRYN_READ_LABEL), the `label`th of the builder's, there once its paragraph has ended
 * (settle_reads). */
typedef struct chunk_read
{
    size_t chunk, label;
    litryn_u64 name, reader;
    size_t value, length;
} chunk_read;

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

enum
{
    /* The children of a long paragraph in one part of it, about, and how many begin in one before
     * it is parted (part_before): few, as those after an end put in it are a paragraph's first. */
    PART_CHILDREN = 32,
    PARTED_AFTER = 8
};

/* A level of the text open: a node entered whose end is not reached, each in the one before it, the
 * text's own first; `core` its command, none for no construct. What a call made or a name stands
 * for is none, nor what stands in that: it is written elsewhere. A walk may stop where an event has
 * a place in the innermost (cut_at): in one that holds paragraphs and blocks, and in a paragraph,
 * between any two of them; in what stands in a paragraph, or is one, only where that is parted
 * (`inner`). `whole`: in the run it begins in, chunks are made from its own node, or from what it
 * stands in, not from its children, as all are but what holds paragraphs and blocks (made_from).
 * `kept`: how deep the outermost level stands that a walk stops in only where a paragraph is parted
 * (part_before), this one or one round it, 0 for none: the body of what says of itself what all it
 * holds tells (litryn_typography_context.sums_up); with `noted`, of a note where it is
 * `collected`. */
typedef struct open_level
{
    size_t occurrence, context, depth, kept;
    litryn_authored_core_form core;
    bool whole, inner, noted, collected;
} open_level;

/* The note whose body was entered last where it is collected, or where a walk goes on in it: its
 * identity (note_identity), the byte it begins at, how many bytes of such notes there are before
 * it and with it (LITRYN_CONTENT_CHUNK_NOTE_SOURCE), and the place in the text where it is
 * collected. `alone`: no other's body stands before it in the run it begins in, which then tells
 * where in it a byte is, so a walk may stop in it. */
typedef struct open_note
{
    litryn_u64 identity;
    size_t start, before, after, place;
    bool alone;
} open_note;

/* A figure or anchored object open whose object stands in no line of text, `depth` deep: its
 * paragraphs, the object's and its caption's, take what it found (litryn_content_found), those
 * before paragraph `first` having taken it or being none of its own (take_shape). */
typedef struct open_shape
{
    size_t depth, first;
} open_shape;

/* The contents whose entries are being made, each a paragraph of its own (contents_entry): `next`
 * the one made next, NULL past its last, and `at` what follows it in the index; what it lists, and
 * the `least` level of that, as it found them (litryn_content_found); `first`: none was made before
 * it. */
typedef struct open_contents
{
    litryn_authored_handle node;   /* Null for one Lua made. */
    litryn_authored_handle reader; /* Its node, or the call that made it: what its reads name. */
    litryn_flow_owner owner;       /* Its occurrence's, */
    litryn_u32 level;              /* and its level (litryn_content_occurrence). */
    size_t context;
    litryn_typography_listing listing;
    const litryn_semantic_index *index;
    litryn_semantic_cursor at;
    const litryn_semantic_entry *next;
    unsigned least;
    bool first;
} open_contents;

/* A level of the text a look reads in (look): what entered it, in its context. `passed`: it stands
 * in as its bytes now, or is a note whose mark is in what does, so nothing in it is read. `known`:
 * it can be read again, as all can but what a call made and the walk entered. */
typedef struct look_level
{
    frame entered;
    bool passed, known;
} look_level;

/* A text read on past a refusal, for what else it is refused for (litryn_content_refused_fn): by
 * what a refusal comes from alone, what is entered with its typography (read_entered) and the
 * contexts of a contents' entries (entry_context), so nothing is set, counted or declared of it.
 * `levels` are those open, the text's own first, `at` the one read last, and `initial` the context
 * the text stands in. `told`: a refusal was told, the first with this report and these outcomes,
 * which are the builder's again at the end; `over`: the last one told was not mended. */
typedef struct look
{
    litryn_vector levels; /* look_level */
    size_t at, initial;
    bool told, over;
    litryn_content_realize_report report;
    litryn_typography_resolution resolution;
    litryn_text_itemize_outcome flow;
} look;

/* What a walk going on from a cut reads of all that came before it. At a cut every chunk before it
 * is closed and nothing of the text is open but its bodies, the flow in the innermost one's own
 * context as what came before leaves it, and a paragraph parted there. What follows reads of that
 * only this: the place the walk stopped at (litryn_assembly_place), whether it is one of a note's
 * body, which are its own bytes' (`noted`, open_level), and in how many levels of the text it
 * stands (`depth`), which the text tells (litryn_text_place_opener); the flow's flags but those of
 * an open paragraph, which begin with it; whether a paragraph beginning next in the body goes on
 * from the block before it (litryn_text_flow_continues), and is unindented by the walk back over
 * the paragraphs before (litryn_text_flow_unindents); with a paragraph parted there, instead of
 * those two, that it is and how what it goes on with begins (`continues`, goes_on_with); whether
 * the text shows nothing so far but free objects (`empty`, end_bodies); and how many gradients the
 * store holds (`gradients`), which what follows numbers its own after. What the levels open there
 * found and how far they have come they tell themselves (litryn_content_found,
 * litryn_typography_come_same). None of its other values is a number an edit before it moves, so
 * the value is the same wherever the cut stands unless an edit before it made more or fewer
 * gradients. A block beginning next is never led by the paragraph
 * before: text it stood in is open until it begins, and no cut stands there. Compared and kept as
 * bytes: it has no padding. Zero bytes where no walk goes on. */
typedef struct resume_state
{
    unsigned char place, noted, generated_cr, pending_break, unindent, continues, separated, empty;
    unsigned generated_lines, depth;
    size_t gradients;
} resume_state;

_Static_assert(sizeof(resume_state) == 8 + 2 * sizeof(unsigned) + sizeof(size_t),
               "compared as bytes");

/* resume_state.continues of a paragraph parted before what begins with `next`: past 0 and 1, which
 * say whether a paragraph beginning next goes on from the block before it. */
static unsigned char goes_on_with(litryn_text_flow_next next)
{
    return (unsigned char)(1 + next);
}

static bool parted_at(const resume_state *s)
{
    return s->continues > 1;
}

/* The identity of the node the chunks an occurrence supplies are made from in the run it is entered
 * in, and past a cut in it: then none's, as what is open there may be parted, joined or another
 * far before that, but its `own` node's of a note where it is collected and of what lists notes or
 * entries, by which a walk finds its place in them. */
typedef struct made_identity
{
    litryn_u64 identity, own;
} made_identity;

/* An occurrence open where a walk went on, and the identity it has there (made_identity.own). */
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
 * and the spaces after it), its run's flags, where the styles its run read begin (builder.styles),
 * and how many occurrences were entered before it. */
typedef struct text_cut
{
    resume_state state;
    size_t chunk, styles, entered;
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
    litryn_vector levels; /* open_level: those open, the text's own first. */
    litryn_content_occurrences occurrences;
    /* What its chunks are made from (litryn_content_realization_chunks): per occurrence from
     * `identified` on, the identities of the node its chunks are made from (made_identity), and
     * those of what stood open where a walk went on (open_identity); the notes' bodies
     * (begun_note); the numbers generated texts read, with their bytes; and whether something in
     * them is what no name gives: what a generated text reads, a call written elsewhere, or one's
     * part in the notes. */
    litryn_vector identities, above, begun, reads, read_bytes;
    size_t identified;
    bool undeclared;
    /* The styles and the indentation read: those of the runs before first (text_cut.styles). */
    litryn_styles_read styles;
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
    /* How many children have begun in the paragraph open, PARTED_AFTER for more (part_before). */
    size_t children;

    open_note note;
    litryn_vector shapes; /* open_shape: those open. */

    /* Of each label of its texts, in the order they are made, the digits its text holds itself
     * (litryn_label_digits), known once its paragraph has ended; `label` the last text's, one more
     * than its place, zero for none (label_of); and what the document's `digits` keeps to find
     * again (litryn_label_question.kept). */
    litryn_vector labels, digits_kept;
    size_t label;

    open_contents contents;
    /* The occurrence that ended the paragraph of the heading open before the heading did, SIZE_MAX
     * for none. */
    size_t heading_ended;
    /* How far a table's rows were read before the node entered last was. */
    litryn_typography_rows_read before;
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
                                                (litryn_text_label){0}, sizeof(space));
}

/* Whether an occurrence is the body of a block that holds one line when it shows nothing
 * (LANGUAGE "Empty blocks"): a story's Content, the body of a heading, caption, item, quote,
 * \\block, note or written \\cell, or a heading, item or note Lua made. */
static litryn_result holds_line(builder *b, const frame *f, bool *out)
{
    *out = false;
    if (!f->authored)
    {
        const litryn_content_kind made = f->content.kind;
        *out =
            made == LITRYN_CONTENT_HEADING || made == LITRYN_CONTENT_ITEM ||
            (f->collected && (made == LITRYN_CONTENT_FOOTNOTE || made == LITRYN_CONTENT_ENDNOTE));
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

/* The LITRYN_TEXT_EDGE_* of an object placed so (litryn_text_paragraph.object_place), `wrapped`
 * with text going round it. One at its column's top or bottom then takes no room in its text: no
 * block of its lines moves there, its box stands there (LANGUAGE "Text wrap"). */
static unsigned char edge_of(unsigned place, bool wrapped)
{
    return place & LITRYN_TYPOGRAPHY_OBJECT_TOP
               ? (wrapped ? LITRYN_TEXT_EDGE_NONE : LITRYN_TEXT_EDGE_TOP)
           : place & LITRYN_TYPOGRAPHY_OBJECT_BOTTOM
               ? (wrapped ? LITRYN_TEXT_EDGE_NONE : LITRYN_TEXT_EDGE_BOTTOM)
           : place & LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE ? LITRYN_TEXT_EDGE_OUTSIDE
           : place & LITRYN_TYPOGRAPHY_OBJECT_INSIDE  ? LITRYN_TEXT_EDGE_INSIDE
           : place & LITRYN_TYPOGRAPHY_OBJECT_FREE    ? LITRYN_TEXT_EDGE_FREE
                                                      : LITRYN_TEXT_EDGE_NONE;
}

/* The object of a figure, a picture or another visual (collect_figure). */
static litryn_text_object object_of(const litryn_typography_shape *s)
{
    litryn_text_object object = {.width = s->object_width,
                                 .height = s->object_height,
                                 .share = s->object_share,
                                 .resource = s->object_resource,
                                 .artwork = s->object_artwork,
                                 .sized = s->object_sized,
                                 .fit = s->object_fit,
                                 .align = s->object_align,
                                 .clip = s->object_clip,
                                 .nudged = s->object_nudged,
                                 .nudge = {s->object_nudge[0], s->object_nudge[1]},
                                 .wrap = s->object_wrap};
    memcpy(object.digest, s->object_digest, sizeof(object.digest));
    return object;
}

/* The one open `depth` deep, entered here or where a walk goes on, found what its paragraphs take
 * of it (open_shape). A paragraph open is of what is written before, or holds no text: then its
 * first takes that one's number. */
static litryn_result open_shape_at(builder *b, size_t depth)
{
    const open_shape entered = {.depth = depth,
                                .first = litryn_text_itemization_paragraphs(b->flow.result) -
                                         (b->flow.paragraph != SIZE_MAX)};
    return litryn_vector_append(&b->shapes, &entered, 1);
}

/* The paragraphs begun in `g` since the last asked take what it found of them: they span its
 * columns as one; an object at its column's top or bottom, or in a margin, goes there with them
 * (litryn_text_paragraph.edge); its caption's lines move with its picture (LANGUAGE §5), and keep
 * with it where they are written first. Another object in its caption has its own. */
static litryn_result take_shape(builder *b, open_shape *g)
{
    const litryn_content_occurrence *o = NULL;
    const litryn_content_found *found =
        litryn_content_occurrences_found(&b->occurrences, g->depth - 1, &o);
    const size_t count = litryn_text_itemization_paragraphs(b->flow.result);
    litryn_text_flow_back at = {0};
    if (!found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Told while it is open. */
    }
    const unsigned char edge =
        edge_of(found->place, found->object.wrap.kind != LITRYN_PUBLISHING_WRAP_NONE);
    for (size_t i = count; i > g->first; --i)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_text_paragraph_record *p =
            litryn_text_flow_step_back(b->flow.result, &at) ? at.record : NULL;
        if (!p)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Begun here, so the walk's own. */
        }
        if (!within_context(b, at.at.context, o->context))
        {
            break; /* The one open before it (open_shape_at). */
        }
        if (p->object && at.at.context != o->context)
        {
            continue;
        }
        const bool above = found->above && !p->object;
        if (found->span || above)
        {
            litryn_publishing_paragraph block = *p->paragraph_defaults;
            block.span = found->span ? found->span : block.span;
            block.specified |= found->span ? 1u << LITRYN_PUBLISHING_SPAN : 0;
            block.keep_with_next = above ? 1 : block.keep_with_next;
            block.specified |= above ? 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT : 0;
            TRY(set_paragraph(b, p, &block));
        }
        if (found->object.nudged && !(found->place & LITRYN_TYPOGRAPHY_OBJECT_ANCHORED) &&
            !p->object)
        {
            p->object_nudged = true;
            p->object_nudge[0] = found->object.nudge[0];
            p->object_nudge[1] = found->object.nudge[1];
        }
        p->edge = edge != LITRYN_TEXT_EDGE_NONE ? edge : p->edge;
    }
    g->first = count;
    return LITRYN_OK;
}

/* The same of every one open. */
static litryn_result take_shapes(builder *b)
{
    open_shape *shapes = b->shapes.data;
    for (size_t k = b->shapes.length; k-- > 0;)
    {
        TRY(take_shape(b, &shapes[k]));
    }
    return LITRYN_OK;
}

/* The bodies entered at `depth` or deeper end: one that showed nothing holds the caret's place. */
static litryn_result end_bodies(builder *b, size_t depth)
{
    open_shape *shapes = b->shapes.data;
    while (b->shapes.length && shapes[b->shapes.length - 1].depth >= depth)
    {
        TRY(take_shape(b, &shapes[b->shapes.length - 1]));
        --b->shapes.length;
    }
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
            while (ended.mark.paragraphs < litryn_text_build_begun(&r->chunks))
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

/* A frame's element: a note's body is its mark's. */
static litryn_u64 element_of(const frame *f)
{
    return litryn_semantic_element(f->node,
                                   f->collected ? litryn_semantic_made_note(f->made) : f->made);
}

/* The label a generated text begins with, `length` bytes of the one of `element` from `from` on:
 * none where nobody says how its digits are set, nor in a paragraph with a drop cap, whose letters
 * are of another size. */
static litryn_result label_of(builder *b, litryn_u64 element, size_t from, size_t length,
                              litryn_text_label *out)
{
    static const litryn_label_digits none = {0};
    const litryn_publishing_paragraph *block = b->flow.paragraph_defaults;
    *out = (litryn_text_label){0};
    b->label = 0;
    if (b->flow.digits && element && length && !(block && block->drop_cap))
    {
        *out = (litryn_text_label){
            .element = element, .from = from, .length = length, .number = b->labels.length};
        TRY(litryn_vector_append(&b->labels, &none, 1));
        b->label = b->labels.length;
    }
    return LITRYN_OK;
}

/* That of a node's generated text or marker. */
static litryn_result shape_label(builder *b, const frame *f, litryn_text_label *out)
{
    return label_of(b, litryn_read_labelled(element_of(f), &f->shape), f->shape.label_from,
                    f->shape.label_length, out);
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
    litryn_text_label label;
    TRY(shape_label(b, f, &label));
    const size_t before = b->report.work.flow.bytes;
    const litryn_result status = litryn_text_flow_generated_title(
        &b->flow, &fragment, shape_generated(b, &f->shape), f->shape.generated_length, label,
        f->shape.generated_title ? f->shape.generated_title_start : f->shape.generated_length);
    b->report.work.generated_bytes += b->report.work.flow.bytes - before;
    return status;
}

static litryn_u64 entry_element(const litryn_semantic_entry *e)
{
    return litryn_semantic_element(e->node, e->made);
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

/* What the texts it makes read. */
static litryn_readings readings_of(builder *b)
{
    return (litryn_readings){.graph = b->type_request.publishing,
                             .index = semantics_of(b),
                             .near = &b->typography.near,
                             .pages = b->type_request.pages,
                             .authored = b->type_request.authored,
                             .source = b->type_request.source,
                             .source_id = b->type_request.source_id,
                             .story = b->type_request.story,
                             .date = b->type_request.baseline.date};
}

/* A read of the chunk the flow made last, or with none made since `bytes_before`, the one open or
 * next, by `reader`: its value the builder's read bytes from `value` on, where it has no label. */
static litryn_result chunk_read_add(builder *b, size_t bytes_before, litryn_u64 name,
                                    litryn_u64 reader, size_t value)
{
    const litryn_text_itemization *items = b->flow.result;
    const bool made =
        b->flow.paragraph == SIZE_MAX && litryn_text_itemization_length(items) != bytes_before;
    const chunk_read read = {.chunk = litryn_text_build_count(&items->chunks) - made,
                             .label = litryn_reads_label(name) ? b->label : 0,
                             .name = name,
                             .reader = reader,
                             .value = value,
                             .length = b->read_bytes.length - value};
    return litryn_vector_append(&b->reads, &read, 1);
}

/* Whether a contents of `f` lists `e`, an entry of its kind. */
static bool contents_lists(const litryn_semantic_index *index, const litryn_typography_listing *f,
                           const litryn_semantic_entry *e)
{
    return litryn_listing_has(index, litryn_listed_what(f), e) &&
           (f->of != LITRYN_TYPOGRAPHY_CONTENTS_FIGURES ||
            !strcmp(e->figure_kind, f->kind ? f->kind : ""));
}

/* The entries of the index from its `from`th on that are of the kind `f` lists. */
static litryn_semantic_cursor entries_from(const litryn_semantic_index *index,
                                           const litryn_typography_listing *f, size_t from)
{
    return litryn_semantic_from(index, from, 1u << litryn_listed_kind(litryn_listed_what(f)));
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
    const litryn_readings from = readings_of(b);
    const litryn_u64 reader = (litryn_u64)c->reader.index + 1;
    size_t value = b->read_bytes.length;
    bool known = true;
    if (c->first)
    {
        const litryn_u64 listing =
            litryn_read_name(litryn_listed_what(&c->listing), LITRYN_READ_LISTING);
        TRY(litryn_read_value(&from, listing, NULL, &b->read_bytes, &known));
        TRY(chunk_read_add(b, bytes_before, listing, reader, value));
    }
    if (!e || !known)
    {
        b->undeclared |= !known;
        return LITRYN_OK;
    }
    value = b->read_bytes.length;
    const litryn_u64 entry =
        litryn_read_name(entry_element(e), LITRYN_READ_ENTRY + (b->label ? LITRYN_READ_LABEL : 0));
    TRY(b->label ? LITRYN_OK : litryn_read_value(&from, entry, NULL, &b->read_bytes, &known));
    TRY(chunk_read_add(b, bytes_before, entry, reader, value));
    b->undeclared |= !known;
    if (page)
    {
        value = b->read_bytes.length;
        TRY(litryn_vector_append(&b->read_bytes, page, strlen(page)));
        TRY(chunk_read_add(b, bytes_before,
                           litryn_read_name(entry_element(e), LITRYN_READ_ENTRY_PAGE), reader,
                           value));
    }
    return LITRYN_OK;
}

/* The open contents' next entry: the first it lists of those its cursor has. */
static litryn_result next_entry(builder *b)
{
    open_contents *c = &b->contents;
    while ((c->next = litryn_semantic_next(&c->at)) != NULL &&
           !contents_lists(c->index, &c->listing, c->next))
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
    }
    return LITRYN_OK;
}

/* What contents `f` lists, as it finds it where it is entered (litryn_content_found). */
static litryn_result listing_found(builder *b, const frame *f, litryn_content_found *out)
{
    const litryn_semantic_index *index = semantics_of(b);
    litryn_held_names *names = &b->typography.result->store->records->names;
    litryn_typography_listing *listing = &out->contents;
    *out = (litryn_content_found){.object = {.notation = (const unsigned char *)""},
                                  .contents = f->shape.contents};
    TRY(litryn_held_names_copy(names, f->shape.contents.kind, &listing->kind));
    TRY(litryn_held_names_copy(names, f->shape.contents.style, &listing->style));
    litryn_semantic_cursor at = entries_from(index, listing, 0);
    const bool levels = listing->of == LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS;
    for (const litryn_semantic_entry *x; levels && (x = litryn_semantic_next(&at)) != NULL;)
    {
        TRY(charge(b, LITRYN_FLOW_LIMIT_VISITS, 1));
        if (contents_lists(index, listing, x) && (!out->least || x->level < out->least))
        {
            out->least = x->level;
        }
    }
    return LITRYN_OK;
}

/* A contents entered, or one open where a walk goes on after its entry `after` (NULL for none), its
 * listing `found`: its entries from the next one on, read-only paragraphs of generated text in
 * logical order. Headings of stories that are not read have none. */
static litryn_result open_entries(builder *b, const frame *f, litryn_flow_owner owner,
                                  const litryn_content_found *found,
                                  const litryn_semantic_entry *after)
{
    const litryn_semantic_index *index = semantics_of(b);
    b->contents =
        (open_contents){.node = f->authored ? f->node : litryn_authored_handle_null(),
                        .reader = f->authored ? f->node : caller_of(b, f),
                        .owner = owner,
                        .level = (litryn_u32)(f->depth - 1),
                        .context = f->context,
                        .listing = found->contents,
                        .index = index,
                        .at = entries_from(index, &found->contents,
                                           after ? litryn_semantic_place(index, after) + 1 : 0),
                        .least = found->least,
                        .first = !after};
    TRY(next_entry(b));
    return b->contents.next || after
               ? LITRYN_OK
               : declare_entry(b, NULL, NULL, litryn_text_itemization_length(b->flow.result));
}

/* The context the open contents' entry `e` is set in: a heading's of its level (LANGUAGE §8). */
static litryn_result entry_context(builder *b, const litryn_semantic_entry *e, size_t *context)
{
    const open_contents *c = &b->contents;
    *context = c->context;
    if (c->listing.of != LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS)
    {
        return LITRYN_OK;
    }
    b->typography.owner = c->owner;
    b->typography.level = c->level + 1; /* One of what is made inside it. */
    return litryn_typography_contents_entry(&b->typography, c->node, c->context, &c->listing,
                                            e->level, e->level - c->least, context);
}

/* What the occurrence added last, `f`, found is told of it while it is open, and what stands in it
 * takes it: a contents its entries from the one past `after` on, a figure its paragraphs. */
static litryn_result open_found(builder *b, const frame *f, litryn_flow_owner owner,
                                const litryn_content_found *found,
                                const litryn_semantic_entry *after)
{
    return found->contents.of ? open_entries(b, f, owner, found, after)
                              : open_shape_at(b, f->depth);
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
    /* The line after the builder's generated text, which it leaves as it found it. */
    litryn_vector *text = &b->typography.generated;
    const size_t had = text->length;
    TRY(litryn_semantic_label(c->index, &b->typography.near, e, text, NULL));
    TRY(litryn_vector_append(text, " ", text->length > had ? 1 : 0));
    const size_t title = text->length - had;
    TRY(litryn_vector_append(text, e->title, strlen(e->title)));
    const size_t n = text->length - had;
    const unsigned char *line = (const unsigned char *)text->data + had;
    litryn_text_label label;
    TRY(label_of(b, entry_element(e), 0, title ? title - 1 : 0, &label));
    const size_t before = b->report.work.flow.bytes;
    const size_t bytes_before = litryn_text_itemization_length(b->flow.result);
    const char *page = NULL;
    litryn_result status;
    if (c->listing.page_numbers)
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
        status = litryn_text_flow_generated_tabbed(&b->flow, &fragment, line, n, label, title,
                                                   (const unsigned char *)shown, strlen(shown));
    }
    else
    {
        status = litryn_text_flow_generated_paragraph(&b->flow, &fragment, line, n, label, title);
    }
    text->length = had;
    b->report.work.generated_bytes += b->report.work.flow.bytes - before;
    TRY(status);
    TRY(declare_entry(b, e, page, bytes_before));
    c->first = false;
    return next_entry(b);
}

/* The object paragraph just made keeps with its caption, written after it, with no space between
 * them but the caption's own. */
static litryn_result keep_with_caption(builder *b)
{
    litryn_text_flow_back at = {0};
    if (!litryn_text_flow_step_back(b->flow.result, &at) || !at.record)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_paragraph kept = *at.record->paragraph_defaults;
    kept.keep_with_next = 1;
    kept.lengths[LITRYN_PUBLISHING_SPACE_AFTER] =
        (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    kept.specified |= 1u << LITRYN_PUBLISHING_KEEP_WITH_NEXT | 1u << LITRYN_PUBLISHING_SPACE_AFTER;
    return set_paragraph(b, at.record, &kept);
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
    litryn_text_label label = {0};
    status = status == LITRYN_OK ? shape_label(b, f, &label) : status;
    if (status == LITRYN_OK)
    {
        status = litryn_text_flow_equation(&b->flow, &generated, &maths, whole, bytes, length,
                                           shape_generated(b, &f->shape), f->shape.generated_length,
                                           label, f->shape.equation_start);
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
        litryn_text_label label;
        TRY(shape_label(b, f, &label));
        return litryn_text_flow_equation(&b->flow, &number, &generated, (litryn_authored_origin){0},
                                         bytes, length, shape_generated(b, &f->shape),
                                         f->shape.generated_length, label, false);
    }
    const litryn_text_object object = {.math = true};
    return litryn_text_flow_inline_object(&b->flow, &generated, (litryn_authored_origin){0},
                                          &object, bytes, length);
}

/* What a node's generated text (its label, number or note mark, or a \\ref's text) read, as its
 * chunk's reads (litryn_read_names), which with the node's own options, or the call's that made it,
 * alone make the text. The chunk is the paragraph the text went to, or with none shown, the one
 * open or next. A text whose reads have no name declares nothing
 * (litryn_content_realization_chunks). */
static litryn_result declare_read(builder *b, const frame *f, size_t bytes_before)
{
    const litryn_readings from = readings_of(b);
    litryn_u64 names[2] = {0};
    bool known = litryn_read_names(element_of(f), &f->shape, b->label != 0, names);
    for (size_t k = 0; known && k < 2 && names[k]; ++k)
    {
        const size_t value = b->read_bytes.length;
        const bool page = litryn_reads_page(names[k]);
        const litryn_authored_handle reader = !page         ? litryn_authored_handle_null()
                                              : f->authored ? f->node
                                                            : caller_of(b, f);
        TRY(litryn_reads_label(names[k])
                ? LITRYN_OK
                : litryn_read_value(&from, names[k], NULL, &b->read_bytes, &known));
        known = known && (!page || litryn_authored_handle_is_valid(reader));
        TRY(known ? chunk_read_add(b, bytes_before, names[k],
                                   page ? (litryn_u64)reader.index + 1 : 0, value)
                  : LITRYN_OK);
    }
    b->undeclared |= !known;
    return LITRYN_OK;
}

/* Which digits of its labels the paragraph that ends holds itself
 * (litryn_text_flow_builder.digits): as the document's `digits` says, with the document's
 * composition where it has none of its own. */
static litryn_result settle_labels(void *user, const litryn_label_question *asked)
{
    builder *b = user;
    const litryn_content_document_context *document = b->request->document;
    litryn_label_question q = *asked;
    q.composition = q.composition ? q.composition : b->request->composition;
    q.amounts = b->request->amounts;
    q.kept = &b->digits_kept;
    TRY(document->digits(document->digits_user, &q));
    litryn_label_digits *own = b->labels.data;
    for (size_t k = 0; k < q.run_count; ++k)
    {
        litryn_label_digits_join(&own[q.runs[k].label], &q.runs[k].own);
    }
    return LITRYN_OK;
}

/* The values of the reads from `first` on that have a label, whose paragraphs have ended. */
static litryn_result settle_reads(builder *b, size_t first)
{
    const litryn_readings from = readings_of(b);
    chunk_read *reads = b->reads.data;
    for (size_t k = first; k < b->reads.length; ++k)
    {
        if (reads[k].label)
        {
            const litryn_label_digits *own = b->labels.data;
            bool known;
            reads[k].value = b->read_bytes.length;
            TRY(litryn_read_value(&from, reads[k].name, own + (reads[k].label - 1), &b->read_bytes,
                                  &known));
            reads[k].length = b->read_bytes.length - reads[k].value;
            b->undeclared |= !known;
        }
    }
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

/* The identity of the node the chunks an occurrence supplies are made from in a run whose cut
 * stands after `entered` of them (made_identity); zero for a body's own, and for one the walks
 * neither made nor stand in. */
static litryn_u64 identity_of(const builder *b, size_t occurrence, size_t entered)
{
    const size_t k = occurrence - b->identified; /* Modular: past them all before the first. */
    if (k < b->identities.length)
    {
        const made_identity *made = (const made_identity *)b->identities.data + k;
        return occurrence < entered ? made->own : made->identity;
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
static const open_level *level_here(const builder *b)
{
    const open_level *levels = b->levels.data;
    return levels && b->levels.length ? levels + (b->levels.length - 1) : NULL;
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

/* The identity of a node entered, for the chunks it supplies past a cut in it (made_identity). */
static litryn_u64 own_identity(const frame *f)
{
    return !f->authored ? 0
           : f->collected
               ? note_identity(f->node, note_space(f) == LITRYN_CONTENT_CHUNK_ENDNOTE_MARKS)
           : f->core == LITRYN_AUTHORED_CORE_CONTENTS || f->core == LITRYN_AUTHORED_CORE_ENDNOTES
               ? node_identity(f->node)
               : 0;
}

/* The identity of the node the chunks of a node entered are made from: what stands in the innermost
 * body a walk may stop in is one, but for what a paragraph holds before the first cut in it, and so
 * is a collected note; what stands inside any of them is made from that. So a run alone tells what
 * its chunks are made from, whatever became of a paragraph that began before it. */
static litryn_u64 made_from(const builder *b, const frame *f)
{
    const text_cut *run =
        b->cuts.length ? (const text_cut *)b->cuts.data + b->cuts.length - 1 : NULL;
    const size_t entered = run ? run->entered : 0;
    const open_level *in = level_here(b);
    if (f->authored && f->collected)
    {
        return own_identity(f);
    }
    return f->authored && in && f->parent == in->occurrence &&
                   (!in->whole || in->occurrence < entered)
               ? node_identity(f->node)
               : identity_of(b, f->parent, entered);
}

/* Whether bytes of the document are in the story's text where it is written. */
static bool in_text(const builder *b, const litryn_authored_origin *o)
{
    const size_t into = o->start - b->text_start; /* Modular: past its length before it. */
    return !o->source_entry && into <= b->text_length && o->length <= b->text_length - into;
}

/* The body of note `identity`, written at `whole`, entered where it is collected, or open where a
 * walk goes on in it: `before` bytes of such notes stand before it (open_note). */
static void enter_note(builder *b, litryn_u64 identity, const litryn_authored_origin *whole,
                       size_t before, bool alone)
{
    b->note = (open_note){.identity = identity,
                          .start = whole->start,
                          .before = before,
                          .after = before + whole->length,
                          .place = b->note.place,
                          .alone = alone};
}

/* What a node entered counts for its run: a note's mark or its body (builder.note), or that
 * endnotes are collected here, which one run does once, told apart from those before it. A note's
 * body is told by its mark's node alone, and what collects it by its own: neither names what
 * stands in a call. */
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
                         run->state.place == LITRYN_ASSEMBLY_NOTE || run->state.noted;
        run->flags |= LITRYN_CONTENT_CHUNK_COLLECTS;
    }
    if (!f->authored || !f->collected)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin whole;
    TRY(litryn_authored_result_whole(b->type_request.authored, f->node, &whole));
    const size_t before = b->note.after;
    enter_note(b, identity, &whole, before,
               run && in_text(b, &whole) &&
                   run->before[LITRYN_CONTENT_CHUNK_NOTE_SOURCE] == before);
    const begun_note note = {.chunk = litryn_text_build_count(&b->flow.result->chunks),
                             .identity = identity};
    return litryn_vector_append(&b->begun, &note, 1);
}

/* Where the styles the run being made read begin (text_cut.styles). */
static size_t run_styles(const builder *b)
{
    return b->cuts.length ? ((const text_cut *)b->cuts.data)[b->cuts.length - 1].styles : 0;
}

/* The run being made reads `own`, a style or an indentation. */
static litryn_result run_reads(builder *b, litryn_style_read own)
{
    return litryn_styles_read_add(&b->styles, run_styles(b), own);
}

/* What the document's text that layout failed at stands as, nothing for none. */
static const litryn_content_unset *unset_of(const builder *b)
{
    static const litryn_content_unset none = {0};
    const litryn_content_document_context *document = b->request->document;
    return document && document->unset ? document->unset : &none;
}

/* The call an invocation entered is, met. What it made, or its stand-in, is made from its bytes and
 * what is declared of the names in them, which no edit elsewhere in the text changes
 * (litryn_content_drive_request.text), but for what styles give it and the size a picture has: it
 * may be refused for those. A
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
    if (document && litryn_content_stand_in_of(document, call.invocation))
    {
        TRY(run_reads(b, (litryn_style_read){.name = litryn_read_name(0, LITRYN_READ_STYLE)}));
        TRY(run_reads(b, (litryn_style_read){.name = litryn_read_name(0, LITRYN_READ_DRAWN)}));
    }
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
                return LITRYN_OK;
            }
            return litryn_typography_stands(&b->typography, f->node, f->shape.info.kind,
                                            f->context);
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

/* Heading `f`, read, stands in no other, which is one paragraph. What else has a paragraph scope of
 * its own its typography refuses there. */
static litryn_result heading_stands(builder *b, const frame *f)
{
    litryn_typography_store *store = b->typography.result->store;
    const size_t in =
        litryn_typography_parent(store, litryn_typography_made(store, f->context), f->context);
    if (in != LITRYN_TYPOGRAPHY_NONE && litryn_typography_made(store, in)->in_heading)
    {
        b->flow.report.outcome = LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE;
    }
    return LITRYN_OK;
}

/* Footnote `f`, read, stands in no other, as a call may make it: the notes' text stands behind all
 * that has their marks. */
static void footnote_stands(builder *b, const frame *f)
{
    litryn_typography_store *store = b->typography.result->store;
    const bool mark = note_space(f) == LITRYN_CONTENT_CHUNK_FOOTNOTE_MARKS && !f->collected;
    for (size_t at = mark ? f->context : LITRYN_TYPOGRAPHY_NONE; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *in = litryn_typography_made(store, at);
        if (in->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            b->flow.report.outcome = LITRYN_TEXT_ITEMIZE_INVALID_STRUCTURE;
            return;
        }
        at = litryn_typography_parent(store, in, at);
    }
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
    b->before = b->typography.rows;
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
        TRY(f->shape.heading_level ? heading_stands(b, f) : LITRYN_OK);
        footnote_stands(b, f);
    }
    else if (f->authored)
    {
        TRY(litryn_typography_table_call(&b->typography, f->node, f->context, false));
    }
    entered->context = f->context;
    return LITRYN_OK;
}

/* The styles whose values were read since the last asked (litryn_typography_builder.styles_read)
 * are the run's, and with node `f`, read then, what stands in it stands in them: in the text's own
 * node, all of the text. So it is with the indentation the lines of a \\verbatim share. */
static litryn_result styles_read(builder *b, const frame *f)
{
    litryn_vector *read = &b->typography.styles_read;
    const bool text = f && f->parent == SIZE_MAX;
    const bool own = f && f->authored;
    for (size_t i = 0; i < read->length; ++i)
    {
        const size_t style = ((const size_t *)read->data)[i];
        TRY(run_reads(
            b, (litryn_style_read){.name = litryn_read_name(style + 1, text ? LITRYN_READ_TEXT_STYLE
                                                                            : LITRYN_READ_STYLE),
                                   .reader = own && !text ? node_identity(f->node) : 0,
                                   .depth = own ? f->depth : 0}));
    }
    litryn_vector_clear(read);
    return own && f->shape.literal == LITRYN_TYPOGRAPHY_LITERAL_LISTING
               ? run_reads(b, (litryn_style_read){.name = litryn_read_indent_name(f->shape.body),
                                                  .reader = node_identity(f->node),
                                                  .depth = f->depth,
                                                  .indented = true,
                                                  .indent = f->shape.listing_indent})
               : LITRYN_OK;
}

/* A read whose value is nothing, of the chunk open or next. */
static litryn_result chunk_read_bare(builder *b, litryn_u64 name)
{
    return chunk_read_add(b, litryn_text_itemization_length(b->flow.result), name, 0,
                          b->read_bytes.length);
}

/* `object`, made next or found by what is entered, is as large as its picture: the run reads the
 * picture's natural size (LITRYN_READ_DRAWN), but an image's, whose file the text's key has. */
static litryn_result reads_drawn(builder *b, const litryn_text_object *object)
{
    return object->artwork ? chunk_read_bare(b, litryn_content_drawn_name(object->resource))
                           : LITRYN_OK;
}

/* The same of the object of figure `node`, which stands for all the figure's bytes: its run reads
 * that they stand too (LITRYN_READ_EXTENT). One of a call's has no bytes of its own. */
static litryn_result reads_object(builder *b, litryn_authored_handle node,
                                  const litryn_text_object *object)
{
    const litryn_semantic_made written = {.call = litryn_authored_handle_null()};
    TRY(litryn_authored_handle_is_valid(node)
            ? chunk_read_bare(
                  b, litryn_read_name(litryn_semantic_element(node, written), LITRYN_READ_EXTENT))
            : LITRYN_OK);
    return reads_drawn(b, object);
}

/* Figure `occurrence`, all its bytes at `whole`, made its object, in the paragraphs its context
 * sets (litryn_text_flow_object). */
static litryn_result shape_object(builder *b, const litryn_content_occurrence *occurrence,
                                  litryn_authored_origin whole, const litryn_text_object *object,
                                  unsigned place)
{
    TRY(reads_object(b, occurrence->authored, object));
    return litryn_text_flow_object(&b->flow, occurrence->owner, occurrence->authored,
                                   occurrence->context, whole, object, place);
}

/* Figure `f`, entered as `occurrence`, all its bytes at `whole`, found its `object`, which stands
 * in no line of text, and made it, unless its caption is written first and is laid out above it. */
static litryn_result enter_shape(builder *b, const frame *f,
                                 const litryn_content_occurrence *occurrence,
                                 litryn_authored_origin whole, const litryn_text_object *object)
{
    const litryn_typography_shape *s = &f->shape;
    litryn_content_found found = {.object = *object,
                                  .place = s->object_place,
                                  .span = s->object_span,
                                  .above = s->figure_late};
    found.object.wrap =
        litryn_text_wrap_moved(object->wrap, (litryn_text_moved){.entry = whole.source_entry,
                                                                 .by = -(litryn_i64)whole.start});
    TRY(litryn_held_names_copy(&b->typography.result->store->records->names, object->resource,
                               &found.object.resource));
    TRY(litryn_content_occurrences_find(&b->occurrences, &found));
    TRY(open_found(b, f, occurrence->owner, &found, NULL));
    if (found.above)
    {
        return reads_drawn(b, object); /* What is found here the text past a cut takes as it is. */
    }
    TRY(shape_object(b, occurrence, whole, object, s->object_place));
    return s->figure_keep ? keep_with_caption(b) : LITRYN_OK;
}

/* The picture of the innermost figure open is reached: its object is made here where its caption is
 * written first. */
static litryn_result shape_below(builder *b)
{
    const open_shape *in =
        b->shapes.length ? (const open_shape *)b->shapes.data + b->shapes.length - 1 : NULL;
    const litryn_content_occurrence *o = NULL;
    const litryn_content_found *found =
        in ? litryn_content_occurrences_found(&b->occurrences, in->depth - 1, &o) : NULL;
    if (!found || !found->above)
    {
        return LITRYN_OK;
    }
    litryn_text_object object = found->object;
    const unsigned place = found->place;
    const litryn_content_occurrence figure = *o;
    litryn_authored_origin whole;
    TRY(lines_origin(b, figure.authored, &whole));
    object.wrap =
        litryn_text_wrap_moved(object.wrap, (litryn_text_moved){.entry = whole.source_entry,
                                                                .by = (litryn_i64)whole.start});
    TRY(litryn_text_flow_context(&b->flow, figure.context));
    return shape_object(b, &figure, whole, &object, place);
}

static litryn_result enter(builder *b, frame *f)
{
    litryn_content_occurrence occurrence = {0};
    litryn_authored_origin marker_origin = {0};
    bool cell_blank = false;
    f->occurrence = litryn_content_occurrences_count(&b->occurrences);
    TRY(f->parent == SIZE_MAX ? LITRYN_OK : styles_read(b, NULL));
    litryn_styles_read_end(&b->styles, f->depth);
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
    /* \\break(kind): the next paragraph of the text starts there (LANGUAGE "\\break"). In a table
     * it ends the paragraph before it alone: a table breaks between its rows. */
    if (f->shape.break_kind)
    {
        TRY(litryn_typography_table_of(b->typography.result->store, &(litryn_typography_cursor){0},
                                       f->context)
                    .table
                ? litryn_text_flow_boundary(&b->flow)
                : litryn_text_flow_break(&b->flow, f->shape.break_kind));
    }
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
    const made_identity made = {.identity = made_from(b, f), .own = own_identity(f)};
    TRY(litryn_vector_append(&b->identities, &made, 1));
    TRY(count_notes(b, f, made.identity));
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
    b->label = 0;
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
        b->heading_ended = SIZE_MAX;
        TRY(litryn_text_flow_heading(&b->flow, f->shape.heading_level));
        TRY(generated_shape_text(b, f, occurrence));
    }
    else if (f->shape.marker_length)
    {
        const litryn_typography_fragment fragment = {.owner = generated_owner(occurrence),
                                                     .text = litryn_authored_handle_null(),
                                                     .context = label_context(f)};
        litryn_text_label label;
        TRY(shape_label(b, f, &label));
        TRY(litryn_text_flow_marker(&b->flow, &fragment,
                                    (const unsigned char *)b->typography.generated.data +
                                        f->shape.marker_at,
                                    f->shape.marker_length, label));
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
        const litryn_text_object object = object_of(&f->shape);
        TRY(reads_drawn(b, &object));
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
        litryn_text_object object = object_of(&f->shape);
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
            object.margin = edge_of(place, false);
            TRY(reads_object(b, f->node, &object));
            return litryn_text_flow_inline_object(&b->flow, &fragment, whole, &object, NULL, 0);
        }
        TRY(enter_shape(b, f, &occurrence, whole, &object));
    }
    else if (f->shape.figure_visual)
    {
        TRY(shape_below(b));
    }
    else if (f->shape.contents.of)
    {
        litryn_content_found found;
        TRY(listing_found(b, f, &found));
        TRY(litryn_content_occurrences_find(&b->occurrences, &found));
        TRY(open_found(b, f, occurrence.owner, &found, NULL));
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
    if (!f->shape.contents.of && (f->shape.generated_length || f->shape.marker_length ||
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
    return cut_here(b, 0);
}

/* Whether paragraphs and blocks stand in the body of the construct whose context is `c`, `context`
 * of the store, as in a \\block's, an item's or a list's: in any other's, text of one paragraph. */
static bool holds_blocks(const litryn_typography_store *store, const litryn_typography_context *c,
                         size_t context)
{
    return c->body != LITRYN_TYPOGRAPHY_BODY_ANY ||
           ((c->container || c->list_item) &&
            litryn_typography_scope(store, c, context) == context);
}

/* The node entered, or open where a walk goes on, is a level (open_level). A chunk is made from a
 * child of a body, or where that is made whole from the body's own node or what it is kept with:
 * none is made from the other bodies' own (*identity, made_from). */
static litryn_result enter_level(builder *b, const frame *f, litryn_u64 *identity)
{
    const open_level *outer = level_here(b);
    const litryn_authored_kind kind = f->shape.info.kind;
    const bool construct = kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    open_level entered = {.occurrence = f->occurrence,
                          .context = f->context,
                          .depth = f->depth,
                          .core = f->core,
                          .collected = f->collected};
    if (f->parent != SIZE_MAX)
    {
        if (!outer || outer->occurrence != f->parent || !f->authored || f->invocation ||
            (construct && f->core == LITRYN_AUTHORED_CORE_NONE))
        {
            return LITRYN_OK;
        }
        /* The construct whose body it is, if it is one. */
        litryn_typography_store *store = b->typography.result->store;
        const litryn_typography_context *of = outer->core != LITRYN_AUTHORED_CORE_NONE
                                                  ? litryn_typography_made(store, outer->context)
                                                  : NULL;
        const bool blocks = of && holds_blocks(store, of, outer->context);
        entered.kept = outer->kept || !of || !of->sums_up ? outer->kept : f->depth;
        entered.noted = outer->kept ? outer->noted : outer->collected;
        entered.whole = !blocks || entered.kept != 0;
        entered.inner = !blocks && !construct && kind != LITRYN_AUTHORED_PARAGRAPH;
    }
    *identity = entered.whole ? *identity : 0;
    return litryn_vector_append(&b->levels, &entered, 1);
}

/* The bodies entered at `depth` or deeper end (end_bodies). */
static litryn_result end_levels(builder *b, size_t depth)
{
    while (b->levels.length && level_here(b)->depth >= depth)
    {
        --b->levels.length;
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

/* The paragraphs made since the last asked looked at: whether the text's are free objects alone. */
static litryn_result text_blank(builder *b)
{
    litryn_text_itemization *r = b->flow.result;
    litryn_text_cursor cursor = {0};
    for (const size_t count = litryn_text_build_begun(&r->chunks); b->shown < count; ++b->shown)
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
 * unless every condition holds. `apart`: what comes next goes on from no paragraph before it;
 * `next`: with a paragraph parted here, how that begins. */
static resume_state resume_here(const builder *b, litryn_assembly_place place, bool apart,
                                litryn_text_flow_next next)
{
    resume_state s;
    memset(&s, 0, sizeof(s));
    const litryn_text_flow_builder *f = &b->flow;
    const litryn_text_itemization *r = f->result;
    const bool parted = next != LITRYN_TEXT_FLOW_OTHER;
    const open_level *body = (f->paragraph == SIZE_MAX) != parted ? level_here(b) : NULL;
    litryn_typography_store *store = b->typography.result->store;
    const litryn_typography_context *own =
        body ? litryn_typography_made(store, body->context) : NULL;
    const bool table = own && own->table_kind;
    if (!own || (table && !litryn_typography_rows_part(&b->typography)) || b->undeclared ||
        b->generated_row != SIZE_MAX || f->pending || f->group != SIZE_MAX || f->log.length ||
        (f->heading_level && !parted) || f->list_marker || f->inline_only ||
        f->flow_context != body->context ||
        f->paragraph_scope != litryn_typography_scope(store, own, body->context) ||
        f->paragraph_defaults != own->paragraph_defaults ||
        !litryn_composition_spec_same(&f->paragraph_composition, &own->paragraph_composition) ||
        f->lone_placement != own->lone_placement || r->items.length || r->mappings.length ||
        r->bytes.length || r->open.record || r->ended || !bodies_shown(b) || read_ahead(b))
    {
        return s;
    }
    s.place = (unsigned char)place;
    s.generated_cr = f->generated_cr;
    s.pending_break = f->pending_break;
    s.continues =
        parted ? goes_on_with(next) : !apart && litryn_text_flow_continues(f, f->paragraph_scope);
    s.unindent = !parted && !apart && litryn_text_flow_unindents(f, body->context);
    s.separated = f->separated;
    s.empty = b->blank;
    s.generated_lines = f->generated_lines;
    s.depth = (unsigned)(body->depth - 1);
    s.noted = body->noted;
    s.gradients = litryn_typography_gradient_count(b->typography.result);
    return s;
}

/* Before what comes next in the innermost body: a paragraph left open in another scope than the
 * body's ends, as the next one's own context would end it, and the flow is in the body's. */
static litryn_result settle(builder *b)
{
    litryn_text_flow_builder *f = &b->flow;
    const open_level *body = level_here(b);
    const litryn_typography_context *own =
        litryn_typography_made(b->typography.result->store, body->context);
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

/* What was read ahead is the last paragraph's of the run being made, if it has one. */
static void read_behind(builder *b)
{
    const size_t count = litryn_text_build_count(&b->flow.result->chunks);
    const text_cut *cuts = b->cuts.data;
    chunk_read *reads = b->reads.data;
    const bool made = b->cuts.length && cuts[b->cuts.length - 1].chunk < count;
    for (size_t k = b->reads.length; made && k && reads[k - 1].chunk >= count; --k)
    {
        reads[k - 1].chunk = count - 1;
    }
}

/* Before a note's body, or past the last, where context `index`'s body collects them: the paragraph
 * open complete and that body's scope taken again, with no boundary: the note's own scope then
 * gives the one it gives after any other (litryn_text_flow_rescope). A footnote's text is set apart
 * from what it is collected after, nothing of which goes on into it. A note is written elsewhere
 * than what it is collected after, so its body begins a run: nothing is held over for it. */
static litryn_result before_note(builder *b, size_t index, bool footnote)
{
    TRY(litryn_text_flow_rescope(&b->flow, index));
    read_behind(b);
    if (footnote)
    {
        b->flow.separated = b->flow.generated_cr = false;
        b->flow.generated_lines = 0;
        b->flow.pending_break = 0;
    }
    return LITRYN_OK;
}

/* Whether a long paragraph is parted before a child of it: before one in PART_CHILDREN, told by its
 * number alone, which it keeps while it stands. */
static bool begins_part(litryn_authored_handle child)
{
    return !litryn_hash_slot(child.index, PART_CHILDREN - 1);
}

/* With a paragraph open before event `e`, the next child of `body`, the innermost: it is parted
 * there where that begins a part and PARTED_AFTER have begun in it before, and may be, *next what
 * the child begins with, else OTHER. Nothing after the place tells: an edit moves the end of no
 * part before it, and what a walk of all of the text parts there a later one does. */
static litryn_result part_before(builder *b, const open_level *body, const litryn_assembly_event *e,
                                 litryn_text_flow_next *next)
{
    const litryn_typography_request *q = &b->type_request;
    bool parted = false;
    *next = LITRYN_TEXT_FLOW_OTHER;
    if (e->kind != LITRYN_ASSEMBLY_ENTER)
    {
        return LITRYN_OK;
    }
    const bool shorter = b->children < PARTED_AFTER;
    b->children += shorter;
    if (shorter || !e->authored || b->undeclared || (body->noted && !b->note.alone) ||
        b->generated_row != SIZE_MAX || !begins_part(e->node))
    {
        return LITRYN_OK;
    }
    TRY(litryn_text_flow_begins(q->authored, q->source_id, q->source, e->node, next));
    TRY(litryn_text_flow_part(&b->flow, *next, body->context, &parted));
    if (!parted)
    {
        *next = LITRYN_TEXT_FLOW_OTHER;
        return LITRYN_OK;
    }
    b->flow.flow_context = body->context;
    return litryn_text_flow_context(&b->flow, body->context);
}

/* Before event `e` at a place of `body`, the innermost: the text cut there where a walk may stop
 * (resume_here), once after each chunk, its first place met then. The bytes before each cut, of the
 * text and of its notes, are more than before the one ahead of it, but after a note's or an
 * entry's, which stand together at the end of what has them. *stands: a cut is at this place. */
static litryn_result cut_at(builder *b, const open_level *body, const litryn_assembly_event *e,
                            bool *stands)
{
    const size_t depth = body->depth;
    const bool noted = body->noted;
    litryn_text_flow_next next = LITRYN_TEXT_FLOW_OTHER;
    const bool open = b->flow.paragraph != SIZE_MAX;
    if (open)
    {
        TRY(part_before(b, body, e, &next));
    }
    else
    {
        b->children = 0;
    }
    if (open ? next == LITRYN_TEXT_FLOW_OTHER : body->inner || body->kept)
    {
        return LITRYN_OK;
    }
    const size_t chunk = litryn_text_build_count(&b->flow.result->chunks);
    const size_t source = noted ? b->note.place : e->at - b->text_start;
    const size_t notes = noted ? b->note.before + (e->at - b->note.start) : b->note.after;
    const text_cut *last =
        b->cuts.length ? (const text_cut *)b->cuts.data + b->cuts.length - 1 : NULL;
    if (!last)
    {
        return LITRYN_OK;
    }
    const size_t before = last->before[LITRYN_CONTENT_CHUNK_SOURCE];
    const size_t notes_before = last->before[LITRYN_CONTENT_CHUNK_NOTE_SOURCE];
    if (last->chunk == chunk)
    {
        *stands = last->state.place == e->place && last->state.depth + 1 == depth &&
                  before == source && notes_before == notes;
        return LITRYN_OK;
    }
    if (source < before ||
        (source == before && notes <= notes_before && last->state.place != LITRYN_ASSEMBLY_NOTE &&
         last->state.place != LITRYN_ASSEMBLY_ENTRY))
    {
        return LITRYN_OK;
    }
    TRY(text_blank(b));
    /* A footnote's body goes on from nothing before it, and nothing from the last one: past the
     * body that collects them, the text's own or its wrapping \\block's, it has only blanks. */
    const bool apart = e->kind == LITRYN_ASSEMBLY_NOTES
                           ? !e->endnotes
                           : b->passed[LITRYN_CONTENT_CHUNK_FOOTNOTE_BODIES] != 0;
    text_cut cut = {.state = resume_here(b, e->place, apart, next),
                    .chunk = chunk,
                    .entered = litryn_content_occurrences_count(&b->occurrences),
                    .flags = LITRYN_CONTENT_CHUNK_CUT};
    if (cut.state.place == LITRYN_ASSEMBLY_NOWHERE)
    {
        return LITRYN_OK;
    }
    b->passed[LITRYN_CONTENT_CHUNK_SOURCE] = source;
    b->passed[LITRYN_CONTENT_CHUNK_NOTE_SOURCE] = notes;
    memcpy(cut.before, b->passed, sizeof(cut.before));
    TRY(take_shapes(b));
    TRY(cut_here(b, cut.state.depth));
    TRY(styles_read(b, NULL));
    litryn_styles_read_end(&b->styles, depth + 1);
    TRY(litryn_styles_read_run(&b->styles, &cut.styles));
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
    const open_level *body = level_here(b);
    const bool here = body && e->parent == body->occurrence;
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
        b->note.place = e->at - b->text_start;
        TRY(before_note(b, in->context, !e->endnotes));
        return here && e->place != LITRYN_ASSEMBLY_NOWHERE ? cut_at(b, body, e, stands) : LITRYN_OK;
    }
    /* The first entry stands with what came before its contents, which may list none. */
    if (!here || e->place == LITRYN_ASSEMBLY_NOWHERE ||
        (e->kind == LITRYN_ASSEMBLY_ENTRIES && (!b->contents.next || b->contents.first)))
    {
        return LITRYN_OK;
    }
    TRY(settle(b));
    return cut_at(b, body, e, stands);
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

/* Whether the builder refused what it was given. */
static bool refused(const builder *b)
{
    return b->report.outcome != LITRYN_CONTENT_REALIZED ||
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

/* What event `e` begins is written from its own byte of the text on (litryn_text_build_written), a
 * collected note's where the note is, or the call that made it, and what a call or a \\contents
 * shows where that is, behind notes the call collects too. */
static litryn_result written_from(builder *b, const litryn_assembly_event *e)
{
    const bool listed = e->kind == LITRYN_ASSEMBLY_ENTRIES;
    const litryn_authored_handle node = e->authored ? e->node : e->made.call;
    litryn_authored_origin o = {.start = e->at};
    bool written = e->place != LITRYN_ASSEMBLY_NOWHERE && !listed;
    if (!written && (listed || e->kind == LITRYN_ASSEMBLY_ENTER) &&
        litryn_authored_handle_is_valid(node))
    {
        TRY(litryn_authored_result_whole(b->type_request.authored, node, &o));
        written = in_text(b, &o);
    }
    if (written)
    {
        litryn_text_build_written(&b->flow.result->chunks, o.start);
    }
    return LITRYN_OK;
}

/* An assembly event realized, once what it stands past has ended (arrive). */
static litryn_result event_shown(builder *b, const litryn_assembly_event *e, size_t initial)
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
    return enter_level(b, &f,
                       &((made_identity *)b->identities.data)[b->identities.length - 1].identity);
}

/* The same, and where it is written told: with no paragraph open, or at a cut, before it, as a walk
 * that begins there does what one of the whole text does; else once it has ended the one open,
 * which is written where it began. */
static litryn_result realize_event(builder *b, const litryn_assembly_event *e, size_t initial,
                                   bool cut)
{
    const size_t open = cut ? SIZE_MAX : b->flow.paragraph;
    TRY(open == SIZE_MAX ? written_from(b, e) : LITRYN_OK);
    TRY(event_shown(b, e, initial));
    return open != SIZE_MAX && b->flow.paragraph != open ? written_from(b, e) : LITRYN_OK;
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
    const text_cut first = {.state =
                                resume_here(b, LITRYN_ASSEMBLY_GAP, false, LITRYN_TEXT_FLOW_OTHER),
                            .entered = litryn_content_occurrences_count(&b->occurrences),
                            .flags = LITRYN_CONTENT_CHUNK_CUT};
    TRY(cut_here(b, 0));
    return litryn_vector_append(&b->cuts, &first, 1);
}

/* The flow's end, once every event is realized. What a note's body made last is held by its own
 * chunk, for the text ends elsewhere and an edit between the two moves one alone. What was made
 * from a cut on that no chunk follows yet, by a line end behind the notes or a \\contents that
 * lists none, is the last chunk's, whose run begins there and is made again with it. */
static litryn_result walk_end(builder *b)
{
    TRY(end_levels(b, 0));
    TRY(styles_read(b, NULL));
    TRY(b->request->inline_only ? LITRYN_OK : litryn_text_flow_boundary(&b->flow));
    const litryn_text_itemization *r = b->flow.result;
    const text_cut *last =
        b->cuts.length ? (const text_cut *)b->cuts.data + b->cuts.length - 1 : NULL;
    const bool apart =
        last && last->chunk < litryn_text_build_count(&r->chunks) && !r->mappings.length;
    TRY(apart ? cut_here(b, 0) : LITRYN_OK);
    TRY(litryn_text_flow_finish(&b->flow));
    b->passed[LITRYN_CONTENT_CHUNK_SOURCE] = b->text_length;
    b->passed[LITRYN_CONTENT_CHUNK_NOTE_SOURCE] = b->note.after;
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
                                      .known = authored};
        o = litryn_content_occurrences_get(&b->occurrences, o->parent);
    }
    return LITRYN_OK;
}

/* The node event `e` enters, not read yet, the innermost level. */
static litryn_result look_enter(builder *b, const litryn_assembly_event *e)
{
    look *k = &b->look;
    TRY(litryn_vector_reserve(&k->levels, k->levels.length + 1));
    look_level *l = look_at(b, k->levels.length++);
    *l = (look_level){.known = true};
    TRY(event_frame(b, e, 0, &l->entered));
    /* A call that stood in when the walk met it is entered as one that made its bytes. */
    return (e->authored && !e->invocation) || e->collected ? stands_in(b, &l->entered, &l->passed)
                                                           : LITRYN_OK;
}

/* The context what stands in level `i` directly is read in. */
static size_t look_context(const builder *b, size_t i)
{
    return i ? look_at(b, i - 1)->entered.context : b->look.initial;
}

/* The outermost level that stands in now passed, and with it all in it; *passed where there is
 * one, then entered as what stands in (read_entered). */
static litryn_result look_pass(builder *b, bool *passed)
{
    look *k = &b->look;
    *passed = false;
    for (size_t i = 0; i < k->levels.length && !*passed; ++i)
    {
        look_level *l = look_at(b, i);
        TRY(l->passed ? LITRYN_OK : stands_in(b, &l->entered, &l->passed));
        *passed = l->passed;
        TRY(*passed && l->entered.authored
                ? litryn_typography_table_call(&b->typography, l->entered.node, look_context(b, i),
                                               i != k->at)
                : LITRYN_OK);
        k->levels.length = *passed ? i + 1 : k->levels.length;
    }
    return LITRYN_OK;
}

/* The contexts of the entries a contents lists read, none of them made. */
static litryn_result look_entries(builder *b, const frame *f, litryn_flow_owner owner)
{
    litryn_content_found found;
    TRY(listing_found(b, f, &found));
    TRY(open_entries(b, f, owner, &found, NULL));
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
        l->entered.context = look_context(b, i);
        l->entered.shape = (litryn_typography_shape){0};
        litryn_content_occurrence occurrence = {0};
        bool blank = false;
        TRY(read_entered(b, &l->entered, &occurrence, &blank));
        TRY(l->entered.shape.contents.of ? look_entries(b, &l->entered, occurrence.owner)
                                         : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* On once what was refused last is mended: the level that stands in for it is passed. With none
 * that does, an option the level refused read is left out, or what stands in is inside it (a
 * figure's caption): it is read again, and what is refused then is told, until nothing is. Those
 * round it were read without a refusal, so without that option. The rows of a table open are as
 * they were before it was read. */
static litryn_result look_on(builder *b)
{
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && !b->look.over)
    {
        bool passed = false;
        b->typography.rows = b->before;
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

/* A look begun at event `e`, where the walk was refused. */
static litryn_result look_begin(builder *b, const litryn_assembly_event *e)
{
    look *k = &b->look;
    litryn_result s = litryn_vector_init(&k->levels, b->bodies.allocator, sizeof(look_level),
                                         _Alignof(look_level));
    s = s == LITRYN_OK ? tell(b) : s;
    if (s != LITRYN_OK || k->over)
    {
        return s;
    }
    TRY(look_open(b, e->parent));
    TRY(e->kind == LITRYN_ASSEMBLY_ENTER ? look_enter(b, e) : LITRYN_OK);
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
    TRY(look_enter(b, e));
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
        TRY(realize_event(b, e, initial, stands));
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
    return told_end(b, s);
}

/* A realization's text and its contexts done: read alone from here. */
static litryn_result seal(litryn_content_realization *result)
{
    const size_t end = litryn_text_build_next(&result->items->chunks).occurrence;
    const litryn_result status = litryn_typography_store_finish(result->typography->store, end);
    return status == LITRYN_OK ? litryn_text_itemization_seal(result->items) : status;
}

static void labels_hold(const void *numbers)
{
    litryn_semantic_numbers_hold(numbers);
}

static void labels_drop(const void *numbers)
{
    litryn_semantic_numbers_drop(numbers);
}

static litryn_result labels_read(const void *numbers, litryn_u64 element, litryn_vector *out)
{
    return litryn_semantic_numbers_label(numbers, element, out);
}

static bool labels_same(const void *numbers, const void *others)
{
    return litryn_semantic_numbers_read_same(numbers, others, SIZE_MAX);
}

/* The labels the text's digits are read from where it is shown (litryn_text_digits), when it may
 * have such (litryn_content_document_context.digits): those of the index its texts read; and who
 * says which these are. */
static void text_labels(builder *b)
{
    const litryn_content_document_context *document = b->request->document;
    const litryn_semantic_index *index = document && document->digits ? semantics_of(b) : NULL;
    if (index && index->numbers)
    {
        litryn_text_build_label(&b->flow.result->chunks,
                                &(litryn_text_labels){.of = index->numbers,
                                                      .hold = labels_hold,
                                                      .drop = labels_drop,
                                                      .label = labels_read,
                                                      .same = labels_same});
        b->flow.digits = settle_labels;
        b->flow.digits_user = b;
    }
}

static litryn_result build(builder *b, litryn_allocator allocator)
{
    TRY(litryn_vector_init(&b->bindings, allocator, sizeof(litryn_content_binding),
                           _Alignof(litryn_content_binding)));
    TRY(litryn_vector_init(&b->stack, allocator, sizeof(frame), _Alignof(frame)));
    TRY(litryn_vector_init(&b->bodies, allocator, sizeof(open_body), _Alignof(open_body)));
    TRY(litryn_vector_init(&b->levels, allocator, sizeof(open_level), _Alignof(open_level)));
    TRY(litryn_vector_init(&b->shapes, allocator, sizeof(open_shape), _Alignof(open_shape)));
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
    b->flow.blank = unset_of(b)->blank;
    b->flow.blank_count = unset_of(b)->blank_count;
    b->flow.no_maths = unset_of(b)->no_maths;
    b->flow.budget = &b->report.work.flow;
    b->flow.inline_only = b->request->inline_only;
    litryn_allocator text;
    TRY(litryn_content_storage_text(&b->result->storage, lasting, &text));
    TRY(litryn_text_flow_init(&b->flow, text, b->typography.result));
    text_labels(b);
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
    const litryn_text_paragraph p = litryn_text_place_begun(at);
    return p.record && p.identity.domain == LITRYN_FLOW_AUTHORED &&
                   (p.record->transient || p.record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
               ? p.identity.occurrence
               : SIZE_MAX;
}

/* The identity of the node the chunk at `at` is made from, in a run whose cut stands after
 * `entered` occurrences: the first its suppliers have in order (what a body writes between its
 * children is none's), else the one of its empty paragraph. */
static litryn_u64 chunk_identity(const builder *b, const litryn_text_place *at, size_t entered)
{
    litryn_u64 identity = 0;
    for (size_t k = 0; !identity && k < at->chunk->supplier_count; ++k)
    {
        identity = identity_of(b, litryn_text_place_supplier(at, k).owner.occurrence, entered);
    }
    return identity ? identity : identity_of(b, paragraph_occurrence(at), entered);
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
    const litryn_u64 identity = chunk_identity(b, at, run->entered);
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
    /* The styles its run read, whose value says only whether they changed, and the indentation. */
    const litryn_style_read *styles = b->styles.runs.data;
    c->styles = first ? run->styles : c->styles;
    for (const size_t end = !first ? c->styles
                            : next ? next->styles
                                   : b->styles.runs.length;
         status == LITRYN_OK && c->styles < end; ++c->styles)
    {
        status = litryn_style_read_declare(&styles[c->styles], build);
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
    const litryn_style_read *styles = b->styles.runs.data;
    size_t k = c->styles;
    while (k < b->styles.runs.length && styles[k].reader)
    {
        ++k;
    }
    return k == b->styles.runs.length && c->read == b->reads.length && c->note == b->begun.length;
}

/* Its chunks as the driver walks them (litryn_content_realization_chunks), made with its chunks'
 * allocator, which outlives every view holding them; none when it declares none. */
static litryn_result record_chunks(builder *b, litryn_content_realization *r)
{
    TRY(settle_reads(b, 0));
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
    litryn_vector_destroy(&b->stack);
    litryn_content_occurrences_destroy(&b->occurrences);
    litryn_vector_destroy(&b->bodies);
    litryn_vector_destroy(&b->levels);
    litryn_vector_destroy(&b->shapes);
    litryn_vector_destroy(&b->bindings);
    litryn_vector_destroy(&b->look.levels);
    litryn_vector_destroy(&b->digits_kept);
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
    litryn_vector_destroy(&b->labels);
    litryn_vector_destroy(&b->cuts);
    litryn_styles_read_destroy(&b->styles);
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
        status = litryn_vector_init(&b.identities, bounded, sizeof(made_identity),
                                    _Alignof(made_identity));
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
        status = litryn_vector_init(&b.labels, bounded, sizeof(litryn_label_digits),
                                    _Alignof(litryn_label_digits));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.digits_kept, bounded, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.cuts, bounded, sizeof(text_cut), _Alignof(text_cut));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_styles_read_init(&b.styles, bounded);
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
    litryn_vector round;     /* What a touched range is in (round_touched), litryn_authored_body. */
    litryn_vector read;      /* A read's value (read_number), */
    litryn_semantic_near near; /* and where it was read. */
    litryn_vector readers;     /* The chunks reading a name (read_by), of size_t. */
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

/* What the values its chunks read are read from now. */
static litryn_readings readings_now(drive *d)
{
    const litryn_content_document_context *document = d->request->document;
    return (litryn_readings){.graph = document ? document->publishing : NULL,
                             .index = d->request->semantics,
                             .near = &d->near,
                             .pages = drive_pages(d),
                             .authored = d->request->authored,
                             .source = d->request->source,
                             .source_id = document ? document->source_id : (litryn_source_id){0},
                             .story = document ? document->story : 0,
                             .date = d->request->baseline.date,
                             .renewed = d->request->renewed,
                             .renewed_count = d->request->renewed_count};
}

/* The value name `name` reads now (litryn_read_value), appended to `out`. */
static litryn_result read_now(drive *d, litryn_u64 name, const litryn_label_digits *own,
                              litryn_vector *out, bool *known)
{
    const litryn_readings from = readings_now(d);
    return litryn_read_value(&from, name, own, out, known);
}

/* The ranges a stage states (litryn_driver_stage.changed): NULL when the request states no
 * change, else the drive's, which may be none. */
static const litryn_u64 *stated_ranges(const drive *d)
{
    static const litryn_u64 none[2] = {0, 0};
    const litryn_semantic_changes *x = d->request->changes;
    return !x || !x->stated ? NULL : d->changed.length ? d->changed.data : none;
}

/* A chunk's read (litryn_driver_stage.read): what it names, now (litryn_read_value). */
static litryn_result read_number(void *user, litryn_u64 name, const unsigned char **value,
                                 size_t *length, bool *known)
{
    drive *d = user;
    litryn_vector_clear(&d->read);
    DRIVE_TRY(read_now(d, name, NULL, &d->read, known));
    *value = d->read.data;
    *length = d->read.length;
    return LITRYN_OK;
}

/* Whether a chunk's read of a text with a label stands (litryn_driver_stage.stands): it is the
 * same now by the digits its text holds itself, which the value it holds begins with. */
static litryn_result label_stands(drive *d, litryn_u64 name, const unsigned char *held,
                                  size_t length, bool *stands)
{
    litryn_label_digits own;
    *stands = false;
    if (length < sizeof(own))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(&own, held, sizeof(own));
    bool known;
    litryn_vector_clear(&d->read);
    DRIVE_TRY(read_now(d, name, &own, &d->read, &known));
    *stands = known && d->read.length == length && !memcmp(d->read.data, held, length);
    return LITRYN_OK;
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

/* The one that read the contents' entry of `element` (litryn_reads_entry). */
static litryn_result entry_by(drive *d, litryn_u64 element, litryn_u64 reader, size_t *chunk)
{
    const unsigned char *value;
    size_t length;
    DRIVE_TRY(read_by(d, litryn_read_name(element, LITRYN_READ_LABEL + LITRYN_READ_ENTRY), reader,
                      chunk, &value, &length));
    return *chunk < d->count ? LITRYN_OK
                             : read_by(d, litryn_read_name(element, LITRYN_READ_ENTRY), reader,
                                       chunk, &value, &length);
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

/* Bytes of the last text runs of it go through one after another, the text's own or a note's where
 * that is collected: a run begins as far past byte `at` as `space` counts before it past `from`. */
typedef struct stretch
{
    size_t space, at, from;
} stretch;

static stretch text_stretch(const drive *d)
{
    return (stretch){.space = LITRYN_CONTENT_CHUNK_SOURCE, .at = d->last->text_start};
}

static size_t byte_at(const drive *d, const stretch *t, size_t j)
{
    return t->at + (counted_before(d, t->space, j) - t->from);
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

/* The node open `level` deep where its run `j` begins, the text's own for 0, and the chunk that is
 * in: null and its chunk count for none. */
static litryn_authored_handle open_at(const drive *d, size_t j, size_t level, size_t *chunk)
{
    litryn_text_cursor cursor = {0};
    const litryn_text_nodes *nodes = NULL;
    litryn_text_place at;
    *chunk = 0;
    if (!level)
    {
        return d->request->text;
    }
    const litryn_text_node *opener = litryn_text_place_opener(
        litryn_text_place_at(&cursor, d->was->chunks, j), level, &nodes, &at);
    *chunk = opener ? at.index : d->count;
    return opener ? opener->authored : litryn_authored_handle_null();
}

/* Whether a walk may go on from its run `j` though bytes touched begin where it does, or in what a
 * paragraph parted there goes on with: it begins before a child of the body open there, and one of
 * that body's still begins at byte `now`, where a paragraph is parted one that begins a part too
 * and with what that one did. */
static litryn_result child_stands(const drive *d, size_t j, size_t now, bool *out)
{
    const litryn_content_drive_request *q = d->request;
    const resume_state s = state_at(d, j);
    *out = false;
    if (s.place != LITRYN_ASSEMBLY_CHILD)
    {
        return LITRYN_OK;
    }
    size_t chunk;
    const litryn_authored_handle body = open_at(d, j, s.depth, &chunk);
    litryn_authored_node_info info;
    if (litryn_authored_result_node(q->authored, body, &info) != LITRYN_OK)
    {
        return LITRYN_OK; /* Replaced. */
    }
    size_t index = 0;
    litryn_authored_handle child;
    bool skipped = true;
    litryn_text_flow_next next = LITRYN_TEXT_FLOW_OTHER;
    DRIVE_TRY(litryn_authored_reuse_child_at(q->authored, body, now, &index, &child));
    DRIVE_TRY(litryn_authored_handle_is_valid(child)
                  ? litryn_content_assembly_skips(q->document, child, &skipped)
                  : LITRYN_OK);
    DRIVE_TRY(
        !skipped && parted_at(&s)
            ? litryn_text_flow_begins(q->authored, q->document->source_id, q->source, child, &next)
            : LITRYN_OK);
    *out =
        !skipped && (!parted_at(&s) || (begins_part(child) && s.continues == goes_on_with(next)));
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

/* How many rows of tables the last realization has before its run `j`. */
static size_t rows_at(const drive *d, size_t j)
{
    return litryn_typography_rows_before(d->last->store, old_base_of(d, j).context);
}

/* The context of the innermost table open where the last realization's run `j` begins,
 * LITRYN_TYPOGRAPHY_NONE for none. Round a level that stands in no table none is open. */
static size_t table_open_at(const drive *d, size_t j)
{
    litryn_text_cursor cursor = {0};
    litryn_typography_cursor at = {0};
    const litryn_text_place *p = litryn_text_place_at(&cursor, d->was->chunks, j);
    for (size_t level = state_at(d, j).depth; p && level; --level)
    {
        const size_t own = litryn_text_place_outer(p, LITRYN_TEXT_NUMBER_LEVEL + level).context;
        const litryn_typography_context *c = litryn_typography_context_in(d->last->store, &at, own);
        if (!c || !c->table_kind)
        {
            break;
        }
        if (litryn_typography_table_own(d->last->store, &at, own))
        {
            return own;
        }
    }
    return LITRYN_TYPOGRAPHY_NONE;
}

/* What that table has told, zero for none. */
static litryn_typography_rows table_at(const drive *d, size_t j)
{
    const size_t table = table_open_at(d, j);
    return table == LITRYN_TYPOGRAPHY_NONE
               ? (litryn_typography_rows){0}
               : litryn_typography_rows_told(d->last->store, &(litryn_typography_cursor){0}, table,
                                             old_base_of(d, j).context);
}

/* Whether touched range `k`, which begins in run `j` of stretch `t`, is all in the part of a
 * paragraph that goes on there, and makes no written cell of it: what that stands in then reads as
 * it did. */
static litryn_result in_part(const drive *d, const stretch *t, size_t j, const resume_state *s,
                             size_t k, bool *out)
{
    const litryn_authored_result *authored = d->request->authored;
    const litryn_edit_range *r = &d->touched.range[k];
    const size_t next =
        litryn_driver_sequence_find_flagged(d->last->chunks, j + 1, LITRYN_CONTENT_CHUNK_CUT);
    *out = false;
    if (next >= d->count || byte_at(d, t, next) < r->end)
    {
        return LITRYN_OK;
    }
    size_t chunk;
    const resume_state after = state_at(d, next);
    const litryn_authored_handle paragraph = open_at(d, j, s->depth, &chunk);
    litryn_authored_node_info info;
    if (!parted_at(&after) || after.depth != s->depth ||
        !litryn_authored_handle_equal(open_at(d, next, s->depth, &chunk), paragraph) ||
        litryn_authored_result_node(authored, paragraph, &info) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    const size_t from = r->start + d->touched.moved[k];
    const bool table = table_open_at(d, j) != LITRYN_TYPOGRAPHY_NONE;
    size_t i = 0;
    DRIVE_TRY(table ? litryn_authored_reuse_own_before(authored, paragraph, from, &i) : LITRYN_OK);
    for (*out = true; *out && table && i < info.child_count; ++i)
    {
        litryn_authored_child_span at;
        litryn_authored_node_info c;
        litryn_authored_construct_info construct = {0};
        DRIVE_TRY(litryn_authored_reuse_child_span(authored, paragraph, i, &at));
        if (at.start >= from + r->length)
        {
            break;
        }
        DRIVE_TRY(litryn_authored_result_node(authored, at.child, &c));
        DRIVE_TRY(c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION
                      ? litryn_authored_result_construct(authored, at.child, &construct)
                      : LITRYN_OK);
        *out = construct.core_form != LITRYN_AUTHORED_CORE_CELL;
    }
    return LITRYN_OK;
}

/* How deep the outermost level kept whole but for its long paragraphs stands of those open before
 * the last realization's run `j` (open_level.kept), 0 for none. */
static size_t kept_at(const drive *d, size_t j)
{
    litryn_text_cursor cursor = {0};
    litryn_typography_cursor at = {0};
    const litryn_text_place *p = litryn_text_place_at(&cursor, d->was->chunks, j);
    const size_t depth = state_at(d, j).depth;
    for (size_t level = 1; p && level < depth; ++level)
    {
        const litryn_typography_context *c = litryn_typography_context_in(
            d->last->store, &at,
            litryn_text_place_outer(p, LITRYN_TEXT_NUMBER_LEVEL + level).context);
        if (c && c->sums_up)
        {
            return level + 1;
        }
    }
    return 0;
}

/* What stands kept whole round its run `*j` (open_level) made again where each of it began, `*j`
 * then the first of those runs. */
static litryn_result make_kept(const drive *d, size_t *j, litryn_vector *runs)
{
    const size_t depth = state_at(d, *j).depth;
    const size_t kept = kept_at(d, *j);
    const size_t inside = *j;
    for (size_t level = kept; level && level < depth; ++level)
    {
        size_t chunk;
        (void)open_at(d, inside, level, &chunk);
        if (chunk >= d->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t run = run_of(d, chunk);
        DRIVE_TRY(litryn_vector_append(runs, &run, 1));
        *j = level == kept ? run : *j;
    }
    return LITRYN_OK;
}

/* The runs touched range `k` makes again, which begins in run `j` of stretch `t`, or in what that
 * goes on into, added to `runs`: with more touched there than the text of a long paragraph, what
 * that is kept with too. A table's row reads whether as many rows follow as it has footer rows, and
 * a header row whether another does: with any such, the runs so many rows before begin in too, back
 * to the one the table begins in. */
static litryn_result make_touched(const drive *d, const stretch *t, size_t j, size_t k,
                                  litryn_vector *runs)
{
    DRIVE_TRY(litryn_vector_append(runs, &j, 1));
    const resume_state s = state_at(d, j);
    bool part = false;
    DRIVE_TRY(s.depth && kept_at(d, j) ? in_part(d, t, j, &s, k, &part) : LITRYN_OK);
    if (part)
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(make_kept(d, &j, runs));
    litryn_typography_rows told = table_at(d, j);
    const size_t back = told.footers ? told.footers : told.headers != 0;
    const size_t rows = back ? rows_at(d, j) : 0;
    for (size_t before = rows; back && told.columns && rows - before < back;)
    {
        j = run_of(d, j - 1);
        DRIVE_TRY(rows_at(d, j) != before ? litryn_vector_append(runs, &j, 1) : LITRYN_OK);
        DRIVE_TRY(state_at(d, j).noted ? LITRYN_OK : make_kept(d, &j, runs));
        told = table_at(d, j);
        before = rows_at(d, j);
    }
    return LITRYN_OK;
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
    const size_t runs[] = {run_of(d, d->footed - 1), was != SIZE_MAX ? run_before(d, x) : 0};
    return litryn_vector_append(&d->positions, runs, was != SIZE_MAX ? 2 : 1);
}

static int by_position(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* The stretch of the last realization's note `identity`, whose body its run `first` begins with or
 * has first of all: *is false where the note does not stand as it did. */
static litryn_result note_stretch(const drive *d, litryn_u64 identity, size_t first, stretch *out,
                                  bool *is)
{
    litryn_authored_origin whole;
    DRIVE_TRY(litryn_authored_result_whole(d->request->authored, noted_node(identity), &whole));
    const size_t was = litryn_edit_index_last(&d->touched, whole.start, NULL);
    *out = (stretch){.space = LITRYN_CONTENT_CHUNK_NOTE_SOURCE,
                     .at = was,
                     .from = counted_before(d, LITRYN_CONTENT_CHUNK_NOTE_SOURCE, first)};
    *is = !whole.source_entry && was != SIZE_MAX;
    return LITRYN_OK;
}

/* The run of a note's stretch the bytes before byte `x` of it are in, `first` the one its body
 * begins in. */
static size_t noted_before(const drive *d, const stretch *t, size_t first, size_t x)
{
    const size_t j = litryn_driver_sequence_find(d->last->chunks, t->space, t->from + (x - t->at));
    return j <= first ? first : byte_at(d, t, j) < x ? j : run_of(d, j - 1);
}

/* The runs of stretch `t` touched range `k` makes again, added to `runs`: the one it begins in, or
 * where it begins with one, that one if the child there still begins there, else the one before it,
 * as the place itself may be gone (make_touched). One that a parted paragraph goes on in begins
 * where it does because of what it begins with: with that no longer so, the one before it too. A
 * note's body begins in its run `first`. */
static litryn_result run_touched(const drive *d, const stretch *t, size_t first, size_t k,
                                 litryn_vector *runs)
{
    const litryn_edit_range *r = &d->touched.range[k];
    const bool noted = t->space == LITRYN_CONTENT_CHUNK_NOTE_SOURCE;
    const size_t start = r->start > t->at ? r->start : t->at;
    size_t j = litryn_driver_sequence_find(d->last->chunks, t->space, t->from + (start - t->at));
    bool stands = false;
    if (j < d->count && byte_at(d, t, j) == start)
    {
        DRIVE_TRY(child_stands(d, j, r->start + d->touched.moved[k], &stands));
    }
    j = stands ? j : noted ? noted_before(d, t, first, start) : run_before(d, start - t->at);
    DRIVE_TRY(make_touched(d, t, j, k, runs));
    const resume_state s = state_at(d, j);
    if (!stands && parted_at(&s) && s.noted == noted)
    {
        const size_t at = litryn_edit_index_place(&d->touched, byte_at(d, t, j));
        DRIVE_TRY(child_stands(d, j, at, &stands));
        DRIVE_TRY(stands ? LITRYN_OK : make_touched(d, t, run_of(d, j - 1), k, runs));
    }
    return LITRYN_OK;
}

/* The runs that stand in the \\verbatim whose Content `body` is touched, where the indentation its
 * lines share is not what they read (LITRYN_READ_INDENT), added to `positions`. */
static litryn_result indent_touched(drive *d, litryn_authored_handle body)
{
    const litryn_u64 name = litryn_read_indent_name(body);
    const size_t before = d->positions.length;
    bool known = false;
    DRIVE_TRY(litryn_driver_sequence_readers(d->last->chunks, name, name + 1, &d->positions));
    if (d->positions.length == before)
    {
        return LITRYN_OK;
    }
    litryn_driver_chunk c;
    DRIVE_TRY(litryn_driver_sequence_chunk(d->last->chunks,
                                           ((const size_t *)d->positions.data)[before], &c));
    litryn_vector_clear(&d->read);
    DRIVE_TRY(read_now(d, name, NULL, &d->read, &known));
    for (size_t i = 0; known && i < c.read_count; ++i)
    {
        const litryn_driver_read *r = &c.reads[i];
        if (r->name == name && r->length == d->read.length &&
            !memcmp(c.values + r->value, d->read.data, r->length))
        {
            d->positions.length = before;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The runs touched range `k` makes again for what it is in: those that read how far a figure round
 * it goes (LITRYN_READ_EXTENT), or what the lines of a \\verbatim share (indent_touched). */
static litryn_result round_touched(drive *d, size_t k)
{
    const litryn_authored_result *authored = d->request->authored;
    const litryn_edit_range *r = &d->touched.range[k];
    const size_t named = d->positions.length;
    litryn_vector_clear(&d->round);
    DRIVE_TRY(litryn_authored_reuse_content_path(authored, r->start + d->touched.moved[k],
                                                 r->length, &d->round));
    const litryn_authored_body *round = d->round.data;
    for (size_t i = 0; i < d->round.length; ++i)
    {
        litryn_authored_construct_info construct = {0};
        const litryn_semantic_made written = {.call = litryn_authored_handle_null()};
        litryn_authored_node_info holder = {0}; /* Of braces in a paragraph's words, that. */
        DRIVE_TRY(litryn_authored_handle_is_valid(round[i].holder)
                      ? litryn_authored_result_node(authored, round[i].holder, &holder)
                      : LITRYN_OK);
        DRIVE_TRY(holder.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION
                      ? litryn_authored_result_construct(authored, round[i].holder, &construct)
                      : LITRYN_OK);
        if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
        {
            const litryn_u64 name = litryn_read_name(
                litryn_semantic_element(round[i].holder, written), LITRYN_READ_EXTENT);
            DRIVE_TRY(
                litryn_driver_sequence_readers(d->last->chunks, name, name + 1, &d->positions));
        }
        DRIVE_TRY(construct.core_form == LITRYN_AUTHORED_CORE_LISTING
                      ? indent_touched(d, round[i].content)
                      : LITRYN_OK);
    }
    size_t *runs = d->positions.data;
    for (size_t i = named; i < d->positions.length; ++i)
    {
        runs[i] = run_of(d, runs[i]);
    }
    return LITRYN_OK;
}

/* The runs of the last realization the touched bytes make again, ascending. */
static litryn_result touched_runs(drive *d)
{
    const stretch text = text_stretch(d);
    for (size_t k = d->own; k < d->touched.count; ++k)
    {
        DRIVE_TRY(run_touched(d, &text, 0, k, &d->positions));
        DRIVE_TRY(round_touched(d, k));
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
     * reads once it is done (litryn_content_page_reads_record). */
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
    litryn_vector named; /* The runs one note's bytes touched make again (name_touched). */
    litryn_vector runs;  /* walk_run: a walk going on from the last one's end is its. */
} resumed;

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
                                                   .composition = q->composition,
                                                   .amounts = q->amounts,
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
    DRIVE_TRY(litryn_styles_read_init(&b->styles, bounded));
    INIT(identities, made_identity);
    INIT(above, open_identity);
    INIT(begun, begun_note);
    INIT(reads, chunk_read);
    INIT(read_bytes, unsigned char);
    INIT(labels, litryn_label_digits);
    INIT(digits_kept, litryn_u64);
    INIT(cuts, text_cut);
    INIT(bindings, litryn_content_binding);
    INIT(stack, frame);
    INIT(bodies, open_body);
    INIT(levels, open_level);
    INIT(shapes, open_shape);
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
    b->flow.blank = unset_of(b)->blank;
    b->flow.blank_count = unset_of(b)->blank_count;
    b->flow.no_maths = unset_of(b)->no_maths;
    b->flow.budget = &b->report.work.flow;
    litryn_allocator retained;
    DRIVE_TRY(litryn_content_storage_text(&d->result->storage, d->chunk_allocator, &retained));
    const litryn_result initialized =
        litryn_text_flow_init(&b->flow, retained, b->typography.result);
    d->result->items = b->flow.result;
    DRIVE_TRY(initialized);
    text_labels(b);
    b->flow.locate = q->reuse.locate;
    b->flow.locate_user = q->reuse.locate_user;
    return litryn_text_itemization_lasting(b->flow.result, d->chunk_allocator);
}

/* The entry of contents `f` the last realization's run before `at` made, which the walk goes on
 * after: refused where that is none of its entries, or none now. NULL for no contents. */
static litryn_result entry_before(resumed *rd, size_t at, const frame *f,
                                  const litryn_content_found *found,
                                  const litryn_semantic_entry **out)
{
    const litryn_semantic_index *index = semantics_of(&rd->b);
    litryn_driver_chunk last = {0};
    *out = NULL;
    if (!found->contents.of)
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(at ? litryn_driver_sequence_chunk(rd->d->last->chunks, at - 1, &last) : LITRYN_OK);
    for (size_t k = 0; k < last.read_count && index && !*out; ++k)
    {
        const litryn_driver_read *r = &last.reads[k];
        *out = litryn_reads_entry(r->name) && r->reader == node_identity(f->node)
                   ? litryn_semantic_find_element(index, litryn_read_element(r->name))
                   : NULL;
    }
    rd->refused |= !*out;
    return LITRYN_OK;
}

/* Where the walk goes on from the last realization's run `at` in note `identity`, whose body began
 * in that one's chunk `chunk`: *source its byte, past the one before it, which stands, as what is
 * written there now belongs to it. */
static litryn_result goes_on_in_note(resumed *rd, size_t at, litryn_u64 identity, size_t chunk,
                                     size_t *source)
{
    const drive *d = rd->d;
    stretch in = {0};
    bool is = false;
    DRIVE_TRY(chunk < d->count ? note_stretch(d, identity, run_of(d, chunk), &in, &is) : LITRYN_OK);
    rd->refused |= !is;
    *source = is ? litryn_edit_index_place(&d->touched, byte_at(d, &in, at) - 1) + 1 : *source;
    return LITRYN_OK;
}

/* How many children of `body` begin before byte `at`; the last of them, where it is a paragraph, as
 * it can hold rows after that byte, is not counted, but its own children there. */
static litryn_result place_in(const builder *b, litryn_authored_handle body, size_t at,
                              litryn_typography_row_place *out)
{
    const litryn_authored_result *authored = b->type_request.authored;
    TRY(litryn_authored_reuse_own_before(authored, body, at, &out->child));
    if (!out->child)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle last;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_child(authored, body, out->child - 1, &last));
    TRY(litryn_authored_result_node(authored, last, &info));
    if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
    {
        return LITRYN_OK;
    }
    --out->child;
    return litryn_authored_reuse_own_before(authored, last, at, &out->within);
}

/* The level of the text `level` deep, open where a walk goes on at byte `*source` from the last
 * realization's run `at`, `bases` of the text before it now: opened as entering it did. In a note
 * that byte is one of its own. */
static litryn_result reopen(resumed *rd, size_t level, size_t at, const size_t *bases,
                            size_t *source)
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
        f.collected = litryn_authored_core_note(f.core); /* A mark is never open. */
    }
    const open_level *outer = level_here(b);
    if (outer && outer->core != LITRYN_AUTHORED_CORE_NONE &&
        litryn_typography_made(b->typography.result->store, outer->context)->node_read)
    {
        litryn_typography_row_place next = {0};
        WALK_TRY(place_in(b, f.node, *source, &next));
        WALK_TRY(litryn_typography_body_from(
            &b->typography, litryn_content_occurrences_level(&b->occurrences, level - 1)->authored,
            f.node, outer->context, next));
    }
    open_identity above = {.occurrence = f.occurrence, .identity = own_identity(&f)};
    if (f.collected)
    {
        litryn_authored_origin whole;
        size_t chunk;
        (void)open_at(rd->d, at, level, &chunk);
        WALK_TRY(goes_on_in_note(rd, at, above.identity, chunk, source));
        WALK_TRY(litryn_authored_result_whole(b->type_request.authored, f.node, &whole));
        enter_note(b, above.identity, &whole,
                   bases[LITRYN_CONTENT_CHUNK_NOTE_SOURCE] - (*source - whole.start), true);
    }
    WALK_TRY(enter_level(b, &f, &above.identity));
    DRIVE_TRY(litryn_vector_append(&b->above, &above, 1));
    const litryn_assembly_level open = {
        .node = f.node, .occurrence = f.occurrence, .collected = f.collected};
    DRIVE_TRY(litryn_vector_append(&rd->levels, &open, 1));
    /* From the text's start: each has shown what follows it there. */
    WALK_TRY(begin_body(b, &f, owner, (litryn_text_flow_mark){0}));
    const litryn_content_found *found =
        litryn_content_occurrences_found(&b->occurrences, level, &o);
    if (found)
    {
        const litryn_semantic_entry *after;
        DRIVE_TRY(entry_before(rd, at, &f, found, &after));
        WALK_TRY(rd->refused ? LITRYN_OK : open_found(b, &f, owner, found, after));
    }
    return LITRYN_OK;
}

/* The styles and the indentation what is open where a walk goes on from the last realization's run
 * `at` stands in, as that run read them: none of them changed, or the walk would go on from before
 * it was open. */
static litryn_result reopen_styles(resumed *rd, size_t at)
{
    builder *b = &rd->b;
    const litryn_assembly_level *levels = rd->levels.data;
    litryn_driver_chunk first;
    litryn_vector_clear(&b->typography.styles_read);
    litryn_vector_clear(&b->styles.runs);
    litryn_vector_clear(&b->styles.open);
    DRIVE_TRY(litryn_driver_sequence_chunk(rd->d->last->chunks, at, &first));
    for (size_t k = 0; k < first.read_count; ++k)
    {
        litryn_style_read own;
        if (!litryn_style_read_from(&first, k, &own))
        {
            continue;
        }
        if (litryn_read_what(own.name) == LITRYN_READ_TEXT_STYLE)
        {
            DRIVE_TRY(litryn_vector_append(&b->styles.runs, &own, 1));
        }
        else if (own.reader)
        {
            while (own.depth < rd->levels.length &&
                   node_identity(levels[own.depth].node) != own.reader)
            {
                ++own.depth;
            }
            rd->refused |= own.depth++ == rd->levels.length;
            DRIVE_TRY(litryn_vector_append(&b->styles.open, &own, 1));
        }
    }
    size_t begin;
    return litryn_styles_read_run(&b->styles, &begin);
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
    litryn_vector_clear(&b->levels);
    litryn_vector_clear(&rd->levels);
    litryn_vector_clear(&b->shapes);
    b->heading_ended = SIZE_MAX;
    b->contents.next = NULL;
    size_t source = d->text_start + bases[LITRYN_CONTENT_CHUNK_SOURCE];
    b->note = (open_note){.after = bases[LITRYN_CONTENT_CHUNK_NOTE_SOURCE],
                          .place = bases[LITRYN_CONTENT_CHUNK_SOURCE]};
    for (size_t level = 0; level <= s->depth && !rd->refused; ++level)
    {
        DRIVE_TRY(reopen(rd, level, at, bases, &source));
    }
    DRIVE_TRY(rd->refused ? LITRYN_OK : reopen_styles(rd, at));
    const open_level *body = level_here(b);
    const litryn_typography_context *own =
        body ? litryn_typography_made(b->typography.result->store, body->context) : NULL;
    if (rd->refused || !own || body->depth != (size_t)s->depth + 1)
    {
        rd->refused = true;
        return LITRYN_OK;
    }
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
    b->generated_row = SIZE_MAX;
    rd->next.parent = body->occurrence;
    b->typography.note_collected = false;
    b->typography.note_key = 0;
    b->called = b->occurrences.calls.before[LITRYN_TEXT_CALLS];
    b->report.has_occurrence = false;
    b->shown = litryn_text_build_begun(&f->result->chunks);
    b->blank = s->empty;
    b->children = parted_at(s) ? PARTED_AFTER : 0;
    memcpy(b->passed, bases, sizeof(b->passed));
    text_cut here = {.state = *s,
                     .chunk = litryn_text_build_count(&f->result->chunks),
                     .entered = litryn_content_occurrences_count(&b->occurrences),
                     .flags = LITRYN_CONTENT_CHUNK_CUT};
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
                                          .at = source,
                                          .occurrence =
                                              litryn_content_occurrences_count(&b->occurrences)};
    DRIVE_TRY(litryn_content_assembly_create(d->bounded, &walk, &rd->assembly));
    rd->request.assembly = rd->assembly;
    rd->walking = true;
    rd->gradients_from = s->gradients;
    const walk_run run = {
        .from = old_base_of(d, at), .from_chunk = at, .now = new_base(rd), .now_chunk = here.chunk};
    return litryn_vector_append(&rd->runs, &run, 1);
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

/* The same of a walk in a note's body (builder.note), whose event is at what was byte `was`. */
static litryn_result same_noted(const resumed *rd, size_t end, size_t was, size_t *run)
{
    const drive *d = rd->d;
    const litryn_u64 note = rd->b.note.identity;
    const size_t named = litryn_driver_sequence_named(d->last->chunks, note);
    if (named >= d->count)
    {
        return LITRYN_OK;
    }
    const size_t first = run_of(d, named);
    stretch in;
    bool stands = false;
    DRIVE_TRY(note_stretch(d, note, first, &in, &stands));
    const size_t j =
        stands ? litryn_driver_sequence_find(d->last->chunks, in.space, in.from + (was - in.at))
               : d->count;
    if (j < end || j <= first || j >= d->count || byte_at(d, &in, j) != was)
    {
        return LITRYN_OK;
    }
    /* In a run several notes begin in, bytes of it may be another's. */
    size_t chunk;
    const resume_state s = state_at(d, j);
    *run = s.noted && litryn_authored_handle_equal(open_at(d, j, kept_at(d, j) - 1, &chunk),
                                                   noted_node(note))
               ? j
               : SIZE_MAX;
    return LITRYN_OK;
}

/* The last realization's run of those from `end` on that begins where the walk is, cut before event
 * `next`, at the same place, which no byte touched moved; with `noted`, in a note's body. SIZE_MAX
 * for none. */
static litryn_result same_place(resumed *rd, size_t end, bool noted, size_t *run)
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
    if (noted)
    {
        return same_noted(rd, end, last, run);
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
        DRIVE_TRY(entry_by(d, entry_element(rd->b.contents.next),
                           node_identity(rd->b.contents.reader), &j));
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
 * the walk, which is at a cut: what it makes from there on may be one of them
 * (litryn_text_flow_offer). */
static litryn_result offer_last(resumed *rd, size_t from, size_t to)
{
    const drive *d = rd->d;
    DRIVE_TRY(litryn_text_flow_offer(
        &rd->b.flow, d->was->chunks, from,
        litryn_driver_sequence_find_flagged(d->last->chunks, to, LITRYN_CONTENT_CHUNK_CUT)));
    litryn_text_flow_resume(&rd->b.flow);
    return LITRYN_OK;
}

/* Where the walk, cut before event `next`, may stop: before the last realization's run at the same
 * place (same_place), when all a walk goes on from there is as it was, the state handed on
 * (resume_state) and what is open there (litryn_content_occurrences_open_same), and that run stands
 * where the edit left it, as the entries of a \\contents do not where another paragraph begins with
 * its call: the driver would ask for that run too, handed anything else, and the walk goes on into
 * it. SIZE_MAX where it may not. */
static litryn_result stops_before(resumed *rd, size_t end, size_t *run)
{
    const drive *d = rd->d;
    const builder *b = &rd->b;
    const resume_state *here = &((const text_cut *)b->cuts.data)[b->cuts.length - 1].state;
    size_t j;
    *run = SIZE_MAX;
    DRIVE_TRY(same_place(rd, end, here->noted, &j));
    if (j == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const resume_state then = state_at(d, j);
    if (memcmp(&then, here, sizeof(then)) ||
        !litryn_text_sequence_stands(d->was->chunks, j, &d->touched) ||
        !litryn_content_occurrences_open_same(&b->occurrences, d->request->authored, &d->touched,
                                              b->typography.result->store, d->was->chunks,
                                              d->last->store, j, here->depth))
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
    bool cut = true;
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
            cut = cut || stands;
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
        WALK_TRY(realize_event(b, &rd->next, 0, cut));
        cut = false;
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

/* The run of the entry `i` of what the \\contents `reader` listed made again; *named where it had
 * one, a figure of another kind none. */
static litryn_result name_entry(drive *d, litryn_driver_build *build, const litryn_listings *l,
                                size_t i, litryn_u64 reader, size_t to, bool *named)
{
    const litryn_u64 element = litryn_listed_element(l->was, ((const size_t *)l->was_at.data)[i]);
    size_t chunk;
    DRIVE_TRY(entry_by(d, element, reader, &chunk));
    *named |= chunk < d->count;
    return chunk < d->count ? name_run(d, build, to, run_of(d, chunk)) : LITRYN_OK;
}

/* Whether the open contents lists any of what was read now from entry `from` on. */
static bool listed_from(const open_contents *c, const litryn_listings *l, size_t from)
{
    const size_t *starts = l->now_at.data;
    for (size_t j = from; j + 1 < l->now_at.length; ++j)
    {
        const litryn_semantic_entry *e =
            litryn_semantic_find_element(c->index, litryn_listed_element(l->now, starts[j]));
        if (e && contents_lists(c->index, &c->listing, e))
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
    const unsigned char *was = NULL;
    const unsigned char *const listed = (const unsigned char *)rd->b.read_bytes.data + now->value;
    size_t length = 0;
    if (!c->next || now->reader != node_identity(c->reader))
    {
        return LITRYN_OK;
    }
    DRIVE_TRY(read_by(d, now->name, now->reader, &chunk, &was, &length));
    if (chunk == d->count || (length == now->length && (!length || !memcmp(was, listed, length))))
    {
        return LITRYN_OK;
    }
    litryn_listings l;
    litryn_result s = litryn_listings_compare(d->bounded, (unsigned)litryn_read_element(now->name),
                                              was, length, listed, now->length, &l);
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
    litryn_listings_destroy(&l);
    return s;
}

/* The runs of the \\contents a walk to `to` began, its reads those from `first` on, that hold
 * entries not listed there now. */
static litryn_result name_entries(resumed *rd, litryn_driver_build *build, size_t first, size_t to)
{
    for (size_t k = first; k < rd->b.reads.length; ++k)
    {
        const chunk_read *r = (const chunk_read *)rd->b.reads.data + k;
        DRIVE_TRY(litryn_read_what(r->name) == LITRYN_READ_LISTING ? name_listed(rd, build, r, to)
                                                                   : LITRYN_OK);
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

/* The run the body collected `ordinal`th of its kind begins in, and the one that goes on after it,
 * which is another where a long paragraph in it is parted: the last before the next body of either
 * kind that counts bytes of notes. */
static size_t body_run(const drive *d, unsigned kind, size_t ordinal)
{
    return litryn_driver_sequence_find(d->last->chunks, bodies_of(kind), ordinal);
}

static size_t body_end(const drive *d, unsigned kind, size_t ordinal)
{
    const litryn_driver_sequence *s = d->last->chunks;
    const size_t next = litryn_driver_sequence_find_flagged(s, body_run(d, kind, ordinal) + 1,
                                                            LITRYN_CONTENT_CHUNK_CUT);
    size_t other = d->count;
    for (unsigned k = 0; k < NOTE_KINDS; ++k)
    {
        const size_t run = body_run(d, k, counted_before(d, bodies_of(k), next));
        other = run < other ? run : other;
    }
    const size_t bytes = counted_before(d, LITRYN_CONTENT_CHUNK_NOTE_SOURCE, other);
    return litryn_driver_sequence_find(s, LITRYN_CONTENT_CHUNK_NOTE_SOURCE, bytes - 1);
}

/* The run of the body collected `ordinal`th made again; past the last collected with it, the one
 * that goes on after that, or with none what collects them. */
static litryn_result name_body(const drive *d, litryn_driver_build *build, unsigned kind,
                               const note_lists *l, size_t ordinal, size_t to)
{
    return name_run(d, build, to,
                    l->group == l->collected ? l->entry
                    : ordinal < l->group     ? body_run(d, kind, ordinal)
                                             : body_end(d, kind, l->group - 1));
}

/* The runs of the body of note `identity`, collected `ordinal`th of its kind, that bytes touched
 * in it make again (run_touched). */
static litryn_result name_touched(resumed *rd, litryn_driver_build *build, litryn_u64 identity,
                                  unsigned kind, size_t ordinal, size_t to)
{
    const drive *d = rd->d;
    const litryn_edit_index *touched = &d->touched;
    litryn_authored_origin whole;
    DRIVE_TRY(litryn_authored_result_whole(d->request->authored, noted_node(identity), &whole));
    const size_t end = whole.start + whole.length;
    if (whole.source_entry || !litryn_edit_index_meets(touched, whole.start, end))
    {
        return LITRYN_OK;
    }
    const size_t first = body_run(d, kind, ordinal);
    stretch in;
    bool stands = false;
    DRIVE_TRY(note_stretch(d, identity, first, &in, &stands));
    litryn_vector_clear(&rd->named);
    for (size_t k = litryn_edit_index_standing(touched, end - 1); stands && k-- > d->own;)
    {
        const size_t start = touched->range[k].start + touched->moved[k];
        if (start <= whole.start && start + touched->range[k].length <= whole.start)
        {
            break;
        }
        DRIVE_TRY(run_touched(d, &in, first, k, &rd->named));
    }
    DRIVE_TRY(stands ? LITRYN_OK : litryn_vector_append(&rd->named, &first, 1));
    for (size_t k = 0; k < rd->named.length; ++k)
    {
        DRIVE_TRY(name_run(d, build, to, ((const size_t *)rd->named.data)[k]));
    }
    return LITRYN_OK;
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
        DRIVE_TRY(name_touched(rd, build, note, kind, was, to));
        next = was + 1;
    }
    /* Where the last of them went, the one before goes on after them now. */
    if (next < l->was_end && l->was_end == l->group && next > l->collected)
    {
        DRIVE_TRY(name_run(d, build, to, body_end(d, kind, next - 1)));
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
    if (kind >= NOTE_KINDS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
    /* Among the bodies of this kind, or in one, or before the place that collects them. */
    const bool among = rd->next.kind == LITRYN_ASSEMBLY_NOTES
                           ? rd->next.endnotes == (kind == 1)
                           : ((const text_cut *)b->cuts.data)[b->cuts.length - 1].state.noted &&
                                 notes_kind(b->note.identity, kind);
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
    DRIVE_TRY(settle_reads(b, rd->declared.read));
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

static litryn_result walk_stands(void *user, litryn_u64 name, const unsigned char *held,
                                 size_t length, bool *stands)
{
    return label_stands(((resumed *)user)->d, name, held, length, stands);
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
    DRIVE_TRY(litryn_vector_init(&rd->named, bounded, sizeof(size_t), _Alignof(size_t)));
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
    litryn_vector_destroy(&rd->named);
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

/* Whether event `e` stands in a note's body, where that is collected. */
static bool look_noted(const builder *b, const litryn_assembly_event *e)
{
    const look *k = &b->look;
    const size_t in = e->kind == LITRYN_ASSEMBLY_ENTER ? e->depth - 1 : e->depth;
    bool noted = false;
    for (size_t i = 0; !noted && i < in && i < k->levels.length; ++i)
    {
        noted = look_at(b, i)->entered.collected;
    }
    return noted;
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
        e->kind != LITRYN_ASSEMBLY_ENTRIES && !look_noted(&rd->b, e))
    {
        DRIVE_TRY(same_place(rd, rd->end, false, &run));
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
    const litryn_driver_stage stage = {
        .user = &rd,
        .read = walk_read,
        .first = walk_first,
        .make = walk_chunks,
        .changed = stated_ranges(d),
        .changed_count = d->changed.length / 2,
        .apart = {litryn_read_name(0, LITRYN_READ_LABEL), LITRYN_SEMANTIC_ID_KEYS},
        .stands = walk_stands};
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
    const litryn_text_itemization *r = rd.started ? b->flow.result : NULL;
    taken = taken && !rd.refused && r && status == LITRYN_OK && !walk_refused(b) &&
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
    *inside =
        was + grown == body.length && (!count || (!body.source_entry && touched[0].start >= from &&
                                                  touched[count - 1].end <= from + was));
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
        litryn_text_sequence_begun(v->chunks) != v->paragraph_count + 1 || !q->document ||
        !q->document->publishing ||
        litryn_driver_sequence_count(d->last->chunks) != v->chunk_count ||
        litryn_driver_sequence_find_flagged(d->last->chunks, 0, LITRYN_CONTENT_CHUNK_CUT))
    {
        return refuse_drive(d, LITRYN_CONTENT_DRIVE_STORY);
    }
    for (size_t k = 0; k < q->renewed_count && litryn_read_what(q->renewed[k]) == LITRYN_READ_STYLE;
         ++k)
    {
        const size_t style = (size_t)litryn_read_element(q->renewed[k]) - 1;
        if (litryn_read_style_from(d->last->chunks, style, LITRYN_READ_TEXT_STYLE) == style)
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

litryn_result litryn_content_realize_driven(litryn_allocator allocator,
                                            const litryn_content_drive_request *request,
                                            litryn_content_drive_outcome *outcome,
                                            litryn_content_realization **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->last || !request->source ||
        !request->authored || !outcome || !out || (request->touched_count && !request->touched) ||
        (request->renewed_count && !request->renewed) ||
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
    INIT(d.round, litryn_authored_body);
    INIT(d.read, unsigned char);
    INIT(d.readers, size_t);
    INIT(d.changed, litryn_u64);
#undef INIT
    status = status == LITRYN_OK
                 ? litryn_reads_changed(request->changes, request->last->chunks, request->renewed,
                                        request->renewed_count, &d.changed)
                 : status;
    status = status == LITRYN_OK ? drive_build(&d, result) : status;
    litryn_vector_destroy(&d.positions);
    litryn_vector_destroy(&d.round);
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
    const litryn_readings from = readings_now(&d);
    status = litryn_content_page_reads_record(&from, result->chunks, bounded);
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
