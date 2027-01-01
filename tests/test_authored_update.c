#include "authored_check.h"
#include "authored_lower.h"
#include "authored_origin.h"
#include "authored_reads.h"
#include "authored_reuse_hooks.h"
#include "authored_update.h"
#include "command_names.h"
#include "syntax_internal.h"
#include "test.h"
#include "test_syntax_check.h"
#include <stdlib.h>
#include <string.h>

#define SOURCE_ID UINT64_C(817)

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *result;
    litryn_authored_sidecar *sidecar;
} fixture;

static void destroy_fixture(fixture *f)
{
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->result);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
    *f = (fixture){0};
}

static bool build_fixture(fixture *f, const void *bytes, size_t length, litryn_allocator allocator)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(allocator, bytes, length, &f->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 1) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->tokens->tokens) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->syntax->records) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->syntax->ledger) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f->source, f->syntax,
                                            (litryn_source_id){SOURCE_ID}, &f->result, &f->sidecar,
                                            NULL) == LITRYN_OK);
    return true;
}

/* Whether the store holds its result, so that an edit after it may be local. */
static bool stored(const fixture *f)
{
    return f->result->backend == LITRYN_AUTHORED_BACKEND_REUSE_PROOF;
}

#include "authored_changes_checks.h"

/* The present source beside a result that was or is made from it. */
static bool read_now(const fixture *f, litryn_authored_result *result, read_result *out)
{
    const size_t length = litryn_source_length(f->source);
    *out = (read_result){.result = result, .bytes = malloc(length + 1), .length = length};
    CHECK(out->bytes != NULL);
    CHECK(litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length, out->bytes) ==
          LITRYN_OK);
    return true;
}

static bool oracle_equal(const fixture *f)
{
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *oracle = NULL;
    bool equal = false;
    const litryn_allocator a = litryn_allocator_system();
    const litryn_u64 revision = litryn_source_revision(f->source);
    CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, f->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, f->source, tokens, revision) == LITRYN_OK);
    CHECK(test_syntax_equal(f->syntax, syntax));
    CHECK(litryn_authored_lower_full(a, f->source, syntax, (litryn_source_id){SOURCE_ID},
                                     &oracle) == LITRYN_OK);
    CHECK(litryn_authored_result_check(f->result) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(f->result, oracle, &equal) == LITRYN_OK && equal);
    litryn_authored_result_destroy(oracle);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    return true;
}

/* Whether a node's own bytes hold a change, `start` and `length` its bytes in that result. */
static bool holds_change(const litryn_authored_result *r, litryn_authored_handle node, size_t start,
                         size_t length)
{
    litryn_authored_origin own;
    return litryn_authored_result_whole(r, node, &own) == LITRYN_OK && own.start <= start &&
           start + length <= own.start + own.length;
}

/* What a node holds at `i`: of its children, then of its entries. */
static bool held_node(const litryn_authored_result *r, litryn_authored_handle node, size_t i,
                      litryn_authored_entry *out)
{
    litryn_authored_node_info info;
    *out = (litryn_authored_entry){.kind = LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT};
    return litryn_authored_result_node(r, node, &info) == LITRYN_OK &&
           (i < info.child_count
                ? litryn_authored_result_child(r, node, i, &out->target)
                : litryn_authored_result_entry(r, node, i - info.child_count, out)) == LITRYN_OK;
}

/* Whether a child or a body of `node`, what it holds at `i`, holds a change. */
static bool inner_holds_change(const litryn_authored_result *r, litryn_authored_handle node,
                               size_t i, size_t start, size_t length)
{
    litryn_authored_entry inner;
    return held_node(r, node, i, &inner) && inner.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
           holds_change(r, inner.target, start, length);
}

/* A node of the text met by a change: whether its own bytes hold it before and after, and whether
 * one of its children does or, of a construct of the language, its body: the one at that place,
 * which may be another node now. */
static bool meets_change(const litryn_authored_result *was, const litryn_authored_result *now,
                         litryn_authored_handle node, const litryn_text_change *c, size_t at,
                         bool *holds, bool *inside)
{
    litryn_authored_node_info info;
    litryn_authored_construct_info call = {.core_form = LITRYN_AUTHORED_CORE_NONE};
    *inside = false;
    *holds = holds_change(was, node, c->old_start, c->old_length) &&
             holds_change(now, node, at, c->new_length);
    CHECK(litryn_authored_result_node(was, node, &info) == LITRYN_OK);
    CHECK(info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
          litryn_authored_result_construct(was, node, &call) == LITRYN_OK);
    const size_t entries = call.core_form != LITRYN_AUTHORED_CORE_NONE ? info.entry_count : 0;
    for (size_t i = 0; *holds && !*inside && i < info.child_count + entries; ++i)
    {
        *inside = inner_holds_change(was, node, i, c->old_start, c->old_length) &&
                  inner_holds_change(now, node, i, at, c->new_length);
    }
    return true;
}

/* Whether what a node both results have says of itself allows it to be the same: no issue of its
 * own, and a construct is as complete as it was. */
static bool says_the_same(const read_result *was, const read_result *now, litryn_authored_handle h)
{
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    litryn_authored_construct_info x = {0};
    litryn_authored_construct_info y = {0};
    CHECK(litryn_authored_result_node(was->result, h, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_node(now->result, h, &b) == LITRYN_OK);
    if (a.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        CHECK(litryn_authored_result_construct(was->result, h, &x) == LITRYN_OK);
        CHECK(litryn_authored_result_construct(now->result, h, &y) == LITRYN_OK);
    }
    return a.issue_count + b.issue_count == 0 && x.complete == y.complete;
}

/* Whether change `c` lies past what mark `h` is called by, in its text. */
static bool in_mark_text(const read_result *was, litryn_authored_handle h,
                         const litryn_text_change *c)
{
    litryn_authored_origin o;
    for (size_t i = 0; litryn_authored_result_origin(was->result, h, i, &o) == LITRYN_OK; ++i)
    {
        if (o.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            return o.start <= c->old_start;
        }
    }
    return false;
}

/* Whether node `h` says nothing at change `c` but what it holds: a body, or a paragraph or a mark
 * whose children stand as a body's do. */
static bool holds_a_list(const read_result *was, const read_result *now, litryn_authored_handle h,
                         litryn_authored_kind kind, const litryn_text_change *c)
{
    return kind == LITRYN_AUTHORED_CONTENT ||
           ((kind == LITRYN_AUTHORED_PARAGRAPH ||
             (litryn_authored_is_mark(kind) && in_mark_text(was, h, c))) &&
            (litryn_authored_reuse_sequence(was->result, h) ||
             litryn_authored_reuse_sequence(now->result, h)));
}

/* The reader touches the outermost node that holds a change but not in a child or its body, unless
 * that says nothing itself or is the story: all of it, but of a paragraph, a mark or a construct
 * where it begins and the change, for what it holds may stand. No construct is touched whole for
 * what its body holds, unless that changes what it says of itself. */
static bool holders_are_touched(const read_result *was, const read_result *now,
                                const litryn_text_transition *t,
                                const litryn_authored_update_measurement *m)
{
    litryn_authored_handle content;
    litryn_authored_handle story;
    litryn_authored_handle text;
    litryn_authored_changes all;
    size_t growth = 0;
    CHECK(litryn_authored_result_root_content(was->result, &content) == LITRYN_OK);
    CHECK(litryn_authored_result_child(was->result, content, m->body_story, &story) == LITRYN_OK);
    CHECK(text_of(was->result, story, &text));
    CHECK(read_document_changes(was->result, now->result, text, &all) && all.stated);
    for (size_t k = 0; k < t->count; ++k)
    {
        const litryn_text_change *c = &t->changes[k];
        size_t round[2] = {SIZE_MAX, 0};
        bool whole = true;
        /* The outermost is told by its bytes, then what lies outside them is looked at. */
        for (int pass = 0; pass < 2; ++pass)
        {
            for (litryn_authored_handle h = litryn_authored_handle_null();
                 litryn_authored_result_next_node(was->result, &h);)
            {
                bool holds = false;
                bool inside = false;
                litryn_authored_node_info a;
                litryn_authored_origin own;
                CHECK(litryn_authored_result_node(was->result, h, &a) == LITRYN_OK);
                CHECK(meets_change(was->result, now->result, h, c, c->old_start + growth, &holds,
                                   &inside));
                if (!holds || holds_a_list(was, now, h, a.kind, c) ||
                    a.kind == LITRYN_AUTHORED_DOCUMENT || litryn_authored_handle_equal(h, story))
                {
                    continue;
                }
                CHECK(litryn_authored_result_whole(was->result, h, &own) == LITRYN_OK);
                const size_t end = own.start + own.length;
                if (pass == 0 && !inside)
                {
                    round[0] = own.start < round[0] ? own.start : round[0];
                    round[1] = end > round[1] ? end : round[1];
                    whole = whole && a.kind != LITRYN_AUTHORED_PARAGRAPH &&
                            a.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                            !litryn_authored_is_mark(a.kind);
                }
                CHECK(pass == 0 || t->count != 1 ||
                      a.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
                      (round[0] <= own.start && end <= round[1]) || !says_the_same(was, now, h) ||
                      !lies_in_touched(&all.touched, true, own.start, end));
            }
        }
        CHECK(round[1] == 0 ||
              lies_in_touched(&all.touched, true, round[0], whole ? round[1] : round[0] + 1));
        CHECK(round[1] == 0 ||
              lies_in_touched(&all.touched, true, c->old_start, c->old_start + c->old_length));
        growth += c->new_length - c->old_length;
    }
    litryn_authored_changes_destroy(&all);
    return true;
}

/* Whether two nodes have the same origins, those of the second `moved` on. */
static bool origins_moved(const litryn_authored_result *was, litryn_authored_handle a,
                          const litryn_authored_result *now, litryn_authored_handle b, size_t moved)
{
    litryn_authored_node_info x;
    litryn_authored_node_info y;
    CHECK(litryn_authored_result_node(was, a, &x) == LITRYN_OK);
    CHECK(litryn_authored_result_node(now, b, &y) == LITRYN_OK);
    bool same = x.kind == y.kind && x.origin_count == y.origin_count;
    for (size_t i = 0; same && i < x.origin_count; ++i)
    {
        litryn_authored_origin o;
        litryn_authored_origin p;
        CHECK(litryn_authored_result_origin(was, a, i, &o) == LITRYN_OK);
        CHECK(litryn_authored_result_origin(now, b, i, &p) == LITRYN_OK);
        o.start += moved;
        same = litryn_authored_origin_same(o, p);
    }
    return same;
}

/* Whether node `b` says what `a` said, neither with an issue of its own: it stands `moved` on, and
 * so does each node it holds. */
static bool says_it_moved(const litryn_authored_result *was, litryn_authored_handle a,
                          const litryn_authored_result *now, litryn_authored_handle b, size_t moved)
{
    litryn_authored_node_info x;
    litryn_authored_node_info y;
    CHECK(litryn_authored_result_node(was, a, &x) == LITRYN_OK);
    CHECK(litryn_authored_result_node(now, b, &y) == LITRYN_OK);
    bool same = ((x.flags ^ y.flags) & ~LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) == 0 &&
                x.issue_count + y.issue_count == 0 && x.child_count == y.child_count &&
                x.entry_count == y.entry_count && origins_moved(was, a, now, b, moved);
    if (same && x.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info c;
        litryn_authored_construct_info d;
        CHECK(litryn_authored_result_construct(was, a, &c) == LITRYN_OK);
        CHECK(litryn_authored_result_construct(now, b, &d) == LITRYN_OK);
        same = c.core_form == d.core_form; /* A \\group in text is one, and on a page another. */
    }
    if (same && x.kind == LITRYN_AUTHORED_TEXT)
    {
        litryn_authored_text_fragment c;
        litryn_authored_text_fragment d;
        CHECK(litryn_authored_result_text_fragment(was, a, 0, &c) == LITRYN_OK);
        CHECK(litryn_authored_result_text_fragment(now, b, 0, &d) == LITRYN_OK);
        same = c.kind == d.kind; /* Words of prose, and as a line of a literal. */
    }
    for (size_t i = 0; same && i < x.child_count + x.entry_count; ++i)
    {
        litryn_authored_entry c;
        litryn_authored_entry d;
        CHECK(held_node(was, a, i, &c) && held_node(now, b, i, &d));
        same = c.kind == d.kind && origins_moved(was, c.target, now, d.target, moved);
    }
    return same;
}

/* A node the edit left alone, with a change neither in it nor beside it, is made again under a
 * removed node's handle, its own unless the node at its place had its shape: never under a new one.
 */
static bool left_alone_take_no_new_handle(const read_result *was, const read_result *now,
                                          const litryn_text_transition *t)
{
    const size_t count = litryn_authored_result_node_count(was->result);
    const size_t made = litryn_authored_result_node_count(now->result);
    for (litryn_authored_handle h = litryn_authored_handle_null();
         made != count && litryn_authored_result_next_node(was->result, &h);)
    {
        litryn_authored_origin own;
        size_t moved = 0; /* Modular. */
        bool alone = !litryn_authored_reuse_node_live(now->result, h.index) &&
                     litryn_authored_result_whole(was->result, h, &own) == LITRYN_OK;
        for (size_t k = 0; alone && k < t->count; ++k)
        {
            const litryn_text_change *c = &t->changes[k];
            alone =
                c->old_start + c->old_length < own.start || own.start + own.length < c->old_start;
            moved += c->old_start < own.start ? c->new_length - c->old_length : 0;
        }
        litryn_authored_handle n = {.index = (litryn_u32)count - 1};
        while (alone && litryn_authored_result_next_node(now->result, &n))
        {
            CHECK(!says_it_moved(was->result, h, now->result, n, moved));
        }
    }
    return true;
}

/* The next node from `*at` on that holds a Lua body: its own bytes, that body's among them. */
static bool next_lua(const read_result *r, litryn_authored_handle *at, litryn_authored_origin *own)
{
    while (litryn_authored_result_next_node(r->result, at))
    {
        litryn_authored_node_info info;
        bool lua = false;
        CHECK(litryn_authored_result_node(r->result, *at, &info) == LITRYN_OK);
        for (size_t i = 0; !lua && i < info.origin_count; ++i)
        {
            litryn_authored_origin o;
            CHECK(litryn_authored_result_origin(r->result, *at, i, &o) == LITRYN_OK);
            lua = o.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY;
        }
        if (lua)
        {
            return litryn_authored_result_whole(r->result, *at, own) == LITRYN_OK;
        }
    }
    return false;
}

/* The bytes of every node holding a Lua body, in the order of their handles, which a splice that
 * replaces and makes none and lies in none leaves as they are. */
static bool lua_stands(const read_result *was, const read_result *now)
{
    litryn_authored_handle a = litryn_authored_handle_null();
    litryn_authored_handle b = litryn_authored_handle_null();
    litryn_authored_origin x;
    litryn_authored_origin y;
    bool more = next_lua(was, &a, &x);
    CHECK(next_lua(now, &b, &y) == more);
    while (more)
    {
        CHECK(litryn_authored_handle_equal(a, b) && x.length == y.length &&
              !memcmp(was->bytes + x.start, now->bytes + y.start, x.length));
        more = next_lua(was, &a, &x);
        CHECK(next_lua(now, &b, &y) == more);
    }
    return true;
}

/* What the reader states of a step: all of it where the two results share their storage. */
static bool step_is_stated(const read_result *was, const read_result *now,
                           const litryn_text_transition *t,
                           const litryn_authored_update_measurement *m)
{
    size_t touched = 0;
    if (m->reason != LITRYN_AUTHORED_UPDATE_LOCAL || m->storage.renumbered)
    {
        CHECK(changes_unstated(was, now) && changes_unstated(now, was));
        return true;
    }
    const size_t stride = now->length / 4096 + 1;
    CHECK(changes_hold(was, now, litryn_authored_handle_null(), stride, &touched));
    CHECK(changes_hold(now, was, litryn_authored_handle_null(), stride, &touched));
    CHECK(!m->body_spliced || holders_are_touched(was, now, t, m));
    CHECK(m->storage.lua_bodies_replaced != 0 || lua_stands(was, now));
    CHECK(left_alone_take_no_new_handle(was, now, t));
    return true;
}

static bool step(fixture *f, size_t start, size_t removed, const void *bytes, size_t length,
                 int expected_reason, litryn_authored_update_measurement *measurement)
{
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t old_length = litryn_source_length(f->source);
    const litryn_source_edit edit = {start, removed, bytes, length};
    const litryn_text_change change = {start, removed, length};
    const litryn_text_transition transition = {
        revision, revision + 1, old_length, old_length - removed + length, &change, 1};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement m;
    read_result was;
    read_result now;
    CHECK(read_now(f, f->result, &was));
    CHECK(litryn_source_apply(f->source, revision, &edit, 1) == LITRYN_OK);
    if (litryn_source_revision(f->source) == revision)
    {
        free(was.bytes);
        return true;
    }
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->tokens->tokens) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->syntax->records) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->syntax->ledger) == LITRYN_OK);
    const litryn_result status = litryn_authored_update(f->result, f->sidecar, f->source, f->syntax,
                                                        (litryn_source_id){SOURCE_ID}, &transition,
                                                        evidence, &result, &sidecar, &m);
    if (status != LITRYN_OK)
        fprintf(stderr,
                "update status=%d reason=%d edit=%zu/%zu/%zu region=%zu/%zu -> %zu/%zu "
                "records=%zu..%zu\n",
                (int)status, (int)m.reason, start, removed, length,
                litryn_syntax_evidence_regions_const(evidence)[0].old_start,
                litryn_syntax_evidence_regions_const(evidence)[0].old_length,
                litryn_syntax_evidence_regions_const(evidence)[0].new_start,
                litryn_syntax_evidence_regions_const(evidence)[0].new_length,
                litryn_syntax_evidence_regions_const(evidence)[0].new_first,
                litryn_syntax_evidence_regions_const(evidence)[0].new_end);
    CHECK(status == LITRYN_OK);
    if (expected_reason >= 0 && (int)m.reason != expected_reason)
        fprintf(stderr, "expected reason %d got %d at edit %zu/%zu/%zu\n", expected_reason,
                (int)m.reason, start, removed, length);
    CHECK(expected_reason < 0 || (int)m.reason == expected_reason);
    CHECK(litryn_authored_result_check(f->result) == LITRYN_OK);
    litryn_authored_sidecar_destroy(f->sidecar);
    CHECK(read_now(f, result, &now) && step_is_stated(&was, &now, &transition, &m));
    free(was.bytes);
    free(now.bytes);
    litryn_authored_result_destroy(f->result);
    litryn_syntax_evidence_destroy(evidence);
    f->result = result;
    f->sidecar = sidecar;
    CHECK(oracle_equal(f));
    if (measurement != NULL)
        *measurement = m;
    return true;
}

static bool step_batch(fixture *f, const litryn_source_edit *edits, size_t count,
                       int expected_reason, size_t *out_regions,
                       litryn_authored_update_measurement *measurement)
{
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t old_length = litryn_source_length(f->source);
    litryn_text_change *changes = malloc(count * sizeof(*changes));
    size_t new_length = old_length;
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement m;
    CHECK(changes != NULL);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(edits[i].delete_length <= new_length);
        new_length = new_length - edits[i].delete_length + edits[i].insert_length;
        changes[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
    }
    const litryn_text_transition transition = {revision,   revision + 1, old_length,
                                               new_length, changes,      count};
    read_result was;
    read_result now;
    CHECK(read_now(f, f->result, &was));
    CHECK(litryn_source_apply(f->source, revision, edits, count) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->tokens->tokens) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->syntax->records) == LITRYN_OK);
    CHECK(litryn_blocks_check(&f->syntax->ledger) == LITRYN_OK);
    CHECK(litryn_syntax_evidence_validate(evidence, f->syntax, &transition) == LITRYN_OK);
    CHECK(litryn_authored_update(f->result, f->sidecar, f->source, f->syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence, &result,
                                 &sidecar, &m) == LITRYN_OK);
    if (expected_reason >= 0 && (int)m.reason != expected_reason)
    {
        fprintf(stderr, "batch expected reason %d got %d regions=%zu parser_full=%d\n",
                expected_reason, (int)m.reason, evidence->region_count, evidence->full_fallback);
        for (size_t i = 0; i < evidence->region_count; ++i)
        {
            const litryn_syntax_evidence_region r =
                litryn_syntax_evidence_regions_const(evidence)[i];
            fprintf(stderr, "  r%zu bytes=%zu/%zu -> %zu/%zu records=%zu..%zu\n", i, r.old_start,
                    r.old_length, r.new_start, r.new_length, r.new_first, r.new_end);
        }
    }
    CHECK(expected_reason < 0 || (int)m.reason == expected_reason);
    CHECK(m.evidence_regions == evidence->region_count);
    if (out_regions != NULL)
        *out_regions = evidence->region_count;
    CHECK(read_now(f, result, &now) && step_is_stated(&was, &now, &transition, &m));
    free(was.bytes);
    free(now.bytes);
    litryn_authored_result_destroy(f->result);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_syntax_evidence_destroy(evidence);
    free(changes);
    f->result = result;
    f->sidecar = sidecar;
    CHECK(oracle_equal(f));
    if (measurement != NULL)
        *measurement = m;
    return true;
}

static size_t find_bytes(const fixture *f, const char *needle)
{
    const size_t length = litryn_source_length(f->source);
    const size_t n = strlen(needle);
    unsigned char *bytes = malloc(length == 0 ? 1 : length);
    size_t found = SIZE_MAX;
    if (bytes != NULL && litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length,
                                            bytes) == LITRYN_OK)
        for (size_t i = 0; i + n <= length; ++i)
            if (memcmp(bytes + i, needle, n) == 0)
            {
                found = i;
                break;
            }
    free(bytes);
    if (found == SIZE_MAX)
    {
        fprintf(stderr, "missing required source fixture: %s\n", needle);
        exit(EXIT_FAILURE);
    }
    return found;
}

static size_t find_bytes_after(const fixture *f, const char *needle, size_t start)
{
    const size_t length = litryn_source_length(f->source);
    const size_t n = strlen(needle);
    unsigned char *bytes = malloc(length == 0 ? 1 : length);
    size_t found = SIZE_MAX;
    if (bytes != NULL && start <= length &&
        litryn_source_copy(f->source, litryn_source_revision(f->source), 0, length, bytes) ==
            LITRYN_OK)
        for (size_t i = start; i + n <= length; ++i)
            if (memcmp(bytes + i, needle, n) == 0)
            {
                found = i;
                break;
            }
    free(bytes);
    if (found == SIZE_MAX)
    {
        fprintf(stderr, "missing required source fixture: %s\n", needle);
        exit(EXIT_FAILURE);
    }
    return found;
}

static bool find_root_child_kind(const litryn_authored_result *result, litryn_authored_kind kind,
                                 litryn_authored_handle *out)
{
    litryn_authored_handle content;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_child(result, litryn_authored_result_root(result), 0, &content) ==
          LITRYN_OK);
    CHECK(litryn_authored_result_node(result, content, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        CHECK(litryn_authored_result_child(result, content, i, &child) == LITRYN_OK);
        CHECK(litryn_authored_result_node(result, child, &child_info) == LITRYN_OK);
        if (child_info.kind == kind)
        {
            *out = child;
            return true;
        }
    }
    return false;
}

static bool origin_is(const litryn_authored_result *r, litryn_authored_handle h,
                      litryn_authored_origin_role role, size_t start, size_t length);

static bool local_cases(void)
{
    fixture f;
    const char text[] =
        "Alpha.\n\nBeta.\n\nGamma.\n\n\\thing(width: 70%, height :  10000000cm / 2)\n\nOmega.\n";
    CHECK(build_fixture(&f, text, sizeof(text) - 1, litryn_allocator_system()));
    CHECK(step(&f, 2, 1, "phabet", 6, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "Beta"), 4, "\\strong{Beta}", 13, LITRYN_AUTHORED_UPDATE_LOCAL,
               NULL));
    CHECK(step(&f, find_bytes(&f, "70%"), 3, "75%", 3, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "/ 2"), 3, "/ 3 + 1", 7, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "Gamma"), 0, "New.\n\n", 6, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "New.\n\n"), 6, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "Gamma") + 2, 0, "\n\n", 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "Ga\n\n") + 2, 2, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, litryn_source_length(f.source), 0, "Last.", 5, LITRYN_AUTHORED_UPDATE_LOCAL,
               NULL));
    CHECK(step(&f, find_bytes(&f, "height :  ") + 10, strlen("10000000cm / 3 + 1"), "", 0,
               LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "height :  ") + 10, 0, "10000000cm / 2", 14, -1, NULL));
    destroy_fixture(&f);
    CHECK(build_fixture(&f, "", 0, litryn_allocator_system()));
    CHECK(step(&f, 0, 0, "Hello.", 6, LITRYN_AUTHORED_UPDATE_PARSER_FULL, NULL));
    CHECK(step(&f, 0, 6, "", 0, -1, NULL));
    destroy_fixture(&f);
    /* `\\-` means a hyphen when a hyphen follows and a soft hyphen otherwise: an edit to the byte
     * after it changes its meaning, and the update equals lowering the new bytes whole. */
    const char hyphens[] = "\\paginate(s){\nA\\--b and c\\-d.\n\nNext.\n}\n";
    CHECK(build_fixture(&f, hyphens, sizeof(hyphens) - 1, litryn_allocator_system()));
    CHECK(step(&f, find_bytes(&f, "A\\-") + 3, 0, "x", 1, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "A\\-") + 3, 1, "", 0, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "c\\-") + 3, 0, "-", 1, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "c\\-") + 3, 1, "", 0, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "A\\-") + 3, 1, "", 0, -1, NULL));
    destroy_fixture(&f);
    return true;
}

static bool presentation_owner_transitions(void)
{
    static const char *pairs[][2] = {
        {"before \\format{a\nb} after", "before \\format{a\n\nb} after"},
        {"\\format{a\n\nb}", "before \\format{a\n\nb}"},
        {"\\format(font-size: 9pt){x}", "\\scope(font-size: 9pt){x}"},
        {"\\format{a}", "\\format{a}{b}"},
        {"\\format{a}\n\n{b}", "\\format{a}\n-- [note] \n{b}"},
        {"\\format(font-weight: 700){a}", "\\format(font-weight: 400){a}"},

        {"\\paragraph{before \\format{inside} after}",
         "\\paragraph{before\n\\format{inside}\nafter}"},
        {"\\paragraph{before \\format{inside} after}",
         "\\paragraph{before\r\n\\format{inside}\r\nafter}"},
        {"\\paragraph{before \\widget{inside} after}",
         "\\paragraph{before\r\\widget{inside}\rafter}"},
        {"\\paragraph{before\n\\format{inside}\nafter}",
         "\\document\nbefore\n\\format{inside}\nafter "},
        {"\\paragraph{before\n\\format{inside}\nafter}", "\\box{before\n\\format{inside}\nafter}"},
        {"\\strong{before \\paragraph{kept} after}", "\\strong{before \\paragraph{kept} after"},
        {"\\strong{before\n\\format{inside}\nafter}",
         "\\strong{before\n\\paragraph{inside}\nafter}"},
        {"\\strong{body}", "\\strong(a: 1){body}"},
        {"\\document\n\\paragraph{Body} ", "\\paragraph{\\paragraph{Body}}"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        for (size_t direction = 0; direction < 2; ++direction)
        {
            const char *before = pairs[i][direction];
            const char *after = pairs[i][1 - direction];
            const size_t before_length = strlen(before);
            const size_t after_length = strlen(after);
            size_t prefix = 0;
            size_t suffix = 0;
            while (prefix < before_length && prefix < after_length &&
                   before[prefix] == after[prefix])
                ++prefix;
            while (suffix < before_length - prefix && suffix < after_length - prefix &&
                   before[before_length - suffix - 1] == after[after_length - suffix - 1])
                ++suffix;
            fixture f;
            CHECK(build_fixture(&f, before, before_length, litryn_allocator_system()));
            CHECK(oracle_equal(&f));
            CHECK(step(&f, prefix, before_length - prefix - suffix, after + prefix,
                       after_length - prefix - suffix, -1, NULL));
            destroy_fixture(&f);
        }
    fixture f;
    const char inline_body[] = "\\paragraph{before \\format{inside} after}";
    const litryn_source_edit newlines[] = {{17, 1, "\r\n", 2}, {32, 1, "\r\n", 2}};
    const litryn_source_edit spaces[] = {{17, 2, " ", 1}, {33, 2, " ", 1}};
    CHECK(build_fixture(&f, inline_body, sizeof(inline_body) - 1, litryn_allocator_system()));
    CHECK(step_batch(&f, newlines, 2, -1, NULL, NULL));
    CHECK(step_batch(&f, spaces, 2, -1, NULL, NULL));
    destroy_fixture(&f);
    return true;
}

static bool fallback_and_recovery(void)
{
    fixture f;
    const char initial[] = "First.\n\nSecond.\n\nLast.\n";
    CHECK(build_fixture(&f, initial, sizeof(initial) - 1, litryn_allocator_system()));
    CHECK(step(&f, 0, sizeof(initial) - 1, "\\document()\nBody \n", 18, -1, NULL));
    CHECK(stored(&f));
    CHECK(step(&f, find_bytes(&f, "Body") + 1, 1, "od", 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, 0, litryn_source_length(f.source), initial, sizeof(initial) - 1, -1, NULL));
    CHECK(stored(&f));
    CHECK(step(&f, 1, 1, "o", 1, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    const char definition[] = "\\tokens(body: 12pt)\n";
    CHECK(step(&f, 0, 0, definition, sizeof(definition) - 1, -1, NULL));
    CHECK(stored(&f));
    CHECK(step(&f, 0, sizeof(definition) - 1, "", 0, -1, NULL));
    CHECK(stored(&f));
    CHECK(step(&f, 0, 0, "-- comment\n", 11, -1, NULL));
    CHECK(stored(&f));
    CHECK(step(&f, 3, 7, "changed comment", 15, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "Second"), 6, "\\emph{Second", 12, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "\\emph{Second") + 12, 0, "}", 1, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "\\emph{Second}"), 13, "`@opaque()`,", 12, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "()`,") + 2, 1, "", 0, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "(),") + 2, 0, "`", 1, -1, NULL));
    destroy_fixture(&f);
    return true;
}

static bool configuration_updates(void)
{
    const char *states[] = {
        "Before.\n\nAfter.",
        "\\document\n\nBefore.\n\nAfter.",
        "Before.\n\n\\document(title: \"R\")\n\nAfter.",
        "Before.\n\nAfter.\n\n\\document(title: \"R\")",
        "Before.\n\n\\document(title: \"R\", title: \"S\")\n\nAfter.",
        "Before.\n\n\\document(1)\n\\document\n\nAfter.",
        "Before.\n\n\\document{Hidden}\n\nAfter.",
        "Before.\n\n\\document{\n\nAfter.",
        "Before.\n\n\\document\n{\n\nAfter.",
        "Before.\n\n\\x{\\document}\n\nAfter.",
        "Before.\n\n\\document\n\nAfter.",
        "Before.\n\n\\document\n\nAfter.\n\\document(title: \"S\")\n",
        "Before and more.\n\n\\document\n\nAfter.\n\\document(title: \"S\")\n",
        "Before and more.\n\n\\document\n\nAfter that.\n\\document(title: \"S\")\n",
        "Before and more.\n\n\\document\n\nAfter that.\n\\document(title: \"S\")\nLast.",
        ("\\document(1)Before and more.\n\n\\document\n\nAfter that.\n\\document(title: "
         "\"S\")\nLast."),
        "\\document(1)Before and more.\n\nAfter that.\n\\document(title: \"S\")\nLast.",
        "Before and more.\n\nAfter that.\n\\document(title: \"S\")\nLast.",
        "Before.\n\nAfter.",
    };
    const size_t counts[] = {0, 1, 1, 1, 1, 2, 1, 1, 1, 0, 1, 2, 2, 2, 2, 3, 2, 1, 0};
    const bool valid[] = {false, true,  true,  true,  false, false, false, false, false, false,
                          true,  false, false, false, false, false, false, true,  false};
    fixture f;
    CHECK(build_fixture(&f, states[0], strlen(states[0]), litryn_allocator_system()));
    for (size_t i = 1; i < sizeof(states) / sizeof(states[0]); ++i)
    {
        size_t a = 0;
        size_t tail = 0;
        size_t old = strlen(states[i - 1]);
        size_t next = strlen(states[i]);
        while (a < old && a < next && states[i - 1][a] == states[i][a])
            ++a;
        while (tail < old - a && tail < next - a &&
               states[i - 1][old - tail - 1] == states[i][next - tail - 1])
            ++tail;
        CHECK(step(&f, a, old - a - tail, states[i] + a, next - a - tail,
                   LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
        litryn_authored_configuration_info configuration;
        CHECK(litryn_authored_result_configuration(f.result, litryn_authored_result_root(f.result),
                                                   &configuration) == LITRYN_OK);
        CHECK(configuration.declaration_count == counts[i] &&
              configuration.structurally_valid == valid[i]);
        litryn_authored_handle content;
        CHECK(litryn_authored_result_root_content(f.result, &content) == LITRYN_OK);
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(oracle_equal(&f));
    }
    destroy_fixture(&f);
    const char configured[] = "\\document(title: \"Keep\")\n\nAlpha.\n\nMiddle.\n\nLast.\n";
    CHECK(build_fixture(&f, configured, sizeof(configured) - 1, litryn_allocator_system()));
    CHECK(stored(&f));
    for (size_t i = 0; i < 120; ++i)
    {
        const size_t position = find_bytes(&f, i % 2 == 0 ? "Al" : "La") + 2;
        const char byte = (char)('a' + i % 20);
        CHECK(step(&f, position, 1, &byte, 1, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    }
    const litryn_source_edit edits[] = {{find_bytes(&f, "Al") + 1, 1, "L", 1},
                                        {find_bytes(&f, "La") + 1, 1, "A", 1}};
    size_t regions;
    litryn_authored_update_measurement measurement;
    CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
    CHECK(regions == 2 && measurement.full_lower_calls == 0);
    CHECK(step(&f, find_bytes(&f, "Keep"), 4, "Retain", 6, LITRYN_AUTHORED_UPDATE_LOCAL,
               &measurement));
    CHECK(measurement.full_lower_calls == 0);
    destroy_fixture(&f);
    const unsigned char unusual[] = "\xef\xbb\xbf-- lead\r\n\\document\r\nA\0\xff.\r\n";
    CHECK(build_fixture(&f, "", 0, litryn_allocator_system()));
    for (size_t i = 0; i < sizeof(unusual) - 1; ++i)
        CHECK(step(&f, i, 0, unusual + i, 1, -1, NULL));
    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    CHECK(oracle_equal(&f));
    destroy_fixture(&f);
    return true;
}

static bool multiple_changes_and_missing_evidence(void)
{
    fixture f;
    const char bytes[] = "Alpha.\n\nBeta.\n\nGamma.\n";
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    for (size_t mode = 0; mode < 2; ++mode)
    {
        const litryn_u64 r = litryn_source_revision(f.source);
        const size_t n = litryn_source_length(f.source);
        const litryn_source_edit edits[2] = {{1, 1, "X", 1}, {10, 1, "Y", 1}};
        const litryn_text_change changes[2] = {{1, 1, 1}, {10, 1, 1}};
        const litryn_text_transition t = {r, r + 1, n, n, changes, mode == 0 ? 2 : 1};
        litryn_syntax_evidence *e = NULL;
        litryn_authored_result *next = NULL;
        litryn_authored_sidecar *sidecar = NULL;
        litryn_authored_update_measurement m;
        litryn_source_edit actual[2] = {edits[0], edits[1]};
        if (mode == 1)
            actual[0].insert = "Z";
        CHECK(litryn_source_apply(f.source, r, actual, t.count) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
        if (mode == 0)
            CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &t, &e) ==
                  LITRYN_OK);
        else
            CHECK(litryn_syntax_tree_update(f.syntax, f.source, f.tokens, &t) == LITRYN_OK);
        CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                     &m) == LITRYN_OK);
        CHECK(m.reason ==
              (mode == 0 ? LITRYN_AUTHORED_UPDATE_LOCAL : LITRYN_AUTHORED_UPDATE_NO_EVIDENCE));
        CHECK(m.full_lower_calls == (mode == 0 ? 0u : 1u));
        litryn_syntax_evidence_destroy(e);
        litryn_authored_result_destroy(f.result);
        litryn_authored_sidecar_destroy(f.sidecar);
        f.result = next;
        f.sidecar = sidecar;
        CHECK(oracle_equal(&f));
    }
    destroy_fixture(&f);
    return true;
}

static bool invalid_source_batches(void)
{
    const char bytes[] = "Alpha.\n\nBeta.\n";
    litryn_source *source = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), bytes, sizeof(bytes) - 1, &source) ==
          LITRYN_OK);
    {
        const litryn_source_edit edits[] = {{1, 3, "x", 1}, {2, 1, "y", 1}};
        CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    {
        const litryn_source_edit edits[] = {{1, 0, "x", 1}, {1, 0, "y", 1}};
        CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    {
        const litryn_source_edit edits[] = {{5, 1, "x", 1}, {1, 1, "y", 1}};
        CHECK(litryn_source_apply(source, 1, edits, 2) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    {
        const litryn_source_edit edit = {sizeof(bytes), 0, "x", 1};
        CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    {
        const litryn_source_edit edit = {1, 1, "l", 1};
        CHECK(litryn_source_apply(source, 1, &edit, 1) == LITRYN_OK);
        CHECK(litryn_source_revision(source) == 1 &&
              litryn_source_length(source) == sizeof(bytes) - 1);
    }
    litryn_source_destroy(source);
    return true;
}

static bool certified_batches(void)
{
    fixture f;
    size_t regions;
    litryn_authored_update_measurement measurement;
    const char initial[] =
        "Alpha world.\n\nBeta.\n\nGamma.\n\n\\thing(width: 70%, height :  10000000cm / 2)\n\n"
        "Omega.\n";
    CHECK(build_fixture(&f, initial, sizeof(initial) - 1, litryn_allocator_system()));
    {
        const litryn_source_edit edits[] = {{6, 0, "\\strong{", 8}, {11, 0, "}", 1}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 1 && measurement.normalized_regions == 1 &&
              measurement.full_lower_calls == 0);
    }
    {
        const size_t beta = find_bytes(&f, "Beta");
        const size_t omega = find_bytes(&f, "Omega");
        const litryn_source_edit edits[] = {{beta + 1, 1, "ETA", 3}, {omega + 1, 3, "", 0}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 2 && measurement.normalized_regions == 2 &&
              f.syntax->stats.records < litryn_syntax_tree_node_count(f.syntax) / 2);
    }
    {
        const size_t alpha = find_bytes(&f, "Alpha");
        const size_t gamma = find_bytes(&f, "Gamma");
        const litryn_source_edit edits[] = {{alpha, 0, "++", 2}, {gamma, 2, "", 0}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 2 && litryn_source_length(f.source) == sizeof(initial) - 1 + 9 - 1);
    }
    {
        const size_t width = find_bytes(&f, "70%");
        const size_t divisor = find_bytes(&f, "/ 2");
        const litryn_source_edit edits[] = {{width, 2, "85", 2}, {divisor + 2, 1, "3 + 1", 5}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 1 && measurement.normalized_regions == 1);
        litryn_authored_handle construct;
        litryn_authored_entry height;
        litryn_authored_entry expression;
        litryn_authored_entry left;
        litryn_authored_entry right;
        litryn_authored_operator op;
        CHECK(find_root_child_kind(f.result, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &construct));
        CHECK(origin_is(f.result, construct, LITRYN_AUTHORED_ORIGIN_NAME, find_bytes(&f, "thing"),
                        5));
        CHECK(litryn_authored_result_entry(f.result, construct, 1, &height) == LITRYN_OK);
        CHECK(origin_is(f.result, height.target, LITRYN_AUTHORED_ORIGIN_NAME,
                        find_bytes(&f, "height"), 6));
        CHECK(origin_is(f.result, height.target, LITRYN_AUTHORED_ORIGIN_OPERATOR,
                        find_bytes(&f, "height") + 7, 1));
        CHECK(litryn_authored_result_entry(f.result, height.target, 0, &expression) == LITRYN_OK);
        CHECK(litryn_authored_result_operator(f.result, expression.target, &op) == LITRYN_OK &&
              op == LITRYN_AUTHORED_OPERATOR_ADD);
        CHECK(litryn_authored_result_entry(f.result, expression.target, 0, &left) == LITRYN_OK);
        CHECK(litryn_authored_result_entry(f.result, expression.target, 1, &right) == LITRYN_OK);
        CHECK(left.kind == LITRYN_AUTHORED_ENTRY_OPERAND &&
              right.kind == LITRYN_AUTHORED_ENTRY_OPERAND);
        CHECK(origin_is(f.result, right.target, LITRYN_AUTHORED_ORIGIN_WHOLE,
                        find_bytes(&f, "3 + 1") + 4, 1));
    }
    destroy_fixture(&f);

    const char joined[] = "One line\ncontinued.\n\nOther.\n\nTail.\n";
    CHECK(build_fixture(&f, joined, sizeof(joined) - 1, litryn_allocator_system()));
    {
        const size_t newline = find_bytes(&f, "\ncontinued");
        const size_t tail = find_bytes(&f, "Tail");
        const litryn_source_edit edits[] = {{newline, 0, "\n", 1}, {tail, 1, "t", 1}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 2);
    }
    {
        const size_t separator = find_bytes(&f, "\n\ncontinued");
        const size_t other = find_bytes(&f, "Other");
        const litryn_source_edit edits[] = {{separator, 1, "", 0}, {other, 1, "T", 1}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
    }
    destroy_fixture(&f);

    const char supported[] = "Alpha.\n\nBeta.\n\nTail.\n";
    CHECK(build_fixture(&f, supported, sizeof(supported) - 1, litryn_allocator_system()));
    {
        const litryn_source_edit edits[] = {{0, 0, "First.\n\n", 8},
                                            {sizeof(supported) - 1, 0, "\nEnd.", 5}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 2);
        const size_t end = find_bytes(&f, "\nEnd.");
        const litryn_source_edit removals[] = {{0, 8, "", 0}, {end, 5, "", 0}};
        CHECK(step_batch(&f, removals, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
    }
    {
        const size_t tail = find_bytes(&f, "Tail");
        const char definition[] = "\\tokens(body: 12pt)\n";
        const litryn_source_edit edits[] = {{0, 0, definition, sizeof(definition) - 1},
                                            {tail, 1, "t", 1}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(measurement.full_lower_calls == 0 && stored(&f));
        CHECK(step(&f, 0, sizeof(definition) - 1, "", 0, -1, NULL));
        CHECK(stored(&f));
    }
    destroy_fixture(&f);

    const char history[] = "Alpha.\n\nBeta.\n\nGamma.\n\nTail.\n";
    CHECK(build_fixture(&f, history, sizeof(history) - 1, litryn_allocator_system()));
    for (size_t i = 0; i < 120; ++i)
    {
        const char first = (char)('a' + (i % 20));
        const char last = (char)('A' + (i % 20));
        litryn_source_edit edits[3] = {{1, 1, &first, 1}, {9, 1, &last, 1}, {24, 1, &first, 1}};
        const size_t count = i % 4 == 0 ? 3 : 2;
        if (count == 2)
            edits[1] = edits[2];
        CHECK(step_batch(&f, edits, count, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(measurement.full_lower_calls == 0 && regions == count);
    }
    destroy_fixture(&f);

    CHECK(build_fixture(&f, supported, sizeof(supported) - 1, litryn_allocator_system()));
    {
        const size_t tail = find_bytes(&f, "Tail");
        const litryn_source_edit edits[] = {{0, 0, "\\document\n", 10}, {tail + 1, 1, "A", 1}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(measurement.full_lower_calls == 0);
        CHECK(step(&f, 0, 10, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
        CHECK(stored(&f));
    }
    destroy_fixture(&f);

    CHECK(build_fixture(&f, history, sizeof(history) - 1, litryn_allocator_system()));
    const unsigned char high[] = {0, 0xff};
    const char *const random_insert[] = {"x", "**", "\r\n", "\\q{}", "", (const char *)high};
    const size_t random_length[] = {1, 2, 2, 4, 0, 2};
    litryn_u32 random = UINT32_C(0x9c3b2026);
    for (size_t i = 0; i < 80; ++i)
    {
        const size_t length = litryn_source_length(f.source);
        CHECK(length >= 4);
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        const size_t first = 1 + random % (length / 3);
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        const size_t second = length * 2 / 3 + random % (length - length * 2 / 3);
        const size_t a = (random >> 8) % 6;
        const litryn_source_edit edits[] = {
            {first, i % 3 == 0 ? 1 : 0, random_insert[a], random_length[a]}, {second, 1, "", 0}};
        CHECK(step_batch(&f, edits, 2, -1, &regions, &measurement));
    }
    destroy_fixture(&f);

    const char comments[] = "-- first\r\nAlpha.\r\n\r\n-- second\r\nBeta.\r\n";
    CHECK(build_fixture(&f, comments, sizeof(comments) - 1, litryn_allocator_system()));
    {
        const size_t second = find_bytes(&f, "second");
        const litryn_source_edit edits[] = {{3, 5, "one", 3}, {second, 6, "two-two", 7}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(measurement.full_lower_calls == 0);
    }
    destroy_fixture(&f);

    const char malformed[] = "\\figure(width :  , caption: {Still here})\n\nTail.\n";
    CHECK(build_fixture(&f, malformed, sizeof(malformed) - 1, litryn_allocator_system()));
    {
        const size_t tail = find_bytes(&f, "Tail");
        const litryn_source_edit edits[] = {{1, 6, "figurex", 7}, {tail + 3, 1, "L", 1}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        litryn_authored_handle construct;
        litryn_authored_entry binding;
        litryn_authored_entry missing;
        CHECK(find_root_child_kind(f.result, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &construct));
        CHECK(litryn_authored_result_entry(f.result, construct, 0, &binding) == LITRYN_OK);
        CHECK(litryn_authored_result_entry(f.result, binding.target, 0, &missing) == LITRYN_OK);
        CHECK(origin_is(f.result, missing.target, LITRYN_AUTHORED_ORIGIN_INSERTION_POINT,
                        find_bytes(&f, ":  ") + 3, 0));
    }
    {
        const size_t missing = find_bytes(&f, ":  ") + 3;
        const size_t tail = find_bytes(&f, "TaiL");
        const litryn_source_edit edits[] = {{missing, 0, "page.width / 2", 14},
                                            {tail, 4, "\\strong{Tail}", 13}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &measurement));
        CHECK(regions == 1); /* Repair changes recovery state through the next safe boundary. */
    }
    destroy_fixture(&f);
    return true;
}

static bool representation_and_history(void)
{
    fixture f;
    const unsigned char bytes[] = "\xef\xbb\xbf"
                                  "Alpha.\r\n\r\nBeta\0\xff.\r\rLast.\n";
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    CHECK(step(&f, 4, 1, "X", 1, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "Last"), 4, "\\strong{Last}", 13, -1, NULL));
    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    CHECK(oracle_equal(&f));
    CHECK(step(&f, 4, 1, "Y", 1, -1, NULL));
    destroy_fixture(&f);
    const char base[] = "Alpha.\n\nBeta.\n\nGamma.\n\nLast.\n";
    CHECK(build_fixture(&f, base, sizeof(base) - 1, litryn_allocator_system()));
    for (size_t i = 0; i < 300; ++i)
    {
        const size_t start = i % 3 == 0 ? 1 : litryn_source_length(f.source) - 5;
        const char ch = (char)('a' + (i % 23));
        CHECK(step(&f, start, 1, &ch, 1, -1, NULL));
    }
    destroy_fixture(&f);
    CHECK(build_fixture(&f, base, sizeof(base) - 1, litryn_allocator_system()));
    litryn_u32 random = UINT32_C(0x9c3a2026);
    const char *const insertions[] = {"a",     "\n",   "\n\n", "*",      "**",   "\\x(a: 2)",
                                      "[",     "]",    "\"",   "-- c\n", "--[[", "`",
                                      "$ x $", "\r\n", "",     "n - 1"};
    for (size_t i = 0; i < 400; ++i)
    {
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        const size_t n = litryn_source_length(f.source);
        const size_t start = n == 0 ? 0 : random % (n + 1);
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        size_t removed =
            n - start > 3 ? random % 4 : (n - start == 0 ? 0 : random % (n - start + 1));
        const char *insert = insertions[(random >> 16) % 16];
        if (n > 200)
        {
            removed = n - start;
            insert = "";
        }
        CHECK(step(&f, start, removed, insert, strlen(insert), -1, NULL));
    }
    destroy_fixture(&f);
    return true;
}

static bool scaling_and_multi_page(void)
{
    const size_t n = 1000;
    char *bytes = malloc(n * 8);
    fixture f;
    CHECK(bytes != NULL);
    for (size_t i = 0; i < n; ++i)
        memcpy(bytes + i * 8, "Alpha.\n\n", 8);
    CHECK(build_fixture(&f, bytes, n * 8, litryn_allocator_system()));
    free(bytes);
    const size_t positions[3] = {1, 4001, 7993};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_authored_update_measurement m;
        CHECK(step(&f, positions[i], 1, "X", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(m.full_lower_calls == 0 && m.reusable_initializations == 0 && m.sidecar_entries == 2);
        CHECK(m.lowering.syntax_metadata_records_visited < 100 && m.owner_queries < 80);
        CHECK(m.storage.semantic_records_copied_or_created < 30 &&
              m.storage.semantic_pages_shared > 10);
        CHECK(f.syntax->stats.primary_publication.descriptors_visited < 64 &&
              f.syntax->stats.primary_publication.index_nodes_visited < 128 &&
              f.syntax->stats.primary_publication.shared_subtrees != 0);
    }
    {
        const litryn_source_edit edits[] = {{8 * 10 + 1, 1, "Q", 1}, {8 * 900 + 1, 1, "R", 1}};
        litryn_authored_update_measurement m;
        size_t regions;
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &m));
        CHECK(regions == 2 && f.syntax->stats.records < 50 &&
              m.lowering.syntax_metadata_records_visited < 200 && m.full_lower_calls == 0 &&
              m.storage.semantic_pages_shared > 10);
        CHECK(f.syntax->stats.primary_publication.descriptors_visited < 64 &&
              f.syntax->stats.primary_publication.index_nodes_visited < 128 &&
              f.syntax->stats.primary_publication.shared_subtrees > 1);
        CHECK(f.tokens->stats.lexical_regions == 2 && f.tokens->stats.lexical_merges == 0);
        CHECK(f.syntax->stats.secondary_publication.payload_records_copied < 32);
    }
    destroy_fixture(&f);
    {
        const size_t paragraphs = 1000;
        const char prefix[] = "\\document\n\n";
        const char suffix[] = "}\n";
        const size_t length = sizeof(prefix) - 1 + paragraphs * 8 + sizeof(suffix) - 1;
        bytes = malloc(length);
        CHECK(bytes != NULL);
        memcpy(bytes, prefix, sizeof(prefix) - 1);
        for (size_t i = 0; i < paragraphs; ++i)
            memcpy(bytes + sizeof(prefix) - 1 + i * 8, "Alpha.\n\n", 8);
        memcpy(bytes + length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1);
        CHECK(build_fixture(&f, bytes, length, litryn_allocator_system()));
        free(bytes);
        litryn_authored_update_measurement m;
        CHECK(step(&f, sizeof(prefix) - 1 + 500 * 8 + 1, 1, "Q", 1, LITRYN_AUTHORED_UPDATE_LOCAL,
                   &m));
        CHECK(m.full_lower_calls == 0 && m.reusable_initializations == 0 &&
              m.lowering.syntax_metadata_records_visited < 100 &&
              m.storage.semantic_pages_shared > 10 && m.storage.shell_records_created == 2 &&
              m.storage.shell_targets_translated < 16);
        destroy_fixture(&f);
    }
    bytes = malloc(10000);
    CHECK(bytes != NULL);
    size_t used = (size_t)sprintf(bytes, "First.\n\n\\thing(");
    for (size_t i = 0; i < 100; ++i)
        used += (size_t)sprintf(bytes + used, "p%zu: 10000000cm / 2,", i);
    used += (size_t)sprintf(bytes + used, ")\n\nLast.\n");
    CHECK(build_fixture(&f, bytes, used, litryn_allocator_system()));
    free(bytes);
    CHECK(litryn_authored_result_node_count(f.result) > 128);
    {
        size_t first = find_bytes(&f, "/ 2") + 2;
        size_t last = find_bytes_after(&f, "/ 2", find_bytes(&f, "p99")) + 2;
        const litryn_source_edit edits[] = {{first, 1, "3", 1}, {last, 1, "4", 1}};
        size_t regions;
        litryn_authored_update_measurement m;
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &m));
        CHECK(regions == 1 && m.normalized_regions == 1 && m.storage.semantic_pages_imported > 1);
    }
    destroy_fixture(&f);
    bytes = malloc(12000);
    CHECK(bytes != NULL);
    size_t explicit_used = (size_t)sprintf(bytes, "\\document\n\n\\thing(");
    for (size_t i = 0; i < 100; ++i)
        explicit_used += (size_t)sprintf(bytes + explicit_used, "p%zu: 10000000cm / 2,", i);
    explicit_used += (size_t)sprintf(bytes + explicit_used, ")\n\n");
    CHECK(build_fixture(&f, bytes, explicit_used, litryn_allocator_system()));
    free(bytes);
    CHECK(litryn_authored_result_node_count(f.result) > 128);
    {
        const size_t first = find_bytes(&f, "/ 2") + 2;
        const size_t last = find_bytes_after(&f, "/ 2", find_bytes(&f, "p99")) + 2;
        const litryn_source_edit edits[] = {{first, 1, "3", 1}, {last, 1, "4", 1}};
        size_t regions;
        litryn_authored_update_measurement m;
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, &m));
        CHECK(regions == 1 && m.normalized_regions == 1 && m.storage.semantic_pages_imported > 1);
    }
    destroy_fixture(&f);
    return true;
}

static bool association_lifetime_and_failures(void)
{
    const char bytes[] = "Alpha.\n\nBeta.\n\nLast.\n";
    const char explicit_bytes[] = "\\document\n\nAlpha.\n\nBeta.\n\nLast.\n \n";
    const char punctuation_bytes[] = "== First\n\nAlpha.\n\n\\compose(value: +02){Last}\n";
    const char punctuation_shell[] = "\\document\n\n== First\n\nAlpha.\n\n"
                                     "\\compose(value: +02){Last}\n \n";
    const char *sources[] = {bytes,
                             bytes,
                             explicit_bytes,
                             punctuation_bytes,
                             punctuation_shell,
                             "Alpha.\n\na\\space()\\space()b\n\nLast.\n"};
    for (size_t mode = 0; mode < sizeof(sources) / sizeof(sources[0]); ++mode)
    {
        test_allocator_state *state = calloc(1, sizeof(*state));
        CHECK(state != NULL);
        fixture f;
        CHECK(build_fixture(&f, sources[mode], strlen(sources[mode]), test_allocator_make(state)));
        litryn_authored_result *old_oracle = NULL;
        CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &old_oracle) == LITRYN_OK);
        const bool local = mode != 1;
        const char *insert = local ? "\\strong{bold}" : "\\document Changed \n";
        const size_t n = litryn_source_length(f.source);
        const litryn_source_edit edit = {
            local ? (mode >= 3 ? find_bytes(&f, "Last") + 2 : find_bytes(&f, "Alpha") + 2) : 0,
            local ? 1 : n, insert, strlen(insert)};
        const litryn_text_change change = {edit.start, edit.delete_length, edit.insert_length};
        const litryn_text_transition t = {
            1, 2, n, n - edit.delete_length + edit.insert_length, &change, 1};
        litryn_syntax_evidence *e = NULL;
        CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
        /* Sweep optional evidence construction and the parser's staged publication. */
        size_t parser_failures = 0;
        for (size_t fail = 1; fail < 2048; ++fail)
        {
            const size_t before = state->live_bytes;
            state->fail_on_attempt = state->attempts + fail;
            const litryn_result status =
                litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &t, &e);
            state->fail_on_attempt = 0;
            if (status == LITRYN_OK)
                break;
            ++parser_failures;
            CHECK(e == NULL && f.syntax->source_revision == 1 && f.syntax->publication == 1);
            CHECK(state->live_bytes == before && !state->metadata_error);
        }
        CHECK(e != NULL && parser_failures > 0);
        litryn_authored_result *next = NULL;
        litryn_authored_sidecar *sidecar = NULL;
        size_t failures = 0;
        for (size_t fail = 1; fail < 5000; ++fail)
        {
            const size_t before = state->live_bytes;
            next = f.result;
            sidecar = f.sidecar;
            state->fail_on_attempt = state->attempts + fail;
            const litryn_result status =
                litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                       (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar, NULL);
            state->fail_on_attempt = 0;
            if (status == LITRYN_OK)
                break;
            ++failures;
            CHECK(next == f.result && sidecar == f.sidecar);
            CHECK(state->live_bytes == before && !state->metadata_error);
            CHECK(litryn_authored_result_check(f.result) == LITRYN_OK);
        }
        CHECK(next != f.result && sidecar != f.sidecar && failures > 10);
        fixture current = f;
        current.result = next;
        current.sidecar = sidecar;
        CHECK(oracle_equal(&current));
        bool old_equal = false;
        CHECK(litryn_authored_result_equal(f.result, old_oracle, &old_equal) == LITRYN_OK &&
              old_equal);
        litryn_authored_result_destroy(old_oracle);
        /* Bad source identity, malformed history, corrupt interval, and wrong pair. */
        litryn_authored_result *sentinel = f.result;
        litryn_authored_sidecar *sc = f.sidecar;
        CHECK(litryn_authored_update(next, sidecar, f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &t, e, &sentinel, &sc,
                                     NULL) == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(sentinel == f.result && sc == f.sidecar);
        CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax, (litryn_source_id){0},
                                     &t, e, &sentinel, &sc, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID + 1}, &t, e, &sentinel, &sc,
                                     NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_authored_update(f.result, sidecar, f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &t, e, &sentinel, &sc,
                                     NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_text_transition bad = t;
        bad.old_length++;
        CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &bad, e, &sentinel, &sc,
                                     NULL) != LITRYN_OK);
        if (!e->full_fallback)
        {
            litryn_syntax_evidence_region *region = litryn_syntax_evidence_regions(e);
            const size_t saved = region->new_start;
            region->new_start++;
            CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &t, e, &sentinel, &sc,
                                         NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
            region->new_start = saved;
        }
        CHECK(sentinel == f.result && sc == f.sidecar);
        if (local)
        {
            /* New first destruction; a fresh retry uses the unchanged current CST. */
            litryn_authored_sidecar_destroy(sidecar);
            litryn_authored_result_destroy(next);
            CHECK(litryn_authored_result_check(f.result) == LITRYN_OK);
            CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                         NULL) == LITRYN_OK);
        }
        litryn_authored_sidecar_destroy(f.sidecar);
        litryn_authored_result_destroy(f.result);
        f.sidecar = sidecar;
        f.result = next;
        litryn_syntax_evidence_destroy(e);
        CHECK(oracle_equal(&f));
        destroy_fixture(&f);
        CHECK(state->live_bytes == 0 && state->live_count == 0 && !state->metadata_error &&
              state->allocations == state->deallocations);
        free(state);
    }
    return true;
}

static bool stale_and_compacted(void)
{
    fixture f;
    fixture other;
    const char bytes[] = "Alpha.\n\nBeta.\n\nLast.\n";
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    CHECK(build_fixture(&other, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    const litryn_source_edit edit = {1, 1, "Z", 1};
    const litryn_text_change change = {1, 1, 1};
    const litryn_text_transition t = {1, 2, sizeof(bytes) - 1, sizeof(bytes) - 1, &change, 1};
    litryn_syntax_evidence *e = NULL;
    CHECK(litryn_source_apply(f.source, 1, &edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &t, &e) == LITRYN_OK);
    litryn_authored_result *next = f.result;
    litryn_authored_sidecar *sidecar = f.sidecar;
    CHECK(litryn_authored_update(f.result, f.sidecar, f.source, other.syntax,
                                 (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                 NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_authored_update(other.result, other.sidecar, f.source, f.syntax,
                                 (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                 NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_source_compact(f.source, 2) == LITRYN_OK);
    CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                 (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                 NULL) == LITRYN_OK);
    litryn_authored_result_destroy(next);
    litryn_authored_sidecar_destroy(sidecar);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 2) == LITRYN_OK);
    next = f.result;
    sidecar = f.sidecar;
    CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                 (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                 NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(next == f.result && sidecar == f.sidecar);
    const litryn_source_edit edit2 = {2, 1, "Y", 1};
    CHECK(litryn_source_apply(f.source, 2, &edit2, 1) == LITRYN_OK);
    next = f.result;
    sidecar = f.sidecar;
    CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                 (litryn_source_id){SOURCE_ID}, &t, e, &next, &sidecar,
                                 NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(next == f.result && sidecar == f.sidecar);
    litryn_syntax_evidence_destroy(e);
    destroy_fixture(&f);
    destroy_fixture(&other);
    return true;
}

static bool origin_is(const litryn_authored_result *r, litryn_authored_handle h,
                      litryn_authored_origin_role role, size_t start, size_t length)
{
    litryn_authored_node_info n;
    CHECK(litryn_authored_result_node(r, h, &n) == LITRYN_OK);
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        CHECK(litryn_authored_result_origin(r, h, i, &o) == LITRYN_OK);
        if (o.role == role && o.start == start && o.length == length)
            return true;
    }
    return false;
}

static bool detailed_current_origins(void)
{
    fixture f;
    const char bytes[] = "Alpha.\n\n\\figure(width :  1, caption: {Still here})\n\nTail.\n";
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    CHECK(step(&f, 25, 1, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    litryn_authored_handle content;
    litryn_authored_handle construct;
    litryn_authored_entry width;
    litryn_authored_entry missing;
    litryn_authored_entry caption;
    litryn_authored_entry value;
    CHECK(litryn_authored_result_child(f.result, litryn_authored_result_root(f.result), 0,
                                       &content) == LITRYN_OK);
    CHECK(litryn_authored_result_child(f.result, content, 1, &construct) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(f.result, construct, 0, &width) == LITRYN_OK);
    CHECK(width.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT);
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f.result, width.target, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_BINDING);
    CHECK(origin_is(f.result, width.target, LITRYN_AUTHORED_ORIGIN_NAME, 16, 5));
    CHECK(origin_is(f.result, width.target, LITRYN_AUTHORED_ORIGIN_OPERATOR, 22, 1));
    CHECK(litryn_authored_result_entry(f.result, width.target, 0, &missing) == LITRYN_OK);
    CHECK(missing.kind == LITRYN_AUTHORED_ENTRY_VALUE);
    CHECK(origin_is(f.result, missing.target, LITRYN_AUTHORED_ORIGIN_INSERTION_POINT, 25, 0));
    CHECK(litryn_authored_result_node(f.result, missing.target, &info) == LITRYN_OK);
    CHECK(info.kind == LITRYN_AUTHORED_MISSING && info.issue_count == 1);
    litryn_authored_issue issue;
    CHECK(litryn_authored_result_issue(f.result, missing.target, 0, &issue) == LITRYN_OK);
    CHECK(issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
          issue.code == LITRYN_SYNTAX_DIAG_MISSING && issue.has_origin &&
          issue.origin.start == 25 && issue.origin.length == 0);
    CHECK(litryn_authored_result_entry(f.result, construct, 1, &caption) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(f.result, caption.target, 0, &value) == LITRYN_OK);
    CHECK(caption.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
          value.kind == LITRYN_AUTHORED_ENTRY_VALUE);
    CHECK(origin_is(f.result, caption.target, LITRYN_AUTHORED_ORIGIN_NAME, 27, 7));
    CHECK(step(&f, 25, 0, "10000000cm / 2", 14, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, 0, 0, "-- longer comment\n", 18, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(litryn_authored_result_child(f.result, litryn_authored_result_root(f.result), 0,
                                       &content) == LITRYN_OK);
    CHECK(litryn_authored_result_child(f.result, content, 1, &construct) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(f.result, construct, 0, &width) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(f.result, width.target, 0, &value) == LITRYN_OK);
    litryn_authored_operator op;
    CHECK(litryn_authored_result_operator(f.result, value.target, &op) == LITRYN_OK);
    CHECK(op == LITRYN_AUTHORED_OPERATOR_DIVIDE);
    CHECK(origin_is(f.result, value.target, LITRYN_AUTHORED_ORIGIN_OPERATOR, 54, 1));
    litryn_authored_entry left;
    litryn_authored_entry right;
    CHECK(litryn_authored_result_entry(f.result, value.target, 0, &left) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(f.result, value.target, 1, &right) == LITRYN_OK);
    CHECK(left.kind == LITRYN_AUTHORED_ENTRY_OPERAND &&
          right.kind == LITRYN_AUTHORED_ENTRY_OPERAND);
    CHECK(origin_is(f.result, left.target, LITRYN_AUTHORED_ORIGIN_WHOLE, 43, 10));
    CHECK(origin_is(f.result, right.target, LITRYN_AUTHORED_ORIGIN_WHOLE, 56, 1));
    destroy_fixture(&f);
    return true;
}

static bool fragmented_and_plan_retry(void)
{
    test_allocator_state *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    fixture f;
    CHECK(build_fixture(&f, "", 0, test_allocator_make(state)));
    const char bytes[] = "One.\r\n\r\n\\thing(x: \\lua{return page.width / 2})\r\n\r\n"
                         "\\compose(value: +02, option: none){Title}\r\n\r\nLast.";
    for (size_t i = 0; i < sizeof(bytes) - 1; ++i)
    {
        litryn_source_edit edit = {i, 0, bytes + i, 1};
        CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &edit, 1) ==
              LITRYN_OK);
    }
    litryn_u64 revision = litryn_source_revision(f.source);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision) == LITRYN_OK);
    litryn_authored_result_destroy(f.result);
    litryn_authored_sidecar_destroy(f.sidecar);
    CHECK(litryn_authored_update_initialize(test_allocator_make(state), f.source, f.syntax,
                                            (litryn_source_id){SOURCE_ID}, &f.result, &f.sidecar,
                                            NULL) == LITRYN_OK);
    CHECK(step(&f, 1, 1, "w", 1, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    {
        const size_t last = find_bytes(&f, "Last");
        const litryn_source_edit edits[] = {{2, 1, "N", 1}, {last + 1, 1, "AST", 3}};
        size_t regions;
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, &regions, NULL));
        CHECK(regions == 2);
    }
    CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
    CHECK(oracle_equal(&f));
    revision = litryn_source_revision(f.source);
    const size_t length = litryn_source_length(f.source);
    const litryn_source_edit edit = {1, 1, "Q", 1};
    const litryn_text_change c = {1, 1, 1};
    const litryn_text_transition t = {revision, revision + 1, length, length, &c, 1};
    litryn_syntax_evidence *e = NULL;
    CHECK(litryn_source_apply(f.source, revision, &edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &t, &e) == LITRYN_OK);
    litryn_authored_update_plan *plan = NULL;
    CHECK(litryn_authored_update_plan_create(f.result, f.sidecar, f.source, f.syntax,
                                             (litryn_source_id){SOURCE_ID}, &t, e,
                                             &plan) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_lower(plan) == LITRYN_OK);
    litryn_authored_result *next = f.result;
    litryn_authored_sidecar *sc = f.sidecar;
    size_t failures = 0;
    for (size_t ordinal = 1; ordinal < 512; ++ordinal)
    {
        CHECK(test_reuse_fail_retain(f.result, ordinal) == LITRYN_OK);
        litryn_result status = litryn_authored_update_plan_publish(plan, &next, &sc);
        CHECK(test_reuse_fail_retain(f.result, 0) == LITRYN_OK);
        if (status == LITRYN_OK)
            break;
        ++failures;
        CHECK(status == LITRYN_ERROR_LIMIT && next == f.result && sc == f.sidecar);
        CHECK(litryn_authored_result_check(f.result) == LITRYN_OK);
    }
    CHECK(failures > 10 && next != f.result);
    CHECK(litryn_authored_update_plan_publish(plan, &next, &sc) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_authored_update_plan_lower(plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_authored_update_plan_destroy(plan);
    litryn_syntax_evidence_destroy(e);
    litryn_authored_result_destroy(f.result);
    litryn_authored_sidecar_destroy(f.sidecar);
    f.result = next;
    f.sidecar = sc;
    CHECK(oracle_equal(&f));
    destroy_fixture(&f);
    CHECK(state->live_count == 0 && state->live_bytes == 0 && !state->metadata_error);
    free(state);
    return true;
}

static bool batch_failure_and_retry(void)
{
    test_allocator_state *state = calloc(1, sizeof(*state));
    fixture f;
    const char bytes[] = "One.\n\nMiddle.\n\nLast.\n";
    const litryn_source_edit edits[] = {{1, 1, "ONE", 3}, {17, 1, "AST", 3}};
    const litryn_text_change changes[] = {{1, 1, 3}, {17, 1, 3}};
    const litryn_text_transition transition = {1,       2, sizeof(bytes) - 1, sizeof(bytes) + 3,
                                               changes, 2};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *next_sidecar = NULL;
    CHECK(state != NULL);
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, test_allocator_make(state)));
    CHECK(litryn_source_apply(f.source, 1, edits, 2) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    size_t parser_failures = 0;
    for (size_t ordinal = 1; ordinal < 2048; ++ordinal)
    {
        const size_t before = state->live_bytes;
        state->fail_on_attempt = state->attempts + ordinal;
        const litryn_result status = litryn_syntax_tree_update_evidenced(
            f.syntax, f.source, f.tokens, &transition, &evidence);
        state->fail_on_attempt = 0;
        if (status == LITRYN_OK)
            break;
        ++parser_failures;
        CHECK(evidence == NULL && f.syntax->source_revision == 1 && f.syntax->publication == 1 &&
              state->live_bytes == before && !state->metadata_error);
    }
    CHECK(evidence != NULL && parser_failures > 10);
    CHECK(evidence->region_count == 2);
    {
        litryn_syntax_evidence_region *regions = litryn_syntax_evidence_regions(evidence);
        const size_t saved = regions[1].change_first;
        regions[1].change_first = 0;
        next = f.result;
        next_sidecar = f.sidecar;
        CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &transition, evidence, &next,
                                     &next_sidecar, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(next == f.result && next_sidecar == f.sidecar);
        regions[1].change_first = saved;
        {
            const size_t saved_count = regions[1].change_count;
            regions[1].change_count = 0;
            CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                         &next, &next_sidecar,
                                         NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
            regions[1].change_count = saved_count;
        }
        {
            const size_t saved_start = regions[1].old_start;
            regions[1].old_start = regions[0].old_start;
            CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                         &next, &next_sidecar,
                                         NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
            regions[1].old_start = saved_start;
        }
        {
            const size_t saved_count = evidence->region_count;
            evidence->region_count = 1;
            CHECK(litryn_authored_update(f.result, f.sidecar, f.source, f.syntax,
                                         (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                         &next, &next_sidecar,
                                         NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
            evidence->region_count = saved_count;
        }
    }
    size_t allocation_failures = 0;
    for (size_t ordinal = 1; ordinal < 4096; ++ordinal)
    {
        const size_t before = state->live_bytes;
        next = f.result;
        next_sidecar = f.sidecar;
        state->fail_on_attempt = state->attempts + ordinal;
        const litryn_result status = litryn_authored_update(
            f.result, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &transition,
            evidence, &next, &next_sidecar, NULL);
        state->fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            litryn_authored_sidecar_destroy(next_sidecar);
            litryn_authored_result_destroy(next);
            break;
        }
        ++allocation_failures;
        CHECK(next == f.result && next_sidecar == f.sidecar && state->live_bytes == before &&
              !state->metadata_error);
        CHECK(litryn_authored_result_check(f.result) == LITRYN_OK);
    }
    CHECK(allocation_failures > 20);
    litryn_authored_update_plan *plan = NULL;
    CHECK(litryn_authored_update_plan_create(f.result, f.sidecar, f.source, f.syntax,
                                             (litryn_source_id){SOURCE_ID}, &transition, evidence,
                                             &plan) == LITRYN_OK);
    CHECK(litryn_authored_update_plan_lower(plan) == LITRYN_OK);
    size_t retain_failures = 0;
    for (size_t ordinal = 1; ordinal < 1024; ++ordinal)
    {
        next = f.result;
        next_sidecar = f.sidecar;
        CHECK(test_reuse_fail_retain(f.result, ordinal) == LITRYN_OK);
        const litryn_result status =
            litryn_authored_update_plan_publish(plan, &next, &next_sidecar);
        CHECK(test_reuse_fail_retain(f.result, 0) == LITRYN_OK);
        if (status == LITRYN_OK)
            break;
        ++retain_failures;
        CHECK(status == LITRYN_ERROR_LIMIT && next == f.result && next_sidecar == f.sidecar);
        CHECK(litryn_authored_result_check(f.result) == LITRYN_OK);
    }
    CHECK(retain_failures > 10 && next != f.result && next_sidecar != f.sidecar);
    litryn_authored_update_plan_destroy(plan);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_result_destroy(f.result);
    litryn_authored_sidecar_destroy(f.sidecar);
    f.result = next;
    f.sidecar = next_sidecar;
    CHECK(oracle_equal(&f));
    destroy_fixture(&f);
    CHECK(state->live_count == 0 && state->live_bytes == 0 && !state->metadata_error &&
          state->allocations == state->deallocations);
    free(state);
    return true;
}

static bool content_argument_updates(void)
{
    const char *states[] = {
        "Before.\n\n\\pair{A}\n\nAfter.",
        "Before.\n\n\\pair{A}{B}\n\nAfter.",
        "Before.\n\n\\pair{}{A}{B}\n\nAfter.",
        "Before.\n\n\\pair{}{A} --[[note]] {B}\n\nAfter.",
        "Before.\n\n\\pair{}{A}\n\n{B}\n\nAfter.",
        "Before.\n\n\\pair{}{A}\n{B}\n\nAfter.",
        "Before.\n\n\\pair{}{A}\n{B\n\nAfter.",
        "Before.\n\n\\pair{}{A}\n{B}\n\nAfter.",
        "Before.\n\n\\document{A}{B}\n\nAfter.",
        "Before.\n\n\\document{A}\n\nAfter.",
        "Before.\n\n\\document\n\nAfter.",
        "Before.\n\n\\document() {B}\n\nAfter.",
    };
    fixture f;
    CHECK(build_fixture(&f, states[0], strlen(states[0]), litryn_allocator_system()));
    for (size_t i = 1; i < sizeof(states) / sizeof(states[0]); ++i)
    {
        const char *old = states[i - 1];
        const char *next = states[i];
        const size_t old_length = strlen(old);
        const size_t length = strlen(next);
        size_t start = 0;
        size_t suffix = 0;
        while (start < old_length && start < length && old[start] == next[start])
            ++start;
        while (suffix < old_length - start && suffix < length - start &&
               old[old_length - suffix - 1] == next[length - suffix - 1])
            ++suffix;
        litryn_authored_update_measurement m;
        CHECK(step(&f, start, old_length - start - suffix, next + start, length - start - suffix,
                   -1, &m));
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        if (i >= 8)
        {
            litryn_authored_configuration_info configuration;
            CHECK(litryn_authored_result_configuration(f.result,
                                                       litryn_authored_result_root(f.result),
                                                       &configuration) == LITRYN_OK);
            CHECK(configuration.declaration_count == 1 &&
                  configuration.structurally_valid == (i == 10));
        }
    }
    destroy_fixture(&f);
    return true;
}

static bool generic_invocation_updates(void)
{
    const char *sources[] = {
        "\\paragraph{Hi}",
        "\\paragraph{}",
        "Before.\n\n\\paragraph{}\n\n\\paragraph{After}",
        "\\document\n\\paragraph{Hi}\n\\compose(value: 7){After} ",
        "-- pre\n\\document  \r\nFirst.\r\n\r\n\\paragraph{}\r\n \n-- post\n",
        "\\document\n\r\\paragraph{Hi}\r\rAfter.\r ",
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, sources[i], strlen(sources[i]), litryn_allocator_system()));
        const char *owner = strstr(sources[i], "\\paragraph");
        const size_t start = (size_t)(strchr(owner, '{') - sources[i]) + 1;
        litryn_authored_update_measurement m;
        CHECK(step(&f, start, 0, "X", 1, -1, &m));
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(step(&f, start + 1, 0, "Y", 1, -1, &m));
        /* Reverse through populated and byte-empty bodies with independently
         * reconstructed current-revision origins/issues after each change. */
        CHECK(step(&f, start, 2, "", 0, -1, &m));
        CHECK(step(&f, start, 0, "Z", 1, -1, &m));
        CHECK(step(&f, start, 1, "", 0, -1, &m));
        destroy_fixture(&f);
    }
    /* A nested generic owner replaces the root declaration holding it. */
    fixture f;
    const char nested[] = "\\format{\\paragraph{Hi}}";
    CHECK(build_fixture(&f, nested, sizeof(nested) - 1, litryn_allocator_system()));
    CHECK(step(&f, find_bytes(&f, "Hi") + 1, 0, "X", 1, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, find_bytes(&f, "HXi") + 1, 1, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    destroy_fixture(&f);
    /* Removing/repairing a closer is not literal insertion evidence. Full
     * construction stays independent through malformed and repaired revisions. */
    const char damaged[] = "\\paragraph{Hi}";
    CHECK(build_fixture(&f, damaged, sizeof(damaged) - 1, litryn_allocator_system()));
    CHECK(step(&f, sizeof(damaged) - 2, 1, "", 0, -1, NULL));
    CHECK(step(&f, sizeof(damaged) - 2, 0, "}", 1, -1, NULL));
    CHECK(step(&f, find_bytes(&f, "Hi") + 1, 0, "X", 1, -1, NULL));
    destroy_fixture(&f);
    return true;
}

static bool explicit_space_updates(void)
{
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t e = 0; e < 3; ++e)
    {
        char source[256];
        snprintf(source, sizeof(source), "Alpha.%s%sa\\space()\\space()b%s%sLast.", endings[e],
                 endings[e], endings[e], endings[e]);
        fixture f;
        CHECK(build_fixture(&f, source, strlen(source), litryn_allocator_system()));
        litryn_authored_update_measurement m;
        CHECK(step(&f, 2, 0, "X", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(m.full_lower_calls == 0 && m.reusable_initializations == 0);
        size_t pos = find_bytes(&f, "\\space()");
        CHECK(step(&f, pos + 7, 0, "1", 1, -1, &m));
        CHECK(step(&f, pos + 7, 1, "", 0, -1, &m));
        CHECK(step(&f, pos + 8, 0, "X", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(oracle_equal(&f));
        /* Unsupported raw block forces fallback; repair and resume local editing. */
        CHECK(step(&f, 2, 0, "Y", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(m.full_lower_calls == 0);
        destroy_fixture(&f);
    }
    return true;
}

static bool horizontal_updates(void)
{
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t e = 0; e < 3; ++e)
    {
        char source[256];
        snprintf(source, sizeof(source), "Alpha.%s%sa      b%s%sLast.", endings[e], endings[e],
                 endings[e], endings[e]);
        fixture f;
        CHECK(build_fixture(&f, source, strlen(source), litryn_allocator_system()));
        litryn_authored_update_measurement m;
        CHECK(step(&f, 2, 0, "X", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(m.full_lower_calls == 0 && m.reusable_initializations == 0);
        const size_t pos = find_bytes(&f, "      ");
        CHECK(step(&f, pos + 1, 5, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(step(&f, pos, 1, "\t \t", 3, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(step(&f, pos + 1, 0, "X", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(oracle_equal(&f));
        CHECK(step(&f, 2, 0, "Y", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(m.full_lower_calls == 0);
        destroy_fixture(&f);
    }
    return true;
}

static bool command_name_transitions(void)
{
    const char *names[] = {"widget", "br", "newline", "br", "widget"};
    const char *endings[] = {"\n", "\r\n", "\r"};
    for (size_t body = 0; body < 2; ++body)
        for (size_t e = 0; e < 3; ++e)
        {
            char source[100];
            const size_t prefix = body != 0 ? strlen("\\document\n\n") : 0;
            snprintf(source, sizeof(source), "%s\\widget%s-- note%sFollowing text.",
                     body != 0 ? "\\document\n\n" : "", endings[e], endings[e]);
            fixture f;
            CHECK(build_fixture(&f, source, strlen(source), litryn_allocator_system()));
            for (size_t i = 1; i < sizeof(names) / sizeof(names[0]); ++i)
            {
                CHECK(step(&f, prefix + 1, strlen(names[i - 1]), names[i], strlen(names[i]), -1,
                           NULL));
                size_t standalone = 0;
                size_t breaks = 0;
                for (size_t j = 0; j < litryn_syntax_tree_node_count(f.syntax); ++j)
                {
                    litryn_syntax_node_info node;
                    CHECK(litryn_syntax_tree_node(f.syntax, j, &node) == LITRYN_OK);
                    standalone += node.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT;
                    breaks += node.kind == LITRYN_SYNTAX_NEWLINE;
                }
                CHECK(breaks == (i == 2 ? 1u : 0u));
                CHECK(standalone == body + (i == 2 ? 0u : 1u));
                litryn_authored_configuration_info configuration;
                CHECK(litryn_authored_result_configuration(f.result,
                                                           litryn_authored_result_root(f.result),
                                                           &configuration) == LITRYN_OK);
                CHECK(configuration.declaration_count == body);
                CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) ==
                      LITRYN_OK);
                CHECK(oracle_equal(&f));
            }
            destroy_fixture(&f);
        }
    return true;
}

/* A literal body leaves out one line end after its opening brace and one before its closing brace:
 * where one is typed its text stays, and the byte is the body's all the same (step_is_stated). */
static bool a_literal_body_leaves_out_a_line_end(void)
{
    static const char bytes[] = "\\paginate(a){\nOne.\n\n\\verbatim{a\n\nb}\nTwo.\n}\n";
    fixture f;
    litryn_authored_update_measurement m;
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    const size_t opening = (size_t)(strstr(bytes, "{a") - bytes) + 1;
    const size_t closing = (size_t)(strstr(bytes, "b}") - bytes) + 1;
    CHECK(step(&f, closing, 0, "\n", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    CHECK(step(&f, opening, 0, "\n", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    CHECK(step(&f, closing + 1, 1, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    CHECK(step(&f, opening, 1, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    destroy_fixture(&f);
    return true;
}

/* A body that holds nothing, or blanks alone, put into a text and taken out again, wherever a
 * construct may stand on its own lines and whatever stands beside it: round blanks that were a line
 * of their own, or round nothing. */
static bool bodies_of_blanks_come_and_go(void)
{
    static const struct
    {
        const char *before, *blanks, *after;
    } places[] = {
        {"\\paginate(a){One.\n\n", "   ", "\n\nTwo.\n\nThree.}\n"},
        {"\\paginate(a){One.\n\n", "   ", "\n\n    \\block{\n\nTwo.\n}\n\nThree.}\n"},
        {"\\paginate(a){One.\n\n", "\n \n", "\n\nTwo.\n\nThree.}\n"},
        {"\\paginate(a){One.\n\n", "", "\\list{\\item{Two.}}\n\nThree.}\n"},
        {"\\paginate(a){One.\n\n", "", "\\block{Two.}\n\nThree.}\n"},
        {"\\paginate(a){One.\n\n", "", "Two.\n\nThree.}\n"},
        {"\\paginate(a){", "", "One.\n\nTwo.}\n"},
        {"\\paginate(a){", "  ", "\n\nOne.\n\nTwo.}\n"},
        {"\\paginate(a){One.\n\nTwo.\n\n", "", "}\n"},
        {"\\paginate(a){One.\n\nTwo.\n\n", "  ", "}\n"},
        {"\\paginate(a){One.\n\n\\block{Two.\n\n", "  ", "\n\nThree.}\n\nFour.}\n"},
        {"\\paginate(a){One.\n\n\\block{", "", "Two.\n\nThree.}\n\nFour.}\n"},
        {"\\paginate(a){One.\n\n\\block{Two.\n\n", " ", "}\n\nThree.}\n"},
        {"\\paginate(a){\\list{\\item{One.\n\n", " ", "\n\nTwo.}\\item{Three.}}}\n"},
    };

    static const char *const around[][2] = {
        {"\\block{", "}"},   {"\\block{\n", "}"}, {"\\block(align: start){", "}\n\n"},
        {"\\quote{", "\n}"}, {"\\list{", "}"},    {"\\footnote{", "}"},
        {"\\strong{", "}"}};
    for (size_t p = 0; p < sizeof(places) / sizeof(*places); ++p)
    {
        for (size_t k = 0; k < sizeof(around) / sizeof(*around); ++k)
        {
            const size_t at = strlen(places[p].before);
            const size_t held = strlen(places[p].blanks);
            char text[256];
            char put[64];
            const int length = snprintf(text, sizeof(text), "%s%s%s", places[p].before,
                                        places[p].blanks, places[p].after);
            const int made =
                snprintf(put, sizeof(put), "%s%s%s", around[k][0], places[p].blanks, around[k][1]);
            CHECK(length > 0 && made > 0);
            fixture f;
            litryn_authored_update_measurement m;
            CHECK(build_fixture(&f, text, (size_t)length, litryn_allocator_system()));
            const bool in = step(&f, at, held, put, (size_t)made, -1, &m);
            const bool out = in && step(&f, at, (size_t)made, places[p].blanks, held, -1, &m);
            if (!out)
            {
                fprintf(stderr, "%s of \"%s\" put into \"%s\"\n",
                        in ? "taken out:" : "put in:", put, text);
            }
            CHECK(out);
            destroy_fixture(&f);
        }
    }
    return true;
}

/* A line end that ends a paragraph is the paragraph's own until something is written after it on
 * the next line: then it is its text's, and the other way round. The paragraph stands over the same
 * bytes, but says less of its own, or more (step_is_stated). */
static bool a_text_takes_in_its_paragraphs_line_end(void)
{
    static const char bytes[] =
        "\\paginate(a){\\table{\\row{a | b\\strong{c} d\n\n}\n\\row{e | f}}\n}\n";
    fixture f;
    litryn_authored_update_measurement m;
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    const size_t at = (size_t)(strstr(bytes, " d\n\n") - bytes) + 3;
    CHECK(step(&f, at, 0, "|", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    CHECK(step(&f, at, 1, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    destroy_fixture(&f);
    return true;
}

/* A heading's site issue depends on siblings on its line: incremental lowering
 * must agree with full lowering as text is added to and removed from that line. */
static bool heading_site_updates(void)
{
    const char *sources[] = {"A\n\\heading(level: 1){X}\nB",
                             "\\story(s,through:[]){\\heading(level: 2){X}}",
                             "\\document(header: {\\heading{X}})\n\\paginate(t){Text}",
                             "\\paginate(t, footer: (first: {\\heading{X}}, rest: {Y})){Text}",
                             "\\page(p, header: (rest: {\\heading{X}})){}"};
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
    {
        const char *text = sources[i];
        const size_t at = (size_t)(strstr(text, "\\heading") - text);
        const size_t end = (size_t)(strchr(text + at, '}') - text) + 1;
        fixture f;
        CHECK(build_fixture(&f, text, strlen(text), litryn_allocator_system()));
        CHECK(step(&f, at, 0, "Text ", 5, -1, NULL));
        CHECK(step(&f, at, 5, NULL, 0, -1, NULL));
        CHECK(step(&f, end, 0, " tail", 5, -1, NULL));
        CHECK(step(&f, end, 5, NULL, 0, -1, NULL));
        CHECK(step(&f, at, 0, "\\strong{", 8, -1, NULL));
        CHECK(step(&f, end + 8, 0, "}", 1, -1, NULL));
        CHECK(step(&f, end + 8, 1, NULL, 0, -1, NULL));
        CHECK(step(&f, at, 8, NULL, 0, -1, NULL));
        destroy_fixture(&f);
    }
    return true;
}

/* What a body holds is told by the calls round it, where a command belongs among it: each step
 * gives the call round the same children another built-in command's name. */
static bool the_call_round_a_body_takes_every_name(void)
{
    static const char *const round[][2] = {{"", ""},
                                           {"\\paginate(t){\nBefore.\n\n", "\n\nAfter.\n}\n"},
                                           {"\\page(p){\n", "\n}\n"},
                                           {"\\artwork(a){\n\\group{\n", "\n}\n}\n"},
                                           {"\\paginate(t, header: {\n", "\n}){Text}\n"}};
    static const char held[] =
        "{\nFirst words.\n\n\\frame{In \\emph{it} \\page{}}\n\n\\block{\nHeld \\item{words}.\n\n"
        "\\break(page)\n\n\\footnote{\\footnote{N} \\table{\\row{a | "
        "b}}}\n\n\\group{\\close}\n}\n\n"
        "\\heading{\\equation{E}}\n\n\\caption{C}\n\n\\story{S}\n\n\\to{}\n\nLast words.\n}";
    static const size_t strides[] = {1, 5, 13, 29};
    size_t count = 0;
    while (litryn_command_at(count))
    {
        ++count;
    }
    for (size_t i = 0; i < sizeof(round) / sizeof(round[0]); ++i)
    {
        char text[1024];
        const char *name = litryn_command_at(0)->name;
        CHECK((size_t)snprintf(text, sizeof(text), "%s\\%s%s%s", round[i][0], name, held,
                               round[i][1]) < sizeof(text));
        fixture f;
        CHECK(build_fixture(&f, text, strlen(text), litryn_allocator_system()));
        for (size_t j = 0; j < count * sizeof(strides) / sizeof(strides[0]); ++j)
        {
            const char *next = litryn_command_at((j + 1) * strides[j / count] % count)->name;
            if (!step(&f, strlen(round[i][0]) + 1, strlen(name), next, strlen(next), -1, NULL))
            {
                fprintf(stderr, "from \\%s to \\%s in %s\n", name, next, round[i][0]);
                return false;
            }
            name = next;
        }
        destroy_fixture(&f);
    }
    return true;
}

/* Opening, closing and re-leveling literal groups changes ownership through
 * EOF; region relowering must match full lowering at every step. */
static bool literal_group_updates(void)
{
    const char *text = "A \\format(font-size: 14pt)[[x {y}]] B\n\nC \\strong[=[z]=] D\n";
    const size_t open = (size_t)(strstr(text, "[[") - text);
    const size_t close = (size_t)(strstr(text, "]]") - text);
    const size_t level = (size_t)(strstr(text, "[=[") - text);
    fixture f;
    CHECK(build_fixture(&f, text, strlen(text), litryn_allocator_system()));
    CHECK(step(&f, close, 2, NULL, 0, -1, NULL));
    CHECK(step(&f, close, 0, "]]", 2, -1, NULL));
    CHECK(step(&f, open + 1, 1, NULL, 0, -1, NULL));
    CHECK(step(&f, open + 1, 0, "[", 1, -1, NULL));
    CHECK(step(&f, level + 1, 1, NULL, 0, -1, NULL));
    CHECK(step(&f, level + 1, 0, "=", 1, -1, NULL));
    CHECK(step(&f, open + 2, 0, "\n-- c\n", 6, -1, NULL));
    CHECK(step(&f, open + 2, 6, NULL, 0, -1, NULL));
    destroy_fixture(&f);
    return true;
}

static void add_lower_measurement_to(litryn_authored_lower_measurement *out,
                                     const litryn_authored_lower_measurement *add)
{
    out->syntax_nodes += add->syntax_nodes;
    out->syntax_metadata_records_visited += add->syntax_metadata_records_visited;
    out->semantic_records_produced += add->semantic_records_produced;
    out->authored_nodes += add->authored_nodes;
}

/* The same edits in the first of two stories while only the second story grows. Each edit must
 * lower work proportional to its own declaration, and the published result must still equal the
 * independent full lowering that step() compares against on every edit. */
static bool unrelated_story_edit(size_t unrelated, litryn_authored_lower_measurement *out_work,
                                 size_t *out_visits)
{
    static const char head[] = "\\story(a,through:[]){\n"
                               "Alpha words \\strong{bold} and \\emph{soft}.\n"
                               "\n"
                               "\\block(style:quote){Quoted text.}\n"
                               "\n"
                               "\\heading(level:1){Title}\n"
                               "\n"
                               "Last words.\n"
                               "}\n"
                               "\n"
                               "\\story(b,through:[]){\n";
    static const char line[] = "Unrelated paragraph.\n\n";
    static const char tail[] = "}\n";
    const size_t size = sizeof(head) - 1 + unrelated * (sizeof(line) - 1) + sizeof(tail) - 1;
    char *bytes = malloc(size);
    CHECK(bytes != NULL);
    char *cursor = bytes;
    memcpy(cursor, head, sizeof(head) - 1);
    cursor += sizeof(head) - 1;
    for (size_t i = 0; i < unrelated; ++i, cursor += sizeof(line) - 1)
        memcpy(cursor, line, sizeof(line) - 1);
    memcpy(cursor, tail, sizeof(tail) - 1);
    fixture f;
    CHECK(build_fixture(&f, bytes, size, litryn_allocator_system()));
    free(bytes);
    CHECK(stored(&f));

    litryn_authored_update_measurement m;
    *out_work = (litryn_authored_lower_measurement){0};
    *out_visits = 0;
#define LOCAL_STEP(position, removed, text) \
    do \
    { \
        CHECK(step(&f, (position), (removed), (text), sizeof(text) - 1, \
                   LITRYN_AUTHORED_UPDATE_LOCAL, &m)); \
        CHECK(m.full_lower_calls == 0 && m.normalized_regions == 1); \
        add_lower_measurement_to(out_work, &m.lowering); \
        *out_visits += m.owner_queries; \
    } while (0)
    /* Insert and delete in ordinary prose. */
    LOCAL_STEP(find_bytes(&f, "Alpha") + 2, 0, "x");
    LOCAL_STEP(find_bytes(&f, "Alxpha") + 2, 1, "");
    /* Enter, then join the paragraphs again. */
    LOCAL_STEP(find_bytes(&f, "Last") + 4, 1, "\n\n");
    LOCAL_STEP(find_bytes(&f, "Last") + 4, 2, " ");
    /* Formatting wraps a word, in one edit. */
    LOCAL_STEP(find_bytes(&f, "Last"), 4, "\\strong{Last}");
    /* Inline and block receivers nested in the story. */
    LOCAL_STEP(find_bytes(&f, "bold"), 0, "very ");
    LOCAL_STEP(find_bytes(&f, "Quoted"), 0, "Well ");
    LOCAL_STEP(find_bytes(&f, "Title"), 0, "A ");
#undef LOCAL_STEP
    destroy_fixture(&f);
    return true;
}

static bool story_edits_lower_only_their_declaration(void)
{
    static const size_t sizes[] = {1, 100, 1000};
    litryn_authored_lower_measurement work[3];
    size_t visits[3];
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(unrelated_story_edit(sizes[i], &work[i], &visits[i]));
    }
    /* The syntax visited and the semantics produced are those of the edited story, exactly. */
    CHECK(work[0].syntax_nodes != 0 && work[0].semantic_records_produced != 0);
    for (size_t i = 1; i < 3; ++i)
    {
        CHECK(work[i].syntax_nodes == work[0].syntax_nodes);
        CHECK(work[i].syntax_metadata_records_visited == work[0].syntax_metadata_records_visited);
        CHECK(work[i].semantic_records_produced == work[0].semantic_records_produced);
        CHECK(work[i].authored_nodes == work[0].authored_nodes);
        /* The one index search over root children is logarithmic in their count, which does not
         * change here: two stories whatever their size. */
        CHECK(visits[i] == visits[0]);
    }
    return true;
}

/* A typing edit inside one story lowers the paragraphs around it, not the story: the same work
 * however many other paragraphs the story has, each result equal to the full lowering. */
static bool story_paragraph_edit(size_t others, litryn_authored_lower_measurement *out_work)
{
    static const char head[] = "\\story(a,through:[]){\n";
    static const char line[] = "Another paragraph of the same story.\n\n";
    static const char middle[] = "Alpha words \\strong{bold} and \\emph{soft}.\n\n"
                                 "\\block(style:quote){Quoted text.}\n\n"
                                 "Last words.\n\n";
    static const char tail[] = "Closing paragraph.\n}\n";
    const size_t size =
        sizeof(head) - 1 + 2 * others * (sizeof(line) - 1) + sizeof(middle) - 1 + sizeof(tail) - 1;
    char *bytes = malloc(size);
    CHECK(bytes != NULL);
    char *cursor = bytes;
    memcpy(cursor, head, sizeof(head) - 1);
    cursor += sizeof(head) - 1;
    for (size_t i = 0; i < others; ++i, cursor += sizeof(line) - 1)
        memcpy(cursor, line, sizeof(line) - 1);
    memcpy(cursor, middle, sizeof(middle) - 1);
    cursor += sizeof(middle) - 1;
    for (size_t i = 0; i < others; ++i, cursor += sizeof(line) - 1)
        memcpy(cursor, line, sizeof(line) - 1);
    memcpy(cursor, tail, sizeof(tail) - 1);
    fixture f;
    CHECK(build_fixture(&f, bytes, size, litryn_allocator_system()));
    free(bytes);
    litryn_authored_update_measurement m;
    *out_work = (litryn_authored_lower_measurement){0};
#define LOCAL_STEP(position, removed, text) \
    do \
    { \
        CHECK(step(&f, (position), (removed), (text), sizeof(text) - 1, \
                   LITRYN_AUTHORED_UPDATE_LOCAL, &m)); \
        CHECK(m.full_lower_calls == 0 && m.normalized_regions == 1); \
        add_lower_measurement_to(out_work, &m.lowering); \
    } while (0)
    LOCAL_STEP(find_bytes(&f, "Alpha") + 2, 0, "x");
    LOCAL_STEP(find_bytes(&f, "Alxpha") + 2, 1, "");
    LOCAL_STEP(find_bytes(&f, "Last") + 4, 1, "\n\n");
    LOCAL_STEP(find_bytes(&f, "Last") + 4, 2, " ");
    LOCAL_STEP(find_bytes(&f, "Last"), 4, "\\strong{Last}");
    LOCAL_STEP(find_bytes(&f, "bold"), 0, "very ");
    LOCAL_STEP(find_bytes(&f, "Quoted"), 0, "Well ");
    /* Typing into the blank line between paragraphs makes one; deleting a paragraph whole. */
    LOCAL_STEP(find_bytes(&f, "Last") - 1, 0, "Between");
    /* A paragraph of its own whose text is deleted makes none: its bytes join the next one's
     * gap, still local; then its blank lines go. */
    LOCAL_STEP(find_bytes(&f, "soft}.") + 6, 0, "\n\nQ");
    LOCAL_STEP(find_bytes(&f, "soft}.\n\nQ") + 8, 1, "");
    LOCAL_STEP(find_bytes(&f, "soft}.") + 6, 2, "");
    /* The story's last paragraph and its first, emptied: their bytes trail or lead the rest. */
    LOCAL_STEP(find_bytes(&f, "Closing paragraph."), sizeof("Closing paragraph.") - 1, "");
    LOCAL_STEP(find_bytes(&f, "\\story(a,through:[]){\n") + sizeof(head) - 1, 0, "First.\n\n");
    LOCAL_STEP(find_bytes(&f, "First."), sizeof("First.") - 1, "");
#undef LOCAL_STEP
    /* The parser reparses this one whole; any route, held to the full lowering. */
    CHECK(step(&f, find_bytes(&f, "Last"), sizeof("Last words.\n\n") - 1, "", 0, -1, &m));
    destroy_fixture(&f);
    return true;
}

static bool story_edits_lower_only_their_paragraphs(void)
{
    static const size_t sizes[] = {1, 100, 1000};
    litryn_authored_lower_measurement work[3];
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(story_paragraph_edit(sizes[i], &work[i]));
    }
    CHECK(work[0].syntax_nodes != 0 && work[0].authored_nodes != 0);
    for (size_t i = 1; i < 3; ++i)
    {
        CHECK(work[i].syntax_nodes == work[0].syntax_nodes);
        CHECK(work[i].semantic_records_produced == work[0].semantic_records_produced);
        CHECK(work[i].authored_nodes == work[0].authored_nodes);
    }
    return true;
}

/* The handles of `node` and what it holds in preorder, children then entries, at most `capacity`;
 * their count. */
static size_t subtree_handles(const litryn_authored_result *r, litryn_authored_handle top,
                              litryn_u32 *out, size_t capacity)
{
    litryn_authored_handle stack[256];
    size_t depth = 0;
    size_t count = 0;
    stack[depth++] = top;
    while (depth != 0)
    {
        const litryn_authored_handle node = stack[--depth];
        litryn_authored_node_info info;
        if (count == capacity || litryn_authored_result_node(r, node, &info) != LITRYN_OK)
            return SIZE_MAX;
        out[count++] = node.index;
        for (size_t i = info.entry_count; i-- != 0;)
        {
            litryn_authored_entry entry;
            if (depth == 256 || litryn_authored_result_entry(r, node, i, &entry) != LITRYN_OK)
                return SIZE_MAX;
            stack[depth++] = entry.target;
        }
        for (size_t i = info.child_count; i-- != 0;)
        {
            if (depth == 256 ||
                litryn_authored_result_child(r, node, i, &stack[depth++]) != LITRYN_OK)
                return SIZE_MAX;
        }
    }
    return count;
}

static size_t preorder_handles(const litryn_authored_result *r, litryn_u32 *out, size_t capacity)
{
    return subtree_handles(r, litryn_authored_result_root(r), out, capacity);
}

/* A paragraph lowered again in the shape it had keeps its nodes' handles, and so do the story,
 * its body and the document above them, from the first edit on: what was derived from them names
 * them still. One whose shape changes keeps the story's. */
static bool story_paragraph_edits_keep_handles(void)
{
    fixture f;
    const char bytes[] = "\\story(a,through:[]){\n"
                         "Alpha.\n"
                         "\n"
                         "Beta \\strong{bold}.\n"
                         "\n"
                         "Gamma.\n"
                         "}\n";
    litryn_authored_update_measurement m;
    litryn_u32 before[256];
    litryn_u32 after[256];
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    for (size_t k = 0; k < 3; ++k)
    {
        const size_t n = preorder_handles(f.result, before, 256);
        static const char *const at[] = {"Beta", "Gamma", "Alpha"};
        CHECK(step(&f, find_bytes(&f, at[k]) + 2, 0, "x", 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(n != SIZE_MAX && preorder_handles(f.result, after, 256) == n);
        CHECK(memcmp(before, after, n * sizeof(*before)) == 0);
    }
    /* A paragraph that gains a node: the nodes before it keep theirs. */
    const size_t n = preorder_handles(f.result, before, 256);
    CHECK(step(&f, find_bytes(&f, "Alxpha"), 0, "\\emph{A} ", sizeof("\\emph{A} ") - 1,
               LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    const size_t grown = preorder_handles(f.result, after, 256);
    CHECK(n != SIZE_MAX && grown != SIZE_MAX && grown > n);
    CHECK(after[0] == before[0] && after[1] == before[1] && after[2] == before[2]);
    destroy_fixture(&f);
    return true;
}

/* The call that begins at `start`, one of the native formats or another. */
static bool call_at(const litryn_authored_result *r, size_t start, litryn_authored_handle *out)
{
    size_t length = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(r, &h);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin own;
        CHECK(litryn_authored_result_node(r, h, &info) == LITRYN_OK);
        if ((info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
             info.kind == LITRYN_AUTHORED_STRONG || info.kind == LITRYN_AUTHORED_EMPHASIS) &&
            litryn_authored_result_whole(r, h, &own) == LITRYN_OK && own.start == start &&
            own.length > length)
        {
            length = own.length;
            *out = h;
        }
    }
    return length != 0;
}

/* The calls in a paragraph that is split, joined or put in another call are what they were, with
 * all they hold: whatever holds them now, their handles name them still. */
static bool calls_keep_handles_in_other_paragraphs(void)
{
    static const char bytes[] =
        "\\story(a,through:[]){\nAlpha.\n\nBeta \\strong{bold} and \\link(\"there\"){more "
        "\\emph{still}} words.\n\nGamma.\n}\n";
    static const char *const calls[] = {"\\strong{bold}", "\\link(", "\\emph{still}"};

    static const struct
    {
        const char *at; /* An edit stands `past` bytes into this. */
        size_t past, removed;
        const char *inserted;
    } edits[][2] = {{{"Beta ", 5, 0, "\n\n"}},
                    {{"\n\n\\strong", 0, 2, ""}},
                    {{"and ", 3, 1, "\n\n"}},
                    {{"and\n\n", 3, 2, " "}},
                    {{"Alpha.\n\n", 6, 2, " "}},
                    {{"Alpha. ", 6, 1, "\n\nNew.\n\n"}},
                    {{"words", 0, 5, "\\strong{words}"}},
                    {{"Beta ", 5, 0, "\\color(red){"}, {"still}}", 7, 0, "}"}},
                    {{"\\color(red){", 0, 12, "\n\n"}, {"still}}}", 7, 1, "\n\n"}}};

    fixture f;
    litryn_authored_update_measurement m;
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
    {
        litryn_u32 was[3][64];
        size_t count[3];
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_authored_handle call;
            CHECK(call_at(f.result, find_bytes(&f, calls[k]), &call));
            count[k] = subtree_handles(f.result, call, was[k], 64);
            CHECK(count[k] != SIZE_MAX && count[k] > 1);
        }
        litryn_source_edit both[2];
        size_t made = 0;
        for (; made < 2 && edits[i][made].at != NULL; ++made)
        {
            both[made] = (litryn_source_edit){
                find_bytes(&f, edits[i][made].at) + edits[i][made].past, edits[i][made].removed,
                edits[i][made].inserted, strlen(edits[i][made].inserted)};
        }
        CHECK(step_batch(&f, both, made, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_authored_handle call;
            litryn_u32 now[64];
            CHECK(call_at(f.result, find_bytes(&f, calls[k]), &call));
            CHECK(subtree_handles(f.result, call, now, 64) == count[k] &&
                  memcmp(was[k], now, count[k] * sizeof(now[0])) == 0);
        }
    }
    destroy_fixture(&f);
    return true;
}

static bool body_endpoint_updates(void)
{
    fixture f;
    const char bytes[] = "\\paginate(text){First.\n\nLast.}\n";
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    size_t closer = sizeof(bytes) - 3;
    static const char *const additions[] = {"!", "\n\nA paragraph.", "\n\n\\blankline",
                                            "\n\n\\strong{Next}"};
    for (size_t i = 0; i < sizeof(additions) / sizeof(*additions); ++i)
    {
        litryn_authored_update_measurement m;
        const size_t n = strlen(additions[i]);
        CHECK(step(&f, closer, 0, additions[i], n, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(m.body_spliced && !m.full_lower_calls);
        closer += n;
    }
    destroy_fixture(&f);
    return true;
}

/* A declaration made and taken away many times over is an item with a new number each time: past
 * the numbers a short file's maps hold, it is still the file's own and no text's. */
static bool declarations_come_and_go(void)
{
    fixture f;
    const char bytes[] = "\\let(x: 1)\n\n\\paginate(a){One.\n\nTwo.\n\nThree.\n\nFour.\n\nFive.\n\n"
                         "Six.\n\nSeven.\n\nEight.\n\nNine.\n\nTen.\n\nEleven.\n\nTwelve.}\n";
    const char added[] = "\\let(y: 2)\n";
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    const size_t at = find_bytes(&f, "\n\\paginate");
    for (size_t i = 0; i < 40; ++i)
    {
        litryn_authored_update_measurement m;
        CHECK(step(&f, at, 0, added, sizeof(added) - 1, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(step(&f, at, sizeof(added) - 1, "", 0, LITRYN_AUTHORED_UPDATE_LOCAL, &m));
    }
    destroy_fixture(&f);
    return true;
}

/* An edit counts the Lua it makes again, or lies in: none for a style's or a text's; and one of a
 * command's inputs, Content among them, or of its Lua counts the command (step holds the bytes of
 * the rest to what they were). */
static bool lua_is_counted(void)
{
    static const char bytes[] =
        "\\lua{n = 0}\n\\style(a, leading: 12pt)\n"
        "\\command(k, inputs: (t: {One two}, n: 1), takes: inline){return doc.text(n)}\n"
        "\\paginate(s){First.\n\nSecond \\k{it}.}\n";

    static const struct
    {
        const char *at, *put;
        bool lua;
    } edits[] = {{"2pt", "1", false},
                 {"First", "The ", false},
                 {"it}", "of ", false},
                 {" two", " and", true},
                 {"1), takes", "2", true},
                 {"n = 0", "local ", true},
                 {"return", "local x = 1 ", true},
                 {"\\style", "\\let(y: 2)\n", false},
                 {"\\let(y", "\\lua{m = 1}\n", true}};

    fixture f;
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    for (size_t i = 0; i < sizeof(edits) / sizeof(*edits); ++i)
    {
        litryn_authored_update_measurement m;
        CHECK(step(&f, find_bytes(&f, edits[i].at), 0, edits[i].put, strlen(edits[i].put),
                   LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(!m.full_lower_calls && (m.storage.lua_bodies_replaced != 0) == edits[i].lua);
    }
    destroy_fixture(&f);
    return true;
}

/* Edits that change the shape of the file take whichever route the evidence admits. step() holds
 * each to the independent full lowering, whatever that route was. */
static bool story_shape_edits_match_full_lowering(void)
{
    fixture f;
    const char bytes[] = "\\story(a,through:[]){\n"
                         "Alpha.\n"
                         "\n"
                         "Beta.\n"
                         "}\n"
                         "\n"
                         "\\story(b,through:[]){\n"
                         "Gamma.\n"
                         "}\n";
    litryn_authored_update_measurement m;
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));
    /* Deleting a closer makes the first story swallow the second; restoring it separates them. */
    const size_t closer = find_bytes(&f, "Beta.\n}") + 6;
    CHECK(step(&f, closer, 1, "", 0, -1, &m));
    CHECK(step(&f, closer, 0, "}", 1, -1, &m));
    /* An unbalanced brace in prose, then its removal. */
    const size_t alpha = find_bytes(&f, "Alpha");
    CHECK(step(&f, alpha, 0, "{", 1, -1, &m));
    CHECK(step(&f, alpha, 1, "", 0, -1, &m));
    /* A story's own options are not its body. */
    const size_t id = find_bytes(&f, "\\story(b");
    CHECK(step(&f, id + 7, 1, "c", 1, -1, &m));
    /* An edit between declarations. */
    CHECK(step(&f, find_bytes(&f, "\\story(c,through:[])"), 0, "\n", 1, -1, &m));
    destroy_fixture(&f);
    return true;
}

/* Edits in several paragraphs of one story at once, as Replace All, carets in several paragraphs
 * and a style over several paragraphs make them: each run of paragraphs holding changes is one
 * splice of the story's text, in order, and the result is the full lowering's. */
static bool story_edits_in_several_paragraphs_splice_each(void)
{
    fixture f;
    const char bytes[] = "\\story(a,through:[]){\n"
                         "Para 0 of the river.\n\nPara 1 of the river.\n\nPara 2 of the river.\n\n"
                         "Para 3 of the river.\n\nPara 4 of the river.\n\nPara 5 of the river.\n"
                         "}\n";
    litryn_authored_update_measurement m;
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, litryn_allocator_system()));

    /* Replace All: "river" in every paragraph, six splices of one paragraph each. */
    {
        litryn_source_edit edits[6];
        size_t from = 0;
        for (size_t i = 0; i < 6; ++i)
        {
            from = find_bytes_after(&f, "river", from);
            edits[i] = (litryn_source_edit){from, 5, "brook", 5};
            from += 5;
        }
        CHECK(step_batch(&f, edits, 6, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.full_lower_calls == 0 && m.body_span_count == 6 &&
              m.storage.paired);
        for (size_t i = 0; i < 6; ++i)
        {
            CHECK(m.body_spans[i].first == i && m.body_spans[i].count == 1 &&
                  m.body_spans[i].made == 1 && m.body_spans[i].change_first == i &&
                  m.body_spans[i].change_count == 1);
        }
    }
    /* One change over a paragraph's end and the next one's start, each as long as it was, and back:
     * both are stated, though their nodes read alike. */
    {
        static const char *const over[][2] = {{"k.\n\nPara 1", "n.\n\nC"},
                                              {"n.\n\nCara 1", "k.\n\nP"}};
        for (size_t i = 0; i < 2; ++i)
        {
            const litryn_source_edit edit = {find_bytes(&f, over[i][0]), 5, over[i][1], 5};
            CHECK(step_batch(&f, &edit, 1, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
            CHECK(m.body_spliced && m.body_span_count == 1 && m.body_spans[0].first == 0 &&
                  m.body_spans[0].count == 2 && m.body_spans[0].made == 2);
        }
    }
    /* Two carets: a letter in paragraph 1 and a break in paragraph 4, which makes two. */
    {
        const litryn_source_edit edits[2] = {{find_bytes(&f, "Para 1") + 4, 0, "x", 1},
                                             {find_bytes(&f, "Para 4 of") + 6, 1, "\n\n", 2}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == 2 && !m.storage.paired);
        CHECK(m.body_spans[0].first == 1 && m.body_spans[0].count == 1 &&
              m.body_spans[0].made == 1);
        CHECK(m.body_spans[1].first == 4 && m.body_spans[1].count == 1 &&
              m.body_spans[1].made == 2);
    }
    /* A style over paragraphs 2 to 3 (now numbered so): each paragraph's part wrapped, two
     * changes in each, one splice each; then two changes in one paragraph, one splice. */
    {
        const size_t two = find_bytes(&f, "Para 2");
        const size_t three = find_bytes(&f, "Para 3");
        const litryn_source_edit edits[4] = {{two + 5, 0, "\\strong{", 8},
                                             {two + 19, 0, "}", 1},
                                             {three, 0, "\\strong{", 8},
                                             {three + 6, 0, "}", 1}};
        CHECK(step_batch(&f, edits, 4, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == 2);
        CHECK(m.body_spans[0].first == 2 && m.body_spans[0].change_first == 0 &&
              m.body_spans[0].change_count == 2);
        CHECK(m.body_spans[1].first == 3 && m.body_spans[1].change_first == 2 &&
              m.body_spans[1].change_count == 2);
        const size_t zero = find_bytes(&f, "Para 0");
        const litryn_source_edit same[2] = {{zero, 0, "A", 1}, {zero + 6, 0, "B", 1}};
        CHECK(step_batch(&f, same, 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == 1 && m.body_spans[0].first == 0 &&
              m.body_spans[0].change_count == 2);
    }
    /* Emptying the first paragraph and the last together: their bytes join the gaps, and each
     * splice is stated with the paragraph beside it. */
    {
        const size_t first = find_bytes(&f, "APara 0");
        const size_t last = find_bytes(&f, "Para 5 of the brook.");
        const litryn_source_edit edits[2] = {{first, sizeof("APara 0B of the brook.") - 1, "", 0},
                                             {last, sizeof("Para 5 of the brook.") - 1, "", 0}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == 2);
        CHECK(m.body_spans[0].first == 0 && m.body_spans[0].count == 2 &&
              m.body_spans[0].made == 1);
        CHECK(m.body_spans[1].first == 5 && m.body_spans[1].count == 2 &&
              m.body_spans[1].made == 1);
    }
    destroy_fixture(&f);

    /* A letter in each of 500 paragraphs: 500 splices; and over 40, a Replace All of each
     * paragraph's "river" with each allocation failing in turn (the lists of splices grow through
     * 1, 2, 4 ... 32), which leaves the result as it was. */
    for (size_t count = 500; count; count = count == 500 ? 40 : 0)
    {
        static const char line[] = "Para of the river.\n\n";
        const size_t MANY = count;

        test_allocator_state *state = calloc(1, sizeof(*state));
        char *many = malloc(32 + MANY * sizeof(line));
        CHECK(state != NULL && many != NULL);
        size_t length = (size_t)sprintf(many, "\\story(a,through:[]){\n");
        for (size_t i = 0; i < MANY; ++i)
        {
            memcpy(many + length, line, sizeof(line) - 1);
            length += sizeof(line) - 1;
        }
        memcpy(many + length, "}\n", 2);
        length += 2;
        CHECK(build_fixture(&f, many, length, test_allocator_make(state)));
        free(many);
        litryn_source_edit *edits = calloc(MANY, sizeof(*edits));
        CHECK(edits != NULL);
        size_t at = 0;
        for (size_t i = 0; i < MANY; ++i)
        {
            at = find_bytes_after(&f, "Para", at) + 4;
            edits[i] = (litryn_source_edit){at, 0, "x", 1};
        }
        CHECK(step_batch(&f, edits, MANY, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == MANY);
        for (size_t i = 0; i < MANY; ++i)
        {
            CHECK(m.body_spans[i].first == i && m.body_spans[i].count == 1 &&
                  m.body_spans[i].made == 1 && m.body_spans[i].change_first == i &&
                  m.body_spans[i].change_count == 1);
        }
        if (MANY == 500)
        {
            destroy_fixture(&f);
            free(edits);
            CHECK(state->live_count == 0 && !state->metadata_error);
            free(state);
            continue;
        }
        /* "river" to "brook" in every one, each allocation failing in turn. */
        litryn_text_change *changes = calloc(MANY, sizeof(*changes));
        CHECK(changes != NULL);
        at = 0;
        for (size_t i = 0; i < MANY; ++i)
        {
            at = find_bytes_after(&f, "river", at);
            edits[i] = (litryn_source_edit){at, 5, "brook", 5};
            changes[i] = (litryn_text_change){at, 5, 5};
            at += 5;
        }
        const size_t n = litryn_source_length(f.source);
        const litryn_u64 r = litryn_source_revision(f.source);
        const litryn_text_transition transition = {r, r + 1, n, n, changes, MANY};
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_source_apply(f.source, r, edits, MANY) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_result *next = NULL;
        litryn_authored_sidecar *next_sidecar = NULL;
        size_t failures = 0;
        for (size_t ordinal = 1;; ++ordinal)
        {
            const size_t before = state->live_bytes;
            next = f.result;
            next_sidecar = f.sidecar;
            state->fail_on_attempt = state->attempts + ordinal;
            const litryn_result status = litryn_authored_update(
                f.result, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &transition,
                evidence, &next, &next_sidecar, &m);
            state->fail_on_attempt = 0;
            if (status == LITRYN_OK)
            {
                break;
            }
            ++failures;
            CHECK(next == f.result && next_sidecar == f.sidecar && state->live_bytes == before &&
                  !state->metadata_error);
            CHECK(ordinal < 1000000);
        }
        CHECK(failures > 20 && m.body_spliced && m.body_span_count == MANY);
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_result_destroy(f.result);
        litryn_authored_sidecar_destroy(f.sidecar);
        f.result = next;
        f.sidecar = next_sidecar;
        CHECK(oracle_equal(&f));
        destroy_fixture(&f);
        free(changes);
        free(edits);
        CHECK(state->live_count == 0 && state->live_bytes == 0 && !state->metadata_error);
        free(state);
    }

    /* Each allocation of a splice of three spans failing in turn leaves the result as it was. */
    test_allocator_state *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    CHECK(build_fixture(&f, bytes, sizeof(bytes) - 1, test_allocator_make(state)));
    const size_t at[3] = {find_bytes(&f, "Para 0") + 4, find_bytes(&f, "Para 2") + 4,
                          find_bytes(&f, "Para 5") + 4};
    const litryn_source_edit edits[3] = {
        {at[0], 0, "x", 1}, {at[1], 0, "\n\ny", 3}, {at[2], 0, "z", 1}};
    const litryn_text_change changes[3] = {{at[0], 0, 1}, {at[1], 0, 3}, {at[2], 0, 1}};
    const litryn_text_transition transition = {1,       2, sizeof(bytes) - 1, sizeof(bytes) + 4,
                                               changes, 3};
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_source_apply(f.source, 1, edits, 3) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                              &evidence) == LITRYN_OK);
    size_t failures = 0;
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *next_sidecar = NULL;
    for (size_t ordinal = 1;; ++ordinal)
    {
        const size_t before = state->live_bytes;
        next = f.result;
        next_sidecar = f.sidecar;
        state->fail_on_attempt = state->attempts + ordinal;
        const litryn_result status = litryn_authored_update(
            f.result, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &transition,
            evidence, &next, &next_sidecar, &m);
        state->fail_on_attempt = 0;
        if (status == LITRYN_OK)
        {
            break;
        }
        ++failures;
        CHECK(next == f.result && next_sidecar == f.sidecar && state->live_bytes == before &&
              !state->metadata_error);
        CHECK(litryn_authored_result_check(f.result) == LITRYN_OK);
        CHECK(ordinal < 8192);
    }
    CHECK(failures > 20 && m.body_spliced && m.full_lower_calls == 0 && m.body_span_count == 3);
    CHECK(m.body_spans[1].first == 2 && m.body_spans[1].made == 2);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_result_destroy(f.result);
    litryn_authored_sidecar_destroy(f.sidecar);
    f.result = next;
    f.sidecar = next_sidecar;
    CHECK(oracle_equal(&f));
    destroy_fixture(&f);
    CHECK(state->live_count == 0 && state->live_bytes == 0 && !state->metadata_error &&
          state->allocations == state->deallocations);
    free(state);
    return true;
}

static bool content_over(const litryn_authored_result *r, size_t start, size_t length,
                         litryn_authored_handle *out)
{
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(r, &h);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_node(r, h, &info) == LITRYN_OK);
        if (info.kind == LITRYN_AUTHORED_CONTENT &&
            litryn_authored_result_origin(r, h, 0, &origin) == LITRYN_OK && origin.start == start &&
            origin.length == length)
        {
            *out = h;
            return true;
        }
    }
    return false;
}

/* Region [first, end) of the records' node `owner`, which full lowering holds as `content`, lowered
 * alone: child for child what the body has over those bytes. */
static bool region_equal(const fixture *f, litryn_authored_handle content,
                         const litryn_authored_syntax_region *region)
{
    size_t start[LITRYN_BLOCK_METRICS];
    size_t end[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&f->syntax->records, region->first, start);
    litryn_blocks_prefix(&f->syntax->records, region->end, end);
    litryn_authored_result *alone = NULL;
    CHECK(litryn_authored_lower_region(litryn_allocator_system(), f->source, f->syntax,
                                       (litryn_source_id){SOURCE_ID}, region, NULL,
                                       &alone) == LITRYN_OK);
    litryn_authored_handle made;
    litryn_authored_node_info made_info;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_child(alone, litryn_authored_result_root(alone), 0, &made) ==
              LITRYN_OK &&
          litryn_authored_result_node(alone, made, &made_info) == LITRYN_OK &&
          litryn_authored_result_node(f->result, content, &info) == LITRYN_OK);
    size_t next = 0;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_origin origin;
        CHECK(litryn_authored_result_child(f->result, content, i, &child) == LITRYN_OK &&
              litryn_authored_result_origin(f->result, child, 0, &origin) == LITRYN_OK);
        if (origin.start < start[0] || origin.start >= end[0])
        {
            continue;
        }
        litryn_authored_handle other;
        bool equal = false;
        CHECK(origin.start + origin.length <= end[0]);
        CHECK(litryn_authored_result_child(alone, made, next++, &other) == LITRYN_OK &&
              litryn_authored_subtree_equal(f->result, child, alone, other, NULL, 0, 0, &equal) ==
                  LITRYN_OK &&
              equal);
    }
    CHECK(next == made_info.child_count);
    litryn_authored_result_destroy(alone);
    return true;
}

/* The parts of a text one after the other, every second one `others` times over. */
static char *text_of_parts(const char *const *parts, size_t count, size_t others,
                           size_t *out_length)
{
    char *bytes = NULL;
    size_t length = 0;
    for (int writing = 0; writing < 2; ++writing)
    {
        size_t at = 0;
        for (size_t i = 0; i < count; ++i)
        {
            for (size_t k = 0; k < (i % 2 != 0 ? others : 1); ++k)
            {
                const size_t n = strlen(parts[i]);
                if (writing != 0)
                {
                    memcpy(bytes + at, parts[i], n);
                }
                at += n;
            }
        }
        length = at;
        bytes = writing != 0 ? bytes : malloc(length);
        if (bytes == NULL)
        {
            return NULL;
        }
    }
    *out_length = length;
    return bytes;
}

/* A text whose edited places lie in bodies inside bodies, with `others` paragraphs or items on
 * each side of every one of them. */
static char *nested_text(size_t others, size_t *out_length)
{
    static const char *const parts[] = {
        "\\paginate(a){\nBefore.\n\n\\block(style: quote){\n",
        "Paragraph of the block.\n\n",
        "\\list{\n",
        "\\item{Another item.}\n",
        "\\item{Alpha words.\n\n\\list{\n",
        "\\item{Inner item.}\n",
        "\\item{Deep one\\footnote{Note one.\n\nNote two.}}\n\\item{Deep two.}\n",
        "\\item{Inner item.}\n",
        "}\n}\n",
        "\\item{Another item.}\n",
        "}\n\n",
        "Paragraph of the block.\n\n",
        "Last of the block.}\n\nAfter.\n}\n",
    };
    return text_of_parts(parts, sizeof(parts) / sizeof(parts[0]), others, out_length);
}

/* One with a list of `others` items in a block in a block, which hold little besides. */
static char *held_text(size_t others, size_t *out_length)
{
    static const char *const parts[] = {
        "\\paginate(a){\nBefore.\n\n\\block{\nOpening.\n\n\\block{Its words.\n\n\\list{\n",
        "\\item{An item of it.}\n",
        "}\n\nAfter it.}\n\nClosing.}\n\nAfter.\n}\n",
    };
    return text_of_parts(parts, sizeof(parts) / sizeof(parts[0]), others, out_length);
}

/* One whose edited paragraph has `others` commands on each side of the place in its middle, in the
 * text's own body or in one of its own from `open` to `shut`. */
static char *worded_text(const char *open, const char *shut, size_t others, size_t *out_length)
{
    char first[96];
    char last[96];
    const char *const parts[] = {
        first,
        "\\emph{slanted} words and x^{2},\n",
        "a \\strong{middle} one, then ",
        "\\mark(anchor: above){words} and \\(y\\) ",
        last,
    };
    snprintf(first, sizeof(first), "\\paginate(a){\nBefore.\n\n%sFirst words, ", open);
    snprintf(last, sizeof(last), "to the last.%s\n\nAfter.\n}\n", shut);
    return text_of_parts(parts, sizeof(parts) / sizeof(parts[0]), others, out_length);
}

static char *styled_text(size_t others, size_t *out_length)
{
    return worded_text("", "", others, out_length);
}

/* In a body whose paragraphs are no nodes, */
static char *quoted_text(size_t others, size_t *out_length)
{
    return worded_text("\\quote{Said.\n\n", "\n\nSo.}", others, out_length);
}

/* and in one that ends with its paragraph, in another paragraph's words and on a line of its own.
 */
static char *formatted_text(size_t others, size_t *out_length)
{
    return worded_text("Some \\format(size: 9pt){", "} more.", others, out_length);
}

static char *headed_text(size_t others, size_t *out_length)
{
    return worded_text("\\heading(level: 2){", "}", others, out_length);
}

/* In a mark, whose children are its own, */
static char *marked_text(size_t others, size_t *out_length)
{
    return worded_text("Some \\underline{", "} more.", others, out_length);
}

/* and in one in another. */
static char *twice_marked_text(size_t others, size_t *out_length)
{
    return worded_text("\\emph{Some \\strong{", "} more.}", others, out_length);
}

/* One with a literal of `others` lines on each side of the one in its middle. */
static char *coded_text(size_t others, size_t *out_length)
{
    static const char *const parts[] = {
        "\\paginate(a){\nBefore.\n\n\\verbatim{\n  The first line\n",
        "  for (each) line {\n\n",
        "    the middle one;\n",
        "  } of the {others}\n",
        "  the last line\n}\n\nAfter.\n}\n",
    };
    return text_of_parts(parts, sizeof(parts) / sizeof(parts[0]), others, out_length);
}

/* What each edit of `nested_text` lowers and stores: a letter, a break and its removal in an item
 * of the inner list, in the item round that list, in a note and in the block's own text. */
typedef struct nested_edit
{
    const char *at;
    size_t past, removed;
    const char *insert;
} nested_edit;

static const nested_edit nested_edits[] = {
    {"Deep two", 2, 0, "x"},
    {"Dexep two", 2, 1, ""},
    {"Deep two", 4, 0, "}\n\\item{"},
    {"Deep}\n\\item{", 4, 8, ""},
    {"\\item{Deep two", 0, 0, "\\item{New.}\n"},
    {"\\item{New.}\n", 0, 12, ""},
    {"Alpha", 2, 0, "x"},
    {"Alxpha words", 6, 0, "\n\n"},
    {"Alxpha\n\n", 6, 2, ""},
    {"Note two", 2, 0, "x"},
    {"Note one", 4, 0, "\n\n"},
    {"Note\n\n one", 4, 2, ""},
    {"Another item", 2, 0, "x"},
    {"Last of the block", 2, 0, "x"},
    {"Laxst of the block", 5, 0, "\n\n"},
    {"Laxst\n\n", 5, 2, ""},
};

enum
{
    NESTED_EDITS = sizeof(nested_edits) / sizeof(nested_edits[0])
};

typedef struct nested_work
{
    litryn_authored_lower_measurement lowering;
    litryn_authored_reuse_measurement storage;
    size_t touched; /* Bytes, as they are now. */
    size_t visited; /* To read what changed from the two results. */
} nested_work;

static bool nested_edit_work(size_t others, nested_work work[NESTED_EDITS])
{
    fixture f;
    size_t length = 0;
    char *bytes = nested_text(others, &length);
    CHECK(bytes != NULL && build_fixture(&f, bytes, length, litryn_allocator_system()));
    free(bytes);
    for (size_t i = 0; i < NESTED_EDITS; ++i)
    {
        const nested_edit *e = &nested_edits[i];
        litryn_authored_update_measurement m;
        litryn_authored_result *before = NULL;
        litryn_authored_handle content;
        litryn_authored_handle element;
        litryn_authored_handle text;
        litryn_authored_changes read;
        CHECK(litryn_authored_reuse_share(f.result, &before) == LITRYN_OK);
        CHECK(litryn_authored_result_root_content(before, &content) == LITRYN_OK &&
              litryn_authored_result_child(before, content, 0, &element) == LITRYN_OK &&
              text_of(before, element, &text));
        CHECK(step(&f, find_bytes(&f, e->at) + e->past, e->removed, e->insert, strlen(e->insert),
                   LITRYN_AUTHORED_UPDATE_LOCAL, &m));
        CHECK(read_document_changes(before, f.result, text, &read) && read.stated &&
              read.touched.length == 1);
        const size_t visited = read.visited;
        const size_t touched = ((const litryn_edit_range *)read.touched.data)[0].length;
        litryn_authored_changes_destroy(&read);
        litryn_authored_result_destroy(before);
        /* However deep, the statement names the text's own item round it. */
        CHECK(m.full_lower_calls == 0 && m.normalized_regions == 1 && m.body_spliced);
        CHECK(m.body_span_count == 1 && m.body_spans[0].first == 1 && m.body_spans[0].count == 1 &&
              m.body_spans[0].made == 1);
        work[i] = (nested_work){m.lowering, m.storage, touched, visited};
    }
    destroy_fixture(&f);
    return true;
}

/* An edit costs what it changes, however deep it lies and however long the lists and texts round
 * it are. */
static bool nested_edits_cost_their_own(void)
{
    static const size_t others[] = {100, 1000};
    static nested_work work[2][NESTED_EDITS];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(nested_edit_work(others[i], work[i]));
    }
    for (size_t i = 0; i < NESTED_EDITS; ++i)
    {
        const nested_work *few = &work[0][i];
        const nested_work *many = &work[1][i];
        CHECK(few->lowering.syntax_nodes != 0 && few->lowering.syntax_nodes < 80);
        CHECK(many->lowering.syntax_nodes == few->lowering.syntax_nodes);
        CHECK(many->storage.semantic_records_copied_or_created ==
              few->storage.semantic_records_copied_or_created);
        CHECK(few->touched < 80 && many->touched == few->touched);
        /* Each level's sequence is a tree, deeper by its length's logarithm. */
        CHECK(many->storage.sequence_nodes_created <= few->storage.sequence_nodes_created + 40);
        CHECK(few->visited < 300 && many->visited <= few->visited + 100);
    }
    return true;
}

/* Edits that part a long body in two and join the two again: the inner list, the list round it and
 * the block round that one; and one after a long list, which the list's end is read with. */
static const nested_edit parted_edits[] = {
    {"\\item{Deep two.}\n", 0, 0, "}\n\nBetween.\n\n\\list{\n"},
    {"}\n\nBetween.\n\n\\list{\n", 0, 20, ""},
    {"\\item{Alpha", 0, 0, "}\n\nBetween.\n\n\\list{\n"},
    {"}\n\nBetween.\n\n\\list{\n", 0, 20, ""},
    {"\\list{\n\\item{Another", 0, 0, "}\n\nBetween.\n\n\\block(style: quote){\n"},
    {"}\n\nBetween.\n\n\\block(style: quote){\n", 0, 35, ""},
    {"\\item{Another item.}\n}\n\n", 24, 0, "x"},
    {"}\n\nxParagraph", 3, 1, ""},
};

enum
{
    PARTED_EDITS = sizeof(parted_edits) / sizeof(parted_edits[0])
};

/* Words right after each block of `held_text`, and gone again; in the last line of one; and before
 * them. */
static const nested_edit held_edits[] = {
    {"Closing.}", 9, 0, "\n\nNew."},   {"\n\nNew.", 0, 6, ""},
    {"After it.}", 10, 0, "\n\nNew."}, {"\n\nNew.", 0, 6, ""},
    {"Closing.}", 9, 0, " Also."},     {"Closing.} Also.", 9, 6, ""},
    {"After it.}", 10, 0, " Also."},   {"Before.", 6, 0, " it"},
    {"Opening.", 0, 0, "The "},
};

/* A letter, a break of its line, of the paragraph and another command, each made and taken back: in
 * the words of a long paragraph and in those of a command in it; and at its two ends. No line gets
 * another indentation, by which all that follows on it is read. */
enum
{
    ONE_PARAGRAPH = 6 /* The first of them leave it one. */
};

static const nested_edit styled_edits[] = {
    {" one, then", 2, 0, "x"},
    {" oxne, then", 2, 1, ""},
    {"middle", 3, 0, "x"},
    {"midxdle", 3, 1, ""},
    {" one, then", 6, 0, "\n"},
    {" one, \nthen", 6, 1, ""},
    {" one, then", 6, 0, "\n\n"},
    {" one, \n\nthen", 6, 2, ""},
    {"\\strong", 0, 0, "\n\n"},
    {"\n\n\\strong", 0, 2, ""},
    {" one, then", 4, 0, "\\emph{z}"},
    {" one\\emph{z}, then", 4, 8, ""},
    {"First", 0, 0, "The "},
    {"the last.", 8, 0, " Also."},
};

/* An Enter in the words of a long command in a paragraph, which writes one on each side of it, and
 * its removal. */
static const nested_edit format_breaks[] = {
    {" one, then", 6, 0, "}\n\n\\format(size: 9pt){"},
    {" one, }\n\n\\format(size: 9pt){then", 6, 22, ""},
};

static const nested_edit mark_breaks[] = {
    {" one, then", 6, 0, "}\n\n\\underline{"},
    {" one, }\n\n\\underline{then", 6, 14, ""},
};

static const nested_edit two_mark_breaks[] = {
    {" one, then", 6, 0, "}}\n\n\\emph{\\strong{"},
    {" one, }}\n\n\\emph{\\strong{then", 6, 18, ""},
};

/* A letter and a line end in a line of a long literal, each made and taken back, two lines made
 * one, and a letter in its first line and in its last. */
static const nested_edit coded_edits[] = {
    {"the middle", 6, 0, "x"},  {"the mixddle", 6, 1, ""},      {"the middle", 6, 0, "\n"},
    {"the mi\nddle", 6, 1, ""}, {"the middle one;", 15, 1, ""}, {"the middle one;", 15, 0, "\n"},
    {"The first", 2, 0, "x"},   {"the last", 5, 0, "x"},
};

/* The bytes of both that `before` and `now` are stated to differ in, their first element holding
 * the text. */
static bool bytes_stated(const litryn_authored_result *before, const litryn_authored_result *now,
                         size_t *out)
{
    litryn_authored_changes read;
    litryn_authored_handle content;
    litryn_authored_handle element;
    litryn_authored_handle text;
    CHECK(litryn_authored_result_root_content(before, &content) == LITRYN_OK &&
          litryn_authored_result_child(before, content, 0, &element) == LITRYN_OK &&
          text_of(before, element, &text));
    CHECK(read_document_changes(before, now, text, &read) && read.stated);
    *out = 0;
    for (size_t i = 0; i < read.touched.length; ++i)
    {
        const litryn_edit_range *t = (const litryn_edit_range *)read.touched.data + i;
        *out += t->end - t->start + t->length;
    }
    litryn_authored_changes_destroy(&read);
    return true;
}

/* How many nodes and pieces of lists a reading of `before` that asked nothing is compared with
 * `now` by. */
static bool nodes_followed(const litryn_authored_result *before, const fixture *now, size_t *out)
{
    litryn_authored_followed followed;
    CHECK(litryn_authored_reads_follow(before, now->result, now->source, &followed) == LITRYN_OK);
    CHECK(followed.stated && followed.items && followed.stands);
    *out = followed.visited;
    litryn_authored_followed_destroy(&followed);
    return true;
}

/* Of each command round the edit the nodes that a reading looks at. */
enum
{
    PASSED = 8, /* The children of a paragraph's smaller part are passed one by one. */
    WHOLE = 64  /* A mark or a construct parted has all it holds looked at. */
};

/* What stands in a body or a paragraph read again goes on as it is, with every node in it: neither
 * its length nor that of the bodies round it is read again. With `followed`, of `worded_text`, it
 * is not stated to differ either, though the edit parts it or joins two, and a reading looks at
 * fewer than so many nodes for each of the `others`. Each has four children on both sides. */
static bool bodies_go_on(char *(*text)(size_t, size_t *), const nested_edit *edits, size_t count,
                         size_t followed)
{
    enum
    {
        MOST = 16
    };

    static const size_t others[] = {100, 1000};
    static litryn_authored_update_measurement m[2][MOST];
    static size_t stated[2][MOST];
    static size_t looked[2][MOST];
    CHECK(count <= MOST);
    for (size_t k = 0; k < 2; ++k)
    {
        fixture f;
        size_t length = 0;
        char *bytes = text(others[k], &length);
        CHECK(bytes != NULL && build_fixture(&f, bytes, length, litryn_allocator_system()));
        free(bytes);
        for (size_t i = 0; i < count; ++i)
        {
            const nested_edit *e = &edits[i];
            litryn_authored_result *before = NULL;
            CHECK(litryn_authored_reads_begin(f.result, &before) == LITRYN_OK && before &&
                  litryn_authored_reads_end(before) == LITRYN_OK);
            CHECK(step(&f, find_bytes(&f, e->at) + e->past, e->removed, e->insert,
                       strlen(e->insert), LITRYN_AUTHORED_UPDATE_LOCAL, &m[k][i]));
            CHECK(m[k][i].full_lower_calls == 0 && !m[k][i].storage.renumbered);
            CHECK(bytes_stated(before, f.result, &stated[k][i]));
            CHECK(nodes_followed(before, &f, &looked[k][i]));
            litryn_authored_result_destroy(before);
        }
        destroy_fixture(&f);
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_update_measurement *few = &m[0][i];
        const litryn_authored_update_measurement *many = &m[1][i];
        CHECK(few->lowering.syntax_nodes != 0 && few->lowering.syntax_nodes < 160);
        CHECK(many->lowering.syntax_nodes == few->lowering.syntax_nodes);
        CHECK(few->storage.semantic_records_copied_or_created < 120);
        CHECK(many->storage.semantic_records_copied_or_created ==
              few->storage.semantic_records_copied_or_created);
        if (followed &&
            (stated[0][i] >= 160 || stated[1][i] != stated[0][i] ||
             looked[0][i] >= followed * others[0] || looked[1][i] >= followed * others[1]))
        {
            fprintf(stderr,
                    "edit %zu at [%s]: %zu and %zu bytes stated to differ, %zu and %zu nodes "
                    "followed\n",
                    i, edits[i].at, stated[0][i], stated[1][i], looked[0][i], looked[1][i]);
            return false;
        }
    }
    return true;
}

/* A paragraph, and a call on lines of its own, are what they were, by the same handle, where a
 * paragraph is written right after them and where it goes again: the line end after them is
 * another then, and as wide. */
static bool what_stands_before_new_words_stays(void)
{
#define THREE(line, in) \
    "\\paginate(a){" line in "One." line line in "\\block{" line in "  Two." line in \
    "}" line line in "End." line "}" line

    static const struct
    {
        const char *document, *before, *words;
        size_t child;
    } texts[] = {
        {THREE("\n", ""), "One.", "\n\nMore.", 0},
        {THREE("\n", ""), "Two.\n}", "\n\nMore.", 1},
        {THREE("\n", "  "), "One.", "\n\n    More.", 0},
        {THREE("\n", "  "), "Two.\n  }", "\n\nMore.", 1},
        {THREE("\r\n", ""), "One.", "\r\n\r\nMore.", 0},
        {THREE("\r\n", "\t"), "Two.\r\n\t}", "\r\n\r\nMore.", 1},
    };

#undef THREE
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        fixture f;
        litryn_authored_handle root, element, body, was[3], now[4];
        litryn_authored_update_measurement m;
        const size_t length = strlen(texts[i].words);
        CHECK(build_fixture(&f, texts[i].document, strlen(texts[i].document),
                            litryn_allocator_system()));
        const size_t at = find_bytes(&f, texts[i].before) + strlen(texts[i].before);
        CHECK(litryn_authored_result_root_content(f.result, &root) == LITRYN_OK);
        CHECK(litryn_authored_result_child(f.result, root, 0, &element) == LITRYN_OK);
        CHECK(text_of(f.result, element, &body));
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(litryn_authored_result_child(f.result, body, k, &was[k]) == LITRYN_OK);
        }
        for (size_t turn = 0; turn < 2; ++turn)
        {
            const size_t more = turn == 0;
            litryn_authored_node_info info;
            CHECK(step(&f, at, more ? 0 : length, more ? texts[i].words : "", more ? length : 0,
                       LITRYN_AUTHORED_UPDATE_LOCAL, &m));
            CHECK(litryn_authored_result_node(f.result, body, &info) == LITRYN_OK &&
                  info.child_count == 3 + more);
            for (size_t k = 0; k < info.child_count; ++k)
            {
                CHECK(litryn_authored_result_child(f.result, body, k, &now[k]) == LITRYN_OK);
            }
            for (size_t k = 0; k < 3; ++k)
            {
                CHECK(
                    litryn_authored_handle_equal(was[k], now[k + (k > texts[i].child ? more : 0)]));
            }
        }
        destroy_fixture(&f);
    }
    return true;
}

/* A text in which a long body begins after `joint`: with `instead` in the place of that, what the
 * body holds, `each` many times with `within` among them, goes on in the one that `head` leaves
 * open, and is lowered again only where the calls round the two are not `alike`. */
typedef struct joined_text
{
    const char *head, *joint, *after, *each, *within, *tail, *instead;
    bool alike;
} joined_text;

/* What reads the call round it, or what stands beside it in its line, is what it is where it
 * stands now: an item in a list or a figure, a note in a note, a heading in an item or a cell, a
 * picture alone in its line, and a paragraph with a part on each side of the joint or with a
 * comment before it, whose line break is of its text. */
static bool joined_bodies_read_where_they_stand(void)
{
    static const char words[] = "Words.\n\n";
    static const char noted[] = "\\item{\\endnote{x}}\n";
    static const joined_text texts[] = {
        {"\\list{\n", "}\n\n\\figure{\n", "", "\\item{a}\n", "\\caption{b}\n", "}", "", false},
        {"\\figure{\n", "}\n\n\\list{\n", "", "\\item{a}\n", "\\caption{b}\n", "}", "", false},
        {"\\block{One\n\n", "}\n\n\\footnote{\n\n", "", words, "two\\endnote{x}\n\n", "}", "",
         false},
        {"\\footnote{One\n\n", "}\n\n\\block{\n\n", "", words, "two\\endnote{x}\n\n", "}", "",
         false},
        {"\\item{One\n\n", "}\n\n\\mine{\n\n", "", words, "\\heading{H}\n\n", "}", "", false},
        {"\\mine{One\n\n", "}\n\n\\cell{\n\n", "", words, "\\heading{H}\n\n", "}", "", false},
        {"\\block{One ", "}\n\n\\block{\n", "\\image(x)\n\n", words, "", "}", "", true},
        {"\\block{One\n", "}\n\n\\block{", "\\image(x) two\n\n", words, "", "}", "", true},
        {"\\block{One ", "}\n\n\\block{", "two\nthree\\{\nfour\n\n", words, "", "}", "", true},
        {"\\block{One\n\n-- c\n", "}\n\n\\block{\n\n", "two\n\n", words, "", "}", "", true},
        {"\\block{One\n\n-- c\ntwo\n\n", "}\n\n\\block{", "three\n\n", words, "", "}", "", true},
        /* In a list in it, */
        {"\\block{One\n\n", "}\n\n\\footnote{\n\n", "\\list{\n", noted, "", "}\n\nLast.}", "",
         false},
        {"\\block{One\n\n", "}\n\n\\block{\n\n", "\\list{\n", noted, "", "}\n\nLast.}", "", true},
        /* and in one in a body that stands as it stood, but for the name before it. */
        {"\\", "footnote", "{\nIts words.\n\n\\list{\n", noted, "", "}\n\nLast.}", "endnote",
         false},
    };

    enum
    {
        EACH = 60
    };

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        const joined_text *t = &texts[i];
        char bytes[4096];
        size_t at = 0;
#define WRITE(text) at += (size_t)snprintf(bytes + at, sizeof(bytes) - at, "%s", text)
        WRITE("\\paginate(a){\n");
        WRITE(t->head);
        const size_t start = at;
        WRITE(t->joint);
        WRITE(t->after);
        for (size_t k = 0; k < 2 * EACH; ++k)
        {
            WRITE(k == EACH ? t->within : "");
            WRITE(t->each);
        }
        WRITE(t->tail);
        WRITE("\n}\n");
#undef WRITE
        fixture f;
        CHECK(at < sizeof(bytes) - 1 && build_fixture(&f, bytes, at, litryn_allocator_system()));
        for (size_t turn = 0; turn < 3; ++turn)
        {
            const bool joins = turn % 2 == 0;
            litryn_authored_update_measurement m;
            const char *const out = joins ? t->joint : t->instead;
            const char *const in = joins ? t->instead : t->joint;
            CHECK(step(&f, start, strlen(out), in, strlen(in), LITRYN_AUTHORED_UPDATE_LOCAL, &m));
            CHECK((m.lowering.syntax_nodes < EACH) == t->alike);
        }
        destroy_fixture(&f);
    }
    return true;
}

/* A call in a long paragraph that is placed where it stands alone in its line, which its neighbours
 * say, goes on beside others, a word or a mark, though not with them where the edit is in its line.
 */
static bool placed_calls_read_their_lines(void)
{
    enum
    {
        EACH = 40
    };

    static const char *const words[] = {"\\emph{a} b ", "b \\emph{a} "};
    static const char placed[] = "\n\\mark(anchor: above){x}\n";

    static const struct
    {
        size_t past, removed; /* From the placed call's line end before it. */
        const char *insert;
    } edits[] = {
        {0, 1, " "},           {0, 1, "\n"}, {24, 1, " "}, {24, 1, "\n"}, {0, 0, " c"}, {0, 2, ""},
        {0, 0, "\\strong{d}"}, {0, 10, ""},  {1, 0, "-"},  {1, 1, ""},    {24, 0, "e"}, {24, 1, ""},
    };

    for (size_t beside = 0; beside < sizeof(words) / sizeof(words[0]); ++beside)
    {
        char bytes[2048];
        size_t at = 0;
        fixture f;
        for (size_t k = 0; k <= 2 * EACH + 2; ++k)
        {
            const char *const part = k == 0              ? "\\paginate(a){\n"
                                     : k == EACH         ? placed
                                     : k == 2 * EACH + 2 ? "\n}\n"
                                                         : words[beside];
            const size_t n = strlen(part);
            CHECK(at + n < sizeof(bytes));
            memcpy(bytes + at, part, n);
            at += n;
        }
        CHECK(build_fixture(&f, bytes, at, litryn_allocator_system()));
        const size_t call = find_bytes(&f, placed);
        for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i)
        {
            litryn_authored_update_measurement m;
            CHECK(step(&f, call + edits[i].past, edits[i].removed, edits[i].insert,
                       strlen(edits[i].insert), LITRYN_AUTHORED_UPDATE_LOCAL, &m));
            CHECK(m.lowering.syntax_nodes < 2 * EACH);
        }
        destroy_fixture(&f);
    }
    return true;
}

/* A result kept while the document goes on, and which initialization and numbering it is of. */
typedef struct kept_result
{
    read_result was;
    size_t generation;
} kept_result;

/* Before edit `i`: what the reader states between the present result and one of those kept, which
 * the present one then takes the place of. */
static bool changes_since_kept(const fixture *f, kept_result *kept, size_t count, size_t i,
                               size_t generation, size_t *apart)
{
    read_result now;
    size_t touched = 0;
    CHECK(read_now(f, f->result, &now));
    for (size_t k = 0; k < count; ++k)
    {
        if (kept[k].was.result == NULL)
        {
            continue;
        }
        if (kept[k].generation != generation)
        {
            CHECK(changes_unstated(&kept[k].was, &now) && changes_unstated(&now, &kept[k].was));
            continue;
        }
        CHECK(changes_hold(&kept[k].was, &now, litryn_authored_handle_null(), 5, &touched));
        CHECK(changes_hold(&now, &kept[k].was, litryn_authored_handle_null(), 5, &touched));
        *apart += touched != 0;
    }
    if (i % 2 == 0)
    {
        kept_result *k = &kept[i / 2 % count];
        litryn_authored_result_destroy(k->was.result);
        free(k->was.bytes);
        CHECK(litryn_authored_reuse_share(f->result, &now.result) == LITRYN_OK);
        *k = (kept_result){now, generation};
        return true;
    }
    free(now.bytes);
    return true;
}

/* A share of `result`, after a failure at each of its allocations and at each reference it takes.
 */
static bool share_failing(litryn_authored_result *result, test_allocator_state *state,
                          litryn_authored_result **out, size_t *failures)
{
    const size_t before = state->live_bytes;
    for (int retain = 0; retain < 2; ++retain)
    {
        litryn_result status = LITRYN_ERROR_LIMIT;
        for (size_t ordinal = 1; status != LITRYN_OK; ++ordinal)
        {
            litryn_authored_result *shared = NULL;
            state->fail_on_attempt = retain ? 0 : state->attempts + ordinal;
            CHECK(test_reuse_fail_retain(result, retain ? ordinal : 0) == LITRYN_OK);
            status = litryn_authored_reuse_share(result, &shared);
            state->fail_on_attempt = 0;
            CHECK(test_reuse_fail_retain(result, 0) == LITRYN_OK);
            *failures += status != LITRYN_OK;
            CHECK(ordinal < 256 && (status == LITRYN_OK) == (shared != NULL));
            CHECK(status == LITRYN_OK || state->live_bytes == before);
            if (status == LITRYN_OK && retain)
            {
                CHECK(litryn_authored_result_check(shared) == LITRYN_OK);
                *out = shared;
            }
            else
            {
                litryn_authored_result_destroy(shared);
            }
        }
    }
    return true;
}

/* What changed read after a failure at each of the reader's allocations, which states nothing. */
static bool changes_failing(const litryn_authored_result *was, const litryn_authored_result *now,
                            test_allocator_state *state, size_t *failures)
{
    litryn_authored_changes whole;
    litryn_authored_handle a;
    litryn_authored_handle b;
    CHECK(read_document_changes(was, now, litryn_authored_handle_null(), &whole) && whole.stated);
    CHECK(litryn_authored_result_root_content(was, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_root_content(now, &b) == LITRYN_OK);
    const size_t before = state->live_bytes;
    litryn_result status = LITRYN_ERROR_OUT_OF_MEMORY;
    for (size_t ordinal = 1; status != LITRYN_OK; ++ordinal)
    {
        litryn_authored_changes read;
        state->fail_on_attempt = state->attempts + ordinal;
        status = litryn_authored_changes_init(&read, test_allocator_make(state));
        if (status == LITRYN_OK)
        {
            status =
                litryn_authored_reuse_changes(was, a, now, b, litryn_authored_handle_null(), &read);
        }
        state->fail_on_attempt = 0;
        *failures += status != LITRYN_OK;
        CHECK(ordinal < 256 && read.stated == (status == LITRYN_OK));
        CHECK(read.children.length == (status == LITRYN_OK ? whole.children.length : 0));
        CHECK(read.touched.length == (status == LITRYN_OK ? whole.touched.length : 0));
        litryn_authored_changes_destroy(&read);
        CHECK(state->live_bytes == before && !state->metadata_error);
    }
    litryn_authored_changes_destroy(&whole);
    return true;
}

/* An edit whose update fails at each of its allocations in turn, and then at each reference it
 * takes to what it shares, before it is made: every failure leaves the last result as it was. */
#include "authored_changes_cases.h"

static bool step_failing(fixture *f, test_allocator_state *state, const litryn_source_edit *edit,
                         size_t *allocations, size_t *retains)
{
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    const litryn_text_change change = {edit->start, edit->delete_length, edit->insert_length};
    const litryn_text_transition transition = {
        revision, revision + 1, length, length - edit->delete_length + edit->insert_length, &change,
        1};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *next = f->result;
    litryn_authored_sidecar *next_sidecar = f->sidecar;
    litryn_authored_update_measurement m;
    CHECK(litryn_source_apply(f->source, revision, edit, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    const size_t before = state->live_bytes;
    litryn_result status = LITRYN_ERROR_OUT_OF_MEMORY;
    for (size_t ordinal = 1; status != LITRYN_OK; ++ordinal)
    {
        state->fail_on_attempt = state->attempts + ordinal;
        status = litryn_authored_update(f->result, f->sidecar, f->source, f->syntax,
                                        (litryn_source_id){SOURCE_ID}, &transition, evidence, &next,
                                        &next_sidecar, NULL);
        state->fail_on_attempt = 0;
        *allocations += status != LITRYN_OK;
        CHECK(status == LITRYN_OK ||
              (status == LITRYN_ERROR_OUT_OF_MEMORY && next == f->result &&
               next_sidecar == f->sidecar && state->live_bytes == before && ordinal < 8192));
        CHECK(!state->metadata_error && litryn_authored_result_check(f->result) == LITRYN_OK);
    }
    litryn_authored_sidecar_destroy(next_sidecar);
    litryn_authored_result_destroy(next);
    next = f->result;
    next_sidecar = f->sidecar;
    status = LITRYN_ERROR_LIMIT;
    for (size_t ordinal = 1; status != LITRYN_OK; ++ordinal)
    {
        CHECK(test_reuse_fail_retain(f->result, ordinal) == LITRYN_OK);
        status = litryn_authored_update(f->result, f->sidecar, f->source, f->syntax,
                                        (litryn_source_id){SOURCE_ID}, &transition, evidence, &next,
                                        &next_sidecar, &m);
        CHECK(test_reuse_fail_retain(f->result, 0) == LITRYN_OK);
        *retains += status != LITRYN_OK;
        CHECK(status == LITRYN_OK || (status == LITRYN_ERROR_LIMIT && next == f->result &&
                                      next_sidecar == f->sidecar && ordinal < 8192));
        CHECK(litryn_authored_result_check(f->result) == LITRYN_OK);
    }
    CHECK(m.reason == LITRYN_AUTHORED_UPDATE_LOCAL && m.full_lower_calls == 0);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->result);
    f->result = next;
    f->sidecar = next_sidecar;
    CHECK(oracle_equal(f));
    return true;
}

static bool nested_failures_leave_the_result(void)
{
    /* Bodies left empty and filled again, too. */
    static const nested_edit emptied[] = {
        {"Alxpha words.", 0, 13, ""},       {"\\item{\n\n\\list", 6, 0, "Alpha words."},
        {"\\item{Deep two.}", 6, 9, ""},    {"\\item{}", 6, 0, "Deep two."},
        {"\\item{Deep two.}\n", 0, 17, ""}, {"\\item{Deep one", 0, 0, "}\n\n\\list{\n"},
        {"}\n\n\\list{\n", 0, 10, ""},
    };
    static test_allocator_state state;
    fixture f;
    size_t length = 0;
    size_t allocations = 0;
    size_t retains = 0;
    size_t shared = 0;
    size_t read = 0;
    char *bytes = nested_text(20, &length);
    state = (test_allocator_state){0};
    CHECK(bytes != NULL && build_fixture(&f, bytes, length, test_allocator_make(&state)));
    free(bytes);
    for (size_t i = 0; i < NESTED_EDITS + sizeof(emptied) / sizeof(emptied[0]); ++i)
    {
        const nested_edit *e = i < NESTED_EDITS ? &nested_edits[i] : &emptied[i - NESTED_EDITS];
        const litryn_source_edit edit = {find_bytes(&f, e->at) + e->past, e->removed, e->insert,
                                         strlen(e->insert)};
        litryn_authored_result *before = NULL;
        CHECK(share_failing(f.result, &state, &before, &shared));
        CHECK(step_failing(&f, &state, &edit, &allocations, &retains));
        CHECK(changes_failing(before, f.result, &state, &read));
        CHECK(changes_failing(f.result, before, &state, &read));
        litryn_authored_result_destroy(before);
    }
    CHECK(allocations > 1000 && retains > 200 && shared > 100 && read > 200);
    destroy_fixture(&f);
    CHECK(state.live_count == 0 && state.live_bytes == 0 && !state.metadata_error);
    return true;
}

enum
{
    NESTED_KINDS = 18
};

/* `count` random edits of a document with bodies inside bodies, one or two changes each, half of
 * them undone, with every one that leaves the text malformed: however deep an edit is, it is made
 * where it lies, and what the update makes is the full lowering's. Of the changes one in
 * `at_lines` begins at the start of a line, where there are any such. */
static bool random_edits(const char *text, size_t text_length,
                         const char *const insertions[NESTED_KINDS], size_t at_lines, size_t tries,
                         size_t least_apart)
{
    const size_t kinds = NESTED_KINDS;
    litryn_u32 random = UINT32_C(0x51c42026);
#define DRAW(bound) \
    ((size_t)((random = random * UINT32_C(1664525) + UINT32_C(1013904223)) >> 8) % (bound))
    static kept_result kept[8];
    fixture f;
    litryn_authored_update_measurement m;
    size_t local = 0;
    size_t steps = 0;
    size_t generation = 0;
    size_t apart = 0;
    CHECK(build_fixture(&f, text, text_length, litryn_allocator_system()));
    for (size_t i = 0; i < tries; ++i)
    {
        /* What changed since any of the last results, and back to it. */
        CHECK(changes_since_kept(&f, kept, sizeof(kept) / sizeof(kept[0]), i, generation, &apart));
        const size_t length = litryn_source_length(f.source);
        const size_t count = 1 + (DRAW(3) == 0);
        litryn_source_edit edits[2] = {0};
        litryn_source_edit back[2] = {0};
        char removed[2][8];
        size_t from = 0;
        size_t moved = 0;   /* Modular. */
        bool other = false; /* Whether they leave other bytes: no edit puts back what it takes. */
        for (size_t k = 0; k < count; ++k)
        {
            const size_t end = k + 1 == count ? length : length / 2;
            size_t start = from + DRAW(end - from + 1);
            for (bool line = at_lines != 0 && DRAW(at_lines) == 0; line && start > from;)
            {
                char before;
                CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), start - 1, 1,
                                         &before) == LITRYN_OK);
                line = before != '\n';
                start -= line;
            }
            const size_t taken = DRAW(4) != 0 ? 0 : DRAW((end - start < 6 ? end - start : 6) + 1);
            const char *insert = insertions[DRAW(kinds)];
            CHECK(litryn_source_copy(f.source, litryn_source_revision(f.source), start, taken,
                                     removed[k]) == LITRYN_OK);
            edits[k] = (litryn_source_edit){start, taken, insert, strlen(insert)};
            back[k] = (litryn_source_edit){start + moved, strlen(insert), removed[k], taken};
            moved += strlen(insert) - taken;
            from = start + taken + 1;
            other = other || taken != strlen(insert) || memcmp(removed[k], insert, taken) != 0;
        }
        const litryn_u64 revision = litryn_source_revision(f.source);
        if (!other || edits[0].delete_length + edits[0].insert_length == 0 ||
            (count == 2 && edits[1].delete_length + edits[1].insert_length == 0))
        {
            continue;
        }
        CHECK(step_batch(&f, edits, count, -1, NULL, &m));
        ++steps;
        local += m.reason == LITRYN_AUTHORED_UPDATE_LOCAL;
        generation += m.reason != LITRYN_AUTHORED_UPDATE_LOCAL || m.storage.renumbered;
        if (litryn_source_revision(f.source) != revision &&
            (i % 2 != 0 || m.reason != LITRYN_AUTHORED_UPDATE_LOCAL ||
             litryn_syntax_tree_diagnostic_count(f.syntax) != 0))
        {
            CHECK(step_batch(&f, back, count, -1, NULL, &m));
            ++steps;
            local += m.reason == LITRYN_AUTHORED_UPDATE_LOCAL;
            generation += m.reason != LITRYN_AUTHORED_UPDATE_LOCAL || m.storage.renumbered;
        }
    }
#undef DRAW
    CHECK(local == steps && steps > tries && apart > least_apart);
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); ++i)
    {
        litryn_authored_result_destroy(kept[i].was.result);
        free(kept[i].was.bytes);
        kept[i] = (kept_result){0};
    }
    destroy_fixture(&f);
    return true;
}

/* Among them a \\document put in or taken away, and long lists and paragraphs parted and joined,
 * whose items go on in others. */
static bool nested_random_edits(void)
{
    static const char mixed[] =
        "\\command(k, inputs: (t: {q r}, n: 1)){return "
        "doc.text(n)}\n\\paginate(a){\nOne.\n\n\\block(style: "
        "quote){Two\n\n\\list{\n\\item{three}\n"
        "\\item{four\n\nfive\n\n\\list{\n\\item{six \\strong{seven}}\n\\item{eight}\n}\n}\n"
        "\\item{nine}\n}\n\nten\\footnote{eleven\n\ntwelve}}\n\n\\table{\\row{a | b}\n"
        "\\row{\\cell{c\n\nd} | e}}\n\nThirteen.\n}\n\nAfter.\n";
    static const char *const any[NESTED_KINDS] = {"x",
                                                  "\n\n",
                                                  "\n",
                                                  " ",
                                                  "\\strong{y}",
                                                  "\\item{new}\n",
                                                  "}",
                                                  "{",
                                                  "\\block{",
                                                  "[[",
                                                  "\\list{\\item{z}}",
                                                  "% c\n",
                                                  "\\footnote{n}",
                                                  "\\document\n",
                                                  "|",
                                                  "\\page-number",
                                                  "",
                                                  ""};
    static const char *const parting[NESTED_KINDS] = {"x",
                                                      "\n\n",
                                                      "}\n\nBetween.\n\n\\list{\n",
                                                      "}\n\n\\list{\n",
                                                      "}\n}\n\\item{Words.\n\n\\list{\n",
                                                      "\\item{new}\n",
                                                      "}\n",
                                                      "\\list{\n",
                                                      "\\block{\n",
                                                      "}\n\n\\block(style: quote){\n",
                                                      "\\list{\\item{z}}\n",
                                                      "% c\n",
                                                      "\\item{\n",
                                                      "}\n\n\\quote{Said.}\n\n\\list{\n",
                                                      "[[\n",
                                                      "\\strong{y}",
                                                      "",
                                                      ""};
    static const char *const styling[NESTED_KINDS] = {"x",
                                                      "\n\n",
                                                      "\n",
                                                      " ",
                                                      "\\strong{y}",
                                                      "\\mark(anchor: above){w}",
                                                      "\n\\mark(anchor: top)\n",
                                                      "}",
                                                      "{",
                                                      "\\emph{",
                                                      "^{3}",
                                                      "\\(z\\)",
                                                      "\\heading{H}",
                                                      "% c\n",
                                                      "\\footnote{n}",
                                                      "\\",
                                                      "",
                                                      ""};
    static const char *const coding[NESTED_KINDS] = {"x",
                                                     "\n",
                                                     "\r\n",
                                                     "\r",
                                                     "\n\n",
                                                     "  ",
                                                     "\t",
                                                     "}",
                                                     "{",
                                                     "]]",
                                                     "[[",
                                                     "\\",
                                                     "\\verbatim{\n",
                                                     "\\equation{\n",
                                                     "\\frac{",
                                                     "% c\n",
                                                     "",
                                                     ""};
    static const char formulas[] =
        "\\paginate(a){\nOne.\n\n\\equation{\n  a + b\n  = \\sqrt{c}\n}\n\n"
        "Two \\verb{three\n four} and \\strong[[five\n six]].\n}\n";
    size_t length = 0;
    CHECK(random_edits(mixed, sizeof(mixed) - 1, any, 0, 500, 200));
    CHECK(random_edits(formulas, sizeof(formulas) - 1, coding, 0, 500, 200));
    char *bytes = nested_text(6, &length);
    CHECK(bytes != NULL && random_edits(bytes, length, parting, 1, 500, 200));
    free(bytes);
    bytes = nested_text(40, &length);
    CHECK(bytes != NULL && random_edits(bytes, length, parting, 2, 200, 80));
    free(bytes);
    bytes = coded_text(6, &length);
    CHECK(bytes != NULL && random_edits(bytes, length, coding, 0, 500, 200));
    free(bytes);
    static char *(*const worded[])(size_t, size_t *) = {
        styled_text, quoted_text, formatted_text, headed_text, marked_text, twice_marked_text};
    for (size_t i = 0; i < sizeof(worded) / sizeof(worded[0]); ++i)
    {
        bytes = worded[i](6, &length);
        CHECK(bytes != NULL && random_edits(bytes, length, styling, 0, 500, 200));
        free(bytes);
    }
    return true;
}

/* Children of any body between two edges, lowered alone, are what lowering the whole source gives:
 * where a call stands is read from the calls around the body, not from the body's other children.
 * In a paragraph without a node of its own the edges are commands of the children lowered. */
static bool regions_match_full_lowering(void)
{
    static const char *const sources[] = {
        "\\paginate(a){One\n\n\\block{Two\n\n\\heading{H}\n\nthree\n\\heading{I}\nfour "
        "\\strong{five}\n\nsix\n\\block{in\n\nner}\nseven\n\n}\n\nEight}\n",
        "\\paginate(a){\n\\list{\n\\item{One}\n\\item{Two\n\nthree\n\n\\list{\n\\item{a\n\n"
        "\\heading{H}\n\nb}\n\\item{c}\n}\n}\n\\item{\\block{x\n\ny}}\n}\n\n\\item{wrong}\n}\n",
        "\\paginate(a){One\\footnote{first\n\nsecond \\footnote{nested}\n\n\\heading{H}\n\n"
        "\\list{\n\\item{i}\n}\n} two\\endnote{e\n\nf} three\n\n\\block{in \\footnote{p\n\nq} "
        "r\n\ns \\heading{no}}\n}\n",
        "\\paginate(a){\\table{\n\\caption{C}\n\\row{a | b | \\cell{c\n\n\\block{d\n\ne}\n\nf}}\n"
        "\\row{\\cell{g} | h\n\ni}\n\\cell{astray}\n}\n\n\\figure{\\image(x)\n\n\\caption{D}}\n}\n",
        "\\paginate(a){x\n\n\\quote{one\n\ntwo\n\\quote{three\n\nfour}\nfive}\n\ny \\quote{six} "
        "z\n}\n",
        "\\artwork(w){\\rectangle(width: 1in)\\body}\n\n\\page(p){\\w{text\n\n"
        "\\rectangle(width: 1in, height: 1in, anchor: above)\n\n\\block{\\ellipse(width: "
        "1in)\n\nt}\n}\n\\group{\\frame(f){u\n\n\\line(x: 1in)\n\n}}}\n",
        "\\paginate(a, header: {one\n\n\\heading{H}\n\n\\image(z)}, footer: "
        "{\\page-number\n\n\\group(anchor: above){}}){\\style(x, for: \\heading(level: 1)) "
        "t\n\n\\contents(\\heading(level: 2))\n\n\\ref(\\heading) u\n\nv}\n",
        "\\document(title: \"a\")\n\n\\paginate(a){\\document(title: "
        "\"b\")\n\n\\block{\\document\n\n"
        "}}\n\n\\document\n\nroot text\n",
        "\\paginate(a){\\mark(anchor: above){x\n\ny}\n\n\\block{\\mark(anchor: above)\n\nz "
        "\\mark(anchor: top) w\n\n\\group(anchor: bottom){\\rectangle}\n% a comment\nafter\n}\n}\n",
        "\\paginate(a){\\quote{one \\strong{two}\nthree\\tab \\emph{four} \\footnote{five\n\nsix} "
        "x^{2} "
        "seven\n\\image(p, anchor: above)\n\\ref(a) \\(y\\)\\newline()\n\\mark(anchor: top) "
        "\\strong{z}}\n\n"
        "\\heading{one \\emph{two} three \\ref(b)} \\format(size: 9pt){\\strong{a} b "
        "\\heading{no}\n"
        "\\block{c \\emph{d}} e  \\link(u){f \\foo(g) h}\\{ \\(i\\)} j\n}\n",
    };
    size_t bodies = 0;
    size_t regions = 0;
    for (size_t k = 0; k < sizeof(sources) / sizeof(sources[0]); ++k)
    {
        fixture f;
        CHECK(build_fixture(&f, sources[k], strlen(sources[k]), litryn_allocator_system()));
        const litryn_blocks *records = &f.syntax->records;
        for (size_t owner = 0; owner < records->count; ++owner)
        {
            const litryn_syntax_record *body = litryn_syntax_record_at(f.syntax, owner);
            if (body->type != LITRYN_SYNTAX_RECORD_NODE ||
                (body->as.node.kind != LITRYN_SYNTAX_CONTENT && owner != 0))
            {
                continue;
            }
            size_t start[LITRYN_BLOCK_METRICS];
            litryn_authored_handle content;
            litryn_blocks_prefix(records, owner, start);
            if (owner == 0)
            {
                CHECK(litryn_authored_result_child(f.result, litryn_authored_result_root(f.result),
                                                   0, &content) == LITRYN_OK);
            }
            else
            {
                CHECK(content_over(f.result, start[0], body->as.node.length, &content));
            }
            ++bodies;
            /* The records at which a child starts beside an edge or as one, those at which one that
             * is an edge ends, and the body's end. */
            size_t starts[64];
            size_t ends[64];
            size_t count[2] = {0, 0};
            bool edge = true;
            bool command = false;
            for (size_t child = owner + 1 + body->as.node.metadata;
                 child < owner + body->as.node.entries;)
            {
                const litryn_syntax_record *record = litryn_syntax_record_at(f.syntax, child);
                const bool own = litryn_authored_region_edge(record->as.node.kind);
                const bool begins = litryn_authored_run_edge(f.source, f.syntax, child, true);
                CHECK(count[0] < sizeof(starts) / sizeof(starts[0]) &&
                      count[1] < sizeof(ends) / sizeof(ends[0]) - 1);
                if (edge || own || begins)
                {
                    starts[count[0]++] = child;
                }
                if (edge || own || command)
                {
                    ends[count[1]++] = child;
                }
                edge = own;
                command = begins;
                child += record->as.node.entries;
            }
            ends[count[1]++] = owner + body->as.node.entries;
            for (size_t i = 0; i < count[0]; ++i)
            {
                for (size_t j = 0; j < count[1]; ++j)
                {
                    const litryn_authored_syntax_region region = {
                        .first = starts[i], .end = ends[j], .owner = owner};
                    if (region.first < region.end)
                    {
                        CHECK(region_equal(&f, content, &region));
                        ++regions;
                    }
                }
            }
        }
        destroy_fixture(&f);
    }
    CHECK(bodies > 40 && regions > 400);
    return true;
}

static bool all_tests(void)
{
    CHECK(questions_follow_their_answers());
    CHECK(fewer_children_end_the_reading());
    CHECK(questions_stand_with_their_nodes());
    CHECK(failed_questions_keep_the_reading());
    CHECK(origins_keep_their_owners());
    CHECK(one_change_states_its_bytes());
    CHECK(a_text_begins_at_another_paragraph());
    CHECK(regions_match_full_lowering());
    CHECK(nested_edits_cost_their_own());
    CHECK(bodies_go_on(nested_text, parted_edits, PARTED_EDITS, 0));
    CHECK(bodies_go_on(held_text, held_edits, sizeof(held_edits) / sizeof(held_edits[0]), 0));
    CHECK(bodies_go_on(styled_text, styled_edits, sizeof(styled_edits) / sizeof(styled_edits[0]),
                       PASSED));
    CHECK(bodies_go_on(quoted_text, styled_edits, sizeof(styled_edits) / sizeof(styled_edits[0]),
                       PASSED));
    CHECK(bodies_go_on(formatted_text, styled_edits, ONE_PARAGRAPH, PASSED));
    CHECK(bodies_go_on(headed_text, styled_edits, ONE_PARAGRAPH, PASSED));
    CHECK(bodies_go_on(coded_text, coded_edits, sizeof(coded_edits) / sizeof(coded_edits[0]),
                       PASSED));
    CHECK(bodies_go_on(marked_text, styled_edits, ONE_PARAGRAPH, PASSED));
    CHECK(bodies_go_on(twice_marked_text, styled_edits, ONE_PARAGRAPH, PASSED));
    CHECK(bodies_go_on(formatted_text, format_breaks, 2, WHOLE));
    CHECK(bodies_go_on(marked_text, mark_breaks, 2, WHOLE));
    CHECK(bodies_go_on(twice_marked_text, two_mark_breaks, 2, WHOLE));
    CHECK(placed_calls_read_their_lines());
    CHECK(what_stands_before_new_words_stays());
    CHECK(joined_bodies_read_where_they_stand());
    CHECK(nested_failures_leave_the_result());
    CHECK(nested_random_edits());
    CHECK(story_edits_lower_only_their_declaration());
    CHECK(story_edits_lower_only_their_paragraphs());
    CHECK(story_paragraph_edits_keep_handles());
    CHECK(calls_keep_handles_in_other_paragraphs());
    CHECK(story_edits_in_several_paragraphs_splice_each());
    CHECK(body_endpoint_updates());
    CHECK(declarations_come_and_go());
    CHECK(lua_is_counted());
    CHECK(story_shape_edits_match_full_lowering());
    CHECK(heading_site_updates());
    CHECK(the_call_round_a_body_takes_every_name());
    CHECK(a_literal_body_leaves_out_a_line_end());
    CHECK(a_text_takes_in_its_paragraphs_line_end());
    CHECK(bodies_of_blanks_come_and_go());
    CHECK(literal_group_updates());
    CHECK(command_name_transitions());
    CHECK(horizontal_updates());
    CHECK(explicit_space_updates());
    CHECK(content_argument_updates() && generic_invocation_updates());
    CHECK(detailed_current_origins());
    CHECK(fragmented_and_plan_retry());
    CHECK(batch_failure_and_retry());
    CHECK(local_cases());
    CHECK(presentation_owner_transitions());
    CHECK(fallback_and_recovery());
    CHECK(configuration_updates());
    CHECK(multiple_changes_and_missing_evidence());
    CHECK(invalid_source_batches());
    CHECK(certified_batches());
    CHECK(representation_and_history());
    CHECK(scaling_and_multi_page());
    CHECK(association_lifetime_and_failures());
    CHECK(stale_and_compacted());
    return true;
}

static bool intentional_negative_control(void)
{
    CHECK(false);
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
        return intentional_negative_control() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc != 1)
        return EXIT_FAILURE;
    return all_tests() ? EXIT_SUCCESS : EXIT_FAILURE;
}
