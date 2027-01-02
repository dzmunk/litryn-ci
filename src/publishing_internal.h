/* The publishing graph's private state and the calls its files make into each other. */
#ifndef LITRYN_PUBLISHING_INTERNAL_H
#define LITRYN_PUBLISHING_INTERNAL_H

#include "authored_reads.h"
#include "authored_value.h"
#include "command_names.h"
#include "command_value.h"
#include "parser_cursor.h"
#include "publishing.h"
#include "publishing_text.h"
#include "source_form.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* What an artwork input's name reads as in one instance of its artwork (LANGUAGE §12 "Inputs"):
 * a declared name or a word, as written where the value is given, or the
 * id of a hidden value holding what is written there (`#N`, which no source spells). */
typedef struct bound_input
{
    size_t input;                 /* The input's row among the graph's. */
    const char *as;               /* Held in the graph's names. */
    litryn_authored_origin given; /* The value a use gave it; empty for its default. */
} bound_input;

/* One instance of a declared artwork: drawn with the inputs `bound[first, first + count)`, as its
 * owner `owner` holds it; the declared artwork's own owner is the instance of its defaults. */
typedef struct artwork_instance
{
    size_t artwork, owner, first, count;
    litryn_authored_handle body;
    size_t unnamed_frames; /* Before its frames were read: each instance names them alike. */
} artwork_instance;

/* Where an instance read an input's name bound to a value its use gave (`bound`'s row). */
typedef struct given_read
{
    size_t bound;
    litryn_authored_origin at;
} given_read;

/* A value's state while the graph is collected (litryn_publishing_value `state`). */
enum
{
    VALUE_UNVISITED,
    VALUE_VISITING,
    VALUE_RESOLVED
};

/* A document layer's name and its index (litryn_publishing.layer_names). */
typedef struct layer_name
{
    const char *name;
    size_t index;
} layer_name;

/* First occurrence after a change of break kind or a page insertion.
 * Preceding counts written pages and spread blanks before the new range. */
typedef struct page_boundary
{
    size_t preceding;
    unsigned after;
    unsigned char opening;
} page_boundary;

typedef struct column_set
{
    size_t first;
    int64_t outer[4]; /* Rounded paint bounds, zero if no span. */
    size_t count;     /* Frames sharing this geometry in the thread. */
    size_t next;      /* First frame of the following geometry, else SIZE_MAX. */
    litryn_quantity width;
    litryn_result status; /* Width and placement can refuse independently. */
} column_set;

typedef struct litryn_publishing_page_text
{
    const char *id, *label;
    unsigned number;
} page_text;

/* A value an option asks the host for, a family's, a math font's or a language's: its bytes, ended
 * by a NUL, from `at` in those of its list, and before which of the texts it is written, for one
 * outside them. */
typedef struct asked_value
{
    litryn_presentation_property option;
    size_t at, texts;
} asked_value;

/* Values in the order they are written, and each name in those of a `font-family`, `value` the one
 * it is in. */
typedef struct asked_values
{
    const asked_value *values;
    const litryn_publishing_family_name *names;
    const char *bytes;
    size_t count, name_count, length;
} asked_values;

/* The same being read. */
typedef struct asked_list
{
    litryn_vector values, names, bytes;
} asked_list;

/* An element's own paragraph properties (litryn_publishing_element_paragraph), and its own
 * paragraph box's fill, stroke and corner: one more than their row in the frame paints, as a
 * style's `paint_box`, zero without (litryn_publishing_scope_box_edit). */
typedef struct element_paragraph
{
    litryn_authored_handle node;
    litryn_publishing_paragraph paragraph;
    size_t paint_box;
} element_paragraph;

/* What a node the walks of every node read says to them (publishing_said.c), beside its name. */
enum
{
    SAID_FAULTY = 1,    /* It is in error itself. */
    SAID_SPOT = 2,      /* A record of a spot ink (LANGUAGE §5). */
    SAID_PICTURE = 4,   /* A figure's picture or an object in text. */
    SAID_PARAGRAPH = 8, /* It has paragraph properties of its own, or is a break with a side. */
    SAID_PARTS = 16     /* A name in parts, `house.body`. */
};

/* No name. */
#define LITRYN_PUBLISH_UNSAID UINT32_MAX

/* One such node, `kind` a litryn_authored_kind: its name's place in the bytes beside it, of a
 * symbol and of a call no form of the language has; its options that are a name alone, `styles` the
 * first of them; and one more than its own paragraph properties, zero where the node is read for
 * them. */
typedef struct said_node
{
    litryn_authored_handle node;
    litryn_u32 name, styles, style_count, own;
    unsigned char kind, says;
} said_node;

/* An option that is a name, and what of a style by that name its element reads
 * (litryn_publish_style_reader). */
typedef struct said_style
{
    litryn_authored_handle option, value;
    litryn_u32 name;
    unsigned char reader;
} said_style;

/* Own paragraph properties that nothing declared has a say in, the two names among them beside it,
 * and the bytes [at, at + length) they were read from. */
typedef struct said_paragraph
{
    litryn_publishing_paragraph paragraph;
    litryn_u32 drop_cap_style, first_line_style;
    size_t at, length;
} said_paragraph;

typedef struct said_values
{
    const said_node *nodes;
    const said_style *styles;
    const said_paragraph *own;
    const char *bytes;
    size_t count, style_count, own_count, length;
} said_values;

/* The same being read. */
typedef struct said_list
{
    litryn_vector nodes, styles, own, bytes;
} said_list;

/* One of the nodes the walks read: number `at` of those of its chunk, or of those outside the
 * texts' items. */
typedef struct said_ref
{
    const said_values *of;
    size_t at;
} said_ref;

/* An element with paragraph properties of its own, what it said of them (NULL: the node is read),
 * and a call that may be a use of an artwork in text, by its name. */
typedef struct element_site
{
    litryn_authored_handle node;
    const said_values *of;
    const said_paragraph *own;
} element_site;

typedef struct use_site
{
    litryn_authored_handle node;
    const char *name;
} use_site;

struct litryn_publishing
{
    litryn_allocator allocator;
    size_t shared; /* Holders beside the first (litryn_publishing_retain). */
    /* Every name its records hold (ids, styles, layers, libraries), each once, whole, where it
     * never moves (DEVELOPMENT "No artificial limits"). */
    litryn_held_names names;
    /* Generated occurrence ids and labels belong to the immutable range
     * that spells them. The body frame takes its page's same id. */
    struct litryn_driver_sequence *page_chunks;
    litryn_vector layer_runs; /* Further intervals where artwork changes. */
    /* The copies of the texts artworks repeat (litryn_publishing_copy_run), by number, and how
     * many there are. */
    litryn_vector copy_runs;
    size_t copy_count;
    size_t page_count;
    const litryn_source *source;            /* Association only, not ownership. */
    const litryn_authored_result *authored; /* Association only, never dereferenced detached. */
    /* A share of it that knows what this graph's build asked of it (authored_reads.h); NULL for a
     * book's. */
    litryn_authored_result *read;
    litryn_source_id id;
    litryn_u64 revision;
    /* Written then instance frames, as `stories` has written and then instance rows. Between them
     * in logical order the bodies are represented once per used side of each flow. */
    litryn_vector body_frames;
    litryn_vector pages, papers, stories, frames, styles, furniture, instances, graphics,
        frame_paints, styled_paints, box_edges, style_objects, images, resources, sequences,
        declarations, uses, owners, nodes, layers, shapes, path_segments, placements,
        placement_overrides, values, value_uses, value_bindings, warnings, fonts, families,
        math_fonts, family_names, languages, inputs, choices, use_arguments, input_strings, strings,
        page_boundaries, insertions, identity, spots, element_paragraphs, outline_spans;
    /* Where each page and each story stands that was read, by its number then: as it was read where
     * there is none. */
    litryn_vector page_places, story_places;
    /* What the declarations' reading found that only the stages after it ask for: the calls a
     * page's, group's or artwork's tree read (tree_visual) and the uses it or a decorations list
     * read (tree_use, decoration_list), which are not pictures in text; each node whose object
     * style object_style read, for an image written in text is read by typography and its style is
     * judged as one in text (style_warnings), all litryn_authored_handle; what it said of styles
     * (style_fact); the headers and footers shown (margin_text_use); and each artwork's instances
     * (artwork_instance). */
    litryn_vector tree_calls, object_read, style_facts, margin_text_uses, artwork_instances;
    /* What its declarations added to its tables (publishing_rows.c); NULL for a library's. */
    struct litryn_publishing_rows *rows;
    /* The items of each root child's text (litryn_publishing_text_chunks), in root child order:
     * what the walks over the text read of each item (PUBLISHING "The graph's text chunks"). */
    litryn_vector text_chunks;
    /* What its nodes hold (LITRYN_PUBLISHING_HOLDS_), and what those outside those items do; and
     * what options outside them ask the host for. */
    unsigned holds, holds_outside;
    asked_list asked_outside;
    litryn_held_names
        asked_names; /* The families and languages asked for (litryn_publish_asked_lists). */
    /* What was left out to build the rest (litryn_publishing_problem), in the order found, and
     * per authored node whether it is left out (`left_out_count` bytes, NULL for none). */
    litryn_vector problems;
    unsigned char *left_out;
    size_t left_out_count;
    /* The graph whose everything else it borrows, when it is a view of one that reads more as left
     * out (litryn_publishing_borrow), or that has one text's pages alone
     * (litryn_publishing_text_view): where that text stands in it and its story there. Null
     * otherwise. */
    litryn_publishing *borrowed;
    const litryn_text_stand *stand;
    size_t stand_story;
    /* Each file named that the bank does not hold or that differs from its pin
     * (litryn_publishing_dependency), once, in the order found (litryn_publishing_view.missing). */
    litryn_vector missing;
    /* Where an artwork's own body reads an input's name (origins): a relationship, like a name
     * read as a `\\let` value, that a tool keeps rather than overwrites. */
    litryn_vector input_reads;
    /* A column_set per frame geometry and its litryn_publishing_column_edges.
     * Each occurrence takes its flow's set for its actual side. */
    litryn_vector column_sets, column_edges;
    /* The values of Lua-valued calls read after the graph, in source order of their calls. */
    litryn_vector lua_readings;
    /* The places of uses of an artwork with text written in text this graph was built with and
     * kept (litryn_publishing_text_place), and how many such uses it draws. */
    litryn_vector places;
    size_t text_uses;
    /* The places of objects in text with a wrap it was built with, every one kept
     * (litryn_publishing_anchor_wrap), and by page those that stand in a frame it has. */
    litryn_vector anchor_wraps, anchor_pages;
    /* The nodes' own effects and text wraps, which most nodes do not have
     * (litryn_publishing_node.effect, .wrap). */
    litryn_vector effects, wraps;
    litryn_publishing_wrap_sources object_wraps;
    /* The tab stop lists of its paragraph records (litryn_publishing_paragraph.tab_stops). */
    litryn_tab_table tab_lists;
    /* The lists its lines' dashes and its gradients name (litryn_line_value.dash,
     * litryn_gradient.stops). */
    litryn_stop_table stop_lists;
    /* The rare parts of graphics, frame paints and styled paints, which most do not write
     * (litryn_publishing_graphic.gradients, .line_part, .corner_part). */
    litryn_vector gradients, line_parts, corner_parts;
    litryn_vector line_ends; /* Tied lines (litryn_publishing_graphic.ends). */
    /* The last `field_count` values are records' fields (the view's `fields`). */
    size_t field_count;
    size_t identity_at[4], identity_length[4];
    /* \\document(hyphenate-exceptions:), canonical (hyphenate_exceptions), and where it is. */
    litryn_vector hyphenate_exceptions;
    litryn_authored_origin hyphenate_exceptions_origin;
    /* \\document(cmyk-profile:): the file, its digest and the option's value. */
    const char *cmyk_profile; /* Held in its names; "" without one. */
    unsigned char cmyk_profile_digest[32];
    litryn_authored_origin cmyk_profile_origin;     /* Title, author, description, keywords. */
    litryn_publishing_numbering document_numbering; /* \\document(numbering:), the default. */
    /* \\document's option list and each identity field's value, for the planner; the whole
     * declaration, for PDF/X-4's refusals. */
    litryn_authored_origin document_record, identity_origin[4], document_whole;
    /* \document's `header:` and `footer:` as an editor shows them. */
    litryn_publishing_margin_written document_margins[2];
    /* \document(baseline-grid:, baseline-grid-start:) and their values' origins, for the
     * planner (LANGUAGE §4). */
    litryn_quantity_length baseline_grid, baseline_grid_start;
    litryn_authored_origin baseline_grid_origin[2];
    const litryn_library_bank *libraries;
    /* The \\includes that took no file in (litryn_library_unread), their texts in its names. */
    litryn_vector unread;
    litryn_publishing_outside outside;
    litryn_publishing_occurrences layout; /* Owned copy of the sizing inputs. */
    /* The places in the graph's fixed declaration rows, in the order they end. A mutable
     * table such as warnings cannot appear here. */
    litryn_vector row_places; /* litryn_authored_origin * */
    litryn_u32 date;          /* \\document(date:), zero when not written. */
    bool spots_disputed;      /* As the view's. */
    bool layout_known;
    bool has_lua;    /* A command with a body, here or in a library. */
    uintptr_t table; /* Identity only, never followed. */
    size_t answers;
    /* The source's command declarations, read as data for value functions in fields; NULL when
     * they refuse (document evaluation reports that). */
    litryn_command_manifest *commands;
    size_t frames_close, graphics_close, single_story_count, source_frame_count,
        source_graphic_count, source_image_count;
    size_t layer_count;           /* Logical rows across all pages. */
    size_t generated_frame_count; /* One body frame per occurrence, before instances. */
    size_t grown_count; /* Auto-size frames, each its ordinal in litryn_publishing_frame.grown. */
    litryn_semantic_index semantics;
    litryn_authored_handle reading_order; /* Sequence of story names; null means default. */
    litryn_authored_handle configuration;
    litryn_authored_handle setup; /* litryn_publishing_setup. */
    /* `\\document(style: name)`: the root of text inheritance, a declared style (SIZE_MAX if
     * none). Its id is resolved with the styles, a library's qualified id included. */
    size_t document_style;
    const char *document_style_id;
    litryn_authored_origin document_style_origin;
    /* \\document(layers: [...], default-layer: ...): their names bottom first (`const char *`)
     * and the default's index; none declared without them (LANGUAGE §7). `layer_names` holds each
     * with its index (layer_name), sorted by name, which a name is found by. */
    litryn_vector document_layers, layer_names;
    size_t default_layer;
    /* \\document(non-printing: [...]): a flag (bool) a document layer, set for one whose content
     * lays out but is not painted in output, not tagged and no reference target; and its value's
     * bytes. */
    litryn_vector non_printing;
    litryn_authored_origin non_printing_origin, non_printing_binding;
    /* Each placement's document layers (`unsigned`, litryn_publishing_placement.first_layer). */
    litryn_vector placement_layers;
    /* \\document(binding: none | left | right, first-page: right | left): with a binding pages
     * have sides; and \\document's `margin:` as written, for each page's side. */
    unsigned binding;
    bool first_page_left;
    litryn_publishing_edges document_margin;
    /* \document(bleed:, slug:) as written (LANGUAGE §7) and \document(paper-color:) (§5). */
    litryn_publishing_edges document_bleed, document_slug;
    /* The width and height a designed page that names none takes: \document's paper, else A4
     * (LANGUAGE §7). */
    litryn_quantity_length document_width, document_height;
    bool paper_set;
    litryn_u32 paper_rgb;
    litryn_authored_origin paper_origin, slug_origin, paper_binding, slug_binding;
    const char *paper_name;
    /* \\document(footnote-rule:, footnote-space:) over the defaults (LANGUAGE "Notes"): what a
     * text owner writing neither part takes. */
    litryn_publishing_note_area document_notes;
};

/* The neutral parts: what a graphic writing none of them holds. */
static const litryn_publishing_gradients no_gradients;
static const litryn_publishing_line_part no_line_part;
static const litryn_publishing_corner_part no_corner_part;

/* A figure's picture, by where it is written (figure_images). */
typedef struct figure_site
{
    size_t start;
    litryn_authored_handle node;
} figure_site;

/* Where the document reads spot inks: a record that may be one's, or a \use, which reads its
 * library's. Where it stands is its start in its source entry, and in a book the root's child it is
 * in (sort_spots), else zero. */
typedef struct spot_site
{
    size_t root, start;
    litryn_u32 entry;
    litryn_authored_handle node; /* The record; null for a \use. */
    size_t use;                  /* The \use's place among the graph's. */
    litryn_u64 ink; /* The record's ink, by its digest; zero for none of the document's. */
} spot_site;

/* An object left out of a declared page's tree (LANGUAGE "Problems and their stand-ins"): where
 * it stood, for its mark. */
typedef struct left_out_place
{
    litryn_authored_handle object;
    size_t owner, parent; /* Its page's tree owner; the node holding it, SIZE_MAX for none. */
} left_out_place;

/* One header or footer a tree owner shows: its text's value and where that is written, the
 * placement waiting for its artwork, and which it is. */
typedef struct margin_text_use
{
    litryn_authored_handle value;
    litryn_authored_origin written;
    size_t placement;
    bool footer;
} margin_text_use;

/* The levels a page's header and footer inherit by: the document's, its paginate's, its own. */
#define LITRYN_MARGIN_TEXT_LEVELS 3u

/* A reading of a shared value during collection, in the order they happened: value `at` begun, or
 * with `fields` a record's fields added to the values (litryn_publish_go_back). */
typedef struct value_read
{
    size_t at;
    bool fields;
} value_read;

/* What the builds of one document hand on (publishing_left_out.c): what is left out of it, and what
 * reading its text gave, which does not hang on what is left out. */
typedef struct graph_builds
{
    litryn_allocator allocator;
    /* The document's authored result, which keeps note of what the builds ask of it
     * (authored_reads.h), and its nodes' number. */
    const litryn_authored_result *of;
    size_t count;
    const litryn_publishing_pictures *pictures; /* What Lua in its text made; NULL for none. */
    litryn_publishing_lua_values *lua;          /* What Lua gives its options; NULL for none. */
    /* What is left out (LANGUAGE "Problems and their stand-ins"), in the order found: the nodes,
     * each with its problem; and the files such a node named missing or differing from its pin
     * (litryn_publishing_dependency), once each, their texts held in `text`. */
    litryn_vector nodes, problems, missing;
    litryn_held_text text;
    /* Per authored node, nonzero where it is out, itself or with what holds it, and one more than
     * the problem whose node it is; NULL while nothing is out. */
    unsigned char *hidden;
    litryn_u32 *told;
    size_t statement; /* A book's root statement that held a problem's bytes last. */
    size_t noted;     /* How often something was left out, */
    size_t began;     /* and how often when this build began. */
    /* Each root child's text chunks, while no graph holds them, the changes by which they come
     * from the last graph's (text_change), text for text, the nodes the walks of every node read
     * (said_ref, said_next), and what those outside the texts' items say, hold and ask for;
     * `text_read` once they are made. `asked_changed`: the changes ask the host for something else.
     */
    litryn_vector text_chunks, text_changes, said;
    said_list outside;
    said_values said_outside;
    unsigned holds_outside;
    asked_list asked_outside;
    bool text_read, asked_changed;
    /* Every `\\lua` island but the root's first, whose refusals are its own problem
     * (litryn_publish_name_refusal); `islands_read` once they are sought. */
    litryn_vector islands;
    bool islands_read;
    /* The pictures in text the last build drew (drawn_picture), by their spellings, and whether
     * this one drew some spelled alike each on its own (litryn_publish_stands_for). */
    litryn_vector drawn;
    bool apart;
} graph_builds;

/* A part of the document read on its own (litryn_publish_unit): where it is written, and the one
 * it is read in. */
typedef struct graph_unit
{
    litryn_authored_origin at;
    const struct graph_unit *outer;
} graph_unit;

/* The preceding graph's chunks and answers, borrowed until build returns.
 * A recount of the same text has no changes. A different text must first
 * have proved every dependency of the old reading. */
typedef struct graph_basis
{
    const struct litryn_publishing *same; /* That graph, where it is of this very revision. */
    const struct litryn_driver_sequence *pages;
    const litryn_semantic_numbers *semantics;
    const litryn_publishing_text_chunks *texts;
    size_t count;
    litryn_authored_followed reading;
    const struct litryn_publishing *last;      /* Whose declarations can be taken, */
    const struct litryn_publishing_rows *rows; /* and those; NULL where none can. */
    bool verify;
} graph_basis;

/* What a graph is built of. */
typedef struct graph_source
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    const litryn_publishing_occurrences *occurrences;
    const litryn_library_bank *libraries;
    const litryn_library_book *book; /* NULL when no \\include could be without its file. */
    bool module;                     /* A library file, in which nothing stands in. */
    litryn_publishing_lua_values *lua;
    const litryn_publishing_pictures *pictures;
    const graph_basis *derive;
    litryn_publishing **give;
} graph_source;

/* What reading an object says of a style: the entry of its call that it reads, or one of these. */
#define STYLE_SEEN SIZE_MAX
#define STYLE_BEYOND_TEXT (SIZE_MAX - 1)

typedef struct style_fact
{
    size_t style, entry;
} style_fact;

typedef struct collector
{
    /* Every figure's picture, found by the one walk of all nodes (collect_names) and located once
     * the declarations are read. */
    litryn_vector figure_sites;
    /* Every record that may be a spot ink's (LANGUAGE §5), found by the same walk, and every \use
     * (spot_site). */
    litryn_vector spot_sites;
    /* Every shape written in text or as a figure's picture (LANGUAGE §5, §8), and every call of
     * a `returns: visual` command, found by the same walk and drawn as an unnamed artwork
     * (drawn_pictures). */
    litryn_vector drawn_sites;
    /* Every other call by a simple name (use_site), found by the same walk: a use of an artwork
     * written in text with inputs among them, drawn as an unnamed artwork holding it (text_uses).
     */
    litryn_vector use_sites;
    /* The Content arguments given to artwork uses. They are forwarded
     * into a story at a use, so nesting checks also cover their bytes. */
    litryn_vector use_bodies;
    /* A Lua visual's spelling that placed an artwork (`doc.place`), kept until that use's inputs
     * are read with its artwork known (use_inputs), and each such use (generated_use). */
    litryn_vector fragments, generated_uses;
    /* Lua-valued calls of another kind than a number's read so far, each answer's spelling
     * parsed once among the `fragments` (spelled_read). */
    litryn_vector spelled_reads;
    /* Every text element writing paragraph properties among its own options, found by the same
     * walk and read once the values resolve (element_site, element_paragraphs). */
    litryn_vector element_sites;
    /* The style reads (LANGUAGE §6): per style, from style_offsets[style] in style_marks, a
     * byte for each option of a document style's own call that some use applies, and in
     * style_seen whether any use reaches it, itself or through a style built on it (style_applies,
     * style_warnings). */
    litryn_vector style_offsets, style_marks, style_seen;
    litryn_vector objects;   /* The graph's `object_read`, in order (style_warnings). */
    litryn_vector rows_read; /* The oracle's: the declarations' rows as read (row_unit). */
    /* What the inputs of the artworks' instances are bound to; while an instance is read,
     * `given_reads` holds where it read a value its use gave (given_read), so a refusal there
     * stands at that value. */
    litryn_vector bound, given_reads;
    /* Each object left out of a declared page's tree, where it stood (left_out_place), whose
     * box the page marks (LANGUAGE "Problems and their stand-ins"). */
    litryn_vector left_out_places;
    /* What each group and use measured so far occupies (exact_box), and per node one more than its
     * place there, zero for one not measured (child_extent). */
    litryn_vector extents, extent_of;
    /* Problems whose stand-in leaves nothing out (litryn_publishing_problem), in the order found:
     * listed after those left out. */
    litryn_vector standing;
    /* Each `\\command` that cannot be declared as written (litryn_command_refusal). */
    litryn_vector commands_refused;
    /* The files a face standing in names missing or differing from its pin
     * (litryn_publishing_dependency), once each: listed after the left-out ones'. */
    litryn_vector missing;
    litryn_vector value_reads; /* value_read. */
    litryn_vector *asked; /* What is being read asks for by name (litryn_u64); NULL: not noted. */
    litryn_vector settings_asked; /* And what \document's settings did. */
    litryn_result asked_status;   /* Of noting it. */

    /* What every page producer starts from: the language defaults, with \\document's (LANGUAGE
     * §4 rule 6), its decorations, and whether it named the paper. */
    litryn_publishing_sequence producer_defaults;
    /* The document's `size`, `width`, `height` and `margin` as written; null for none. */
    litryn_authored_handle document_room[4];
    litryn_authored_handle document_decorations;
    /* `\\document`'s `header:` and `footer:`, in that order. */
    litryn_authored_handle document_margin_texts[2];
    litryn_authored_handle paper_value; /* \\document(paper-color:), null without one. */
    /* \\document(footnote-rule:, footnote-space:), null without them: read once the shared values
     * are known. */
    litryn_authored_handle document_note_rule, document_note_space;
    /* \\document(baseline-grid:, baseline-grid-start:), null without them: read likewise. */
    litryn_authored_handle document_grid[2];
    /* \\document(style:), what the document's style builds on; null without one. */
    litryn_authored_handle document_base;
    bool module;   /* A library file: located files wait for the document using it. */
    bool stood_in; /* The refusal at `stood_at` was left out. */
    /* What is refused in something left out since it was read need be no problem without it: this
     * build ends, for the next to find the rest. */
    bool ended;
    litryn_publishing_effect leaf_effect; /* The leaf being read, until its node exists. */
    litryn_publishing *model;
    litryn_publishing_report report;
    litryn_flow_budget budget;
    const litryn_publishing_occurrences *occurrences;
    /* Lua-valued calls (LANGUAGE §9): the caller's table, NULL where no Lua may run. */
    litryn_publishing_lua_values *lua;
    /* What Lua in text made, drawn after what source wrote (generated_pictures); NULL for none. */
    const litryn_publishing_pictures *pictures;
    /* What the text chunks are derived from (litryn_publishing_build_values); NULL: made whole. */
    const graph_basis *derive;
    graph_builds
        *builds; /* The graph is built as if what is left out were not written (omitted). */
    /* The unit being read, innermost; NULL for none. A refusal in it whose problem was left out
     * (`stood_in`, `stood_at`) goes up to the unit holding that, which is read again. */
    const graph_unit *unit;
    litryn_authored_origin stood_at;

    /* From here to `libraries`: what a reading sets as it goes, which litryn_publish_go_back puts
     * back. */
    const struct spelled_frame *spelling; /* The spelling being read, innermost; NULL for none. */
    litryn_authored_origin lua_miss;      /* The first Lua-valued call with no value. */
    /* The next tree owner's `header:` and `footer:` at each level, the document's, its paginate's
     * and its own (null where unwritten), then cleared. */
    litryn_authored_handle margin_texts[LITRYN_MARGIN_TEXT_LEVELS][2];

    struct
    {
        bool active;
        const char *artwork; /* Held in the graph's names. */
        litryn_quantity_length at[2];
        litryn_authored_handle call;
    } spread_use;

    size_t spreads;
    size_t unnamed_frames;    /* Frames holding their own text without an id: `@frameN`. */
    size_t drawings;          /* Groups drawn in text that hold text: `@drawingN`. */
    size_t unnamed_paginates; /* Paginates without an id: `@paginateN`. */
    size_t unnamed_pages;     /* Pages without an id: `@pageN`. */

    /* The page of a spread being read: the edges it shares with another, and in a paginate's
     * text the spread's call, which the text skips. */
    struct
    {
        bool active;
        unsigned char spine;
        litryn_authored_handle call;
    } spread_page;

    /* The page whose body is being read, for `area:`; invalid in an artwork. */
    struct
    {
        bool valid, sided; /* sided: its margins depend on a side not known yet. */
        bool sided_bleed;  /* Its bleed does. */
        litryn_quantity_length width, height, bleed[4], margins[4];
    } box;

    /* `scope` is the instance whose names are being read, SIZE_MAX outside every artwork.
     * `own_ids` while an element's own id is read, which no input gives. `hidden` counts the hidden
     * values made for given values (`#N`). `bound_read` is the input whose name was read last, with
     * where. */
    size_t scope, hidden, bound_read;
    litryn_authored_origin bound_read_at;
    /* While a Lua-placed use's inputs are read in its spelling (generated_use_inputs): the
     * document whose `\\let` values its names find, whose written lists are read there. */
    const litryn_authored_result *home_authored;
    const litryn_source *home_source;
    litryn_source_id home_id;
    const litryn_authored_result *authored;
    size_t declared_pages; /* Source page declarations collected so far. */
    /* The body being collected: objects take their page from containment alone. */
    size_t tree_owner, tree_parent;
    litryn_authored_handle decorations; /* The next tree owner's `decorations:`, or null. */
    litryn_authored_handle inherited_decorations; /* For the next tree owner, then cleared. */
    unsigned tree_depth;
    litryn_publishing_owner_kind tree_kind;
    const char *tree_page;
    unsigned tree_number;
    /* `extent_depth` artworks are open in an artwork's measured extent (artwork_naturals). */
    unsigned extent_depth;
    /* An extent is all that is shown, its lines and their labels too, once every group has its
     * arrangement and its fit, which it then reads and doesn't make again. */
    bool extent_shown;
    size_t shape_depth;    /* Operands being collected. */
    litryn_u64 shape_work; /* What the shape being resolved may still spend on booleans. */
    size_t names_read;     /* Shared values the last quantity read, for its refusal. */
    size_t first_name;     /* The first of them. */
    size_t calls_open;     /* Value function calls in progress, one in another's arguments. */
    /* Reads of Lua-valued calls so far, directly or through a value; while a call's arguments
     * bind, where the first of them read one. */
    size_t lua_reads;
    litryn_authored_origin lua_argument;
    /* The record fields being read where they are written, innermost first (record_field_value),
     * so a field that reads itself is a cycle, not a recursion without end. */
    const struct field_read *field_reads;
    /* The next tree owner paints its paginate's decorations as its own: a page written in a
     * paginate's text on other paper, whose decorations' `area:` boxes are its own (`first:`
     * never applies to it). */
    bool borrowed_decorations;

    /* A spread being read (LANGUAGE §7): its own children are an artwork its pages each use,
     * shifted by where the page stands in it; `skip_pages` while that artwork is read. */
    bool skip_pages;
    bool spread_free; /* A page of a free spread takes `x` and `y`. */
    bool own_ids;
    bool lua_missed; /* A Lua-valued call has no value: the first such. */
    bool lua_argument_set;
    /* Once collection ends, name lookups in these tables are hashed (see `cfind`). */
    bool indexing;
    /* A Lua visual's spelling is being read (tree_visual): it holds built-in visuals only. */
    bool generating;
    /* A shape written in text is being drawn (drawn_pictures): its `anchor`, `align` and `span`
     * place it in its text, which typography reads; the graph reads past them. */
    bool drawn_text;
    /* A picture written in text or as a figure's is being drawn (draw_site): a group's or an
     * image's `alt`, `anchor`, `align` and `span` are typography's, and its `x` and `y` its nudge
     * there, so the graph reads past them and draws it at its artwork's origin. */
    bool drawn_picture;
    /* An artwork's use written in text is being read (use_inputs): it wraps nothing. */
    bool use_in_text;
    bool setup;      /* The root's one `\\lua` chunk was read. */
    size_t includes; /* The `\\include` calls at the root so far that took a file in. */
    size_t unread;   /* Where the next that took none is looked for first (graph.unread). */
    /* Composition spliced a used library's artworks in (litryn_publishing_use.artworks). */
    size_t libraries;

    struct id_index
    {
        size_t *slots; /* Row + 1; zero is empty. */
        size_t capacity, indexed;
    } ids[11];
} collector;

/* Every table's number, and room for what a reading sets besides (publishing_tables.c). */
#define LITRYN_PUBLISH_TABLES 101u
#define LITRYN_PUBLISH_READING_BYTES 1024u

/* Where a graph's tables and its reading stood before a unit was read. */
typedef struct graph_mark
{
    size_t rows[LITRYN_PUBLISH_TABLES];
    unsigned char reading[LITRYN_PUBLISH_READING_BYTES];
    litryn_authored_origin origin; /* The report's. */
    size_t field_count, grown_count, copy_count, text_uses;
    bool spots_disputed;
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id id;
    litryn_u64 revision;
} graph_mark;

/* The values of Lua-valued calls (publishing.h): every key is held in `keys`, its first `command`
 * bytes naming its command, an entry's `answer` is PENDING until its miss is answered, `missed`
 * while that stands among `misses`, and `slots` hash the entries (row + 1, zero empty). The builds
 * of one document are a reading (litryn_publish_lua_read): `taken` is the last one that took an
 * entry, `stopped` holds the entries that met a limit and were told in it, no more calls of whose
 * commands are taken, and `limits` the refusals of those that met one and are not told yet. */
enum
{
    LUA_PENDING = 0x100
};

typedef struct lua_entry
{
    size_t key, length, command;
    litryn_u64 hash, taken;
    unsigned answer;
    bool missed;
    litryn_quantity value;
    size_t text, text_length;             /* A visual's spelling in `texts`. */
    struct litryn_content_value *content; /* A recorded text call, never a graph value. */
    litryn_publishing_lua_error error;
} lua_entry;

struct litryn_publishing_lua_values
{
    litryn_allocator allocator;
    litryn_vector keys, entries, misses, texts;
    litryn_vector stopped, limits;
    litryn_u64 reading;
    uintptr_t last_graph;    /* Compared only while that graph is held. */
    litryn_held_names names; /* Its misses' library and command names, held once. */
    size_t answered;         /* Entries with an answer, */
    size_t waiting;          /* and misses waiting for one. */
    size_t *slots;
    size_t capacity;
    bool stand_ins; /* Misses warn NEEDS_TRUST instead of refusing the graph. */
    bool record, frozen;
};

/* A Lua-valued call's answer of another kind than a number's (LANGUAGE §9 "Results"), read once
 * per build: its entry in the caller's table, the fragment among the collector's `fragments`
 * holding its spelling, and the value written there. */
typedef struct spelled_read
{
    size_t entry, fragment;
    litryn_authored_handle value;
    bool stand_in; /* Lua has not given it yet. */
} spelled_read;

/* What reading under a spelling's own Source replaces, restored after it. */
typedef struct spelled_frame
{
    const litryn_authored_result *authored, *association;
    const litryn_source *source;
    litryn_source_id id;
    litryn_u64 revision;
    size_t warnings;
    const struct spelled_frame *outer;
} spelled_frame;

struct field_read
{
    litryn_authored_handle field;
    const struct field_read *outer;
};

/* The line parts a box's stroke takes (LANGUAGE §5): a rectangle's, an ellipse's, a boolean's
 * and a frame's; a line and a path take arrowheads besides. */
enum
{
    BOX_LINE = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_DASH | LITRYN_LINE_CAP |
        LITRYN_LINE_JOIN | LITRYN_LINE_ALIGN,
    STYLE_LINE = BOX_LINE | LITRYN_LINE_START | LITRYN_LINE_END /* Whatever it is a style of. */
};

/* The named papers `size:` takes (LANGUAGE §7), exact, in reduced fractions of an inch: a
 * millimetre is 5/127 inch, so 210mm is 1050/127. A paginate's paper is numbered from 1 in this
 * order; the editor reads the names and sizes from this table. */
static const struct named_paper
{
    const char *name;
    unsigned long long w, wd, h, hd;
} named_papers[] = {{"a3", 1485, 127, 2100, 127}, {"a4", 1050, 127, 1485, 127},
                    {"a5", 740, 127, 1050, 127},  {"a6", 525, 127, 740, 127},
                    {"b5", 880, 127, 1250, 127},  {"letter", 17, 2, 11, 1},
                    {"legal", 17, 2, 14, 1},      {"tabloid", 11, 1, 17, 1}};

#define NAMED_PAPERS (sizeof(named_papers) / sizeof(*named_papers))

/* `break-before:`'s words by litryn_publishing_paragraph.break_before, and `hyphenate-across:`'s
 * by its hyphenate_across (LANGUAGE §6); the editor names both from these tables. */
static const char *const paragraph_break_names[] = {"none", "column", "frame",
                                                    "page", "left",   "right"};
static const char *const hyphenate_across_names[] = {"true", "false", "spread"};
#define PARAGRAPH_BREAKS (sizeof(paragraph_break_names) / sizeof(*paragraph_break_names))
#define HYPHENATE_ACROSS_VALUES (sizeof(hyphenate_across_names) / sizeof(*hyphenate_across_names))

/* A style's properties are its own options, flat, and the registry class of each
 * name selects the owner that reads it: text here and in typography, paragraph here, composition
 * in the composition reader. */
/* A style's paragraph properties by field: the registry and this table name the same fields. */
static const char *const style_paragraph_names[] = {"leading",
                                                    "space-before",
                                                    "space-after",
                                                    "break-before",
                                                    "keep-with-next",
                                                    "orphans",
                                                    "widows",
                                                    "start-indent",
                                                    "tab-size",
                                                    "tab-stops",
                                                    "drop-cap",
                                                    "drop-cap-letters",
                                                    "drop-cap-style",
                                                    "first-indent",
                                                    "end-indent",
                                                    "split",
                                                    "split-gutter",
                                                    "span",
                                                    "first-line-style",
                                                    "baseline-grid-align",
                                                    "marker",
                                                    "marker-gap",
                                                    "hyphenate-min-word",
                                                    "hyphenate-min-before",
                                                    "hyphenate-min-after",
                                                    "hyphenate-limit",
                                                    "hyphenate-capitalized",
                                                    "hyphenate-zone",
                                                    "keep-together",
                                                    "indent-next",
                                                    "balance-lines",
                                                    "hyphenate-across"};

/* The object class's options (litryn_property_name), which a library's style_object reads. */
#define LITRYN_STYLE_OBJECT_OPTIONS 14u

/* Which litryn_publishing_object_part an object's option `name` is; PARTS for another. */
static const char *const object_parts[LITRYN_PUBLISHING_OBJECT_PARTS] = {
    "inset",  "gutter",  "columns",  "overprint",  "opacity",    "blend",
    "shadow", "glow",    "feather",  "wrap",       "wrap-gap",   "wrap-side",
    "route",  "turn-at", "label-at", "label-side", "label-style"};

/* `corner:` (LANGUAGE §5, §12): one length for every corner, or a record of the corners it
 * names, written in place or named with \\let, merging by part with zero; anything else is
 * located (problem 3070). `value` is the whole value as written here. */
static const char *const corner_names[4] = {"top-left", "top-right", "bottom-right", "bottom-left"};

/* An image's options; its subject is its file. The first 13 are a page image's; a figure's picture
 * takes its anchor, align, span and alt too. */
static const char *const image_options[] = {
    "*file", "x",        "y",         "width", "height", "layer", "sha256", "pdf-page", "pdf-box",
    "wrap",  "wrap-gap", "wrap-side", "style", "id",     "alt",   "anchor", "align",    "span"};

/* The effect a node with none of its own reads: the identity map, no clip, mask or paint scope,
 * x and y zero but not written (as group_effect leaves them). `unset_effect` is the same before a
 * node's map is derived (node_matrix), as a leaf's options leave it when it has none: a node whose
 * options give exactly that keeps no row (effect_store). Static storage, so their padding is
 * zero; an effect whose padding differs only costs a row. */
#define ZERO_LENGTH \
    { \
        .absolute = {0, 1, false}, .em = {0, 1, false} \
    }
static const litryn_publishing_effect neutral_effect = {
    .translate = {ZERO_LENGTH, ZERO_LENGTH},
    .clip = SIZE_MAX,
    .clip_id = "",
    .mask = SIZE_MAX,
    .mask_id = "",
    .matrix = {.a = LITRYN_AFFINE_ONE, .d = LITRYN_AFFINE_ONE}};
static const litryn_publishing_effect unset_effect = {.translate = {ZERO_LENGTH, ZERO_LENGTH},
                                                      .clip = SIZE_MAX,
                                                      .clip_id = "",
                                                      .mask = SIZE_MAX,
                                                      .mask_id = ""};
/* A group's with none of its options: the same, with the content-align and gap it reads only when
 * it fits or arranges (and a group that does has a row of its own). */
static const litryn_publishing_effect unset_group_effect = {.translate = {ZERO_LENGTH, ZERO_LENGTH},
                                                            .clip = SIZE_MAX,
                                                            .clip_id = "",
                                                            .mask = SIZE_MAX,
                                                            .mask_id = "",
                                                            .content_align = 4,
                                                            .gap = ZERO_LENGTH};
#undef ZERO_LENGTH

/* A use a Lua visual's spelling placed (`doc.place`): its placement, the fragment its call stands
 * in (collector `fragments`), read under `id`, and that call. */
typedef struct generated_use
{
    size_t placement, fragment;
    litryn_authored_handle call;
    litryn_source_id id;
} generated_use;

typedef struct generated_marks
{
    size_t nodes, graphics, images, shapes, value_bindings, warnings, placements;
} generated_marks;

/* An axis-aligned rectangle of exact Lengths; `any` is false while it holds nothing. */
typedef struct exact_box
{
    litryn_quantity lo[2], hi[2];
    bool any;
} exact_box;

typedef struct comment_scan
{
    bool previous, found;
} comment_scan;

/* One option a new frame copies from the tail as written (Extend): `, name: value`, the value's
 * whitespace runs one space (none beside brackets and, compact, beside `,` and `:`), quoted text
 * kept. A comment in it, or a value in another file of the book, refuses. */
typedef struct copied_value
{
    litryn_vector *out;
    bool compact, space, quoted, escaped;
    char last;
} copied_value;

/* A positive decimal number of points, at most four digits on each side of its point, as
 * ten-thousandths of a point, exactly; it is written as given, with `pt`. */
/* A points word's spelling with its unit, `9999.9999pt` at the longest, NUL-ended. */
#define POINTS_BYTES sizeof("9999.9999pt")

void litryn_publish_parts_held(const litryn_publishing *m, const litryn_publishing_graphic *g,
                               litryn_publishing_parts *out);

litryn_result litryn_publish_part_row(litryn_vector *rows, const void *part, const void *neutral,
                                      size_t bytes, bool all, size_t *row);

litryn_result litryn_publish_part_rows(litryn_publishing *m, const litryn_publishing_parts *parts,
                                       litryn_publishing_graphic *g);

int litryn_publish_layer_name_order(const void *a, const void *b);

size_t litryn_publish_document_layer(const litryn_publishing *m, const char *named);

int litryn_publish_inch_spelling(char *out, size_t size, const char *prefix, bool negative,
                                 unsigned long long numerator, unsigned long long denominator);

void litryn_publish_inherit_paragraph(litryn_publishing_paragraph *resolved,
                                      const litryn_publishing_paragraph *declared);

litryn_result litryn_publish_whole(collector *c, litryn_authored_handle h,
                                   litryn_authored_origin *out);

litryn_result litryn_publish_refuse_at(collector *c, litryn_publishing_outcome outcome,
                                       litryn_authored_handle h, litryn_publishing_hint hint);

litryn_result litryn_publish_lowering_issue_at(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_kind(collector *c, litryn_authored_handle h,
                                  litryn_authored_kind expected, litryn_authored_node_info *out);

/* A walk of what a body of parts holds (litryn_command_holds_parts), directly or in a paragraph
 * there, in the order it is written; what is left out is met too, a paragraph whole. It begins with
 * `body` alone set. */
typedef struct body_parts
{
    litryn_authored_handle body, part, paragraph; /* `part`: the one met, null after the last. */
    size_t child, item, items;
    bool begun, left_out; /* `left_out`: one met so far is. */
} body_parts;

litryn_result litryn_publish_next_part(collector *c, body_parts *parts);

/* A list option's value as a list (litryn_authored_list_read): a sequence as litryn_publish_kind
 * reads it, or one item written without brackets, which its reader then admits. */
litryn_result litryn_publish_list(collector *c, litryn_authored_handle h,
                                  litryn_authored_list *out);

litryn_result litryn_publish_held_join(litryn_publishing *m, const char *const *parts, size_t count,
                                       const char **out);

litryn_result litryn_publish_held_numbered(litryn_publishing *m, const char *prefix, size_t n,
                                           const char **out);

litryn_result litryn_publish_held_segments(collector *c, litryn_authored_name n, size_t count,
                                           const char **out);

litryn_result litryn_publish_library_declared(collector *c, litryn_authored_handle h,
                                              const char **out);

litryn_result litryn_publish_library_declares(const litryn_publishing *p, litryn_authored_origin at,
                                              const char *spelled, bool *out);

litryn_result litryn_publish_bound_word(collector *c, litryn_authored_handle h, const char **out,
                                        bool *found);

litryn_result litryn_publish_name(collector *c, litryn_authored_handle h, const char **out);

litryn_result litryn_publish_symbol(collector *c, litryn_authored_handle h, const char **out);

litryn_result litryn_publish_qualified_symbol(collector *c, litryn_authored_handle h,
                                              const char **out);

litryn_result litryn_publish_qualified_call(collector *c, litryn_authored_handle h,
                                            const char **out, bool *qualified);

litryn_result litryn_publish_paragraph_style_name(collector *c, litryn_authored_handle h,
                                                  const char **into);

litryn_result litryn_publish_binding_value(collector *c, litryn_authored_entry e,
                                           litryn_authored_entry_kind expected,
                                           litryn_authored_handle *out);

litryn_result litryn_publish_declaration_origins(collector *c, litryn_authored_handle h,
                                                 litryn_authored_origin *record,
                                                 litryn_authored_origin *declaration);

litryn_result litryn_publish_declaration_body(collector *c, litryn_authored_handle h,
                                              litryn_authored_handle *body);

litryn_result litryn_publish_fields(collector *c, litryn_authored_handle h,
                                    const char *const *names, size_t count, size_t required,
                                    litryn_authored_handle *values);

bool litryn_publish_first_line_admits(const litryn_publishing_style *styles, size_t count,
                                      size_t at);

litryn_result litryn_publish_call_value(const litryn_publishing *graph, const litryn_source *source,
                                        litryn_source_id id, const litryn_authored_result *authored,
                                        litryn_authored_handle invocation,
                                        const litryn_quantity_names *names,
                                        litryn_flow_budget *budget, bool visual,
                                        litryn_command_value_report *out);

/* The call at `here`, evaluated to `r`, refused for its command's signature (LANGUAGE §9
 * "Refusals"): for an option the command does not declare at that option, else at the call. */
litryn_result litryn_publish_call_refused(collector *c, const litryn_command_value_report *r,
                                          litryn_authored_origin here);

litryn_result litryn_publish_argument_name(void *user, litryn_authored_handle symbol,
                                           litryn_quantity_outcome *outcome, litryn_quantity *value,
                                           bool *contextual);

litryn_result litryn_publish_argument_call(void *user, litryn_authored_handle invocation,
                                           litryn_quantity_outcome *outcome, litryn_quantity *value,
                                           bool *contextual);

/* A document's reading of the values begins (NULL reads none). */
void litryn_publish_lua_read(litryn_publishing_lua_values *t);
/* The refusal at `at` of a call that met a limit is told: no more calls of its command are taken in
 * this reading. */
litryn_result litryn_publish_lua_stop(litryn_publishing_lua_values *t, litryn_authored_origin at);

litryn_result litryn_publish_lua_lookup(collector *c, litryn_authored_handle invocation,
                                        litryn_authored_origin here, litryn_command_binding *bound,
                                        litryn_publishing_lua_miss shape, size_t *found);

void litryn_publish_spelled_enter(collector *c, size_t fragment, spelled_frame *held);

void litryn_publish_spelled_home(collector *c, spelled_frame *inner);

void litryn_publish_spelled_inner(collector *c, const spelled_frame *inner);

litryn_result litryn_publish_spelled_leave(collector *c, const spelled_frame *held,
                                           litryn_result read, litryn_authored_origin at);

litryn_result litryn_publish_lua_spelled(collector *c, litryn_authored_handle h, size_t *fragment,
                                         litryn_authored_handle *value, bool *stand_in);

litryn_result litryn_publish_collector_call(void *user, litryn_authored_handle invocation,
                                            litryn_quantity_outcome *outcome,
                                            litryn_quantity *value, bool *contextual);

size_t litryn_publish_value_read(const collector *c, size_t at);

bool litryn_publish_value_out(const collector *c, size_t at);
size_t litryn_publish_value_called(collector *c, const char *spelled, size_t length);

size_t litryn_publish_record_prefix(collector *c, const char *spelled);

litryn_result litryn_publish_collector_name(void *user, litryn_authored_handle symbol_node,
                                            litryn_quantity_outcome *outcome,
                                            litryn_quantity *value, bool *contextual);

litryn_result litryn_publish_named_refusal(collector *c, const litryn_quantity_evaluation *q);

litryn_result litryn_publish_value_bound(collector *c, const litryn_quantity_evaluation *q);

litryn_result litryn_publish_paper_paint(bool set, litryn_u32 paper_rgb, const char *spelled,
                                         litryn_u32 *rgb, litryn_ink *ink, bool *found);

litryn_result litryn_publish_collector_color(void *user, litryn_authored_handle symbol_node,
                                             litryn_u32 *rgb, litryn_ink *ink, bool *found);

const litryn_spot_ink *litryn_publish_spot_of(const litryn_publishing *m, litryn_u64 digest);

litryn_result litryn_publish_spot_add(litryn_publishing *m, const litryn_spot_ink *ink,
                                      bool *disputed);

const litryn_spot_ink *litryn_publish_collector_spot(void *user, litryn_u64 digest);

litryn_result litryn_publish_held_gradient(litryn_stop_table *into, const litryn_stop_table *from,
                                           litryn_gradient *g);

litryn_result litryn_publish_held_line(litryn_stop_table *into, const litryn_stop_table *from,
                                       litryn_line_value *l);

litryn_result litryn_publish_dash_of_library(const litryn_publishing *graph, const char *id,
                                             const char *field, litryn_flow_budget *budget,
                                             litryn_stop_table *stops, litryn_line_value *line,
                                             bool *valid);

litryn_result litryn_publish_library_field_dash(const litryn_publishing *graph, const char *spelled,
                                                litryn_flow_budget *budget,
                                                litryn_stop_table *stops, litryn_line_value *line,
                                                bool *valid, size_t *owner_at);

litryn_result litryn_publish_line_field(collector *c, litryn_authored_handle h, unsigned accepted,
                                        litryn_line_value *line, litryn_line_evaluation *e);

litryn_result litryn_publish_gradient_field(collector *c, litryn_authored_handle h,
                                            litryn_gradient *g, litryn_color_evaluation *out);

litryn_result litryn_publish_color_field(collector *c, litryn_authored_handle h,
                                         litryn_color_evaluation *out);

litryn_result litryn_publish_color_required(collector *c, litryn_authored_handle h,
                                            litryn_color_evaluation *out);

litryn_result litryn_publish_evaluate_field(collector *c, litryn_authored_handle h,
                                            litryn_quantity_evaluation *q);

litryn_result litryn_publish_quantity(collector *c, litryn_authored_handle h, litryn_quantity *out);

litryn_result litryn_publish_relative_quantity(collector *c, litryn_authored_handle h,
                                               litryn_quantity *out);

litryn_result litryn_publish_not_length(collector *c, const litryn_quantity *q);

litryn_result litryn_publish_integer(collector *c, litryn_authored_handle h, unsigned max,
                                     unsigned *out);

litryn_result litryn_publish_flag(collector *c, litryn_authored_handle h, bool *out);

litryn_result litryn_publish_length(collector *c, litryn_authored_handle h,
                                    litryn_quantity_length *out);

litryn_result litryn_publish_tab_stops(collector *c, litryn_authored_handle h,
                                       litryn_publishing_paragraph *out);

litryn_result litryn_publish_signed_length(collector *c, litryn_authored_handle h,
                                           litryn_quantity_length *out);

litryn_result litryn_publish_ratio_value(collector *c, litryn_authored_handle h,
                                         litryn_quantity_rational *out);

bool litryn_publish_rational_within(litryn_quantity_rational value, litryn_u64 low_n,
                                    litryn_u64 low_d, litryn_u64 high_n, litryn_u64 high_d);

litryn_result litryn_publish_field_binding(collector *c, litryn_authored_handle h,
                                           const char *field, litryn_authored_origin *value,
                                           litryn_authored_origin *binding);

bool litryn_publish_fits(litryn_quantity_length extent, litryn_quantity_length before,
                         litryn_quantity_length after, litryn_quantity_length gutter,
                         unsigned columns);

litryn_quantity_length litryn_publish_gutter(void);

bool litryn_publish_difference(litryn_quantity_length a, litryn_quantity_length b,
                               litryn_quantity_length *out);

bool litryn_publish_geometry(const litryn_publishing_frame *f);

/* Whether a page's left and right margins decide the box `kind`: its side then does, where they are
 * written by inside and outside. */
static inline bool litryn_publish_area_in_margins(unsigned char kind)
{
    return kind >= LITRYN_PUBLISHING_AREA_MARGINS;
}

/* Whether the box `kind` of the page being read comes with its side, which page order gives. */
bool litryn_publish_area_sided(const collector *c, unsigned char kind);

bool litryn_publish_area_rect(unsigned char kind, litryn_quantity_length width,
                              litryn_quantity_length height, const litryn_quantity_length bleed[4],
                              const litryn_quantity_length margins[4],
                              litryn_quantity_length out[4]);

/* A leaf's row is without a box that comes with the side: *sided then, and nothing in `lengths`. */
void litryn_publish_area_apart(const collector *c, unsigned char kind, bool *sided,
                               litryn_quantity_length lengths[4]);

/* The box `area` names, in `out`; of one that comes with the page's side, the right page's. */
litryn_result litryn_publish_area_geometry(collector *c, litryn_authored_handle area,
                                           const litryn_authored_handle placed[4],
                                           unsigned char *kind, litryn_quantity_length out[4]);

/* The name of a shape, a picture, a group or an artwork's use (LANGUAGE §5), "" without one. */
litryn_result litryn_publish_object_name(collector *c, litryn_authored_handle subject,
                                         const char **out);

litryn_result litryn_publish_frame_id(collector *c, litryn_authored_handle subject,
                                      const char **out);

/* Where an object's styles give it its options (litryn_publish_object_style): its own `style:`'s
 * row, SIZE_MAX for none, and per option the `for:` style the option's search found, SIZE_MAX for
 * none; the values each chain sets of a record merging by name lie under the object's
 * (litryn_publish_object_layers). */
typedef struct litryn_publish_object_stack
{
    size_t own;
    size_t chosen[64];
    litryn_u64 own_written; /* Bit k: option k is the object's own. */
    unsigned char wraps;    /* LITRYN_PUBLISHING_STYLED_WRAP and the like: what they give of it. */
} litryn_publish_object_stack;

/* One value under an object's option: a document style's `value`, or a library style's row
 * `library` (its paint_box or object, as that library read it), else SIZE_MAX. */
typedef struct litryn_publish_layer
{
    litryn_authored_handle value;
    size_t library;
} litryn_publish_layer;

litryn_result litryn_publish_frame_paint(collector *c, litryn_authored_handle h,
                                         const litryn_authored_handle given[3], unsigned accepted,
                                         const size_t library[3],
                                         const litryn_publish_object_stack *stack, size_t stroke,
                                         size_t node, size_t *out, bool *merged);

litryn_result litryn_publish_column_rule(collector *c, litryn_authored_handle value, size_t node,
                                         size_t *out);

void litryn_publish_outline_of(const litryn_publishing_frame *f,
                               litryn_publishing_outline_fields *o);

void litryn_publish_outline_to(const litryn_publishing_outline_fields *o,
                               litryn_publishing_frame *f);

litryn_result litryn_publish_vertical_align(collector *c, litryn_authored_handle value, bool shaped,
                                            unsigned char *out, litryn_authored_origin *spelled);
litryn_result litryn_publish_furniture_record(collector *c, litryn_authored_handle h,
                                              litryn_publishing_story *story,
                                              litryn_publishing_furniture *out);

bool litryn_publish_geometry_name(const char *command);

bool litryn_publish_boolean_name(const char *command, litryn_path_combine_kind *kind);

litryn_result litryn_publish_call_name_origin(collector *c, litryn_authored_handle h,
                                              litryn_authored_origin *out);

litryn_result litryn_publish_boolean_row(collector *c, litryn_publishing_shape *row,
                                         litryn_authored_handle body,
                                         litryn_authored_origin spelled, size_t *out);

litryn_result litryn_publish_outline_row(collector *c, litryn_authored_handle h, size_t parent,
                                         const char *id, size_t *out);

litryn_result litryn_publish_bound_kind(collector *c, const char *as, litryn_authored_origin at,
                                        bool words, unsigned char *kind, bool *whole);

litryn_result litryn_publish_bind_value(collector *c, litryn_authored_handle h, const char **as);

litryn_result litryn_publish_bound_equal(collector *c, const char *a, const char *b, bool *out);

bool litryn_publish_input_takes(unsigned char input, unsigned char given, bool whole);

litryn_result litryn_publish_string_hold(litryn_publishing *m, const void *bytes, size_t length,
                                         size_t *out);

litryn_result litryn_publish_bound_string(collector *c, const char *as, size_t *out);

litryn_result litryn_publish_artwork_declaration(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_label_separator(collector *c, litryn_authored_handle value,
                                             litryn_authored_origin spelled, const char **out);

litryn_result litryn_publish_numbering_value(collector *c, litryn_authored_handle h,
                                             litryn_publishing_numbering *out);

litryn_result litryn_publish_page_text(collector *c);
void litryn_publish_page_chunks_destroy(litryn_publishing *p);

litryn_result litryn_publish_page_record(collector *c, litryn_authored_handle h,
                                         const litryn_publishing_sequence *flow, size_t index);

litryn_result litryn_publish_page(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_paper(collector *c, litryn_authored_handle size,
                                   litryn_authored_handle width, litryn_authored_handle height,
                                   litryn_quantity_length *w, litryn_quantity_length *h,
                                   litryn_authored_origin *spelled);

litryn_result litryn_publish_insets(collector *c, litryn_authored_handle h,
                                    litryn_publishing_edges *out, litryn_authored_origin origins[4],
                                    bool *record);

/* Written edges as an option writes them, with its NUL: one length for four sides alike, else the
 * record of those `set`, each in the typed unit `asked`, or `unit` for a derived one
 * (litryn_form_length). Room for `size` bytes. */
litryn_result litryn_publish_edges_text(const litryn_publishing_edges *edges, unsigned asked,
                                        unsigned unit, char *out, size_t size);

/* A frame's or a paragraph box's `inset:`: one length for every edge, or a record of some, written
 * in place or named with `\let` (LANGUAGE §3). `origins`, where each edge's length is written. */
litryn_result litryn_publish_box_inset(collector *c, litryn_authored_handle h,
                                       litryn_publishing_edges *out,
                                       litryn_authored_origin origins[4]);
/* A frame's inset, its own `written` over what its styles give under it, `library` the row of the
 * library style whose value it takes in place of one written (SIZE_MAX none), `option` its place
 * among the options `stack` was read for: the lengths in a box's order, those given written over
 * `insets`, where its own edges are spelled, and `whole` its own value. */
litryn_result litryn_publish_frame_inset(collector *c, litryn_authored_handle written,
                                         size_t library, const litryn_publish_object_stack *stack,
                                         size_t option, litryn_quantity_length insets[4],
                                         litryn_authored_origin values[4],
                                         litryn_authored_origin *whole);

void litryn_publish_margins_for(const litryn_publishing_edges *const *levels, size_t count,
                                unsigned side, litryn_quantity_length width,
                                litryn_quantity_length height, litryn_quantity_length out[4]);

void litryn_publish_edges_for(const litryn_publishing_edges *const *levels, size_t count,
                              unsigned side, litryn_quantity_length fallback,
                              litryn_quantity_length out[4]);

bool litryn_publish_sequence_body(const litryn_publishing_sequence *t,
                                  litryn_quantity_length *width, litryn_quantity_length *height);

litryn_publishing_sequence litryn_publish_sequence_defaults(void);

litryn_result litryn_publish_sequence_declaration(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_text_wrapper(collector *c, litryn_publishing_story *s);

litryn_result litryn_publish_text_style_option(collector *c, litryn_authored_handle h,
                                               const char *option, litryn_authored_handle value,
                                               litryn_publishing_story *s);

litryn_publishing_note_area litryn_publish_note_defaults(void);

void litryn_publish_note_area_over(litryn_publishing_note_area *under,
                                   const litryn_publishing_note_area *over);

litryn_publishing_note_area litryn_publish_note_area_of(const litryn_publishing *m,
                                                        const litryn_publishing_note_area *own);

litryn_result litryn_publish_note_area_field(collector *c, litryn_authored_handle rule,
                                             litryn_authored_handle space,
                                             litryn_publishing_note_area *out);
litryn_result litryn_publish_baseline_grid(collector *c, bool start, litryn_authored_handle value);

litryn_result litryn_publish_story(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_paragraph_style(collector *c, const litryn_authored_handle *values,
                                             litryn_publishing_style *style);

litryn_result litryn_publish_option_key(collector *c, litryn_authored_handle binding,
                                        const char **out);

litryn_result litryn_publish_style_row(collector *c, litryn_authored_handle h, bool document,
                                       litryn_authored_handle document_base);

litryn_result litryn_publish_named_style(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_style_at(collector *c, litryn_authored_handle h,
                                      litryn_authored_origin *at);

litryn_result litryn_publish_path_options(collector *c, litryn_authored_handle h,
                                          const litryn_authored_handle v[5],
                                          litryn_publishing_frame *f);

bool litryn_publish_object_property(const char *name);

bool litryn_publish_wrap_family(const char *key);

litryn_result litryn_publish_object_style(collector *c, litryn_authored_handle h,
                                          const char *command, const char *const *names,
                                          size_t count, size_t style_slot,
                                          litryn_authored_handle *v, litryn_u64 *styled,
                                          size_t library[3], size_t *objects,
                                          litryn_publish_object_stack *stack);

/* The values under option `name` (k of the names litryn_publish_object_style read) as `stack`
 * found them, farthest first, into `out` (litryn_publish_layer): every style of each chain setting
 * it, a `for:` style's under the object's own `style:`'s, and those under the value the object
 * takes, so a record merges by name with each (LANGUAGE "Records and lines"). */
litryn_result litryn_publish_object_layers(collector *c, const litryn_publish_object_stack *stack,
                                           size_t k, const char *name, litryn_vector *out);

litryn_result litryn_publish_unstyle_graphic(collector *c, litryn_publishing_graphic *g);

/* An object's stroke and corner (options `stroke` and `corner` of those `stack` was found for,
 * SIZE_MAX for one it does not take) over the values its styles give under them
 * (litryn_publish_object_layers): each written out and merged by name with the one under it
 * (LANGUAGE "Records and lines"), the object's own as read into `g` and `parts` last; *merged when
 * any lay under. */
litryn_result litryn_publish_paint_under(collector *c, const litryn_publish_object_stack *stack,
                                         size_t stroke, size_t corner, unsigned accepted, bool line,
                                         bool box, litryn_publishing_graphic *g,
                                         litryn_publishing_parts *parts, bool *merged);

litryn_result litryn_publish_library_paint(collector *c, litryn_authored_handle h,
                                           const size_t library[3], unsigned accepted, bool box,
                                           litryn_publishing_graphic *g,
                                           litryn_publishing_parts *parts);

litryn_result litryn_publish_frame(collector *c, litryn_authored_handle h, size_t *style);

bool litryn_publish_drawn_name(const char *command);

litryn_result litryn_publish_graphic_geometry(const litryn_publishing_graphic *g);

litryn_result litryn_publish_none_value(collector *c, litryn_authored_handle h, bool *out);

litryn_result litryn_publish_overprint_field(collector *c, litryn_authored_handle h, bool line,
                                             unsigned char *out);

litryn_result litryn_publish_paint_value(collector *c, litryn_authored_handle h, bool *painted,
                                         unsigned rgb[3], litryn_ink *ink,
                                         litryn_gradient *gradient, bool *written);

litryn_result litryn_publish_path_body(collector *c, litryn_authored_handle body,
                                       litryn_authored_origin spelled,
                                       const litryn_quantity_length offset[2], size_t *first,
                                       size_t *count);

unsigned litryn_publish_stroke_ends_part(const litryn_publishing *m,
                                         const litryn_publishing_graphic *g,
                                         const litryn_line_value *l, bool outlined);

litryn_result litryn_publish_named_record(collector *c, litryn_authored_handle h,
                                          litryn_authored_handle *out);

litryn_result litryn_publish_shape_paint(collector *c, litryn_authored_handle fill,
                                         litryn_authored_handle stroke, unsigned accepted,
                                         bool line, bool box, litryn_publishing_graphic *g,
                                         litryn_publishing_parts *parts);

litryn_result litryn_publish_corner_field(collector *c, litryn_authored_handle h,
                                          litryn_publishing_corner_part *g);

litryn_result litryn_publish_wrap_kind(collector *c, litryn_authored_handle wrap, bool admitted,
                                       unsigned char *out);

litryn_result litryn_publish_wrap_parts(collector *c, litryn_authored_handle gap,
                                        litryn_authored_handle side, litryn_publishing_wrap *out);

litryn_result litryn_publish_styled_wrap_options(
    collector *c, litryn_authored_handle h, litryn_authored_handle wrap, litryn_authored_handle gap,
    litryn_authored_handle side, const size_t objects[3], bool admitted,
    const litryn_publish_object_stack *stack, size_t gap_at, litryn_publishing_wrap *out);

/* A line's `route:`, into *elbow, and `turn-at:`, where each is given (LANGUAGE "Lines with right
 * angles"). */
litryn_result litryn_publish_line_route(collector *c, litryn_authored_handle route,
                                        litryn_authored_handle turn, bool *elbow,
                                        litryn_quantity_length *turn_at);

/* What a `\\line` in braces is (LANGUAGE "Labels on lines"): its text `body`, null for none, and
 * the style it is set in, the line's own `label-style:` at `style`, else a style's of `named`, ""
 * for neither. */
typedef struct litryn_publish_label
{
    litryn_authored_handle body, style;
    const char *named;
} litryn_publish_label;

/* A frame of no size at its tree's origin, whose node is the next one. */
litryn_publishing_frame litryn_publish_unplaced_frame(const collector *c);

/* The story `body` that stands in one frame alone, its own (LANGUAGE §5), routed through it once
 * litryn_publish_frame_text adds it. */
litryn_publishing_story litryn_publish_frame_story(const litryn_publishing_frame *f,
                                                   litryn_authored_handle body);

litryn_result litryn_publish_frame_text(collector *c, litryn_publishing_frame *f,
                                        litryn_publishing_story *s);

/* Reads the label's text, the story's body, and its style as the line `h` writes them. */
litryn_result litryn_publish_label_text(collector *c, litryn_authored_handle h,
                                        const litryn_publish_label *label,
                                        litryn_publishing_story *s);

/* Whether a wrap of the object being read reaches text: on a page or in an artwork, not in a group
 * drawn in its line or in a figure. */
bool litryn_publish_wrap_reaches(const collector *c);

litryn_result litryn_publish_graphic(collector *c, litryn_authored_handle h, const char *command,
                                     size_t outline, size_t *style, litryn_publish_label *label);

litryn_result litryn_publish_resource_identity(collector *c, litryn_authored_handle h,
                                               unsigned char digest[32]);

litryn_result litryn_publish_merge_library_fields(collector *c);

litryn_result litryn_publish_use_declaration(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_clip_value(collector *c, litryn_authored_handle h, size_t *row,
                                        const char **id);

litryn_result litryn_publish_image(collector *c, litryn_authored_handle h, size_t *style);

litryn_result litryn_publish_field_origin(collector *c, litryn_authored_handle h, const char *field,
                                          litryn_authored_origin *out);

litryn_result litryn_publish_field_value(collector *c, litryn_authored_handle h, const char *field,
                                         litryn_authored_handle *out);

litryn_result litryn_publish_node_layer(collector *c, litryn_authored_handle h, unsigned *out);

const litryn_publishing_effect *litryn_publish_effect_of(const litryn_publishing *m,
                                                         const litryn_publishing_node *n);

const litryn_publishing_wrap *litryn_publish_wrap_of(const litryn_publishing *m,
                                                     const litryn_publishing_node *n);

litryn_result litryn_publish_wrap_row(litryn_publishing *m, const litryn_publishing_wrap *w,
                                      size_t *row);

litryn_publishing_effect *litryn_publish_effect_mut(litryn_publishing *m, size_t at);

litryn_result litryn_publish_effect_own(litryn_publishing *m, size_t at,
                                        litryn_publishing_effect **out);

litryn_result litryn_publish_wrap_store(litryn_publishing *m, size_t at,
                                        const litryn_publishing_wrap *w);

const char *litryn_publish_litryn_publishing_blend_name(unsigned blend);

litryn_result litryn_publish_leaf_effect(collector *c, litryn_authored_handle h);

litryn_result
litryn_publish_style_object(collector *c, litryn_authored_handle h,
                            const litryn_authored_handle object[LITRYN_STYLE_OBJECT_OPTIONS],
                            litryn_authored_handle overprint, litryn_authored_handle inset,
                            litryn_publishing_style *s);
/* A line's `label-at:` and `label-side:`, each where it is given, into *out. */
litryn_result litryn_publish_label_place(collector *c, litryn_authored_handle at,
                                         litryn_authored_handle side,
                                         litryn_publishing_label_place *out);

size_t litryn_publish_outline_value(const litryn_publishing *m, const char *name);

generated_marks litryn_publish_generated_mark(const litryn_publishing *m);

litryn_result litryn_publish_generated_rows(collector *c, generated_marks from,
                                            litryn_authored_origin call);

litryn_result litryn_publish_visual_entry(collector *c, const char *name,
                                          litryn_command_manifest_entry *entry, bool *visual);

litryn_result litryn_publish_tree_child(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_tree_owner(collector *c, litryn_publishing_owner owner, const char *id,
                                        unsigned number, litryn_authored_handle body);

litryn_result litryn_publish_frame_trivia(litryn_parser_cursor *cursor);

size_t litryn_publish_find_prefix(const litryn_vector *v, const char *spelled, size_t length);

size_t litryn_publish_cfind(collector *c, const litryn_vector *v, const char *id);

void litryn_publish_drop_rows(collector *c, litryn_vector *v, size_t from);
/* A copy of `rows` in order, the caller's; empty after a failure. */
litryn_result litryn_publish_sorted(const litryn_vector *rows,
                                    int (*order)(const void *, const void *), litryn_vector *out);

bool litryn_publish_furniture_geometry(const litryn_publishing_furniture *item);

size_t litryn_publish_page_index(const litryn_publishing *, const char *id);
bool litryn_publish_decoration_on(const litryn_publishing_node *row,
                                  const litryn_publishing_page *page, unsigned occurrence);

litryn_result litryn_publish_text_places(collector *c);

litryn_result litryn_publish_anchor_wraps(collector *c);

/* A contiguous range of a flow's occurrences of the same break kind.
 * Offset in the flow is zero-based. */
typedef struct occurrence_range
{
    size_t page;
    unsigned offset, count;
    unsigned char opening;
} occurrence_range;

occurrence_range litryn_publish_occurrence_range(const litryn_publishing *model,
                                                 const litryn_publishing_sequence *flow,
                                                 size_t index);

/* An existing generated occurrence, one-based, in resolved page order. */
size_t litryn_publish_occurrence_page(const litryn_publishing *model, size_t sequence,
                                      unsigned occurrence);

litryn_result litryn_publish_written_page(litryn_publishing *, litryn_publishing_page *,
                                          const litryn_publishing_paper *);
/* Each declared page has the paper of its own number. */
void litryn_publish_bind_papers(litryn_publishing *);
litryn_result litryn_publish_prepare_papers(litryn_publishing *);
unsigned char litryn_publish_page_side(const litryn_publishing *, size_t page);
litryn_result litryn_publish_bind_paper(litryn_publishing *, litryn_publishing_page *,
                                        size_t written);
litryn_result litryn_publish_expand_pages(collector *c);
/* The frames and the stories the graph numbers, the copies of repeated texts among them. */
size_t litryn_publish_frame_count(const litryn_publishing *);
size_t litryn_publish_story_count(const litryn_publishing *);
/* A view of `base`, which it borrows whole: the caller sets what it has of its own. */
litryn_result litryn_publish_view(litryn_allocator, const litryn_publishing *base,
                                  litryn_publishing **out);
/* Of a text's view: a frame of its flow, the text's number of a frame of the graph it is of (the
 * number itself elsewhere), and its own rows freed. */
litryn_publishing_frame_view litryn_publish_text_frame(const litryn_publishing *, size_t own);
size_t litryn_publish_own_frame(const litryn_publishing *, size_t frame);
void litryn_publish_text_view_free(litryn_publishing *view);
litryn_result litryn_publish_page_layout(collector *c);
litryn_result litryn_publish_columns_add(litryn_publishing *p, const litryn_publishing_frame *f,
                                         size_t *out);
litryn_result litryn_publish_placed_columns(litryn_publishing *p);
/* Longest interval starting at first with one repeating selector cycle.
 * An event belongs to that page alone. SIZE_MAX means no event follows. */
size_t litryn_publish_page_cycle(const litryn_publishing *model,
                                 const litryn_publishing_page_run *run, size_t first, size_t event);
litryn_result litryn_publish_page_instances(collector *c);
litryn_result litryn_publish_layers(collector *c);

litryn_result litryn_publish_instance_rows(collector *c);

litryn_result litryn_publish_page_reference(collector *c, const char *id, size_t *page,
                                            size_t *sequence);

bool litryn_publish_in_artwork(const litryn_publishing *m, size_t row);

size_t litryn_publish_shape_named(const litryn_publishing *m, const char *id);

size_t litryn_publish_artwork_named(const litryn_publishing *m, const char *id);
/* The declared artwork `p` shows: the one it names, or a header's or footer's own. */
size_t litryn_publish_placed_artwork(const litryn_publishing *m,
                                     const litryn_publishing_placement *p);

size_t litryn_publish_declared_artwork(const litryn_publishing *m, size_t owner);

litryn_result litryn_publish_signed_units(litryn_quantity_length value, int64_t *out);

litryn_result litryn_publish_fixed_ratio(litryn_quantity_rational value, int64_t *out);

litryn_result litryn_publish_resolve_shapes(collector *c);

litryn_result litryn_publish_object_wraps(collector *c);

litryn_result litryn_publish_frame_shapes(collector *c);

bool litryn_publish_artwork_reaches(const litryn_publishing *m, size_t from, size_t target,
                                    unsigned depth);

litryn_result litryn_publish_exact_step(litryn_quantity a, litryn_quantity b,
                                        litryn_authored_operator op, litryn_quantity *out);

litryn_result litryn_publish_exact_less(litryn_quantity a, litryn_quantity b, bool *out);

/* One column's exact width of a frame with these lengths, a sequence's body given as one with no
 * insets. */
litryn_result
litryn_publish_lengths_column(const litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS],
                              unsigned columns, litryn_quantity *out);
/* `grow:` (LANGUAGE "Auto-size frames"), value `grow` of frame `h`: `down` or `up`, only on a
 * rectangular one with no `area`; NONE where it is not written. */
litryn_result litryn_publish_grow_option(collector *c, litryn_authored_handle h,
                                         litryn_authored_handle grow, bool rectangular,
                                         litryn_publishing_frame_fit *out);
/* The sizes frame `f` being read omits (f->fit `wide` and `grow`), its x, y and insets read: each
 * the extent sizing measured, else provisional. */
litryn_result litryn_publish_fit_frame(collector *c, litryn_publishing_frame *f);

litryn_result litryn_publish_leaf_extent(collector *c, const litryn_publishing_node *nodes,
                                         size_t k, exact_box *out);

litryn_result litryn_publish_object_center(const litryn_publishing *m,
                                           const litryn_publishing_node *n,
                                           const litryn_publishing_effect *group,
                                           litryn_quantity_length center[2]);

litryn_result litryn_publish_use_scales(collector *c);

litryn_result litryn_publish_artwork_naturals(collector *c);

/* What a line tied to object `k` meets: its outline, a run (its first and its count, two size_t)
 * of `points`, in the coordinates that *map takes to its page's or artwork's. What a group and a
 * use show has its box for an outline, a group with a box that one. With `margin` the outline is
 * where its stroke ends, but for the *margin left to add; NULL for the outline alone. No run is
 * added where nothing of a known size shows. */
litryn_result litryn_publish_object_outline(collector *c, litryn_publishing_node *nodes, size_t k,
                                            int64_t *margin, litryn_vector *points,
                                            litryn_vector *runs, litryn_affine *map);
/* A length of so many Q31.32 units. */
litryn_result litryn_publish_units_length(int64_t units, litryn_quantity *out);

/* A named object of a page's tree or an artwork's, `space` the names it is one of: those of the
 * document's elements (SIZE_MAX), an artwork's own, a drawing in text among them, or, counted past
 * the artworks, those of one visual made by Lua. */
typedef struct object_name
{
    const char *id;
    size_t space, node;
} object_name;

/* The space node `i`'s name is in. */
size_t litryn_publish_name_space(const litryn_publishing *, size_t i);
/* Every named object, by its space, name and place, into `out` (of object_name, initialised). */
litryn_result litryn_publish_object_names(const litryn_publishing *, litryn_vector *out);
/* The place of the first of `count` such rows named `id` in `space`, SIZE_MAX for none. */
size_t litryn_publish_object_named(const object_name *, size_t count, size_t space, const char *id);

/* Every tied line's start and end (LANGUAGE "Lines between objects"), once every node has its
 * map: from object to object as they stand, in the line's own coordinates. */
litryn_result litryn_publish_line_ends(collector *c);

/* The nine places of a box an option names, by row from its top left, and which `word` names: 9 for
 * none. */
static inline const char *litryn_publish_place_word(unsigned place)
{
    static const char *const words[9] = {"top-left",    "top",    "top-right",
                                         "left",        "center", "right",
                                         "bottom-left", "bottom", "bottom-right"};
    return words[place];
}

static inline unsigned litryn_publish_place_named(const char *word)
{
    unsigned place = 0;
    while (place < 9 && strcmp(litryn_publish_place_word(place), word) != 0)
    {
        ++place;
    }
    return place;
}

/* The `to:` of `line`, tied to the object at node `object` by its start, that ends it at `place`,
 * in the coordinates of what node `space` holds (SIZE_MAX: its tree's own). Of `line` the start's
 * point and the route are read. LIMIT where the object shows nothing. */
litryn_result litryn_publish_line_run(const litryn_publishing *, size_t object,
                                      const litryn_publishing_line_ends *line, size_t space,
                                      const int64_t place[2], int64_t run[2]);
/* What child `k` of a group occupies in its coordinates, where the group's arrangement put it:
 * left, top, right and bottom in layout units, or nothing. */
litryn_result litryn_publish_child_box(collector *c, litryn_publishing_node *nodes, size_t k,
                                       int64_t box[4], bool *any);
litryn_result litryn_publish_group_outline(collector *c, litryn_publishing_node *nodes, size_t i);

litryn_result litryn_publish_node_matrix(collector *c, litryn_publishing_node *nodes, size_t i);

litryn_result litryn_publish_draw_site(collector *c, litryn_authored_handle site, bool called,
                                       bool in_text, size_t *at);

litryn_result litryn_publish_composed_picture(collector *c, litryn_authored_handle h, bool group,
                                              bool *out);
/* Whether `h`, drawn as a picture in text, is one yet without what of it is out: a group or an
 * image by an option that composes it, a use of an artwork (`used`) by what it gives. */
litryn_result litryn_publish_still_picture(collector *c, litryn_authored_handle h, bool used,
                                           bool *out);
/* The node looked at behind node `i`, for which something was left out since `noted`
 * (graph_builds.noted): the next one, but behind a picture in text that is none without it. What
 * that holds stands in the text in its place then, and is read from there. */
litryn_result litryn_publish_behind(collector *c, size_t noted, size_t i, size_t *out);

litryn_result litryn_publish_drawn_pictures(collector *c);

litryn_result litryn_publish_text_input_use(collector *c, litryn_authored_handle h, bool *out,
                                            bool *text);

bool litryn_publish_in_repeated(const collector *c, litryn_authored_origin at);

litryn_result litryn_publish_draw_use(collector *c, litryn_authored_handle h, bool in_text);

litryn_result litryn_publish_text_uses(collector *c);

litryn_result litryn_publish_inline_masks(collector *c);
/* Draws each header and footer the tree owners read (`margin_text_uses`) as an unnamed
 * artwork, one for each text however many pages show it. */
litryn_result litryn_publish_margin_texts(collector *c);
/* A `header:` or `footer:` value as written (null for none), for an editor. */
litryn_result litryn_publish_margin_written(collector *c, litryn_authored_handle value, bool footer,
                                            litryn_publishing_margin_written *out);

size_t litryn_publish_owner_scope(const collector *c, size_t owner);

litryn_result litryn_publish_use_inputs(collector *c, size_t p);

litryn_result litryn_publish_use_instance(collector *c, size_t p, size_t from, size_t values_from);

litryn_result litryn_publish_generated_use_inputs(collector *c, size_t p, generated_use use);

litryn_result litryn_publish_group_areas(collector *c);

litryn_result litryn_publish_area_rows(collector *c, size_t p);

litryn_result litryn_publish_decoration_layer(collector *c, size_t p);

litryn_result litryn_publish_bind_owners(litryn_publishing *m);

bool litryn_publish_resource_pixels(const litryn_publishing_resource *row);

bool litryn_publish_resource_drawing(const litryn_publishing_resource *row);

bool litryn_publish_stroke_reach(const litryn_publishing *m, const litryn_publishing_graphic *g,
                                 int64_t *reach);

litryn_result litryn_publish_shade_rows(collector *c);

litryn_result litryn_publish_warn(collector *c, litryn_publishing_warning_kind kind,
                                  litryn_authored_origin origin);

void litryn_publish_sort_warnings(litryn_publishing *m);

bool litryn_publish_length_before(litryn_quantity_length a, litryn_quantity_length b);

litryn_quantity_length litryn_publish_length_sum(litryn_quantity_length a, litryn_quantity_length b,
                                                 bool subtract, bool *ok);

litryn_result litryn_publish_style_mark_room(collector *c);

litryn_result litryn_publish_style_applies(collector *c, size_t at, unsigned classes,
                                           const char *const *only, const char *const *names,
                                           size_t count, bool *any);

litryn_result litryn_publish_off_page_warnings(collector *c);
litryn_result litryn_publish_collect_warnings(collector *c);

litryn_result litryn_publish_finish_graph(collector *c);

const struct litryn_value_row *litryn_publish_value_word(const collector *c, size_t at);

litryn_result litryn_publish_command_choices(collector *c);

litryn_result litryn_publish_value_declaration(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_value_resolve(collector *c, size_t at);

litryn_result litryn_publish_record_fields(collector *c, size_t at);

litryn_result litryn_publish_value_named(collector *c, const char *spelled, size_t *out);

litryn_result litryn_publish_element_paragraphs(collector *c);
/* The element `node`'s, by which they are ordered; NULL for none. */
const element_paragraph *litryn_publish_element_paragraph_of(const litryn_publishing *p,
                                                             litryn_authored_handle node);

litryn_result litryn_publish_figure_site(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_collect_names(collector *c);

/* Whether `argument` of an element of form `core` is a paragraph property or a paint of its box,
 * which litryn_publish_collect_names notes the element for. */
litryn_result litryn_publish_element_option(collector *c, litryn_authored_core_form core,
                                            litryn_authored_handle argument, bool *out);

/* The name of the option `binding`, "" where it is longer than any property's or qualified. It is
 * asked of every option in a text, so the graph does not hold it. */
litryn_result litryn_publish_property_named(collector *c, litryn_authored_handle binding,
                                            char name[LITRYN_PROPERTY_NAME_ROOM]);
litryn_result litryn_publish_asked_init(asked_list *list, litryn_allocator allocator);
void litryn_publish_asked_destroy(asked_list *list);
asked_values litryn_publish_asked_of(const asked_list *list);
bool litryn_publish_asked_equal(const asked_values *a, const asked_values *b);
/* The value of the option `binding`, which `n` is of, where that names what the host has
 * (`font-family`, `math-font` or `language`), appended to `to`; nothing for another, and for a
 * value the option does not take. */
litryn_result litryn_publish_asks(collector *c, litryn_authored_handle binding,
                                  const litryn_authored_node_info *n, asked_list *to);
/* The graph's lists of what is asked for, made from what its texts' chunks and the options outside
 * them ask. */
litryn_result litryn_publish_asked_lists(collector *c);
/* What node `h`, `n`, of native form `form`, holds itself (LITRYN_PUBLISHING_HOLDS_). */
litryn_result litryn_publish_node_holds(collector *c, litryn_authored_handle h,
                                        const litryn_authored_node_info *n,
                                        litryn_authored_core_form form, unsigned *out);
/* What the document asks its host for (litryn_publishing_view.families), left out or not, once
 * rows are found by name. */
litryn_result litryn_publish_asked(collector *c);

void litryn_publish_drop_outline_uses(collector *c);

litryn_result litryn_publish_library_list(const litryn_publishing *graph, const char *id,
                                          litryn_publishing_argument *out);

litryn_result litryn_publish_library_field_list(const litryn_publishing *graph, const char *id,
                                                const char *field, litryn_publishing_argument *out);

litryn_result litryn_publish_image_file(collector *c, litryn_authored_handle file,
                                        litryn_authored_handle pin, litryn_authored_origin located,
                                        unsigned page, unsigned box, unsigned char digest[32],
                                        size_t *row);

/* What a group in text or a figure only places in its box (`placed`): nothing, one `\\image`, one
 * declared artwork by its name alone, or one holding text, with inputs or none (`use`), whose text
 * its own placement shows. Any other is drawn whole (litryn_publish_composed_picture). */
typedef struct litryn_publish_placed_picture
{
    bool placed;
    litryn_authored_handle image, use;
} litryn_publish_placed_picture;

litryn_result litryn_publish_group_picture(collector *c, litryn_authored_handle h,
                                           litryn_publish_placed_picture *out);

litryn_result litryn_publish_picture_construct(const litryn_authored_result *authored,
                                               litryn_authored_handle *out);

litryn_result litryn_publish_generated_pictures(collector *c, bool images);

litryn_result litryn_publish_figure_images(collector *c);

litryn_result litryn_publish_font_file(collector *c, litryn_publishing_font *row,
                                       const unsigned char pin[32], litryn_authored_origin origin);

litryn_result litryn_publish_font_row_add(collector *c, const litryn_publishing_font *row);

litryn_result litryn_publish_font_declaration(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_simple_name(collector *c, litryn_authored_handle h, const char **out,
                                         bool *simple);

/* The built-in command a call written at `at` names, from its bytes alone: the graph holds no name
 * for it. NULL for another's. */
litryn_result litryn_publish_built_in(collector *c, litryn_authored_origin at,
                                      const litryn_built_in_command **out);

litryn_result litryn_publish_root_content(collector *c, litryn_authored_handle h,
                                          const litryn_authored_node_info *n);

litryn_result litryn_publish_root_configuration(collector *c);

litryn_result litryn_publish_build_semantics(collector *c);

void litryn_publish_spine_bleed(unsigned char spine, litryn_quantity_length bleed[4]);

litryn_result litryn_publish_spread_in(collector *c, litryn_authored_handle h,
                                       const litryn_publishing_sequence *flow, size_t index);

litryn_result litryn_publish_spread_declaration(collector *c, litryn_authored_handle h);

litryn_result litryn_publish_included_refusal(collector *c, litryn_authored_handle h,
                                              litryn_publishing_hint hint);

/* Whether the document or a library it uses declares a command whose body is Lua; `numbers`: one
 * that returns a number, length, percentage or angle. */
bool litryn_publish_lua_declared(const litryn_publishing *m, bool numbers);
litryn_result litryn_publish_lua_text_calls(collector *c);

/* The tables of a graph being collected, each empty (publishing_tables.c), and what lets go of
 * them: the graph's with it, its collector's at the build's end. */
litryn_result litryn_publish_tables_init(collector *c, bool kept);
/* The exact placement inputs live with the graph. Their storage stays
 * owned by the graph after a failed copy. */
litryn_result litryn_publish_inputs_keep(litryn_publishing *p, const graph_source *from,
                                         size_t *visited);
void litryn_publish_inputs_drop(litryn_publishing *p);
/* The graph's own copy of what a book says took no file in, NULL for no book; and whether it is the
 * one the graph has, wherever an edit has moved it. */
litryn_result litryn_publish_unread_keep(litryn_publishing *p, const litryn_library_book *book);
bool litryn_publish_unread_same(const litryn_publishing *p, const litryn_library_book *book);
/* A graph consumes an offered owner only after its complete reading,
 * changed text chunks and every recorded location agree. The absence of
 * a result leaves the prepared chunks in b for the ordinary collection. */
litryn_result litryn_publish_take(const graph_source *from, graph_builds *b,
                                  litryn_publishing_report *out);
/* Both a full reading and an edit use this collector, declaration ends,
 * semantic index and accounting. */
void litryn_publish_reader(collector *out, litryn_publishing *p, const graph_source *from,
                           graph_builds *b);
litryn_result litryn_publish_closes(collector *c);
litryn_result litryn_publish_index(collector *c);
void litryn_publish_charges(const collector *c, bool kept, litryn_publishing_report *out);
/* Record the locations that are present. All addressed rows now have
 * fixed storage until graph destruction. A failure leaves the list of
 * them owned by the graph. */
litryn_result litryn_publish_locations(litryn_publishing *p, size_t *visited);
/* First check every location without changing the graph. Only after every
 * borrower has finished may the owner apply the same move. Those before
 * the first change are passed at once. Warnings drawn
 * from the semantic index are dropped and made with the new index. */
bool litryn_publish_positions(litryn_publishing *graph, const litryn_authored_followed *followed,
                              bool apply, size_t *visited);
/* The carried graph against a fresh build of the same text, including
 * every declared table length and position, names and the semantic index. */
bool litryn_publish_same_rows(litryn_publishing *graph, const litryn_publishing *cold);
void litryn_publish_tables_destroy(litryn_publishing *m);
void litryn_publish_collector_destroy(collector *c);
/* Where the tables and the reading stand, and everything put back to where they stood: rows added
 * since are dropped, and shared values read since are unread. Rows from before are as the reading
 * left them. */
void litryn_publish_mark(collector *c, graph_mark *out);
void litryn_publish_go_back(collector *c, const graph_mark *to);

/* The declarations as chunks of the driver (publishing_rows.c). All of the root's `count`
 * statements that are styles, then those that add pages, texts and artworks, into the tables:
 * taken from the last graph's (`derive->rows`) where what they hang on stands. */
typedef struct litryn_publishing_rows litryn_publishing_rows;
litryn_result litryn_publish_declaration_rows(collector *c, litryn_authored_handle root,
                                              size_t count);
/* The oracle's, of a graph just finished: each row a declaration added, taken from its table as the
 * next graph would, is the row that was read. So a member a later stage fills that its table's
 * list leaves out is refused (graph_table.later). */
litryn_result litryn_publish_rows_stand(collector *c);
/* Whether `p`'s declarations may be taken by the graph after it. */
bool litryn_publish_rows_follow(const litryn_publishing *p);
/* `p` stands over an edit: the declarations edited, whose rows say where things were. */
litryn_result litryn_publish_rows_edited(litryn_publishing *p,
                                         const litryn_authored_followed *followed);
void litryn_publish_rows_destroy(litryn_publishing_rows *rows);
/* The declaration being read asks for the value of this name, or for the styles. */
void litryn_publish_asks_value(collector *c, const char *id, size_t length);
void litryn_publish_asks_styles(collector *c);
/* An object reads entry `entry` of style `at`'s own call; or the style itself (STYLE_SEEN), or
 * gives it a part that is no text's (STYLE_BEYOND_TEXT). */
litryn_result litryn_publish_style_fact(collector *c, size_t at, size_t entry);
/* What the facts from `from` on say, marked. */
void litryn_publish_style_facts(collector *c, size_t from);
/* Whether `command` is read here as a declaration; and one read, and a style. */
bool litryn_publish_declares(const char *command);
litryn_result litryn_publish_declaration(collector *c, litryn_authored_handle h);
litryn_result litryn_publish_style_statement(collector *c, litryn_authored_handle h);

/* The builds of a document (publishing_left_out.c), with what Lua in its text made and gives its
 * options, NULL for none: what is left out of it, nothing at first. */
litryn_result litryn_publish_builds_init(graph_builds *b, litryn_allocator allocator,
                                         const litryn_authored_result *authored,
                                         const litryn_publishing_pictures *pictures,
                                         litryn_publishing_lua_values *lua);
void litryn_publish_builds_destroy(graph_builds *b);
/* Leaves out what syntax found not written, whose problems it names itself. */
litryn_result litryn_publish_leave_out_unwritten(collector *c);
/* Leaves out what the refusal `r` stands on (LANGUAGE "Problems and their stand-ins"), its problem
 * noted, and `*unit` it: null where nothing stands in for it. */
litryn_result litryn_publish_leave_out(graph_builds *b, litryn_publishing_report *r,
                                       litryn_authored_handle *unit);
/* The build's refusal named as the problem it is: at a nested `\\lua` where it stands on one. */
litryn_result litryn_publish_name_refusal(collector *c);
/* Whether the picture in text at `at` stands for every one spelled like it, as `key`
 * (litryn_publish_draw_site). Not where the last build drew another one first that is none any more
 * without what was wrong with it: the same is wrong with each of the others, which are read on
 * their own so that one build finds it in all. */
litryn_result litryn_publish_stands_for(collector *c, const char *key, litryn_authored_origin at,
                                        bool *out);
/* Keeps what graph `m`, which is built again, drew for that. */
litryn_result litryn_publish_keep_drawn(graph_builds *b, const litryn_publishing *m);
/* The graph's problems, what each left out and its mark on the page (litryn_publishing_problem). */
litryn_result litryn_publish_keep_left_out(collector *c);
/* Lists `problem`, whose stand-in leaves nothing out, unless it is there already. */
litryn_result litryn_publish_stands(collector *c, const litryn_publishing_problem *problem);
/* What a problem with the file `d` is about (litryn_publishing_problem.about), held in `text`. */
litryn_result litryn_publish_about(litryn_held_text *text, const litryn_publishing_dependency *d,
                                   const char **out);

/* Reads a part of the document: `h`, or where `h` is null what `i` tells `read`. */
typedef litryn_result graph_reader(collector *c, litryn_authored_handle h, size_t i);
/* `read` of what is written at `at`, on its own: a refusal leaves its problem out and everything is
 * put back to where the unit began, which is then read again without it; or the unit holding what
 * was left out is. So one stage of a build finds every problem a reading of the rest meets, in the
 * order it is read. */
litryn_result litryn_publish_unit(collector *c, litryn_authored_origin at, graph_reader *read,
                                  litryn_authored_handle h, size_t i);
/* The same of node `h` where it is written. */
litryn_result litryn_publish_node_unit(collector *c, graph_reader *read, litryn_authored_handle h,
                                       size_t i);
/* What the check of a row read before gave (`r`): a refusal's problem is left out, unless it is
 * already, and the next row is looked at. The row keeps what was read. */
litryn_result litryn_publish_past(collector *c, litryn_result r);
/* Whether this build has left out what stands at `at` since it began: a row read there before is
 * none of the next build's. */
litryn_result litryn_publish_left_out_at(collector *c, litryn_authored_origin at, bool *out);
/* Behind such rows, where what follows in their unit needs them right: when something was left out
 * since `noted` (graph_builds.noted), the unit is read again. */
litryn_result litryn_publish_settled(collector *c, size_t noted);
/* What a stage of the build gave (`r`): the next reads what this one read, so where it left
 * something out the build ends with it. */
litryn_result litryn_publish_stage(collector *c, litryn_result r);

litryn_result litryn_publish_missing_add(litryn_vector *missing, litryn_held_text *text,
                                         const litryn_publishing_dependency *d);

litryn_result litryn_publish_scan_comment(void *user, const unsigned char *bytes, size_t count);

struct litryn_option_change; /* document_config.h */
/* The options of `call` changed as one edit (litryn_options_plan), its insertion in `bytes`; a
 * longer one is LITRYN_ERROR_LIMIT. */
litryn_result litryn_publish_options_edit(const litryn_publishing *, const litryn_source *,
                                          litryn_u64 revision, litryn_authored_handle call,
                                          const struct litryn_option_change *, size_t count,
                                          bool compact, char *bytes, size_t capacity,
                                          litryn_source_edit *out);
litryn_result litryn_publish_mutation_size(const litryn_source *source,
                                           const litryn_source_edit *edits, size_t count);

bool litryn_publish_declared_story(const litryn_publishing *p, size_t at);

litryn_result litryn_publish_blank_span(const litryn_source *source, litryn_u64 revision,
                                        size_t start, size_t length, bool *blank);

litryn_result litryn_publish_format_options(const char *bytes, size_t length, const char *eol,
                                            bool compact, litryn_spelling *out);

litryn_result litryn_publish_format_generated_options(litryn_allocator allocator, char *bytes,
                                                      size_t length, size_t capacity,
                                                      const char *eol, bool compact,
                                                      size_t *out_length);

litryn_result litryn_publish_field_edit(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin record, litryn_authored_origin value,
                                        const char *name, const char *spelling, char *bytes,
                                        size_t capacity, litryn_source_edit *out);

litryn_result litryn_publish_declaration_edit(const litryn_publishing *p,
                                              const litryn_source *source, litryn_u64 revision,
                                              const char *spelling, size_t length, char *bytes,
                                              size_t capacity, litryn_source_edit *out);

litryn_result litryn_publish_balance_edit(const litryn_publishing *p, const litryn_source *source,
                                          litryn_u64 revision, litryn_authored_origin declaration,
                                          bool current, litryn_authored_origin value,
                                          litryn_authored_origin binding, bool balance, char *bytes,
                                          size_t capacity, litryn_source_edit *out);

litryn_result litryn_publish_next_option(const litryn_source *source, litryn_u64 revision,
                                         litryn_authored_origin list, bool compact,
                                         litryn_form_place *out);

litryn_result litryn_publish_text_add(char *out, size_t capacity, size_t *used, const char *text);

litryn_result litryn_publish_object_insertion(const litryn_publishing *p, size_t page,
                                              const char *record, size_t length, litryn_vector *out,
                                              size_t *start);

bool litryn_publish_mutation_source(const litryn_publishing *p, const litryn_source *source,
                                    litryn_source_id id, litryn_u64 revision);

litryn_result litryn_publish_frame_plan_add(litryn_publishing_frame_plan *plan, size_t start,
                                            size_t length, const char *insert, size_t count);

bool litryn_publish_list_bracketed(const litryn_source *source, litryn_u64 revision,
                                   litryn_authored_origin origin);

bool litryn_publish_list_spaced(const litryn_source *source, litryn_u64 revision,
                                const litryn_publishing_story *t);

void litryn_publish_decorations_spelled(char *list, size_t *used, size_t items);

litryn_result litryn_publish_frame_plan_finish(const litryn_publishing *p,
                                               litryn_publishing_frame_plan plan, char *bytes,
                                               size_t capacity, litryn_publishing_frame_plan *out);

bool litryn_publish_object_id(const char *id);
litryn_result litryn_publish_style_copy_number(const litryn_publishing *, const char *, size_t *);

size_t litryn_publish_node_named(const litryn_publishing *p, const char *key);

size_t litryn_publish_leaf_named(const litryn_publishing *p, litryn_publishing_node_kind kind,
                                 const char *key);

bool litryn_publish_mutation_page(const litryn_publishing *p, const char *id);

litryn_result litryn_publish_removal(const litryn_source *source, litryn_u64 revision,
                                     litryn_authored_origin declaration,
                                     litryn_authored_origin *out);

bool litryn_publish_points_word(const char *value, litryn_u64 *tenths);

litryn_result litryn_publish_option_binding(const litryn_source *source, litryn_u64 revision,
                                            const char *option, litryn_authored_origin value,
                                            litryn_authored_origin *out);

litryn_result litryn_publish_line_part_edit(const litryn_publishing *p, const litryn_source *source,
                                            litryn_u64 revision, const litryn_publishing_graphic *g,
                                            const litryn_publishing_line_part *lp, unsigned part,
                                            const char *value, char *bytes, size_t capacity,
                                            litryn_publishing_graphic_plan *out, bool compact,
                                            bool kept);

litryn_result litryn_publish_option_add(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin list, const char *name,
                                        const char *spelled, bool compact, char *scratch,
                                        size_t size, litryn_publishing_graphic_plan *plan);

litryn_result litryn_publish_source_is(const litryn_source *source, litryn_u64 revision,
                                       litryn_authored_origin span, const char *bytes,
                                       size_t length, bool *same);

litryn_result litryn_publish_value_is(const litryn_source *source, litryn_u64 revision,
                                      litryn_authored_origin value, const char *spelled,
                                      bool *same);

litryn_result litryn_publish_box_option(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin list, const char *name,
                                        litryn_authored_origin written, const char *spelled,
                                        bool remove, bool compact, char *scratch, size_t size,
                                        litryn_publishing_graphic_plan *plan);

litryn_result litryn_publish_no_comment(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin span);

litryn_result litryn_publish_object_plan_add(litryn_source_edit *edits, size_t *count,
                                             size_t capacity, litryn_authored_origin origin,
                                             const char *bytes, size_t length);

litryn_result litryn_publish_object_plan_finish(const litryn_source *source,
                                                litryn_source_edit *edits, size_t count,
                                                char *bytes, size_t capacity);

litryn_result litryn_publish_source_byte(const litryn_source *source, litryn_u64 revision,
                                         size_t at, char *out);

bool litryn_publish_source_space(char byte);

litryn_result litryn_publish_binding_removal(const litryn_source *source, litryn_u64 revision,
                                             litryn_authored_origin binding,
                                             litryn_authored_origin *out);

litryn_result litryn_publish_option_removal(const litryn_source *source, litryn_u64 revision,
                                            litryn_authored_origin binding,
                                            litryn_authored_origin *out);

bool litryn_publish_lengths_equal(litryn_quantity_length a, litryn_quantity_length b);

int litryn_publish_exact_number(char *out, size_t size, litryn_quantity_rational value,
                                const char *unit, litryn_u64 factor);

/* Graphic `g`'s parts in graph `m`, each the neutral one where it has no row. Valid until a row
 * is appended. */
static inline litryn_publishing_part_view parts_of(const litryn_publishing *m,
                                                   const litryn_publishing_graphic *g)
{
    return (litryn_publishing_part_view){
        .gradients = g->gradients
                         ? (const litryn_publishing_gradients *)m->gradients.data + g->gradients - 1
                         : &no_gradients,
        .line = g->line_part
                    ? (const litryn_publishing_line_part *)m->line_parts.data + g->line_part - 1
                    : &no_line_part,
        .corner = g->corner_part ? (const litryn_publishing_corner_part *)m->corner_parts.data +
                                       g->corner_part - 1
                                 : &no_corner_part};
}

/* The document layer a node's `layer` names: its own, or the default's. */
static inline size_t layer_of(const litryn_publishing *m, unsigned layer)
{
    return layer == LITRYN_PUBLISHING_LAYER_DEFAULT ? m->default_layer : layer;
}

/* Whether `h` is left out, itself or with what holds it (LANGUAGE "Problems and their
 * stand-ins"): every reader passes over it as if it were not written. A spelling Lua made is read
 * under a result of its own, whose handles are not the document's. */
static inline bool omitted(const collector *c, litryn_authored_handle h)
{
    const graph_builds *b = c->builds;
    return b->hidden && c->authored == b->of && h.index < b->count && b->hidden[h.index];
}

static inline litryn_result node(collector *c, litryn_authored_handle h,
                                 litryn_authored_node_info *out)
{
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    return litryn_authored_result_node(c->authored, h, out);
}

/* The same for a reader that asks no more of the children than whether there are any. */
static inline litryn_result itself(collector *c, litryn_authored_handle h,
                                   litryn_authored_node_info *out)
{
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    return litryn_authored_result_itself(c->authored, h, out);
}

/* A text chunk's counts (PUBLISHING "The graph's text chunks"): the nodes of what it is of that the
 * walks of every node read (graph_node in publishing_chunks.c; the one it is named by among them
 * when this counts one more than its further identities), one where a semantic index reads it, a
 * part of its text, and its `\page` and `\spread` calls. */
#define LITRYN_PUBLISH_TEXT_NODES 0u
#define LITRYN_PUBLISH_TEXT_PARTS 1u
#define LITRYN_PUBLISH_TEXT_PAGES 2u
#define LITRYN_PUBLISH_TEXT_SPACES 3u
/* Its flags, beside one for each of these it has any of, at that number: the first of a child of
 * the text itself; one with a call that is no part of a text's own words, that of a page or a
 * spread, of a frame in a page's body, or of a command with no place there; one whose options ask
 * the host for something; and from the next number on what its nodes hold
 * (LITRYN_PUBLISHING_HOLDS_). */
#define LITRYN_PUBLISH_TEXT_OWN (UINT64_C(1) << LITRYN_PUBLISH_TEXT_SPACES)
#define LITRYN_PUBLISH_TEXT_OUTSIDE (LITRYN_PUBLISH_TEXT_OWN << 1)
#define LITRYN_PUBLISH_TEXT_ASKS (LITRYN_PUBLISH_TEXT_OWN << 2)
#define LITRYN_PUBLISH_TEXT_HOLDS (LITRYN_PUBLISH_TEXT_SPACES + 3)

/* The last graph's chunks [first, first + was) of a text, for which `made` stand now. */
typedef struct text_change
{
    size_t first, was, made;
} text_change;

/* The document's text read once for all its builds: each root child's text chunks, derived from
 * c->derive where they can be, made whole otherwise, and the nodes the walks of every node read
 * (said_next). */
litryn_result litryn_publish_text_chunks(collector *c, bool list);
/* Whether each changed slice says the same to the walks of the graph (`last` reads the graph made
 * before the edits), but for nodes that gave it nothing and would give it nothing, and has the same
 * number of declared pages. builds->asked_changed says whether they ask the host for something
 * else, which only the lists of that follow (litryn_publish_asked_lists). */
litryn_result litryn_publish_nodes_stand(collector *c, collector *last, bool *same);

litryn_result litryn_publish_said_init(said_list *list, litryn_allocator allocator);
void litryn_publish_said_clear(said_list *list);
void litryn_publish_said_destroy(said_list *list);
said_values litryn_publish_said_of(const said_list *list);
/* What `h`, a node of form `core` the walks read, says to them, appended to the list. */
litryn_result litryn_publish_say(collector *c, litryn_authored_handle h,
                                 const litryn_authored_node_info *n, litryn_authored_core_form core,
                                 said_list *to);
/* Whether two nodes say the same and are the same one. */
bool litryn_publish_said_equal(const said_values *of, size_t i, const said_values *with, size_t k);
/* Whether a walk of the graph `c` reads finds something in such a node: in every one but a symbol
 * that names no value and no style of it, a call read for such symbols alone, and one that names no
 * artwork and no command that draws. */
litryn_result litryn_publish_said_gives(collector *c, const said_values *of, size_t i, bool *out);
/* What of a style an option `key` of a call of `command` (NULL: its subject) reads, where it is a
 * name: zero for nothing (publishing_warnings.c). */
unsigned litryn_publish_style_reader(const char *command, const char *key);
/* The own paragraph properties of element `h` as the stage that keeps them reads them
 * (element_paragraphs). */
litryn_result litryn_publish_element_paragraph_read(collector *c, litryn_authored_handle h,
                                                    element_paragraph *out);
/* What the options of the first chunk at or after `*at` that has some ask the host for, and `*at`
 * that chunk; NULL for none. */
const asked_values *litryn_publish_text_asks(const litryn_publishing_text_chunks *t, size_t *at);
/* Lets go of a graph's text chunks (litryn_publishing.text_chunks). */
void litryn_publish_text_chunks_destroy(litryn_vector *chunks);
/* What all nodes hold (LITRYN_PUBLISHING_HOLDS_): those of the text chunks, and those outside. */
unsigned litryn_publish_holds(const litryn_publishing *);
/* The text chunks of the text `body`, or NULL where it is no root child's. */
const litryn_publishing_text_chunks *litryn_publish_text_chunks_of(const collector *c,
                                                                   litryn_authored_handle body);
/* The first item at or after from with a nonzero count in space, or SIZE_MAX. */
size_t litryn_publish_text_next(const litryn_publishing_text_chunks *t, size_t space, size_t from);
/* The next child of the text from chunk *from on that has a chunk with `flag`, and *from the chunk
 * behind that child; null for none. */
litryn_authored_handle litryn_publish_text_child(const litryn_publishing_text_chunks *t,
                                                 litryn_u64 flag, size_t *from);
/* The facts of the text's chunks [from, end) that are parts of it for a semantic index, in order,
 * appended to `parts`, held by their chunks. */
litryn_result litryn_publish_read_parts(const litryn_publishing_text_chunks *t, size_t from,
                                        size_t end, litryn_vector *parts);
/* Which story of the last graph's index holds what is read of the text `body`, now at `place`, one
 * without chunks of its own (a frame's, that of a page in a paginate): it holds the nodes it held.
 * SIZE_MAX where it does not, or is new. */
size_t litryn_publish_text_stands(const collector *c, litryn_authored_handle body, size_t place);
/* What the edits c->derive states did to the parts of this story, appended to `splices`
 * (litryn_semantic_splice); the parts now in their place to `parts`, which its caller reserves for
 * every item made. */
litryn_result litryn_publish_part_splices(const collector *c, litryn_authored_handle body,
                                          size_t story, litryn_vector *parts,
                                          litryn_vector *splices);

/* The nodes a walk of every node reads, in the order they are written, whatever edits made them:
 * the one at `*at`, zero to begin, which moves on to the next. */
static inline bool said_next(const collector *c, size_t *at, said_ref *out)
{
    const litryn_vector *said = &c->builds->said;
    if (*at >= said->length)
    {
        return false;
    }
    *out = ((const said_ref *)said->data)[(*at)++];
    return true;
}

/* The name the nodes said at `name` of their bytes; NULL for none. */
static inline const char *said_name(const said_values *of, litryn_u32 name)
{
    return name == LITRYN_PUBLISH_UNSAID || !of->bytes ? NULL : of->bytes + name;
}

/* A refusal is always its problem's (protocol/problems.txt): every call names the code, at the
 * origin the report holds. Only a syntax issue reached through lowering names none, its own code
 * standing at its bytes already. */
static inline litryn_result refuse(collector *c, litryn_publishing_outcome outcome,
                                   litryn_publishing_hint hint)
{
    c->report.outcome = outcome;
    c->report.hint = hint;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A refusal with a located explanation of the current language. */
static inline litryn_result hinted(collector *c, litryn_authored_origin origin,
                                   litryn_publishing_hint hint)
{
    c->report.origin = origin;
    c->report.hint = hint;
    c->report.outcome = LITRYN_PUBLISHING_UNSUPPORTED;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The body `parts` read has fewer than its `call` needs, `hint` at `at`; or, where one is left out,
 * no problem but that one's. */
static inline litryn_result short_of_parts(collector *c, const body_parts *parts,
                                           litryn_authored_origin call, litryn_authored_origin at,
                                           litryn_publishing_hint hint)
{
    return parts->left_out ? hinted(c, call, LITRYN_PUBLISHING_HINT_NONE) : hinted(c, at, hint);
}

/* A declared name that is a word of `option`, which reads names of its kind too. */
static inline litryn_result word_name(collector *c, litryn_authored_origin declaration,
                                      const struct litryn_value_row *option)
{
    c->report.option = option;
    return hinted(c, declaration, LITRYN_PUBLISHING_HINT_WORD_NAME);
}

/* A String value holding bytes that are not text is a value in error at its first such run
 * (LANGUAGE "Problems and their stand-ins", 3380), its option left out as any other's. LITRYN_OK
 * when it holds none: the reader then names its own problem. */
static inline litryn_result malformed_value(collector *c, litryn_authored_handle h)
{
    bool found = false;
    litryn_authored_origin run = {0};
    TRY(litryn_authored_string_malformed(c->model->source, c->model->id, c->authored, h, &found,
                                         &run));
    return found ? hinted(c, run, LITRYN_PUBLISHING_HINT_MALFORMED_TEXT) : LITRYN_OK;
}

/* `length` bytes held once in the graph's names, whole however long (DEVELOPMENT "No artificial
 * limits"): equal names are one pointer. */
static inline litryn_result held_name(litryn_publishing *m, const void *bytes, size_t length,
                                      const char **out)
{
    return litryn_held_names_hold(&m->names, bytes, length, out);
}

/* The id of row `row` of `rows`: the first field of every record named by id. */
static inline const char *row_id(const litryn_vector *rows, size_t row)
{
    const char *id;
    memcpy(&id, (const unsigned char *)rows->data + row * rows->element_size, sizeof(id));
    return id;
}

/* A NUL-ended name held once in the graph's names: a record's copy of a name read elsewhere. */
static inline litryn_result held_copy(litryn_publishing *m, const char *name, const char **out)
{
    return litryn_held_names_copy(&m->names, name, out);
}

/* A value of the wrong kind, sign or range for its option, written or read through a name, at
 * the value (3035). */
static inline litryn_result inadmissible(collector *c)
{
    return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_VALUE_KIND);
}

/* Whether a declared name written as a command would be a built-in command, or one set aside,
 * instead (litryn_command_reserved): an artwork's and an outline's names may not be one. */
static inline bool built_in_command(const char *id)
{
    return litryn_command_reserved((const unsigned char *)id, strlen(id));
}

/* The first row named `id`. An empty id names nothing: a group or image has none and a graphic
 * may have none, and two such rows are never one. */
static inline size_t find(const litryn_vector *v, const char *id)
{
    for (size_t i = 0; id[0] && i < v->length; ++i)
    {
        if (!strcmp(row_id(v, i), id))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

static inline litryn_quantity as_length(litryn_quantity_length value)
{
    return (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value};
}

static inline bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    bool equal = false;
    return litryn_quantity_equal((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 &equal) == LITRYN_OK &&
           equal;
}

#endif
