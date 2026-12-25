#ifndef LITRYN_TYPOGRAPHY_BUILD_H
#define LITRYN_TYPOGRAPHY_BUILD_H
#include "blocks.h"
#include "content_value.h"
#include "held_text.h"
#include "litryn/vector.h"
#include "semantic_index.h"
#include "typography.h"

/* The contexts and the strings they address (litryn_typography_store): one per result, held by
 * the result and by each evaluated view made from it. */
/* Records many contexts share, each distinct one once (litryn_typography_context.properties):
 * fixed-size records in blocks that never move (chained, each twice the last's slots from 2 up
 * to LITRYN_TYPOGRAPHY_POOL_BLOCK, so a small result holds little), each after a header holding
 * its hash and how many contexts point at it while the result is built. `table` finds a record
 * equal to a new one (open addressing, at most half full: NULL empty, a removed record's place
 * marked); a record no context points at any more goes to `free`, linked through its first bytes,
 * for reuse. */
typedef struct litryn_typography_pool
{
    litryn_allocator allocator;
    size_t size, slot;     /* A record's bytes, and its header's and its own, aligned. */
    unsigned char *block;  /* The last block, which links to the one before. */
    size_t capacity, used; /* Its slots, and those taken. */
    size_t bytes;          /* Every block's. */
    void *free;
    const void **table;
    size_t table_size, live, removed;
    bool distinct; /* A control: no record found, each one made anew. */
    /* What makes two records equal, and a hash equal ones share: NULL, their bytes. */
    litryn_u64 (*hash)(const void *record);
    bool (*same)(const void *, const void *);
} litryn_typography_pool;

typedef struct litryn_typography_string
{
    litryn_typography_text text;
    litryn_u64 hash;
} litryn_typography_string;

#define LITRYN_TYPOGRAPHY_STRING_BLOCKS (sizeof(size_t) * 8 - 10)

/* The strings a store's contexts name (litryn_typography_text), each distinct one once, by
 * content: added in the order first asked for and never moved, so an offset names the same bytes
 * whatever joins them. */
typedef struct litryn_typography_strings
{
    litryn_allocator allocator;
    /* Each made when the offsets reach it, and twice the last one's size; a string lies in one. */
    unsigned char *blocks[LITRYN_TYPOGRAPHY_STRING_BLOCKS];
    size_t length;      /* The offsets given. */
    litryn_vector each; /* litryn_typography_string, in order. */
    size_t *slots;      /* One more than a string's place in `each`, by hash: at most half taken. */
    size_t slot_count;
} litryn_typography_strings;

litryn_result litryn_typography_strings_init(litryn_typography_strings *, litryn_allocator);
void litryn_typography_strings_destroy(litryn_typography_strings *);
size_t litryn_typography_strings_bytes(const litryn_typography_strings *);
/* The string of these bytes, added where none equals them; {0, 0} for none. */
litryn_result litryn_typography_string_intern(litryn_typography_strings *, const void *bytes,
                                              size_t length, litryn_typography_text *out);
litryn_u64 litryn_typography_hash(const void *bytes, size_t length);

#define LITRYN_TYPOGRAPHY_POOL_BLOCK 256u

/* What a store's contexts point at and name by handle, each distinct record once: the pooled
 * records (properties, paragraph blocks, their boxes and values), the strings and names they hold,
 * and the tab, dash and protrusion tables they name. Shared by a store and every store derived from
 * it (litryn_typography_store_derive), whose contexts point at the same records: records are only
 * added, never moved or removed while another store holds them, so each holder reads what its own
 * contexts name. Held by the stores that read it. */
struct litryn_typography_records
{
    litryn_allocator allocator;
    size_t references;
    litryn_typography_pool properties, paragraphs, values;
    /* The boxes its paragraph blocks hold (litryn_publishing_paragraph.box). */
    litryn_typography_pool boxes;
    litryn_typography_strings strings;
    /* The tab stop lists its paragraph records name (litryn_publishing_paragraph.tab_stops), and
     * the dashes and gradient stops its lines, colours and boxes do. Each is held here by what it
     * lists as its record is read from a graph, whose own handles name nothing here: records of
     * several graphs share the tables. */
    litryn_tab_table tab_lists;
    litryn_stop_table stop_lists;
    /* The `protrusion-amounts` tables its contexts' compositions name by digest, each held as
     * its composition is resolved (litryn_composition_amounts_intern). */
    litryn_protrusion_tables protrusion;
    /* The names its records hold (a paragraph's styles, a context's paragraph style, a picture's
     * artwork), each once, held again from the graph that named them: the store outlives it. */
    litryn_held_names names;
};

/* The records a store's contexts name by number, each kind numbered as the text is met. */
typedef enum litryn_typography_record_kind
{
    LITRYN_TYPOGRAPHY_TABLES, /* litryn_table (LANGUAGE §8). */
    LITRYN_TYPOGRAPHY_TABLE_PARTS,
    LITRYN_TYPOGRAPHY_TABLE_WIDTHS, /* Each table's columns in order. */
    LITRYN_TYPOGRAPHY_TABLE_CELLS,  /* Each row's cells in order. */
    LITRYN_TYPOGRAPHY_GRADIENTS,    /* litryn_gradient, text colours' and lines', distinct. */
    LITRYN_TYPOGRAPHY_RECORD_KINDS
} litryn_typography_record_kind;

struct litryn_typography_store
{
    litryn_allocator allocator;
    size_t references;
    /* Its identity (litryn_typography_store_identity), not held: whoever holds it names this
     * store by it while the store lives. */
    litryn_typography_identity *identity;
    litryn_typography_records *records; /* Held. */
    /* Its contexts: the runs between the cuts, `scope` the first of them, borrowed; and those made
     * since the last cut, whose numbers are whole. */
    litryn_blocks runs;
    const struct litryn_typography_run *scope;
    litryn_vector open;
    size_t cut; /* The text's occurrences before the last cut. */
    /* The records its contexts name by number: those made between two cuts in one block, and those
     * made since the last cut. */
    litryn_blocks numbered;
    litryn_vector met[LITRYN_TYPOGRAPHY_RECORD_KINDS];
    /* Once it is finished, its gradients in one array in order: what paints them reads them so
     * (litryn_typography_gradient_at). NULL with none. */
    litryn_gradient *gradients;
};

/* A store's contexts while they are made (typography_contexts.c). Appending one takes the holds
 * its caller counted on its records. */
litryn_result litryn_typography_contexts_init(litryn_typography_store *);
void litryn_typography_contexts_destroy(litryn_typography_store *);
size_t litryn_typography_contexts_bytes(const litryn_typography_store *);
/* The next one appended cannot fail. */
litryn_result litryn_typography_contexts_reserve(litryn_typography_store *);
litryn_result litryn_typography_context_append(litryn_typography_store *,
                                               const litryn_typography_context *);
/* Context `at` to read, and one made since the last cut to change. Both stay in place until the
 * next is made. */
const litryn_typography_context *litryn_typography_made(const litryn_typography_store *, size_t at);
litryn_typography_context *litryn_typography_making(litryn_typography_store *, size_t at);
/* The contexts made since the last cut become a run, the text's occurrences `occurrence` in number
 * here: those made after name none of them, only what the first run holds and what was made for an
 * occurrence still open. */
litryn_result litryn_typography_store_cut(litryn_typography_store *, size_t occurrence);
/* The last cut, after which the store's contexts are read alone. */
litryn_result litryn_typography_store_finish(litryn_typography_store *, size_t occurrence);

/* The same of the records they name by number (typography_numbered.c), part of the store's
 * contexts: made, ended and cut with them. */
litryn_result litryn_typography_numbered_init(litryn_typography_store *);
void litryn_typography_numbered_destroy(litryn_typography_store *);
size_t litryn_typography_numbered_bytes(const litryn_typography_store *);
litryn_result litryn_typography_numbered_cut(litryn_typography_store *);
litryn_result litryn_typography_numbered_finish(litryn_typography_store *);
size_t litryn_typography_record_count(const litryn_typography_store *,
                                      litryn_typography_record_kind);
litryn_result litryn_typography_record_add(litryn_typography_store *, litryn_typography_record_kind,
                                           const void *record);
/* Record `at` of a kind to read, NULL past the last, and one made since the last cut to change:
 * with those after it made before the next cut. Both stay in place until the next is made. */
const void *litryn_typography_record_at(const litryn_typography_store *,
                                        litryn_typography_record_kind, size_t at);
void *litryn_typography_record_making(litryn_typography_store *, litryn_typography_record_kind,
                                      size_t at);

/* Where a store's contexts are cut: the contexts and the text's occurrences before it. */
typedef struct litryn_typography_cut
{
    size_t context, occurrence;
} litryn_typography_cut;

/* The runs of `last` between two of its cuts taken by reference after this store's last cut;
 * *refused where one names a context or an occurrence outside them that stood elsewhere. *entries
 * counts the entries written again. */
litryn_result litryn_typography_store_share(litryn_typography_store *,
                                            const litryn_typography_store *last,
                                            litryn_typography_cut from, litryn_typography_cut to,
                                            size_t *entries, bool *refused);

/* Operation-local staging shared by authored and explicit Content adapters. */
struct litryn_typography_result
{
    litryn_allocator allocator;
    const litryn_authored_result *authored;
    bool has_source;
    litryn_authored_source_entry source;
    litryn_typography_store *store;
    litryn_vector fragments;
};

/* A cell spanning rows below its own while its table is read: its columns and the row its span
 * ends before (rows counted from zero). */
typedef struct litryn_table_spanned
{
    unsigned column, span, end;
} litryn_table_spanned;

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

/* A call's generated page fields so far (generated_page_number). */
typedef struct field_call
{
    litryn_u32 entry;
    size_t start, length, count;
} field_call;

/* What a \\contents lists (LANGUAGE §8). */
typedef enum litryn_typography_contents_of
{
    LITRYN_TYPOGRAPHY_CONTENTS_NONE,
    LITRYN_TYPOGRAPHY_CONTENTS_HEADINGS,
    LITRYN_TYPOGRAPHY_CONTENTS_TABLES,
    LITRYN_TYPOGRAPHY_CONTENTS_FIGURES /* Of one kind, `contents_kind` ("" the default). */
} litryn_typography_contents_of;

/* An element's built-in text look (LANGUAGE "Built-in looks"): its font size as a ratio of
 * the size around it (zeros: that size), bold, and the host's code family. */
typedef struct litryn_typography_look
{
    unsigned char size[2];
    bool bold, code;
} litryn_typography_look;

/* What a generated text reads (litryn_typography_shape.reads). */
typedef enum litryn_typography_reading
{
    LITRYN_TYPOGRAPHY_READS_NONE,
    LITRYN_TYPOGRAPHY_READS_ID,         /* \\ref(id): what the id names, and its text. */
    LITRYN_TYPOGRAPHY_READS_ID_PAGE,    /* \\ref(id, show: page): and the page it was set on. */
    LITRYN_TYPOGRAPHY_READS_PAGE_COUNT, /* \\page-count in a text owner's own text. */
    LITRYN_TYPOGRAPHY_READS_PAGE,       /* \\page-number there: the page it was set on. */
    LITRYN_TYPOGRAPHY_READS_TITLE,      /* \\ref(\\title). */
    LITRYN_TYPOGRAPHY_READS_DATE        /* \\today. */
} litryn_typography_reading;

typedef struct litryn_typography_shape
{
    litryn_authored_node_info info;
    litryn_publishing_paragraph paragraph_defaults;
    litryn_composition_spec paragraph_composition;
    const char
        *paragraph_style; /* Its style's name, the graph's or the builder's; NULL or "" none. */
    size_t body_entry;
    litryn_authored_handle local_composition;
    litryn_authored_handle body;
    unsigned heading_level;      /* Native semantic heading 1-6, zero otherwise. */
    litryn_typography_look look; /* Fills the text properties its options and styles leave unset. */
    bool look_set[LITRYN_TYPOGRAPHY_PROPERTY_COUNT]; /* Text its options and styles set. */
    litryn_authored_handle own_style;  /* The value of its `style:` option, or null. */
    litryn_typography_literal literal; /* \verb or \verbatim whitespace display. */
    bool style, paragraph;
    bool nobreak; /* \nobreak: no line break inside its text. */
    /* \break(kind): the next paragraph's transition (litryn_publishing_paragraph.break_before,
     * 1 column to 5 right); zero for any other. */
    unsigned char break_kind;
    unsigned char position; /* A prose script: LITRYN_TYPOGRAPHY_POSITION_*. */
    /* Generated text: a whole \ref/\page-number, or a heading/caption prefix, as many bytes as
     * it holds at generated_at in its builder's `generated`. */
    bool generated_title;
    bool today_format;
    size_t generated_at, generated_length;
    /* The generated text holds a title from generated_title_start on, its maths marked
     * (semantic_flow.h): all of it for `show: title`, after the label for `label-title`. */
    size_t generated_title_start;
    litryn_typography_semantic semantic;
    /* \\today (litryn_typography_collect_today): the date it writes, nonzero, and its format,
     * `today_format_length` bytes at today_format_at in `generated` (none for the long date),
     * written in its context's language once that is known. */
    litryn_u32 today;
    size_t today_format_at, today_format_length;
    /* Its id, or a link's or reference's target, held in its builder's names; NULL or "" for
     * none. */
    const char *semantic_label;
    const unsigned char *semantic_text;
    size_t semantic_text_length;
    bool field_call_set;
    bool leaf; /* \ref or \page-number: no Content at all. */
    /* What its generated text reads of the document but its own element's number and a \\let
     * value (litryn_typography_reading); none for a running head, which reads its page. */
    unsigned char reads;
    /* A \\ref to an id: the id's key (litryn_semantic_id_key), and when it shows text of an
     * element (reference_target, null for one a call made), 1 + what of it (a reference_show:
     * label, number, title, or label and title); zero for a page and a missing target. */
    unsigned char reference_show;
    litryn_u64 reference_key;
    litryn_authored_handle reference_target;
    size_t
        shared_value; /* A \\let value's name: 1 + the value it shows (typography_value_shown). */
    /* A generated `\\page-number` (doc.page_number) in a text owner's own text: its call, where
     * its page is read and by which its line is found (context.field_call). */
    litryn_authored_origin field_call;
    size_t field_ordinal; /* Its place among its call's fields, from zero. */
    /* `indent-after` (LANGUAGE §4): whether it is a heading, \\block, \\quote, \\list, \\figure,
     * \\table, \\equation, \\verbatim or \\contents, which take it, and with indent_after_set the
     * value written on it, else its `style:` chain's, else its most specific `for:` style's. */
    bool takes_indent_after, indent_after_set, indent_after;
    bool list_item; /* A list item or \quote: nests block scopes, indented by its own step. */
    bool container; /* \block: holds block scopes, which take its text by inheritance. */
    bool list;      /* \\list: one level deeper; ordered and start count generated items. */
    bool list_ordered;
    bool items; /* A written \\list, whose body holds items alone (litryn_typography_list_part). */
    /* A table's scope (LANGUAGE §8): 1 table, 2 row, 3 written cell, zero otherwise; packed
     * here, as every realization frame holds a shape. */
    unsigned char table_kind;
    unsigned list_start;
    size_t list_native; /* A generated list: one more than its node, whose `numbering:` it reads. */
    /* \item: its generated hanging marker, `marker_length` bytes of the builder's generated
     * bytes from `marker_at`. */
    size_t marker_at, marker_length;
    /* A numbered element's `label-style:` (LANGUAGE §8), held in its builder's names, NULL or ""
     * for none; and one more than the context its label is set in, that style's text properties
     * over its own context's, zero for none: a heading's number, a caption's "Figure 3", an
     * equation's number, a numbered item's or a note's label. */
    const char *label_style;
    size_t label_context;
    /* Its own `label-style:` value as written on the element (a caption's on its figure), where an
     * unknown style is reported; null when the style comes from a style chain or `for:` style. */
    litryn_authored_handle label_value;
    /* \contents: what it lists (LANGUAGE §8), zero for no contents, else a
     * litryn_typography_contents_of; for headings, the deepest level listed. */
    unsigned contents_depth;
    const char *contents_kind;  /* Held in its builder's names; NULL or "" for the default. */
    const char *contents_style; /* A generated one's `style`, held as its kind is; NULL none. */
    bool labelled; /* A generated item's: its marker is its label (litryn_typography_item_label). */
    unsigned char contents_of;
    bool contents_page_numbers; /* Each entry with its page (LANGUAGE §12). */
    bool figure;                /* A figure or anchored object. */
    bool pictureless;           /* A figure with no picture has no object paragraph. */
    bool figure_keep;           /* Keep the object with the caption written after its picture. */
    bool figure_late;           /* The caption is written first: the object follows it. */
    /* A caption (LANGUAGE §8): 1 + where its paragraph's only line sits, its figure's or table's
     * `align` (start, center, end), zero for none; `align_written` where its own options or its
     * styles set its `align`, which then places every line. */
    unsigned char lone_placement;
    bool align_written;
    bool title_after;   /* Its space after is its look's (litryn_typography_collect_title). */
    bool figure_visual; /* A figure's \image or \group: where a late object is emitted. */
    /* An anchored visual set in its line (`anchor: inline`, the default, LANGUAGE §5): one
     * object item of its paragraph's text, of the object's size and picture. */
    bool inline_object;
    /* Inline maths `\\( ... \\)` (LANGUAGE §12): one object item of its paragraph, laid out
     * where it is shaped from its PAYLOAD origin's notation. */
    bool math;
    /* An \\equation (LANGUAGE §12): a paragraph scope of its own whose one line is its maths in
     * display style, centred, and its number (generated), if any, at the line's end. */
    bool equation;
    bool equation_start; /* An equation set at its measure's start: no tab before its maths. */
    litryn_quantity_length object_width, object_height;
    /* The picture: with object_artwork an \\artwork's name (or a drawn picture's key), held in
     * its builder's names; else the SHA-256 of an \\image's file path. */
    const char *object_resource;
    unsigned char object_digest[32];
    bool object_artwork; /* object_resource names an \\artwork. */
    /* Its own options size the picture (LANGUAGE §5): a rectangle, ellipse or line, a bare
     * image, an artwork's use (by one length) or a group (its box, which fit fills); not a path,
     * whose points do, or a visual call, which takes no option. */
    bool object_sized;
    /* An image picture's group: its fit (a litryn_publishing_image_fit), content-align position
     * (0 to 8, 4 the centre) and `clip: bounds`. */
    unsigned char object_fit, object_align;
    bool object_clip;
    bool object_nudged;
    /* An anchored object's `align` in its column (LANGUAGE §5): 0 start, 1 center, 2 end, 3
     * outside, 4 inside, with LITRYN_TYPOGRAPHY_OBJECT_ANCHORED for an anchored visual and
     * LITRYN_TYPOGRAPHY_OBJECT_TOP or _BOTTOM at its column's top or bottom. */
    unsigned short object_place;
    /* An anchored object's `span` (LANGUAGE §5): 0 none, 2 or more columns, or
     * LITRYN_PUBLISHING_SPAN_ALL. */
    unsigned object_span;
    /* An anchored object's `x` and `y` (LANGUAGE §5), with object_nudged: where it is painted
     * from the place its anchor gives it; layout places it as without them. */
    litryn_quantity_length object_nudge[2];
    /* An anchored object's text wrap (LANGUAGE "Text wrap"): one on lines of its own or in a
     * margin, kind none without one; its value's origin in `value`. */
    litryn_publishing_wrap object_wrap;
    /* A block scope's paragraph box: bit k of box_set when property k (a litryn_publishing_box_
     * property) is found, from its own options or its styles, and `box` its value. */
    unsigned box_set;
    litryn_authored_handle box[LITRYN_PUBLISHING_BOX_PROPERTIES];
    /* Bit k of box_library when box[k] is a library's style's value: a handle in
     * box_module[k]'s own authored result, read in that module's names, and box_at[k] the
     * document's node naming the style, where a refusal of it is located. */
    unsigned box_library;
    const litryn_library_module *box_module[LITRYN_PUBLISHING_BOX_PROPERTIES];
    litryn_authored_handle box_at[LITRYN_PUBLISHING_BOX_PROPERTIES];
    /* What box[k] is laid over, a record merging by name with the one it overrides (LANGUAGE
     * "Records and lines"): one more than the row in the builder's box_layers of the nearest
     * value under it, zero for none; and bit k of box_own when box[k] is the element's own. */
    size_t under[LITRYN_PUBLISHING_BOX_PROPERTIES];
    unsigned box_own;
    uint32_t table_part; /* A table row's or cell's scope (table_kind): 1 + its part. */
    /* Property options written on the element (LANGUAGE §6, resolution step 1): bit k of
     * own_classes when it admits registry class k (a litryn_property_class); the calls whose own
     * options come before every style, nearest first: the element's, then an item's list's
     * (own_count of them); and an item's list's `style:` (list_style_set), after the item's own. */
    unsigned own_classes, own_count;
    litryn_authored_handle own_nodes[2];
    bool list_style_set;
    litryn_authored_handle list_style;
} litryn_typography_shape;

/* One value of a box property under another (litryn_typography_shape's `under`): a style's, in
 * its library's names when `library` (module, and `at` the document's node naming the style). */
typedef struct litryn_typography_box_layer
{
    litryn_authored_handle value, at;
    const litryn_library_module *module;
    bool library;
    size_t next; /* One more than the row of the value under this one, zero for none. */
} litryn_typography_box_layer;

/* A generated item's label, what a generated list inside it reads as `{p}` (LANGUAGE §12): its
 * marker, `length` bytes of the builder's generated ones from `at`, by the item's context. */
typedef struct litryn_typography_item_label
{
    size_t context, at, length;
} litryn_typography_item_label;

typedef struct litryn_typography_builder
{
    const litryn_typography_request *request;
    litryn_typography_result *result;
    litryn_typography_resolution resolution;
    litryn_vector candidates;
    /* The `for:` styles an element matches when more than a small set in place: grown to the
     * most any element has matched and kept for the next (matching_styles). */
    litryn_vector matching;
    litryn_flow_budget *budget;
    litryn_flow_owner owner;
    litryn_authored_handle root_content, configuration, style_binding, style_value;
    /* The shape being collected, whose paragraph box its styles fill, and what the last named
     * style's chain set of it, nearest first (collect_named_id_as). */
    litryn_typography_shape *shape;
    litryn_authored_handle chain_box[LITRYN_PUBLISHING_BOX_PROPERTIES];
    unsigned chain_box_set, chain_box_library; /* As the shape's box_library, box_module, box_at. */
    litryn_authored_handle chain_box_at[LITRYN_PUBLISHING_BOX_PROPERTIES];
    const litryn_library_module *chain_box_module[LITRYN_PUBLISHING_BOX_PROPERTIES];
    /* Every value the last named style's chain set of each box property, nearest first: one more
     * than its first row in box_layers, zero for none; box_layers holds these and the shapes'
     * `under` values, and box_order is scratch for reading them farthest first. */
    size_t chain_layers[LITRYN_PUBLISHING_BOX_PROPERTIES];
    litryn_vector box_layers, box_order;
    /* The styles of the element being collected, graph indices most specific first, and whether
     * any of them sets a composition property (collect_matched): its composition's, per
     * property. */
    const size_t *styled;
    size_t styled_count;
    bool styled_composition;
    /* The node is an \\endnote where \\endnotes collects it: an item, not its mark. */
    bool note_collected;
    litryn_u32 level; /* Of the contexts made (litryn_typography_context.level). */
    /* A generated figure's picture is being read from its spelling (generated_figure): a shape
     * there has no drawn picture the graph knows. */
    bool generated_picture;
    unsigned char figure_caption_placement; /* One plus the last figure's align. */
    /* The table being built (LANGUAGE §8), in source order: its index, how many of its rows
     * have been reached, its `header-style:`, the row being built (1 + its part), that row's `|`
     * separators and the ordinal of the cell they have reached. Tables do not nest. */
    size_t table;
    unsigned rows_seen;
    unsigned cell_ordinal;
    const char *header_style_id; /* A generated table's `header-style`; NULL or "" none. */
    size_t row;
    litryn_authored_handle header_style;
    litryn_authored_handle row_body; /* That row's body, whose paragraphs are its bare cells'. */
    unsigned char spanned_at;
    bool bare_styled; /* A `for: \\cell` style restyles that row's bare cells. */
    /* A generated row's cell holding no text (litryn_typography_build_cell): a no-break space line,
     * which takes its row's bare record and no paragraph properties, as an empty bare cell of
     * source does. */
    bool cell_blank;
    litryn_vector separators; /* litryn_authored_handle */
    /* The cells of the table being read that span rows below their own (litryn_table_spanned), in
     * column order: spanned[spanned_at] for the row being read, the other holding the next's. */
    litryn_vector spanned[2];
    /* The context the node being collected stands in (litryn_typography_build_authored). */
    size_t parent;
    /* With note_collected, a generated note's: the occurrence of its mark, whose entry it reads. */
    size_t note_mark;
    /* The note key of the contexts the node being collected appends (context.note). */
    size_t note_key;
    /* Why no object at its column's edge stands where the last one written so was
     * (litryn_typography_edge_site), and its `anchor` value: that one stands at its anchor line.
     * Resolved for none; its reader lists it and sets it so again. */
    litryn_typography_outcome edgeless;
    litryn_authored_handle edgeless_at;
    /* A generated node's call (its whole origin), where a field it holds reads a page. */
    litryn_authored_origin generated_origin;
    /* Each call that returned generated page fields, with how many it returned so far
     * (generated_page_number): a field's ordinal counts within its own call, whatever other
     * calls' fields stand between. */
    litryn_vector field_calls;
    /* litryn_typography_item_label: of the generated items the node being made stands in, outermost
     * first, and of some that ended. */
    litryn_vector labels;
    /* A generated figure's alternative text, decoded from its picture's spelling: the shape's
     * semantic text until its context is appended (generated_figure). */
    litryn_vector figure_alt;
    litryn_vector text; /* The string being read, until its store holds it (text_intern). */
    /* The shapes' generated text (litryn_typography_shape), each where its shape names it. */
    litryn_vector generated;
    /* The names its shapes read (an id, a reference's target, a contents kind), held whole for
     * as long as it builds. */
    litryn_held_text names;
    /* The last doc.figure's caption, made next or after its picture. */
    litryn_content_handle figure_caption;
    /* An artwork's use in text giving it inputs (used_artwork) is having its options read: the
     * graph's owner row + 1 of that artwork, whose inputs the graph reads; zero elsewhere. */
    size_t inputs_of;
    /* The properties record the last context interned: a paragraph's is mostly its neighbour's.
     * The store never releases a properties record before it is destroyed. */
    const void *last_properties;
} litryn_typography_builder;

/* `allocator` makes the result and its staging; `contexts` its store (litryn_typography_store),
 * which may be held past the result and so must outlive every holder. */
litryn_result litryn_typography_build_init(litryn_typography_builder *b, litryn_allocator allocator,
                                           litryn_allocator contexts);
/* As litryn_typography_build_init, building on `store` (one reference of it taken, dropped on
 * failure too): its contexts the ones before those the builder appends. NULL makes a store as
 * litryn_typography_build_init does. */
litryn_result litryn_typography_build_init_on(litryn_typography_builder *b,
                                              litryn_allocator allocator, litryn_allocator contexts,
                                              litryn_typography_store *store);
/* An empty context sequence sharing the base's records and strings. The builder appends new and
 * retained contexts and their numbered records in current order. Refused with distinct records. */
litryn_result litryn_typography_store_derive(const litryn_typography_store *base,
                                             litryn_typography_store **out);

/* How many records of each kind a store holds. */
typedef struct litryn_typography_numbered
{
    size_t count[LITRYN_TYPOGRAPHY_RECORD_KINDS];
} litryn_typography_numbered;

litryn_typography_numbered litryn_typography_store_numbered(const litryn_typography_store *store);
/* `last`'s records [start, end), between two of its cuts, taken by reference after `store`'s, which
 * holds `start` of each at its last cut: those the contexts taken with them name, at the same
 * numbers. *refused, `store` unchanged, where they are not so. */
litryn_result litryn_typography_store_take(litryn_typography_store *store,
                                           const litryn_typography_store *last,
                                           const litryn_typography_numbered *start,
                                           const litryn_typography_numbered *end, bool *refused);
/* Whether `a`'s and `b`'s gradients [start, end) are equal: a gradient is kept once, so a later
 * context names one an earlier one made. */
bool litryn_typography_gradients_equal(const litryn_typography_store *a,
                                       const litryn_typography_store *b, size_t start, size_t end);
litryn_result litryn_typography_build_baseline(litryn_typography_builder *b);
litryn_result litryn_typography_build_root(litryn_typography_builder *b);
litryn_result litryn_typography_build_authored(litryn_typography_builder *b,
                                               litryn_authored_handle node, size_t parent,
                                               litryn_typography_shape *shape, size_t *context);
/* What it reads of `node` whose context is `context` already, as where a walk of the text goes on
 * inside it: its shape alone. */
litryn_result litryn_typography_shape_again(litryn_typography_builder *b,
                                            litryn_authored_handle node, size_t context,
                                            litryn_typography_shape *shape);
/* The context a contents' entries for headings of `level` take (LANGUAGE §8): the contents' own,
 * `of` in the context `at`, with the `for: \\contents(level: n)` styles of that level between its
 * own style and its `for: \\contents` ones, and `deep` steps of indent where none sets it. */
litryn_result litryn_typography_contents_entry(litryn_typography_builder *b,
                                               litryn_authored_handle node, size_t at,
                                               const litryn_typography_shape *of, unsigned level,
                                               unsigned deep, size_t *context);
/* A generated row's cell begins (LANGUAGE §8): its ordinal is its edge in the row, and *blank
 * says it holds no text, which realization sets as one read-only no-break space line, as it sets
 * an empty bare cell of source. Called by realization before the cell is built. */
litryn_result litryn_typography_build_cell(litryn_typography_builder *b,
                                           const litryn_content_value *value,
                                           litryn_content_handle node, size_t edge, bool *blank);
/* edge is this node's ordinal among its parent's children: an item's place in its list. */
litryn_result litryn_typography_build_native(litryn_typography_builder *b,
                                             const litryn_content_value *value,
                                             litryn_content_handle node, size_t parent, size_t edge,
                                             litryn_typography_shape *out, size_t *context);
/* The date \\today writes: the document's own, else `given`, the composition's. */
litryn_u32 litryn_typography_date(const litryn_publishing *, litryn_u32 given);
/* The page table's key for a \\page-number written at `at` in `story`'s own text, NUL-ended,
 * appended to `out` (litryn_semantic_page.label). */
litryn_result litryn_typography_field_key(const litryn_publishing_story *story,
                                          litryn_authored_origin at, litryn_vector *out);
/* What a reference shows of its target entry, `show` (shape.reference_show less one) its part:
 * its label, number, title, or label and title. The bytes appended to `out`, and in *title_at
 * where its title starts, SIZE_MAX for none. The text the typography gives the reference. */
litryn_result litryn_typography_reference_shown(const litryn_semantic_entry *target, unsigned show,
                                                litryn_vector *out, size_t *title_at);
/* What \\let value `value` of the graph, counted through its values and then their fields, shows
 * where its name stands in text: a string's bytes, or a number's exact spelling, in `number` and
 * cut there when *length does not fit it. False for a value of any other kind. */
#define LITRYN_TYPOGRAPHY_NUMBER_SHOWN 256u
bool litryn_typography_value_shown(const litryn_publishing_view *view, size_t value,
                                   char number[LITRYN_TYPOGRAPHY_NUMBER_SHOWN], const char **text,
                                   size_t *length);
#endif
