#ifndef LITRYN_PLANNED_REVISION_H
#define LITRYN_PLANNED_REVISION_H

#include "authored_update.h"

/* A source and all that is read from it at its revision: its tokens, its syntax, and its authored
 * result with the sidecar that updates it. Borrowed. */
typedef struct litryn_revision
{
    litryn_source *source;
    litryn_source_id id;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
    const litryn_authored_sidecar *sidecar;
} litryn_revision;

/* What a committed transition makes of all that is read from the source: the tokens and the syntax
 * in place, the authored result and its sidecar beside the old ones, for the caller; and, into
 * `reread` unless it is NULL, what of the source the syntax was read again from
 * (litryn_syntax_evidence_reread). */
litryn_result litryn_revision_update(const litryn_revision *, const litryn_text_transition *,
                                     litryn_authored_result **out_authored,
                                     litryn_authored_sidecar **out_sidecar,
                                     litryn_authored_update_measurement *out_work,
                                     litryn_vector *reread);

/* The problems a revision's own text holds: its syntax diagnostics and the issues its lowering
 * located (a heading inside a formatting command, say). Neither is counted one by one. */
size_t litryn_revision_problems(const litryn_syntax_tree *, const litryn_authored_result *);
/* The same of a source lexed, parsed and lowered on its own: the control. */
litryn_result litryn_source_problems(litryn_allocator, const litryn_source *, litryn_source_id,
                                     size_t *out);

/* What planned edits make of a revision, read before anything commits. The commit that makes the
 * same edits takes it, so that an edit is parsed once. */
typedef struct litryn_planned_revision litryn_planned_revision;

/* The revision is as it was afterwards, whatever is returned. */
litryn_result litryn_planned_revision_make(litryn_allocator, const litryn_revision *now,
                                           const litryn_source_edit *edits, size_t count,
                                           litryn_planned_revision **out);
/* The same, the revision left standing at what the edits make, its source, its tokens and its
 * syntax, for a plan that is made there: until litryn_planned_revision_leave, which must follow
 * with the same `now` before anything else is done with the source. Nothing is lowered of a
 * revision without its authored result. */
litryn_result litryn_planned_revision_enter(litryn_allocator, const litryn_revision *now,
                                            const litryn_source_edit *edits, size_t count,
                                            litryn_planned_revision **out);
/* The revision that was entered goes on to what `edits` make there, its source, its tokens and its
 * syntax alone. Leaving it, which must follow whatever this returns, takes back all of them. */
litryn_result litryn_planned_revision_go_on(litryn_planned_revision *, const litryn_revision *now,
                                            const litryn_source_edit *edits, size_t count);
void litryn_planned_revision_leave(litryn_planned_revision *, const litryn_revision *now);
/* NULL is a no-op. */
void litryn_planned_revision_destroy(litryn_planned_revision *);

/* Problems before and after the edit. An unfinished argument list may take the next
 * text for an argument even when the number of problems stays the same. */
typedef struct litryn_edit_problems
{
    size_t before;
    size_t after;
    bool extends_arguments;
} litryn_edit_problems;

litryn_edit_problems litryn_planned_revision_problems(const litryn_planned_revision *);
/* What is lowered of the source they make, its owner's still. */
const litryn_authored_result *litryn_planned_revision_authored(const litryn_planned_revision *);
/* Whether these edits of that revision are the ones it was planned for; not of NULL. */
bool litryn_planned_revision_is(const litryn_planned_revision *, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count);
/* A single insertion. Do the given interior ends and its final end all fall in prose
 * in the same receiver, with no command or group running across an end? */
bool litryn_planned_revision_text_ends(const litryn_planned_revision *, const size_t *ends,
                                       size_t count);
/* The edits it was planned for have committed: as litryn_revision_update, without reading
 * anything again. What it is left with is what `now` was: it is destroyed all the same. */
void litryn_planned_revision_take(litryn_planned_revision *, const litryn_revision *now,
                                  litryn_authored_result **out_authored,
                                  litryn_authored_sidecar **out_sidecar,
                                  litryn_authored_update_measurement *out_work);
/* litryn_source_problems of the source as it stands and as the edits would make it: the control. */
litryn_result litryn_planned_problems(litryn_allocator, const litryn_revision *now,
                                      const litryn_source_edit *edits, size_t count,
                                      litryn_edit_problems *out);

#endif
