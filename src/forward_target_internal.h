#ifndef LITRYN_FORWARD_TARGET_INTERNAL_H
#define LITRYN_FORWARD_TARGET_INTERNAL_H

#include "forward_targets.h"

/* Evidence shared by capture and planning. */
litryn_result litryn_forward_association(const litryn_evaluated_snapshot *v,
                                         const litryn_source *source,
                                         const litryn_authored_result *authored);
litryn_authored_text_edit_request
litryn_forward_edit_request(const litryn_evaluated_snapshot *v, const litryn_source *source,
                            const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_authored_handle text);

/* The planner and its evidence for one capture. */
typedef struct litryn_forward_answering
{
    litryn_allocator a;
    const litryn_evaluated_snapshot *v;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
    litryn_forward_limits limits; /* `planner_bytes` no more than the storage leaves. */
    bool direct;       /* The text's own words are edited, not those of forwarded inputs alone. */
    size_t content_of; /* Last authority resolved in this capture, initially SIZE_MAX. */
    litryn_authored_handle content;
} litryn_forward_answering;

/* Mappings and paragraph markers share the same fixed authority table and
 * authored snapshot throughout one capture. Never carry the lookup across
 * captures or use it for the planner's fresh dispatch check. */
static inline litryn_result litryn_forward_capture_content(litryn_forward_answering *c,
                                                           litryn_forward_targets *targets,
                                                           size_t authority,
                                                           litryn_authored_handle *out)
{
    if (authority == SIZE_MAX || c->content_of != authority)
    {
        const litryn_result s =
            litryn_visual_authority_content(targets, c->v, c->authored, authority, out);
        if (s != LITRYN_OK)
        {
            return s;
        }
        ++targets->work.compared;
        c->content_of = authority;
        c->content = *out;
    }
    else
    {
        *out = c->content;
    }
    return LITRYN_OK;
}

static inline litryn_result litryn_forward_charge(size_t *value, size_t n, size_t cap)
{
    if (*value > cap || n > cap - *value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *value += n;
    return LITRYN_OK;
}

/* `made` is a cursor to occurrences. */
litryn_result litryn_forward_note_scope(const litryn_evaluated_snapshot *v,
                                        litryn_text_cursor *made,
                                        const litryn_authored_result *authored, size_t occurrence,
                                        size_t *visits, size_t cap, litryn_authored_handle *out);

/* So many records a query may read of either kind: what it reads is charged after it
 * (litryn_forward_charge_query), and no query overruns what the capture has left. */
static inline litryn_result litryn_forward_query_records(const litryn_forward_answering *c,
                                                         const litryn_forward_targets *t,
                                                         size_t *records)
{
    *records = (c->limits.visits - t->visits) / 2;
    *records = *records < c->limits.planner_records ? *records : c->limits.planner_records;
    return *records ? LITRYN_OK : LITRYN_ERROR_LIMIT;
}

litryn_result litryn_forward_charge_query(const litryn_forward_answering *c,
                                          litryn_forward_targets *t,
                                          const litryn_authored_edit_measurement *work);

/* The authority giving words placed so, SIZE_MAX where they are not edited here: the text's own,
 * numbered after the forwarded inputs, or an input's that is shown once. `made` is a cursor to
 * occurrences. */
size_t litryn_forward_authority_of(const litryn_forward_answering *c, litryn_content_cursor *made,
                                   litryn_content_placement placed);

/* The caret line of a supplied body, a gap's among them, or an empty paragraph's marker in it. */
litryn_result litryn_forward_empty_place(const litryn_forward_answering *c,
                                         litryn_forward_targets *t, litryn_authored_handle content,
                                         litryn_forward_target *target, bool *found);

/* The target that paragraph `p` is itself, one the caret alone stands in, appended to `out`, its
 * numbers the text's: a blank line's, or an empty body's where nothing is written. None where it is
 * not edited here. `made` is a cursor to occurrences. */
litryn_result litryn_forward_capture_paragraph(litryn_forward_answering *c,
                                               litryn_forward_targets *t,
                                               const litryn_text_paragraph *p,
                                               litryn_content_cursor *made, litryn_vector *out);

/* The gaps of the forwarded inputs that are shown once and hold nothing: each stands where its
 * words would be seen, which what its call shows beside it tells, and in the chunk that shows
 * that. Found together for the chunks made with the same calls, between two cuts of the text
 * (litryn_text_build_cut), and of those kept for the last ones asked for. */
typedef struct litryn_forward_gaps
{
    size_t group; /* The first occurrence made after the first of the cuts, SIZE_MAX for none; */
    const litryn_text_nodes *nodes; /* those made with it. */
    litryn_vector vacant;           /* Their inputs that hold nothing, */
    litryn_vector evidence;         /* where each of them is shown, */
    litryn_vector placed;           /* and the gaps, in reading order, */
    size_t first, end;              /* of chunks [first, end). */
    size_t next, chunk; /* The next one litryn_forward_gaps_next gives, where it is of that. */
    litryn_text_cursor near;
    litryn_content_cursor made;
} litryn_forward_gaps;

litryn_result litryn_forward_gaps_init(litryn_forward_gaps *, litryn_allocator);
void litryn_forward_gaps_destroy(litryn_forward_gaps *);
/* The gaps of the chunk at `place` to come next, their numbers the text's. */
litryn_result litryn_forward_gaps_seek(const litryn_forward_answering *, litryn_forward_targets *,
                                       litryn_forward_gaps *, const litryn_text_place *place);
/* The next of them, no later than `until`: NULL for none left. Borrowed until another chunk is
 * sought. */
const litryn_forward_target *litryn_forward_gaps_next(litryn_forward_gaps *, size_t until);

#endif
