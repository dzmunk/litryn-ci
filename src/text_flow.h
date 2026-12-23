#ifndef LITRYN_TEXT_FLOW_H
#define LITRYN_TEXT_FLOW_H
#include "held_text.h"
#include "litryn/vector.h"
#include "text_itemize.h"

/* Operation-local event reducer shared by authored and native adapters. */
struct litryn_text_itemization
{
    litryn_allocator allocator;
    const litryn_typography_result *typography;
    bool has_source;
    litryn_authored_source_entry source;
    /* While building only: the open chunk's bytes, and the paragraph begun and not ended (record
     * NULL: none), its numbers the text's and its block held, and the records as they are made,
     * absolute, emptied into the chunks. */
    litryn_vector bytes;
    litryn_text_paragraph open;
    litryn_text_paragraph_record open_record;
    litryn_vector items, mappings;
    /* The records and bytes already in chunks (all of them once finished): where the open chunk's
     * start. */
    size_t item_count, mapping_count, chunk_logical;
    /* The chunks', which a later itemization or a view may hold: never an allocator whose state
     * ends with this itemization's owner. */
    litryn_allocator chunk_allocator;
    /* Its chunks, paragraph count + 1 once the last, which ends none, is among them, and whether
     * they are finished. */
    litryn_text_build chunks;
    bool ended, sealed;
    /* While building only, the open chunk's: its litryn_text_supplier records, and its inline
     * objects (litryn_text_object, never of a kept paragraph) with the names and notations they
     * hold. */
    litryn_vector suppliers, objects;
    litryn_held_text names;
};

/* How many bytes its text has: its chunks' and the open one's. */
static inline size_t litryn_text_itemization_length(const litryn_text_itemization *r)
{
    return r->chunk_logical + r->bytes.length;
}

typedef struct litryn_text_flow_builder
{
    const litryn_source *source;
    litryn_text_itemization *result;
    litryn_text_itemize_report report;
    size_t paragraph, pending, group;
    litryn_authored_handle flow_owner;
    size_t flow_context, paragraph_scope;
    /* The current scope's paragraph block, held (litryn_text_paragraph.paragraph_defaults). */
    const litryn_publishing_paragraph *paragraph_defaults;
    litryn_composition_spec paragraph_composition;
    unsigned char lone_placement; /* The current scope's (litryn_text_paragraph). */
    bool leading, after_break, after_tab, after_fixed;
    bool fixed_space; /* The next contribution is a `\\space(kind)`. */
    bool inline_only;
    unsigned generated_lines;
    unsigned heading_level;
    size_t heading_first;
    bool list_marker;
    bool generated_cr;
    /* A boundary other than a scope change came since the last paragraph began: a blank line, a
     * paragraph separator or a heading. Text after a block with none between continues the
     * paragraph the block stands in (LANGUAGE §12). */
    bool separated;
    /* A `\\break`'s transition for the next paragraph of the text (litryn_text_flow_break), zero
     * for none. */
    unsigned char pending_break;
    unsigned char taken_break; /* The open paragraph's, taken from pending_break; zero for none. */
    litryn_flow_owner identity;
    litryn_flow_budget *budget;
    /* The open paragraph's fragments as they came, what was charged before it began, and whether
     * its chunk can be kept (litryn_text_chunk.keepable). Before them, while `lead`, the fragments
     * of the empty paragraphs since the last chunk, whose records the chunk holds: `ends` the log's
     * length where each ended (litryn_text_fragment_record.ends), `lead_items` and `lead_mappings`
     * the records they left. */
    litryn_vector log;
    litryn_vector ends;
    bool lead;
    size_t lead_items, lead_mappings;
    litryn_text_locate_fn locate; /* NULL: no chunk is keepable. */
    void *locate_user;
    /* Optional: the previous itemization's chunks of the same lineage. While `deferring`, the open
     * paragraph's fragments are logged, not built: at its end it takes the chunk they match, or
     * they are built in order. */
    const litryn_text_chunk_set *previous;
    bool deferring;
    litryn_flow_budget charged;
    litryn_text_itemize_work worked;
    bool keepable;
    /* The open paragraph's chunk can be made again from the log alone (litryn_text_chunk
     * .replayable): its generated texts are logged too, their bytes in `generated`. */
    bool replayable;
    litryn_vector generated;
} litryn_text_flow_builder;

litryn_result litryn_text_flow_init(litryn_text_flow_builder *b, litryn_allocator allocator,
                                    const litryn_typography_result *typography);
litryn_result litryn_text_flow_fragment(litryn_text_flow_builder *b,
                                        const litryn_typography_fragment *fragment);
litryn_result litryn_text_flow_generated(litryn_text_flow_builder *b,
                                         const litryn_typography_fragment *fragment,
                                         const unsigned char *bytes, size_t length);
/* doc.space, doc.tab and doc.newline: the explicit space of the `\\space(kind)` named by `kind`,
 * else `scalar`: a forced break (U+000A), a tab (U+0009) or `\\space` alone (U+0020), contributed
 * as the source atom is. */
litryn_result litryn_text_flow_generated_space(litryn_text_flow_builder *b,
                                               const litryn_typography_fragment *fragment,
                                               litryn_u32 scalar, const unsigned char *kind,
                                               size_t kind_length);
/* Generated text whose bytes from `title` on are a title (length or more: none), whose maths is
 * marked (LITRYN_SEMANTIC_MATH_OPEN ... CLOSE, semantic_flow.h): each notation one maths object,
 * as the heading or caption it is read from sets it. */
litryn_result litryn_text_flow_generated_title(litryn_text_flow_builder *b,
                                               const litryn_typography_fragment *fragment,
                                               const unsigned char *bytes, size_t length,
                                               size_t title);
litryn_result litryn_text_flow_boundary(litryn_text_flow_builder *b);
/* `\\break(kind)` (LANGUAGE "\\break"): the paragraph before it ends, and the next one of the
 * text takes `transition` (litryn_publishing_paragraph.break_before: 1 column, 2 frame, 3 page,
 * 4 left, 5 right) as its own `break-before`, whatever its style says. */
litryn_result litryn_text_flow_break(litryn_text_flow_builder *b, unsigned char transition);

/* Where a body begins in the flow: its first paragraph, and the text before it in an open one (its
 * number or label). */
typedef struct litryn_text_flow_mark
{
    size_t paragraphs, bytes;
    bool open;
} litryn_text_flow_mark;

litryn_text_flow_mark litryn_text_flow_mark_body(const litryn_text_flow_builder *);
/* Whether nothing of a body shows, in the flow from `mark` to here: no text, object or line, its
 * collapsed spaces aside. */
bool litryn_text_flow_body_empty(const litryn_text_flow_builder *, litryn_text_flow_mark mark);
/* The place of the first letter typed in a body that shows nothing (LANGUAGE "Empty blocks"):
 * after its number or label where one stands open, on that line, else on one empty line of the
 * body's own. `origin` is the zero-length interior of `body`; or `body` is the `\\blankline` a
 * label stands open before, with nothing else of the body shown, and `origin` is all of it: the
 * empty paragraph is that label's line. */
litryn_result litryn_text_flow_empty_body(litryn_text_flow_builder *, litryn_text_flow_mark mark,
                                          litryn_flow_owner, litryn_authored_handle body,
                                          size_t context, litryn_authored_origin origin);
litryn_result litryn_text_flow_persistent_empty(litryn_text_flow_builder *, litryn_flow_owner,
                                                litryn_authored_handle, size_t context,
                                                litryn_authored_origin);
/* Select the actual typography scope; a changed explicit block scope completes
 * the preceding paragraph. It does not derive boundaries from glyphs or offsets. */
litryn_result litryn_text_flow_context(litryn_text_flow_builder *, size_t index);
/* Before an item that opens a block scope of its own: the paragraph open completed, and context
 * `index`'s scope taken with no boundary, which the item's own scope then gives as it would from
 * any other. */
litryn_result litryn_text_flow_rescope(litryn_text_flow_builder *, size_t index);
litryn_result litryn_text_flow_heading(litryn_text_flow_builder *, unsigned level);
/* One generated marker paragraph of no extent; composition hangs it in the indent
 * of the paragraph that follows. Never an editing target. */
litryn_result litryn_text_flow_marker(litryn_text_flow_builder *,
                                      const litryn_typography_fragment *,
                                      const unsigned char *bytes, size_t length);
/* A block object: one placed line of the object's height, with no text or caret. An image
 * picture's group fit, content-align and clip go with it to paint; `sized` when its own options
 * size it (litryn_text_paragraph.object_sized); `place` is its `align` in its column (0
 * start, 1 center, 2 end); `wrap` its text wrap, NULL for none. */
litryn_result litryn_text_flow_object(litryn_text_flow_builder *, litryn_flow_owner,
                                      litryn_authored_handle, size_t context,
                                      litryn_authored_origin, litryn_quantity_length width,
                                      litryn_quantity_length height, const char *resource,
                                      const unsigned char *digest, bool artwork, bool sized,
                                      unsigned fit, unsigned align, bool clip, unsigned place,
                                      const litryn_quantity_length *nudge,
                                      const litryn_publishing_wrap *wrap);
/* Whether a paragraph is open and holds text: an object written after it stands in its line.
 * Builds what the open paragraph deferred, as an inline object does next. */
litryn_result litryn_text_flow_holds_text(litryn_text_flow_builder *, bool *out);
/* An inline object (LANGUAGE §5) in the open paragraph's text: one OBJECT item mapped to the
 * construct's whole origin, of the object's size and picture (litryn_text_object). */
litryn_result litryn_text_flow_inline_object(litryn_text_flow_builder *,
                                             const litryn_typography_fragment *,
                                             litryn_authored_origin, const litryn_text_object *,
                                             const unsigned char *math, size_t math_length);
/* An \\equation's one paragraph (LANGUAGE §12): a generated tab to the stop its maths stands at
 * (none for one at the start), its maths as one display-style object mapped to the construct's
 * whole origin, and, numbered, a generated tab to the end stop and its number. */
litryn_result litryn_text_flow_equation(litryn_text_flow_builder *,
                                        const litryn_typography_fragment *generated,
                                        const litryn_typography_fragment *maths,
                                        litryn_authored_origin, const unsigned char *notation,
                                        size_t length, const unsigned char *number,
                                        size_t number_length, bool at_start);
/* One whole generated paragraph, a title from `title` on (litryn_text_flow_generated_title);
 * never an editing target. */
litryn_result litryn_text_flow_generated_paragraph(litryn_text_flow_builder *,
                                                   const litryn_typography_fragment *,
                                                   const unsigned char *bytes, size_t length,
                                                   size_t title);
/* One whole generated paragraph of two texts with a tab between them (a contents entry and its
 * page): the tab is a real tab, as `\\tab` is, where generated text's own tabs are spaces. The
 * first text is a title from `title` on. */
litryn_result litryn_text_flow_generated_tabbed(litryn_text_flow_builder *,
                                                const litryn_typography_fragment *,
                                                const unsigned char *before, size_t n, size_t title,
                                                const unsigned char *after, size_t m);
litryn_result litryn_text_flow_finish(litryn_text_flow_builder *b);
/* The allocator the chunks are made with, set while none is made: never one whose state ends with
 * the itemization's owner. */
litryn_result litryn_text_itemization_lasting(litryn_text_itemization *r, litryn_allocator chunks);
/* How many paragraphs it holds so far, the one begun among them. */
size_t litryn_text_itemization_paragraphs(const litryn_text_itemization *);

/* Back over those paragraphs, from the last: zero before the first step, false past the first
 * paragraph. *out has every number the text's; its record may be written through `record` where
 * this itemization made it (NULL where it took it). Nothing may be added between two steps. */
typedef struct litryn_text_flow_back
{
    litryn_text_back chunk;
    litryn_text_paragraph at;
    litryn_text_paragraph_record *record;
    size_t index;
    bool begun;
} litryn_text_flow_back;

bool litryn_text_flow_step_back(const litryn_text_itemization *, litryn_text_flow_back *);
/* Paragraph `i` of those ended, the same way: *record (optional) as a step
 * back's. The cursor is over this itemization alone. */
litryn_result litryn_text_itemization_paragraph(litryn_text_itemization *, litryn_text_cursor *,
                                                size_t i, litryn_text_paragraph *out,
                                                litryn_text_paragraph_record **record);
/* Finishes an itemization holding all its chunks (litryn_text_itemization_chunks). */
litryn_result litryn_text_itemization_seal(litryn_text_itemization *r);
/* What the itemization's chunks take, made with its chunk allocator: what its maker charges to its
 * own storage. */
size_t litryn_text_itemization_lasting_bytes(const litryn_text_itemization *r);
/* Whether the paragraphs so far leave a paragraph beginning next in `context`, whose own first
 * indent its scope does not set, unindented (litryn_text_paragraph.unindented): the walk back over
 * them that decides it, which for a paragraph in a later item of the text whose context holds no
 * note is what they hand on to it. */
bool litryn_text_flow_unindents(const litryn_text_flow_builder *b, size_t context);
/* One paragraph made from its fragments alone, as a flow makes a paragraph that begins with them
 * after a boundary and holds them alone (litryn_text_chunk.replayable): an itemization of that one
 * paragraph and its chunk, made with `chunks`, its records relative to the chunk as every chunk's
 * are, for a caller to take into another itemization. A fragment of domain LITRYN_FLOW_GENERATED
 * is a generated text without title, its bytes [authored.origin.start, + authored.origin.length)
 * of `generated`. Where `ends` (NULL: nowhere) holds true for a fragment, the paragraph it stands
 * in ends after it and must hold nothing: an empty paragraph before the one made, its records in
 * the chunk (litryn_text_fragment_record.ends). NULL when they make no paragraph of their own or
 * are refused. The fragments' contexts are the typography's; `source` is the document's. */
litryn_result
litryn_text_flow_paragraph(litryn_allocator allocator, const litryn_typography_result *typography,
                           const litryn_source *source, const litryn_typography_fragment *fragments,
                           const bool *ends, size_t count, const unsigned char *generated,
                           litryn_text_locate_fn locate, void *locate_user, litryn_allocator chunks,
                           litryn_flow_budget *budget, litryn_text_itemization **out);
/* A generated paragraph made alone, as a flow in context `context` makes it after another
 * paragraph in the paragraph scope of `fragment`'s context (litryn_text_flow_generated_paragraph,
 * or with `after` litryn_text_flow_generated_tabbed): an itemization of that one paragraph and its
 * chunk, as litryn_text_flow_paragraph gives one. NULL when refused. */
litryn_result litryn_text_flow_generated_alone(
    litryn_allocator allocator, const litryn_typography_result *typography,
    const litryn_source *source, size_t context, const litryn_typography_fragment *fragment,
    const unsigned char *line, size_t length, size_t title, const unsigned char *after,
    size_t after_length, litryn_allocator chunks, litryn_flow_budget *budget,
    litryn_text_itemization **out);
#endif
