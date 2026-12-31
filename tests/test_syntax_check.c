#include "test_syntax_check.h"
#include "test.h"
#include <assert.h>
#include <string.h>

litryn_syntax_node_record test_syntax_record(const litryn_syntax_tree *t, size_t id)
{
    litryn_syntax_node_record n = {0};
    size_t parent;
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_result r = litryn_syntax_tree_node(t, id, &n.info);
    assert(r == LITRYN_OK);
    r = litryn_syntax_tree_first_child(t, id, &n.first_child);
    assert(r == LITRYN_OK);
    r = litryn_syntax_tree_next_sibling(t, id, &n.next_sibling);
    assert(r == LITRYN_OK);
    (void)r;
    parent = litryn_syntax_parent_entry(t, litryn_syntax_entry(t, id));
    n.parent = LITRYN_SYNTAX_NONE;
    if (parent != LITRYN_SYNTAX_NONE)
    {
        litryn_blocks_prefix(&t->records, parent, prefix);
        n.parent = prefix[1];
    }
    n.last_child = LITRYN_SYNTAX_NONE;
    return n;
}

static bool token_equal(litryn_token a, litryn_token b)
{
    return a.kind == b.kind && a.punctuation == b.punctuation && a.start == b.start &&
           a.length == b.length;
}

static bool info_equal(litryn_syntax_node_info a, litryn_syntax_node_info b)
{
    return a.kind == b.kind && a.flags == b.flags && a.start == b.start && a.length == b.length &&
           a.child_count == b.child_count && a.slice_count == b.slice_count &&
           a.expected == b.expected && a.expected_byte == b.expected_byte;
}

bool test_syntax_equal(const litryn_syntax_tree *a, const litryn_syntax_tree *b)
{
    CHECK(a->source_length == b->source_length && a->root == b->root);
    CHECK(litryn_syntax_tree_node_count(a) == litryn_syntax_tree_node_count(b));
    CHECK(litryn_syntax_tree_ledger_count(a) == litryn_syntax_tree_ledger_count(b));
    CHECK(litryn_syntax_tree_diagnostic_count(a) == litryn_syntax_tree_diagnostic_count(b));
    /* Dense public IDs enumerate preorder in this representation; physical block
     * boundaries, reusable addresses, checkpoints, and allocation history ignored. */
    for (size_t i = 0; i < litryn_syntax_tree_node_count(a); ++i)
    {
        const litryn_syntax_node_record x = test_syntax_record(a, i);
        const litryn_syntax_node_record y = test_syntax_record(b, i);
        CHECK(info_equal(x.info, y.info));
        CHECK(x.parent == y.parent && x.first_child == y.first_child &&
              x.next_sibling == y.next_sibling);
        for (size_t j = 0; j < x.info.slice_count; ++j)
        {
            litryn_syntax_slice u;
            litryn_syntax_slice v;
            CHECK(litryn_syntax_tree_slice(a, i, j, &u) == LITRYN_OK);
            CHECK(litryn_syntax_tree_slice(b, i, j, &v) == LITRYN_OK);
            CHECK(u.token_index == v.token_index && u.start == v.start && u.length == v.length);
        }
    }
    for (size_t i = 0; i < litryn_syntax_tree_ledger_count(a); ++i)
    {
        litryn_token x;
        litryn_token y;
        CHECK(litryn_syntax_tree_ledger_token(a, i, &x) == LITRYN_OK);
        CHECK(litryn_syntax_tree_ledger_token(b, i, &y) == LITRYN_OK);
        CHECK(token_equal(x, y));
    }
    for (size_t i = 0; i < litryn_syntax_tree_diagnostic_count(a); ++i)
    {
        litryn_syntax_diagnostic x;
        litryn_syntax_diagnostic y;
        CHECK(litryn_syntax_tree_diagnostic(a, i, &x) == LITRYN_OK);
        CHECK(litryn_syntax_tree_diagnostic(b, i, &y) == LITRYN_OK);
        CHECK(x.code == y.code && x.node == y.node && x.start == y.start && x.length == y.length);
    }
    return true;
}

bool test_syntax_check(const litryn_syntax_tree *t, const litryn_source *source,
                       const litryn_token_stream *tokens, const void *bytes, size_t length)
{
    const unsigned char *expected = bytes;
    size_t visited = 0;
    size_t position = 0;
    size_t token_index = 0;
    size_t current = t->root;
    size_t ascended = 0;
    const size_t count = litryn_syntax_tree_node_count(t);
    CHECK(t->source_revision == litryn_source_revision(source));
    CHECK(t->source_revision == litryn_token_stream_source_revision(tokens));
    CHECK(t->source_length == length && length == litryn_source_length(source));
    CHECK(litryn_syntax_tree_ledger_count(t) == litryn_token_stream_count(tokens));
    CHECK(current == 0 && count != 0);
    CHECK(test_syntax_record(t, current).parent == LITRYN_SYNTAX_NONE);
    CHECK(test_syntax_record(t, current).info.kind == LITRYN_SYNTAX_SOURCE);
    CHECK(test_syntax_record(t, current).info.length == length);
    for (size_t i = 0; i < litryn_syntax_tree_ledger_count(t); ++i)
    {
        litryn_token original;
        litryn_token copied;
        CHECK(litryn_token_stream_get(tokens, i, &original) == LITRYN_OK);
        CHECK(litryn_syntax_tree_ledger_token(t, i, &copied) == LITRYN_OK);
        CHECK(token_equal(original, copied));
    }
    while (current != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_node_record n = test_syntax_record(t, current);
        const litryn_syntax_node_info info = n.info;
        const litryn_syntax_record *r = litryn_syntax_record_at(t, litryn_syntax_entry(t, current));
        size_t children = 0;
        size_t previous_end = info.start;
        size_t previous = LITRYN_SYNTAX_NONE;
        size_t reaching = n.first_child; /* The first child to end at or after previous_end. */
        CHECK(current == visited++ && visited <= count); /* preorder, no cycles/unreachable nodes */
        CHECK(info.start <= length && info.length <= length - info.start);
        CHECK(r->as.node.entries > 0 &&
              r->as.node.entries <= t->records.count - litryn_syntax_entry(t, current));
        CHECK(r->as.node.nodes > 0 && r->as.node.nodes <= count - current);
        if (info.kind == LITRYN_SYNTAX_MISSING)
        {
            CHECK(info.length == 0 && info.slice_count == 0 && info.child_count == 0);
            CHECK((info.flags & LITRYN_SYNTAX_FLAG_MISSING) != 0 &&
                  info.expected != LITRYN_SYNTAX_EXPECT_NOTHING);
        }
        for (size_t c = n.first_child; c != LITRYN_SYNTAX_NONE;)
        {
            const litryn_syntax_node_record child = test_syntax_record(t, c);
            CHECK(c < count && ++children <= count && child.parent == current);
            CHECK(child.info.start >= previous_end && child.info.start <= info.start + info.length);
            CHECK(child.info.length <= info.start + info.length - child.info.start);
            /* The lookups in the records' index find what this walk of every child does. */
            CHECK(litryn_syntax_previous_sibling(t, c) == previous);
            if (child.info.length != 0)
            {
                CHECK(litryn_syntax_child_reaching(t, current, child.info.start + 1) == c);
                reaching = c;
            }
            previous_end = child.info.start + child.info.length;
            CHECK(litryn_syntax_child_reaching(t, current, previous_end) == reaching);
            previous = c;
            c = child.next_sibling;
        }
        CHECK(children == info.child_count);
        CHECK(litryn_syntax_last_child(t, current) == previous);
        CHECK(litryn_syntax_child_reaching(t, current, info.start) == n.first_child);
        CHECK(litryn_syntax_child_reaching(t, current, info.start + info.length + 1) ==
              LITRYN_SYNTAX_NONE);
        if (n.first_child != LITRYN_SYNTAX_NONE)
        {
            CHECK(info.slice_count == 0);
        }
        else if (info.length > 0)
        {
            CHECK(info.slice_count > 0 && info.start == position);
        }
        for (size_t i = 0; i < info.slice_count; ++i)
        {
            litryn_syntax_slice slice;
            litryn_token token;
            unsigned char reconstructed[256];
            size_t copied = 0;
            CHECK(litryn_syntax_tree_slice(t, current, i, &slice) == LITRYN_OK);
            CHECK(slice.token_index == token_index && slice.start == position && slice.length > 0);
            CHECK(litryn_syntax_tree_ledger_token(t, token_index, &token) == LITRYN_OK);
            CHECK(slice.start >= token.start && slice.start - token.start < token.length);
            CHECK(slice.length <= token.length - (slice.start - token.start));
            CHECK(slice.length <= info.start + info.length - position);
            while (copied < slice.length)
            {
                const size_t take = slice.length - copied < sizeof(reconstructed)
                                        ? slice.length - copied
                                        : sizeof(reconstructed);
                CHECK(litryn_source_copy(source, t->source_revision, position + copied, take,
                                         reconstructed) == LITRYN_OK);
                CHECK(memcmp(reconstructed, expected + position + copied, take) == 0);
                copied += take;
            }
            position += slice.length;
            if (position == token.start + token.length)
            {
                ++token_index;
            }
        }
        if (info.slice_count != 0)
        {
            CHECK(position == info.start + info.length);
        }
        if (n.first_child != LITRYN_SYNTAX_NONE)
        {
            current = n.first_child;
            continue;
        }
        /* Each ascended record is read once for both its sibling and its parent. */
        for (litryn_syntax_node_record up = n;;)
        {
            if (up.next_sibling != LITRYN_SYNTAX_NONE)
            {
                current = up.next_sibling;
                break;
            }
            CHECK(++ascended <= count);
            current = up.parent;
            if (current == LITRYN_SYNTAX_NONE)
                break;
            up = test_syntax_record(t, current);
        }
    }
    CHECK(visited == count && position == length &&
          token_index == litryn_syntax_tree_ledger_count(t));
    for (size_t i = 0; i < litryn_syntax_tree_diagnostic_count(t); ++i)
    {
        litryn_syntax_diagnostic d;
        litryn_syntax_node_info owner;
        CHECK(litryn_syntax_tree_diagnostic(t, i, &d) == LITRYN_OK);
        CHECK(litryn_syntax_tree_node(t, d.node, &owner) == LITRYN_OK);
        CHECK((owner.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0 && d.start >= owner.start);
        CHECK(d.start <= owner.start + owner.length &&
              d.length <= owner.start + owner.length - d.start);
        /* Found by its place, or another of its code there is, whose node comes after. */
        const size_t found = litryn_syntax_diagnosed(t, d.code, d.start);
        CHECK(found != LITRYN_SYNTAX_NONE && found >= d.node);
        bool told = false;
        for (size_t k = i; k < litryn_syntax_tree_diagnostic_count(t) && !told; ++k)
        {
            litryn_syntax_diagnostic other;
            CHECK(litryn_syntax_tree_diagnostic(t, k, &other) == LITRYN_OK);
            told = other.code == d.code && other.start == d.start && other.node == found;
        }
        CHECK(told);
    }
    return true;
}
