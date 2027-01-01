/* The formats of selected text (EDITING "Formatting"): the session's part, which finds the text a
 * selection reaches and reads what it shows, for the one planner of edit_format.h. */
#ifndef LITRYN_LIVE_SESSION_TEXT_FORMATS_H
#define LITRYN_LIVE_SESSION_TEXT_FORMATS_H

#include "edit_format.h"
#include "live_session_internal.h"

/* Whether a format can be asked of a selection: the session is edited natively, and the selection
 * is of the source's revision, which is published. */
litryn_result litryn_live_text_ready(const litryn_live_session *, litryn_live_format_selection);

/* The first and the last target whose text lies in the evaluated text [from, until), in `ends`;
 * false for none. The targets of text are in its order. */
bool litryn_live_targets_within(const litryn_forward_targets *, size_t from, size_t until,
                                size_t ends[2]);

/* The text a selection in Source reaches, as a page's selection of it, but for `source`, which is
 * as asked: that outside the notes where it reaches any, else the notes'. Its `owner` is NULL where
 * it is not one story's; a repeated text, which is one of the source, is its first composed copy.
 */
litryn_result litryn_live_source_reach(litryn_live_session *, litryn_authored_edit_selection,
                                       native_selection *out);

/* The text of one story a selection reaches. */
typedef struct litryn_live_text_place
{
    const litryn_native_presentation *owner;
    litryn_evaluated_snapshot view;
    litryn_authored_handle content;    /* The Content its text stands in. */
    size_t start, end;                 /* The selection in the source, */
    size_t logical_start, logical_end; /* and the evaluated text it reaches. */
    size_t target;                     /* The first target of that text. */
    /* Of a selection made on the page, where each end stands, and on what; and the place of the
     * words' own stop there, LITRYN_FORMAT_NONE where they have none that a selection of this text
     * takes, or the end is another paragraph's. */
    litryn_format_end ends[2];
    size_t own[2];
    litryn_authored_edit_post_kind kinds[2];
    litryn_forward_nearby near; /* Set by litryn_live_text_read. */
} litryn_live_text_place;

/* Where a selection of the page's text or of Source stands; *found false where it reaches no text
 * of one story, or no text that commands can go round. */
litryn_result litryn_live_text_place_get(litryn_live_session *, litryn_live_format_selection,
                                         litryn_live_text_place *out, bool *found);
/* Where a caret of the page stands: a place that selects nothing. */
litryn_result litryn_live_caret_place(litryn_live_session *, const native_selection *caret,
                                      litryn_live_text_place *out);

/* The text there with the commands round it (litryn_format_text_read), read again by what `place`
 * says of it: `place` stays where it is for as long as *out is used. */
litryn_result litryn_live_text_read(litryn_live_session *, litryn_live_text_place *place,
                                    bool compact, litryn_format_text *out);
/* Whether the ends of the selected text stand between two characters as they are displayed. */
litryn_result litryn_live_text_stands(const litryn_live_text_place *, const litryn_format_text *,
                                      bool *out);
/* The edits of the source as it stands that write a change made in the text
 * (litryn_format_text_edits), a literal group of prose left as it is written unless they write into
 * it. */
litryn_result litryn_live_text_edits(litryn_live_session *, litryn_format_text *,
                                     const litryn_format_change *change, litryn_vector *edits,
                                     litryn_vector *bytes, size_t selection[2],
                                     litryn_authored_edit_capability *capability);

/* The mappings of the evaluated text [from, until), from its start or, `back`, from its end: each
 * word and each space among an item's text as one of its own. */
typedef struct litryn_live_text_walk
{
    const litryn_evaluated_snapshot *view;
    size_t from, until;
    litryn_text_cursor items, mappings;
    bool back;
    size_t item;               /* The next item, or with `back` one past it. */
    size_t next, end;          /* What is left of the item read last. */
    size_t mapping;            /* The mapping read last, */
    litryn_text_mapping whole; /* the whole of it, */
    size_t left[2];            /* the text that is left of it, */
    litryn_text_mapping part;  /* and what was given of it last. */
} litryn_live_text_walk;

litryn_live_text_walk litryn_live_text_walk_start(const litryn_evaluated_snapshot *, size_t from,
                                                  size_t until, bool back);
/* The next mapping, of text written anywhere or made by a command; false past the last. */
bool litryn_live_text_walk_any(litryn_live_text_walk *, litryn_text_mapping *out);
/* The item of the mapping given last: for a word or a space among an item's text one that holds
 * nothing else. */
litryn_text_item litryn_live_text_walk_item(litryn_live_text_walk *);
/* Mapping `k` of such an item. */
litryn_text_mapping litryn_live_text_item_mapping(const litryn_evaluated_snapshot *,
                                                  litryn_text_cursor *, const litryn_text_item *,
                                                  size_t k);
/* The next one of text written in the source being edited. */
bool litryn_live_text_walk_next(litryn_live_text_walk *, litryn_text_mapping *out);

/* Whether context `at`, read last through the cursor, is one of those the whole text stands in: its
 * document's, its story's. */
bool litryn_live_text_encloses(const litryn_typography_store *, const litryn_typography_cursor *,
                               size_t at);

/* A property's record in a context: \\strike writes its line's as a decoration. */
const litryn_typography_provenance *litryn_live_text_record(const litryn_typography_context *,
                                                            litryn_typography_property);

/* Whether the end `at` of the selected words, their last with `last`, stands between two
 * characters as they are displayed, not in an escape, a character or a letter with its marks. */
litryn_result litryn_live_text_end(const litryn_live_text_place *, size_t at, bool last, bool *out);

/* Why none of the selected text takes a format: a part of a block of code, which takes one as a
 * whole; text with a problem; nothing selected; or what shows no format. */
litryn_authored_edit_capability litryn_live_text_refusal(const litryn_format_text *);

/* Sets what `change` reads: whether the selected words show what it asks, and what each command
 * round them gives (edit_format.h). */
litryn_result litryn_live_text_shown(litryn_live_session *, const litryn_live_text_place *,
                                     litryn_format_text *, const litryn_format_change *change);

/* The same for text typed at a caret, which the publication does not have yet: `t` is the text with
 * the typed words selected, and `held` the source's at the caret (place->start), which the context
 * `context` holds; command `k` of `t` is command `from[k]` of `held`, or none of its
 * (LITRYN_FORMAT_NONE). */
litryn_result litryn_live_text_typed(litryn_live_session *, const litryn_live_text_place *,
                                     litryn_format_text *held, size_t context,
                                     litryn_format_text *t, const size_t *from,
                                     const litryn_format_change *change);

/* The context the text of each command round the caret stands in, in `inside` by the command
 * (SIZE_MAX for one that is not round it), and in *round the one text outside them stands in. */
litryn_result litryn_live_text_contexts(litryn_live_session *, const litryn_live_text_place *,
                                        litryn_format_text *, size_t context, size_t *inside,
                                        size_t *round);

/* Whether the current source's graph has the style `named` for text: LITRYN_OK, else why not. */
litryn_result litryn_live_style_named(litryn_live_session *, litryn_source_id, const char *named);

/* The change that puts a mark on, or takes it off. */
litryn_format_change litryn_live_mark_change(litryn_authored_wrapper_kind kind, bool on);

/* Whether the selected text shows what `change` asks and takes it (*info, whose `set_on` and
 * `set_off` are then the same) and, to `apply`, the change made in one transaction: *update and
 * the selection it leaves, *post. A value is checked by its field's own check, `fields`. */
litryn_result litryn_live_text_format(litryn_live_session *, litryn_live_format_selection selected,
                                      const litryn_format_change *change, bool apply, bool compact,
                                      const litryn_live_paragraph_fields *fields,
                                      litryn_live_format_info *info, litryn_live_update *update,
                                      litryn_authored_edit_post_selection *post);

#endif
