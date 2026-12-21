#include "parser_restart.h"

size_t litryn_parser_entry_start(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[0];
}

/* A restart checkpoint stores its lookahead dependency as a relative distance.
 * Reused successors keep that distance, so an edit inside an unchanged owner's
 * span (for example nested Content or a neutral Paragraph) would leave it stale.
 * Report whether the Content sibling following entry depends on lookahead that
 * began at or before position. */
static bool next_depends_through(const litryn_syntax_tree *t, size_t entry, size_t position)
{
    const size_t parent = litryn_syntax_parent_entry(t, entry);
    const size_t next = entry + litryn_syntax_record_at(t, entry)->as.node.entries;
    if (parent == LITRYN_SYNTAX_NONE || next >= t->records.count ||
        litryn_syntax_parent_entry(t, next) != parent)
    {
        return false;
    }
    const litryn_syntax_checkpoint *c = litryn_syntax_checkpoint_at(t, next);
    if (c == NULL || c->lookahead_dependency == 0)
    {
        return false;
    }
    const size_t start = litryn_parser_entry_start(t, next);
    return c->lookahead_dependency > start || start - c->lookahead_dependency <= position;
}

/* The same test at entry's level and every ancestor level. */
bool litryn_parser_successor_lookahead_crosses(const litryn_syntax_tree *t, size_t entry,
                                               size_t position)
{
    for (size_t e = entry; e != LITRYN_SYNTAX_NONE; e = litryn_syntax_parent_entry(t, e))
    {
        if (next_depends_through(t, e, position))
        {
            return true;
        }
    }
    return false;
}

static size_t island_start_local(const litryn_syntax_tree *t, size_t first, size_t end)
{
    size_t e;
    if (t->source_length == 0)
    {
        return LITRYN_SYNTAX_NONE;
    }
    e = litryn_blocks_find(&t->records, 0, first == 0 ? 0 : first - 1);
    while (e != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_record *r = litryn_syntax_record_at(t, e);
        const size_t parent = litryn_syntax_parent_entry(t, e);
        const size_t parent_end = parent == LITRYN_SYNTAX_NONE
                                      ? 0
                                      : litryn_parser_entry_start(t, parent) +
                                            litryn_syntax_record_at(t, parent)->as.node.length;
        if (litryn_syntax_checkpoint_at(t, e) != NULL &&
            (end < parent_end || (parent == 0 && end == parent_end)))
        {
            const litryn_syntax_checkpoint *dependency = litryn_syntax_checkpoint_at(t, e);
            if (dependency->lookahead_dependency != 0)
            {
                const size_t start = litryn_parser_entry_start(t, e);
                if (dependency->lookahead_dependency > start)
                {
                    return LITRYN_SYNTAX_NONE;
                }
                const size_t target = start - dependency->lookahead_dependency;
                e = litryn_blocks_find(&t->records, 0, target);
                while (e != LITRYN_SYNTAX_NONE && (litryn_parser_entry_start(t, e) != target ||
                                                   litryn_syntax_checkpoint_at(t, e) == NULL))
                {
                    e = litryn_syntax_parent_entry(t, e);
                }
                /* A dependency owner without its own recorded dependency still
                 * needs the preceding-child rule below: its predecessor decided
                 * where it ended by inspecting the owner's first line. */
                if (e == LITRYN_SYNTAX_NONE ||
                    litryn_syntax_checkpoint_at(t, e)->lookahead_dependency != 0)
                {
                    return e;
                }
                r = litryn_syntax_record_at(t, e);
            }
            const size_t start = litryn_parser_entry_start(t, e);
            /* Include a preceding Content child: suffix attachment can look
             * through an unconsumed trivia child into the edited region. */
            if (start != 0)
            {
                size_t previous = litryn_blocks_find(&t->records, 0, start - 1);
                while (previous != LITRYN_SYNTAX_NONE &&
                       litryn_syntax_record_at(t, previous)->as.node.depth > r->as.node.depth)
                {
                    previous = litryn_syntax_parent_entry(t, previous);
                }
                if (previous != LITRYN_SYNTAX_NONE &&
                    litryn_syntax_record_at(t, previous)->as.node.depth == r->as.node.depth &&
                    litryn_syntax_checkpoint_at(t, previous) != NULL)
                {
                    return previous;
                }
            }
            return e;
        }
        e = litryn_syntax_parent_entry(t, e);
    }
    return LITRYN_SYNTAX_NONE;
}

/* A checkpointed island start converges only at its own level. When a
 * following sibling at an ancestor level depends on lookahead through the edit,
 * restart at that ancestor's level so its successor checkpoints are recomputed. */
size_t litryn_parser_island_start(const litryn_syntax_tree *t, size_t first, size_t end)
{
    const size_t start = island_start_local(t, first, end);
    if (start == LITRYN_SYNTAX_NONE)
    {
        return start;
    }
    size_t wide = LITRYN_SYNTAX_NONE;
    for (size_t a = litryn_syntax_parent_entry(t, start); a != LITRYN_SYNTAX_NONE;
         a = litryn_syntax_parent_entry(t, a))
    {
        if (litryn_syntax_checkpoint_at(t, a) != NULL && next_depends_through(t, a, first))
        {
            wide = a;
        }
    }
    return wide == LITRYN_SYNTAX_NONE
               ? start
               : litryn_parser_island_start(t, litryn_parser_entry_start(t, wide), end);
}

size_t litryn_parser_content_island_start(const litryn_syntax_tree *tree, size_t owner,
                                          size_t start, size_t end)
{
    size_t entry = litryn_parser_island_start(tree, start, end);
    while (entry != LITRYN_SYNTAX_NONE)
    {
        const size_t parent = litryn_syntax_parent_entry(tree, entry);
        if (parent == owner)
        {
            return litryn_syntax_checkpoint_at(tree, entry) != NULL ? entry : LITRYN_SYNTAX_NONE;
        }
        if (parent == LITRYN_SYNTAX_NONE || litryn_syntax_record_at(tree, entry)->as.node.depth <=
                                                litryn_syntax_record_at(tree, owner)->as.node.depth)
        {
            break;
        }
        entry = parent;
    }
    if (start < tree->source_length)
    {
        entry = litryn_blocks_find(&tree->records, 0, start);
        while (entry != LITRYN_SYNTAX_NONE)
        {
            const size_t parent = litryn_syntax_parent_entry(tree, entry);
            if (parent == owner && litryn_syntax_checkpoint_at(tree, entry) != NULL)
            {
                return entry;
            }
            if (parent == LITRYN_SYNTAX_NONE ||
                litryn_syntax_record_at(tree, entry)->as.node.depth <=
                    litryn_syntax_record_at(tree, owner)->as.node.depth)
            {
                break;
            }
            entry = parent;
        }
    }
    if (start == end)
    {
        const litryn_syntax_record *content = litryn_syntax_record_at(tree, owner);
        if (content != NULL && content->type == LITRYN_SYNTAX_RECORD_NODE &&
            content->as.node.kind == LITRYN_SYNTAX_CONTENT && content->as.node.children == 2 &&
            content->as.node.entries > content->as.node.metadata + 1)
        {
            const size_t closer = owner + content->as.node.entries - 1;
            const litryn_syntax_record *record = litryn_syntax_record_at(tree, closer);
            if (record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
                record->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                litryn_syntax_parent_entry(tree, closer) == owner &&
                litryn_parser_entry_start(tree, closer) == start)
            {
                return closer;
            }
        }
    }
    return LITRYN_SYNTAX_NONE;
}

bool litryn_parser_node_has_diagnostic(const litryn_syntax_tree *tree, size_t entry)
{
    const litryn_syntax_record *node = litryn_syntax_record_at(tree, entry);
    if (node == NULL || node->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        return true;
    }
    for (size_t i = 1; i <= node->as.node.metadata; ++i)
    {
        const litryn_syntax_record *metadata = litryn_syntax_record_at(tree, entry + i);
        if (metadata == NULL || metadata->type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
        {
            return true;
        }
    }
    return false;
}

bool litryn_parser_can_update_content_islands(const litryn_syntax_tree *tree,
                                              const litryn_text_transition *transition,
                                              size_t *out_owner)
{
    size_t owner = LITRYN_SYNTAX_NONE;
    for (size_t i = 0; i < transition->count; ++i)
    {
        const litryn_text_change change = transition->changes[i];
        size_t entry = LITRYN_SYNTAX_NONE;
        if (change.old_length == 0 && change.old_start < tree->source_length)
        {
            size_t candidate = litryn_blocks_find(&tree->records, 0, change.old_start);
            while (candidate != LITRYN_SYNTAX_NONE)
            {
                const litryn_syntax_record *record = litryn_syntax_record_at(tree, candidate);
                if (record->type == LITRYN_SYNTAX_RECORD_NODE &&
                    record->as.node.kind == LITRYN_SYNTAX_CONTENT)
                {
                    /* At a body's closing delimiter the byte on the right
                     * belongs to the shell. Restart inside its Content at
                     * the preceding checkpoint (or the empty body's start).
                     * The island must still meet this exact closer. */
                    const size_t closer = candidate + record->as.node.entries - 1;
                    const litryn_syntax_record *last = litryn_syntax_record_at(tree, closer);
                    if (last->type == LITRYN_SYNTAX_RECORD_NODE &&
                        last->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                        litryn_syntax_parent_entry(tree, closer) == candidate &&
                        litryn_parser_entry_start(tree, closer) == change.old_start)
                    {
                        entry = closer;
                        break;
                    }
                }
                candidate = litryn_syntax_parent_entry(tree, candidate);
            }
        }
        if (entry == LITRYN_SYNTAX_NONE && change.old_start < tree->source_length)
        {
            size_t candidate = litryn_blocks_find(&tree->records, 0, change.old_start);
            while (candidate != LITRYN_SYNTAX_NONE)
            {
                const size_t candidate_parent = litryn_syntax_parent_entry(tree, candidate);
                if (litryn_syntax_checkpoint_at(tree, candidate) != NULL &&
                    candidate_parent != LITRYN_SYNTAX_NONE &&
                    (litryn_syntax_record_at(tree, candidate_parent)->as.node.kind ==
                         LITRYN_SYNTAX_SOURCE ||
                     litryn_syntax_record_at(tree, candidate_parent)->as.node.kind ==
                         LITRYN_SYNTAX_CONTENT))
                {
                    entry = candidate;
                    break;
                }
                candidate = candidate_parent;
            }
        }
        if (entry == LITRYN_SYNTAX_NONE)
        {
            entry = litryn_parser_island_start(tree, change.old_start,
                                               change.old_start + change.old_length);
        }
        const size_t parent = entry == LITRYN_SYNTAX_NONE ? LITRYN_SYNTAX_NONE
                                                          : litryn_syntax_parent_entry(tree, entry);
        if (parent == LITRYN_SYNTAX_NONE ||
            (litryn_syntax_record_at(tree, parent)->as.node.kind != LITRYN_SYNTAX_SOURCE &&
             litryn_syntax_record_at(tree, parent)->as.node.kind != LITRYN_SYNTAX_CONTENT) ||
            (owner != LITRYN_SYNTAX_NONE && owner != parent))
        {
            return false;
        }
        owner = parent;
    }
    if (owner != 0)
    {
        for (size_t entry = owner; entry != LITRYN_SYNTAX_NONE;
             entry = litryn_syntax_parent_entry(tree, entry))
        {
            if (litryn_parser_node_has_diagnostic(tree, entry))
            {
                return false;
            }
        }
    }
    if (owner != 0 &&
        litryn_parser_successor_lookahead_crosses(tree, owner, transition->changes[0].old_start))
    {
        return false;
    }
    *out_owner = owner;
    return true;
}
