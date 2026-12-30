#ifndef LITRYN_TEXT_PARAGRAPH_H
#define LITRYN_TEXT_PARAGRAPH_H

#include "text_chunk.h"
#include "typography.h"

typedef enum litryn_text_paragraph_kind
{
    LITRYN_TEXT_PARAGRAPH_TEXT,
    LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY
} litryn_text_paragraph_kind;

/* Where a paragraph of an object at its column's top or bottom stands (litryn_text_paragraph
 * .edge): its object's and its caption's paragraphs move there together. */
enum
{
    LITRYN_TEXT_EDGE_NONE = 0,
    LITRYN_TEXT_EDGE_TOP = 1,
    LITRYN_TEXT_EDGE_BOTTOM = 2,
    /* A margin note: its paragraph takes no extent in its column, its object stands in a margin. */
    LITRYN_TEXT_EDGE_OUTSIDE = 3,
    LITRYN_TEXT_EDGE_INSIDE = 4,
    /* A free object: its paragraph takes no extent, as a margin note's, its object stands at its
     * anchor line's column's left edge and top. */
    LITRYN_TEXT_EDGE_FREE = 5
};

/* Whether a paragraph's or an in-line object's edge stands its object beside its anchor line,
 * taking no room there: a margin note or a free object. */
static inline bool litryn_text_edge_beside(unsigned char edge)
{
    return edge == LITRYN_TEXT_EDGE_OUTSIDE || edge == LITRYN_TEXT_EDGE_INSIDE ||
           edge == LITRYN_TEXT_EDGE_FREE;
}

/* By how many bytes a text moved in the file it is written in (litryn_authored_origin.source_entry)
 * since something was read of it. What it holds of another file has not moved with it. */
typedef struct litryn_text_moved
{
    litryn_u32 entry;
    litryn_i64 by;
} litryn_text_moved;

static inline litryn_authored_origin litryn_text_origin_moved(litryn_authored_origin o,
                                                              litryn_text_moved text)
{
    o.start += o.source_entry == text.entry ? (size_t)text.by : 0; /* Modular: exact either way. */
    return o;
}

/* An object's text wrap, the places it names moved with its text. A record names no position: there
 * they count from the object's own, whose text they lie in. */
static inline litryn_publishing_wrap litryn_text_wrap_moved(litryn_publishing_wrap w,
                                                            litryn_text_moved text)
{
    litryn_authored_origin *const at[] = {&w.value,       &w.binding,    &w.gap_value,
                                          &w.gap_binding, &w.side_value, &w.side_binding};
    for (size_t k = 0; k < sizeof(at) / sizeof(*at); ++k)
    {
        *at[k] = at[k]->length ? litryn_text_origin_moved(*at[k], text) : *at[k];
    }
    return w;
}

/* What a paragraph is, whatever stands before it: no number of its text's, nor a position of the
 * document. */
typedef struct litryn_text_paragraph_record
{
    litryn_text_paragraph_kind kind;
    /* Its block's paragraph properties: a record of its typography's store, shared and held
     * (litryn_typography_paragraph_intern), or litryn_typography_no_paragraph; never NULL. A
     * writer interns a changed copy and releases the record it had. */
    const litryn_publishing_paragraph *paragraph_defaults;
    /* Its break before is a `\\break`'s (litryn_text_flow_break) where its own `break-before:`
     * starts no page: a page it opens takes no `first:` decorations (LANGUAGE §7). */
    bool written_break;
    litryn_composition_spec paragraph_composition; /* Explicit block-style contribution. */
    /* An object's and a caption's (LANGUAGE §8): 1 + where its one line sits when it has one line
     * (LITRYN_TYPOGRAPHY_ALIGN_*), the object's own `align`, or that of the caption's figure or
     * table; zero for none. */
    unsigned char lone_placement;
    unsigned heading_level; /* Zero for prose; native semantic block levels 1–6. */
    bool list_marker; /* Generated marker hanging in the next paragraph's indent; no extent. */
    bool object;      /* Block object: a PERSISTENT_EMPTY record with no caret or text. */
    /* Its text holds a run that is no text (a mapping of role LITRYN_TEXT_ITEM_MALFORMED), which
     * the page lists as a problem. */
    bool malformed;
    /* The text after a block written inside its paragraph (LANGUAGE §12): the paragraph goes
     * on, so this part takes no first indent and no space before. */
    bool continues;
    /* With `continues`: text of the same paragraph stands before the block, which this part
     * continues (for tags, LANGUAGE §12); without it the block began the paragraph. */
    bool continues_lead;
    /* A blank line, separator or heading came between this paragraph and the one before. */
    bool separated_before;
    /* It takes no first indent its scope inherits (LANGUAGE §4): the first paragraph of its text,
     * or the one directly after an element whose `indent-after` is false, figures, notes and
     * anchored objects passed over. */
    bool unindented;
    /* The caret's place in a body that shows nothing (LANGUAGE "Empty blocks"), with a
     * zero-length marker at the body's interior: a PERSISTENT_EMPTY record of one line, or the
     * generated number or label the caret stands after, at its text's end (whose marker is the
     * `\\blankline` standing first in the body, when one does). It paints nothing. */
    bool transient;
    litryn_quantity_length object_width, object_height;
    /* With object_artwork an artwork's name (or a drawn picture's key), held in its
     * itemization's names; else the SHA-256 of an image's file path in object_digest, as exact as
     * the path. */
    const char *object_resource;
    unsigned char object_digest[32];
    bool object_artwork; /* object_resource names an \\artwork. */
    /* Its own options size it (LANGUAGE §5): a rectangle, ellipse or line, a bare image, an
     * artwork's use or a group; not a path, whose points do, or a call, which takes none. */
    bool object_sized;
    unsigned char object_fit, object_align; /* An image picture's group fit and content-align. */
    bool object_clip;                       /* Its `clip: bounds`. */
    /* Its `align` in its column (0 start, 1 center, 2 end, 3 outside, 4 inside), with
     * LITRYN_TYPOGRAPHY_OBJECT_ANCHORED when it is an anchored visual, no \figure (no figure
     * number, tag or editor figure), and LITRYN_TYPOGRAPHY_OBJECT_TOP or _BOTTOM at its column's
     * top or bottom, LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE or _INSIDE in a margin,
     * LITRYN_TYPOGRAPHY_OBJECT_FREE beside its anchor line. */
    unsigned short object_place;
    /* A LITRYN_TEXT_EDGE_*: the paragraph is an object's at its column's top or bottom, in a
     * margin or free, or its caption's; zero for every other paragraph. */
    unsigned char edge;
    /* An object's `span` (LANGUAGE §5): 0 none, 2 or more columns, or
     * LITRYN_PUBLISHING_SPAN_ALL. Its paragraph and its caption's take it as their paragraph
     * `span`. */
    unsigned object_span;
    /* An anchored object's `x` and `y` nudge (LANGUAGE §5), with object_nudged: its paint moves
     * by them from where layout places it, which they do not change. */
    bool object_nudged;
    litryn_quantity_length object_nudge[2];
    /* An anchored object's text wrap (LANGUAGE "Text wrap"), kind none without one: on lines of
     * its own it then takes no room in its text, its line sharing its anchor line's place as a
     * margin note's does, and the text goes around its placed box. Its origins count from its
     * object's (litryn_text_wrap_moved, marker_origin). */
    litryn_publishing_wrap object_wrap;
} litryn_text_paragraph_record;

/* A paragraph where it stands. A text's chunk holds one with its record, each number from the
 * chunk's place and base (litryn_text_place_paragraph); readers take one with every number the
 * text's. */
typedef struct litryn_text_paragraph
{
    const litryn_text_paragraph_record *record;
    /* Index in the containing result is the derived Paragraph identity. AUTHORED
     * identifies a real source-flow owner, which may contribute several records.
     * MIXED denotes explicit realization: no sole authored owner is asserted,
     * including generated-only paragraphs. Items/mappings identify contributors. */
    litryn_flow_owner identity;
    litryn_authored_handle owner;
    size_t context;
    size_t logical_start, logical_length;
    size_t first_item, item_count;
    size_t first_mapping, mapping_count;
    /* PERSISTENT_EMPTY or transient only; never a Text mapping. */
    litryn_authored_origin marker_origin;
} litryn_text_paragraph;

/* An inline object's box and picture (LANGUAGE §5), from its chunk's first byte at those of its
 * OBJECT item: its bottom stands on its line's baseline, its width its advance. */
typedef struct litryn_text_object
{
    size_t start;
    litryn_quantity_length width, height;
    const char *resource;     /* As litryn_text_paragraph.object_resource. */
    unsigned char digest[32]; /* As litryn_text_paragraph.object_digest. */
    bool artwork;
    bool sized; /* As litryn_text_paragraph.object_sized. */
    unsigned char fit, align;
    /* Its `x` and `y` nudge, as litryn_text_paragraph.object_nudge: painted from its cluster's
     * place by them, its cell and line as without them. */
    bool nudged;
    litryn_quantity_length nudge[2];
    bool clip;
    /* A margin note or a free object in its line (LANGUAGE §5): LITRYN_TEXT_EDGE_OUTSIDE, _INSIDE
     * or _FREE, else 0. Its cell and box in the line are empty, so it moves no text; it paints in
     * the page margin beside the line holding it, or a free object at that line's column's left
     * edge and top, its width and height its picture's. */
    unsigned char margin;
    /* The construct it is written as, its item's origin, from its chunk's base
     * (litryn_text_object_origin): where a note that does not fit is refused. */
    litryn_authored_origin origin;
    /* A margin note's text wrap (litryn_text_paragraph.object_wrap), kind none without one, its
     * origins from the object's. */
    litryn_publishing_wrap wrap;
    /* Maths (LANGUAGE §12): no picture; its notation is `notation`'s first math_length bytes,
     * laid out where it is shaped, in display style for an \equation. Its
     * width and height are then the layout's, and its depth below the baseline too. Its
     * `math-font`, when its context sets one, follows the notation: math_family_length bytes, a
     * family name; none is the release's maths face. */
    bool math, display;
    const unsigned char *notation; /* Never NULL. */
    size_t math_length, math_family_length;
    /* Inline maths' breaks (math_parse.h): its item is one U+FFFC per piece with one between each
     * two, the space its break discards (litryn_text_object_length); zero for any other object. */
    size_t math_breaks;
} litryn_text_object;

/* The logical bytes of an object's OBJECT item: 3 (one U+FFFC), or for maths with breaks a U+FFFC
 * for each piece and each space between two. */
static inline size_t litryn_text_object_length(const litryn_text_object *o)
{
    return 3u * (2u * o->math_breaks + 1u);
}

#endif
