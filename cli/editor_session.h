#ifndef LITRYN_EDITOR_SESSION_H
#define LITRYN_EDITOR_SESSION_H

#include "frame_fit.h"
#include "live_session.h"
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
    LITRYN_EDITOR_NON_PRINTING, /* composition_value: bit k for document layer k. */
    LITRYN_EDITOR_SET_FORMAT,
    LITRYN_EDITOR_EXPORT_SNAPSHOT,
    LITRYN_EDITOR_MARK_SNAPSHOT,
    LITRYN_EDITOR_REPLACE_DOCUMENT,
    LITRYN_EDITOR_SET_COMPOSITION,
    LITRYN_EDITOR_SET_LANGUAGE,
    LITRYN_EDITOR_COMPOSITION_PRESET /* value: 0 remove, 1 legacy book, 2 microspacing, 3 optical, 4
                                        fit-first book */
        ,
    LITRYN_EDITOR_FRAME_GEOMETRY,  /* Exact source-only frame geometry; text is its authored ID. */
    LITRYN_EDITOR_FRAME_THREAD,    /* text is story ID; frame_order is its complete frame order. */
    LITRYN_EDITOR_FRAME_CREATE,    /* frame_create; no source payload. */
    LITRYN_EDITOR_STORY_COMPOSER,  /* text story ID; composition_value 0 paragraph, 1 line. */
    LITRYN_EDITOR_STORY_STYLE,     /* text story ID; style empty resets document defaults. */
    LITRYN_EDITOR_TEXT_STYLE,      /* current visual target and nonempty style ID. */
    LITRYN_EDITOR_PARAGRAPH_STYLE, /* one whole native paragraph and nonempty style ID. */
    LITRYN_EDITOR_STYLE_PARAGRAPH, /* text declaration ID; one local field or inheritance reset. */
    LITRYN_EDITOR_STYLE_COMPOSITION, /* style declaration ID; local composition field/reset. */
    LITRYN_EDITOR_STYLE_PROPERTY,    /* style declaration ID; typed local text property/reset. */
    LITRYN_EDITOR_PAGE_ORDER,        /* complete page ID permutation, no source payload. */
    LITRYN_EDITOR_OWNER_DECORATIONS, /* text page or flow ID; decorations the artworks. */
    LITRYN_EDITOR_GRAPHIC,           /* checked source graphic CREATE/UPDATE */
    LITRYN_EDITOR_IMAGE,             /* checked image mutation; text optionally owns PNG bytes */
    LITRYN_EDITOR_FRAME_AUTO,        /* native name and optional new story in one transaction */
    LITRYN_EDITOR_PAGE_CREATE,       /* text is reference page, native name and exact settings */
    LITRYN_EDITOR_FRAME_PROPERTIES,  /* text frame ID; exact column count and stacking */
    LITRYN_EDITOR_FLOW_SET,          /* text flow ID; field/length or columns */
    LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
    LITRYN_EDITOR_STYLE_PRESET,
    LITRYN_EDITOR_FRAME_FIT,    /* text frame ID; composition_value is the fit action. */
    LITRYN_EDITOR_LABEL_RENAME, /* style names the label; text is the new name. Atomic. */
    LITRYN_EDITOR_FIGURE_SET,   /* frame_columns figure ordinal; furniture_field; text value. */
    LITRYN_EDITOR_DOCUMENT_IDENTITY, /* furniture_field 0..3 (title, author, description,
                                      * keywords); text the UTF-8 value. */
    LITRYN_EDITOR_PAGE_NUMBERING,    /* style: the page or paginate; furniture_field 0 numbering,
                                      * 1 start; text the value. */
    LITRYN_EDITOR_COUNTER_STYLE,     /* furniture_field 1 heading, 2 figure, 3 numbered list;
                                      * frame_columns the level; text the numbering. */
    LITRYN_EDITOR_GRAPHIC_PAINT,     /* style: the graphic; text the colour's name. */
    LITRYN_EDITOR_PAGE_TREE,         /* One checked tree action; tree is the request. */
    LITRYN_EDITOR_VALUE_SET,         /* style names the shared value; text its expression. */
    LITRYN_EDITOR_VALUE_FIX, /* text is each field's expression start, eight big-endian bytes. */
    LITRYN_EDITOR_FONT_ADD,  /* style names the family; furniture_field the face; text the path. */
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
                                    * 1 number, 2 title). */
        ,
    LITRYN_EDITOR_USE_INPUT /* style: a use's node, #N; input: its artwork's input; text the
                             * value's expression, empty for the default. */
} litryn_editor_command_kind;

typedef struct litryn_editor_command
{
    litryn_u64 sequence;
    litryn_u64 revision;
    litryn_editor_command_kind kind;
    const litryn_editor_source_change *changes;
    size_t count;
    litryn_live_edit_target target;
    litryn_live_edit_action action;
    const void *text;
    size_t length;
    bool format_visual;
    bool compact_source; /* Spelling of newly generated declarations only. */
    bool reveal_component;
    size_t from;
    size_t to;
    litryn_authored_wrapper_kind wrapper;
    litryn_authored_edit_wrapper_state wrapper_state;
    litryn_u64 snapshot;
    bool saved;
    litryn_composition_field composition_field;
    unsigned composition_value;
    /* SET_COMPOSITION, STYLE_COMPOSITION and PARAGRAPH_COMPOSITION: the field's value in the units
     * of litryn_composition_value_text, a range part's absolute and signed. */
    long composition_amount;
    bool composition_inherit;
    const litryn_publishing_graphic *graphic;
    const litryn_publishing_image *image;
    /* CROP: the window (x, y, width, height) in crop space; the image's x, y and width are
     * image->lengths. FIT: its fit (NONE clears it) and content-align position. */
    litryn_quantity_length image_window[4];
    litryn_publishing_image_fit image_fit;
    unsigned image_align;
    const litryn_publishing_frame_create *frame_create;
    const litryn_publishing_object_id *frame_order;
    size_t frame_count;
    const litryn_publishing_object_id *page_order;
    size_t page_count;
    litryn_publishing_object_id style;
    litryn_publishing_object_id input;              /* USE_INPUT: the input's name. */
    const litryn_publishing_object_id *decorations; /* OWNER_DECORATIONS, in paint order. */
    size_t decoration_count;
    unsigned furniture_field;
    litryn_quantity_length furniture_length;
    litryn_publishing_property_change property;
    litryn_publishing_paragraph_field paragraph_field;
    bool paragraph_inherit;
    unsigned paragraph_choice;
    litryn_quantity_length paragraph_length;
    unsigned frame_fields, frame_columns;
    bool frame_balance; /* FRAME_PROPERTIES: `column-balance` on or off. */
    litryn_publishing_graphic_operation graphic_operation;
    litryn_publishing_image_operation image_operation;
    litryn_quantity_length frame_lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
    /* FRAME_FIT only, optional: commit this earlier plan rather than measuring now. */
    const litryn_frame_fit_plan *fit_plan;
    const litryn_publishing_tree_request *tree; /* PAGE_TREE only. */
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
    bool has_selection;
    size_t selection_from;
    size_t selection_to;
    litryn_live_edit_target reveal;
    litryn_source_projection_patch patch;
    const litryn_editor_composition_state *composition; /* Borrowed query response only. */
    litryn_frame_fit_outcome fit_outcome;
    litryn_publishing_tree_refusal tree_refusal;
    unsigned fit_added, fit_probes;
    litryn_u64 refused_file; /* An Open with files: one more than the refused file's index. */
    /* A refused visual edit's named reason (litryn_live_edit_refusal), its source bytes then the
     * selection words. */
    unsigned edit_refusal;
    /* A refused image tool's file, supply or Open with files: the problem its image file is
     * (litryn_live_image_problem), else 0. */
    unsigned image_refusal;
} litryn_editor_receipt;

/* Source-only layout graph. Caller destroys result before the session allocator
 * dies; copied IDs/geometry remain readable after mutation, but grant no authority.
 * Story handles are valid only with the current borrowed frontend. */

litryn_result litryn_editor_session_publishing(litryn_editor_session *, litryn_u64 revision,
                                               litryn_publishing_report *);

/* Trusted, current adopted complete-publication facts. Query only; no history,
 * evaluation or adoption. Failure preserves *out. Destroy vector before session. */
/* Canonical JSON of the document's declared commands. Reads each \\command signature as data:
 * no trust, setup, callback or publication is involved, and a refused declaration is
 * reported inside the JSON. Exact current revision. */
litryn_result litryn_editor_session_command_schema(litryn_editor_session *, litryn_u64 revision,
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
litryn_result litryn_editor_session_facts(litryn_editor_session *, litryn_u64 revision,
                                          litryn_u64 publication, size_t cap, litryn_vector *out);

/* Trusted, current complete scene only; no reflow, source/history or receipt
 * mutation. Proof applies native preflight first. Detached vector lifetime and
 * pdf/page selection are the same as litryn_live_proof. */
litryn_result litryn_editor_session_preflight(litryn_editor_session *, litryn_u64 revision,
                                              litryn_u64 publication, litryn_native_preflight *);
litryn_result litryn_editor_session_proof(litryn_editor_session *, litryn_u64 revision,
                                          litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                          litryn_vector *);

/* PDF/X-4 export (protocol 128, LIVE_PUBLISHING "PDF/X-4"), made at `time` (seconds since 1970
 * UTC): *out is the file, or, where X-4 cannot take the publication, its refusal: "LTXR1" in 8
 * zero-padded bytes, then for each reason (at most 64) its problem code and its place as UTF-16
 * offsets from and to, both 2^64 - 1 where it has none, three big-endian words of 8 bytes. A file
 * written with warnings (an ICC profile of version 4.3 or 4.4, 4020) follows them: "LTXW1" in 8
 * zero-padded bytes, their number (1 to 64) in a word, then for each its warning code, its place
 * as a reason's is, and the profile's ICC version as its header writes it, four words, then the
 * file. All are LITRYN_OK; anything else refuses as litryn_editor_session_proof does. */
litryn_result litryn_editor_session_proof_pdfx(litryn_editor_session *, litryn_u64 revision,
                                               litryn_u64 publication, int64_t time, size_t cap,
                                               litryn_vector *out);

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
litryn_result litryn_editor_session_style_settings(litryn_editor_session *, litryn_u64 revision,
                                                   const char *, litryn_editor_composition_state *);
litryn_result litryn_editor_session_composition(litryn_editor_session *, litryn_u64 revision,
                                                litryn_editor_composition_state *);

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
} litryn_editor_problem;

/* Current native syntax positions mapped through the same source projection.
 * Fixed caller capacity, no allocation or evaluation. A missing scalar boundary
 * is not rounded into a display diagnostic. */
size_t litryn_editor_session_problems(const litryn_editor_session *, const litryn_live_report *,
                                      litryn_editor_problem *, size_t capacity);
/* The same list from its `first` problem: a caller of any number of problems reads it in windows.
 */
size_t litryn_editor_session_problems_from(const litryn_editor_session *,
                                           const litryn_live_report *, size_t first,
                                           litryn_editor_problem *, size_t capacity);

litryn_editor_checkpoint_info litryn_editor_session_checkpoints(const litryn_editor_session *);

litryn_result litryn_editor_session_create(litryn_allocator, litryn_u64 document,
                                           const litryn_live_policy *, const void *, size_t,
                                           litryn_editor_session **);
/* Open with the project's files: a new session holding the source and every file at its path,
 * built and checked whole before the caller replaces anything (litryn_live_create_with_files).
 * Paths and the storage quota are checked before anything is allocated; on any refusal the
 * candidate is destroyed and *out is unchanged, and *refused (optional) is the index of the file
 * refused, else SIZE_MAX. The new document has empty history, no publication and no execution
 * consent. litryn_editor_session_create is the case without files. */
litryn_result litryn_editor_session_create_with_files(litryn_allocator, litryn_u64 document,
                                                      const litryn_live_policy *, const void *,
                                                      size_t, const litryn_live_file *files,
                                                      size_t count, size_t *refused,
                                                      litryn_editor_session **);
/* Decoded PNGs: immutable bytes that survive source/history changes until destruction. */
size_t litryn_editor_session_resource_count(const litryn_editor_session *);
/* Changes whenever the project's files change: a library, an image's or a font's, supplied or
 * acquired. A copy of the files is current while this is unchanged. */
litryn_u64 litryn_editor_session_files_generation(const litryn_editor_session *);
/* See litryn_live_library_supply. A library's own \\lua needs the same explicit trust. */
litryn_result litryn_editor_session_library_supply(litryn_editor_session *, const char *path,
                                                   const void *bytes, size_t length);
/* Declared dependencies and the byte identity each resolves to, as JSON. Runs nothing. */
litryn_result litryn_editor_session_library_state(litryn_editor_session *, litryn_u64 revision,
                                                  size_t cap, litryn_vector *out);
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
litryn_live_state litryn_editor_session_state(const litryn_editor_session *);
litryn_source_history_info litryn_editor_session_history(const litryn_editor_session *);
litryn_source_projection_info litryn_editor_session_projection(const litryn_editor_session *);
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

#endif
