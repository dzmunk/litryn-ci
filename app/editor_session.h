#ifndef LITRYN_EDITOR_SESSION_H
#define LITRYN_EDITOR_SESSION_H

#include "frame_fit.h"
#include "live_session.h"
#include "problem_text.h"
#include "problems_told.h"
#include "publishing.h"
#include "source_history.h"
#include "source_projection.h"

/* Private application coordinator: exactly one live Source; no OS/UI services.
 * The caller serializes all access and supplies a quota allocator shared with
 * native fonts and all other application owners. */
typedef struct litryn_editor_session litryn_editor_session;

typedef struct litryn_editor_source_change
{
    size_t from;
    size_t to;
    const void *text; /* LF-normalized strict UTF-8, not Litryn literal prose. */
    size_t length;
} litryn_editor_source_change;

typedef enum litryn_editor_command_kind
{
    LITRYN_EDITOR_SOURCE_EDIT,
    LITRYN_EDITOR_VISUAL_EDIT,
    LITRYN_EDITOR_UNDO,
    LITRYN_EDITOR_REDO,
    LITRYN_EDITOR_TRUST,
    LITRYN_EDITOR_NON_PRINTING, /* layers: the document layers to be non-printing. */
    LITRYN_EDITOR_SET_FORMAT,
    LITRYN_EDITOR_EXPORT_SNAPSHOT,
    LITRYN_EDITOR_MARK_SNAPSHOT,
    LITRYN_EDITOR_REPLACE_DOCUMENT,
    LITRYN_EDITOR_SET_COMPOSITION,
    LITRYN_EDITOR_SET_LANGUAGE,
    LITRYN_EDITOR_COMPOSITION_RECORD, /* composition_fields: the document style's composition
                                       * record, removed when there are none. */
    LITRYN_EDITOR_FRAME_GEOMETRY, /* Exact source-only frame geometry; text is its authored ID. */
    LITRYN_EDITOR_FRAME_THREAD,   /* text is story ID; frame_order is its complete frame order. */
    LITRYN_EDITOR_FRAME_CREATE,   /* frame_create; no source payload. */
    /* text story ID; composition_field, composition_amount or composition_inherit: one field of
     * the composition its text starts from (the \\block wrapping all of it). */
    LITRYN_EDITOR_STORY_COMPOSITION,
    LITRYN_EDITOR_STORY_STYLE,     /* text story ID; style empty resets document defaults. */
    LITRYN_EDITOR_TEXT_STYLE,      /* current visual target and nonempty style ID. */
    LITRYN_EDITOR_PARAGRAPH_STYLE, /* one whole native paragraph and nonempty style ID. */
    LITRYN_EDITOR_STYLE_PARAGRAPH, /* text declaration ID; one local field or inheritance reset. */
    LITRYN_EDITOR_STYLE_COMPOSITION, /* style declaration ID; local composition field/reset;
                                      * text a `protrusion-amounts` list's entries
                                      * (litryn_protrusion_amounts_spell). */
    LITRYN_EDITOR_STYLE_PROPERTY,    /* style declaration ID; typed local text property/reset. */
    LITRYN_EDITOR_PAGE_ORDER,        /* complete page ID permutation, no source payload. */
    LITRYN_EDITOR_OWNER_DECORATIONS, /* text page or flow ID; decorations the artworks. */
    LITRYN_EDITOR_GRAPHIC,           /* checked source graphic CREATE/UPDATE */
    LITRYN_EDITOR_IMAGE,             /* checked image mutation; text optionally owns PNG bytes */
    LITRYN_EDITOR_PAGE_CREATE,       /* text is reference page, native name and exact settings */
    LITRYN_EDITOR_FRAME_PROPERTIES,  /* text frame ID; exact column count and stacking */
    LITRYN_EDITOR_FLOW_SET,          /* text flow ID; field/length or columns */
    LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
    LITRYN_EDITOR_STYLE_DELETE,    /* style: the unused direct style to remove. */
    LITRYN_EDITOR_STYLE_DUPLICATE, /* style: the direct style to copy. */
    LITRYN_EDITOR_STYLE_CREATE,    /* style: a new style's name; style_values and composition_fields
                                    * its values. */
    LITRYN_EDITOR_FRAME_FIT,       /* text frame ID; composition_value is the fit action. */
    LITRYN_EDITOR_LABEL_RENAME,    /* style names the label; text is the new name. Atomic. */
    LITRYN_EDITOR_FIGURE_SET,      /* frame_columns the figure's ordinal; furniture_field one of
                                    * litryn_editor_figure_field; text its value as written. */
    LITRYN_EDITOR_DOCUMENT_IDENTITY, /* furniture_field 0..8 (title, author, description,
                                      * keywords, CMYK profile, baseline grid and its start,
                                      * paper, slug); text the UTF-8 value. 9: one language's
                                      * hyphenation exceptions, text its tag, NUL, its words. */
    LITRYN_EDITOR_PAGE_NUMBERING,    /* style: the page or paginate; furniture_field 0 numbering,
                                      * 1 start; text the value. */
    LITRYN_EDITOR_MARGIN_TEXT,       /* style: the page or paginate, empty for the document;
                                      * furniture_field 0 header, 1 footer; composition_value each
                                      * slot's litryn_publishing_margin_kind in two bits, slot 0
                                      * lowest; text the slots' texts, a NUL after each but the
                                      * last. */
    LITRYN_EDITOR_MARGIN_TYPED,      /* furniture_field 0 header, 1 footer; from the page; text
                                      * the UTF-8 typed there, where it shows none or nothing. */
    LITRYN_EDITOR_COUNTER_STYLE,     /* furniture_field 1 heading, 2 figure, 3 numbered list;
                                      * frame_columns the level; text the numbering. */
    LITRYN_EDITOR_GRAPHIC_PAINT,     /* style: the graphic; text the colour's name. */
    LITRYN_EDITOR_PAGE_TREE,         /* One checked tree action; tree is the request. */
    LITRYN_EDITOR_VALUE_SET,         /* style names the shared value; text its expression. */
    LITRYN_EDITOR_VALUE_FIX,    /* text is each field's expression start, eight big-endian bytes. */
    LITRYN_EDITOR_FONT_ADD,     /* text: each held font file's path, NUL after each. */
    LITRYN_EDITOR_GRAPHIC_LINE, /* style: the graphic; furniture_field the stroke's part (1 width
                                 * to 7 end), 8 its overprint or 9 its paint as CMYK; text its
                                 * value. */
    LITRYN_EDITOR_BOX_EDIT, /* style: a frame's id or a rectangle's #N; furniture_field the option
                             * (0 fill, 1 stroke paint, 2 stroke width, 3 corner, 4 + k edge k's
                             * paint, 8 + k its width); text its value. */
    LITRYN_EDITOR_DECORATION_FIELD /* style: an artwork; text its text frame's id, empty for its
                                    * first; furniture_field 0 a running head, 1 the page count;
                                    * frame_columns the heading level (0 any), composition_value
                                    * which (0, 1 first, 2 last), paragraph_choice show (0 label,
                                    * 1 number, 2 title, 3 label-title). */
        ,
    LITRYN_EDITOR_USE_INPUT, /* style: a use's node, #N; input: its artwork's input; text the
                              * value's expression, empty for the default. */
    /* One whole native paragraph's own fields (litryn_live_paragraph_fields_apply):
     * furniture_field the action (litryn_live_paragraph_action); a SET's frame_fields what it
     * writes, 1 a text property (property), 2 a paragraph field (paragraph_field, _inherit,
     * _choice, _length) or 3 a box option, frame_columns 0 fill, 1 corner, 2 inset or 3
     * box-width, text its value, 7 an option bound to a shared value, 8 its
     * `protrusion-amounts` list, text its entries (litryn_protrusion_amounts_spell); a
     * NEW_STYLE's style the new style's name. */
    LITRYN_EDITOR_PARAGRAPH_FIELDS,
    /* `table_operation` on the table a selection stands in (litryn_live_table_edit); a selection as
     * SET_FORMAT's. At most one source edit. */
    LITRYN_EDITOR_TABLE_EDIT,
    /* What stands at a selection as SET_FORMAT's, a list's items or headings (`level_of`), one
     * level in (`deeper`) or out (litryn_live_paragraph_level). At most one source edit. */
    LITRYN_EDITOR_PARAGRAPH_LEVEL,
    /* The own style of the element round a selection as SET_FORMAT's (litryn_live_element_round):
     * text its name, empty to take it away. At most one source edit. */
    LITRYN_EDITOR_ELEMENT_STYLE,
    /* The links of a selection's text (litryn_live_link_edit), a selection as SET_FORMAT's:
     * `take_away`, or text their target. At most one source edit. */
    LITRYN_EDITOR_LINK_EDIT,
    /* `text`, source the editor spelled, put at a selection as SET_FORMAT's: `insert_place`
     * (litryn_live_insert). For Code, literal text at a caret, empty over a selection.
     * At most two source edits. */
    LITRYN_EDITOR_INSERT,
    /* A reference at a caret as SET_FORMAT's. The given reference range is in
     * UTF-16 units. text is its target id, or a proposed one for an unnamed target. */
    LITRYN_EDITOR_REFERENCE,
    /* A use of artwork `style` placed on page `input` (litryn_publishing_use_place): text the
     * inputs it gives, each an input's name and its expression, NUL-terminated. */
    LITRYN_EDITOR_USE_PLACE,
    /* A drawn shape standing free in text moved or resized (litryn_publishing_free_graphic_move):
     * from its index among its story's figures; to the grip (litryn_publishing_free_drag); text the
     * displacement across and down in LITRYN_LIVE_STEPS to an inch, each eight big-endian bytes of
     * a two's complement integer, then the story's id. */
    LITRYN_EDITOR_FREE_MOVE,
    /* An object written in a story's text (litryn_live_text_object_at) given options: from its
     * index among its story's figures; text the story's id, then each option's name and its
     * spelling, each NUL-ended, an empty spelling removing it. One source edit. */
    LITRYN_EDITOR_TEXT_OBJECT_SET,
    /* An object written in a story's text carried to a text position: from its index among its
     * story's figures; target the position, a collapsed visual target of the current publication;
     * text the story's id. One source edit. */
    LITRYN_EDITOR_TEXT_OBJECT_MOVE,
    /* An object written in a story's text, a \\figure included, deleted: from its index among its
     * story's figures; text the story's id; `taking` when the last key chose it standing apart
     * (litryn_live_take_object). One source edit. */
    LITRYN_EDITOR_TEXT_OBJECT_DELETE,
    /* Every paragraph a selection touches made a heading of `level` (1 to 6), or all of them one
     * list or one quote (`paragraph_kind`, litryn_live_paragraph_kind_apply); a selection as
     * SET_FORMAT's. One source edit. */
    LITRYN_EDITOR_PARAGRAPH_KIND,
    /* The caret or selection is now where a selection as SET_FORMAT's says, or in no text (`from`
     * and `to` SIZE_MAX): what was set on the paragraph it left, nothing typed there, is taken back
     * with its Undo steps (EDITING "Settings before any text"). At most one source edit, and no
     * step. */
    LITRYN_EDITOR_PARAGRAPH_LEAVE
} litryn_editor_command_kind;

/* What FIGURE_SET writes: the size and alternative text on the figure's picture, the rest on the
 * figure (litryn_object_options_plan). */
typedef enum litryn_editor_figure_field
{
    LITRYN_EDITOR_FIGURE_WIDTH,
    LITRYN_EDITOR_FIGURE_HEIGHT,
    LITRYN_EDITOR_FIGURE_ALT,
    LITRYN_EDITOR_FIGURE_ID,
    LITRYN_EDITOR_FIGURE_ANCHOR,
    LITRYN_EDITOR_FIGURE_ALIGN,
    LITRYN_EDITOR_FIGURE_SPAN
} litryn_editor_figure_field;

typedef enum litryn_editor_typing_kind
{
    LITRYN_EDITOR_TYPING_MARK,     /* `wrapper` put on or taken off. */
    LITRYN_EDITOR_TYPING_PROPERTY, /* `property` set, or taken away. */
    LITRYN_EDITOR_TYPING_BOUND,    /* text: a text property's name, `:` and an expression. */
    LITRYN_EDITOR_TYPING_STYLE,    /* text: a text style's name. */
    /* The first alone: what the edit that made `revision` left its caret, as its receipt said
     * (litryn_editor_receipt formats_kept); nothing where a later one has left other. */
    LITRYN_EDITOR_TYPING_KEPT
} litryn_editor_typing_kind;

/* A format chosen at a caret for the text typed there (litryn_live_typing_formats). */
typedef struct litryn_editor_typing_format
{
    litryn_u64 revision;
    litryn_editor_typing_kind kind;
    litryn_authored_wrapper_kind wrapper;
    bool on;
    litryn_publishing_property_change property;
    const void *text;
    size_t length;
} litryn_editor_typing_format;

typedef struct litryn_editor_command
{
    litryn_u64 sequence;
    litryn_u64 revision;
    /* SOURCE_EDIT and a VISUAL_EDIT inserting text: nonzero when it is typed, the client's name for
     * the typing run it belongs to (a caret or selection move, a focus change, a paste or a
     * composition starts another); 0 for anything else. Typed insertions of one run share Undo
     * steps (EDITOR_APP "Typing and Undo"). */
    litryn_u64 typing;
    const litryn_editor_source_change *changes;
    size_t count;
    /* SOURCE_EDIT, optional: where the Source pane's caret or selection stood just before the
     * changes and just after them, the anchor and the head of each in that text's UTF-16 units
     * (EDITING "Undo and Redo"). */
    size_t places[2][2];
    litryn_live_edit_target target;
    litryn_live_edit_action action;
    unsigned repeats; /* Additional inputs offered at a caret. */
    /* With inserted text, their byte offsets in the text and source. Their Undo boundaries
     * are proved on the source by the session, never taken from these offsets. */
    const litryn_live_input_end *cuts;
    const void *text;
    size_t length;
    /* A VISUAL_EDIT's text at a caret, and a paragraph's settings read there: what was chosen for
     * the text typed next, each changed of it in turn. */
    const litryn_editor_typing_format *formats;
    size_t format_count;
    litryn_editor_command_kind kind;
    size_t from;
    size_t to;
    litryn_authored_wrapper_kind wrapper;
    litryn_authored_edit_wrapper_state wrapper_state;
    litryn_live_paragraph_kind paragraph_kind; /* PARAGRAPH_KIND, with a heading's `level`. */
    unsigned level;
    litryn_table_operation table_operation; /* TABLE_EDIT */
    litryn_live_level_of level_of;          /* PARAGRAPH_LEVEL */
    bool deeper;
    bool take_away;                        /* LINK_EDIT */
    litryn_live_insert_place insert_place; /* INSERT or IMAGE at a selection. */
    litryn_live_reference reference;       /* REFERENCE */
    litryn_u64 snapshot;
    litryn_composition_field composition_field;
    unsigned composition_value;
    /* SET_COMPOSITION, STYLE_COMPOSITION and PARAGRAPH_COMPOSITION: the field's value in the units
     * of litryn_composition_value_text, a range part's absolute and signed. */
    long composition_amount;
    /* COMPOSITION_RECORD and STYLE_CREATE: fields in those units, in the order they are written. */
    const litryn_composition_field *composition_fields;
    const long *composition_values;
    size_t composition_count;
    const litryn_publishing_style_values *style_values; /* STYLE_CREATE */
    /* GRAPHIC and IMAGE: the request, its `id` and `page_id` each a string ("" for none). */
    const litryn_publishing_graphic *graphic;
    const litryn_publishing_image *image;
    /* CROP: the window (x, y, width, height) in crop space; the image's x, y and width are
     * image->lengths. FIT: its fit (NONE clears it) and content-align position. */
    litryn_quantity_length image_window[4];
    litryn_publishing_image_fit image_fit;
    unsigned image_align;
    const litryn_publishing_frame_create *frame_create;
    /* Names are NUL-ended and whole, however long; NULL reads as "" (style and input) or none
     * (lists of count 0). */
    const char *const *frame_order;
    size_t frame_count;
    const char *const *page_order;
    size_t page_count;
    const char *style;
    const char *input;              /* USE_INPUT: the input's name; USE_PLACE: the page. */
    const char *const *decorations; /* OWNER_DECORATIONS, in paint order. */
    size_t decoration_count;
    /* NON_PRINTING: document layers by index, bottom first from 0, each once, in any order. */
    const size_t *layers;
    size_t layer_count;
    litryn_quantity_length furniture_length;
    litryn_publishing_property_change property;
    litryn_publishing_paragraph_field paragraph_field;
    unsigned paragraph_choice;
    litryn_quantity_length paragraph_length;
    unsigned frame_fields, frame_columns;
    litryn_publishing_graphic_operation graphic_operation;
    litryn_publishing_image_operation image_operation;
    litryn_quantity_length frame_lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
    /* FRAME_FIT only, optional: commit this earlier plan rather than measuring now. */
    const litryn_frame_fit_plan *fit_plan;
    const litryn_publishing_tree_request *tree; /* PAGE_TREE only. */
    unsigned furniture_field;
    /* A VISUAL_EDIT deleting the selection the last key made over a call standing apart, or a
     * TEXT_OBJECT_DELETE of the object it chose, nothing done since: it takes what that key chose
     * (litryn_live_apply_inputs, litryn_live_take_object). */
    bool taking;
    /* A VISUAL_EDIT replacing a range or at a caret, pasted: the source the clipboard carries
     * beside its text (litryn_live_apply_inputs). Borrowed for the call. */
    const void *source;
    size_t source_length;
    bool format_visual;
    bool compact_source; /* Spelling of newly generated declarations only. */
    /* How a drag's or a key's lengths are written (litryn_form_settle): GRAPHIC, IMAGE (all but a
     * fit), FRAME_GEOMETRY, FRAME_CREATE, FREE_MOVE and PAGE_TREE's moves and copies; EXACT for
     * every other. */
    litryn_form_given given;
    bool reveal_component;
    bool source_places;
    bool saved;
    bool composition_inherit;
    bool paragraph_inherit;
    bool frame_balance; /* FRAME_PROPERTIES: `column-balance` on or off. */
} litryn_editor_command;

typedef struct litryn_editor_composition_state
{
    litryn_u64 revision;
    litryn_composition_spec spec;
    litryn_document_config_outcome outcome;
    unsigned specified;
    size_t paragraphs, style;
    unsigned mixed, scope_mixed;
    bool style_mixed;
    litryn_composition_scope scopes[LITRYN_COMPOSITION_FIELD_COUNT];
    size_t from[LITRYN_COMPOSITION_FIELD_COUNT], to[LITRYN_COMPOSITION_FIELD_COUNT];
    unsigned revealable;
    litryn_document_language language;
    size_t language_from, language_to;
    bool language_revealable;
} litryn_editor_composition_state;

typedef struct litryn_editor_receipt
{
    litryn_u64 sequence;
    litryn_result status;
    litryn_live_update update;
    litryn_u64 content;
    bool replayed;
    litryn_u64 snapshot;
    litryn_live_format_info format;
    bool has_selection; /* Undo's and Redo's runs from its anchor to its head, either way round. */
    /* A reveal refused because its place stands on a page left pending: one more than that
     * page, which a request asking for it makes exact; zero otherwise. */
    size_t reveal_page;
    size_t input_trial_bytes; /* Text and source passed to trials for Undo, before the edit. */
    unsigned repeated;        /* Additional inputs committed with this visual edit. */
    /* This visual edit left its caret formatting for the text typed next there, which that names by
     * the revision it made (LITRYN_EDITOR_TYPING_KEPT). */
    bool formats_kept;
    size_t selection_from;
    size_t selection_to;
    /* Undo or Redo took a step changing an object, on a page or written in text, as the canvas,
     * Layers and Properties do: the selection's interval lies in that object's source, and the
     * editor selects and shows the object. */
    bool history_object;
    litryn_live_edit_target reveal;
    litryn_source_projection_patch patch;
    const litryn_editor_composition_state *composition; /* Borrowed query response only. */
    litryn_frame_fit_outcome fit_outcome;
    litryn_publishing_tree_refusal tree_refusal;
    unsigned fit_added, fit_probes;
    litryn_u64 refused_file; /* An Open with files: one more than the refused file's index. */
    /* A refused visual edit's, table command's or paragraph kind's named reason
     * (litryn_live_edit_refusal), its source bytes then the selection words. */
    unsigned edit_refusal;
    /* A refused image tool's file, supply or Open with files: the problem its image or font
     * file is (litryn_live_file_problem); a refused paragraph command: the one it would be where
     * the paragraph stands (litryn_live_format_info); else 0. */
    unsigned refusal_problem;
    /* A paste: why its source is not in the document and its plain text is, and what of the
     * source is the reason. */
    litryn_live_paste paste;
    /* A copy: how many of the clipboard's bytes, its last, are the source beside its text. */
    size_t copied_source;
    /* The object in text a committed command wrote (a free object moved or resized, one whose
     * options or anchor were set, one carried by a drop, a shape drawn on a paginate's page): one
     * more than the UTF-16 offset its call starts at in the projection of the receipt's revision,
     * which the objects of that revision's publication list it by; zero when the command committed
     * none. */
    size_t written_object_start;
} litryn_editor_receipt;

/* Source-only layout graph. Caller destroys result before the session allocator
 * dies; copied IDs/geometry remain readable after mutation, but grant no authority.
 * Story handles are valid only with the current borrowed frontend. */

litryn_result litryn_editor_session_publishing(litryn_editor_session *, litryn_u64 revision,
                                               litryn_publishing_report *);

/* What `litryn lsp` answers about an open file, here about the session's: `request` is JSON, a
 * method of the Language Server Protocol and its parameters, `{"method": …, "params": …}`, and the
 * answer that method's result (app/language_service.h). A place is a projection offset, as a
 * character of line 0; a method whose answer is in lines refuses. What the text can name is read of
 * the revision's one graph (litryn_editor_session_publishing). Needs no trust and grants no
 * authority. Exact current revision. */
litryn_result litryn_editor_session_language(litryn_editor_session *, litryn_u64 revision,
                                             const void *request, size_t length, size_t cap,
                                             litryn_vector *out);
/* Bounded JSON of the objects written in the text of the last good publication's stories, which
 * it must have composed from `revision` (EDITOR_APP "Objects in text"): `{"objects":[…]}`, each
 * its `story` id, `figure` (its index among the story's figures), `page` (the index of the page
 * its line stands on), `command` (its name: `rectangle`, `group`, `image`, an artwork's or a
 * command's), `free`, `inLine`, `sized` (its own options size what it draws: Select resizes it),
 * `source` (its whole command, projection offsets of this revision) and the `options` Properties
 * writes that it writes itself, each `[name, value as written or null, value start]`. Reads only;
 * grants no authority. */
litryn_result litryn_editor_session_text_objects(litryn_editor_session *, litryn_u64 revision,
                                                 size_t cap, litryn_vector *out);
/* Bounded canonical JSON of the semantic index: logical-order headings and figures
 * with level, number, title, label, story, source range and non-reading flag, and
 * every reference with its resolved target. Source-derived: no layout, trust or
 * evaluation. Ranges are projection offsets of this revision and grant no authority. */
litryn_result litryn_editor_session_outline(litryn_editor_session *, litryn_u64 revision,
                                            size_t cap, litryn_vector *out);
/* Why here: bounded canonical JSON of what composition recorded for the current adopted
 * publication (keep groups, transitions, full regions, overset) with source ranges, plus
 * the supplier chain of the selected paragraph when a target is given. Explicit query
 * only; nothing is recorded per keystroke beyond the composer's own floors. */
litryn_result litryn_editor_session_explain(litryn_editor_session *, litryn_u64 revision,
                                            litryn_u64 publication,
                                            const litryn_live_edit_target *target, size_t cap,
                                            litryn_vector *out);
/* What the sections of `publication`, the one shown, leave out of its snapshot
 * (litryn_live_inspection). */
litryn_result litryn_editor_session_inspection(litryn_editor_session *, litryn_u64 publication,
                                               size_t cap, litryn_vector *out);
/* Trusted, current adopted complete-publication facts. Query only; no history,
 * evaluation or adoption. Failure preserves *out. Destroy vector before session. */
litryn_result litryn_editor_session_facts(litryn_editor_session *, litryn_u64 revision,
                                          litryn_u64 publication, size_t cap, litryn_vector *out);

/* Trusted, current complete scene only; no reflow, source/history or receipt
 * mutation. Proof applies native preflight first. Detached vector lifetime and
 * pdf/page selection are the same as litryn_live_proof_output. *out is the file, or, where the
 * output cannot take the publication (litryn_live_output: a face whose licence keeps it out of
 * output, 3360), its refusal: "LTXR1" in 8 zero-padded bytes, then for each reason (at most 64)
 * its problem code and its place as UTF-16 offsets from and to, both 2^64 - 1 where it has none,
 * three big-endian words of 8 bytes. */
/* The restricted faces whose embedding the person running the host holds a licence for, by their
 * files' SHA-256s, `count` digests of 32 bytes (LANGUAGE "Fonts"): proofs admit them. Replaces the
 * session's list; a failure keeps it. Never the document's: no source, history or project. */
litryn_result litryn_editor_session_embedding_licensed(litryn_editor_session *,
                                                       const unsigned char *digests, size_t count);
/* The stories a proof is refused for. Any error Problems lists blocks the first one
 * (LITRYN_NATIVE_PROOF_PROBLEM), as a proof not asked to be written with problems refuses it. */
litryn_result litryn_editor_session_preflight(litryn_editor_session *, litryn_u64 revision,
                                              litryn_u64 publication, litryn_native_preflight *);
/* A document with problems (LANGUAGE "Problems and their stand-ins") is refused unless `problems`
 * asks for it as it composes, each problem standing in. */
litryn_result litryn_editor_session_proof(litryn_editor_session *, litryn_u64 revision,
                                          litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                          bool problems, litryn_vector *);

/* PDF/X-4 export (OUTPUT "PDF/X-4"), made at `time` (seconds since 1970
 * UTC): *out is the file, or its refusal as litryn_editor_session_proof's, its reasons also what
 * X-4 cannot take. A file written with warnings (an ICC profile of version 4.3 or 4.4, 4020)
 * follows them: "LTXW1" in 8 zero-padded bytes, their number (1 to 64) in a word, then for each its
 * warning code, its place as a reason's is, and the profile's ICC version as its header writes it,
 * four words, then the file. All are LITRYN_OK; anything else refuses as
 * litryn_editor_session_proof does. */
litryn_result litryn_editor_session_proof_pdfx(litryn_editor_session *, litryn_u64 revision,
                                               litryn_u64 publication, int64_t time, size_t cap,
                                               bool problems, litryn_vector *out);
/* Reflowable export (OUTPUT "HTML and EPUB", litryn_live_reflowable): an EPUB 3 made at `time`
 * where epub, else the HTML as one stored ZIP archive, `title` naming a document with no title of
 * its own. *out is "LTXA1" in 8 zero-padded bytes, then how many pictures it holds as their
 * alternative text only, in a word, then the archive. A refusal is as litryn_editor_session_proof's
 * with no reasons. */
litryn_result litryn_editor_session_proof_reflowable(litryn_editor_session *, litryn_u64 revision,
                                                     litryn_u64 publication, bool epub,
                                                     int64_t time, const char *title, size_t cap,
                                                     bool problems, litryn_vector *out);

/* Measure Fit or Extend for the thread containing `frame` against the exact current
 * source, without committing or adopting anything. Authorization is required when
 * the document can execute. The plan is bound to the source, resources and trust it
 * measured; FRAME_FIT refuses it as stale when any of them has changed. Destroy the
 * plan before the session. A semantic refusal returns OK with plan->outcome set. */
litryn_result litryn_editor_session_frame_fit(litryn_editor_session *, litryn_u64 revision,
                                              litryn_frame_fit_action, const char *frame,
                                              bool compact, litryn_frame_fit_plan *);

/* Source-only query; no Lua, shaping, render or source commit. */
litryn_result litryn_editor_session_paragraph_settings(litryn_editor_session *,
                                                       litryn_live_edit_target,
                                                       litryn_editor_composition_state *);
/* The written scopes round the one paragraph the command's target selects, nearest first, as JSON
 * of at most `cap` bytes: {"scopes":[{"own","cell","style","fields":[[name, value as written or
 * null, its value's byte start]]}], "list":[[name, value, start]] or null}, each scope's paragraph
 * fields (litryn_live_paragraph_field)
 * only, and the kind, marker, marker gap and numbering the \\list nearest round it writes itself,
 * null when it stands in none; no scopes and no list for a selection of several paragraphs. Of the
 * command its formats are read too: at a caret the text's values are those of text typed there with
 * them (litryn_live_text_values_get). Source-only, as paragraph settings. */
litryn_result litryn_editor_session_paragraph_fields(litryn_editor_session *,
                                                     const litryn_editor_command *, size_t cap,
                                                     litryn_vector *out);
/* The value each field gives whose value starts at a byte of `starts` (eight big-endian bytes
 * each), as a fixed value would write it (litryn_publishing_value_given), as JSON of at most `cap`
 * bytes: {"given":[[spelling, from, to] or null]}, with the expression's UTF-16 range in the
 * source, null for a literal or a value no literal can hold. Builds the publishing graph at
 * `revision`; writes nothing. */
litryn_result litryn_editor_session_value_given(litryn_editor_session *, litryn_u64 revision,
                                                const unsigned char *starts, size_t length,
                                                size_t cap, litryn_vector *out);
/* Find's matches at the shown publication (EDITOR_APP "Find"): `ranges` holds each match's UTF-16
 * from and to (sixteen big-endian bytes each), non-empty, in order and not overlapping; as JSON of
 * at most `cap` bytes, {"publication":"id","found":[[k,page,target,anchor,focus],...]} for each
 * match k the text holds both ends of (litryn_live_find): page -1 and its stops where both of its
 * pages are exact, the story page left pending one end stands on and -1 stops, or -1 for all
 * three when it is overset. Reads the shown publication; writes nothing. */
litryn_result litryn_editor_session_find(litryn_editor_session *, litryn_u64 revision,
                                         const unsigned char *ranges, size_t length, size_t cap,
                                         litryn_vector *out);
litryn_result litryn_editor_session_style_settings(litryn_editor_session *, litryn_u64 revision,
                                                   const char *, litryn_editor_composition_state *);
/* A declared text owner's starting composition: its wrapping \\block's own fields specified. */
litryn_result litryn_editor_session_story_settings(litryn_editor_session *, litryn_u64 revision,
                                                   const char *, litryn_editor_composition_state *);
/* The document's composition and its language, whose tag the state holds until
 * litryn_editor_composition_state_destroy. */
litryn_result litryn_editor_session_composition(litryn_editor_session *, litryn_u64 revision,
                                                litryn_editor_composition_state *);
/* Gives back what a state holds; any state, however made. */
void litryn_editor_composition_state_destroy(litryn_editor_composition_state *);

typedef struct litryn_editor_checkpoint_info
{
    bool saved;
    bool exported;
    litryn_u64 saved_revision;
    litryn_u64 exported_revision;
    size_t storage_bytes;
} litryn_editor_checkpoint_info;

typedef struct litryn_editor_problem
{
    size_t code;
    size_t from;
    size_t to;
    /* Where the page marks it when no text stands in its place (LANGUAGE "Problems and their
     * stand-ins"): `marked`, on page `page`, its box (left, top, right, bottom, layout units; a
     * point when left equals right) in the paper coordinates of graph frame `frame`, or of the
     * page for SIZE_MAX. */
    size_t page, frame;
    litryn_i64 box[4];
    /* The command it is about (litryn_authored_command_about), by its first place as `from` counts;
     * SIZE_MAX for text no command holds. */
    size_t command;
    /* What the pages show in its place: TEXT where a command in text stands as it is written,
     * whatever is wrong with it, else its class. NONE for a warning, for what is left out of a text
     * that holds none of it, and while no page shows this revision. */
    litryn_problem_class stands;
    bool marked;
    /* Its first byte in the session's source, SIZE_MAX for one placed at an \include. */
    size_t source_start;
    /* What the called command's signature or Lua said of a call in error, or what was left out is
     * about (litryn_publishing_problem.about), NULL for nothing; the session's, as long as its
     * problems are. */
    const char *said;
    const struct litryn_value_row *option; /* As litryn_publishing_problem's. */
} litryn_editor_problem;

/* Where the session's memory comes from. */
litryn_allocator litryn_editor_session_allocator(const litryn_editor_session *);
/* What follows `problem`'s text, added to `out`: what is said of it, whole (`said`), or its note
 * as `litryn compile` says it (litryn_problem_note), nothing for none. What a name there may be
 * meant to be is asked for with its fixes. */
litryn_result litryn_editor_session_problem_note(const litryn_editor_session *,
                                                 const litryn_editor_problem *problem,
                                                 litryn_spelling *out);

/* Finds what a reply tells its host of the document's problems, all of them placed in the source,
 * which `replaced` was last replaced in (litryn_problems_told_change). */
litryn_result litryn_editor_session_tell_problems(const litryn_editor_session *,
                                                  const litryn_told_span *replaced,
                                                  litryn_problems_told *);
/* The document's problems from the `first`th on, in the order they are told (litryn_live_problems),
 * as many as there is capacity for: positions in the text the editor shows, round the whole of a
 * character they begin or end in. Nothing is evaluated. None, or no more, where there is no memory
 * for it. */
size_t litryn_editor_session_problems_from(const litryn_editor_session *, size_t first,
                                           litryn_editor_problem *, size_t capacity);
/* Where the problem `code` that begins at byte `at` of the source stands among them, SIZE_MAX for
 * none: a place has one of each code. */
size_t litryn_editor_session_problem_at(const litryn_editor_session *, size_t code, size_t at);

litryn_editor_checkpoint_info litryn_editor_session_checkpoints(const litryn_editor_session *);

/* Open with the project's files: a new session holding the source and every file at its path,
 * built and checked whole before the caller replaces anything (litryn_live_create_with_files).
 * Paths and the storage quota are checked before anything is allocated; on any refusal the
 * candidate is destroyed and *out is unchanged, and *refused (optional) is the index of the file
 * refused, else SIZE_MAX. The new document has empty history, no publication and no execution
 * consent. With no files (NULL, 0) it opens the source alone. */
litryn_result litryn_editor_session_create_with_files(litryn_allocator, litryn_u64 document,
                                                      const litryn_live_policy *, const void *,
                                                      size_t, const litryn_live_file *files,
                                                      size_t count, size_t *refused,
                                                      litryn_editor_session **);
/* The languages the document declares (TEXT_COMPOSITION "Packs on first use"), each tag
 * normalized and NUL-terminated in `tags` (bytes), in no promised order: every literal `language:`
 * the document writes, its included files' too, and each library it uses, once for each of these
 * files' graphs. Read, never evaluated: a computed language is found by composition alone. A host
 * asks just before it composes, to fetch their hyphenation packs together, and that composition
 * takes the graph made for it; nothing depends on it. */
litryn_result litryn_editor_session_languages(litryn_editor_session *, litryn_vector *tags);
/* Test hook: decoded PNGs, immutable bytes that survive source/history changes until
 * destruction. */
size_t litryn_editor_session_resource_count(const litryn_editor_session *);
/* Changes whenever the project's files change: a library, an image's or a font's, supplied or
 * acquired. A copy of the files is current while this is unchanged. */
litryn_u64 litryn_editor_session_files_generation(const litryn_editor_session *);
/* See litryn_live_library_supply. A library's own \\lua needs the same explicit trust. */
litryn_result litryn_editor_session_library_supply(litryn_editor_session *, const char *path,
                                                   const void *bytes, size_t length);
/* Declared dependencies and the byte identity each resolves to, as JSON. Runs nothing. With `drawn`
 * also what the current publication draws of them (litryn_live_drawn): how often and how large it
 * places each picture, and each font's instances in use. */
litryn_result litryn_editor_session_library_state(litryn_editor_session *, litryn_u64 revision,
                                                  bool drawn, size_t cap, litryn_vector *out);
/* One file's exact bytes, in the order library_state lists files. *bytes owns them and out
 * borrows from it; destroy bytes after use. Library files have no source revision. */
litryn_result litryn_editor_session_library_get(litryn_editor_session *, size_t index,
                                                litryn_vector *bytes, litryn_live_resource *out);
/* This session's file within its book: see litryn_live_book_context. */
litryn_result litryn_editor_session_book_context(litryn_editor_session *, const char *book,
                                                 const char *own);
void litryn_editor_session_destroy(litryn_editor_session *);
litryn_result litryn_editor_session_execute(litryn_editor_session *, const litryn_editor_command *,
                                            litryn_editor_receipt *);
litryn_result litryn_editor_session_format_query(litryn_editor_session *,
                                                 const litryn_editor_command *,
                                                 litryn_editor_receipt *);
litryn_result litryn_editor_session_reveal(litryn_editor_session *, const litryn_editor_command *,
                                           litryn_editor_receipt *);
/* Current native selection extraction; same bounds/ownership as live_extract. */
litryn_result litryn_editor_session_extract(litryn_editor_session *, litryn_live_edit_target,
                                            void *destination, size_t capacity, size_t *length);
/* The source a copy of that selection carries (litryn_live_copy_source). */
litryn_result litryn_editor_session_copy_source(litryn_editor_session *, litryn_live_edit_target,
                                                litryn_vector *out);
litryn_live_state litryn_editor_session_state(const litryn_editor_session *);
litryn_source_history_info litryn_editor_session_history(const litryn_editor_session *);
litryn_source_projection_info litryn_editor_session_projection(const litryn_editor_session *);
/* How many units the first `text` bytes of its text make (litryn_source_projection_text_units). */
size_t litryn_editor_session_text_units(const litryn_editor_session *, size_t text);
/* The current projection's atoms [first, first + count), each a unit shown as U+FFFD and its exact
 * bytes (litryn_source_projection_atoms). */
litryn_result litryn_editor_session_atoms(const litryn_editor_session *, size_t first, size_t count,
                                          litryn_source_projection_atom *);
litryn_source_eol litryn_editor_session_eol(const litryn_editor_session *);
litryn_u64 litryn_editor_session_sequence(const litryn_editor_session *);
bool litryn_editor_session_trusted(const litryn_editor_session *);
/* Explicitly trusted, or the current source holds nothing that could execute. */
bool litryn_editor_session_authorized(const litryn_editor_session *);
/* Borrowed exact acknowledgement bytes; successful mutation invalidates them. */
const unsigned char *litryn_editor_session_bytes(const litryn_editor_session *, size_t *);
litryn_result litryn_editor_session_prepare(litryn_editor_session *, litryn_live_report *);
/* Trusted current-revision selected-story render. Fresh publication/generation
 * retires previous story authority only on successful adoption. Does not change
 * source, history, saved state or trust; unknown/malformed graph/story refuses. */
litryn_result litryn_editor_session_prepare_story(litryn_editor_session *, litryn_u64 revision,
                                                  const char *story_id, litryn_live_report *);
litryn_result litryn_editor_session_snapshot(const litryn_editor_session *, litryn_live_snapshot *);
/* See litryn_live_release_paint. */
void litryn_editor_session_release_paint(litryn_editor_session *);
/* See litryn_live_entry_bytes. */
litryn_result litryn_editor_session_entry_bytes(litryn_editor_session *,
                                                const litryn_section_segment *segment, size_t entry,
                                                const unsigned char **bytes);

#endif
