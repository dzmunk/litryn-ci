/* The editor session's state and the calls its files make into each other. */
#ifndef LITRYN_EDITOR_SESSION_INTERNAL_H
#define LITRYN_EDITOR_SESSION_INTERNAL_H

#include "editor_session.h"
#include "json.h"
#include "language_names.h"
#include <string.h>

#define LITRYN_EDITOR_ACK_COUNT 8u

typedef struct acknowledgement
{
    litryn_vector signature;
    litryn_editor_receipt receipt;
} acknowledgement;

/* Where a typing run stands in its words (EDITOR_APP "Typing and Undo"). */
typedef enum typing_state
{
    TYPING_START, /* No letter yet. */
    TYPING_WORD,  /* The last scalar typed after a letter was a letter. */
    TYPING_ENDED  /* A space or punctuation followed a letter: the next letter opens a step. */
} typing_state;

typedef struct checkpoint
{
    const litryn_source_text *text; /* Held. */
    litryn_u64 token;
    litryn_u64 revision;
} checkpoint;

/* Immutable session bytes and their projection form one lifetime. Preparation
 * owns both, even on failure, until finish transfers them to the session. */
typedef struct litryn_editor_snapshot
{
    litryn_source_projection *projection;
    litryn_source_text *text;
    litryn_source_projection_patch patch;
} litryn_editor_snapshot;

litryn_result litryn_editor_snapshot_prepare(litryn_editor_session *s, const litryn_source *source,
                                             const litryn_source_edit *edits, size_t count,
                                             litryn_editor_snapshot *p);
litryn_result litryn_editor_snapshot_open(litryn_editor_session *s, const void *bytes,
                                          size_t length);
void litryn_editor_snapshot_drop(litryn_source_projection *projection,
                                 const litryn_source_text *text);

struct litryn_editor_session
{
    litryn_allocator allocator;
    litryn_live_session *live;
    /* Restricted faces the person holds a licence to embed, by their files' SHA-256s, 32 bytes
     * each (litryn_editor_session_embedding_licensed): the host's, never the document's. */
    litryn_vector licensed;
    litryn_source_history *history;
    litryn_source_projection *projection;
    litryn_stage_work *work; /* litryn_live_native_policy.work: the projection's counts. */
    /* The document's bytes at its revision, which its source and publications share. */
    const litryn_source_text *text;
    size_t source_limit;
    size_t edit_limit;
    litryn_source_eol eol;
    litryn_u64 generation;
    litryn_u64 sequence;
    acknowledgement acknowledgements[LITRYN_EDITOR_ACK_COUNT];
    size_t ack_count;
    size_t ack_bytes;
    litryn_editor_command_kind command;
    size_t withdrawn; /* PARAGRAPH_LEAVE: the Undo steps it takes back. */
    checkpoint pending_export;
    checkpoint saved;
    checkpoint exported;
    litryn_u64 snapshot_sequence;
    litryn_source_projection_patch patch;
    /* The open typing run (EDITOR_APP "Typing and Undo"): the client's name for it (0 none), the
     * history content its newest step left, the byte where its text ends (or its deletions stand)
     * and its words' state, and whether its newest step deleted. */
    litryn_u64 typing_run;
    litryn_u64 typing_content;
    size_t typing_end;
    typing_state typing_state;
    bool typing_deleted;
    /* The command being executed when it is a typed insertion (its run and text) or a typed
     * deletion (its run, `deleting`). */
    litryn_u64 typing;
    const unsigned char *typed;
    size_t typed_length;
    bool deleting;
    /* The declared languages last read (litryn_editor_session_languages), kept while the bytes
     * around every `language` in the main file (languages_key) and the project's files
     * (languages_files, their generation) are as they were. */
    bool languages_known;
    litryn_u64 languages_files;
    litryn_vector languages_key, languages;
    /* What the file can name, as litryn_editor_session_language last read it, of the revision and
     * the project's files (their generation) then; revision 0 before. */
    litryn_language_scope names;
    litryn_u64 names_revision, names_files;
};

/* The document's settings live in its style, the `\\document` call's own properties over the
 * style its `style:` names, read through the publishing graph. Configuration authority is
 * reacquired independently of visual Text authority. */
typedef struct document_settings
{
    litryn_document_config config;
    litryn_composition_resolution resolution;
    litryn_publishing_report graph; /* Owned; released by document_release. */
    litryn_publishing_view view;
    const litryn_publishing_style *style; /* NULL without a `\\document` call. */
    litryn_source_id id;
} document_settings;

litryn_result litryn_editor_session_text_name(litryn_spelling *name,
                                              const litryn_editor_command *c);

litryn_result litryn_editor_session_edit_room(litryn_spelling *room, size_t names, size_t fixed,
                                              char **bytes, size_t *capacity);

litryn_result litryn_editor_session_signature(litryn_editor_session *s,
                                              const litryn_editor_command *c, litryn_vector *out);

litryn_result litryn_editor_session_table_edit_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_paragraph_level_command(litryn_editor_session *s,
                                                            const litryn_editor_command *c,
                                                            litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_element_style_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_link_edit_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_insert_command(litryn_editor_session *s,
                                                   const litryn_editor_command *c,
                                                   litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_flow_set_command(litryn_editor_session *s,
                                                     const litryn_editor_command *c,
                                                     litryn_live_update *out, unsigned *problem);

litryn_result litryn_editor_session_document_identity_command(litryn_editor_session *s,
                                                              const litryn_editor_command *c,
                                                              litryn_live_update *out);

litryn_result litryn_editor_session_exceptions_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_non_printing_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

litryn_result litryn_editor_session_page_numbering_command(litryn_editor_session *s,
                                                           const litryn_editor_command *c,
                                                           litryn_live_update *out);
litryn_result litryn_editor_session_margin_text_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out);
litryn_result litryn_editor_session_margin_typed_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

litryn_result litryn_editor_session_decoration_field_command(litryn_editor_session *s,
                                                             const litryn_editor_command *c,
                                                             litryn_live_update *out);

litryn_result litryn_editor_session_counter_style_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_live_update *out);

litryn_result litryn_editor_session_graphic_paint_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_live_update *out);

litryn_result litryn_editor_session_graphic_line_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

/* How many options a paragraph change of kind `what` names by number (litryn_editor_command's
 * frame_fields 3 a box's, 4 a list's, 5 a numbered element's, 6 its kind's counter), 0 for any
 * other kind. */
unsigned litryn_editor_session_paragraph_options(unsigned what);

unsigned litryn_editor_session_fill_problem(const litryn_publishing *p, bool fill,
                                            const char *value);

litryn_result litryn_editor_session_box_edit_command(litryn_editor_session *s,
                                                     const litryn_editor_command *c,
                                                     litryn_live_update *out, unsigned *problem);

litryn_result litryn_editor_session_apply_with_files(litryn_editor_session *s, litryn_u64 revision,
                                                     const litryn_source_edit *own,
                                                     size_t own_count,
                                                     const litryn_source_edit *others,
                                                     const litryn_u32 *entries, size_t count,
                                                     bool planned, litryn_live_update *out);

litryn_result litryn_editor_session_label_rename_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

litryn_result litryn_editor_session_figure_set_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_story_composition_command(litryn_editor_session *s,
                                                              const litryn_editor_command *c,
                                                              litryn_live_update *out);

litryn_result litryn_editor_session_story_style_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out);

litryn_result litryn_editor_session_style_copy_or_delete(litryn_editor_session *,
                                                         const litryn_editor_command *,
                                                         litryn_live_update *);
litryn_result litryn_editor_session_style_create_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

litryn_result litryn_editor_session_style_declaration_command(litryn_editor_session *s,
                                                              const litryn_editor_command *c,
                                                              litryn_live_update *out);

litryn_result litryn_editor_session_frame_geometry_command(litryn_editor_session *s,
                                                           const litryn_editor_command *c,
                                                           litryn_live_update *out);

litryn_result litryn_editor_session_frame_thread_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

/* *call_at: the source byte the moved object's call starts at once committed, else SIZE_MAX. */
litryn_result litryn_editor_session_free_move_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_live_update *out, size_t *call_at);

bool litryn_editor_session_text_object_option(const char *name);

/* *call_at: the source byte the object's call starts at once committed, else SIZE_MAX. */
litryn_result litryn_editor_session_text_object_set_command(litryn_editor_session *s,
                                                            const litryn_editor_command *c,
                                                            litryn_editor_receipt *receipt,
                                                            size_t *call_at);

/* An object written in text carried to the text position a drop names (EDITOR_APP "Objects in
 * text"), its anchor kept; *call_at, the source byte its call starts at there once committed,
 * else SIZE_MAX. */
litryn_result litryn_editor_session_text_object_move_command(litryn_editor_session *s,
                                                             const litryn_editor_command *c,
                                                             litryn_live_update *out,
                                                             size_t *call_at);

/* An object written in text, a \\figure included, deleted (EDITOR_APP "Objects in text"). */
litryn_result litryn_editor_session_text_object_delete_command(litryn_editor_session *s,
                                                               const litryn_editor_command *c,
                                                               litryn_live_update *out);

/* A graphic created, updated or deleted; *call_at, a shape drawn on a paginate's page: the source
 * byte its call starts at once committed, else SIZE_MAX. */
litryn_result litryn_editor_session_graphic_command(litryn_editor_session *s,
                                                    const litryn_editor_command *c,
                                                    litryn_live_update *out, size_t *call_at);

litryn_result litryn_editor_session_decorations_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out);

litryn_result litryn_editor_session_page_order_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_proposal_edits_resolve(litryn_editor_session *s,
                                                           const litryn_source_edit *edits,
                                                           size_t count, bool *resolves,
                                                           unsigned *problem);

litryn_result litryn_editor_session_proposal_resolves(litryn_editor_session *s,
                                                      const litryn_source_edit *edit,
                                                      bool *resolves, unsigned *problem);

litryn_result litryn_editor_session_value_command(litryn_editor_session *s,
                                                  const litryn_editor_command *c,
                                                  litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_image_group_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_tree_command(litryn_editor_session *s,
                                                 const litryn_editor_command *c,
                                                 litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_frame_record_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out);

litryn_result litryn_editor_session_frame_fit_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_editor_receipt *receipt);

/* The formats chosen for a command's typed text, as they are written, given to the live session
 * (litryn_live_typing_formats) until the caller ends them, whatever is returned
 * (litryn_editor_session_typing_formats_end). */
typedef struct litryn_editor_typing_formats
{
    litryn_vector formats; /* litryn_live_typing_format */
    litryn_held_text text;
} litryn_editor_typing_formats;

litryn_result litryn_editor_session_typing_formats(litryn_editor_session *,
                                                   const litryn_editor_command *,
                                                   litryn_editor_typing_formats *out);
void litryn_editor_session_typing_formats_end(litryn_editor_session *,
                                              litryn_editor_typing_formats *);

/* The selection a command on text is given for: the page's, or the range of Source it names. */
litryn_result litryn_editor_session_selected(const litryn_editor_session *s,
                                             const litryn_editor_command *c,
                                             litryn_live_format_selection *out);
/* The bytes [start, start + length) of the source at `revision` as the receipt's selection; false,
 * and nothing named, where its projection has no such places. */
bool litryn_editor_session_named_range(const litryn_editor_session *s, litryn_u64 revision,
                                       size_t start, size_t length, litryn_editor_receipt *receipt);
/* Why the edit just refused was, and where (litryn_live_edit_refused), in the receipt. */
void litryn_editor_session_named_refusal(const litryn_editor_session *s,
                                         litryn_editor_receipt *receipt);
litryn_result litryn_editor_session_format_command(litryn_editor_session *s,
                                                   const litryn_editor_command *c, bool apply,
                                                   litryn_editor_receipt *receipt);

void litryn_editor_session_document_release(document_settings *d);

litryn_result litryn_editor_session_document_acquire(litryn_editor_session *s, litryn_u64 revision,
                                                     document_settings *d);

litryn_result litryn_editor_session_language_acquire(litryn_editor_session *s,
                                                     const document_settings *d,
                                                     litryn_document_language *out);

bool litryn_editor_session_document_bare(const document_settings *d);

litryn_result litryn_editor_session_document_options(litryn_editor_session *s,
                                                     const document_settings *d,
                                                     litryn_u64 revision, const char *options,
                                                     char *bytes, size_t capacity,
                                                     litryn_source_edit *edits, size_t *count);

litryn_result litryn_editor_session_language_command(litryn_editor_session *s,
                                                     const litryn_editor_command *c,
                                                     litryn_live_update *out);

litryn_result litryn_editor_session_composition_record(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_live_update *out);

litryn_result litryn_editor_session_amounts_style_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_editor_receipt *receipt);

litryn_result litryn_editor_session_composition_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out);

bool litryn_editor_session_bytes_hold_lua(const unsigned char *bytes, size_t length, bool *uses);

litryn_result
litryn_editor_session_counted_entry(litryn_editor_session *s, litryn_live_edit_target target,
                                    litryn_publishing_report *graph, litryn_publishing_view *view,
                                    litryn_source_id *id, litryn_authored_handle *counted,
                                    const litryn_semantic_entry **entry);

/* Figure `ordinal` of the index, in logical order: how the figure commands name one; NULL past
 * the last. */
const litryn_semantic_entry *litryn_editor_figure_at(const litryn_semantic_index *x,
                                                     size_t ordinal);
const char *litryn_editor_session_counted_kind(const litryn_semantic_entry *entry,
                                               unsigned *command, unsigned *level);

litryn_result litryn_editor_session_lua_files(const litryn_editor_session *s, litryn_json_writer *);

static inline bool named(const char *id, const char *bytes, size_t length)
{
    return length && strlen(id) == length && !memcmp(id, bytes, length);
}

#endif
