#include "authored_check.h"
/* Hand-authored source patches, not a production command planner.
 * Every range below addresses body bytes; the explicit variant adds a fixed
 * source prefix. Expected semantic trees are specified independently of lowering. */
#include "authored_edit.h"
#include "authored_update.h"
#include "edit_general.h"
#include "source_edits.h"
#include "source_history.h"
#include "source_internal.h"
#include "test.h"
#include "test_plan_source.h"
#include "test_syntax_check.h"
#include "test_text_plan.h"
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define SOURCE_ID UINT64_C(1010)
#define CAPACITY 2048u

typedef struct bytes
{
    const char *data;
    size_t length;
} bytes;

#define B(s) {s, sizeof(s) - 1}

typedef struct fragment_expect
{
    litryn_authored_text_fragment_kind kind;
    size_t start, length;
    litryn_u32 value;
} fragment_expect;

#define L(s, n) {LITRYN_AUTHORED_TEXT_LITERAL_BYTES, s, n, 0}
#define X(s, v) {LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION, s, 2, v}
#define ES(s) {LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE, s, 8, ' '}
#define HW(s, n) {LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE, s, n, ' '}
#define W(s, n) {LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE, s, n, ' '}

typedef struct node_expect
{
    litryn_authored_kind kind;
    size_t children, entries;
    litryn_authored_entry_kind edge;
    size_t start, length;
    fragment_expect fragments[8];
    size_t fragment_count;
    litryn_u32 level;
    litryn_authored_core_form core;
    const char *name;
} node_expect;

#define P(n) {.kind = LITRYN_AUTHORED_PARAGRAPH, .children = n}
#define T(s, n) {.kind = LITRYN_AUTHORED_TEXT, .fragments = {L(s, n)}, .fragment_count = 1}
#define TF(n, ...) {.kind = LITRYN_AUTHORED_TEXT, .fragments = {__VA_ARGS__}, .fragment_count = n}
#define S(s, n, c) {.kind = LITRYN_AUTHORED_STRONG, .children = c, .start = s, .length = n}
#define M(s, n, c) {.kind = LITRYN_AUTHORED_EMPHASIS, .children = c, .start = s, .length = n}
#define K(s, n, c) {.kind = LITRYN_AUTHORED_STRONG, .children = c, .start = s, .length = n}
#define C(s, n, k, name_) \
    {.kind = LITRYN_AUTHORED_CONSTRUCT_INVOCATION, \
     .entries = 1, \
     .edge = LITRYN_AUTHORED_ENTRY_ARGUMENT, \
     .start = s, \
     .length = n, \
     .core = k, \
     .name = name_}
#define A \
    {.kind = LITRYN_AUTHORED_POSITIONAL_ARGUMENT, .entries = 1, .edge = LITRYN_AUTHORED_ENTRY_VALUE}
#define Y(s, n, name_) {.kind = LITRYN_AUTHORED_SYMBOL, .start = s, .length = n, .name = name_}

typedef struct tree_expect
{
    size_t roots, count;
    const node_expect *nodes;
} tree_expect;

#define TREE(r, ...) \
    { \
        r, COUNT(((node_expect[]){__VA_ARGS__})), (node_expect[]) \
        { \
            __VA_ARGS__ \
        } \
    }

typedef struct selection
{
    size_t start;
    bytes spelling;
    const char *meaning;
} selection;

#define SEL(s, b, m) {s, B(b), m}

typedef struct patch
{
    size_t start, removed;
    bytes inserted;
} patch;

#define E(s, n, b) {s, n, B(b)}

typedef struct editing_case
{
    const char *id, *intention;
    bytes before, after;
    selection selected, post;
    size_t footprint_start, footprint_length;
    patch edits[4], inverse[4];
    size_t edit_count, inverse_count;
    tree_expect before_tree, after_tree;
    bool require_local;
} editing_case;

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} fixture;

static void destroy_fixture(fixture *f)
{
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static bool build_fixture_with_allocator(fixture *f, const char *data, size_t length,
                                         litryn_allocator allocator)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(allocator, data, length, &f->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens, 1) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f->source, f->syntax,
                                            (litryn_source_id){SOURCE_ID}, &f->authored,
                                            &f->sidecar, NULL) == LITRYN_OK);
    return true;
}

static bool build_fixture(fixture *f, const char *data, size_t length)
{
    return build_fixture_with_allocator(f, data, length, litryn_allocator_system());
}

static bool oracle_equal(const fixture *f, const char *data, size_t length)
{
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    const litryn_u64 revision = litryn_source_revision(f->source);
    const litryn_allocator allocator = litryn_allocator_system();
    bool equal = false;
    CHECK(litryn_token_stream_create(allocator, &tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(tokens, f->source, revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(syntax, f->source, tokens, revision) == LITRYN_OK);
    CHECK(litryn_token_stream_count(tokens) == litryn_token_stream_count(f->tokens));
    for (size_t i = 0; i < litryn_token_stream_count(tokens); ++i)
    {
        litryn_token a;
        litryn_token b;
        CHECK(litryn_token_stream_get(tokens, i, &a) == LITRYN_OK);
        CHECK(litryn_token_stream_get(f->tokens, i, &b) == LITRYN_OK);
        CHECK(a.kind == b.kind && a.punctuation == b.punctuation && a.start == b.start &&
              a.length == b.length);
    }
    CHECK(test_syntax_equal(syntax, f->syntax));
    CHECK(test_syntax_check(f->syntax, f->source, f->tokens, data, length));
    CHECK(litryn_authored_lower_full(allocator, f->source, syntax, (litryn_source_id){SOURCE_ID},
                                     &authored) == LITRYN_OK);
    CHECK(litryn_authored_result_check(f->authored) == LITRYN_OK);
    CHECK(litryn_authored_result_equal(f->authored, authored, &equal) == LITRYN_OK && equal);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    return true;
}

static bool has_origin(const litryn_authored_result *r, litryn_authored_handle h,
                       litryn_authored_origin_role role, size_t start, size_t length)
{
    litryn_authored_node_info info;
    if (litryn_authored_result_node(r, h, &info) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin o;
        if (litryn_authored_result_origin(r, h, i, &o) != LITRYN_OK)
        {
            return false;
        }
        if (o.role == role && o.start == start && o.length == length && o.source_entry == 0)
        {
            return true;
        }
    }
    return false;
}

/* Only walks the small hand-written fixture tree. No visible-text interpreter. */
static bool expected_node(const fixture *f, litryn_authored_handle h, const tree_expect *tree,
                          size_t *index, size_t base)
{
    CHECK(*index < tree->count);
    const node_expect *e = &tree->nodes[(*index)++];
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f->authored, h, &info) == LITRYN_OK);
    CHECK(info.kind == e->kind && info.child_count == e->children &&
          info.entry_count == e->entries);
    if (e->kind == LITRYN_AUTHORED_TEXT)
    {
        size_t count;
        CHECK(litryn_authored_result_text_fragment_count(f->authored, h, &count) == LITRYN_OK);
        CHECK(count == e->fragment_count);
        for (size_t i = 0; i < count; ++i)
        {
            const fragment_expect *x = &e->fragments[i];
            litryn_authored_text_fragment v;
            CHECK(litryn_authored_result_text_fragment(f->authored, h, i, &v) == LITRYN_OK);
            CHECK(v.kind == x->kind && v.origin.source_entry == 0 &&
                  v.origin.start == base + x->start && v.origin.length == x->length);
            const litryn_authored_origin_role role =
                (x->kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
                 x->kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                 x->kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE)
                    ? LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT
                : x->kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE
                    ? LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE
                    : LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR;
            CHECK(v.origin.role == role);
            if (x->kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                CHECK(v.value == x->value);
            }
            CHECK(v.has_secondary_origin == (x->kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION));
            if (v.has_secondary_origin)
            {
                CHECK(v.secondary_origin.role == LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE &&
                      v.secondary_origin.start == base + x->start + 1 &&
                      v.secondary_origin.length == 1 && v.secondary_origin.source_entry == 0);
            }
        }
    }
    if (e->kind == LITRYN_AUTHORED_STRONG || e->kind == LITRYN_AUTHORED_EMPHASIS ||
        e->kind == LITRYN_AUTHORED_STRONG)
    {
        const size_t delimiter = e->kind == LITRYN_AUTHORED_EMPHASIS ? 6u : 8u;
        CHECK(has_origin(f->authored, h, LITRYN_AUTHORED_ORIGIN_WHOLE, base + e->start, e->length));
        CHECK(has_origin(f->authored, h, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER, base + e->start,
                         delimiter));
        CHECK(has_origin(f->authored, h, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER,
                         base + e->start + e->length - 1, 1));
    }
    if (e->name != NULL)
    {
        litryn_authored_name name;
        size_t count;
        litryn_authored_origin origin;
        char actual[64];
        CHECK(litryn_authored_result_name(f->authored, h, &name) == LITRYN_OK);
        CHECK(litryn_authored_result_name_segment_count(f->authored, name, &count) == LITRYN_OK);
        CHECK(count == 1);
        CHECK(litryn_authored_result_name_segment(f->authored, name, 0, &origin) == LITRYN_OK);
        CHECK(origin.start ==
              base + e->start + (e->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION ? 1u : 0u));
        CHECK(origin.length == strlen(e->name) && origin.length < sizeof(actual));
        CHECK(litryn_source_copy(f->source, litryn_source_revision(f->source), origin.start,
                                 origin.length, actual) == LITRYN_OK);
        CHECK(memcmp(actual, e->name, origin.length) == 0);
        CHECK(has_origin(f->authored, h, LITRYN_AUTHORED_ORIGIN_WHOLE, base + e->start, e->length));
    }
    if (e->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        CHECK(litryn_authored_result_construct(f->authored, h, &construct) == LITRYN_OK);
        CHECK(construct.core_form == e->core && construct.complete);
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        CHECK(litryn_authored_result_child(f->authored, h, i, &child) == LITRYN_OK);
        CHECK(expected_node(f, child, tree, index, base));
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        CHECK(litryn_authored_result_entry(f->authored, h, i, &entry) == LITRYN_OK &&
              entry.kind == e->edge);
        CHECK(expected_node(f, entry.target, tree, index, base));
    }
    return true;
}

static bool expected_tree(const fixture *f, const tree_expect *tree, size_t base)
{
    litryn_authored_reference body;
    litryn_authored_node_info info;
    litryn_authored_source_entry source;
    const litryn_authored_handle root = litryn_authored_result_root(f->authored);
    size_t index = 0;
    CHECK(litryn_authored_result_source(f->authored, 0, &source) == LITRYN_OK);
    CHECK(source.id.value == SOURCE_ID && source.revision == litryn_source_revision(f->source));
    CHECK(litryn_authored_result_reference(f->authored, root, 0, &body) == LITRYN_OK);
    CHECK(body.kind == LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT);
    CHECK(litryn_authored_result_node(f->authored, body.target, &info) == LITRYN_OK);
    litryn_authored_configuration_info config;
    CHECK(litryn_authored_result_configuration(f->authored, root, &config) == LITRYN_OK);
    CHECK(info.child_count == tree->roots + config.declaration_count);
    for (size_t i = config.declaration_count; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        CHECK(litryn_authored_result_child(f->authored, body.target, i, &child) == LITRYN_OK);
        CHECK(expected_node(f, child, tree, &index, base));
    }
    CHECK(index == tree->count);
    return true;
}

/* A fixture's visual mapping cannot bisect an escape pair or physical CRLF.
 * This is a restricted selection precondition, not general caret/grapheme logic. */
static bool atomic_selection(const fixture *f, size_t start, size_t length)
{
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &h);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(f->authored, h, &info) != LITRYN_OK)
        {
            return false;
        }
        if (info.kind != LITRYN_AUTHORED_TEXT)
        {
            continue;
        }
        size_t count;
        if (litryn_authored_result_text_fragment_count(f->authored, h, &count) != LITRYN_OK)
        {
            return false;
        }
        for (size_t j = 0; j < count; ++j)
        {
            litryn_authored_text_fragment v;
            if (litryn_authored_result_text_fragment(f->authored, h, j, &v) != LITRYN_OK)
            {
                return false;
            }
            if (v.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                continue;
            }
            const size_t a = v.origin.start;
            const size_t b = a + v.origin.length;
            if ((start > a && start < b) || (start + length > a && start + length < b))
            {
                return false;
            }
        }
    }
    return true;
}

static bool check_selection(const fixture *f, const selection *s, size_t base)
{
    char actual[CAPACITY];
    CHECK(s->meaning != NULL && s->meaning[0] != '\0' && s->spelling.length < sizeof(actual));
    CHECK(litryn_source_copy(f->source, litryn_source_revision(f->source), base + s->start,
                             s->spelling.length, actual) == LITRYN_OK);
    CHECK(memcmp(actual, s->spelling.data, s->spelling.length) == 0);
    CHECK(atomic_selection(f, base + s->start, s->spelling.length));
    return true;
}

static bool apply_patch(fixture *f, const patch *patches, size_t count, size_t base,
                        const char *expected, size_t expected_length, bool local,
                        litryn_authored_update_reason *reason)
{
    litryn_source_edit edits[4];
    litryn_text_change changes[4];
    const litryn_u64 revision = litryn_source_revision(f->source);
    const size_t old_length = litryn_source_length(f->source);
    char actual[CAPACITY];
    CHECK(count <= COUNT(edits) && expected_length <= sizeof(actual));
    for (size_t i = 0; i < count; ++i)
    {
        edits[i] = (litryn_source_edit){base + patches[i].start, patches[i].removed,
                                        patches[i].inserted.data, patches[i].inserted.length};
        changes[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
    }
    CHECK(litryn_source_apply(f->source, revision, edits, count) == LITRYN_OK);
    CHECK(litryn_source_length(f->source) == expected_length);
    CHECK(litryn_source_copy(f->source, litryn_source_revision(f->source), 0, expected_length,
                             actual) == LITRYN_OK);
    CHECK(memcmp(actual, expected, expected_length) == 0);
    if (count == 0)
    {
        CHECK(litryn_source_revision(f->source) == revision);
        const litryn_source_edit identical = {0, expected_length, expected, expected_length};
        CHECK(litryn_source_apply(f->source, revision, &identical, 1) == LITRYN_OK);
        CHECK(litryn_source_revision(f->source) == revision);
        return oracle_equal(f, expected, expected_length);
    }
    CHECK(litryn_source_revision(f->source) == revision + 1);
    CHECK(litryn_source_apply(f->source, revision, edits, count) == LITRYN_ERROR_REVISION_MISMATCH);
    const litryn_text_transition t = {revision,        revision + 1, old_length,
                                      expected_length, changes,      count};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement m;
    CHECK(litryn_token_stream_update(f->tokens, f->source, &t) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &t, &evidence) ==
          LITRYN_OK);
    CHECK(litryn_authored_update(f->authored, f->sidecar, f->source, f->syntax,
                                 (litryn_source_id){SOURCE_ID}, &t, evidence, &next, &sidecar,
                                 &m) == LITRYN_OK);
    if (local && m.reason != LITRYN_AUTHORED_UPDATE_LOCAL)
    {
        fprintf(stderr, "required local update, reason=%d\n", (int)m.reason);
    }
    CHECK(!local || (m.reason == LITRYN_AUTHORED_UPDATE_LOCAL && m.full_lower_calls == 0));
    if (reason != NULL)
    {
        *reason = m.reason;
    }
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_evidence_destroy(evidence);
    f->sidecar = sidecar;
    f->authored = next;
    CHECK(oracle_equal(f, expected, expected_length));
    return true;
}

static size_t wrap(bytes body, bool configured_root, char *out)
{
    const char prefix[] = "\\document\n\n";
    const char suffix[] = "\n";
    const size_t base = configured_root ? sizeof(prefix) - 1 : 0;
    if (configured_root)
    {
        memcpy(out, prefix, base);
    }
    memcpy(out + base, body.data, body.length);
    if (configured_root)
    {
        memcpy(out + base + body.length, suffix, sizeof(suffix) - 1);
    }
    return base + body.length + (configured_root ? sizeof(suffix) - 1 : 0);
}

static bool run_case(const editing_case *c)
{
    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char before[CAPACITY];
        char after[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        CHECK(c->before.length < CAPACITY - 16 && c->after.length < CAPACITY - 16);
        const size_t before_length = wrap(c->before, variant != 0, before);
        const size_t after_length = wrap(c->after, variant != 0, after);
        litryn_authored_update_reason reason = LITRYN_AUTHORED_UPDATE_INITIAL;
        fprintf(stdout, "%s %s\n", c->id, variant == 0 ? "implicit" : "explicit");
        fflush(stdout);
        CHECK(c->intention != NULL && before_length < CAPACITY && after_length < CAPACITY);
        CHECK(build_fixture(&f, before, before_length));
        CHECK(oracle_equal(&f, before, before_length));
        CHECK(expected_tree(&f, &c->before_tree, base));
        CHECK(check_selection(&f, &c->selected, base));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        const size_t footprint_end = c->footprint_start + c->footprint_length;
        CHECK(footprint_end <= c->before.length);
        size_t old_cursor = 0;
        size_t new_cursor = 0;
        for (size_t i = 0; i < c->edit_count; ++i)
        {
            const patch *p = &c->edits[i];
            CHECK(p->start >= c->footprint_start && p->start + p->removed <= footprint_end);
            CHECK(p->start >= old_cursor && new_cursor + p->start - old_cursor <= c->after.length);
            CHECK(memcmp(c->before.data + old_cursor, c->after.data + new_cursor,
                         p->start - old_cursor) == 0);
            new_cursor += p->start - old_cursor + p->inserted.length;
            CHECK(new_cursor <= c->after.length && p->start + p->removed <= c->before.length);
            old_cursor = p->start + p->removed;
        }
        CHECK(c->before.length - old_cursor == c->after.length - new_cursor);
        CHECK(memcmp(c->before.data + old_cursor, c->after.data + new_cursor,
                     c->before.length - old_cursor) == 0);
        CHECK(apply_patch(&f, c->edits, c->edit_count, base, after, after_length, c->require_local,
                          &reason));
        CHECK(expected_tree(&f, &c->after_tree, base));
        CHECK(check_selection(&f, &c->post, base));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        fprintf(stdout, "  update_reason=%d\n", (int)reason);
        CHECK(apply_patch(&f, c->inverse, c->inverse_count, base, before, before_length, false,
                          NULL));
        CHECK(expected_tree(&f, &c->before_tree, base));
        CHECK(check_selection(&f, &c->selected, base));
        CHECK(litryn_source_revision(f.source) == (c->edit_count == 0 ? 1u : 3u));
        destroy_fixture(&f);
    }
    return true;
}

static bool primary_cases(void)
{
    const editing_case cases[] = {
        {.id = "E01",
         .intention = "Insert literal text",
         .before = B("Hello.\n"),
         .after = B("Hello world.\n"),
         .selected = SEL(5, "", "caret before period"),
         .post = SEL(11, "", "caret after inserted word"),
         .footprint_start = 5,
         .edits = {E(5, 0, " world")},
         .inverse = {E(5, 6, "")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(1), T(0, 6)),
         .after_tree = TREE(1, P(1), T(0, 12)),
         .require_local = true},
        {.id = "E02",
         .intention = "Replace literal word",
         .before = B("Hello world.\n"),
         .after = B("Hello Litryn.\n"),
         .selected = SEL(6, "world", "five literal bytes"),
         .post = SEL(12, "", "caret after replacement"),
         .footprint_start = 6,
         .footprint_length = 5,
         .edits = {E(6, 5, "Litryn")},
         .inverse = {E(6, 6, "world")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(1), T(0, 12)),
         .after_tree = TREE(1, P(1), T(0, 13)),
         .require_local = true},
        {.id = "E03",
         .intention = "Delete literal word and selected separator",
         .before = B("Hello world.\n"),
         .after = B("Hello.\n"),
         .selected = SEL(5, " world", "space plus word"),
         .post = SEL(5, "", "caret at deletion"),
         .footprint_start = 5,
         .footprint_length = 6,
         .edits = {E(5, 6, "")},
         .inverse = {E(5, 0, " world")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(1), T(0, 12)),
         .after_tree = TREE(1, P(1), T(0, 6)),
         .require_local = true},
        {.id = "E06",
         .intention = "Replace one escaped literal",
         .before = B("a \\* b\n"),
         .after = B("a \\! b\n"),
         .selected = SEL(2, "\\*", "one literal star, atomic two-byte spelling"),
         .post = SEL(4, "", "after literal exclamation"),
         .footprint_start = 2,
         .footprint_length = 2,
         .edits = {E(2, 2, "\\!")},
         .inverse = {E(2, 2, "\\*")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(1), TF(3, L(0, 2), X(2, '*'), L(4, 2))),
         .after_tree = TREE(1, P(1), TF(3, L(0, 2), X(2, '!'), L(4, 2))),
         .require_local = true},
        {.id = "E08",
         .intention = "Replace whole UTF-8 scalar; retain arbitrary suffix bytes",
         .before = B("caf\xc3\xa9!\n\nN\0\xff.\n"),
         .after = B("caf\xc3\xb8!\n\nN\0\xff.\n"),
         .selected = SEL(3, "\xc3\xa9", "whole fixture scalar; no grapheme inference"),
         .post = SEL(5, "", "caret after whole replacement scalar"),
         .footprint_start = 3,
         .footprint_length = 2,
         .edits = {E(3, 2, "\xc3\xb8")},
         .inverse = {E(3, 2, "\xc3\xa9")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(2, P(1), T(0, 6), P(1), T(8, 4)),
         .after_tree = TREE(2, P(1), T(0, 6), P(1), T(8, 4)),
         .require_local = true},
        {.id = "E09",
         .intention = "Replace text at formatting boundary",
         .before = B("a \\emph{b} c\n"),
         .after = B("A \\emph{b} c\n"),
         .selected = SEL(0, "a", "literal before preserved Emphasis"),
         .post = SEL(1, "", "caret before separating space"),
         .footprint_length = 1,
         .edits = {E(0, 1, "A")},
         .inverse = {E(0, 1, "a")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(3), T(0, 2), M(2, 8, 1), T(8, 1), T(10, 2)),
         .after_tree = TREE(1, P(3), T(0, 2), M(2, 8, 1), T(8, 1), T(10, 2)),
         .require_local = true},
        {.id = "E10",
         .intention = "Split replacing selected space",
         .before = B("One two\n"),
         .after = B("One\n\ntwo\n"),
         .selected = SEL(3, " ", "selected separator consumed by split"),
         .post = SEL(5, "", "start of second Paragraph"),
         .footprint_start = 3,
         .footprint_length = 1,
         .edits = {E(3, 1, "\n\n")},
         .inverse = {E(3, 2, " ")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(1), T(0, 7)),
         .after_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 3)),
         .require_local = true},
        {.id = "E11",
         .intention = "Join with explicitly chosen one-space separator",
         .before = B("One\n\ntwo\n"),
         .after = B("One two\n"),
         .selected = SEL(3, "\n\n", "structural Paragraph boundary"),
         .post = SEL(4, "", "after inserted join space"),
         .footprint_start = 3,
         .footprint_length = 2,
         .edits = {E(3, 2, " ")},
         .inverse = {E(3, 1, "\n\n")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 3)),
         .after_tree = TREE(1, P(1), T(0, 7)),
         .require_local = true},
        {.id = "E12",
         .intention = "Split Strong, retain Strong on both text segments",
         .before = B("\\strong{One two}\n"),
         .after = B("\\strong{One}\n\n\\strong{two}\n"),
         .selected = SEL(11, " ", "selected interior space"),
         .post = SEL(22, "", "start of second Strong text"),
         .footprint_start = 11,
         .footprint_length = 1,
         .edits = {E(11, 1, "}\n\n\\strong{")},
         .inverse = {E(11, 11, " ")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = TREE(1, P(1), S(0, 16, 1), T(8, 7)),
         .after_tree = TREE(2, P(1), S(0, 12, 1), T(8, 3), P(1), S(14, 12, 1), T(22, 3)),
         .require_local = true},
        {.id = "E14",
         .intention = "SetStrong(on) whole word",
         .before = B("a word b\n"),
         .after = B("a \\strong{word} b\n"),
         .selected = SEL(2, "word", "whole unformatted word"),
         .post = SEL(10, "word", "same selected authored text"),
         .footprint_start = 2,
         .footprint_length = 4,
         .edits = {E(2, 0, "\\strong{"), E(6, 0, "}")},
         .inverse = {E(2, 8, ""), E(14, 1, "")},
         .edit_count = 2,
         .inverse_count = 2,
         .before_tree = TREE(1, P(1), T(0, 8)),
         .after_tree = TREE(1, P(3), T(0, 2), S(2, 13, 1), T(10, 4), T(15, 2)),
         .require_local = true},
        {.id = "E15",
         .intention = "SetStrong(off) entire explicit span",
         .before = B("a \\strong{word} b\n"),
         .after = B("a word b\n"),
         .selected = SEL(10, "word", "complete Strong payload"),
         .post = SEL(2, "word", "same text with Strong removed"),
         .footprint_start = 2,
         .footprint_length = 13,
         .edits = {E(2, 8, ""), E(14, 1, "")},
         .inverse = {E(2, 0, "\\strong{"), E(6, 0, "}")},
         .edit_count = 2,
         .inverse_count = 2,
         .before_tree = TREE(1, P(3), T(0, 2), S(2, 13, 1), T(10, 4), T(15, 2)),
         .after_tree = TREE(1, P(1), T(0, 8)),
         .require_local = true},
        {.id = "E16",
         .intention = "SetEmphasis(on) whole word; inverse removes it",
         .before = B("a word b\n"),
         .after = B("a \\emph{word} b\n"),
         .selected = SEL(2, "word", "whole unformatted word"),
         .post = SEL(8, "word", "same selected text"),
         .footprint_start = 2,
         .footprint_length = 4,
         .edits = {E(2, 0, "\\emph{"), E(6, 0, "}")},
         .inverse = {E(2, 6, ""), E(12, 1, "")},
         .edit_count = 2,
         .inverse_count = 2,
         .before_tree = TREE(1, P(1), T(0, 8)),
         .after_tree = TREE(1, P(3), T(0, 2), M(2, 11, 1), T(8, 4), T(13, 2)),
         .require_local = true},
        {.id = "E17",
         .intention = "SetStrong(on) partly Strong selection, one deliberate merged span",
         .before = B("\\strong{One} two\n"),
         .after = B("\\strong{One two}\n"),
         .selected = SEL(8, "One} two", "two words crossing existing Strong boundary"),
         .post = SEL(8, "One two", "same words in merged Strong"),
         .footprint_start = 11,
         .footprint_length = 5,
         .edits = {E(11, 1, ""), E(16, 0, "}")},
         .inverse = {E(11, 0, "}"), E(15, 1, "")},
         .edit_count = 2,
         .inverse_count = 2,
         .before_tree = TREE(1, P(2), S(0, 12, 1), T(8, 3), T(12, 4)),
         .after_tree = TREE(1, P(1), S(0, 16, 1), T(8, 7)),
         .require_local = true},
        {.id = "E18",
         .intention = "SetStrong(on) across retained Emphasis with legal outer boundaries",
         .before = B("one \\emph{two} three\n"),
         .after = B("\\strong{one \\emph{two} three}\n"),
         .selected = SEL(0, "one \\emph{two} three", "three words, middle stays Emphasis"),
         .post = SEL(8, "one \\emph{two} three", "same selection under Strong"),
         .footprint_length = 20,
         .edits = {E(0, 0, "\\strong{"), E(20, 0, "}")},
         .inverse = {E(0, 8, ""), E(28, 1, "")},
         .edit_count = 2,
         .inverse_count = 2,
         .before_tree = TREE(1, P(3), T(0, 4), M(4, 10, 1), T(10, 3), T(14, 6)),
         .after_tree = TREE(1, P(1), S(0, 29, 3), T(8, 4), M(12, 10, 1), T(18, 3), T(22, 6)),
         .require_local = true},
        {.id = "E21",
         .intention = "SetStrong(on) per Paragraph, no cross-block span",
         .before = B("One\n\nTwo\n"),
         .after = B("\\strong{One}\n\n\\strong{Two}\n"),
         .selected =
             SEL(0, "One\n\nTwo", "two Paragraph payloads, separator excluded from formatting"),
         .post = SEL(8, "One}\n\n\\strong{Two",
                     "same two payloads; source envelope includes delimiters"),
         .footprint_length = 8,
         .edits = {E(0, 0, "\\strong{"), E(3, 0, "}"), E(5, 0, "\\strong{"), E(8, 0, "}")},
         .inverse = {E(0, 8, ""), E(11, 1, ""), E(14, 8, ""), E(25, 1, "")},
         .edit_count = 4,
         .inverse_count = 4,
         .before_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 3)),
         .after_tree = TREE(2, P(1), S(0, 12, 1), T(8, 3), P(1), S(14, 12, 1), T(22, 3)),
         .require_local = true},
        {.id = "E28",
         .intention = "SetStrong(on) already satisfied; no source edit",
         .before = B("\\strong{text}\n"),
         .after = B("\\strong{text}\n"),
         .selected = SEL(8, "text", "whole already Strong text"),
         .post = SEL(8, "text", "unchanged selection"),
         .before_tree = TREE(1, P(1), S(0, 13, 1), T(8, 4)),
         .after_tree = TREE(1, P(1), S(0, 13, 1), T(8, 4))}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        CHECK(run_case(&cases[i]));
    }
    return true;
}

static bool shared_variants(void)
{
    /* E04 types literal bytes, never inferred markup. Same explicit patch shape
     * is instantiated for the punctuation byte listed, independent of a lowerer. */
    const char punctuation[] = "*{}\\`$\\/=->#";
    for (size_t i = 0; i < sizeof(punctuation) - 1; ++i)
    {
        const char after[] = {'a', ' ', '\\', punctuation[i], 'b', '\n'};
        const char inserted[] = {'\\', punctuation[i]};
        const node_expect before_nodes[] = {P(1), T(0, 3)};
        const node_expect after_nodes[] = {
            P(1),
            TF(3, L(0, 2),
               /* `\\-` before a letter is a discretionary hyphen. */
               X(2, punctuation[i] == '-' ? 0x00adu : (litryn_u32)(unsigned char)punctuation[i]),
               L(4, 1))};
        const editing_case c = {.id = "E04",
                                .intention = "Type one literal punctuation byte",
                                .before = B("a b\n"),
                                .after = {after, sizeof(after)},
                                .selected = SEL(2, "", "literal insertion caret"),
                                .post = SEL(4, "", "after whole escape"),
                                .footprint_start = 2,
                                .edits = {{2, 0, {inserted, sizeof(inserted)}}},
                                .inverse = {E(2, 2, "")},
                                .edit_count = 1,
                                .inverse_count = 1,
                                .before_tree = {1, COUNT(before_nodes), before_nodes},
                                .after_tree = {1, COUNT(after_nodes), after_nodes},
                                .require_local = true};
        CHECK(run_case(&c));
    }
    const editing_case line_literals[] = {
        {.id = "E04",
         .intention = "Type literal line-comment-looking text at line start",
         .before = B("\n"),
         .after = B("\\/\\/ note\n"),
         .selected = SEL(0, "", "empty source-line caret"),
         .post = SEL(9, "", "after literal comment-looking text"),
         .edits = {E(0, 0, "\\/\\/ note")},
         .inverse = {E(0, 9, "")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = {0, 0, NULL},
         .after_tree = TREE(1, P(1), TF(3, X(0, '/'), X(2, '/'), L(4, 5))),
         .require_local = true},
        {.id = "E04",
         .intention = "Type literal block-comment-looking text at line start",
         .before = B("\n"),
         .after = B("\\/\\* note \\*\\/\n"),
         .selected = SEL(0, "", "empty source-line caret"),
         .post = SEL(14, "", "after literal comment-looking text"),
         .edits = {E(0, 0, "\\/\\* note \\*\\/")},
         .inverse = {E(0, 14, "")},
         .edit_count = 1,
         .inverse_count = 1,
         .before_tree = {0, 0, NULL},
         .after_tree = TREE(1, P(1), TF(5, X(0, '/'), X(2, '*'), L(4, 6), X(10, '*'), X(12, '/'))),
         .require_local = true}};
    for (size_t i = 0; i < COUNT(line_literals); ++i)
    {
        CHECK(run_case(&line_literals[i]));
    }

    const editing_case fence = {
        .id = "E05",
        .intention = "Delete prefix without exposing raw fence or shorter raw runs",
        .before = B("x```\n"),
        .after = B("\\`\\`\\`\n"),
        .selected = SEL(0, "x", "delete prefix; keep all three ticks literal"),
        .post = SEL(0, "", "caret at start"),
        .footprint_length = 4,
        .edits = {E(0, 4, "\\`\\`\\`")},
        .inverse = {E(0, 6, "x```")},
        .edit_count = 1,
        .inverse_count = 1,
        .before_tree = TREE(1, P(1), T(0, 4)),
        .after_tree = TREE(1, P(1), TF(3, X(0, '`'), X(2, '`'), X(4, '`'))),
        .require_local = true};
    CHECK(run_case(&fence));
    const char *newlines[] = {"\n", "\r\n", "\r"};
    for (size_t i = 0; i < COUNT(newlines); ++i)
    {
        const size_t n = strlen(newlines[i]);
        char before[16];
        memcpy(before, "one", 3);
        memcpy(before + 3, newlines[i], n);
        memcpy(before + 3 + n, "two\n", 4);
        const node_expect bn[] = {P(1), TF(3, L(0, 3), W(3, n), L(3 + n, 3))};
        const node_expect an[] = {P(1), T(0, 7)};
        const editing_case c = {
            .id = "E07",
            .intention = "Replace one SoftWhitespace with literal space",
            .before = {before, 7 + n},
            .after = B("one two\n"),
            .selected = {3, {newlines[i], n}, "one logical space, whole physical newline"},
            .post = SEL(4, "", "after space"),
            .footprint_start = 3,
            .footprint_length = n,
            .edits = {{3, n, B(" ")}},
            .inverse = {{3, 1, {newlines[i], n}}},
            .edit_count = 1,
            .inverse_count = 1,
            .before_tree = {1, COUNT(bn), bn},
            .after_tree = {1, COUNT(an), an},
            .require_local = true};
        CHECK(run_case(&c));
    }
    const char *names[] = {"cit", "field", "unknown"};
    const char *keys[] = {"x", "page-count", "key"};
    const litryn_authored_core_form cores[] = {LITRYN_AUTHORED_CORE_NONE, LITRYN_AUTHORED_CORE_NONE,
                                               LITRYN_AUTHORED_CORE_NONE};
    for (size_t i = 0; i < COUNT(names); ++i)
    {
        char before[96];
        char after[96];
        const int printed = snprintf(before, sizeof(before), "a \\%s(%s) b\n", names[i], keys[i]);
        CHECK(printed > 0 && (size_t)printed < sizeof(before));
        const size_t n = (size_t)printed;
        const size_t construct_length = strlen(names[i]) + strlen(keys[i]) + 3;
        memcpy(after, before, n);
        after[0] = 'A';
        const node_expect nodes[] = {P(3),
                                     T(0, 2),
                                     C(2, construct_length, cores[i], names[i]),
                                     A,
                                     Y(4 + strlen(names[i]), strlen(keys[i]), keys[i]),
                                     T(2 + construct_length, 2)};
        const editing_case c = {.id = "E22",
                                .intention = "Edit text adjacent to preserved invocation",
                                .before = {before, n},
                                .after = {after, n},
                                .selected = SEL(0, "a", "text only; invocation excluded"),
                                .post = SEL(1, "", "before preserved construct"),
                                .footprint_length = 1,
                                .edits = {E(0, 1, "A")},
                                .inverse = {E(0, 1, "a")},
                                .edit_count = 1,
                                .inverse_count = 1,
                                .before_tree = {1, COUNT(nodes), nodes},
                                .after_tree = {1, COUNT(nodes), nodes},
                                .require_local = true};
        CHECK(run_case(&c));
    }
    return true;
}

/* Unresolved intentions: assert what candidate source ACTUALLY means. None of
 * these probes claims that parsing establishes the requested visual property. */
static bool probe_tree(const char *id, bytes source, tree_expect tree)
{
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        fixture f;
        char data[CAPACITY];
        const size_t length = wrap(source, configured_root != 0, data);
        const size_t base = configured_root == 0 ? 0 : sizeof("\\document\n\n") - 1;
        printf("%s interpretation %s\n", id, configured_root == 0 ? "implicit" : "explicit");
        CHECK(build_fixture(&f, data, length));
        CHECK(oracle_equal(&f, data, length));
        CHECK(expected_tree(&f, &tree, base));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        destroy_fixture(&f);
    }
    return true;
}

static bool sole_child(const litryn_authored_result *r, litryn_authored_handle owner,
                       litryn_authored_kind kind, litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(r, owner, &info) == LITRYN_OK && info.child_count == 1);
    CHECK(litryn_authored_result_child(r, owner, 0, out) == LITRYN_OK);
    CHECK(litryn_authored_result_node(r, *out, &info) == LITRYN_OK && info.kind == kind);
    return true;
}

static size_t authored_kind_count(const litryn_authored_result *result, litryn_authored_kind kind)
{
    size_t count = 0;
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &node);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, node, &info) != LITRYN_OK)
        {
            return SIZE_MAX;
        }
        if (info.kind == kind)
        {
            ++count;
        }
    }
    return count;
}

static size_t authored_core_count(const litryn_authored_result *result,
                                  litryn_authored_core_form core)
{
    size_t count = 0;
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(result, &node);)
    {
        litryn_authored_node_info info;
        litryn_authored_construct_info construct;
        if (litryn_authored_result_node(result, node, &info) != LITRYN_OK)
        {
            return SIZE_MAX;
        }
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            litryn_authored_result_construct(result, node, &construct) == LITRYN_OK &&
            construct.core_form == core)
        {
            ++count;
        }
    }
    return count;
}

static bool find_core_at(const fixture *f, litryn_authored_core_form core, size_t start,
                         size_t length, litryn_authored_handle *out)
{
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &node);)
    {
        litryn_authored_node_info info;
        litryn_authored_construct_info construct;
        CHECK(litryn_authored_result_node(f->authored, node, &info) == LITRYN_OK);
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            litryn_authored_result_construct(f->authored, node, &construct) == LITRYN_OK &&
            construct.core_form == core &&
            has_origin(f->authored, node, LITRYN_AUTHORED_ORIGIN_WHOLE, start, length))
        {
            *out = node;
            return true;
        }
    }
    return false;
}

static bool expect_boolean_argument(const fixture *f, litryn_authored_handle invocation,
                                    size_t index, size_t name_start, size_t name_length,
                                    size_t operator_start, size_t value_start, bool expected)
{
    litryn_authored_entry argument;
    litryn_authored_entry value;
    litryn_authored_node_info info;
    litryn_u32 scalar;
    CHECK(litryn_authored_result_entry(f->authored, invocation, index, &argument) == LITRYN_OK &&
          argument.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT);
    CHECK(litryn_authored_result_node(f->authored, argument.target, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_BINDING && info.entry_count == 1);
    CHECK(has_origin(f->authored, argument.target, LITRYN_AUTHORED_ORIGIN_NAME, name_start,
                     name_length));
    CHECK(has_origin(f->authored, argument.target, LITRYN_AUTHORED_ORIGIN_OPERATOR, operator_start,
                     1));
    CHECK(litryn_authored_result_entry(f->authored, argument.target, 0, &value) == LITRYN_OK &&
          value.kind == LITRYN_AUTHORED_ENTRY_VALUE);
    CHECK(litryn_authored_result_node(f->authored, value.target, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL);
    CHECK(litryn_authored_result_scalar(f->authored, value.target, &scalar) == LITRYN_OK &&
          scalar == (expected ? 1u : 0u));
    CHECK(has_origin(f->authored, value.target, LITRYN_AUTHORED_ORIGIN_WHOLE, value_start,
                     expected ? 4 : 5));
    return true;
}

static bool expect_body_content(const fixture *f, litryn_authored_handle invocation,
                                size_t argument_count, size_t open, size_t close,
                                size_t child_count, litryn_authored_handle *out)
{
    litryn_authored_entry body;
    litryn_authored_node_info invocation_info;
    litryn_authored_node_info content_info;
    CHECK(litryn_authored_result_node(f->authored, invocation, &invocation_info) == LITRYN_OK &&
          invocation_info.entry_count == argument_count + 1);
    CHECK(litryn_authored_result_entry(f->authored, invocation, argument_count, &body) ==
              LITRYN_OK &&
          body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
    CHECK(litryn_authored_result_node(f->authored, body.target, &content_info) == LITRYN_OK &&
          content_info.kind == LITRYN_AUTHORED_CONTENT && content_info.child_count == child_count);
    CHECK(has_origin(f->authored, body.target, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER, open, 1));
    CHECK(has_origin(f->authored, body.target, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER, close, 1));
    *out = body.target;
    return true;
}

static bool expect_content_text(const fixture *f, litryn_authored_handle content, size_t index,
                                const fragment_expect *fragments, size_t fragment_count)
{
    litryn_authored_handle text;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_child(f->authored, content, index, &text) == LITRYN_OK);
    CHECK(litryn_authored_result_node(f->authored, text, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_TEXT);
    size_t actual;
    CHECK(litryn_authored_result_text_fragment_count(f->authored, text, &actual) == LITRYN_OK &&
          actual == fragment_count);
    for (size_t i = 0; i < actual; ++i)
    {
        litryn_authored_text_fragment fragment;
        CHECK(litryn_authored_result_text_fragment(f->authored, text, i, &fragment) == LITRYN_OK);
        CHECK(fragment.kind == fragments[i].kind && fragment.origin.start == fragments[i].start &&
              fragment.origin.length == fragments[i].length && fragment.origin.source_entry == 0 &&
              fragment.value == fragments[i].value);
        const litryn_authored_origin_role expected_role =
            fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE
                ? LITRYN_AUTHORED_ORIGIN_PHYSICAL_NEWLINE
            : fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION
                ? LITRYN_AUTHORED_ORIGIN_ESCAPE_PAIR
                : LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT;
        CHECK(fragment.origin.role == expected_role);
        if (fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
        {
            CHECK(fragment.has_secondary_origin &&
                  fragment.secondary_origin.role == LITRYN_AUTHORED_ORIGIN_ESCAPED_BYTE &&
                  fragment.secondary_origin.start == fragment.origin.start + 1 &&
                  fragment.secondary_origin.length == 1);
        }
    }
    return true;
}

static bool syntax_node_at(const fixture *f, litryn_syntax_kind kind, size_t start, size_t length,
                           litryn_u32 required_flags)
{
    for (size_t i = 0; i < litryn_syntax_tree_node_count(f->syntax); ++i)
    {
        litryn_syntax_node_info info;
        CHECK(litryn_syntax_tree_node(f->syntax, i, &info) == LITRYN_OK);
        if (info.kind == kind && info.start == start && info.length == length &&
            (info.flags & required_flags) == required_flags)
        {
            return true;
        }
    }
    return false;
}

static bool explicit_style_owners(void)
{
    /* Local properties retain bindings and source identities; they are not
     * synthetic Strong nodes or editable fixed-format delimiters. */
    const char data[] = "\\format(italic: true){bar}\n";
    fixture f;
    CHECK(build_fixture(&f, data, sizeof(data) - 1));
    CHECK(oracle_equal(&f, data, sizeof(data) - 1));
    litryn_authored_handle content;
    litryn_authored_handle invocation;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    CHECK(sole_child(f.authored, litryn_authored_result_root(f.authored), LITRYN_AUTHORED_CONTENT,
                     &content));
    CHECK(sole_child(f.authored, content, LITRYN_AUTHORED_PARAGRAPH, &paragraph));
    CHECK(sole_child(f.authored, paragraph, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &invocation));
    litryn_authored_construct_info construct;
    CHECK(litryn_authored_result_construct(f.authored, invocation, &construct) == LITRYN_OK);
    CHECK(construct.core_form == LITRYN_AUTHORED_CORE_STYLE && construct.complete);
    litryn_authored_entry argument;
    litryn_authored_entry value;
    litryn_authored_entry body;
    CHECK(litryn_authored_result_entry(f.authored, invocation, 0, &argument) == LITRYN_OK &&
          argument.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT);
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f.authored, argument.target, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_BINDING);
    CHECK(has_origin(f.authored, argument.target, LITRYN_AUTHORED_ORIGIN_NAME, 8, 6));
    CHECK(has_origin(f.authored, argument.target, LITRYN_AUTHORED_ORIGIN_OPERATOR, 14, 1));
    CHECK(litryn_authored_result_entry(f.authored, argument.target, 0, &value) == LITRYN_OK &&
          value.kind == LITRYN_AUTHORED_ENTRY_VALUE);
    CHECK(litryn_authored_result_node(f.authored, value.target, &info) == LITRYN_OK &&
          info.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL);
    litryn_u32 boolean;
    CHECK(litryn_authored_result_scalar(f.authored, value.target, &boolean) == LITRYN_OK &&
          boolean == 1);
    CHECK(litryn_authored_result_entry(f.authored, invocation, 1, &body) == LITRYN_OK &&
          body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
    CHECK(sole_child(f.authored, body.target, LITRYN_AUTHORED_TEXT, &text));
    const tree_expect expected = TREE(1, T(22, 3));
    size_t index = 0;
    CHECK(expected_node(&f, text, &expected, &index, 0));
    CHECK(litryn_authored_result_node_count(f.authored) == 8);
    destroy_fixture(&f);

    return true;
}

typedef struct inline_count_probe
{
    const char *id;
    bytes source;
    size_t styles;
    size_t authored_paragraphs;
    size_t strong;
    size_t emphasis;
    size_t diagnostics;
} inline_count_probe;

static bool inline_counts(void)
{
    const inline_count_probe cases[] = {
        {"inline-01", B("***text***\n"), 0, 1, 0, 0, 0},
        {"inline-02", B("foo\\format(italic: true){bar}baz\n"), 1, 1, 0, 0, 0},
        {"inline-03", B("\\format{foo}\\format(italic: true){bar}baz\n"), 2, 1, 0, 0, 0},
        {"inline-04", B("\\format(italic: true, overline: true){text}\n"), 1, 1, 0, 0, 0},
        {"inline-05", B("\\format(italic: true){outer \\format(italic: false){inner} tail}\n"), 2,
         1, 0, 0, 0},
        {"inline-06", B("x \\format(italic: true){a}\\format(italic: true){b} y\n"), 2, 1, 0, 0, 0},
        {"inline-07", B("x \\format(italic: true){a}\\format(overline: true){b} y\n"), 2, 1, 0, 0,
         0},
        {"inline-08",
         B("\\format(italic: true){one }\\format{two}\\format(italic: true){ three}\n"), 3, 1, 0, 0,
         0},
        {"inline-09", B("x \\format(italic: true){   } y\n"), 1, 1, 0, 0, 0},
        {"inline-09b", B("x \\format(italic: true){ text } y\n"), 1, 1, 0, 0, 0},
        {"inline-10", B("x \\format(italic: true){a\nb} y\n"), 1, 1, 0, 0, 0},
        {"inline-11", B("x \\format(italic: true){a\r\nb} y\n"), 1, 1, 0, 0, 0},
        /* Unclosed before the blank line: two paragraphs, the closer missing, the `}` stray. */
        {"inline-12", B("x \\format(italic: true){a\n\nb} y\n"), 1, 2, 0, 0, 2},
        {"inline-13", B("x \\format{} y\n"), 1, 1, 0, 0, 0},
        {"inline-14", B("x \\format y\n"), 1, 1, 0, 0, 1},
        {"inline-15", B("\\format{}\n"), 1, 1, 0, 0, 0},
        {"unsupported-01", B("\\format{\\unknown{}}\n"), 1, 1, 0, 0, 0},
        {"unsupported-02", B("\\format{\n\\tokens(x: 1)\n}\n"), 1, 1, 0, 0, 0}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t configured_root = 0; configured_root < 2; ++configured_root)
        {
            fixture f;
            char data[CAPACITY];
            const size_t length = wrap(cases[i].source, configured_root != 0, data);
            printf("%s current %s\n", cases[i].id, configured_root == 0 ? "implicit" : "explicit");
            CHECK(build_fixture(&f, data, length));
            CHECK(oracle_equal(&f, data, length));
            CHECK(authored_core_count(f.authored, LITRYN_AUTHORED_CORE_STYLE) == cases[i].styles);
            CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_PARAGRAPH) ==
                  cases[i].authored_paragraphs);
            CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_STRONG) == cases[i].strong);
            CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_EMPHASIS) == cases[i].emphasis);
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == cases[i].diagnostics);
            litryn_authored_source_entry source;
            CHECK(litryn_authored_result_source(f.authored, 0, &source) == LITRYN_OK &&
                  source.id.value == SOURCE_ID && source.revision == 1 && source.length == length);
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool current_style_topology(void)
{
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        fixture f;
        char data[CAPACITY];
        const bytes candidate = B("\\format(italic: true, overline: true){text}\n");
        const size_t base = configured_root == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t length = wrap(candidate, configured_root != 0, data);
        CHECK(build_fixture(&f, data, length));
        litryn_authored_handle style;
        litryn_authored_handle body;
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base, 43, &style));
        CHECK(expect_boolean_argument(&f, style, 0, base + 8, 6, base + 14, base + 16, true));
        CHECK(expect_boolean_argument(&f, style, 1, base + 22, 8, base + 30, base + 32, true));
        CHECK(expect_body_content(&f, style, 2, base + 37, base + 42, 1, &body));
        const fragment_expect text[] = {L(base + 38, 4)};
        CHECK(expect_content_text(&f, body, 0, text, COUNT(text)));
        destroy_fixture(&f);

        const bytes nested =
            B("\\format(italic: true){outer \\format(italic: false){inner} tail}\n");
        const size_t nested_length = wrap(nested, configured_root != 0, data);
        CHECK(build_fixture(&f, data, nested_length));
        litryn_authored_handle outer;
        litryn_authored_handle inner;
        litryn_authored_handle outer_body;
        litryn_authored_handle inner_body;
        litryn_authored_handle actual;
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base, 63, &outer));
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base + 28, 29, &inner));
        CHECK(expect_boolean_argument(&f, outer, 0, base + 8, 6, base + 14, base + 16, true));
        CHECK(expect_boolean_argument(&f, inner, 0, base + 36, 6, base + 42, base + 44, false));
        CHECK(expect_body_content(&f, outer, 1, base + 21, base + 62, 3, &outer_body));
        CHECK(expect_body_content(&f, inner, 1, base + 50, base + 56, 1, &inner_body));
        CHECK(litryn_authored_result_child(f.authored, outer_body, 1, &actual) == LITRYN_OK &&
              actual.index == inner.index);
        const fragment_expect inner_text[] = {L(base + 51, 5)};
        CHECK(expect_content_text(&f, inner_body, 0, inner_text, COUNT(inner_text)));
        destroy_fixture(&f);
    }
    {
        fixture f;
        litryn_authored_handle style;
        litryn_authored_handle body;
        CHECK(build_fixture(&f, "pre\\format(italic: true){fix}es", 31));
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, 3, 26, &style));
        CHECK(expect_body_content(&f, style, 1, 24, 28, 1, &body));
        const fragment_expect text[] = {L(25, 3)};
        CHECK(expect_content_text(&f, body, 0, text, 1));
        destroy_fixture(&f);
    }
    return true;
}

static bool current_style_body_shapes(void)
{
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        fixture f;
        char data[CAPACITY];
        const size_t base = configured_root == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const bytes soft = B("x \\format(italic: true){a\r\nb} y\n");
        const size_t length = wrap(soft, configured_root != 0, data);
        CHECK(build_fixture(&f, data, length));
        litryn_authored_handle style;
        litryn_authored_handle body;
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base + 2, 27, &style));
        CHECK(expect_body_content(&f, style, 1, base + 23, base + 28, 1, &body));
        const fragment_expect fragments[] = {L(base + 24, 1), W(base + 25, 2), L(base + 27, 1)};
        CHECK(expect_content_text(&f, body, 0, fragments, COUNT(fragments)));
        destroy_fixture(&f);

        const bytes multi = B("x \\format(italic: true){a\n\nb} y\n");
        const size_t multi_length = wrap(multi, configured_root != 0, data);
        CHECK(build_fixture(&f, data, multi_length));
        /* Unclosed before its paragraph's blank line, the body holds `a` alone (FRONTEND
         * "Unclosed inline bodies"). */
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base + 2, 23, &style));
        litryn_authored_entry entry;
        litryn_authored_node_info content;
        CHECK(litryn_authored_result_entry(f.authored, style, 1, &entry) == LITRYN_OK &&
              entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT &&
              litryn_authored_result_node(f.authored, entry.target, &content) == LITRYN_OK &&
              content.kind == LITRYN_AUTHORED_CONTENT && content.child_count == 1 &&
              has_origin(f.authored, entry.target, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER, base + 23,
                         1));
        body = entry.target;
        const fragment_expect first[] = {L(base + 24, 1)};
        CHECK(expect_content_text(&f, body, 0, first, COUNT(first)));
        destroy_fixture(&f);
    }
    return true;
}

static bool inline_boundaries(void)
{
    for (size_t configured_root = 0; configured_root < 2; ++configured_root)
    {
        fixture f;
        char data[CAPACITY];
        const size_t base = configured_root == 0 ? 0 : sizeof("\\document\n\n") - 1;

        const bytes missing_style = B("\\format\n");
        size_t length = wrap(missing_style, configured_root != 0, data);
        CHECK(build_fixture(&f, data, length));
        litryn_authored_handle construct;
        litryn_authored_node_info info;
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base, 7, &construct));
        CHECK(litryn_authored_result_node(f.authored, construct, &info) == LITRYN_OK &&
              info.entry_count == 0 && info.issue_count != 0);
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 1);
        destroy_fixture(&f);

        const bytes empty_style = B("\\format{}\n");
        length = wrap(empty_style, configured_root != 0, data);
        CHECK(build_fixture(&f, data, length));
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base, 9, &construct));
        CHECK(litryn_authored_result_node(f.authored, construct, &info) == LITRYN_OK &&
              info.entry_count == 1);
        litryn_authored_entry content_body;
        CHECK(litryn_authored_result_entry(f.authored, construct, 0, &content_body) == LITRYN_OK &&
              content_body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
        CHECK(
            has_origin(f.authored, content_body.target, LITRYN_AUTHORED_ORIGIN_WHOLE, base + 7, 2));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        CHECK(syntax_node_at(&f, LITRYN_SYNTAX_CONTENT, base + 7, 2, 0));
        destroy_fixture(&f);

        const bytes declaration = B("\\format{\n\\tokens(x: 1)\n}\n");
        length = wrap(declaration, configured_root != 0, data);
        CHECK(build_fixture(&f, data, length));
        litryn_authored_handle style;
        litryn_authored_handle body;
        litryn_authored_handle tokens;
        litryn_authored_handle actual;
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_STYLE, base, 24, &style));
        CHECK(expect_body_content(&f, style, 0, base + 7, base + 23, 2, &body));
        CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_NONE, base + 9, 13, &tokens));
        CHECK(litryn_authored_result_child(f.authored, body, 1, &actual) == LITRYN_OK &&
              actual.index == tokens.index);
        CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_PARAGRAPH) == 1);
        destroy_fixture(&f);
    }
    return true;
}

static bool inline_representation(void)
{
    const struct
    {
        bytes before, after;
        patch edit;
        size_t styles, paragraphs;
    } cases[] = {
        {B("foobarbaz\n"), B("\\format{foo}\\format(italic: true){bar}baz\n"),
         E(0, 9, "\\format{foo}\\format(italic: true){bar}baz"), 2, 1},
        {B("\\strong{one two three}\n"),
         B("\\format(italic: true){one }\\format{two}\\format(italic: true){ three}\n"),
         E(0, 22, "\\format(italic: true){one }\\format{two}\\format(italic: true){ three}"), 3, 1},
        {B(""), B("\\paragraph{}\n\\paragraph{}\n"), E(0, 0, "\\paragraph{}\n\\paragraph{}\n"), 0,
         0}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t configured_root = 0; configured_root < 2; ++configured_root)
        {
            fixture f;
            char before[CAPACITY];
            char after[CAPACITY];
            const size_t base = configured_root == 0 ? 0 : sizeof("\\document\n\n") - 1;
            const size_t before_length = wrap(cases[i].before, configured_root != 0, before);
            const size_t after_length = wrap(cases[i].after, configured_root != 0, after);
            CHECK(build_fixture(&f, before, before_length));
            CHECK(apply_patch(&f, &cases[i].edit, 1, base, after, after_length, false, NULL));
            CHECK(authored_core_count(f.authored, LITRYN_AUTHORED_CORE_STYLE) == cases[i].styles);
            CHECK(authored_kind_count(f.authored, LITRYN_AUTHORED_PARAGRAPH) ==
                  cases[i].paragraphs);
            CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool inline_probes(void)
{
    printf("Inline and empty text owners\n");
    CHECK(inline_counts());
    CHECK(current_style_topology());
    CHECK(current_style_body_shapes());
    CHECK(inline_boundaries());
    CHECK(inline_representation());
    return true;
}

static bool empty_enter_probes(void)
{
    printf("Empty blocks and Enter\n");
    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char current[CAPACITY];
        char next[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        size_t length = wrap((bytes)B(""), variant != 0, current);
        CHECK(build_fixture(&f, current, length));
        const tree_expect empty = {0, 0, NULL};
        CHECK(expected_tree(&f, &empty, base));
        for (size_t i = 0; i < 3; ++i)
        {
            const char lines[] = "\n\n\n";
            length = wrap((bytes){lines, i + 1}, variant != 0, next);
            const patch enter = {i, 0, B("\n")};
            CHECK(apply_patch(&f, &enter, 1, base, next, length, false, NULL));
            CHECK(expected_tree(&f, &empty, base));
        }
        destroy_fixture(&f);
        length = wrap((bytes)B("One\n"), variant != 0, current);
        CHECK(build_fixture(&f, current, length));
        length = wrap((bytes)B("One\n\n"), variant != 0, next);
        const patch enter = {4, 0, B("\n")};
        CHECK(apply_patch(&f, &enter, 1, base, next, length, false, NULL));
        const tree_expect one = TREE(1, P(1), T(0, 3));
        CHECK(expected_tree(&f, &one, base));
        destroy_fixture(&f);
    }
    return true;
}

static bool restricted_regions(void)
{
    /* Preserve a pre-existing syntax issue; do not treat an incomplete
     * formatting command as if an editor's provisional closer existed. */
    fixture f;
    const char before[] = "\\emph{text\n\nTail.\n";
    const char after[] = "\\emph{text\n\nDone.\n";
    CHECK(build_fixture(&f, before, sizeof(before) - 1));
    CHECK(oracle_equal(&f, before, sizeof(before) - 1));
    CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 1);
    litryn_syntax_diagnostic old_issue;
    litryn_syntax_diagnostic current_issue;
    CHECK(litryn_syntax_tree_diagnostic(f.syntax, 0, &old_issue) == LITRYN_OK);
    const patch edit = E(12, 4, "Done");
    CHECK(apply_patch(&f, &edit, 1, 0, after, sizeof(after) - 1, false, NULL));
    CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 1);
    CHECK(litryn_syntax_tree_diagnostic(f.syntax, 0, &current_issue) == LITRYN_OK);
    CHECK(old_issue.code == current_issue.code && old_issue.start == current_issue.start &&
          old_issue.length == current_issue.length);
    /* Missing at the end of its paragraph (FRONTEND "Unclosed inline bodies"). */
    CHECK(current_issue.code == LITRYN_SYNTAX_DIAG_MISSING &&
          current_issue.start == strlen("\\emph{text") && current_issue.length == 0);
    destroy_fixture(&f);
    /* E06 negative mappings: visual caret/selection never targets half an escape. */
    CHECK(build_fixture(&f, "a \\* b\n", 7));
    CHECK(!atomic_selection(&f, 3, 0) && !atomic_selection(&f, 2, 1));
    CHECK(atomic_selection(&f, 2, 2));
    destroy_fixture(&f);
    CHECK(build_fixture(&f, "one\r\ntwo\n", 9));
    CHECK(!atomic_selection(&f, 4, 0) && !atomic_selection(&f, 3, 1));
    CHECK(atomic_selection(&f, 3, 2));
    destroy_fixture(&f);
    return true;
}

static bool literal_equals_probe(void)
{
    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char data[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t length = wrap((bytes)B("= \n"), variant != 0, data);
        CHECK(build_fixture(&f, data, length));
        CHECK(oracle_equal(&f, data, length));
        litryn_authored_reference body;
        litryn_authored_handle paragraph;
        litryn_authored_handle text;
        CHECK(litryn_authored_result_reference(f.authored, litryn_authored_result_root(f.authored),
                                               0, &body) == LITRYN_OK);
        CHECK(litryn_authored_result_child(f.authored, body.target, variant, &paragraph) ==
              LITRYN_OK);
        CHECK(sole_child(f.authored, paragraph, LITRYN_AUTHORED_TEXT, &text));
        CHECK(has_origin(f.authored, text, LITRYN_AUTHORED_ORIGIN_WHOLE, base, 2));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        destroy_fixture(&f);
    }
    return true;
}

static bool counterexamples(void)
{
    CHECK(probe_tree("E19", (bytes)B("***text***\n"), (tree_expect)TREE(1, P(1), T(0, 10))));
    CHECK(probe_tree("E20", (bytes)B("**one****two**\n"), (tree_expect)TREE(1, P(1), T(0, 14))));
    CHECK(probe_tree("E23", (bytes)B("\\strong{a \\cit(x) b}\n"),
                     (tree_expect)TREE(1, P(1), S(0, 20, 3), T(8, 2),
                                       C(10, 7, LITRYN_AUTHORED_CORE_NONE, "cit"), A, Y(15, 1, "x"),
                                       T(17, 2))));
    CHECK(probe_tree("E24", (bytes)B("a ** text ** b\n"), (tree_expect)TREE(1, P(1), T(0, 14))));
    CHECK(probe_tree("E25", (bytes)B("foo*bar*baz\n"), (tree_expect)TREE(1, P(1), T(0, 11))));
    CHECK(probe_tree("E25", (bytes)B("\\emph{\\strong{text}}\n"),
                     (tree_expect)TREE(1, P(1), M(0, 20, 1), S(6, 13, 1), T(14, 4))));
    CHECK(probe_tree("E25", (bytes)B("foo@span{bar}baz\n"),
                     (tree_expect)TREE(1, P(3), T(0, 8),
                                       {.kind = LITRYN_AUTHORED_CONTENT, .children = 1}, P(1),
                                       T(9, 3), T(13, 3))));
    CHECK(literal_equals_probe());
    CHECK(explicit_style_owners());
    CHECK(empty_enter_probes());
    CHECK(restricted_regions());
    return true;
}

static bool find_text_at(const fixture *f, size_t position, litryn_authored_handle *out)
{
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &handle);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(f->authored, handle, &info) != LITRYN_OK ||
            info.kind != LITRYN_AUTHORED_TEXT)
        {
            continue;
        }
        size_t count;
        CHECK(litryn_authored_result_text_fragment_count(f->authored, handle, &count) == LITRYN_OK);
        for (size_t j = 0; j < count; ++j)
        {
            litryn_authored_text_fragment fragment;
            CHECK(litryn_authored_result_text_fragment(f->authored, handle, j, &fragment) ==
                  LITRYN_OK);
            if (position >= fragment.origin.start &&
                position <= fragment.origin.start + fragment.origin.length)
            {
                *out = handle;
                return true;
            }
        }
    }
    return false;
}

/* The first node of `kind` whose whole origin starts at or past `start`. */
static bool find_kind_from(const fixture *f, litryn_authored_kind kind, size_t start,
                           litryn_authored_handle *out)
{
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &handle);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin origin;
        if (litryn_authored_result_node(f->authored, handle, &info) == LITRYN_OK &&
            info.kind == kind && info.origin_count &&
            litryn_authored_result_origin(f->authored, handle, 0, &origin) == LITRYN_OK &&
            origin.start >= start)
        {
            *out = handle;
            return true;
        }
    }
    return false;
}

static bool find_body(const fixture *f, litryn_authored_handle *out)
{
    const litryn_authored_handle document = litryn_authored_result_root(f->authored);
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f->authored, document, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.reference_count; ++i)
    {
        litryn_authored_reference reference;
        CHECK(litryn_authored_result_reference(f->authored, document, i, &reference) == LITRYN_OK);
        if (reference.kind == LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT)
        {
            *out = reference.target;
            return true;
        }
    }
    return false;
}

typedef struct text_probe
{
    litryn_authored_text_edit_request owner;
    size_t from, to;
    const void *text;
    size_t length;
    bool space_before;
} text_probe;

static text_probe insertion(const fixture *f, litryn_authored_handle target, size_t at,
                            const void *text, size_t length)
{
    return (text_probe){.owner = {.source = f->source,
                                  .syntax = f->syntax,
                                  .result = f->authored,
                                  .source_id = {SOURCE_ID},
                                  .expected_revision = litryn_source_revision(f->source),
                                  .expected_length = litryn_source_length(f->source),
                                  .target = target},
                        .from = at,
                        .to = at,
                        .text = text,
                        .length = length};
}

/* These tests give the writer a Text and a source interval. A fixture at file
 * scope has no visual receiver. Exercise the encoder and the seam checks there
 * directly, with the supplied neighbours. Page tests take real session stops. */
#include "edit_general_internal.h"

static litryn_result root_text_plan(const general_context *c, const text_probe *probe,
                                    litryn_general_edit **out)
{
    *out = NULL;
    litryn_general_edit *g = NULL;
    litryn_result status = litryn_general_create(c->allocator, c->source, c->revision,
                                                 LITRYN_AUTHORED_EDIT_LINE_LF, &g);
    if (status != LITRYN_OK)
        return status;
    unsigned char b;
    const bool left = probe->space_before ||
                      (probe->from && byte_at(c, probe->from - 1, &b) && (b == ' ' || b == '\t'));
    const bool right =
        !byte_at(c, probe->to, &b) || b == ' ' || b == '\t' || b == '\r' || b == '\n';
    status = litryn_general_append_typed(g, probe->text, probe->length, left, right, false);
    const planned_edit edit = {.start = probe->from, .end = probe->to, .length = g->bytes.length};
    bool made = false;
    if (status == LITRYN_OK)
        status = litryn_general_commit(c, &edit, 1, probe->from + edit.length,
                                       LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                       LITRYN_AUTHORED_EDIT_POST_TEXT, g, &made);
    if (status != LITRYN_OK || !made)
    {
        litryn_general_edit_destroy(g);
        g = NULL;
    }
    if (status == LITRYN_OK)
        *out = g;
    return status;
}

static litryn_result probe_plan(litryn_allocator allocator, const text_probe *probe,
                                litryn_general_edit **out, litryn_authored_edit_measurement *work)
{
    const litryn_authored_text_edit_request *r = &probe->owner;
    litryn_authored_content_scope root;
    litryn_result status = test_root_scope(r, &root);
    if (status != LITRYN_OK)
        return status;
    litryn_authored_edit_selection envelope;
    litryn_authored_edit_capability capability;
    status = litryn_authored_content_text_query(r, root, &envelope, &capability, work);
    if (status != LITRYN_OK)
        return status;
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE || probe->from < envelope.start ||
        probe->to < probe->from || probe->to - envelope.start > envelope.length)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    const general_context c = {.allocator = allocator,
                               .source = r->source,
                               .revision = r->expected_revision,
                               .syntax = r->syntax,
                               .length = r->expected_length};
    scope_path path;
    status = litryn_general_path_of(&c, probe->from, &path);
    if (status != LITRYN_OK)
        return status;
    if (!path.depth && !path.overflow && probe->length)
        status = root_text_plan(&c, probe, out);
    else
        status = litryn_general_edit_plan(allocator, r->source, r->expected_revision, r->syntax,
                                          probe->from, probe->to, probe->text, probe->length,
                                          LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                          LITRYN_AUTHORED_EDIT_LINE_LF, out);
    /* A group at file level has no receiver either. Check that the same
     * boundary guard as on a page keeps it out of a newly written atom. */
    if (status == LITRYN_OK && *out)
    {
        const litryn_source_edit *edits;
        size_t count;
        status = litryn_general_edit_batch(*out, r->source, &edits, &count);
        if (status != LITRYN_OK ||
            litryn_general_edit_extends_problem(r->source, r->syntax, edits, count))
        {
            litryn_general_edit_destroy(*out);
            *out = NULL;
        }
    }
    return status;
}

static bool expect_refusal(const text_probe *request)
{
    litryn_general_edit *plan = (void *)(uintptr_t)1;
    CHECK(probe_plan(litryn_allocator_system(), request, &plan, NULL) == LITRYN_OK && !plan);
    return true;
}

static bool apply_owned_plan(fixture *f, const litryn_general_edit *plan, const char *expected,
                             size_t expected_length, litryn_authored_update_reason *out_reason)
{
    const litryn_u64 old_revision = litryn_source_revision(f->source);
    const size_t old_length = litryn_source_length(f->source);
    const litryn_source_edit *edits;
    size_t count;
    CHECK(litryn_general_edit_batch(plan, f->source, &edits, &count) == LITRYN_OK && count);
    bool changed = false;
    CHECK(test_plan_apply(plan, f->source, &changed) == LITRYN_OK && changed);
    litryn_text_transition transition;
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement measurement;
    litryn_text_change changes[64];
    CHECK(test_plan_transition(edits, count, old_revision, old_length, changes, 64, &transition) ==
          LITRYN_OK);
    CHECK(transition.old_revision == old_revision && transition.old_length == old_length &&
          transition.new_revision == litryn_source_revision(f->source) &&
          transition.new_length == expected_length);
    CHECK(litryn_token_stream_update(f->tokens, f->source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update_evidenced(f->syntax, f->source, f->tokens, &transition,
                                              &evidence) == LITRYN_OK);
    CHECK(litryn_authored_update(f->authored, f->sidecar, f->source, f->syntax,
                                 (litryn_source_id){SOURCE_ID}, &transition, evidence, &result,
                                 &sidecar, &measurement) == LITRYN_OK);
    litryn_authored_sidecar_destroy(f->sidecar);
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_evidence_destroy(evidence);
    f->authored = result;
    f->sidecar = sidecar;
    if (out_reason != NULL)
    {
        *out_reason = measurement.reason;
    }
    return oracle_equal(f, expected, expected_length);
}

static bool expect_plan(const text_probe *request, size_t expected_start, size_t expected_removed,
                        bytes expected_insert, size_t expected_caret,
                        litryn_authored_edit_affinity expected_affinity,
                        litryn_general_edit **out_plan)
{
    litryn_general_edit *plan = NULL;
    CHECK(probe_plan(litryn_allocator_system(), request, &plan, NULL) == LITRYN_OK && plan);
    const litryn_source_edit *edits;
    size_t count;
    CHECK(litryn_general_edit_batch(plan, request->owner.source, &edits, &count) == LITRYN_OK &&
          count == 1);
    const litryn_source_edit edit = edits[0];
    if (edit.start != expected_start || edit.insert_length != expected_insert.length)
        fprintf(stderr, "plan at %zu removing %zu inserts [%.*s]; expected at %zu [%.*s]\n",
                edit.start, edit.delete_length, (int)edit.insert_length, (const char *)edit.insert,
                expected_start, (int)expected_insert.length, (const char *)expected_insert.data);
    CHECK(edit.start == expected_start && edit.delete_length == expected_removed &&
          edit.insert_length == expected_insert.length &&
          (edit.insert_length == 0 ||
           memcmp(edit.insert, expected_insert.data, edit.insert_length) == 0));
    const litryn_authored_edit_post_selection post = litryn_general_edit_post(plan);
    CHECK(post.source_id.value == 11103 && post.revision == request->owner.expected_revision + 1 &&
          post.start == expected_caret && !post.length &&
          post.start_affinity == expected_affinity && post.end_affinity == expected_affinity &&
          post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT);
    *out_plan = plan;
    return true;
}

typedef struct planner_case
{
    bytes before, replacement, after, inserted;
    size_t start, caret;
    tree_expect after_tree;
} planner_case;

static bool run_planner_case(const planner_case *c)
{
    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char before[CAPACITY];
        char after[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t before_length = wrap(c->before, variant != 0, before);
        const size_t after_length = wrap(c->after, variant != 0, after);
        litryn_authored_handle text;
        litryn_general_edit *plan = NULL;
        CHECK(build_fixture(&f, before, before_length));
        CHECK(find_text_at(&f, base + c->start, &text));
        const text_probe request =
            insertion(&f, text, base + c->start, c->replacement.data, c->replacement.length);
        CHECK(expect_plan(&request, base + c->start, 0, c->inserted, base + c->caret,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        litryn_authored_update_reason reason = LITRYN_AUTHORED_UPDATE_INITIAL;
        CHECK(apply_owned_plan(&f, plan, after, after_length, &reason));
        CHECK(reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        CHECK(expected_tree(&f, &c->after_tree, base));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool generated_literal_plans(void)
{
    const planner_case cases[] = {
        {.before = B("Hello.\n"),
         .replacement = B(" world"),
         .after = B("Hello world.\n"),
         .inserted = B(" world"),
         .start = 5,
         .caret = 11,
         .after_tree = TREE(1, P(1), T(0, 12))},
        {.before = B("a b\n"),
         .replacement = B("{"),
         .after = B("a \\{b\n"),
         .inserted = B("\\{"),
         .start = 2,
         .caret = 4,
         .after_tree = TREE(1, P(1), TF(3, L(0, 2), X(2, '{'), L(4, 1)))},
        {.before = B("caf!\n\nN\0\xff.\n"),
         .replacement = B("\xc3\xb8"),
         .after = B("caf\xc3\xb8!\n\nN\0\xff.\n"),
         .inserted = B("\xc3\xb8"),
         .start = 3,
         .caret = 5,
         .after_tree = TREE(2, P(1), T(0, 6), P(1), T(8, 4))},
        {.before = B("a \\emph{b} c\n"),
         .replacement = B("A"),
         .after = B("Aa \\emph{b} c\n"),
         .inserted = B("A"),
         .start = 0,
         .caret = 1,
         .after_tree = TREE(1, P(3), T(0, 3), M(3, 8, 1), T(9, 1), T(11, 2))},
        {.before = B("a.\n"),
         .replacement = B("\t"),
         .after = B("a .\n"),
         .inserted = B(" "),
         .start = 1,
         .caret = 2,
         .after_tree = TREE(1, P(1), T(0, 3))}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        CHECK(run_planner_case(&cases[i]));
    }
    return true;
}

static bool generated_punctuation_policy(void)
{
    /* Only syntax-bearing punctuation is escaped; every other ASCII punctuation
     * byte keeps its readable literal spelling. */
    for (unsigned int value = 0x21u; value <= 0x7eu; ++value)
    {
        const unsigned char punctuation = (unsigned char)value;
        if (!((punctuation >= 0x21u && punctuation <= 0x2fu) ||
              (punctuation >= 0x3au && punctuation <= 0x40u) ||
              (punctuation >= 0x5bu && punctuation <= 0x60u) ||
              (punctuation >= 0x7bu && punctuation <= 0x7eu)))
        {
            continue;
        }
        const bool escaped = punctuation == '\\' || punctuation == '{' || punctuation == '}';
        fixture f;
        const char before[] = "a.\n";
        char replacement[1] = {(char)punctuation};
        char inserted[2];
        size_t inserted_length = 0;
        if (escaped)
        {
            inserted[inserted_length++] = '\\';
        }
        inserted[inserted_length++] = (char)punctuation;
        char after[5] = {'a'};
        memcpy(after + 1, inserted, inserted_length);
        memcpy(after + 1 + inserted_length, ".\n", 2);
        const size_t after_length = inserted_length + 3;
        litryn_authored_handle text;
        litryn_general_edit *plan = NULL;
        CHECK(build_fixture(&f, before, sizeof(before) - 1));
        CHECK(find_text_at(&f, 0, &text));
        const text_probe request = insertion(&f, text, 1, replacement, sizeof(replacement));
        CHECK(expect_plan(&request, 1, 0, (bytes){inserted, inserted_length}, 1 + inserted_length,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
        CHECK(find_text_at(&f, 1, &text));
        size_t count;
        CHECK(litryn_authored_result_text_fragment_count(f.authored, text, &count) == LITRYN_OK);
        bool found = false;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_authored_text_fragment fragment;
            CHECK(litryn_authored_result_text_fragment(f.authored, text, i, &fragment) ==
                  LITRYN_OK);
            if (fragment.origin.start > 1 ||
                fragment.origin.start + fragment.origin.length < 1 + inserted_length)
            {
                continue;
            }
            found = true;
            if (escaped)
            {
                CHECK(count == 3 && i == 1 &&
                      fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION &&
                      fragment.value == value && fragment.origin.start == 1 &&
                      fragment.origin.length == 2 && fragment.secondary_origin.start == 2 &&
                      fragment.secondary_origin.length == 1);
            }
            else
            {
                CHECK(fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES);
            }
        }
        CHECK(found);
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }

    /* Hyphens are written as typed. A pair at a line's start is covered by test_forward_edit; the
     * text here is at the root, where a pair anywhere opens a comment and nothing is typed. */
    {
        fixture f;
        litryn_authored_handle text;
        litryn_general_edit *plan = NULL;
        CHECK(build_fixture(&f, "a.\n", 3));
        CHECK(find_text_at(&f, 0, &text));
        const text_probe request = insertion(&f, text, 1, "x-y", 3);
        CHECK(expect_plan(&request, 1, 0, (bytes)B("x-y"), 4, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                          &plan));
        CHECK(apply_owned_plan(&f, plan, "ax-y.\n", 6, NULL));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }

    fixture f;
    litryn_authored_handle text;
    litryn_general_edit *plan = NULL;
    CHECK(build_fixture(&f, "a.\n", 3));
    CHECK(find_text_at(&f, 0, &text));
    const char replacement[] = "\\*";
    const text_probe request = insertion(&f, text, 1, replacement, sizeof(replacement) - 1);
    CHECK(expect_plan(&request, 1, 0, (bytes)B("\\\\*"), 4, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    CHECK(apply_owned_plan(&f, plan, "a\\\\*.\n", 6, NULL));
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_construct_neighbors(void)
{
    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char before[CAPACITY];
        char after[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t before_length = wrap((bytes)B("a \\cit(x) b\n"), variant != 0, before);
        const size_t after_length = wrap((bytes)B("Aa \\cit(x) b\n"), variant != 0, after);
        litryn_authored_handle text;
        litryn_authored_handle construct;
        litryn_general_edit *plan = NULL;
        CHECK(build_fixture(&f, before, before_length));
        CHECK(find_text_at(&f, base, &text));
        CHECK(find_kind_from(&f, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, base, &construct));
        CHECK(has_origin(f.authored, construct, LITRYN_AUTHORED_ORIGIN_WHOLE, base + 2, 7));
        const text_probe request = insertion(&f, text, base, "A", 1);
        CHECK(expect_plan(&request, base, 0, (bytes)B("A"), base + 1,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
        CHECK(find_kind_from(&f, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, base, &construct));
        CHECK(has_origin(f.authored, construct, LITRYN_AUTHORED_ORIGIN_WHOLE, base + 3, 7));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool generated_refusals(void)
{
    fixture f;
    litryn_authored_handle text;
    text_probe request;
    /* A backslash escaping nothing is its own problem, standing in for its bytes: text beside it
     * edits as any other (LANGUAGE "Problems and their stand-ins"). */
    CHECK(build_fixture(&f, "a \\9 b\n", 7));
    CHECK(find_text_at(&f, 0, &text));
    request = insertion(&f, text, 0, "A", 1);
    {
        litryn_general_edit *beside = NULL;
        CHECK(probe_plan(litryn_allocator_system(), &request, &beside, NULL) == LITRYN_OK &&
              beside);
        litryn_general_edit_destroy(beside);
    }
    destroy_fixture(&f);

    /* Text in a bare group (BARE_GROUP) has no admitted owner and refuses; text beside one is
     * edited as beside any other located problem, the group's bytes untouched. */
    CHECK(build_fixture(&f, "\\strong{a {b} c}\n", 17));
    CHECK(find_text_at(&f, 12, &text));
    request = insertion(&f, text, 12, "X", 1);
    litryn_authored_content_scope root;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_selection envelope;
    CHECK(test_root_scope(&request.owner, &root) == LITRYN_OK &&
          litryn_authored_content_text_query(&request.owner, root, &envelope, &capability, NULL) ==
              LITRYN_OK &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
    CHECK(expect_refusal(&request));
    CHECK(find_text_at(&f, 8, &text));
    request = insertion(&f, text, 8, "X", 1);
    {
        litryn_general_edit *plan = NULL;
        CHECK(probe_plan(litryn_allocator_system(), &request, &plan, NULL) == LITRYN_OK && plan);
        CHECK(apply_owned_plan(&f, plan, "\\strong{Xa {b} c}\n", 18, NULL));
        litryn_general_edit_destroy(plan);
    }
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "\\strong{a} b\n", 13));
    CHECK(find_text_at(&f, 10, &text));
    request = insertion(&f, text, 10, "x", 1);
    litryn_general_edit *adjacent = NULL;
    CHECK(expect_plan(&request, 10, 0, (bytes)B("x"), 11, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &adjacent));
    CHECK(apply_owned_plan(&f, adjacent, "\\strong{a}x b\n", 14, NULL));
    litryn_general_edit_destroy(adjacent);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "text\n", 5));
    CHECK(find_text_at(&f, 0, &text));
    litryn_general_edit *plan = (void *)(uintptr_t)1;
    request = insertion(&f, text, 0, "x", 0);
    CHECK(probe_plan(litryn_allocator_system(), &request, &plan, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          plan == (void *)(uintptr_t)1 && litryn_source_revision(f.source) == 1);
    request.length = 1;
    request.owner.expected_revision = 0;
    CHECK(probe_plan(litryn_allocator_system(), &request, &plan, NULL) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          plan == (void *)(uintptr_t)1);
    request.owner.expected_revision = 1;
    request.owner.source_id.value = SOURCE_ID + 1;
    CHECK(probe_plan(litryn_allocator_system(), &request, &plan, NULL) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          plan == (void *)(uintptr_t)1);
    destroy_fixture(&f);
    return true;
}

static bool generated_plan_lifetime_and_compaction(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_general_edit *plan = NULL;
    char replacement[] = "Litryn";
    CHECK(build_fixture(&f, "Hello .\n", 8));
    CHECK(find_text_at(&f, 6, &text));
    const text_probe request = insertion(&f, text, 6, replacement, sizeof(replacement) - 1);
    CHECK(expect_plan(&request, 6, 0, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    memset(replacement, 'x', sizeof(replacement) - 1);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "Hello Litryn.\n", 14, NULL));
    bool changed = false;
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_source *wrong = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "Hello .\n", 8, &wrong) == LITRYN_OK);
    CHECK(test_plan_apply(plan, wrong, &changed) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_source_destroy(wrong);
    const patch inverse = E(6, 6, "");
    CHECK(apply_patch(&f, &inverse, 1, 0, "Hello .\n", 8, true, NULL));
    CHECK(litryn_source_revision(f.source) == 3);
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_fragmented_source(void)
{
    fixture f = {0};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, "Hello x.\n", 9, &f.source) == LITRYN_OK);
    const litryn_source_edit fragmenting = {6, 1, NULL, 0};
    CHECK(litryn_source_apply(f.source, 1, &fragmenting, 1) == LITRYN_OK &&
          litryn_source_revision(f.source) == 2);
    CHECK(litryn_token_stream_create(allocator, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f.source, f.syntax,
                                            (litryn_source_id){SOURCE_ID}, &f.authored, &f.sidecar,
                                            NULL) == LITRYN_OK);
    litryn_authored_handle text;
    litryn_general_edit *plan = NULL;
    CHECK(find_text_at(&f, 6, &text));
    const text_probe request = insertion(&f, text, 6, "Litryn", 6);
    CHECK(expect_plan(&request, 6, 0, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    CHECK(apply_owned_plan(&f, plan, "Hello Litryn.\n", 14, NULL));
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_flat_backend_plan(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_general_edit *plan = NULL;
    CHECK(build_fixture(&f, "Hello .\n", 8));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    f.sidecar = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(find_text_at(&f, 6, &text));
    const text_probe request = insertion(&f, text, 6, "Litryn", 6);
    CHECK(expect_plan(&request, 6, 0, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    litryn_text_transition transition;
    bool changed = false;
    litryn_text_change changes[4];
    const litryn_source_edit *edits;
    size_t count;
    CHECK(litryn_general_edit_batch(plan, f.source, &edits, &count) == LITRYN_OK);
    CHECK(test_plan_transition(edits, count, litryn_source_revision(f.source),
                               litryn_source_length(f.source), changes, 4,
                               &transition) == LITRYN_OK);
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.syntax, f.source, f.tokens, &transition) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(oracle_equal(&f, "Hello Litryn.\n", 14));
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_fixed_seed_literals(void)
{
    static const unsigned char alphabet[] = "abcXYZ09 *$\\{}\\--";
    litryn_u32 state = UINT32_C(0x10b5ed);
    for (size_t iteration = 0; iteration < 32; ++iteration)
    {
        char before[] = "aabb.\n";
        char replacement[2];
        char encoded[4];
        char after[16];
        size_t replacement_length = 1 + (state & 1u);
        size_t encoded_length = 0;
        bool pair = false;
        for (size_t i = 0; i < replacement_length; ++i)
        {
            state ^= state << 13u;
            state ^= state >> 17u;
            state ^= state << 5u;
            const unsigned char value = alphabet[state % (sizeof(alphabet) - 1)];
            replacement[i] = (char)value;
            /* Independent oracle: backslash and braces are escaped; other punctuation stays
             * readable. This text is at the root, where a hyphen pair is a comment: none is
             * made. */
            const bool escaped = value == '\\' || value == '{' || value == '}';
            pair |= value == '-' && i != 0 && replacement[i - 1] == '-';
            if (escaped)
            {
                encoded[encoded_length++] = '\\';
            }
            encoded[encoded_length++] = (char)value;
        }
        if (pair)
        {
            continue;
        }
        memcpy(after, "aa", 2);
        memcpy(after + 2, encoded, encoded_length);
        memcpy(after + 2 + encoded_length, "bb.\n", 4);
        const size_t after_length = 6 + encoded_length;

        fixture f;
        litryn_authored_handle text;
        litryn_general_edit *plan = NULL;
        CHECK(build_fixture(&f, before, sizeof(before) - 1));
        CHECK(find_text_at(&f, 2, &text));
        const text_probe request = insertion(&f, text, 2, replacement, replacement_length);
        CHECK(expect_plan(&request, 2, 0, (bytes){encoded, encoded_length}, 2 + encoded_length,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool allocator_balanced(const test_allocator_state *state)
{
    return !state->metadata_error && state->live_count == 0 && state->live_bytes == 0 &&
           state->allocations == state->deallocations;
}

static bool source_is(const litryn_source *source, const char *expected, size_t length)
{
    char actual[256];
    const size_t held = litryn_source_length(source);
    CHECK(held <= sizeof(actual) &&
          litryn_source_copy(source, litryn_source_revision(source), 0, held, actual) == LITRYN_OK);
    if (held != length || memcmp(actual, expected, length) != 0)
    {
        fprintf(stderr, "wanted %.*s\nfound %.*s\n", (int)length, expected, (int)held, actual);
        return false;
    }
    return true;
}

static bool generated_detached_plan_lifetime(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_general_edit *plan = NULL;
    CHECK(build_fixture(&f, "Hello .\n", 8));
    CHECK(find_text_at(&f, 6, &text));
    const text_probe request = insertion(&f, text, 6, "Litryn", 6);
    CHECK(expect_plan(&request, 6, 0, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    bool changed = false;
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "Hello Litryn.\n", 14));
    litryn_general_edit_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool horizontal_space_plans(void)
{
    for (size_t side = 0; side < 2; ++side)
    {
        fixture f;
        litryn_authored_handle text;
        litryn_general_edit *plan = NULL;
        CHECK(build_fixture(&f, "test1      test2", 16));
        CHECK(find_text_at(&f, 5, &text));
        const size_t at = side ? 11 : 5;
        const text_probe request = insertion(&f, text, at, " ", 1);
        /* Before the spaces the atom ends at one; before `test2` it needs `()`. */
        const bytes written = side ? (bytes)B("\\space()") : (bytes)B("\\space");
        CHECK(expect_plan(&request, at, 0, written, at + written.length,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool explicit_space_detached_plan(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_general_edit *plan = NULL;
    CHECK(build_fixture(&f, "a\\space()\\space()b", 18));
    CHECK(find_text_at(&f, 9, &text));
    char word[] = " X";
    text_probe request = insertion(&f, text, 1, word, 2);
    request.to = 9;
    CHECK(
        expect_plan(&request, 1, 8, (bytes)B(" X"), 3, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
    word[1] = 'Y';
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    bool changed = false;
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "a X\\space()b", 12));
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_ERROR_REVISION_MISMATCH);
    litryn_general_edit_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool generated_failure_atomicity(void)
{
    fixture f;
    litryn_authored_handle text;
    CHECK(build_fixture(&f, "Hello .\n", 8));
    CHECK(find_text_at(&f, 6, &text));
    const text_probe request = insertion(&f, text, 6, "Litryn", 6);
    test_allocator_state successful = {0};
    litryn_general_edit *plan = NULL;
    CHECK(probe_plan(test_allocator_make(&successful), &request, &plan, NULL) == LITRYN_OK && plan);
    const size_t planning_attempts = successful.attempts;
    litryn_general_edit_destroy(plan);
    CHECK(planning_attempts >= 4 && allocator_balanced(&successful));
    for (size_t ordinal = 1; ordinal <= planning_attempts; ++ordinal)
    {
        test_allocator_state state = {.fail_on_attempt = ordinal};
        plan = (litryn_general_edit *)(uintptr_t)1;
        CHECK(probe_plan(test_allocator_make(&state), &request, &plan, NULL) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              !plan && allocator_balanced(&state));
        state.fail_on_attempt = 0;
        CHECK(probe_plan(test_allocator_make(&state), &request, &plan, NULL) == LITRYN_OK && plan);
        litryn_general_edit_destroy(plan);
        CHECK(allocator_balanced(&state));
    }
    destroy_fixture(&f);

    test_allocator_state baseline = {0};
    CHECK(build_fixture_with_allocator(&f, "Hello .\n", 8, test_allocator_make(&baseline)));
    CHECK(find_text_at(&f, 6, &text));
    const text_probe baseline_request = insertion(&f, text, 6, "Litryn", 6);
    CHECK(expect_plan(&baseline_request, 6, 0, (bytes)B("Litryn"), 12,
                      LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
    const size_t before_apply = baseline.attempts;
    bool changed = false;
    CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    const size_t application_attempts = baseline.attempts - before_apply;
    litryn_general_edit_destroy(plan);
    destroy_fixture(&f);
    CHECK(application_attempts != 0 && allocator_balanced(&baseline));

    for (size_t ordinal = 1; ordinal <= application_attempts; ++ordinal)
    {
        test_allocator_state state = {0};
        CHECK(build_fixture_with_allocator(&f, "Hello .\n", 8, test_allocator_make(&state)));
        CHECK(find_text_at(&f, 6, &text));
        const text_probe retry_request = insertion(&f, text, 6, "Litryn", 6);
        CHECK(expect_plan(&retry_request, 6, 0, (bytes)B("Litryn"), 12,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        state.fail_on_attempt = state.attempts + ordinal;
        changed = true;
        CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(changed && litryn_source_revision(f.source) == 1 &&
              source_is(f.source, "Hello .\n", 8));
        state.fail_on_attempt = 0;
        changed = false;
        CHECK(test_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
              litryn_source_revision(f.source) == 2 && source_is(f.source, "Hello Litryn.\n", 14));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
        CHECK(allocator_balanced(&state));
    }
    return true;
}

#include "test_generated_space_boundaries.h"
#include "test_space_continuation.h"

/* A deletion that joins two paragraphs brings the later one whole: to a blank line, a block or its
 * body's end, past an object and an inline command alone on their lines in its text. */
static bool joined_paragraph_ends(void)
{
    static const struct
    {
        const char *text, *joined; /* The deletion takes what stands between the `~`s. */
    } cases[] = {
        {"\\heading{One~}\n\n~Two\n\\strong{three}\nfour.\n\nFive.",
         "\\heading{OneTwo\n\\strong{three}\nfour.}\n\nFive."},
        {"\\heading{One~}\n\n~Two\n\\rectangle(width: 1in, height: 1in)\nthree.",
         "\\heading{OneTwo\n\\rectangle(width: 1in, height: 1in)\nthree.}"},
        {"\\heading{One~}\n\n~Two\n\\rectangle(anchor: outside, width: 1in, height: 1in)\nthree.",
         "\\heading{OneTwo\n\\rectangle(anchor: outside, width: 1in, height: 1in)\nthree.}"},
        {"\\heading{One~}\n\n~Two\n\\rectangle(anchor: above, width: 1in, height: 1in)\nThree.",
         "\\heading{OneTwo}\n\\rectangle(anchor: above, width: 1in, height: 1in)\nThree."},
        {"\\heading{One~}\n\n~Two\n\\quote{three}\nfour.",
         "\\heading{OneTwo}\n\\quote{three}\nfour."},
        {"\\heading{One~}\n\n~Two\n-- note\nthree.  \n-- note\n",
         "\\heading{OneTwo\n-- note\nthree.}  \n-- note\n"},
    };

    static const char open[] = "\\paginate(body){", close[] = "}";
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char marked[512], source[512], expected[512], made[512];
        size_t length = 0, marks[2] = {0}, found = 0;
        snprintf(marked, sizeof(marked), "%s%s%s", open, cases[k].text, close);
        snprintf(expected, sizeof(expected), "%s%s%s", open, cases[k].joined, close);
        for (const char *at = marked; *at; ++at)
        {
            if (*at == '~')
            {
                CHECK(found < 2);
                marks[found++] = length;
                continue;
            }
            source[length++] = *at;
        }
        source[length] = 0;
        fixture f;
        CHECK(found == 2 && build_fixture(&f, source, length));
        litryn_general_edit *plan = NULL;
        CHECK(litryn_general_edit_plan(litryn_allocator_system(), f.source, 1, f.syntax, marks[0],
                                       marks[1], NULL, 0, LITRYN_GENERAL_EDIT_REPLACE, NULL,
                                       LITRYN_AUTHORED_EDIT_LINE_LF, &plan) == LITRYN_OK &&
              plan);
        size_t at = 0, written = 0;
        const litryn_source_edit *planned;
        size_t count;
        CHECK(litryn_general_edit_batch(plan, f.source, &planned, &count) == LITRYN_OK);
        for (size_t i = 0; i < count; ++i)
        {
            const litryn_source_edit edit = planned[i];
            written +=
                (size_t)snprintf(made + written, sizeof(made) - written, "%.*s%.*s",
                                 (int)(edit.start - at), source + at, (int)edit.insert_length,
                                 edit.insert_length ? (const char *)edit.insert : "");
            at = edit.start + edit.delete_length;
        }
        snprintf(made + written, sizeof(made) - written, "%s", source + at);
        if (strcmp(made, expected))
        {
            fprintf(stderr, "joined: %s\nexpected %s\n", made, expected);
        }
        CHECK(!strcmp(made, expected));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    puts("PASS a deletion that joins two paragraphs brings the later one whole");
    return true;
}

#define EQUALS_12 "============"
#define EQUALS_72 EQUALS_12 EQUALS_12 EQUALS_12 EQUALS_12 EQUALS_12 EQUALS_12

/* Each allocation of a general edit failing in its turn leaves no plan, and the source as it is: a
 * paragraph deleted, whose place needs a marker, Enter in and at the ends of what holds text,
 * characters in code, an empty paragraph that a key takes and typing that ends a command name. */
static bool general_edit_failures(void)
{
    static const struct
    {
        const char *text, *wanted; /* The selection or caret between the marks of `text`. */
        litryn_general_edit_kind kind;
        bool empty; /* A key takes the empty paragraph the caret is in, or the call selected. */
        const char *typed;
        litryn_authored_edit_line_ending ending;
    } rows[] = {
        {"One\\space<>.", "One\\space()abcdefgh.", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "abcdefgh"},
        {"One <\\blankline> Three", "One\n\nTwo\n\nThree", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "Two"},
        {"\\quote{<>\n  \n}", "\\quote{\n  Two\n}", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "Two"},
        {"\\quote{<>\n  \n}", "\\quote{\n  \\blankline\n\n  \\blankline\n}",
         .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\quote{<>\r\n  \r\n}", "\\quote{\r\n  Two\r\n}", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "Two"},
        {"One\n\n<Two>\n\nThree", "One\n\n\\blankline\n\nThree",
         .kind = LITRYN_GENERAL_EDIT_REPLACE},
        {"On<>e", "On\n\ne", .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"<>One", "\\blankline\n\nOne", .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"One<>\n-- note", "One\n\n\\blankline\n-- note", .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\quote{\n  O<>ne\n}", "\\quote{\n  O\n\n  ne\n}", .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\heading{\\strong{O<>ne}}", "\\heading{\\strong{O}}\n\n\\heading{\\strong{ne}}",
         .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\list{\n\\item{One <two}\n\\item{three> four}\n}",
         "\\list{\n\\item{One }\n\\item{ four}\n}", .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\list{\n\\item{One}\n\\item{<>}\n}", "\\list{\n\\item{One}\n}\n\n\\blankline",
         .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\table{\\row{<One | Two> | Three}}", "\\table{\\row{\\newline | \\cell{} | Three}}",
         .kind = LITRYN_GENERAL_EDIT_SPLIT},
        /* Code is its bytes: its delimiters change with them, and a listing's lines keep the
         * indentation they share. */
        {"a \\verb{<>} b", "a \\verb{x} b", .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "x"},
        {"\\verbatim{<>}", "\\verbatim{z}", .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "z"},
        {"a \\verb{o<>e} b", "a \\verb{one} b", .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "n"},
        {"a \\verb{<o>ne} b", "a \\verb[[{ne]] b", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "{"},
        {"a \\verb[[one<>]] b", "a \\verb[=[one]]=] b", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "]"},
        /* A line ending separates a final bracket from the closer. */
        {"a \\verb[[\none<>\n]] b", "a \\verb[[\none]\n]] b", .kind = LITRYN_GENERAL_EDIT_REPLACE,
         .typed = "]"},
        {"\\verbatim[[\r\n  one<>\r\n]]", "\\verbatim[[\r\n  one]\r\n]]",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "]",
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF},
        {"a \\verb[[o]n<e>]] b", "a \\verb[[o]n]] b", .kind = LITRYN_GENERAL_EDIT_REPLACE},
        {"\\verb{one<}\n\n\\verb{>two}", "\\verb{onetwo}", .kind = LITRYN_GENERAL_EDIT_REPLACE},
        {"\\verb[[a {<]]\n\n\\verb[[>} b]]", "\\verb{a {} b}", .kind = LITRYN_GENERAL_EDIT_REPLACE},
        {"\\verb[" EQUALS_72 "[o<>e]" EQUALS_72 "]", "\\verb[" EQUALS_72 "[one]" EQUALS_72 "]",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "n"},
        {"\\verbatim{\n  o<>ne\n  two\n}", "\\verbatim{\n  o\n  ne\n  two\n}",
         .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\verbatim{two<>}", "\\verbatim{\ntwo\n\n}", .kind = LITRYN_GENERAL_EDIT_SPLIT},
        {"\\verbatim{two<>}", "\\verbatim{\r\ntwo\r\n\r\n}", .kind = LITRYN_GENERAL_EDIT_SPLIT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF},
        {"\\verbatim{\r  o<>ne\r  two\r}", "\\verbatim{\r  o\r  ne\r  two\r}",
         .kind = LITRYN_GENERAL_EDIT_SPLIT, .ending = LITRYN_AUTHORED_EDIT_LINE_CR},
        {"\\verbatim{\r\n  o<>ne\n  two\r\n}", "\\verbatim{\r\n  oa\r\n  bne\n  two\r\n}",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "a\nb",
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF},
        {"\\verbatim{\r\n  o<>ne\r\n}", "\\verbatim[=[\r\n  o}\r\n  abc\r\n\r\n  ]]ne\r\n]=]",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "}\nabc\n\n]]",
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF},
        {"\\verbatim{\n  one\n  <two>\n}", "\\verbatim{\n  one\n\n}",
         .kind = LITRYN_GENERAL_EDIT_REPLACE},
        {"\\verbatim{\n  one<\n>\n  two\n}", "\\verbatim{\n  one\n  two\n}",
         .kind = LITRYN_GENERAL_EDIT_REPLACE},
        {"\\verbatim{\n  one\n<>\n  two\n}", "\\verbatim{\n  one\n  -- x\n  two\n}",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "-- x"},
        /* A paste across a listing's end writes new text lines and any lines needed by
         * its delimiters with the chosen ending. Existing lines stay as written. */
        {"\\verbatim{start< end}\r\n\r\nTill >\\strong{there}.",
         "\\verbatim{\r\nstartA\r\n\r\n}\r\n\r\n\\strong{there}.",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "A\n",
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF},
        {"\\verbatim{\r  start< end\r}\r\rTill >there.", "\\verbatim{\r  startA\r  Bthere.\r}",
         .kind = LITRYN_GENERAL_EDIT_REPLACE, .typed = "A\nB",
         .ending = LITRYN_AUTHORED_EDIT_LINE_CR},
        {"One\n\n<>\\blankline\n\nThree", "One\n\nThree", .empty = true},
        {"One\n\n-- note\n\\strong{<>\\blankline}\n\nThree", "One\n\n-- note\nThree",
         .empty = true},
        {"\\list{\n\\item{One}\n\\item{<>\n-- note\n}\n}\n\nThree",
         "\\list{\n\\item{One}\n-- note\n}\n\nThree", .empty = true},
        {"One\n\n<\\equation{x}>\n\\heading{Three}", "One\n\\heading{Three}", .empty = true},
    };

    static const char head[] = "\\paginate(body){\n";
    size_t swept = 0;
    for (size_t row = 0; row < COUNT(rows); ++row)
    {
        const char *const from = strchr(rows[row].text, '<');
        const char *const to = strchr(rows[row].text, '>');
        char source[256];
        char wanted[256];
        const int length = snprintf(source, sizeof(source), "%s%.*s%.*s%s\n}\n", head,
                                    (int)(from - rows[row].text), rows[row].text,
                                    (int)(to - from - 1), from + 1, to + 1);
        const int after = snprintf(wanted, sizeof(wanted), "%s%s\n}\n", head, rows[row].wanted);
        const size_t start = sizeof(head) - 1 + (size_t)(from - rows[row].text);
        const size_t end = start + (size_t)(to - from - 1);
        fixture f;
        CHECK(length > 0 && after > 0 && build_fixture(&f, source, (size_t)length));
        size_t attempts = 0;
        for (size_t fail = 0; fail <= attempts; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            litryn_general_edit *plan = NULL;
            size_t joins[2];
            const litryn_general_empty empty = {
                .at = start, .end = end, .own = true, .backward = true, .call = SIZE_MAX};
            const litryn_result r =
                rows[row].empty
                    ? litryn_general_edit_empty_plan(test_allocator_make(&state), f.source, 1,
                                                     f.syntax, &empty, rows[row].ending, joins,
                                                     &plan)
                    : litryn_general_edit_plan(test_allocator_make(&state), f.source, 1, f.syntax,
                                               start, end, rows[row].typed,
                                               rows[row].typed ? strlen(rows[row].typed) : 0,
                                               rows[row].kind, NULL, rows[row].ending, &plan);
            if (fail)
            {
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !plan);
            }
            else
            {
                CHECK(r == LITRYN_OK && plan);
                attempts = state.attempts;
                CHECK(attempts);
                fixture edited;
                CHECK(build_fixture(&edited, source, (size_t)length));
                const litryn_source_edit *planned;
                size_t count;
                CHECK(litryn_general_edit_batch(plan, f.source, &planned, &count) == LITRYN_OK);
                CHECK(litryn_source_apply(edited.source, 1, planned, count) == LITRYN_OK);
                if (!source_is(edited.source, wanted, (size_t)after))
                {
                    fprintf(stderr, "general edit %zu wanted %s\n", row, wanted);
                    return false;
                }
                destroy_fixture(&edited);
            }
            litryn_general_edit_destroy(plan);
            CHECK(allocator_balanced(&state) && litryn_source_revision(f.source) == 1 &&
                  source_is(f.source, source, (size_t)length));
        }
        swept += attempts;
        destroy_fixture(&f);
    }
    printf("General edits: %zu allocations, each failing once, leave no plan\n", swept);
    return true;
}

/* Where a command written round a whole paragraph opens and closes, `~` round the paragraph's text
 * or the block's call and then round that place, and the text of another paragraph right before it
 * or after it. */
static bool paragraph_places(void)
{
    static const struct
    {
        const char *text, *place; /* `place` NULL where nothing can be written round it. */
        const char *beside;       /* Of a block: where another paragraph's text is, or `alone`. */
    } cases[] = {
        {"~Alpha beta.~", "~Alpha beta.~", ""},
        {"~Alpha beta.~\n\nNext.", "~Alpha beta.~\n\nNext.", ""},
        {"One.\r\n\r\n~Alpha\r\nbeta.~  \r\n\r\nNext.",
         "One.\r\n\r\n~Alpha\r\nbeta.~  \r\n\r\nNext.", ""},
        /* The inline commands its text starts and ends in stand within, and what is beside them. */
        {"\\strong{~Alpha} \\emph{beta.~}", "~\\strong{Alpha} \\emph{beta.}~", ""},
        {"\\color(red){\\emph{~Alpha beta.~}}", "~\\color(red){\\emph{Alpha beta.}}~", ""},
        {"\\footnote{Mark.}~Alpha beta.~", "~\\footnote{Mark.}Alpha beta.~", ""},
        {"\\verb{~Alpha~} beta.", "~\\verb{Alpha} beta.~", ""},
        {"[[~Alpha]] beta.~", "~[[Alpha]] beta.~", ""},
        /* Comments and indentation at its edges stay outside, a comment inside it within. */
        {"\n-- lead\n  ~Alpha~\n-- middle\n  beta.\n-- last\n",
         "\n-- lead\n  ~Alpha\n-- middle\n  beta.~\n-- last\n", ""},
        {"\\emph{\n-- lead\n~Alpha~}", "~\\emph{\n-- lead\nAlpha}~", ""},
        /* What takes no room before its text stands outside, after it within. */
        {"\\rectangle(anchor: free, width: 1in, height: 1in)\n~Alpha~",
         "\\rectangle(anchor: free, width: 1in, height: 1in)\n~Alpha~", ""},
        {"~Alpha~\n\\rectangle(anchor: outside, width: 1in, height: 1in)",
         "~Alpha\n\\rectangle(anchor: outside, width: 1in, height: 1in)~", ""},
        /* A block ends the paragraph beside it, with no blank line. */
        {"\\heading{One}\n~Alpha~", "\\heading{One}\n~Alpha~", ""},
        {"\\heading{One} ~Alpha beta.~\\quote{Two}", "\\heading{One} ~Alpha beta.~\\quote{Two}",
         ""},
        {"~Alpha~\n\\list{\n  \\item{One}\n}\nbeta.", "~Alpha~\n\\list{\n  \\item{One}\n}\nbeta.",
         ""},
        {"\\contents ~Alpha~", "\\contents ~Alpha~", ""},
        /* So does the body that holds it, and a cell's bar. */
        {"\\list{\n  \\item{~Alpha~}\n}", "\\list{\n  \\item{~Alpha~}\n}", ""},
        {"\\quote{One.\n\n\\emph{~Alpha~}}", "\\quote{One.\n\n~\\emph{Alpha}~}", ""},
        {"\\table{\\row{One | ~Alpha~ | Two}}", "\\table{\\row{One | ~Alpha~ | Two}}", ""},
        {"\\footnote{~Alpha~} beta.", "\\footnote{~Alpha~} beta.", ""},
        /* A block is one by itself, the text beside it another's. */
        {"~\\heading{Alpha}~", "~\\heading{Alpha}~", "alone"},
        {"~\\heading{Alpha}~\nbeta.", "~\\heading{Alpha}~\nbeta.", "after"},
        {"One ~\\heading{Alpha}~ beta.", "One ~\\heading{Alpha}~ beta.", "before after"},
        {"One\n-- note\n~\\block{Alpha}~\n-- note\n\nbeta.",
         "One\n-- note\n~\\block{Alpha}~\n-- note\n\nbeta.", "before"},
        {"\\heading{One}~\\quote{Alpha}~\\contents\nbeta.",
         "\\heading{One}~\\quote{Alpha}~\\contents\nbeta.", ""},
        {"\\rectangle(anchor: free, width: 1in, height: 1in)\n~\\heading{Alpha}~",
         "\\rectangle(anchor: free, width: 1in, height: 1in)\n~\\heading{Alpha}~", "alone"},
        {"-- note\n\n~\\heading{Alpha}~", "-- note\n\n~\\heading{Alpha}~", ""},
        {"\\list{\n  \\item{~\\quote{Alpha}~}\n}", "\\list{\n  \\item{~\\quote{Alpha}~}\n}",
         "alone"},
        /* A page's header and footer start their own bodies, including each page key. */
        {"\\page(p, header: {One ~word~}, footer: {Two}){}",
         "\\page(p, header: {~One word~}, footer: {Two}){}", ""},
        {"\\page(p, footer: (left: {One}, rest: {Other ~words~})){}",
         "\\page(p, footer: (left: {One}, rest: {~Other words~})){}", ""},
        {"\\page(p, header: {~One}, footer: {Two~}){}", NULL, ""},
        {"\\page(p, footer: (left: {~One}, rest: {Two~})){}", NULL, ""},
        {"\\page(p, header: {~One}){}\n\nTwo~", NULL, ""},
        /* Nothing is written in literal text, nor round words a command holds with others. */
        {"\\verbatim{one ~Alpha~}", NULL, ""},
        {"\\emph{one ~Alpha} beta.~", NULL, ""},
        {"\\emph{one ~Alpha~ two} beta.", NULL, ""},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        static const char head[] = "\\paginate(body){\n", tail[] = "\n}\n";
        char source[512], expected[512], actual[512];
        size_t at[2] = {0}, marks = 0;
        size_t n = (size_t)snprintf(source, sizeof(source), "%s", head);
        for (const char *b = cases[i].text; *b; ++b)
        {
            if (*b == '~')
            {
                CHECK(marks < 2);
                at[marks++] = n;
            }
            else
            {
                source[n++] = *b;
            }
        }
        n += (size_t)snprintf(source + n, sizeof(source) - n, "%s", tail);
        CHECK(marks == 2);
        fixture f;
        CHECK(build_fixture(&f, source, n));
        litryn_general_paragraph place;
        CHECK(litryn_general_edit_paragraph(f.source, 1, f.syntax, at[0], at[1], &place) ==
              LITRYN_OK);
        if (cases[i].place)
        {
            CHECK(place.start != SIZE_MAX && place.end >= place.start && place.end <= n);
            snprintf(expected, sizeof(expected), "%s%s%s", head, cases[i].place, tail);
            snprintf(actual, sizeof(actual), "%.*s~%.*s~%s", (int)place.start, source,
                     (int)(place.end - place.start), source + place.start, source + place.end);
            const char *const beside = place.alone                          ? "alone"
                                       : place.beside[0] && place.beside[1] ? "before after"
                                       : place.beside[0]                    ? "before"
                                       : place.beside[1]                    ? "after"
                                                                            : "";
            const bool same = !strcmp(actual, expected) && !strcmp(beside, cases[i].beside);
            if (!same)
            {
                fprintf(stderr, "paragraph place %zu, beside `%s`\n%s", i, beside, actual);
            }
            CHECK(same);
        }
        else
        {
            CHECK(place.start == SIZE_MAX && place.end == SIZE_MAX);
        }
        CHECK(litryn_general_edit_paragraph(f.source, 1, f.syntax, at[1], at[0], &place) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              litryn_general_edit_paragraph(f.source, 1, f.syntax, at[0], n + 1, &place) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
        destroy_fixture(&f);
    }
    return true;
}

#include "test_blankline.h"

/* Parting a paragraph written on one line, however long, keeps the line's indentation and reads
 * back to it by pieces of the source: a thousand bytes to a read, not one. In a mark the text
 * before the break is read once more, for a line end by which its brace would go on a line of its
 * own. */
static bool long_line_parted(void)
{
    static const struct
    {
        const char *open, *shut, *insert;
    } forms[] = {{"\\paginate(s){\n  ", ".\n}\n", "\n\n  "},
                 {"\\paginate(s){\n  \\strong{", ".}\n}\n", "}\n\n  \\strong{"}};

    enum
    {
        SHORT = 1000,
        LONG = 100000,
        ROOM = 64 /* For what stands round the text. */
    };

    char *text = malloc(LONG + ROOM);
    CHECK(text);
    for (size_t form = 0; form < sizeof(forms) / sizeof(*forms); ++form)
    {
        const char *const insert = forms[form].insert;
        const size_t from = strlen(forms[form].open);
        const size_t shut = strlen(forms[form].shut);
        size_t reads[2];
        for (size_t k = 0; k < 2; ++k)
        {
            const size_t length = k ? LONG : SHORT;
            memcpy(text, forms[form].open, from);
            for (size_t i = 0; i < length; ++i)
            {
                text[from + i] = i % 8 == 7 ? ' ' : 'a';
            }
            memcpy(text + from + length, forms[form].shut, shut);
            fixture f;
            CHECK(build_fixture(&f, text, from + length + shut));
            const size_t at = from + length / 2 + 2; /* In a word. */
            reads[k] = litryn_source_measure(f.source).activity.read_leaf_visits;
            litryn_general_edit *plan = NULL;
            CHECK(litryn_general_edit_plan(litryn_allocator_system(), f.source,
                                           litryn_source_revision(f.source), f.syntax, at, at, NULL,
                                           0, LITRYN_GENERAL_EDIT_SPLIT, NULL,
                                           LITRYN_AUTHORED_EDIT_LINE_LF, &plan) == LITRYN_OK &&
                  plan);
            reads[k] = litryn_source_measure(f.source).activity.read_leaf_visits - reads[k];
            const litryn_source_edit *edits;
            size_t count;
            CHECK(litryn_general_edit_batch(plan, f.source, &edits, &count) == LITRYN_OK &&
                  count == 1 && edits->start == at && !edits->delete_length &&
                  edits->insert_length == strlen(insert) &&
                  !memcmp(edits->insert, insert, strlen(insert)));
            litryn_general_edit_destroy(plan);
            destroy_fixture(&f);
        }
        if (reads[1] > reads[0] + (form + 1) * LONG / 1000)
        {
            fprintf(stderr, "a break in %d bytes of a line reads the source %zu times, in %d %zu\n",
                    LONG, reads[1], SHORT, reads[0]);
            CHECK(false);
        }
    }
    free(text);
    return true;
}

/* What takes no room right beside a caret, `|`, in the inline commands round it: between `<` and
 * `>`, and the sides at which nothing else stands before the outermost's end. */
static bool roomless_places(void)
{
#define FREE "\\rectangle(anchor: free, width: 1in, height: 1in)"

    static const struct
    {
        const char *text, *place;
        bool out[2];
    } cases[] = {
        {"One |two.", "One <>two.", {true, true}},
        {"\\strong{One |two.}", "\\strong{One <>two.}", {false, false}},
        {"\\strong{|One.}", "<\\strong{>One.}", {true, false}},
        {"\\strong{One.|}", "\\strong{One.<}>", {false, true}},
        {"\\strong{|}", "<\\strong{}>", {true, true}},
        {"\\verb{|a} b", "<\\verb{>a} b", {true, false}},
        /* One beside the caret, others past words. */
        {"\\strong{" FREE " A " FREE " |b " FREE " c}",
         "\\strong{" FREE " A <" FREE " >b " FREE " c}",
         {false, false}},
        /* Out of one command to the words of the next, past a comment. */
        {"\\emph{A \\strong{|" FREE "\n-- A note.\n" FREE " b}}",
         "\\emph{A <\\strong{" FREE "\n-- A note.\n" FREE "> b}}",
         {false, false}},
        {"\\emph{\\strong{a|} " FREE "}", "\\emph{\\strong{a<} " FREE "}>", {false, true}},
        {"One \\format(size: 9pt){\n" FREE "\n|two.}",
         "One <\\format(size: 9pt){\n" FREE "\n>two.}",
         {true, false}},
        /* What takes room there. */
        {"\\strong{\\rectangle(width: 1in, height: 1in)|\\emph{b}}",
         "\\strong{\\rectangle(width: 1in, height: 1in)<>\\emph{b}}",
         {false, false}},
    };

#undef FREE
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        static const char head[] = "\\paginate(body){\n";
        char source[512], expected[512], actual[512];
        size_t beside[2];
        bool out[2];
        const char *const caret = strchr(cases[i].text, '|');
        const size_t at = sizeof(head) - 1 + (size_t)(caret - cases[i].text);
        const size_t n = (size_t)snprintf(source, sizeof(source), "%s%.*s%s\n}\n", head,
                                          (int)(caret - cases[i].text), cases[i].text, caret + 1);
        snprintf(expected, sizeof(expected), "%s%s\n}\n", head, cases[i].place);
        fixture f;
        CHECK(build_fixture(&f, source, n));
        CHECK(litryn_general_edit_roomless(f.source, 1, f.syntax, at, beside, out) == LITRYN_OK);
        CHECK(beside[0] <= at && at <= beside[1] && beside[1] <= n);
        snprintf(actual, sizeof(actual), "%.*s<%.*s>%s", (int)beside[0], source,
                 (int)(beside[1] - beside[0]), source + beside[0], source + beside[1]);
        if (strcmp(actual, expected) || out[0] != cases[i].out[0] || out[1] != cases[i].out[1])
        {
            fprintf(stderr, "what takes no room %zu, out %d %d\n%s", i, out[0], out[1], actual);
            CHECK(false);
        }
        CHECK(litryn_general_edit_roomless(f.source, 1, f.syntax, n + 1, beside, out) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        destroy_fixture(&f);
    }
    return true;
}

static bool generated_planner_tests(void)
{
    const char *source = "Hello\n\\strong{ world}";
    fixture f;
    CHECK(build_fixture(&f, source, strlen(source)));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 0, &text));
    /* The Text includes its line ending. Its envelope cannot reach the
     * neighbour's command. The session checks where the shared space puts
     * the two actual caret stops. */
    const text_probe request = insertion(&f, text, 7, "X", 1);
    litryn_authored_content_scope root;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_selection envelope;
    CHECK(test_root_scope(&request.owner, &root) == LITRYN_OK &&
          litryn_authored_content_text_query(&request.owner, root, &envelope, &capability, NULL) ==
              LITRYN_OK &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE && envelope.start == 0 &&
          envelope.length == 6);
    CHECK(expect_refusal(&request));
    CHECK(litryn_source_revision(f.source) == 1 && source_is(f.source, source, strlen(source)));
    destroy_fixture(&f);

    printf("Generated literal plans\n");
    CHECK(space_continuation_plans() && space_continuation_fragmented() &&
          space_continuation_work() && space_continuation_failures());
    CHECK(generated_literal_plans());
    CHECK(generated_punctuation_policy());
    CHECK(generated_construct_neighbors());
    CHECK(generated_refusals());
    CHECK(generated_plan_lifetime_and_compaction());
    CHECK(generated_fragmented_source());
    CHECK(generated_flat_backend_plan());
    CHECK(generated_fixed_seed_literals());
    CHECK(horizontal_space_plans());
    CHECK(blankline_syntax());
    CHECK(joined_paragraph_ends());
    CHECK(general_edit_failures() && paragraph_places() && long_line_parted() && roomless_places());
    CHECK(generated_space_boundaries());
    CHECK(explicit_space_detached_plan());
    CHECK(generated_detached_plan_lifetime());
    CHECK(generated_failure_atomicity());
    return true;
}

#include "test_edit_finalization.h"

static bool retained_comment_locality(void)
{
    /* Steps past the first child read needed to find the last paragraph.
     * With two paragraphs the first probe reaches it. With three it takes
     * one more step, then one more at seven. */
    static const struct
    {
        size_t owners, extra;
    } bounds[] = {{0, 0}, {1, 0}, {2, 1}, {5, 1}, {6, 2}, {100, 5}, {1000, 8}};

    const size_t widths[] = {1, 100, 1000};
    for (size_t w = 0; w < COUNT(widths); ++w)
    {
        litryn_authored_edit_measurement first = {0};
        size_t allocations = 0;
        for (size_t n = 0; n < COUNT(bounds); ++n)
        {
            char source[12000];
            size_t at = 0;
            for (size_t i = 0; i < bounds[n].owners; ++i)
            {
                memcpy(source + at, "Other.\n\n", 8);
                at += 8;
            }
            memcpy(source + at, "a\\space\n-- [", 12);
            at += 12;
            memset(source + at, 'n', widths[w]);
            at += widths[w];
            memcpy(source + at, "]\nword", 6);
            const size_t start = at + 2;
            at += 6;
            fixture f;
            CHECK(build_fixture(&f, source, at));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, start, &text));
            const text_probe request = insertion(&f, text, start, "X", 1);
            litryn_general_edit *plan = NULL;
            litryn_authored_edit_measurement work;
            test_allocator_state counted = {0};
            CHECK(probe_plan(test_allocator_make(&counted), &request, &plan, &work) == LITRYN_OK &&
                  plan);
            if (!n)
            {
                first = work;
                allocations = counted.attempts;
            }
            CHECK(work.source_bytes_copied == first.source_bytes_copied &&
                  work.context_bytes_inspected == first.context_bytes_inspected &&
                  counted.attempts == allocations);
            CHECK(work.authored_records_inspected ==
                  first.authored_records_inspected + bounds[n].extra);
            printf("retained-comment owners=%zu comment=%zu copied=%zu inspected=%zu "
                   "allocations=%zu syntax=%zu\n",
                   bounds[n].owners, widths[w], work.source_bytes_copied,
                   work.context_bytes_inspected, counted.attempts, work.syntax_records_inspected);
            litryn_general_edit_destroy(plan);
            CHECK(allocator_balanced(&counted));
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool retained_comment_command_edit(void)
{
    const char *atoms[] = {"space", "newline", "space()"};
    const char *comments[] = {"\n-- [note]\n", "\n-- =[note]]]=\n", "\n-- ==[note]==\n",
                              "\n-- note\n",   "\r\n-- note\r\n",   "\r-- note\r"};
    for (size_t atom = 0; atom < COUNT(atoms); ++atom)
        for (size_t comment = 0; comment < COUNT(comments); ++comment)
            for (size_t storage = 0; storage < 3; ++storage)
            {
                char before[96];
                char after[96];
                snprintf(before, sizeof(before), "a\\%s%sword", atoms[atom], comments[comment]);
                snprintf(after, sizeof(after), "a\\%s%sXword", atoms[atom], comments[comment]);
                const size_t start = strlen(before) - 4;
                fixture f;
                CHECK(boundary_fixture(&f, before, strlen(before), storage));
                litryn_authored_handle text;
                CHECK(find_text_at(&f, start, &text));
                const text_probe request = insertion(&f, text, start, "X", 1);
                litryn_general_edit *plan = NULL;
                if (!expect_plan(&request, start, 0, (bytes)B("X"), start + 1,
                                 LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan))
                {
                    fprintf(stderr, "retained comment atom=%zu comment=%zu storage=%zu\n", atom,
                            comment, storage);
                    return false;
                }
                if (atom == 0 && comment == 0 && storage == 1)
                {
                    test_allocator_state counter = {0};
                    litryn_general_edit *probe = NULL;
                    CHECK(probe_plan(test_allocator_make(&counter), &request, &probe, NULL) ==
                              LITRYN_OK &&
                          probe);
                    litryn_general_edit_destroy(probe);
                    CHECK(allocator_balanced(&counter));
                    for (size_t fail = 1; fail <= counter.attempts; ++fail)
                    {
                        test_allocator_state failure = {.fail_on_attempt = fail};
                        probe = (void *)(uintptr_t)1;
                        CHECK(probe_plan(test_allocator_make(&failure), &request, &probe, NULL) ==
                                  LITRYN_ERROR_OUT_OF_MEMORY &&
                              !probe && allocator_balanced(&failure));
                        failure.fail_on_attempt = 0;
                        CHECK(probe_plan(test_allocator_make(&failure), &request, &probe, NULL) ==
                                  LITRYN_OK &&
                              probe);
                        litryn_general_edit_destroy(probe);
                        CHECK(allocator_balanced(&failure));
                    }
                }
                CHECK(litryn_source_compact(f.source, request.owner.expected_revision) ==
                      LITRYN_OK);
                CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
                litryn_general_edit *stale = (void *)(uintptr_t)1;
                CHECK(probe_plan(litryn_allocator_system(), &request, &stale, NULL) ==
                          LITRYN_ERROR_REVISION_MISMATCH &&
                      stale == (void *)(uintptr_t)1);
                litryn_general_edit_destroy(plan);
                destroy_fixture(&f);
            }
    return true;
}

/* A native heading body is ordinary authored text: typing inserts exact bytes
 * inside the braces and full/incremental lowering agree afterwards. */
static bool heading_body_edits(void)
{
    const char *sources[] = {
        "\\heading(level: 1){Title}\n\nBody\n",
        "Lead\n\\heading(x, level: 2){Title}\nBody\n",
        "See \\link(\"https://a.b\"){Title} now.\n",
        "See \\link(x){Title} and \\ref(x) now.\n",
        "\\list{\\item{Title}\\item{Other}}\n",
        "\\list(kind: numbered){\n\\item{One}\n\\item{Title}\n}\n",
        "\\list{\\item{A\n\\list{\\item{Title}}}}\n",
        ("\\figure{\\group(width: 1in, height: 1in, fit: contain){\\image(\"r.png\")}"
         "\\caption{Title}}\n"),
        "\\figure{\\caption{Title}\n\\group(width: 1in, height: 1in){\\art}}\n"};
    for (size_t i = 0; i < COUNT(sources); ++i)
    {
        const char *source = sources[i];
        const size_t start = (size_t)(strstr(source, "Title") - source);
        for (size_t storage = 0; storage < 3; ++storage)
        {
            fixture f;
            CHECK(boundary_fixture(&f, source, strlen(source), storage));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, start, &text));
            const text_probe request = insertion(&f, text, start, "Z", 1);
            litryn_general_edit *plan = NULL;
            CHECK(expect_plan(&request, start, 0, (bytes)B("Z"), start + 1,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            char after[128];
            CHECK(snprintf(after, sizeof(after), "%.*sZ%s", (int)start, source, source + start) >
                  0);
            CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
            litryn_general_edit_destroy(plan);
            destroy_fixture(&f);
        }
    }
    return true;
}

/* Prose written as a literal group is planned opened (src/prose_group.h): typing inside one as it
 * stands, or at either edge, has no plan. */
static bool literal_body_edits(void)
{
    const char *sources[] = {"\\format(font-size: 14pt)[[Title]]\n",
                             "Lead \\strong[=[Title]=] tail\n"};
    for (size_t i = 0; i < COUNT(sources); ++i)
    {
        const char *source = sources[i];
        const size_t start = (size_t)(strstr(source, "Title") - source);
        const size_t offsets[] = {start, start + 2, start + 5};
        for (size_t o = 0; o < COUNT(offsets); ++o)
        {
            fixture f;
            CHECK(boundary_fixture(&f, source, strlen(source), o % 3));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, start, &text));
            const text_probe request = insertion(&f, text, offsets[o], "]", 1);
            CHECK(expect_refusal(&request));
            destroy_fixture(&f);
        }
        /* Prose beside a literal input in the same paragraph stays editable. */
        if (source[0] == 'L')
        {
            fixture f;
            CHECK(boundary_fixture(&f, source, strlen(source), 0));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 1, &text));
            const text_probe request = insertion(&f, text, 1, "Z", 1);
            litryn_general_edit *plan = NULL;
            CHECK(expect_plan(&request, 1, 0, (bytes)B("Z"), 2, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              &plan));
            litryn_general_edit_destroy(plan);
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool content_attachment_edit_boundaries(void)
{
    /* The bracket that would become a command body gets an escape. A gap
     * or a command that has its body already leaves the brackets alone. */
    const struct
    {
        const char *source, *payload;
        size_t start;
        const char *written;
    } literal_edges[] = {
        {"a [[b]]", " ", 2, "a \\space\\[[b]]"},
        {"a [=[b]=]", " ", 2, "a \\space\\[=[b]=]"},
        {"a [b]", " ", 2, "a \\space()[b]"},
        {"a\\space[b", "[", 8, "a\\space\\[[b"},
        {"\\strong{a}[b", "[", 11, "\\strong{a}[[b"},
        {"\\strong{a} [b", "[", 12, "\\strong{a} [[b"},
    };

    for (size_t i = 0; i < COUNT(literal_edges); ++i)
    {
        fixture f;
        const char *source = literal_edges[i].source;
        CHECK(boundary_fixture(&f, source, strlen(source), 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, literal_edges[i].start, &text));
        const text_probe request =
            insertion(&f, text, literal_edges[i].start, literal_edges[i].payload, 1);
        litryn_general_edit *plan = NULL;
        CHECK(probe_plan(litryn_allocator_system(), &request, &plan, NULL) == LITRYN_OK);
        const char *written = literal_edges[i].written;
        CHECK(plan && apply_owned_plan(&f, plan, written, strlen(written), NULL));
        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0);
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    /* Only the inner wrapper is removed; the generic owner's inputs survive. */
    fixture f;
    const char before[] = "\\pair{\\strong{A}}{B}";
    CHECK(build_fixture(&f, before, sizeof(before) - 1));
    const patch edits[] = {E(6, 8, ""), E(15, 1, "")};
    CHECK(apply_patch(&f, edits, 2, 0, "\\pair{A}{B}", 11, true, NULL));
    destroy_fixture(&f);
    return true;
}

/* A margin value has its own tables. Its option and page key take no part in
 * the list of commands whose bodies hold each cell. */
static bool margin_cell_boundaries(void)
{
    static const char source[] =
        "\\paginate(text, header: {\\table{\\row{\\cell{AA} | \\cell{BB}}}}, "
        "footer: (first: {\\table{\\row{CC | DD}}})){Body.}";
    fixture f;
    CHECK(build_fixture(&f, source, sizeof(source) - 1));
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        const size_t a = (size_t)(strstr(source, i ? "CC" : "AA") - source);
        const size_t b = (size_t)(strstr(source, i ? "DD" : "BB") - source);
        bool same, crosses;
        CHECK(litryn_authored_same_cell(f.authored, root, a, a + 1, &same) == LITRYN_OK && same);
        CHECK(litryn_authored_cell_boundary(f.authored, root, a + 1, b + 1, &crosses) ==
                  LITRYN_OK &&
              crosses);
        litryn_vector held;
        CHECK(litryn_vector_init(&held, litryn_allocator_system(),
                                 sizeof(litryn_authored_held_body),
                                 _Alignof(litryn_authored_held_body)) == LITRYN_OK);
        CHECK(litryn_authored_held_bodies(f.authored, root, a + 1, &held) == LITRYN_OK &&
              held.length == (i ? 2u : 3u));
        const litryn_authored_held_body *bodies = held.data;
        litryn_authored_handle inner;
        CHECK(litryn_edit_content_at(f.authored, a + 1, &inner) == LITRYN_OK &&
              litryn_authored_handle_equal(inner, bodies[held.length - 1].body));
        litryn_vector_destroy(&held);
    }
    destroy_fixture(&f);
    return true;
}

static bool attached_header_edits(void)
{
    CHECK(heading_body_edits());
    CHECK(literal_body_edits());
    CHECK(content_attachment_edit_boundaries());
    CHECK(margin_cell_boundaries());
    CHECK(retained_comment_locality());
    CHECK(retained_comment_command_edit());
    const char *const payloads[] = {"x", "(", "{", "_", "-", "."};
    /* A sentence's dot leaves the name bare (`a\\newline.`). */
    const char *const inserted[] = {"()x", "()(", "\\{", "_", "()-", "."};
    const char *const bare_atoms[] = {"a\\space", "a\\newline"};
    for (size_t a = 0; a < COUNT(bare_atoms); ++a)
    {
        for (size_t i = 0; i < COUNT(payloads); ++i)
        {
            fixture f;
            const size_t start = strlen(bare_atoms[a]);
            CHECK(boundary_fixture(&f, bare_atoms[a], start, 1));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 0, &text));
            const char word[2] = {' ', payloads[i][0]};
            text_probe request =
                insertion(&f, text, a ? start : 1, a ? payloads[i] : word, a ? 1 : 2);
            request.to = start;
            litryn_general_edit *plan = NULL;
            /* Text typed after a trailing `\\space` continues it: the space becomes a raw one
             * (EDITING "Literal spaces"). */
            char typed[8];
            CHECK(snprintf(typed, sizeof(typed), a == 0 ? " %s" : "%s",
                           a == 0 && i == 2 ? "\\{"
                           : a == 0         ? payloads[i]
                                            : inserted[i]) > 0);
            const size_t at = a == 0 ? 1 : start, count = strlen(typed);
            CHECK(expect_plan(&request, at, start - at, (bytes){typed, count}, at + count,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            char after[32];
            const int length =
                snprintf(after, sizeof(after), "%.*s%s", (int)at, bare_atoms[a], typed);
            CHECK(length > 0 && apply_owned_plan(&f, plan, after, (size_t)length, NULL));
            CHECK(!litryn_syntax_tree_diagnostic_count(f.syntax));
            litryn_general_edit_destroy(plan);
            destroy_fixture(&f);
        }
    }

    /* A letter typed or pasted after a sentence's dot would qualify the name with it
     * (`a\\newline.x`, test_parser's negative control): the name ends before the dot in the same
     * edit, which takes the dot in. A digit, or a space, after the dot leaves the name bare. */
    static const struct
    {
        const char *typed, *insert, *after;
        size_t start, removed;
    } dotted[] = {
        {"x", "().x", "a\\newline().x", 9, 1},
        {"xy", "().xy", "a\\newline().xy", 9, 1},
        {"5", "5", "a\\newline.5", 10, 0},
        {" x", " x", "a\\newline. x", 10, 0},
    };

    for (size_t i = 0; i < COUNT(dotted); ++i)
    {
        fixture f;
        CHECK(boundary_fixture(&f, "a\\newline.", 10, 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const size_t typed = strlen(dotted[i].typed), insert = strlen(dotted[i].insert);
        const text_probe request = insertion(&f, text, 10, dotted[i].typed, typed);
        litryn_general_edit *plan = NULL;
        CHECK(expect_plan(&request, dotted[i].start, dotted[i].removed,
                          (bytes){dotted[i].insert, insert}, dotted[i].start + insert,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, dotted[i].after, strlen(dotted[i].after), NULL));
        CHECK(!litryn_syntax_tree_diagnostic_count(f.syntax));
        litryn_general_edit_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

/* An atom the planners write ends its name with LITRYN_EDIT_NAME_END only where what follows
 * would continue the name, make it qualified or attach to it, a hyphen always and a dot before a
 * letter (LANGUAGE "Tokens"); before anything else, a sentence's dot included, it is bare. */
#include "test_comment_changes.h"
#include "test_written_atoms.h"

static bool all_tests(void)
{
    CHECK(comment_changes_told_once());
    CHECK(written_atom_name_ends());
    CHECK(attached_header_edits());
    CHECK(edit_finalization_structural());
    CHECK(edit_finalization_bytes());
    CHECK(edit_finalization_variable_batch());
    CHECK(edit_finalization_validation());
    CHECK(edit_finalization_typed_word());
    CHECK(primary_cases());
    CHECK(shared_variants());
    CHECK(counterexamples());
    CHECK(inline_probes());
    CHECK(generated_planner_tests());
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--command-headers") == 0)
    {
        return attached_header_edits() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (argc == 2 && strcmp(argv[1], "--space-continuation") == 0)
        return space_continuation_plans() && space_continuation_fragmented() &&
                       space_continuation_work() && space_continuation_failures()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--blankline") == 0)
    {
        return blankline_syntax() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--generated-space-boundaries") == 0)
    {
        return generated_space_boundaries() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--negative-control") == 0)
    {
        /* The real expected-tree matcher must reject a wrong fragment origin. */
        fixture f;
        if (!build_fixture(&f, "text\n", 5))
        {
            return EXIT_FAILURE;
        }
        const tree_expect wrong = TREE(1, P(1), T(1, 4));
        const bool matched = expected_tree(&f, &wrong, 0);
        destroy_fixture(&f);
        return matched ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc != 1)
    {
        return EXIT_FAILURE;
    }
    return all_tests() ? EXIT_SUCCESS : EXIT_FAILURE;
}
