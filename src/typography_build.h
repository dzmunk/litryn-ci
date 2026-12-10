#ifndef LITRYN_TYPOGRAPHY_BUILD_H
#define LITRYN_TYPOGRAPHY_BUILD_H
#include "content_value.h"
#include "litryn/vector.h"
#include "typography.h"

/* Operation-local staging shared by authored and explicit Content adapters. */
struct litryn_typography_result
{
    litryn_allocator allocator;
    const litryn_authored_result *authored;
    bool has_source;
    litryn_authored_source_entry source;
    litryn_vector contexts, fragments, text;
    litryn_vector boxes;               /* litryn_paragraph_box, the block scopes' that have one. */
    litryn_vector tables, table_parts; /* litryn_table and litryn_table_part (LANGUAGE_12 §8). */
    litryn_vector gradients; /* litryn_gradient, the text colours' (values.gradient), distinct. */
};

/* With an anchored object's `align` (shape.object_place): an anchored visual, no \\figure. Equal to
 * LITRYN_TEXT_OBJECT_ANCHORED, which its paragraph record carries. */
#define LITRYN_TYPOGRAPHY_OBJECT_ANCHORED 4u
/* With an object at the top or bottom of its column (`anchor: top`, `bottom`, LANGUAGE_12 §5):
 * equal to LITRYN_TEXT_OBJECT_TOP and LITRYN_TEXT_OBJECT_BOTTOM. */
#define LITRYN_TYPOGRAPHY_OBJECT_TOP 8u
#define LITRYN_TYPOGRAPHY_OBJECT_BOTTOM 16u
/* In a page margin beside its anchor line (`anchor: outside`, `inside`): equal to
 * LITRYN_TEXT_OBJECT_OUTSIDE and LITRYN_TEXT_OBJECT_INSIDE. */
#define LITRYN_TYPOGRAPHY_OBJECT_OUTSIDE 32u
#define LITRYN_TYPOGRAPHY_OBJECT_INSIDE 64u
#define LITRYN_TYPOGRAPHY_OBJECT_MARGIN 96u

typedef struct candidate
{
    litryn_typography_property property;
    litryn_typography_rank rank;
    litryn_typography_contribution kind;
    litryn_authored_handle supplier, value;
    bool native;
    litryn_content_property typed;
    /* A library's style's (with native): the style whose typed[property_index] this is, read for
     * a colour's ink and a line. */
    const litryn_library_style *library;
    size_t property_index;
} candidate;

/* What a \\contents lists (LANGUAGE_12 §8). */
typedef enum litryn_typography_contents_of
{
    LITRYN_TYPOGRAPHY_CONTENTS_NONE,
    LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS,
    LITRYN_TYPOGRAPHY_CONTENTS_TABLES,
    LITRYN_TYPOGRAPHY_CONTENTS_FIGURES /* Of one kind, `contents_kind` ("" the default). */
} litryn_typography_contents_of;

typedef struct litryn_typography_shape
{
    litryn_authored_node_info info;
    bool style, paragraph;
    litryn_publishing_paragraph paragraph_defaults;
    litryn_composition_spec paragraph_composition;
    char paragraph_style[LITRYN_PUBLISHING_ID_BYTES];
    litryn_authored_handle local_composition;
    size_t body_entry;
    litryn_authored_handle body;
    unsigned heading_level; /* Native semantic heading 1-6, zero otherwise. */
    bool heading_default;   /* A heading: the native look fills what its styles leave unset. */
    bool heading_set[LITRYN_TYPOGRAPHY_PROPERTY_COUNT]; /* Text its styles set. */
    litryn_authored_handle own_style;  /* The value of its `style:` option, or null. */
    litryn_typography_literal literal; /* \verb or \verbatim whitespace display. */
    bool nobreak;                      /* \nobreak: no line break inside its text. */
    unsigned char position;            /* A prose script: LITRYN_TYPOGRAPHY_POSITION_*. */
    /* Generated text: a whole \ref/\page-number, or a heading/caption prefix. */
    char generated[LITRYN_SEMANTIC_TITLE_BYTES + LITRYN_SEMANTIC_LABEL_BYTES + 16];
    size_t generated_length;
    bool generated_title; /* The generated text is a title, its maths marked (semantic_flow.h). */
    litryn_typography_semantic semantic;
    char semantic_label[LITRYN_SEMANTIC_LABEL_BYTES];
    const unsigned char *semantic_text;
    size_t semantic_text_length;
    bool leaf;      /* \ref or \page-number: no Content at all. */
    bool list_item; /* A list item or \quote: nests block scopes, indented by its own step. */
    bool container; /* \block: holds block scopes, which take its text by inheritance. */
    bool list;      /* \\list: one level deeper; ordered and start count generated items. */
    bool list_ordered;
    /* A table's scope (LANGUAGE_12 §8): 1 table, 2 row, 3 written cell, zero otherwise; packed
     * here, as every realization frame holds a shape. */
    unsigned char table_kind;
    unsigned list_start;
    size_t list_native; /* A generated list: one more than its node, whose `numbering:` it reads. */
    char marker[LITRYN_SEMANTIC_NUMBER_BYTES]; /* \item: generated hanging marker. */
    /* An item's label, what a list inside it reads as `{p}` (LANGUAGE_12 §12): its number as the
     * semantic index wrote it, or a generated item's marker; `labelled` when it has one. */
    bool labelled;
    char label[LITRYN_SEMANTIC_NUMBER_BYTES];
    /* \contents: what it lists (LANGUAGE_12 §8), zero for no contents, else a
     * litryn_typography_contents_of; for headings, the deepest level listed. */
    unsigned char contents_of;
    unsigned contents_depth;
    char contents_kind[LITRYN_SEMANTIC_LABEL_BYTES];
    bool contents_page_numbers; /* Each entry with its page (LANGUAGE_12 §12). */
    bool figure;                /* \figure: emits its block object paragraph. */
    bool figure_keep;           /* Keep the object with the caption written after its picture. */
    bool figure_late;           /* The caption is written first: the object follows it. */
    bool figure_visual;         /* A figure's \image or \group: where a late object is emitted. */
    /* An anchored visual set in its line (`anchor: inline`, the default, LANGUAGE_12 §5): one
     * object item of its paragraph's text, of the object's size and picture. */
    bool inline_object;
    /* Inline maths `\\( ... \\)` (LANGUAGE_12 §12): one object item of its paragraph, laid out
     * where it is shaped from its PAYLOAD origin's notation. */
    bool math;
    /* An \\equation (LANGUAGE_12 §12): a paragraph scope of its own whose one line is its maths in
     * display style, centred, and its number (generated), if any, at the line's end. */
    bool equation;
    litryn_quantity_length object_width, object_height;
    /* The picture: an \\artwork's name, or the SHA-256 of an \\image's file path. */
    char object_resource[LITRYN_PUBLISHING_ID_BYTES];
    bool object_artwork; /* object_resource names an \\artwork. */
    /* An image picture's group: its fit (a litryn_publishing_image_fit), content-align position
     * (0 to 8, 4 the centre) and `clip: bounds`. */
    unsigned char object_fit, object_align;
    bool object_clip;
    /* An anchored object's `align` in its column (LANGUAGE_12 §5): 0 start, 1 center, 2 end, with
     * LITRYN_TYPOGRAPHY_OBJECT_ANCHORED for an anchored visual and LITRYN_TYPOGRAPHY_OBJECT_TOP or
     * _BOTTOM at its column's top or bottom. */
    unsigned char object_place;
    /* An anchored object's `span` (LANGUAGE_12 §5): 0 none, 2 to 16 columns, or
     * LITRYN_PUBLISHING_SPAN_ALL. */
    unsigned char object_span;
    /* A block scope's paragraph box: bit k of box_set when property k (a litryn_publishing_box_
     * property) is found, from its own options or its styles, and `box` its value. */
    unsigned box_set;
    litryn_authored_handle box[LITRYN_PUBLISHING_BOX_PROPERTIES];
    uint32_t table_part; /* A table row's or cell's scope (table_kind): 1 + its part. */
    /* Property options written on the element (LANGUAGE_12 §6, resolution step 1): bit k of
     * own_classes when it admits registry class k (a litryn_property_class); the calls whose own
     * options come before every style, nearest first: the element's, then an item's list's
     * (own_count of them); and an item's list's `style:` (list_style_set), after the item's own. */
    unsigned own_classes, own_count;
    litryn_authored_handle own_nodes[2];
    bool list_style_set;
    litryn_authored_handle list_style;
} litryn_typography_shape;

typedef struct litryn_typography_builder
{
    const litryn_typography_request *request;
    litryn_typography_result *result;
    litryn_typography_resolution resolution;
    litryn_vector candidates;
    litryn_flow_budget *budget;
    litryn_flow_owner owner;
    litryn_authored_handle root_content, configuration, style_binding, style_value;
    /* The shape being collected, whose paragraph box its styles fill, and what the last named
     * style's chain set of it, nearest first (collect_named_id_as). */
    litryn_typography_shape *shape;
    litryn_authored_handle chain_box[LITRYN_PUBLISHING_BOX_PROPERTIES];
    unsigned chain_box_set;
    /* The table being built (LANGUAGE_12 §8), in source order: its index, how many of its rows
     * have been reached, its `header-style:`, the row being built (1 + its part), that row's `|`
     * separators and the ordinal of the cell they have reached. Tables do not nest. */
    size_t table;
    unsigned rows_seen;
    litryn_authored_handle header_style;
    char header_style_id[LITRYN_PUBLISHING_ID_BYTES]; /* A generated table's `header-style`. */
    size_t row;
    litryn_authored_handle separators[LITRYN_TABLE_COLUMNS];
    unsigned separator_count, cell_ordinal;
    /* The context the node being collected stands in (litryn_typography_build_authored). */
    size_t parent;
    /* The node is an \\endnote where \\endnotes collects it: an item, not its mark. */
    bool note_collected;
} litryn_typography_builder;

litryn_result litryn_typography_build_init(litryn_typography_builder *b,
                                           litryn_allocator allocator);
litryn_result litryn_typography_build_baseline(litryn_typography_builder *b);
litryn_result litryn_typography_build_root(litryn_typography_builder *b);
litryn_result litryn_typography_build_authored(litryn_typography_builder *b,
                                               litryn_authored_handle node, size_t parent,
                                               litryn_typography_shape *shape, size_t *context);
/* A generated row's cell begins (LANGUAGE_12 §8): its ordinal is its edge in the row, and *blank
 * says it holds no text, which realization sets as one read-only no-break space line, as it sets
 * an empty bare cell of source. Called by realization before the cell is built. */
litryn_result litryn_typography_build_cell(litryn_typography_builder *b,
                                           const litryn_content_value *value,
                                           litryn_content_handle node, size_t edge, bool *blank);
/* edge is this node's ordinal among its parent's children: an item's place in its list. */
litryn_result litryn_typography_build_native(litryn_typography_builder *b,
                                             const litryn_content_value *value,
                                             litryn_content_handle node, size_t parent, size_t edge,
                                             litryn_typography_shape *shape, size_t *context);
#endif
