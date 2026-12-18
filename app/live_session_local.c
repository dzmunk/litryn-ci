#include "authored_reuse.h"
#include "content_realize.h"
#include "live_session_internal.h"

/* What a splice inside a story's text states of nodes to the next evaluation
 * (litryn_document_local_edit): the identities of those it replaced, and the kept ones it gave
 * other handles. */

/* The nodes a splice inside root child `root_child`'s text makes anew: the root, its content, the
 * root child and its text (its Content argument), the last. */
#define STORY_NODES 4

static litryn_result story_nodes(const litryn_authored_result *authored, size_t root_child,
                                 litryn_authored_handle nodes[STORY_NODES])
{
    litryn_authored_node_info info;
    nodes[0] = litryn_authored_result_root(authored);
    litryn_result r = litryn_authored_result_root_content(authored, &nodes[1]);
    r = r == LITRYN_OK ? litryn_authored_result_child(authored, nodes[1], root_child, &nodes[2])
                       : r;
    r = r == LITRYN_OK ? litryn_authored_result_node(authored, nodes[2], &info) : r;
    nodes[3] = litryn_authored_handle_null();
    for (size_t i = 0; r == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry e;
        r = litryn_authored_result_entry(authored, nodes[2], i, &e);
        if (r == LITRYN_OK && e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            nodes[3] = e.target;
        }
    }
    return r == LITRYN_OK && !litryn_authored_handle_is_valid(nodes[3])
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : r;
}

/* The identities (1 + each handle) of the nodes of items [first, first + count) of root child
 * `root_child`'s text, appended to `out`. */
static litryn_result replaced_nodes(const litryn_authored_result *authored, size_t root_child,
                                    size_t first, size_t count, litryn_vector *out)
{
    litryn_authored_handle nodes[STORY_NODES];
    litryn_result r = story_nodes(authored, root_child, nodes);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_authored_handle item;
        r = litryn_authored_result_child(authored, nodes[STORY_NODES - 1], first + i, &item);
        r = r == LITRYN_OK ? litryn_content_item_nodes(authored, item, out) : r;
    }
    return r;
}

/* The kept nodes a splice of `was` into `now` (its replaced items those `work` names) gave other
 * handles, added to the statement's (litryn_document_local_edit.moved): those every splice makes
 * anew (story_nodes); and, as handles stay dense, when it made fewer
 * nodes than it replaced, the kept nodes holding the handles past the new count, which take the
 * free ones. */
static litryn_result move_kept(litryn_live_session *s, const litryn_authored_result *was,
                               const litryn_authored_result *now,
                               const litryn_authored_update_measurement *work)
{
    litryn_authored_handle after[STORY_NODES];
    litryn_authored_handle before[STORY_NODES];
    litryn_result r = story_nodes(was, work->body_story, before);
    r = r == LITRYN_OK ? story_nodes(now, work->body_story, after) : r;
    /* This edit's moves, kept apart from the statement's until all are known: each names
     * handles before it and after it. */
    litryn_vector_clear(&s->local_edit_moves);
    for (size_t i = 0; r == LITRYN_OK && i < STORY_NODES; ++i)
    {
        const litryn_content_node_move move = {.was = before[i], .now = after[i]};
        r = litryn_authored_handle_equal(before[i], after[i])
                ? LITRYN_OK
                : litryn_vector_append(&s->local_edit_moves, &move, 1);
    }
    const size_t old_count = litryn_authored_result_node_count(was);
    const size_t new_count = litryn_authored_result_node_count(now);
    litryn_vector_clear(&s->local_scratch);
    if (r == LITRYN_OK && new_count < old_count)
    {
        r = replaced_nodes(was, work->body_story, work->body_first, work->body_count,
                           &s->local_scratch);
    }
    const litryn_u64 *gone = s->local_scratch.data;
    for (size_t h = new_count; r == LITRYN_OK && h < old_count; ++h)
    {
        bool replaced = false;
        for (size_t i = 0; !replaced && i < s->local_scratch.length; ++i)
        {
            replaced = gone[i] == (litryn_u64)h + 1;
        }
        for (size_t i = 0; !replaced && i < STORY_NODES; ++i)
        {
            replaced = before[i].index == h;
        }
        litryn_authored_locator locator;
        litryn_content_node_move move = {.was = {(litryn_u32)h}};
        r = replaced ? LITRYN_OK : litryn_authored_locator_from_handle(was, move.was, &locator);
        r = r == LITRYN_OK && !replaced ? litryn_authored_locator_handle(now, locator, &move.now)
                                        : r;
        r = r == LITRYN_OK && !replaced ? litryn_vector_append(&s->local_edit_moves, &move, 1) : r;
    }
    /* Composed with the statement's: a node moved before moves on from where the last
     * publication named it; one first moved now is named so there. */
    const litryn_content_node_move *moves = s->local_edit_moves.data;
    const size_t known = s->local_moved.length;
    for (size_t k = 0; r == LITRYN_OK && k < s->local_edit_moves.length; ++k)
    {
        litryn_content_node_move *statement = s->local_moved.data;
        size_t at = 0;
        while (at < known && !litryn_authored_handle_equal(statement[at].now, moves[k].was))
        {
            ++at;
        }
        if (at < known)
        {
            statement[at].now = moves[k].now;
        }
        else
        {
            r = litryn_vector_append(&s->local_moved, &moves[k], 1);
        }
    }
    return r;
}

litryn_result litryn_live_local_nodes(litryn_live_session *s, const litryn_authored_result *was,
                                      const litryn_authored_result *now,
                                      const litryn_authored_update_measurement *work)
{
    if (!s->local.edited)
    {
        litryn_vector_clear(&s->local_nodes);
        litryn_vector_clear(&s->local_moved);
    }
    litryn_result r = move_kept(s, was, now, work);
    return r == LITRYN_OK && !s->local.edited
               ? replaced_nodes(was, work->body_story, work->body_first, work->body_count,
                                &s->local_nodes)
               : r;
}
