#ifndef LITRYN_TEXT_FLOW_H
#define LITRYN_TEXT_FLOW_H
#include "held_text.h"
#include "label_digits.h"
#include "litryn/vector.h"
#include "text_itemize.h"

/* Operation-local event reducer shared by authored and native adapters. */
struct litryn_text_itemization
{
    litryn_allocator allocator;
    const litryn_typography_result *typography;
    bool has_source;
    litryn_authored_source_entry source;
    /* While building only: the open chunk's bytes, and the paragraph that begins in it (record
     * NULL: none), its numbers the text's and its block held, and the records as they are made,
     * absolute, emptied into the chunks. */
    litryn_vector bytes;
    litryn_text_paragraph open;
    litryn_text_paragraph_record open_record;
    litryn_vector items, mappings;
    litryn_vector digits; /* litryn_text_digits, their starts the text's. */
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
    /* While building only, the open chunk's: its litryn_text_supplier records, the table that
     * finds one (supplier_place), the one found last, which the next mapping mostly has too, and
     * how many were read to find them; and its inline objects (litryn_text_object, never of a
     * kept paragraph) with the names and notations they hold. */
    litryn_vector suppliers, supplier_places, objects;
    size_t supplier_last, suppliers_compared;
    litryn_held_text names;
    size_t mark; /* While building only: past the context of the last footnote's mark made. */
    /* Where its views' reads last stood: what they read does not depend on it. */
    litryn_text_near near;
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
    /* The open paragraph's: whether nothing but ordinary space stands at its start or after a
     * break, a tab or a `\\space(kind)`, and which; and whether the next contribution is one. */
    bool leading, after_break, after_tab, after_fixed, fixed_space;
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
    litryn_flow_owner identity;
    litryn_flow_budget *budget;
    /* The open chunk's fragments as they came, what was charged before it began, and whether it
     * can be kept (litryn_text_chunk.keepable). */
    litryn_vector log;
    litryn_text_locate_fn locate; /* NULL: no chunk is keepable. */
    void *locate_user;
    /* The chunks the open one may be (litryn_text_flow_offer), in a table by their first Text's
     * locator. While `deferring`, its fragments are logged, not built: at its end it is the chunk
     * they match, or they are built in order. */
    litryn_vector offered;
    size_t offered_count;
    bool deferring;
    litryn_flow_budget charged;
    litryn_text_itemize_work worked;
    bool keepable;
    /* The digits of the labels in the open chunk (litryn_label_run), and who says at its end, when
     * all of it that stands beside them is known, which of them its text holds itself: all of them
     * where there is none. */
    litryn_vector labels;
    litryn_label_digits_fn digits;
    void *digits_user;
} litryn_text_flow_builder;

litryn_result litryn_text_flow_init(litryn_text_flow_builder *b, litryn_allocator allocator,
                                    const litryn_typography_result *typography);
/* Chunks [from, to) of an itemization of the same authored lineage, which outlives the builder: a
 * chunk begun later whose fragments match a keepable one is that one. Those offered before stay;
 * two that share their first Text's locator are found by none. */
litryn_result litryn_text_flow_offer(litryn_text_flow_builder *b,
                                     const litryn_text_sequence *previous, size_t from, size_t to);
/* What the builder itself holds, given up; its result stays. */
void litryn_text_flow_release(litryn_text_flow_builder *b);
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

/* The label a generated text begins with: its first `length` bytes are those from `from` on of the
 * label of `element`, of whose digits those that may be are read where the text is shown
 * (litryn_text_digits); `number` tells it from the others of the text (litryn_label_run.label).
 * Without an element they are text like any other. */
typedef struct litryn_text_label
{
    litryn_u64 element;
    size_t from, length, number;
} litryn_text_label;

/* Generated text whose bytes from `title` on are a title (length or more: none), whose maths is
 * marked (LITRYN_SEMANTIC_MATH_OPEN ... CLOSE, semantic_flow.h): each notation one maths object,
 * as the heading or caption it is read from sets it. */
litryn_result litryn_text_flow_generated_title(litryn_text_flow_builder *b,
                                               const litryn_typography_fragment *fragment,
                                               const unsigned char *bytes, size_t length,
                                               litryn_text_label label, size_t title);
litryn_result litryn_text_flow_boundary(litryn_text_flow_builder *b);
/* `\\break(kind)` (LANGUAGE "\\break"): the paragraph before it ends, and the next one of the
 * text takes `transition` (litryn_publishing_paragraph.break_before: 1 column, 2 frame, 3 page,
 * 4 left, 5 right) as its own `break-before`, whatever its style says. */
litryn_result litryn_text_flow_break(litryn_text_flow_builder *b, unsigned char transition);

/* What something written in a paragraph begins with, where the paragraph may be parted before it:
 * a character of a word, or an object standing as one; a space with such a character after it; a
 * line of a literal, whatever is on it; or anything else. */
typedef enum litryn_text_flow_next
{
    LITRYN_TEXT_FLOW_OTHER = 0,
    LITRYN_TEXT_FLOW_WORD,
    LITRYN_TEXT_FLOW_SPACE,
    LITRYN_TEXT_FLOW_LINE
} litryn_text_flow_next;

/* The same of the Text `text`, whose own file `source` is, named `id`, unless another holds it
 * (litryn_authored_result_origin_source). */
litryn_result litryn_text_flow_begins(const litryn_authored_result *authored, litryn_source_id id,
                                      const litryn_source *source, litryn_authored_handle text,
                                      litryn_text_flow_next *out);
/* The open paragraph parted before what comes next, which begins with `next`: the open chunk ends
 * here, and the next one goes on with it. *parted false, and nothing done, unless a forced line end
 * stands before it or a space that shows on one side, before a literal's line only the first, and
 * that is one of the text of the paragraph or of what sets it otherwise there, whose context
 * `context` is: then no word, no grapheme and no link lies in two chunks or goes on from one into
 * the next, and every record is as it would be in one. What sets the text otherwise there, another
 * language or a line under it, goes on in the next. A marker, a header's or footer's line and what
 * a refused heading has past its one paragraph are never parted. */
litryn_result litryn_text_flow_part(litryn_text_flow_builder *b, litryn_text_flow_next next,
                                    size_t context, bool *parted);
/* The builder where the last chunk ends, as making it left it: with a paragraph open where that one
 * is parted. What its scope is, and what a boundary before it left, is the caller's. */
void litryn_text_flow_resume(litryn_text_flow_builder *b);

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
/* Before an item that opens a block scope of its own: the paragraph open completed, blank text
 * after it left out, and context `index`'s scope taken with no boundary, which the item's own scope
 * then gives as it would from any other. */
litryn_result litryn_text_flow_rescope(litryn_text_flow_builder *, size_t index);
/* A heading of `level` begins, or, for zero, the one open ends: refused where it is not one
 * paragraph of text, the flow then as after any heading. */
litryn_result litryn_text_flow_heading(litryn_text_flow_builder *, unsigned level);
/* One generated marker paragraph of no extent; composition hangs it in the indent
 * of the paragraph that follows. Never an editing target. */
litryn_result litryn_text_flow_marker(litryn_text_flow_builder *,
                                      const litryn_typography_fragment *,
                                      const unsigned char *bytes, size_t length,
                                      litryn_text_label label);
/* A block object: one placed line of the object's height, with no text or caret. An image
 * picture's group fit, content-align and clip go with it to paint; `sized` when its own options
 * size it (litryn_text_paragraph.object_sized); `share` its width as a share of
 * its text's measure, or none (litryn_text_paragraph.object_share); `place` is its `align` in its
 * column (0 start, 1 center, 2 end); `wrap` its text wrap, NULL for none. */
litryn_result
litryn_text_flow_object(litryn_text_flow_builder *, litryn_flow_owner, litryn_authored_handle,
                        size_t context, litryn_authored_origin, litryn_quantity_length width,
                        litryn_quantity_length height, litryn_quantity_rational share,
                        const char *resource, const unsigned char *digest, bool artwork, bool sized,
                        unsigned fit, unsigned align, bool clip, unsigned place,
                        const litryn_quantity_length *nudge, const litryn_publishing_wrap *wrap);
/* Whether a paragraph is open and holds text: an object written after it stands in its line.
 * Builds what the open chunk deferred, as an inline object does next. */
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
litryn_result
litryn_text_flow_equation(litryn_text_flow_builder *, const litryn_typography_fragment *generated,
                          const litryn_typography_fragment *maths, litryn_authored_origin,
                          const unsigned char *notation, size_t length, const unsigned char *number,
                          size_t number_length, litryn_text_label label, bool at_start);
/* One whole generated paragraph, a title from `title` on (litryn_text_flow_generated_title);
 * never an editing target. */
litryn_result litryn_text_flow_generated_paragraph(litryn_text_flow_builder *,
                                                   const litryn_typography_fragment *,
                                                   const unsigned char *bytes, size_t length,
                                                   litryn_text_label label, size_t title);
/* One whole generated paragraph of two texts with a tab between them (a contents entry and its
 * page): the tab is a real tab, as `\\tab` is, where generated text's own tabs are spaces. The
 * first text is a title from `title` on. */
litryn_result litryn_text_flow_generated_tabbed(litryn_text_flow_builder *,
                                                const litryn_typography_fragment *,
                                                const unsigned char *before, size_t n,
                                                litryn_text_label label, size_t title,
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
/* Whether a paragraph beginning next in the flow's context, a part of `scope`, goes on from the one
 * before it (LANGUAGE §12): no blank line, separator or heading came between, and the paragraph
 * before ends a block that may stand inside a paragraph, the outermost one round it that is not
 * round the next. */
bool litryn_text_flow_continues(const litryn_text_flow_builder *b, size_t scope);
/* Whether the paragraphs so far leave a paragraph beginning next in `context`, whose own first
 * indent its scope does not set, unindented (litryn_text_paragraph.unindented): the walk back over
 * them that decides it, which for a paragraph in a later item of the text whose context holds no
 * note is what they hand on to it. */
bool litryn_text_flow_unindents(const litryn_text_flow_builder *b, size_t context);
#endif
