#include "authored_check.h"
/* Hand-authored source patches, not a production command planner.
 * Every range below addresses body bytes; the explicit variant adds a fixed
 * source prefix. Expected semantic trees are specified independently of lowering. */
#include "authored_edit.h"
#include "authored_profile.h"
#include "authored_update.h"
#include "edit_general.h"
#include "source_internal.h"
#include "test.h"
#include "test_inline_format.h"
#include "test_profile_check.h"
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

static bool find_paragraph_at_origin(const fixture *f, size_t start, size_t length,
                                     litryn_authored_handle *out)
{
    for (litryn_authored_handle node = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &node);)
    {
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f->authored, node, &info) == LITRYN_OK);
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH &&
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

static bool explicit_profile_candidates(void)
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

typedef struct profile_count_probe
{
    const char *id;
    bytes source;
    size_t styles;
    size_t authored_paragraphs;
    size_t strong;
    size_t emphasis;
    size_t diagnostics;
} profile_count_probe;

static bool current_profile_counts(void)
{
    const profile_count_probe cases[] = {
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

static bool current_profile_boundary_shapes(void)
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

static bool profile_representation_witnesses(void)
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

static bool profile_probes(void)
{
    printf("Current inline/empty profile probes\n");
    CHECK(current_profile_counts());
    CHECK(current_style_topology());
    CHECK(current_style_body_shapes());
    CHECK(current_profile_boundary_shapes());
    CHECK(profile_representation_witnesses());
    return true;
}

static bool empty_enter_probes(void)
{
    printf("E26 empty block and Enter profile probes\n");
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
    CHECK(explicit_profile_candidates());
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

static bool find_kind(const fixture *f, litryn_authored_kind kind, litryn_authored_handle *out)
{
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &handle);)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(f->authored, handle, &info) == LITRYN_OK &&
            info.kind == kind)
        {
            *out = handle;
            return true;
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

static litryn_authored_text_edit_request planner_request(
    const fixture *f, litryn_authored_edit_target_kind kind, litryn_authored_handle target,
    size_t start, size_t length, litryn_authored_edit_affinity start_affinity,
    litryn_authored_edit_affinity end_affinity, const void *replacement, size_t replacement_length)
{
    const litryn_authored_edit_selection selected = {start, length, start_affinity, end_affinity};
    const litryn_authored_text_edit_request request = {f->source,
                                                       f->syntax,
                                                       f->authored,
                                                       {SOURCE_ID},
                                                       litryn_source_revision(f->source),
                                                       litryn_source_length(f->source),
                                                       kind,
                                                       target,
                                                       selected,
                                                       replacement,
                                                       replacement_length,
                                                       LITRYN_AUTHORED_EDIT_LINE_LF,
                                                       NULL,
                                                       {0}};
    return request;
}

static bool apply_owned_plan(fixture *f, const litryn_authored_text_edit_plan *plan,
                             const char *expected, size_t expected_length,
                             litryn_authored_update_reason *out_reason)
{
    const litryn_u64 old_revision = litryn_source_revision(f->source);
    const size_t old_length = litryn_source_length(f->source);
    const litryn_authored_edit_disposition disposition =
        litryn_authored_text_edit_plan_edit_count(plan) != 0 ? LITRYN_AUTHORED_EDIT_PREPARED
                                                             : LITRYN_AUTHORED_EDIT_NOOP;
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f->source, &changed) == LITRYN_OK);
    CHECK(changed == (disposition == LITRYN_AUTHORED_EDIT_PREPARED));
    if (!changed)
    {
        CHECK(litryn_source_revision(f->source) == old_revision);
        return oracle_equal(f, expected, expected_length);
    }
    litryn_text_transition transition;
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement measurement;
    litryn_text_change changes[64];
    CHECK(test_plan_transition(plan, old_revision, old_length, changes, 64, &transition) ==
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

static bool expect_unsupported(const litryn_authored_text_edit_request *request,
                               litryn_authored_edit_capability expected);

static bool expect_plan(const litryn_authored_text_edit_request *request, size_t expected_start,
                        size_t expected_removed, bytes expected_insert, size_t expected_caret,
                        litryn_authored_edit_affinity expected_affinity,
                        litryn_authored_text_edit_plan **out_plan)
{
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    litryn_authored_edit_measurement measurement;
    CHECK(test_text_plan_create(litryn_allocator_system(), request, &plan, &disposition,
                                &capability, &measurement) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 1);
    litryn_source_edit edit;
    CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK);
    if (edit.start != expected_start || edit.insert_length != expected_insert.length)
        fprintf(stderr, "plan at %zu removing %zu inserts [%.*s]; expected at %zu [%.*s]\n",
                edit.start, edit.delete_length, (int)edit.insert_length, (const char *)edit.insert,
                expected_start, (int)expected_insert.length, (const char *)expected_insert.data);
    CHECK(edit.start == expected_start && edit.delete_length == expected_removed &&
          edit.insert_length == expected_insert.length &&
          (edit.insert_length == 0 ||
           memcmp(edit.insert, expected_insert.data, edit.insert_length) == 0));
    size_t footprint_start;
    size_t footprint_length;
    CHECK(litryn_authored_text_edit_plan_footprint(plan, &footprint_start, &footprint_length) ==
          LITRYN_OK);
    CHECK(footprint_start == expected_start && footprint_length == expected_removed);
    litryn_authored_edit_caret caret;
    CHECK(test_plan_caret(plan, &caret) == LITRYN_OK);
    CHECK(caret.source_id.value == SOURCE_ID && caret.revision == request->expected_revision + 1 &&
          caret.position == expected_caret && caret.affinity == expected_affinity);
    CHECK(measurement.emitted_edit_count == 1 &&
          measurement.emitted_insert_bytes == expected_insert.length &&
          measurement.replacement_bytes_inspected == request->replacement_length &&
          measurement.allocation_calls != 0);
    *out_plan = plan;
    return true;
}

static bool body_paragraph(const fixture *f, size_t index, litryn_authored_handle *out)
{
    litryn_authored_handle body;
    litryn_authored_node_info info;
    CHECK(find_body(f, &body));
    CHECK(litryn_authored_result_node(f->authored, body, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        CHECK(litryn_authored_result_child(f->authored, body, i, &child) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f->authored, child, &child_info) == LITRYN_OK);
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH && index-- == 0)
        {
            *out = child;
            return true;
        }
    }
    return false;
}

static bool expect_structural_plan(
    litryn_authored_text_edit_plan *plan, litryn_authored_edit_disposition disposition,
    litryn_authored_edit_capability capability, litryn_authored_edit_measurement measurement,
    litryn_u64 expected_revision, size_t expected_start, size_t expected_removed,
    bytes expected_insert, size_t expected_caret, litryn_authored_edit_affinity expected_affinity)
{
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 1);
    litryn_source_edit edit;
    CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK);
    CHECK(edit.start == expected_start && edit.delete_length == expected_removed &&
          edit.insert_length == expected_insert.length &&
          (edit.insert_length == 0 ||
           memcmp(edit.insert, expected_insert.data, edit.insert_length) == 0));
    size_t footprint_start;
    size_t footprint_length;
    CHECK(litryn_authored_text_edit_plan_footprint(plan, &footprint_start, &footprint_length) ==
          LITRYN_OK);
    CHECK(footprint_start == expected_start && footprint_length == expected_removed);
    litryn_authored_edit_caret caret;
    CHECK(test_plan_caret(plan, &caret) == LITRYN_OK);
    CHECK(caret.source_id.value == SOURCE_ID && caret.revision == expected_revision + 1 &&
          caret.position == expected_caret && caret.affinity == expected_affinity);
    CHECK(measurement.authored_records_inspected != 0 &&
          measurement.syntax_records_inspected != 0 && measurement.emitted_edit_count == 1 &&
          measurement.emitted_insert_bytes == expected_insert.length);
    return true;
}

typedef struct planner_case
{
    bytes before, replacement, after, inserted;
    size_t start, length, edit_start, edit_removed, caret;
    litryn_authored_edit_affinity start_affinity, end_affinity, caret_affinity;
    tree_expect after_tree;
    bool local;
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
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, before, before_length));
        CHECK(find_text_at(&f, base + c->start, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, base + c->start, c->length, c->start_affinity,
            c->end_affinity, c->replacement.data, c->replacement.length);
        CHECK(expect_plan(&request, base + c->edit_start, c->edit_removed, c->inserted,
                          base + c->caret, c->caret_affinity, &plan));
        litryn_authored_update_reason reason = LITRYN_AUTHORED_UPDATE_INITIAL;
        CHECK(apply_owned_plan(&f, plan, after, after_length, &reason));
        CHECK(!c->local || reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        CHECK(expected_tree(&f, &c->after_tree, base));
        litryn_authored_text_edit_plan_destroy(plan);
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
         .edit_start = 5,
         .caret = 11,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 12)),
         .local = true},
        {.before = B("Hello world.\n"),
         .replacement = B("Litryn"),
         .after = B("Hello Litryn.\n"),
         .inserted = B("Litryn"),
         .start = 6,
         .length = 5,
         .edit_start = 6,
         .edit_removed = 5,
         .caret = 12,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 13)),
         .local = true},
        {.before = B("Hello world.\n"),
         .replacement = B(""),
         .after = B("Hello.\n"),
         .inserted = B(""),
         .start = 5,
         .length = 6,
         .edit_start = 5,
         .edit_removed = 6,
         .caret = 5,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .after_tree = TREE(1, P(1), T(0, 6)),
         .local = true},
        {.before = B("a \\* b\n"),
         .replacement = B("{"),
         .after = B("a \\{ b\n"),
         .inserted = B("\\{"),
         .start = 2,
         .length = 2,
         .edit_start = 2,
         .edit_removed = 2,
         .caret = 4,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), TF(3, L(0, 2), X(2, '{'), L(4, 2))),
         .local = true},
        {.before = B("a\\*b\n"),
         .replacement = B("done"),
         .after = B("done\n"),
         .inserted = B("done"),
         .start = 0,
         .length = 4,
         .edit_start = 0,
         .edit_removed = 4,
         .caret = 4,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 4)),
         .local = true},
        {.before = B("one\r\ntwo\n"),
         .replacement = B(" "),
         .after = B("one two\n"),
         .inserted = B(" "),
         .start = 3,
         .length = 2,
         .edit_start = 3,
         .edit_removed = 2,
         .caret = 4,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 7)),
         .local = true},
        {.before = B("one\ntwo\n"),
         .replacement = B(" "),
         .after = B("one two\n"),
         .inserted = B(" "),
         .start = 3,
         .length = 1,
         .edit_start = 3,
         .edit_removed = 1,
         .caret = 4,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 7)),
         .local = true},
        {.before = B("one\rtwo\n"),
         .replacement = B(" "),
         .after = B("one two\n"),
         .inserted = B(" "),
         .start = 3,
         .length = 1,
         .edit_start = 3,
         .edit_removed = 1,
         .caret = 4,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 7)),
         .local = true},
        {.before = B("caf\xc3\xa9!\n\nN\0\xff.\n"),
         .replacement = B("\xc3\xb8"),
         .after = B("caf\xc3\xb8!\n\nN\0\xff.\n"),
         .inserted = B("\xc3\xb8"),
         .start = 3,
         .length = 2,
         .edit_start = 3,
         .edit_removed = 2,
         .caret = 5,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(2, P(1), T(0, 6), P(1), T(8, 4)),
         .local = true},
        {.before = B("a \\emph{b} c\n"),
         .replacement = B("A"),
         .after = B("A \\emph{b} c\n"),
         .inserted = B("A"),
         .start = 0,
         .length = 1,
         .edit_start = 0,
         .edit_removed = 1,
         .caret = 1,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(3), T(0, 2), M(2, 8, 1), T(8, 1), T(10, 2)),
         .local = true},
        {.before = B("ab.\n"),
         .replacement = B("\t"),
         .after = B("a .\n"),
         .inserted = B(" "),
         .start = 1,
         .length = 1,
         .edit_start = 1,
         .edit_removed = 1,
         .caret = 2,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .caret_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .after_tree = TREE(1, P(1), T(0, 3)),
         .local = true}};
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
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, before, sizeof(before) - 1));
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, replacement, sizeof(replacement));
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
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }

    /* Hyphens are written as typed. Text at the root is read as code, where `--` opens a comment
     * anywhere, so there only edits that make no hyphen pair succeed; text bodies, where a pair
     * opens a comment only at a line's start, are covered by test_forward_edit. */
    {
        fixture f;
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, "a.\n", 3));
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "x-y", 3);
        CHECK(expect_plan(&request, 1, 0, (bytes)B("x-y"), 4, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                          &plan));
        CHECK(apply_owned_plan(&f, plan, "ax-y.\n", 6, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    {
        /* An edit making a hyphen pair at the root refuses. */
        fixture f;
        litryn_authored_handle text;
        CHECK(build_fixture(&f, "a-.\n", 4));
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "-", 1);
        CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        destroy_fixture(&f);
    }
    {
        /* A hyphen just after a discretionary hyphen has no spelling in text. */
        fixture f;
        litryn_authored_handle text;
        CHECK(build_fixture(&f, "a\\-b\n", 5));
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 3, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "-", 1);
        CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        destroy_fixture(&f);
    }

    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "a.\n", 3));
    CHECK(find_text_at(&f, 0, &text));
    const char replacement[] = "\\*";
    const litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, replacement, sizeof(replacement) - 1);
    CHECK(expect_plan(&request, 1, 0, (bytes)B("\\\\*"), 4, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    CHECK(apply_owned_plan(&f, plan, "a\\\\*.\n", 6, NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_middle_run_and_construct_neighbors(void)
{
    const planner_case run = {.before = B("a***b\n"),
                              .replacement = B(""),
                              .after = B("***b\n"),
                              .inserted = B(""),
                              .start = 0,
                              .length = 1,
                              .edit_start = 0,
                              .edit_removed = 1,
                              .caret = 0,
                              .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                              .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              .caret_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                              .after_tree = TREE(1, P(1), T(0, 4)),
                              .local = true};
    CHECK(run_planner_case(&run));

    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char before[CAPACITY];
        char after[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t before_length = wrap((bytes)B("a \\cit(x) b\n"), variant != 0, before);
        const size_t after_length = wrap((bytes)B("A \\cit(x) b\n"), variant != 0, after);
        litryn_authored_handle text;
        litryn_authored_handle construct;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, before, before_length));
        CHECK(find_text_at(&f, base, &text));
        CHECK(find_kind_from(&f, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, base, &construct));
        CHECK(has_origin(f.authored, construct, LITRYN_AUTHORED_ORIGIN_WHOLE, base + 2, 7));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, base, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "A", 1);
        CHECK(expect_plan(&request, base, 1, (bytes)B("A"), base + 1,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
        CHECK(find_kind_from(&f, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, base, &construct));
        CHECK(has_origin(f.authored, construct, LITRYN_AUTHORED_ORIGIN_WHOLE, base + 2, 7));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool generated_empty_body(void)
{
    /* Typing into an empty Content is the session's typing into an empty story (the session
     * corpus's source 1060: `{` spelled `\\{`, a run of hyphens spelled so that none opens a
     * comment, a lone space kept as `\\space`). At the root, where the former root planner
     * wrote these, the scoped structure planner refuses a paragraph start in an empty file
     * and after a paragraph at the Content's end (BODY); the session has no caret
     * at either. */
    const struct
    {
        const char *source;
        litryn_authored_edit_target_kind kind;
        size_t position;
        litryn_authored_edit_capability capability;
    } refused[] = {
        {"\n", LITRYN_AUTHORED_EDIT_PARAGRAPH_START, 0, LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY},
        {"\\document\n\n", LITRYN_AUTHORED_EDIT_PARAGRAPH_START, 11,
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY},
    };

    static const char *const typed[] = {"{", "a--b", " ", "x  "};
    for (size_t i = 0; i < COUNT(refused); ++i)
        for (size_t t = 0; t < COUNT(typed); ++t)
        {
            fixture f;
            CHECK(build_fixture(&f, refused[i].source, strlen(refused[i].source)));
            const litryn_authored_text_edit_request request =
                planner_request(&f, refused[i].kind, litryn_authored_handle_null(),
                                refused[i].position, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                LITRYN_AUTHORED_EDIT_BEFORE_NEXT, typed[t], strlen(typed[t]));
            CHECK(expect_unsupported(&request, refused[i].capability));
            CHECK(litryn_source_revision(f.source) == 1);
            destroy_fixture(&f);
        }
    return true;
}

static bool expect_unsupported(const litryn_authored_text_edit_request *request,
                               litryn_authored_edit_capability expected)
{
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(test_text_plan_create(litryn_allocator_system(), request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == expected);
    return true;
}

static bool generated_rejections_and_noops(void)
{
    fixture f;
    litryn_authored_handle text;
    CHECK(build_fixture(&f, "a \\* b\n", 7));
    CHECK(find_text_at(&f, 2, &text));
    litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 3, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "x", 1);
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "\r", 1);
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT));
    const unsigned char invalid_utf8[] = {0xff};
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, invalid_utf8, sizeof(invalid_utf8));
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT));
    const unsigned char nul[] = {0};
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, nul, sizeof(nul));
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 0, 6, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, " ", 1);
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK));
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "caf\xc3\xa9.\n", 7));
    CHECK(find_text_at(&f, 3, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 4, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "x", 1);
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    destroy_fixture(&f);

    /* A backslash escaping nothing is its own problem, standing in for its bytes: text beside it
     * edits as any other (LANGUAGE "Problems and their stand-ins"). */
    CHECK(build_fixture(&f, "a \\9 b\n", 7));
    CHECK(find_text_at(&f, 0, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 0, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "A", 1);
    {
        litryn_authored_text_edit_plan *beside = NULL;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        CHECK(test_text_plan_create(litryn_allocator_system(), &request, &beside, &disposition,
                                    &capability, NULL) == LITRYN_OK &&
              beside && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE);
        litryn_authored_text_edit_plan_destroy(beside);
    }
    destroy_fixture(&f);

    /* A bare group in text (BARE_GROUP) makes its paragraph malformed: neither the text beside
     * it nor its own text is edited visually. */
    /* Text in a bare group (BARE_GROUP) has no admitted owner and refuses; text beside one is
     * edited as beside any other located problem, the group's bytes untouched. */
    CHECK(build_fixture(&f, "\\strong{a {b} c}\n", 17));
    CHECK(find_text_at(&f, 12, &text));
    request = planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 12, 1,
                              LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              "X", 1);
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY));
    CHECK(find_text_at(&f, 8, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 8, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "X", 1);
    {
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                    &capability, NULL) == LITRYN_OK);
        CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        CHECK(apply_owned_plan(&f, plan, "\\strong{X {b} c}\n", 17, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
    }
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "a \\cit(x) b\n", 12));
    CHECK(find_text_at(&f, 0, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 1, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
    /* Intraword commands no longer need a preserved preceding separator. The caret stays after
     * the retained `a` (the session places its caret by its stops). */
    litryn_authored_text_edit_plan *intraword = NULL;
    CHECK(expect_plan(&request, 1, 1, (bytes)B(""), 1, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &intraword));
    CHECK(apply_owned_plan(&f, intraword, "a\\cit(x) b\n", 11, NULL));
    litryn_authored_text_edit_plan_destroy(intraword);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "\\strong{a} b\n", 13));
    CHECK(find_text_at(&f, 10, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 10, 0,
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "x", 1);
    litryn_authored_text_edit_plan *adjacent = NULL;
    CHECK(expect_plan(&request, 10, 0, (bytes)B("x"), 11, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &adjacent));
    CHECK(apply_owned_plan(&f, adjacent, "\\strong{a}x b\n", 14, NULL));
    litryn_authored_text_edit_plan_destroy(adjacent);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "\\strong{a}\n", 11));
    CHECK(find_text_at(&f, 8, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 8, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, " ", 1);
    CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK));
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "text\n", 5));
    CHECK(find_text_at(&f, 0, &text));
    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 0, 4, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "text", 4);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          litryn_authored_text_edit_plan_edit_count(plan) == 0);
    litryn_authored_edit_caret caret;
    CHECK(test_plan_caret(plan, &caret) == LITRYN_OK && caret.revision == 1 &&
          caret.position == 4 && caret.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && !changed &&
          litryn_source_revision(f.source) == 1);
    litryn_authored_text_edit_plan_destroy(plan);

    request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, NULL, 0);
    plan = NULL;
    CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          test_plan_caret(plan, &caret) == LITRYN_OK && caret.position == 2 &&
          caret.affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
    changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && !changed &&
          litryn_source_revision(f.source) == 1);
    litryn_authored_text_edit_plan_destroy(plan);

    request.expected_revision = 0;
    plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
          disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    request.expected_revision = 1;
    request.source_id.value = SOURCE_ID + 1;
    CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    destroy_fixture(&f);
    return true;
}

static bool generated_plan_lifetime_and_compaction(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    char replacement[] = "Litryn";
    CHECK(build_fixture(&f, "Hello world.\n", 13));
    CHECK(find_text_at(&f, 6, &text));
    const litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, replacement, sizeof(replacement) - 1);
    CHECK(expect_plan(&request, 6, 5, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    memset(replacement, 'x', sizeof(replacement) - 1);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "Hello Litryn.\n", 14, NULL));
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_source *wrong = NULL;
    CHECK(litryn_source_create(litryn_allocator_system(), "Hello world.\n", 13, &wrong) ==
          LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_apply(plan, wrong, &changed) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_source_destroy(wrong);
    const patch inverse = E(6, 6, "world");
    CHECK(apply_patch(&f, &inverse, 1, 0, "Hello world.\n", 13, true, NULL));
    CHECK(litryn_source_revision(f.source) == 3);
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_fragmented_source(void)
{
    fixture f = {0};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, "Hello xworld.\n", 14, &f.source) == LITRYN_OK);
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
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(find_text_at(&f, 6, &text));
    const litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "Litryn", 6);
    CHECK(expect_plan(&request, 6, 5, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    CHECK(apply_owned_plan(&f, plan, "Hello Litryn.\n", 14, NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_flat_backend_plan(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "Hello world.\n", 13));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    f.sidecar = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(find_text_at(&f, 6, &text));
    const litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "Litryn", 6);
    CHECK(expect_plan(&request, 6, 5, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    litryn_text_transition transition;
    bool changed = false;
    litryn_text_change changes[4];
    CHECK(test_plan_transition(plan, litryn_source_revision(f.source),
                               litryn_source_length(f.source), changes, 4,
                               &transition) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.syntax, f.source, f.tokens, &transition) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(oracle_equal(&f, "Hello Litryn.\n", 14));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_fixed_seed_literals(void)
{
    static const unsigned char alphabet[] = "abcXYZ09 *$\\{}\\--";
    litryn_u32 state = UINT32_C(0x10b5ed);
    for (size_t iteration = 0; iteration < 32; ++iteration)
    {
        char before[] = "aaXbb.\n";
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
             * readable. This text is at the root, read as code, where a hyphen pair is a
             * comment: such an edit refuses. */
            const bool escaped = value == '\\' || value == '{' || value == '}';
            pair |= value == '-' && i != 0 && replacement[i - 1] == '-';
            if (escaped)
            {
                encoded[encoded_length++] = '\\';
            }
            encoded[encoded_length++] = (char)value;
        }
        if (replacement_length == 1 && replacement[0] == 'X')
        {
            replacement[0] = 'Q';
            encoded[0] = 'Q';
        }
        memcpy(after, "aa", 2);
        memcpy(after + 2, encoded, encoded_length);
        memcpy(after + 2 + encoded_length, "bb.\n", 4);
        const size_t after_length = 6 + encoded_length;

        fixture f;
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, before, sizeof(before) - 1));
        CHECK(find_text_at(&f, 2, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, replacement, replacement_length);
        if (pair)
        {
            CHECK(
                expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
            destroy_fixture(&f);
            continue;
        }
        CHECK(expect_plan(&request, 2, 1, (bytes){encoded, encoded_length}, 2 + encoded_length,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, after, after_length, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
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
    char actual[64];
    CHECK(length <= sizeof(actual) && litryn_source_length(source) == length);
    CHECK(litryn_source_copy(source, litryn_source_revision(source), 0, length, actual) ==
          LITRYN_OK);
    CHECK(memcmp(actual, expected, length) == 0);
    return true;
}

static bool generated_detached_plan_lifetime(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "Hello world.\n", 13));
    CHECK(find_text_at(&f, 6, &text));
    const litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "Litryn", 6);
    CHECK(expect_plan(&request, 6, 5, (bytes)B("Litryn"), 12, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                      &plan));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "Hello Litryn.\n", 14));
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool horizontal_space_plans(void)
{
    for (size_t side = 0; side < 2; ++side)
    {
        fixture f;
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, "test1      test2", 16));
        CHECK(find_text_at(&f, 5, &text));
        const size_t at = side ? 11 : 5;
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, at, 0,
            side ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            side ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT, " ", 1);
        /* Before the spaces the atom ends at one; before `test2` it needs `()`. */
        const bytes written = side ? (bytes)B("\\space()") : (bytes)B("\\space");
        CHECK(expect_plan(&request, at, 0, written, at + written.length,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool explicit_space_detached_plan(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "a\\space()\\space()b", 18));
    CHECK(find_text_at(&f, 9, &text));
    char payload[] = "X";
    const litryn_authored_text_edit_request request = planner_request(
        &f, LITRYN_AUTHORED_EDIT_TEXT, text, 9, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, payload, 1);
    CHECK(
        expect_plan(&request, 9, 0, (bytes)B("X"), 10, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
    payload[0] = 'Y';
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "a\\space()X\\space()b", 19));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool generated_failure_atomicity(void)
{
    fixture f;
    litryn_authored_handle text;
    CHECK(build_fixture(&f, "Hello world.\n", 13));
    CHECK(find_text_at(&f, 6, &text));
    const litryn_authored_text_edit_request request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "Litryn", 6);
    test_allocator_state successful = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    CHECK(test_text_plan_create(test_allocator_make(&successful), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    const size_t planning_attempts = successful.attempts;
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(planning_attempts >= 4 && allocator_balanced(&successful));
    for (size_t ordinal = 1; ordinal <= planning_attempts; ++ordinal)
    {
        test_allocator_state state = {.fail_on_attempt = ordinal};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        disposition = LITRYN_AUTHORED_EDIT_NOOP;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_authored_edit_measurement measurement = {.text_fragments_inspected = SIZE_MAX};
        CHECK(test_text_plan_create(test_allocator_make(&state), &request, &plan, &disposition,
                                    &capability, &measurement) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              measurement.text_fragments_inspected == SIZE_MAX && allocator_balanced(&state));
    }
    destroy_fixture(&f);

    test_allocator_state baseline = {0};
    CHECK(build_fixture_with_allocator(&f, "Hello world.\n", 13, test_allocator_make(&baseline)));
    CHECK(find_text_at(&f, 6, &text));
    const litryn_authored_text_edit_request baseline_request =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "Litryn", 6);
    CHECK(expect_plan(&baseline_request, 6, 5, (bytes)B("Litryn"), 12,
                      LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
    const size_t before_apply = baseline.attempts;
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    const size_t application_attempts = baseline.attempts - before_apply;
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    CHECK(application_attempts != 0 && allocator_balanced(&baseline));

    for (size_t ordinal = 1; ordinal <= application_attempts; ++ordinal)
    {
        test_allocator_state state = {0};
        CHECK(build_fixture_with_allocator(&f, "Hello world.\n", 13, test_allocator_make(&state)));
        CHECK(find_text_at(&f, 6, &text));
        const litryn_authored_text_edit_request retry_request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 6, 5, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "Litryn", 6);
        CHECK(expect_plan(&retry_request, 6, 5, (bytes)B("Litryn"), 12,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        state.fail_on_attempt = state.attempts + ordinal;
        changed = true;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(changed && litryn_source_revision(f.source) == 1 &&
              source_is(f.source, "Hello world.\n", 13));
        state.fail_on_attempt = 0;
        changed = false;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed && litryn_source_revision(f.source) == 2 &&
              source_is(f.source, "Hello Litryn.\n", 14));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
        CHECK(allocator_balanced(&state));
    }
    return true;
}

typedef struct split_plan_case
{
    bytes before, after, inserted;
    size_t selection_start, selection_length;
    size_t edit_start, edit_length, caret;
    litryn_authored_edit_affinity start_affinity, end_affinity;
    litryn_authored_edit_line_ending ending;
    tree_expect after_tree;
} split_plan_case;

/* Enter over a Text's selection, or at its caret, as the session plans it: the structure
 * planner's BREAK over the root Content (test_text_plan.h). */
static litryn_authored_text_edit_request enter_request(const fixture *f,
                                                       litryn_authored_handle text,
                                                       litryn_authored_edit_selection selected,
                                                       litryn_authored_edit_line_ending ending)
{
    const litryn_authored_text_edit_request request = {
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f->source),
        .expected_length = litryn_source_length(f->source),
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .target = text,
        .selection = selected,
        .line_ending = ending};
    return request;
}

static litryn_result enter_plan_create(litryn_allocator allocator,
                                       const litryn_authored_text_edit_request *request,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    return test_structure_plan_create(allocator, request, LITRYN_AUTHORED_CONTENT_BREAK, out_plan,
                                      out_disposition, out_capability, out_measurement);
}

/* Backspace at the start of `right`'s displayed text, or (forward) Delete at the end of
 * `left`'s: the session's join of two neighbouring paragraphs, which inserts no word separator
 * (EDITING "Joins"). */
static bool join_request(const fixture *f, litryn_authored_handle left,
                         litryn_authored_handle right, bool forward,
                         litryn_authored_text_edit_request *out)
{
    *out = enter_request(f, litryn_authored_handle_null(),
                         (litryn_authored_edit_selection){0, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                         LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(test_join_caret(out, forward ? left : right, forward) == LITRYN_OK);
    return true;
}

static litryn_result join_plan_create(litryn_allocator allocator,
                                      const litryn_authored_text_edit_request *request,
                                      bool forward, litryn_authored_text_edit_plan **out_plan,
                                      litryn_authored_edit_disposition *out_disposition,
                                      litryn_authored_edit_capability *out_capability,
                                      litryn_authored_edit_measurement *out_measurement)
{
    return test_structure_plan_create(allocator, request,
                                      forward ? LITRYN_AUTHORED_CONTENT_DELETE_FORWARD
                                              : LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD,
                                      out_plan, out_disposition, out_capability, out_measurement);
}

/* An Enter's work is local: the source bytes and fragments it reads and its allocations are the
 * same with a long unrelated paragraph before its own (only the search for its paragraph among
 * the Content's children grows), and it reads at least the selected Text once. */
static bool split_context_work(bytes source, litryn_authored_edit_selection selected,
                               litryn_authored_edit_line_ending ending, const fixture *f,
                               litryn_authored_handle text,
                               litryn_authored_edit_measurement measurement)
{
    size_t count;
    size_t text_bytes = 0;
    CHECK(litryn_authored_result_text_fragment_count(f->authored, text, &count) == LITRYN_OK);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_text_fragment fragment;
        CHECK(litryn_authored_result_text_fragment(f->authored, text, i, &fragment) == LITRYN_OK);
        text_bytes += fragment.origin.length;
    }
    CHECK(measurement.source_bytes_copied >= text_bytes &&
          measurement.context_bytes_inspected >= text_bytes &&
          measurement.text_fragments_inspected >= count);
    char before[CAPACITY];
    size_t length = 0;
    while (length < 1000)
    {
        memcpy(before + length, "unrelated ", 10);
        length += 10;
    }
    before[length - 1] = '.';
    memcpy(before + length, "\n\n", 2);
    const size_t shift = length + 2;
    CHECK(shift + source.length <= sizeof(before));
    memcpy(before + shift, source.data, source.length);
    fixture far;
    litryn_authored_handle moved;
    CHECK(build_fixture(&far, before, shift + source.length));
    CHECK(find_text_at(&far, shift + selected.start, &moved));
    selected.start += shift;
    const litryn_authored_text_edit_request request = enter_request(&far, moved, selected, ending);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement distant = {0};
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            &distant) == LITRYN_OK &&
          plan != NULL);
    CHECK(distant.source_bytes_copied == measurement.source_bytes_copied &&
          distant.context_bytes_inspected == measurement.context_bytes_inspected &&
          distant.text_fragments_inspected == measurement.text_fragments_inspected &&
          distant.allocation_calls == measurement.allocation_calls);
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&far);
    return true;
}

static bool run_split_plan_case(const split_plan_case *test)
{
    for (size_t variant = 0; variant < 2; ++variant)
    {
        char before[CAPACITY];
        char after[CAPACITY];
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t before_length = wrap(test->before, variant != 0, before);
        const size_t after_length = wrap(test->after, variant != 0, after);
        fixture f;
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        litryn_authored_edit_measurement measurement = {0};
        CHECK(build_fixture(&f, before, before_length));
        CHECK(find_text_at(&f, base + test->selection_start, &text));
        const litryn_authored_text_edit_request request = enter_request(
            &f, text,
            (litryn_authored_edit_selection){base + test->selection_start, test->selection_length,
                                             test->start_affinity, test->end_affinity},
            test->ending);
        CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, &measurement) == LITRYN_OK);
        CHECK(variant || split_context_work(test->before, request.selection, test->ending, &f, text,
                                            measurement));
        CHECK(expect_structural_plan(plan, disposition, capability, measurement,
                                     request.expected_revision, base + test->edit_start,
                                     test->edit_length, test->inserted, base + test->caret,
                                     LITRYN_AUTHORED_EDIT_BEFORE_NEXT));
        litryn_authored_update_reason reason = LITRYN_AUTHORED_UPDATE_INITIAL;
        CHECK(apply_owned_plan(&f, plan, after, after_length, &reason));
        CHECK(reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        CHECK(expected_tree(&f, &test->after_tree, base));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

typedef struct join_plan_case
{
    bytes before, after, inserted;
    size_t left_index, right_index;
    size_t edit_start, edit_length, caret;
    size_t kept; /* The spaces the join keeps, after Delete's caret and before Backspace's. */
    tree_expect after_tree;
} join_plan_case;

/* Backspace at the right paragraph's start and Delete at the left's end: the same edit, the
 * caret at the text it stood beside (`caret` Backspace's). */
static bool run_join_plan_case(const join_plan_case *test)
{
    for (size_t variant = 0; variant < 4; ++variant)
    {
        const bool forward = variant & 1u;
        char before[CAPACITY];
        char after[CAPACITY];
        const size_t base = variant < 2 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t before_length = wrap(test->before, variant >= 2, before);
        const size_t after_length = wrap(test->after, variant >= 2, after);
        fixture f;
        litryn_authored_handle left;
        litryn_authored_handle right;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        litryn_authored_edit_measurement measurement = {0};
        CHECK(build_fixture(&f, before, before_length));
        CHECK(body_paragraph(&f, test->left_index, &left));
        CHECK(body_paragraph(&f, test->right_index, &right));
        litryn_authored_text_edit_request request;
        CHECK(join_request(&f, left, right, forward, &request));
        CHECK(join_plan_create(litryn_allocator_system(), &request, forward, &plan, &disposition,
                               &capability, &measurement) == LITRYN_OK);
        CHECK(expect_structural_plan(
            plan, disposition, capability, measurement, request.expected_revision,
            base + test->edit_start, test->edit_length, test->inserted,
            base + test->caret - (forward ? test->kept : 0), LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
        litryn_authored_update_reason reason = LITRYN_AUTHORED_UPDATE_INITIAL;
        CHECK(apply_owned_plan(&f, plan, after, after_length, &reason));
        CHECK(reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        CHECK(expected_tree(&f, &test->after_tree, base));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool enter_inside_paragraph_plans(void)
{
    printf("Enter over a selection or at a caret inside a paragraph\n");
    const split_plan_case cases[] = {
        {.before = B("One two\n"),
         .after = B("One\n\ntwo\n"),
         .inserted = B("\n\n"),
         .selection_start = 3,
         .selection_length = 1,
         .edit_start = 3,
         .edit_length = 1,
         .caret = 5,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 3))},
        {.before = B("One  two\n"),
         .after = B("One\n\ntwo\n"),
         .inserted = B("\n\n"),
         .selection_start = 3,
         .selection_length = 2,
         .edit_start = 3,
         .edit_length = 2,
         .caret = 5,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 3))},
        {.before = B("Onetwo\n"),
         .after = B("One\n\ntwo\n"),
         .inserted = B("\n\n"),
         .selection_start = 3,
         .edit_start = 3,
         .caret = 5,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 3))},
        {.before = B("One\ttwo\n"),
         .after = B("One\r\n\r\ntwo\n"),
         .inserted = B("\r\n\r\n"),
         .selection_start = 3,
         .selection_length = 1,
         .edit_start = 3,
         .edit_length = 1,
         .caret = 7,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF,
         .after_tree = TREE(2, P(1), T(0, 3), P(1), T(7, 3))},
        {.before = B("caf\xc3\xa9x\n"),
         .after = B("caf\xc3\xa9\r\rx\n"),
         .inserted = B("\r\r"),
         .selection_start = 5,
         .edit_start = 5,
         .caret = 7,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CR,
         .after_tree = TREE(2, P(1), T(0, 5), P(1), T(7, 1))},
        {.before = B("One = title\n"),
         .after = B("One\n\n= title\n"),
         .inserted = B("\n\n"),
         .selection_start = 3,
         .selection_length = 1,
         .edit_start = 3,
         .edit_length = 1,
         .caret = 5,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), T(0, 3), P(1), T(5, 7))},
        {.before = B("One x@ref\n"),
         .after = B("One x\n\n@ref\n"),
         .inserted = B("\n\n"),
         .selection_start = 5,
         .edit_start = 5,
         .edit_length = 0,
         .caret = 7,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), T(0, 5), P(1), T(7, 4))},
        /* Removed slash comments stay literal even when Enter exposes line start. */
        {.before = B("One x//note\n"),
         .after = B("One x\n\n//note\n"),
         .inserted = B("\n\n"),
         .selection_start = 5,
         .edit_start = 5,
         .edit_length = 0,
         .caret = 7,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), T(0, 5), P(1), T(7, 6))},
        {.before = B("a \\* b c\n"),
         .after = B("a \\* b\n\nc\n"),
         .inserted = B("\n\n"),
         .selection_start = 6,
         .selection_length = 1,
         .edit_start = 6,
         .edit_length = 1,
         .caret = 8,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), TF(3, L(0, 2), X(2, '*'), L(4, 2)), P(1), T(8, 1))},
        {.before = B("one\ntwo three\n"),
         .after = B("one\ntwo\n\nthree\n"),
         .inserted = B("\n\n"),
         .selection_start = 7,
         .selection_length = 1,
         .edit_start = 7,
         .edit_length = 1,
         .caret = 9,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(2, P(1), TF(3, L(0, 3), W(3, 1), L(4, 3)), P(1), T(9, 5))},
        {.before = B("\\emph{a} One two \\emph{b}\n"),
         .after = B("\\emph{a} One\n\ntwo \\emph{b}\n"),
         .inserted = B("\n\n"),
         .selection_start = 12,
         .selection_length = 1,
         .edit_start = 12,
         .edit_length = 1,
         .caret = 14,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree =
             TREE(2, P(2), M(0, 8, 1), T(6, 1), T(8, 4), P(2), T(14, 4), M(18, 8, 1), T(24, 1))},
        {.before = B("A.\n\nOne two\n\nZ.\n"),
         .after = B("A.\n\nOne\n\ntwo\n\nZ.\n"),
         .inserted = B("\n\n"),
         .selection_start = 7,
         .selection_length = 1,
         .edit_start = 7,
         .edit_length = 1,
         .caret = 9,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(4, P(1), T(0, 2), P(1), T(4, 3), P(1), T(9, 3), P(1), T(14, 2))},
        {.before = B("A.\n\nB.\n\nOne two\n"),
         .after = B("A.\n\nB.\n\nOne\n\ntwo\n"),
         .inserted = B("\n\n"),
         .selection_start = 11,
         .selection_length = 1,
         .edit_start = 11,
         .edit_length = 1,
         .caret = 13,
         .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .after_tree = TREE(4, P(1), T(0, 2), P(1), T(4, 2), P(1), T(8, 3), P(1), T(13, 3))}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        CHECK(run_split_plan_case(&cases[i]));
    }
    return true;
}

/* The spaces written at the left paragraph's end stay, else those at the right one's start, and
 * two halves of one wrapper become one (EDITING "Joins"). */
static bool paragraph_join_plans(void)
{
    printf("Backspace and Delete joining two paragraphs\n");
    const join_plan_case cases[] = {
        {.before = B("a \n\n b\n"),
         .after = B("a b\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 2,
         .edit_length = 3,
         .caret = 2,
         .kept = 1,
         .after_tree = TREE(1, P(1), T(0, 3))},
        {.before = B("a  \n\n  b\n"),
         .after = B("a  b\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 3,
         .edit_length = 4,
         .caret = 3,
         .kept = 2,
         .after_tree = TREE(1, P(1), TF(3, L(0, 1), HW(1, 2), L(3, 1)))},
        {.before = B("a\n\n b\n"),
         .after = B("a b\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 1,
         .edit_length = 2,
         .caret = 2,
         .kept = 1,
         .after_tree = TREE(1, P(1), T(0, 3))},
        /* A line ending past the blank line is a space written as one, as Enter beside it
         * leaves it: the last stays. */
        {.before = B("a\n\n\nb\n"),
         .after = B("a\nb\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 1,
         .edit_length = 2,
         .caret = 2,
         .kept = 1,
         .after_tree = TREE(1, P(1), TF(3, L(0, 1), W(1, 1), L(2, 1)))},
        {.before = B("a\r\n\r\n\r\nb\n"),
         .after = B("a\r\nb\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 1,
         .edit_length = 4,
         .caret = 3,
         .kept = 2,
         .after_tree = TREE(1, P(1), TF(3, L(0, 1), W(1, 2), L(3, 1)))},
        {.before = B("\\strong{a }\n\n\\strong{b}\n"),
         .after = B("\\strong{a b}\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 10,
         .edit_length = 11,
         .caret = 10,
         .kept = 1,
         .after_tree = TREE(1, P(1), S(0, 12, 1), T(8, 3))},
        {.before = B("One\n\ntwo\n"),
         .after = B("Onetwo\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 3,
         .edit_length = 2,
         .caret = 3,
         .after_tree = TREE(1, P(1), T(0, 6))},
        {.before = B("x@\n\nref\n"),
         .after = B("x@ref\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 2,
         .edit_length = 2,
         .caret = 2,
         .after_tree = TREE(1, P(1), T(0, 5))},
        {.before = B("\\emph{a} x\n\ny \\emph{b}\n"),
         .after = B("\\emph{a} xy \\emph{b}\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 10,
         .edit_length = 2,
         .caret = 10,
         .after_tree = TREE(1, P(3), M(0, 8, 1), T(6, 1), T(8, 4), M(12, 8, 1), T(18, 1))},
        {.before = B("x \\emph{a}\n\n\\emph{b} y\n"),
         .after = B("x \\emph{ab} y\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 9,
         .edit_length = 9,
         .caret = 9,
         .after_tree = TREE(1, P(3), T(0, 2), M(2, 9, 1), T(8, 2), T(11, 2))},
        {.before = B("\\strong{One}\n\n\\strong{two}\n"),
         .after = B("\\strong{Onetwo}\n"),
         .inserted = B(""),
         .right_index = 1,
         .edit_start = 11,
         .edit_length = 11,
         .caret = 11,
         .after_tree = TREE(1, P(1), S(0, 15, 1), T(8, 6))},
        {.before = B("A.\n\nOne\n\ntwo\n\nZ.\n"),
         .after = B("A.\n\nOnetwo\n\nZ.\n"),
         .inserted = B(""),
         .left_index = 1,
         .right_index = 2,
         .edit_start = 7,
         .edit_length = 2,
         .caret = 7,
         .after_tree = TREE(3, P(1), T(0, 2), P(1), T(4, 6), P(1), T(12, 2))}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        CHECK(run_join_plan_case(&cases[i]));
    }
    return true;
}

static bool enter_unsupported(const char *source, size_t text_position,
                              litryn_authored_edit_selection selected,
                              litryn_authored_edit_capability expected)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(build_fixture(&f, source, strlen(source)));
    CHECK(find_text_at(&f, text_position, &text));
    const litryn_authored_text_edit_request request =
        enter_request(&f, text, selected, LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == expected);
    destroy_fixture(&f);
    return true;
}

/* A join refused at a paragraph's edge: Delete at the end of the `index`th paragraph, or
 * Backspace at its start. */
static bool join_unsupported(const char *source, size_t index, bool forward,
                             litryn_authored_edit_capability expected)
{
    fixture f;
    litryn_authored_handle paragraph;
    CHECK(build_fixture(&f, source, strlen(source)));
    CHECK(body_paragraph(&f, index, &paragraph));
    litryn_authored_text_edit_request request;
    CHECK(join_request(&f, paragraph, paragraph, forward, &request));
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(join_plan_create(litryn_allocator_system(), &request, forward, &plan, &disposition,
                           &capability, NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == expected);
    CHECK(litryn_source_revision(f.source) == 1);
    destroy_fixture(&f);
    return true;
}

static bool generated_structural_rejections(void)
{
    printf("Structural capability boundaries\n");
    CHECK(enter_unsupported("One  two\n", 0,
                            (litryn_authored_edit_selection){4, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                             LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                            LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    CHECK(enter_unsupported("a \\* b\n", 0,
                            (litryn_authored_edit_selection){2, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                             LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                            LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    CHECK(enter_unsupported("one\r\ntwo\n", 0,
                            (litryn_authored_edit_selection){3, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                             LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                            LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    CHECK(enter_unsupported("caf\xc3\xa9x\n", 0,
                            (litryn_authored_edit_selection){3, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                             LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                            LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));

    /* A comment line between them stays a line of the joined paragraph, its line endings the
     * one space between (EDITING "Comment lines in text"). */
    for (int forward = 0; forward < 2; ++forward)
    {
        fixture f;
        litryn_authored_handle left;
        litryn_authored_handle right;
        CHECK(build_fixture(&f, "One\n\n-- retained\n\ntwo\n", 22));
        CHECK(body_paragraph(&f, 0, &left));
        CHECK(body_paragraph(&f, 1, &right));
        litryn_authored_text_edit_request request;
        CHECK(join_request(&f, left, right, forward, &request));
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(join_plan_create(litryn_allocator_system(), &request, forward, &plan, &disposition,
                               &capability, NULL) == LITRYN_OK);
        CHECK(plan != NULL && capability == LITRYN_AUTHORED_EDIT_CAPABLE);
        CHECK(apply_owned_plan(&f, plan, "One\n-- retained\ntwo\n", 20, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    CHECK(join_unsupported("a \\9\n\nb\n", 1, false, LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY));
    CHECK(join_unsupported("Outer.\n\n\\thing{Inner.\n\nOther.}\n", 0, true,
                           LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE));
    return true;
}

static bool create_split(fixture *f, litryn_allocator allocator,
                         litryn_authored_text_edit_plan **out,
                         litryn_authored_edit_measurement *measurement)
{
    litryn_authored_handle text;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(find_text_at(f, 0, &text));
    const litryn_authored_text_edit_request request =
        enter_request(f, text,
                      (litryn_authored_edit_selection){3, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                       LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                      LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(allocator, &request, out, &disposition, &capability, measurement) ==
          LITRYN_OK);
    CHECK(*out != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    return true;
}

static bool generated_structural_lifetime_and_inverse(void)
{
    fixture f;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "One two\n", 8));
    CHECK(create_split(&f, litryn_allocator_system(), &plan, NULL));
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    litryn_source_edit generated;
    CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &generated) == LITRYN_OK);
    char replaced[8];
    CHECK(generated.delete_length <= sizeof(replaced));
    CHECK(litryn_source_copy(f.source, 1, generated.start, generated.delete_length, replaced) ==
          LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "One\n\ntwo\n", 9, NULL));
    const patch inverse = {
        generated.start, generated.insert_length, {replaced, generated.delete_length}};
    CHECK(apply_patch(&f, &inverse, 1, 0, "One two\n", 8, true, NULL));
    CHECK(litryn_source_revision(f.source) == 3);
    const tree_expect restored = TREE(1, P(1), T(0, 7));
    CHECK(expected_tree(&f, &restored, 0));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "One\n\ntwo\n", 9));
    litryn_authored_handle left;
    litryn_authored_handle right;
    CHECK(body_paragraph(&f, 0, &left));
    CHECK(body_paragraph(&f, 1, &right));
    litryn_authored_text_edit_request request;
    CHECK(join_request(&f, left, right, false, &request));
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(join_plan_create(litryn_allocator_system(), &request, false, &plan, &disposition,
                           &capability, NULL) == LITRYN_OK);
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "Onetwo\n", 7));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool generated_structural_flat_backend(void)
{
    fixture f;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "One two\n", 8));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    f.sidecar = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(create_split(&f, litryn_allocator_system(), &plan, NULL));
    litryn_text_transition transition;
    bool changed = false;
    litryn_text_change changes[4];
    CHECK(test_plan_transition(plan, litryn_source_revision(f.source),
                               litryn_source_length(f.source), changes, 4,
                               &transition) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.syntax, f.source, f.tokens, &transition) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(oracle_equal(&f, "One\n\ntwo\n", 9));
    const tree_expect expected = TREE(2, P(1), T(0, 3), P(1), T(5, 3));
    CHECK(expected_tree(&f, &expected, 0));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_structural_fragmented_source(void)
{
    fixture f = {0};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, "One xtwo\n", 9, &f.source) == LITRYN_OK);
    const litryn_source_edit fragmenting = {4, 1, NULL, 0};
    CHECK(litryn_source_apply(f.source, 1, &fragmenting, 1) == LITRYN_OK &&
          litryn_source_revision(f.source) == 2);
    CHECK(litryn_token_stream_create(allocator, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f.source, f.syntax,
                                            (litryn_source_id){SOURCE_ID}, &f.authored, &f.sidecar,
                                            NULL) == LITRYN_OK);
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(create_split(&f, allocator, &plan, NULL));
    CHECK(apply_owned_plan(&f, plan, "One\n\ntwo\n", 9, NULL));
    const tree_expect expected = TREE(2, P(1), T(0, 3), P(1), T(5, 3));
    CHECK(expected_tree(&f, &expected, 0));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_structural_history(void)
{
    fixture f;
    CHECK(build_fixture(&f, "LeftRight\n", 10));
    for (size_t iteration = 0; iteration < 32; ++iteration)
    {
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        if ((iteration & 1u) == 0)
        {
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 0, &text));
            const litryn_authored_text_edit_request request = enter_request(
                &f, text,
                (litryn_authored_edit_selection){4, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                 LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
                LITRYN_AUTHORED_EDIT_LINE_LF);
            CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                    &capability, NULL) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, "Left\n\nRight\n", 12, NULL));
        }
        else
        {
            litryn_authored_handle left;
            litryn_authored_handle right;
            CHECK(body_paragraph(&f, 0, &left));
            CHECK(body_paragraph(&f, 1, &right));
            const bool forward = (iteration & 2u) != 0;
            litryn_authored_text_edit_request request;
            CHECK(join_request(&f, left, right, forward, &request));
            CHECK(join_plan_create(litryn_allocator_system(), &request, forward, &plan,
                                   &disposition, &capability, NULL) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, "LeftRight\n", 10, NULL));
        }
        litryn_authored_text_edit_plan_destroy(plan);
    }
    CHECK(litryn_source_revision(f.source) == 33);
    destroy_fixture(&f);
    return true;
}

static bool generated_structural_failure_atomicity(void)
{
    fixture f;
    CHECK(build_fixture(&f, "One two\n", 8));
    test_allocator_state successful = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(create_split(&f, test_allocator_make(&successful), &plan, NULL));
    const size_t split_attempts = successful.attempts;
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(split_attempts >= 4 && allocator_balanced(&successful));
    for (size_t ordinal = 1; ordinal <= split_attempts; ++ordinal)
    {
        test_allocator_state state = {.fail_on_attempt = ordinal};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request =
            enter_request(&f, text,
                          (litryn_authored_edit_selection){3, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                           LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                          LITRYN_AUTHORED_EDIT_LINE_LF);
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        CHECK(enter_plan_create(test_allocator_make(&state), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY && allocator_balanced(&state));
    }
    destroy_fixture(&f);

    for (int forward = 0; forward < 2; ++forward)
    {
        CHECK(build_fixture(&f, "One\n\ntwo\n", 9));
        litryn_authored_handle left;
        litryn_authored_handle right;
        CHECK(body_paragraph(&f, 0, &left));
        CHECK(body_paragraph(&f, 1, &right));
        litryn_authored_text_edit_request request;
        CHECK(join_request(&f, left, right, forward, &request));
        successful = (test_allocator_state){0};
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(join_plan_create(test_allocator_make(&successful), &request, forward, &plan,
                               &disposition, &capability, NULL) == LITRYN_OK);
        const size_t join_attempts = successful.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(join_attempts >= 4 && allocator_balanced(&successful));
        for (size_t ordinal = 1; ordinal <= join_attempts; ++ordinal)
        {
            test_allocator_state state = {.fail_on_attempt = ordinal};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            disposition = LITRYN_AUTHORED_EDIT_NOOP;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            CHECK(join_plan_create(test_allocator_make(&state), &request, forward, &plan,
                                   &disposition, &capability, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  allocator_balanced(&state));
        }
        destroy_fixture(&f);
    }

    test_allocator_state baseline = {0};
    CHECK(build_fixture_with_allocator(&f, "One two\n", 8, test_allocator_make(&baseline)));
    CHECK(create_split(&f, litryn_allocator_system(), &plan, NULL));
    const size_t before_apply = baseline.attempts;
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    const size_t application_attempts = baseline.attempts - before_apply;
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    CHECK(application_attempts != 0 && allocator_balanced(&baseline));
    for (size_t ordinal = 1; ordinal <= application_attempts; ++ordinal)
    {
        test_allocator_state state = {0};
        CHECK(build_fixture_with_allocator(&f, "One two\n", 8, test_allocator_make(&state)));
        CHECK(create_split(&f, litryn_allocator_system(), &plan, NULL));
        state.fail_on_attempt = state.attempts + ordinal;
        changed = true;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(changed && litryn_source_revision(f.source) == 1 &&
              source_is(f.source, "One two\n", 8));
        state.fail_on_attempt = 0;
        changed = false;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed && litryn_source_revision(f.source) == 2 &&
              source_is(f.source, "One\n\ntwo\n", 9));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
        CHECK(allocator_balanced(&state));
    }
    return true;
}

static bool generated_structural_association_errors(void)
{
    fixture f;
    litryn_authored_handle text;
    CHECK(build_fixture(&f, "One two\n", 8));
    CHECK(find_text_at(&f, 0, &text));
    const litryn_authored_edit_selection space = {3, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                  LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    litryn_authored_text_edit_request request =
        enter_request(&f, text, space, LITRYN_AUTHORED_EDIT_LINE_LF);
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    request.line_ending = (litryn_authored_edit_line_ending)99;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
          disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
    request = enter_request(&f, text, space, LITRYN_AUTHORED_EDIT_LINE_LF);
    request.expected_revision = 0;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    request = enter_request(&f, text, space, LITRYN_AUTHORED_EDIT_LINE_LF);
    request.source_id.value = SOURCE_ID + 1;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    request = enter_request(&f, litryn_authored_handle_null(), space, LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1);
    destroy_fixture(&f);
    return true;
}

typedef struct strong_expected_edit
{
    size_t start, removed;
    bytes inserted;
} strong_expected_edit;

static test_format_request inline_format_request(fixture *f, litryn_authored_handle text,
                                                 size_t start, size_t length,
                                                 litryn_authored_edit_wrapper_state state)
{
    const test_format_request request = {
        f->source,
        f->syntax,
        f->authored,
        {SOURCE_ID},
        litryn_source_revision(f->source),
        litryn_source_length(f->source),
        text,
        {start, length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        state};
    return request;
}

static bool expect_strong_plan(const test_format_request *request,
                               const strong_expected_edit *expected, size_t expected_count,
                               size_t footprint_start, size_t footprint_length,
                               size_t selection_start, size_t selection_length,
                               litryn_authored_text_edit_plan **out_plan)
{
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    litryn_authored_edit_measurement measurement = {0};
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), request, &plan,
                                                &disposition, &capability,
                                                &measurement) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
          litryn_authored_text_edit_plan_edit_count(plan) == expected_count);
    for (size_t i = 0; i < expected_count; ++i)
    {
        litryn_source_edit edit;
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edit) == LITRYN_OK);
        CHECK(edit.start == expected[i].start && edit.delete_length == expected[i].removed &&
              edit.insert_length == expected[i].inserted.length &&
              (edit.insert_length == 0 ||
               memcmp(edit.insert, expected[i].inserted.data, edit.insert_length) == 0));
    }
    litryn_text_transition transition;
    litryn_text_change changes[64];
    CHECK(test_plan_transition(plan, request->expected_revision, request->expected_length, changes,
                               64, &transition) == LITRYN_OK &&
          transition.count == expected_count);
    size_t actual_start;
    size_t actual_length;
    CHECK(litryn_authored_text_edit_plan_footprint(plan, &actual_start, &actual_length) ==
          LITRYN_OK);
    CHECK(actual_start == footprint_start && actual_length == footprint_length);
    litryn_authored_edit_post_selection post;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
    CHECK(post.source_id.value == SOURCE_ID && post.revision == request->expected_revision + 1 &&
          post.start == selection_start && post.length == selection_length &&
          post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
          post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
    litryn_authored_edit_caret caret;
    CHECK(test_plan_caret(plan, &caret) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(measurement.emitted_edit_count == expected_count &&
          measurement.emitted_insert_bytes ==
              expected[0].inserted.length + expected[1].inserted.length &&
          measurement.authored_records_inspected != 0 && measurement.syntax_records_inspected != 0);
    *out_plan = plan;
    return true;
}

static bool run_basic_strong(bool enable)
{
    for (size_t variant = 0; variant < 2; ++variant)
    {
        fixture f;
        char before[CAPACITY];
        char after[CAPACITY];
        const bytes old_body = enable ? (bytes)B("a word b\n") : (bytes)B("a \\strong{word} b\n");
        const bytes new_body = enable ? (bytes)B("a \\strong{word} b\n") : (bytes)B("a word b\n");
        const size_t base = variant == 0 ? 0 : sizeof("\\document\n\n") - 1;
        const size_t before_length = wrap(old_body, variant != 0, before);
        const size_t after_length = wrap(new_body, variant != 0, after);
        const size_t selected = base + (enable ? 2 : 10);
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, before, before_length));
        CHECK(find_text_at(&f, selected, &text));
        const test_format_request request = inline_format_request(
            &f, text, selected, 4,
            enable ? LITRYN_AUTHORED_EDIT_WRAPPER_ON : LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
        const strong_expected_edit edits[2] = {
            {base + 2, enable ? 0 : 8, enable ? (bytes)B("\\strong{") : (bytes)B("")},
            {base + (enable ? 6 : 14), enable ? 0 : 1, enable ? (bytes)B("}") : (bytes)B("")}};
        CHECK(expect_strong_plan(&request, edits, 2, base + 2, enable ? 4 : 13,
                                 base + (enable ? 10 : 2), 4, &plan));
        litryn_authored_update_reason reason = LITRYN_AUTHORED_UPDATE_INITIAL;
        CHECK(apply_owned_plan(&f, plan, after, after_length, &reason));
        CHECK(reason == LITRYN_AUTHORED_UPDATE_LOCAL);
        if (enable)
        {
            const tree_expect expected = TREE(1, P(3), T(0, 2), S(2, 13, 1), T(10, 4), T(15, 2));
            CHECK(expected_tree(&f, &expected, base));
        }
        else
        {
            const tree_expect expected = TREE(1, P(1), T(0, 8));
            CHECK(expected_tree(&f, &expected, base));
        }
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool generated_strong_noops_and_rejections(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "plain word\n", 11));
    CHECK(find_text_at(&f, 6, &text));
    test_format_request request =
        inline_format_request(&f, text, 6, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
          litryn_authored_text_edit_plan_edit_count(plan) == 0);
    litryn_authored_edit_post_selection post;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
          post.revision == 1 && post.start == 6 && post.length == 4);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && !changed &&
          litryn_source_revision(f.source) == 1);
    litryn_authored_text_edit_plan_destroy(plan);
    plan = NULL;

    request = inline_format_request(&f, text, 7, 2, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_authored_text_edit_plan_destroy(plan);
    request = inline_format_request(&f, text, 5, 5, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "\\strong{word}\\page-number\n", 26));
    CHECK(find_text_at(&f, 8, &text));
    request = inline_format_request(&f, text, 8, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    const strong_expected_edit intraword_edits[2] = {{0, 8, B("")}, {12, 1, B("")}};
    CHECK(expect_strong_plan(&request, intraword_edits, 2, 0, 13, 0, 4, &plan));
    CHECK(apply_owned_plan(&f, plan, "word\\page-number\n", 17, NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    plan = NULL;
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "\\strong{word}\n", 14));
    CHECK(find_text_at(&f, 8, &text));
    request = inline_format_request(&f, text, 8, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
          litryn_authored_text_edit_plan_edit_count(plan) == 0);
    litryn_authored_edit_post_selection strong_post;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &strong_post) == LITRYN_OK &&
          strong_post.revision == 1 && strong_post.start == 8 && strong_post.length == 4);
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);

    return true;
}

static bool generated_strong_word_and_neighbor_cases(void)
{
    const struct
    {
        bytes before, after;
        size_t start, length;
        tree_expect expected;
    } cases[] = {
        {B("1 item\n"), B("\\strong{1} item\n"), 0, 1,
         TREE(1, P(2), S(0, 10, 1), T(8, 1), T(10, 5))},
        {B("caf\xc3\xa9 ok\n"), B("\\strong{caf\xc3\xa9} ok\n"), 0, 5,
         TREE(1, P(2), S(0, 14, 1), T(8, 5), T(14, 3))},
        {B("a word\n"), B("a \\strong{word}\n"), 2, 4,
         TREE(1, P(2), T(0, 2), S(2, 13, 1), T(10, 4))},
        {B("word!\n"), B("\\strong{word}!\n"), 0, 4, TREE(1, P(2), S(0, 13, 1), T(8, 4), T(13, 1))},
        {B("\\strong{bold} word\n"), B("\\strong{bold} \\strong{word}\n"), 14, 4,
         TREE(1, P(3), S(0, 13, 1), T(8, 4), T(13, 1), S(14, 13, 1), T(22, 4))}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        fixture f;
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(build_fixture(&f, cases[i].before.data, cases[i].before.length));
        CHECK(find_text_at(&f, cases[i].start, &text));
        const test_format_request request = inline_format_request(
            &f, text, cases[i].start, cases[i].length, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
        CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
              litryn_authored_text_edit_plan_edit_count(plan) == 2);
        CHECK(apply_owned_plan(&f, plan, cases[i].after.data, cases[i].after.length, NULL));
        CHECK(expected_tree(&f, &cases[i].expected, 0));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }

    fixture f;
    litryn_authored_handle text;
    litryn_authored_handle construct;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "word and \\page-number\n", 22));
    CHECK(find_text_at(&f, 0, &text));
    CHECK(find_kind(&f, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &construct));
    CHECK(has_origin(f.authored, construct, LITRYN_AUTHORED_ORIGIN_WHOLE, 9, 12));
    const test_format_request request =
        inline_format_request(&f, text, 0, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    CHECK(apply_owned_plan(&f, plan, "\\strong{word} and \\page-number\n", 31, NULL));
    CHECK(find_kind(&f, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &construct));
    CHECK(has_origin(f.authored, construct, LITRYN_AUTHORED_ORIGIN_WHOLE, 18, 12));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool strong_unsupported(const char *source, size_t text_position, size_t start,
                               size_t length, litryn_authored_edit_wrapper_state state,
                               litryn_authored_edit_capability expected)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(build_fixture(&f, source, strlen(source)));
    CHECK(find_text_at(&f, text_position, &text));
    const test_format_request request = inline_format_request(&f, text, start, length, state);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == expected);
    destroy_fixture(&f);
    return true;
}

static bool generated_strong_selection_boundaries(void)
{
    CHECK(strong_unsupported("word\n", 0, 0, 0, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    CHECK(strong_unsupported("caf\xc3\xa9\n", 0, 0, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    CHECK(strong_unsupported("a\\*b", 0, 1, 1, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    return true;
}

static bool generated_strong_lifetime_flat_inverse(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    CHECK(build_fixture(&f, "a word b\n", 9));
    CHECK(find_text_at(&f, 2, &text));
    test_format_request request =
        inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && litryn_source_compact(f.source, 1) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "a \\strong{word} b\n", 18, NULL));
    const patch inverse[2] = {E(2, 8, ""), E(14, 1, "")};
    CHECK(apply_patch(&f, inverse, 2, 0, "a word b\n", 9, true, NULL));
    CHECK(litryn_source_revision(f.source) == 3);
    const tree_expect restored = TREE(1, P(1), T(0, 8));
    CHECK(expected_tree(&f, &restored, 0));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "a word b\n", 9));
    CHECK(find_text_at(&f, 2, &text));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    f.sidecar = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(find_text_at(&f, 2, &text));
    request = inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "a \\strong{word} b\n", 18));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool generated_strong_failure_atomicity(void)
{
    fixture f;
    litryn_authored_handle text;
    CHECK(build_fixture(&f, "word@ref(x)\n", 12));
    CHECK(find_text_at(&f, 0, &text));
    const test_format_request request =
        inline_format_request(&f, text, 0, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    test_allocator_state successful = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_inline_format_plan_create_strong(test_allocator_make(&successful), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    /* The paragraph's projection, the selected text's context and the owned plan: as many as
     * for any unwrapped word (inline_format_payload_ownership); each fails in turn below. */
    CHECK(plan != NULL && successful.attempts == 17);
    const size_t attempts = successful.attempts;
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(allocator_balanced(&successful));
    for (size_t ordinal = 1; ordinal <= attempts; ++ordinal)
    {
        test_allocator_state state = {.fail_on_attempt = ordinal};
        plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        disposition = LITRYN_AUTHORED_EDIT_NOOP;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        CHECK(test_inline_format_plan_create_strong(test_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability,
                                                    NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY && allocator_balanced(&state) &&
              source_is(f.source, "word@ref(x)\n", 12));
    }
    destroy_fixture(&f);

    test_allocator_state baseline = {0};
    CHECK(build_fixture_with_allocator(&f, "a word b\n", 9, test_allocator_make(&baseline)));
    CHECK(find_text_at(&f, 2, &text));
    const test_format_request apply_request =
        inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &apply_request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    const size_t before_apply = baseline.attempts;
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    const size_t application_attempts = baseline.attempts - before_apply;
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    CHECK(application_attempts != 0 && allocator_balanced(&baseline));
    for (size_t ordinal = 1; ordinal <= application_attempts; ++ordinal)
    {
        test_allocator_state state = {0};
        CHECK(build_fixture_with_allocator(&f, "a word b\n", 9, test_allocator_make(&state)));
        CHECK(find_text_at(&f, 2, &text));
        const test_format_request retry_request =
            inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
        CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &retry_request,
                                                    &plan, &disposition, &capability,
                                                    NULL) == LITRYN_OK);
        state.fail_on_attempt = state.attempts + ordinal;
        changed = true;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(changed && litryn_source_revision(f.source) == 1 &&
              source_is(f.source, "a word b\n", 9));
        state.fail_on_attempt = 0;
        changed = false;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed && source_is(f.source, "a \\strong{word} b\n", 18));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
        CHECK(allocator_balanced(&state));
    }
    return true;
}

static bool generated_strong_idempotence_and_association(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(build_fixture(&f, "a word b\n", 9));
    CHECK(find_text_at(&f, 2, &text));
    test_format_request request =
        inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "a \\strong{word} b\n", 18, NULL));
    litryn_authored_text_edit_plan_destroy(plan);

    CHECK(find_text_at(&f, 10, &text));
    request = inline_format_request(&f, text, 10, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          litryn_authored_text_edit_plan_edit_count(plan) == 0);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && !changed);
    litryn_authored_text_edit_plan_destroy(plan);

    request = inline_format_request(&f, text, 10, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "a word b\n", 9, NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(find_text_at(&f, 2, &text));
    request = inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_NOOP);
    litryn_authored_text_edit_plan_destroy(plan);

    request.state = (litryn_authored_edit_wrapper_state)99;
    plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability,
                                                NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1);
    request = inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    request.expected_revision = 1;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability,
                                                NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    request = inline_format_request(&f, text, 2, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    request.source_id.value = SOURCE_ID + 1;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability,
                                                NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    request = inline_format_request(&f, litryn_authored_handle_null(), 2, 4,
                                    LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability,
                                                NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    destroy_fixture(&f);
    return true;
}

static bool generated_combined_command_history(void)
{
    fixture f;
    CHECK(build_fixture(&f, "Left word Right\n", 16));
    for (size_t cycle = 0; cycle < 12; ++cycle)
    {
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(find_text_at(&f, 5, &text));
        if (cycle == 0)
        {
            const litryn_authored_text_edit_request literal = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, 5, 4, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "term", 4);
            CHECK(test_text_plan_create(litryn_allocator_system(), &literal, &plan, &disposition,
                                        &capability, NULL) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, "Left term Right\n", 16, NULL));
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(find_text_at(&f, 5, &text));
        }
        test_format_request strong =
            inline_format_request(&f, text, 5, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
        CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &strong, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
        CHECK(apply_owned_plan(&f, plan, "Left \\strong{term} Right\n", 25, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(find_text_at(&f, 13, &text));
        strong = inline_format_request(&f, text, 13, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
        CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &strong, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
        CHECK(apply_owned_plan(&f, plan, "Left term Right\n", 16, NULL));
        litryn_authored_text_edit_plan_destroy(plan);

        /* Enter over the space, Backspace joining the halves, and the space typed back. */
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request split =
            enter_request(&f, text,
                          (litryn_authored_edit_selection){4, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                           LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                          LITRYN_AUTHORED_EDIT_LINE_LF);
        CHECK(enter_plan_create(litryn_allocator_system(), &split, &plan, &disposition, &capability,
                                NULL) == LITRYN_OK);
        CHECK(apply_owned_plan(&f, plan, "Left\n\nterm Right\n", 17, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        litryn_authored_handle paragraph;
        litryn_authored_handle right;
        CHECK(body_paragraph(&f, 0, &paragraph));
        CHECK(body_paragraph(&f, 1, &right));
        litryn_authored_text_edit_request join;
        CHECK(join_request(&f, paragraph, right, false, &join));
        CHECK(join_plan_create(litryn_allocator_system(), &join, false, &plan, &disposition,
                               &capability, NULL) == LITRYN_OK);
        CHECK(apply_owned_plan(&f, plan, "Leftterm Right\n", 15, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(find_text_at(&f, 4, &text));
        const litryn_authored_text_edit_request space = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 4, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, " ", 1);
        CHECK(test_text_plan_create(litryn_allocator_system(), &space, &plan, &disposition,
                                    &capability, NULL) == LITRYN_OK);
        CHECK(apply_owned_plan(&f, plan, "Left term Right\n", 16, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
    }
    CHECK(litryn_source_revision(f.source) == 62);
    destroy_fixture(&f);
    return true;
}

static bool restricted_wrapper_rejections_and_lifetime(void)
{
    const struct
    {
        const char *name;
        litryn_authored_wrapper_kind kind;
    } kinds[] = {{"strong", LITRYN_AUTHORED_WRAPPER_STRONG},
                 {"emph", LITRYN_AUTHORED_WRAPPER_EMPHASIS}};

    const struct
    {
        const char *source;
        size_t offset, length;
    } negatives[] = {{"\\%s(x: true){word}\n", 0, 4},
                     {"\\%s\n-- [keep]\n{word}\n", 0, 4}, /* Comments survive refused removal. */
                     {"\\%s{word\n", 0, 4},
                     {"\\%s{word\\}\n", 0, 4}, /* Escaped brace is not a real closer. */
                     {"\\%s(\n-- [keep]\n){word}\n", 0, 4},
                     {"\\paragraph{word}\n", 0, 4},
                     {"word\n\nmore\n", 0, 10}};

    /* Strong or Emphasis inside a `\\format` is written in its body (or is a no-op where the
     * format's own property already marks the text): the session's format rows and
     * `cell_edges_and_formats` in test_editor_session_scopes.c and `marks_in_format_scope` in
     * test_editor_session_inline.c. */

    for (size_t kind = 0; kind < (sizeof(kinds) / sizeof(kinds[0])); ++kind)
    {
        for (size_t row = 0; row < (sizeof(negatives) / sizeof(negatives[0])); ++row)
            for (size_t body = 0; body < 2; ++body)
            {
                char inner[256];
                char source[512];
                size_t used = 0;
                const char *template = negatives[row].source;
                while (*template != '\0')
                {
                    const bool marker = template[0] == '%' && template[1] == 's';
                    const size_t n = marker ? strlen(kinds[kind].name) : 1;
                    CHECK(n < sizeof(inner) - used);
                    memcpy(inner + used, marker ? kinds[kind].name : template, n);
                    used += n;
                    template += marker ? 2 : 1;
                }
                inner[used] = '\0';
                snprintf(source, sizeof(source), body ? "\\document\n\n%s \n" : "%s", inner);
                fixture f;
                CHECK(build_fixture(&f, source, strlen(source)));
                const char *word = strstr(source, "word");
                CHECK(word != NULL);
                const size_t start = (size_t)(word - source) + negatives[row].offset;
                litryn_authored_handle text;
                CHECK(find_text_at(&f, start, &text));
                for (size_t state = 0; state < 2; ++state)
                {
                    test_format_request request =
                        inline_format_request(&f, text, start, negatives[row].length,
                                              (litryn_authored_edit_wrapper_state)state);
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    litryn_authored_edit_capability capability;
                    CHECK(test_inline_format_plan_create(
                              litryn_allocator_system(), kinds[kind].kind, &request, &plan,
                              &disposition, &capability, NULL) == LITRYN_OK);
                    if (disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
                        fprintf(stderr, "negative row=%zu state=%zu source=%s\n", row, state,
                                source);
                    CHECK(disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED && plan == NULL);
                    CHECK(source_is(f.source, source, strlen(source)) &&
                          litryn_source_revision(f.source) == 1);
                }
                destroy_fixture(&f);
            }
        for (size_t other = 0; other < (sizeof(kinds) / sizeof(kinds[0])); ++other)
        {
            if (other == kind)
                continue;
            char source[128];
            snprintf(source, sizeof(source), "\\%s{word}\n", kinds[other].name);
            fixture f;
            CHECK(build_fixture(&f, source, strlen(source)));
            const size_t start = (size_t)(strstr(source, "word") - source);
            litryn_authored_handle text;
            CHECK(find_text_at(&f, start, &text));
            for (size_t state = 0; state < 2; ++state)
            {
                test_format_request request = inline_format_request(
                    &f, text, start, 4, (litryn_authored_edit_wrapper_state)state);
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                CHECK(test_inline_format_plan_create(litryn_allocator_system(), kinds[kind].kind,
                                                     &request, &plan, &disposition, &capability,
                                                     NULL) == LITRYN_OK &&
                      plan != NULL &&
                      disposition ==
                          (state ? LITRYN_AUTHORED_EDIT_PREPARED : LITRYN_AUTHORED_EDIT_NOOP) &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE);
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == (state ? 2u : 0u));
                litryn_authored_text_edit_plan_destroy(plan);
            }
            destroy_fixture(&f);
        }
        /* Every known kind has the same detached-plan and compaction contract. */
        fixture f;
        CHECK(build_fixture(&f, "word\n", 5));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        test_format_request request =
            inline_format_request(&f, text, 0, 4, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(test_inline_format_plan_create(litryn_allocator_system(), kinds[kind].kind, &request,
                                             &plan, &disposition, &capability, NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        litryn_authored_sidecar_destroy(f.sidecar);
        f.sidecar = NULL;
        litryn_authored_result_destroy(f.authored);
        f.authored = NULL;
        litryn_syntax_tree_destroy(f.syntax);
        f.syntax = NULL;
        litryn_token_stream_destroy(f.tokens);
        f.tokens = NULL;
        CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
        bool changed;
        char expected[128];
        snprintf(expected, sizeof(expected), "\\%s{word}\n", kinds[kind].name);
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed && source_is(f.source, expected, strlen(expected)));
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
              LITRYN_ERROR_REVISION_MISMATCH);
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

static bool inline_format_payload_ownership(void)
{
    /* Independent spellings and widths, not the production fact dispatch. */
    const char *const openings[] = {"\\strong{", "\\emph{"};
    const size_t widths[] = {8, 6, 8};
    const litryn_authored_wrapper_kind kinds[] = {LITRYN_AUTHORED_WRAPPER_STRONG,
                                                  LITRYN_AUTHORED_WRAPPER_EMPHASIS};
    litryn_authored_edit_measurement work_without_body[2][4];
    for (size_t kind = 0; kind < COUNT(kinds); ++kind)
        for (size_t body = 0; body < 2; ++body)
            for (size_t operation = 0; operation < 4; ++operation)
            {
                /* ON, OFF, satisfied ON, satisfied OFF. */
                const bool wrapped = operation != 0 && operation != 3;
                const bool noop = operation >= 2;
                const char *word = "important";
                const size_t word_length = 9;
                const char *prefix = body ? "\\document\n\n" : "";
                const char *suffix = body ? "\n\n" : "";
                char source[128];
                char expected[128];
                snprintf(source, sizeof(source), "%s%s%s%s%s%s\n%s", prefix, "Some ",
                         wrapped ? openings[kind] : "", word, wrapped ? "}" : "", " text.", suffix);
                snprintf(expected, sizeof(expected), "%s%s%s%s%s%s\n%s", prefix, "Some ",
                         operation == 0 ? openings[kind] : "", word, operation == 0 ? "}" : "",
                         " text.", suffix);
                if (noop)
                    memcpy(expected, source, strlen(source) + 1);
                fixture f;
                CHECK(build_fixture(&f, source, strlen(source)));
                const size_t start = strlen(prefix) + 5 + (wrapped ? widths[kind] : 0);
                litryn_authored_handle text;
                CHECK(find_text_at(&f, start, &text));
                test_format_request request = inline_format_request(
                    &f, text, start, word_length,
                    operation == 0 || operation == 2 ? LITRYN_AUTHORED_EDIT_WRAPPER_ON
                                                     : LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
                test_allocator_state counter = {0};
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_authored_edit_measurement measurement;
                CHECK(test_inline_format_plan_create(test_allocator_make(&counter), kinds[kind],
                                                     &request, &plan, &disposition, &capability,
                                                     &measurement) == LITRYN_OK);
                /* The format range acquires the paragraph's projection and each scope's
                 * context: 17 allocations for an unwrapped word, 37 inside a wrapper, the plan
                 * the one that stays; delimiter payloads need none. Its reads and copies are
                 * the same whatever paragraph precedes (`body`). */
                CHECK(counter.attempts == (wrapped ? 37u : 17u) &&
                      measurement.allocation_calls == counter.attempts && counter.live_count == 1 &&
                      disposition ==
                          (noop ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED) &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      measurement.source_bytes_compared == 0);
                if (body == 0)
                {
                    work_without_body[kind][operation] = measurement;
                }
                else
                {
                    CHECK(measurement.context_bytes_inspected ==
                              work_without_body[kind][operation].context_bytes_inspected &&
                          measurement.source_bytes_copied ==
                              work_without_body[kind][operation].source_bytes_copied);
                }
                const size_t attempts = counter.attempts;
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == (noop ? 0u : 2u));
                if (!noop)
                {
                    litryn_source_edit a;
                    litryn_source_edit b;
                    CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &a) == LITRYN_OK &&
                          litryn_authored_text_edit_plan_edit(plan, 1, &b) == LITRYN_OK);
                    CHECK(a.start == strlen(prefix) + 5 &&
                          a.delete_length == (wrapped ? widths[kind] : 0) &&
                          a.insert_length == (wrapped ? 0 : widths[kind]) &&
                          (wrapped || memcmp(a.insert, openings[kind], widths[kind]) == 0));
                    CHECK(b.start == start + word_length &&
                          b.delete_length == (wrapped ? 1u : 0u) &&
                          b.insert_length == (wrapped ? 0u : 1u) &&
                          (b.insert_length == 0 || memcmp(b.insert, "}", b.insert_length) == 0));
                    const litryn_source_edit edits[] = {a, b};
                    for (size_t i = 0; i < COUNT(edits); ++i)
                    {
                        if (edits[i].insert_length == 0)
                            continue;
                        /* The sole surviving allocation is the plan, and each
                         * payload is inside it, not a borrowed literal/stack pointer. */
                        const size_t size = test_allocator_size(&counter, plan);
                        const uintptr_t base = (uintptr_t)plan;
                        const uintptr_t at = (uintptr_t)edits[i].insert;
                        CHECK(size != 0 && at >= base && at - base <= size &&
                              edits[i].insert_length <= size - (at - base));
                    }
                }
                litryn_authored_edit_post_selection post;
                CHECK(
                    litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                    post.start ==
                        (noop ? start : strlen(prefix) + 5 + (operation == 0 ? widths[kind] : 0)) &&
                    post.length == word_length && post.revision == (noop ? 1u : 2u) &&
                    post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                    post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                for (size_t ordinal = 1; ordinal <= attempts; ++ordinal)
                {
                    test_allocator_state failure = {.fail_on_attempt = ordinal};
                    litryn_authored_text_edit_plan *failed = (void *)(uintptr_t)1;
                    litryn_authored_edit_disposition d = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
                    litryn_authored_edit_capability cap = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                    const litryn_authored_edit_measurement sentinel = {.allocation_calls = 1234};
                    litryn_authored_edit_measurement work = sentinel;
                    unsigned char saved_work[sizeof(work)];
                    memcpy(saved_work, &work, sizeof(work));
                    CHECK(test_inline_format_plan_create(test_allocator_make(&failure), kinds[kind],
                                                         &request, &failed, &d, &cap,
                                                         &work) == LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(failed == (void *)(uintptr_t)1 && d == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                          cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                          memcmp(&work, saved_work, sizeof(work)) == 0 &&
                          allocator_balanced(&failure) &&
                          source_is(f.source, source, strlen(source)) &&
                          litryn_source_revision(f.source) == 1);
                    failure.fail_on_attempt = 0;
                    CHECK(test_inline_format_plan_create(test_allocator_make(&failure), kinds[kind],
                                                         &request, &failed, &d, &cap,
                                                         &work) == LITRYN_OK);
                    litryn_authored_text_edit_plan_destroy(failed);
                    CHECK(allocator_balanced(&failure));
                }
                /* Destroy request/frontends, compact source, then consume owned bytes. */
                request = (test_format_request){0};
                litryn_authored_sidecar_destroy(f.sidecar);
                f.sidecar = NULL;
                litryn_authored_result_destroy(f.authored);
                f.authored = NULL;
                litryn_syntax_tree_destroy(f.syntax);
                f.syntax = NULL;
                litryn_token_stream_destroy(f.tokens);
                f.tokens = NULL;
                CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
                bool changed;
                CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
                      changed == !noop && source_is(f.source, expected, strlen(expected)) &&
                      litryn_source_revision(f.source) == (noop ? 1u : 2u));
                litryn_authored_text_edit_plan_destroy(plan);
                CHECK(allocator_balanced(&counter));
                destroy_fixture(&f);
            }
    return true;
}

static bool inline_format_fragmented_boundaries(void)
{
    const char *const openings[] = {"\\strong{", "\\emph{"};
    const size_t widths[] = {8, 6, 8};
    const litryn_authored_wrapper_kind kinds[] = {LITRYN_AUTHORED_WRAPPER_STRONG,
                                                  LITRYN_AUTHORED_WRAPPER_EMPHASIS};
    for (size_t kind = 0; kind < COUNT(kinds); ++kind)
        for (size_t body = 0; body < 2; ++body)
            for (size_t numeric = 0; numeric < 2; ++numeric)
            {
                const char *prefix = body ? "\\document\n\n" : "";
                const char *suffix = body ? "\n\n" : "";
                const char *word = numeric ? "12" : "caf\xc3\xa9";
                const size_t word_length = numeric ? 2 : 5;
                char before[128];
                char after[128];
                snprintf(before, sizeof(before), "%s%s%s}.\titem\r\n%s", prefix, openings[kind],
                         word, suffix);
                snprintf(after, sizeof(after), "%s%s%s.\titem\r\n%s", prefix, word, "", suffix);
                fixture f;
                CHECK(build_fixture(&f, before, strlen(before)));
                litryn_authored_sidecar_destroy(f.sidecar);
                litryn_authored_result_destroy(f.authored);
                f.sidecar = NULL;
                f.authored = NULL;
                /* Separate every source byte, including opening/scalar/closer and
                 * the dot/separator pair. Each temporary append prevents coalescing. */
                for (size_t i = 0; i < strlen(before); ++i)
                {
                    const unsigned char temporary = (unsigned char)before[i] ^ 1u;
                    litryn_source_edit change = {i, 1, &temporary, 1};
                    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &change,
                                              1) == LITRYN_OK);
                    change.insert = before + i;
                    CHECK(litryn_source_apply(f.source, litryn_source_revision(f.source), &change,
                                              1) == LITRYN_OK);
                }
                CHECK(litryn_source_tree_piece_count(f.source) == strlen(before));
                const litryn_u64 revision = litryn_source_revision(f.source);
                CHECK(litryn_token_stream_lex(f.tokens, f.source, revision) == LITRYN_OK);
                CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision) ==
                      LITRYN_OK);
                CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source,
                                                        f.syntax, (litryn_source_id){SOURCE_ID},
                                                        &f.authored, &f.sidecar,
                                                        NULL) == LITRYN_OK);
                const size_t start = strlen(prefix) + widths[kind];
                litryn_authored_handle text;
                CHECK(find_text_at(&f, start, &text));
                const test_format_request request = inline_format_request(
                    &f, text, start, word_length, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_authored_edit_measurement work;
                CHECK(test_inline_format_plan_create(litryn_allocator_system(), kinds[kind],
                                                     &request, &plan, &disposition, &capability,
                                                     &work) == LITRYN_OK);
                /* Three or four of the bytes are beside the two edits, read by the `\\-` and
                 * comment checks: text in a body is checked by its line's start, one byte more. */
                /* The format range reads 22 bytes more than the edits' neighbourhood, whatever
                 * the word or the scope. With a declaration it also checks the second newline
                 * that stops a body attaching. The count holds over one piece per byte. */
                CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      work.context_bytes_inspected ==
                          word_length + widths[kind] + 9 + 7 * body + 22);
                litryn_source_edit a;
                litryn_source_edit b;
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_edit_count(plan) == 2 &&
                      litryn_authored_text_edit_plan_edit(plan, 0, &a) == LITRYN_OK &&
                      litryn_authored_text_edit_plan_edit(plan, 1, &b) == LITRYN_OK &&
                      a.start == strlen(prefix) && a.delete_length == widths[kind] &&
                      a.insert_length == 0 && b.start == start + word_length &&
                      b.delete_length == 1 && b.insert_length == 0);
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                      post.start == strlen(prefix) && post.length == word_length &&
                      post.revision == revision + 1 &&
                      post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
                CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
                litryn_authored_text_edit_plan_destroy(plan);
                destroy_fixture(&f);
            }
    return true;
}

#include "test_substring_format.h"

static bool generated_strong_plans(void)
{
    CHECK(substring_format_plans());
    CHECK(inline_format_fragmented_boundaries());
    CHECK(inline_format_payload_ownership());
    CHECK(restricted_wrapper_rejections_and_lifetime());
    printf("Generated Strong plans\n");
    CHECK(run_basic_strong(true));
    CHECK(run_basic_strong(false));
    CHECK(generated_strong_noops_and_rejections());
    CHECK(generated_strong_word_and_neighbor_cases());
    CHECK(generated_strong_selection_boundaries());
    CHECK(generated_strong_lifetime_flat_inverse());
    CHECK(generated_strong_failure_atomicity());
    CHECK(generated_strong_idempotence_and_association());
    CHECK(generated_combined_command_history());
    return true;
}

typedef enum break_route_expect
{
    BREAK_START,
    BREAK_MIDDLE,
    BREAK_END
} break_route_expect;

/* Enter at a collapsed caret, as the session plans it. */
static litryn_authored_text_edit_request
paragraph_break_request(const fixture *f, litryn_authored_handle text, size_t position,
                        litryn_authored_edit_affinity affinity,
                        litryn_authored_edit_line_ending ending)
{
    return enter_request(f, text, (litryn_authored_edit_selection){position, 0, affinity, affinity},
                         ending);
}

static bool expect_break_plan(litryn_authored_text_edit_plan *plan,
                              litryn_authored_edit_disposition disposition,
                              litryn_authored_edit_capability capability,
                              litryn_authored_edit_measurement measurement,
                              litryn_u64 expected_revision, size_t edit_start, size_t edit_removed,
                              bytes inserted, size_t caret, break_route_expect route)
{
    CHECK(expect_structural_plan(plan, disposition, capability, measurement, expected_revision,
                                 edit_start, edit_removed, inserted, caret,
                                 LITRYN_AUTHORED_EDIT_BEFORE_NEXT));
    /* At a paragraph's start or inside it the caret is at the text after the break; at its end
     * on the new empty paragraph (EDITING "Enter"). */
    litryn_authored_edit_post_selection post;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
          post.kind == (route == BREAK_END ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                           : LITRYN_AUTHORED_EDIT_POST_TEXT));
    return true;
}

/* Each body child is one valid presentation block; a scope spanning a paragraph
 * break (one child holding several blocks) is counted by expect_body_projection. */
static bool expect_body_projection(const fixture *f, size_t expected, size_t blocks);

static bool expect_supported_body_blocks(const fixture *f, size_t expected)
{
    return expect_body_projection(f, expected, expected);
}

static bool expect_body_projection(const fixture *f, size_t expected, size_t blocks)
{
    size_t projected = 0;
    litryn_authored_handle body;
    litryn_authored_node_info body_info;
    CHECK(find_body(f, &body));
    litryn_authored_configuration_info config;
    CHECK(litryn_authored_result_configuration(
              f->authored, litryn_authored_result_root(f->authored), &config) == LITRYN_OK);
    CHECK(litryn_authored_result_node(f->authored, body, &body_info) == LITRYN_OK &&
          body_info.child_count == expected + config.declaration_count);
    for (size_t i = 0; i < expected; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_profile_projection *projection = NULL;
        CHECK(litryn_authored_result_child(f->authored, body, i + config.declaration_count,
                                           &child) == LITRYN_OK);
        const litryn_authored_profile_request request = {
            .source = f->source,
            .syntax = f->syntax,
            .result = f->authored,
            .source_id = {SOURCE_ID},
            .expected_revision = litryn_source_revision(f->source),
            .expected_length = litryn_source_length(f->source),
            .root = child};
        CHECK(litryn_authored_profile_project_content(litryn_allocator_system(),
                                                      litryn_authored_handle_null(), &request,
                                                      &projection) == LITRYN_OK);
        CHECK(litryn_authored_profile_projection_disposition(projection) ==
                  LITRYN_AUTHORED_PROFILE_VALID &&
              litryn_authored_profile_projection_block_count(projection) >= 1);
        projected += litryn_authored_profile_projection_block_count(projection);
        litryn_authored_profile_projection_destroy(projection);
    }
    CHECK(projected == blocks);
    return true;
}

typedef struct paragraph_break_case
{
    bytes before, after, inserted;
    size_t text_position, caret;
    litryn_authored_edit_affinity affinity;
    litryn_authored_edit_line_ending ending;
    size_t edit_start, edit_removed, result_caret, block_count;
    break_route_expect route;
    size_t blocks; /* Projected blocks when they differ from body children. */
    bool formatted;
    bool check_origins;
    size_t first_origin_start, first_origin_length;
    size_t second_origin_start, second_origin_length;
} paragraph_break_case;

static bool run_paragraph_break_case(const paragraph_break_case *test)
{
    fixture f;
    litryn_authored_handle text = litryn_authored_handle_null();
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement measurement = {0};
    CHECK(build_fixture(&f, test->before.data, test->before.length));
    CHECK(find_text_at(&f, test->text_position, &text));
    const litryn_authored_text_edit_request request =
        paragraph_break_request(&f, text, test->caret, test->affinity, test->ending);
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            &measurement) == LITRYN_OK);
    /* The single-acquisition work oracle covers ordinary (unformatted) splits. */
    if (test->route == BREAK_MIDDLE && !test->formatted)
    {
        CHECK(split_context_work(test->before, request.selection, test->ending, &f, text,
                                 measurement));
    }
    CHECK(expect_break_plan(plan, disposition, capability, measurement, request.expected_revision,
                            test->edit_start, test->edit_removed, test->inserted,
                            test->result_caret, test->route));
    CHECK(apply_owned_plan(&f, plan, test->after.data, test->after.length, NULL));
    CHECK(expect_body_projection(&f, test->block_count,
                                 test->blocks ? test->blocks : test->block_count));
    if (test->check_origins)
    {
        litryn_authored_handle first;
        litryn_authored_handle second;
        if (test->route == BREAK_START)
        {
            CHECK(find_core_at(&f, LITRYN_AUTHORED_CORE_BLANKLINE, test->first_origin_start,
                               test->first_origin_length, &first));
            CHECK(find_paragraph_at_origin(&f, test->second_origin_start,
                                           test->second_origin_length, &second));
        }
        else if (test->route == BREAK_MIDDLE)
        {
            CHECK(find_paragraph_at_origin(&f, test->first_origin_start, test->first_origin_length,
                                           &first));
            CHECK(find_paragraph_at_origin(&f, test->second_origin_start,
                                           test->second_origin_length, &second));
        }
    }
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

/* Enter beside ordinary spaces/tabs leaves the run where it is written, ending the paragraph
 * before or starting the one after (EDITING "Enter"), the caret at the next text, from either
 * side of the run and in formatted scopes. */
static bool whitespace_paragraph_breaks(void)
{
    printf("Whitespace ParagraphBreak\n");
    const paragraph_break_case cases[] = {
        {.before = B("Hello world"),
         .after = B("Hello\n\n world"),
         .inserted = B("\n\n"),
         .caret = 5,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 5,
         .result_caret = 8,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        {.before = B("Hello world"),
         .after = B("Hello \n\nworld"),
         .inserted = B("\n\n"),
         .caret = 6,
         .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 6,
         .result_caret = 8,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        {.before = B("Hello  world"),
         .after = B("Hello  \n\nworld"),
         .inserted = B("\n\n"),
         .caret = 7,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 7,
         .result_caret = 9,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        {.before = B("Hello \t world"),
         .after = B("Hello\r\n\r\n \t world"),
         .inserted = B("\r\n\r\n"),
         .caret = 5,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF,
         .edit_start = 5,
         .result_caret = 12,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        {.before = B("a $b"),
         .after = B("a \n\n$b"),
         .inserted = B("\n\n"),
         .caret = 2,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 2,
         .result_caret = 4,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        /* A wrapper's body is inline text (LANGUAGE §12): it closes before the blank line
         * and opens again after it. */
        {.before = B("\\strong{a b}"),
         .after = B("\\strong{a}\n\n\\strong{ b}"),
         .inserted = B("}\n\n\\strong{"),
         .text_position = 8,
         .caret = 9,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 9,
         .result_caret = 21,
         .block_count = 2,
         .route = BREAK_MIDDLE,
         .formatted = true},
        {.before = B("a \\strong{b} c"),
         .after = B("a\n\n \\strong{b} c"),
         .inserted = B("\n\n"),
         .caret = 1,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 1,
         .result_caret = 4,
         .block_count = 2,
         .route = BREAK_MIDDLE,
         .formatted = true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(run_paragraph_break_case(&cases[i]));
    }
    /* Line-start punctuation has no structural meaning, so exposing it is exact. */
    const char *exposed[] = {"One = title\n", "One - item\n", "One 1. item\n", "One // note\n"};
    for (size_t i = 0; i < COUNT(exposed); ++i)
    {
        char after[32];
        CHECK(snprintf(after, sizeof(after), "One \n\n%s", exposed[i] + 4) > 0);
        const paragraph_break_case exposure = {.before = {exposed[i], strlen(exposed[i])},
                                               .after = {after, strlen(after)},
                                               .inserted = B("\n\n"),
                                               .caret = 4,
                                               .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                               .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
                                               .edit_start = 4,
                                               .result_caret = 6,
                                               .block_count = 2,
                                               .route = BREAK_MIDDLE};
        CHECK(run_paragraph_break_case(&exposure));
    }
    return true;
}

static bool paragraph_break_edges_and_middle(void)
{
    printf("Generated ParagraphBreak routes\n");
    static const unsigned char bom_before[] = {0xefu, 0xbbu, 0xbfu, 'H', 'e', 'l', 'l', 'o'};
    static const unsigned char bom_after[] = "\xef\xbb\xbf\\blankline\n\nHello";
    const paragraph_break_case cases[] = {
        {.before = B("Hello"),
         .after = B("\\blankline\n\nHello"),
         .inserted = B("\\blankline\n\n"),
         .text_position = 0,
         .caret = 0,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .result_caret = 12,
         .block_count = 2,
         .route = BREAK_START,
         .check_origins = true,
         .first_origin_length = 10,
         .second_origin_start = 12,
         .second_origin_length = 5},
        {.before = B("Hello"),
         .after = B("He\n\nllo"),
         .inserted = B("\n\n"),
         .text_position = 0,
         .caret = 2,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 2,
         .result_caret = 4,
         .block_count = 2,
         .route = BREAK_MIDDLE,
         .check_origins = true,
         .first_origin_length = 3,
         .second_origin_start = 4,
         .second_origin_length = 3},
        {.before = B("Hello"),
         .after = B("Hello\n\n\\blankline"),
         .inserted = B("\n\n\\blankline"),
         .text_position = 0,
         .caret = 5,
         .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 5,
         .result_caret = 7,
         .block_count = 2,
         .route = BREAK_END,
         .check_origins = false,
         .first_origin_length = 6,
         .second_origin_start = 6,
         .second_origin_length = 10},
        {.before = B("Hello"),
         .after = B("\\blankline\r\n\r\nHello"),
         .inserted = B("\\blankline\r\n\r\n"),
         .text_position = 0,
         .caret = 0,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF,
         .result_caret = 14,
         .block_count = 2,
         .route = BREAK_START},
        {.before = B("Hello"),
         .after = B("He\r\rllo"),
         .inserted = B("\r\r"),
         .text_position = 0,
         .caret = 2,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CR,
         .edit_start = 2,
         .result_caret = 4,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        {.before = B("Hello"),
         .after = B("Hello\r\n\r\n\\blankline"),
         .inserted = B("\r\n\r\n\\blankline"),
         .text_position = 0,
         .caret = 5,
         .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_CRLF,
         .edit_start = 5,
         .result_caret = 9,
         .block_count = 2,
         .route = BREAK_END},
        {.before = B("Hello\n"),
         .after = B("Hello\n\n\\blankline"),
         .inserted = B("\n\\blankline"),
         .text_position = 0,
         .caret = 5,
         .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 6,
         .result_caret = 7,
         .block_count = 2,
         .route = BREAK_END},
        {.before = B("\\document\n\nHello\n "),
         .after = B("\\document\n\n\\blankline\n\nHello\n "),
         .inserted = B("\\blankline\n\n"),
         .text_position = 11,
         .caret = 11,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 11,
         .result_caret = 23,
         .block_count = 2,
         .route = BREAK_START},
        {.before = B("\\document\n\nHello\n "),
         .after = B("\\document\n\nHe\n\nllo\n "),
         .inserted = B("\n\n"),
         .text_position = 11,
         .caret = 13,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 13,
         .result_caret = 15,
         .block_count = 2,
         .route = BREAK_MIDDLE},
        {.before = B("\\document\n\nHello\n "),
         .after = B("\\document\n\nHello\n\n\\blankline "),
         .inserted = B("\n\\blankline"),
         .text_position = 11,
         .caret = 16,
         .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 17,
         .result_caret = 18,
         .block_count = 2,
         .route = BREAK_END},
        {.before = B("A\n\nHello\n\nZ"),
         .after = B("A\n\n\\blankline\n\nHello\n\nZ"),
         .inserted = B("\\blankline\n\n"),
         .text_position = 3,
         .caret = 3,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 3,
         .result_caret = 15,
         .block_count = 4,
         .route = BREAK_START},
        {.before = {(const char *)bom_before, sizeof(bom_before)},
         .after = {(const char *)bom_after, sizeof(bom_after) - 1},
         .inserted = B("\\blankline\n\n"),
         .text_position = 3,
         .caret = 3,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 3,
         .result_caret = 15,
         .block_count = 2,
         .route = BREAK_START},
        /* A paragraph wholly a \\format: the new empty paragraph goes before it. */
        {.before = B("\\format{text}"),
         .after = B("\\blankline\n\n\\format{text}"),
         .inserted = B("\\blankline\n\n"),
         .text_position = 8,
         .caret = 8,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .result_caret = 20,
         .block_count = 2,
         .route = BREAK_START,
         .formatted = true},
        {.before = B("One x@note(x)\n"),
         .after = B("One x\n\n@note(x)\n"),
         .inserted = B("\n\n"),
         .text_position = 0,
         .caret = 5,
         .affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
         .ending = LITRYN_AUTHORED_EDIT_LINE_LF,
         .edit_start = 5,
         .edit_removed = 0,
         .result_caret = 7,
         .block_count = 2,
         .route = BREAK_MIDDLE}};
    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        if (!run_paragraph_break_case(&cases[i]))
        {
            fprintf(stderr, "break row=%zu\n", i);
            return false;
        }
    }
    return true;
}

static bool expect_break_unsupported(const litryn_authored_text_edit_request *request,
                                     litryn_authored_edit_capability expected)
{
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    CHECK(enter_plan_create(litryn_allocator_system(), request, &plan, &disposition, &capability,
                            NULL) == LITRYN_OK);
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == expected);
    return true;
}

/* Interpretation remains valid; Enter alone loses capability, before context allocation. */

static bool generated_paragraph_break_rejections(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_request request;
    CHECK(build_fixture(&f, "One\n-- comment\nTwo", 18));
    CHECK(find_text_at(&f, 15, &text));
    request = paragraph_break_request(&f, text, 15, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                      LITRYN_AUTHORED_EDIT_LINE_LF);
    litryn_authored_text_edit_plan *comment_plan = NULL;
    litryn_authored_edit_disposition comment_disposition;
    litryn_authored_edit_capability comment_capability;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &comment_plan,
                            &comment_disposition, &comment_capability, NULL) == LITRYN_OK);
    CHECK(comment_disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_source_edit comment_edit;
    CHECK(litryn_authored_text_edit_plan_edit(comment_plan, 0, &comment_edit) == LITRYN_OK);
    CHECK(comment_edit.start == 15 && comment_edit.delete_length == 0 &&
          comment_edit.insert_length == 2 && memcmp(comment_edit.insert, "\n\n", 2) == 0);
    CHECK(apply_owned_plan(&f, comment_plan, "One\n-- comment\n\n\nTwo", 20, NULL));
    litryn_authored_text_edit_plan_destroy(comment_plan);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "a \\* b", 6));
    CHECK(find_text_at(&f, 0, &text));
    request = paragraph_break_request(&f, text, 3, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                      LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(expect_break_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "caf\xc3\xa9", 5));
    CHECK(find_text_at(&f, 0, &text));
    request = paragraph_break_request(&f, text, 4, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                      LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(expect_break_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "a\r\nb", 4));
    CHECK(find_text_at(&f, 0, &text));
    request = paragraph_break_request(&f, text, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                      LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(expect_break_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
    destroy_fixture(&f);

    return true;
}

static bool generated_paragraph_break_failure_and_lifetime(void)
{
    const size_t positions[] = {0, 2, 5};
    const litryn_authored_edit_affinity affinities[] = {LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    fixture f;
    CHECK(build_fixture(&f, "Hello", 5));
    for (size_t route = 0; route < COUNT(positions); ++route)
    {
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = paragraph_break_request(
            &f, text, positions[route], affinities[route], LITRYN_AUTHORED_EDIT_LINE_LF);
        test_allocator_state successful = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(enter_plan_create(test_allocator_make(&successful), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
        const size_t attempts = successful.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(attempts >= 3 && allocator_balanced(&successful));
        for (size_t ordinal = 1; ordinal <= attempts; ++ordinal)
        {
            test_allocator_state state = {.fail_on_attempt = ordinal};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            disposition = LITRYN_AUTHORED_EDIT_NOOP;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            litryn_authored_edit_measurement measurement = {.text_fragments_inspected = SIZE_MAX};
            CHECK(enter_plan_create(test_allocator_make(&state), &request, &plan, &disposition,
                                    &capability, &measurement) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  measurement.text_fragments_inspected == SIZE_MAX && allocator_balanced(&state) &&
                  source_is(f.source, "Hello", 5));
        }
        plan = NULL;
        CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
        CHECK(plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE);
        litryn_authored_text_edit_plan_destroy(plan);
    }
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "Hello", 5));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 0, &text));
    const litryn_authored_text_edit_request detached = paragraph_break_request(
        &f, text, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_LINE_LF);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(enter_plan_create(litryn_allocator_system(), &detached, &plan, &disposition, &capability,
                            NULL) == LITRYN_OK);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed &&
          source_is(f.source, "He\n\nllo", 7));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_source_destroy(f.source);
    return true;
}

static bool generated_paragraph_break_histories(void)
{
    fixture f;
    char start_source[64] = "Hello";
    size_t start_length = 5;
    CHECK(build_fixture(&f, start_source, start_length));
    for (size_t iteration = 0; iteration < 3; ++iteration)
    {
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(find_text_at(&f, iteration * 12, &text));
        const litryn_authored_text_edit_request request =
            paragraph_break_request(&f, text, iteration * 12, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                    LITRYN_AUTHORED_EDIT_LINE_LF);
        CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
        memmove(start_source + 12, start_source, start_length);
        memcpy(start_source, "\\blankline\n\n", 12);
        start_length += 12;
        CHECK(apply_owned_plan(&f, plan, start_source, start_length, NULL));
        CHECK(expect_supported_body_blocks(&f, iteration + 2));
        litryn_authored_text_edit_plan_destroy(plan);
    }
    destroy_fixture(&f);

    char end_source[64] = "Hello";
    size_t end_length = 5;
    CHECK(build_fixture(&f, end_source, end_length));
    for (size_t iteration = 0; iteration < 3; ++iteration)
    {
        litryn_authored_handle text;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = paragraph_break_request(
            &f, text, 5, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_LINE_LF);
        CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                &capability, NULL) == LITRYN_OK);
        /* Each Enter at the end of "Hello" writes one more empty paragraph straight after it, the
         * caret on the new one. */
        memmove(end_source + 17, end_source + 5, end_length - 5);
        memcpy(end_source + 5, "\n\n\\blankline", 12);
        end_length += 12;
        CHECK(apply_owned_plan(&f, plan, end_source, end_length, NULL));
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE && post.start == 7);
        CHECK(expect_supported_body_blocks(&f, iteration + 2));
        litryn_authored_text_edit_plan_destroy(plan);
    }
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "abcdef", 6));
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(find_text_at(&f, 0, &text));
    litryn_authored_text_edit_request request = paragraph_break_request(
        &f, text, 3, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "abc\n\ndef", 8, NULL));
    litryn_authored_text_edit_plan_destroy(plan);
    CHECK(find_text_at(&f, 5, &text));
    request = paragraph_break_request(&f, text, 6, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                      LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "abc\n\nd\n\nef", 10, NULL));
    CHECK(expect_supported_body_blocks(&f, 3));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

static bool generated_paragraph_break_association_errors(void)
{
    fixture f;
    litryn_authored_handle text;
    CHECK(build_fixture(&f, "Hello", 5));
    CHECK(find_text_at(&f, 0, &text));
    litryn_authored_text_edit_request request = paragraph_break_request(
        &f, text, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_LINE_LF);
    litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    request.expected_revision = 0;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
          disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
    request.expected_revision = 1;
    request.source_id.value = SOURCE_ID + 1;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    request.source_id.value = SOURCE_ID;
    request.line_ending = (litryn_authored_edit_line_ending)99;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    destroy_fixture(&f);

    CHECK(build_fixture(&f, "Hello", 5));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    litryn_syntax_tree_destroy(f.syntax);
    litryn_token_stream_destroy(f.tokens);
    f.sidecar = NULL;
    f.authored = NULL;
    f.syntax = NULL;
    f.tokens = NULL;
    f.source->revision = UINT64_MAX;
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, UINT64_MAX) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, UINT64_MAX) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                            (litryn_source_id){SOURCE_ID}, &f.authored, &f.sidecar,
                                            NULL) == LITRYN_OK);
    CHECK(find_text_at(&f, 0, &text));
    request = paragraph_break_request(&f, text, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                      LITRYN_AUTHORED_EDIT_LINE_LF);
    plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
    disposition = LITRYN_AUTHORED_EDIT_NOOP;
    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    CHECK(enter_plan_create(litryn_allocator_system(), &request, &plan, &disposition, &capability,
                            NULL) == LITRYN_ERROR_LIMIT);
    CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
          disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
          litryn_source_revision(f.source) == UINT64_MAX && source_is(f.source, "Hello", 5));
    destroy_fixture(&f);

    return true;
}

static bool generated_paragraph_break_storage_variants(void)
{
    fixture f;
    litryn_authored_handle text;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(build_fixture(&f, "Hello", 5));
    litryn_authored_sidecar_destroy(f.sidecar);
    litryn_authored_result_destroy(f.authored);
    f.sidecar = NULL;
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(find_text_at(&f, 0, &text));
    const litryn_authored_text_edit_request flat = paragraph_break_request(
        &f, text, 2, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(litryn_allocator_system(), &flat, &plan, &disposition, &capability,
                            NULL) == LITRYN_OK);
    litryn_text_transition transition;
    bool changed = false;
    litryn_text_change changes[4];
    CHECK(test_plan_transition(plan, litryn_source_revision(f.source),
                               litryn_source_length(f.source), changes, 4,
                               &transition) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    CHECK(litryn_syntax_tree_update(f.syntax, f.source, f.tokens, &transition) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax,
                                     (litryn_source_id){SOURCE_ID}, &f.authored) == LITRYN_OK);
    CHECK(oracle_equal(&f, "He\n\nllo", 7));
    CHECK(expect_supported_body_blocks(&f, 2));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);

    f = (fixture){0};
    const litryn_allocator allocator = litryn_allocator_system();
    CHECK(litryn_source_create(allocator, "xHello", 6, &f.source) == LITRYN_OK);
    const litryn_source_edit fragmenting = {0, 1, NULL, 0};
    CHECK(litryn_source_apply(f.source, 1, &fragmenting, 1) == LITRYN_OK);
    CHECK(litryn_token_stream_create(allocator, &f.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(allocator, &f.syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f.tokens, f.source, 2) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 2) == LITRYN_OK);
    CHECK(litryn_authored_update_initialize(allocator, f.source, f.syntax,
                                            (litryn_source_id){SOURCE_ID}, &f.authored, &f.sidecar,
                                            NULL) == LITRYN_OK);
    CHECK(find_text_at(&f, 0, &text));
    const litryn_authored_text_edit_request fragmented = paragraph_break_request(
        &f, text, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_LINE_LF);
    CHECK(enter_plan_create(litryn_allocator_system(), &fragmented, &plan, &disposition,
                            &capability, NULL) == LITRYN_OK);
    CHECK(apply_owned_plan(&f, plan, "\\blankline\n\nHello", 17, NULL));
    CHECK(expect_supported_body_blocks(&f, 2));
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return true;
}

#include "test_generated_space_boundaries.h"
#include "test_space_continuation.h"

/* Shares the fragmented-source fixture above. */
/* Deleting the middle paragraph needs a marker. Failure while writing it must not
 * turn the operation into a deletion without a marker. */
static bool general_blankline_failures(void)
{
    static const char source[] = "\\paginate(body){One\n\nTwo\n\nThree}";
    const size_t start = sizeof("\\paginate(body){One\n\n") - 1;
    fixture f;
    CHECK(build_fixture(&f, source, sizeof(source) - 1));
    size_t attempts = 0;
    for (size_t fail = 0; fail <= attempts; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_general_edit *plan = NULL;
        const litryn_result r = litryn_general_edit_plan(
            test_allocator_make(&state), f.source, 1, f.syntax, start, start + 3, NULL, 0,
            LITRYN_GENERAL_EDIT_REPLACE, LITRYN_AUTHORED_EDIT_LINE_LF, &plan);
        if (!fail)
        {
            CHECK(r == LITRYN_OK && plan && litryn_general_edit_count(plan) == 1);
            const litryn_source_edit edit = litryn_general_edit_edits(plan)[0];
            CHECK(edit.start == start && edit.delete_length == 3 && edit.insert_length == 10 &&
                  !memcmp(edit.insert, "\\blankline", 10));
            attempts = state.attempts;
            CHECK(attempts);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !plan);
        }
        litryn_general_edit_destroy(plan);
        CHECK(allocator_balanced(&state) && litryn_source_revision(f.source) == 1 &&
              source_is(f.source, source, sizeof(source) - 1));
    }
    destroy_fixture(&f);
    return true;
}

#include "test_blankline.h"

/* Gap tests use the independent marker/profile oracle above. */
#include "test_paragraph_start.h"

static bool generated_planner_tests(void)
{
    for (size_t insertion = 0; insertion < 2; ++insertion)
    {
        const char *source = "Hello\n\\strong{ world}";
        fixture f;
        CHECK(build_fixture(&f, source, strlen(source)));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, insertion ? 6 : 5, insertion ? 0 : 1,
            insertion ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "X", 1);
        CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        CHECK(litryn_source_revision(f.source) == 1 && source_is(f.source, source, strlen(source)));
        destroy_fixture(&f);
    }
    const char *formatted_seams[] = {"a X\\strong{ b}", "a X \\emph{ b}", "\\strong{a } X b"};
    const size_t text_positions[] = {0, 0, 11};
    const size_t selections[] = {2, 2, 12};
    for (size_t i = 0; i < COUNT(formatted_seams); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, formatted_seams[i], strlen(formatted_seams[i])));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, text_positions[i], &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, selections[i], 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
        CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        CHECK(litryn_source_revision(f.source) == 1 &&
              source_is(f.source, formatted_seams[i], strlen(formatted_seams[i])));
        destroy_fixture(&f);
    }

    printf("Generated literal plans\n");
    CHECK(space_continuation_plans() && space_continuation_fragmented() &&
          space_continuation_work() && space_continuation_failures());
    CHECK(generated_literal_plans());
    CHECK(generated_punctuation_policy());
    CHECK(generated_middle_run_and_construct_neighbors());
    CHECK(generated_empty_body());
    CHECK(generated_rejections_and_noops());
    CHECK(generated_plan_lifetime_and_compaction());
    CHECK(generated_fragmented_source());
    CHECK(generated_flat_backend_plan());
    CHECK(generated_fixed_seed_literals());
    CHECK(horizontal_space_plans());
    CHECK(blankline_syntax());
    CHECK(blankline_plans());
    CHECK(blankline_failures());
    CHECK(general_blankline_failures());
    CHECK(generated_space_boundaries());
    CHECK(explicit_space_detached_plan());
    CHECK(generated_detached_plan_lifetime());
    CHECK(generated_failure_atomicity());
    CHECK(enter_inside_paragraph_plans());
    CHECK(paragraph_join_plans());
    CHECK(generated_structural_rejections());
    CHECK(generated_structural_lifetime_and_inverse());
    CHECK(generated_structural_flat_backend());
    CHECK(generated_structural_fragmented_source());
    CHECK(generated_structural_history());
    CHECK(generated_structural_failure_atomicity());
    CHECK(generated_structural_association_errors());
    CHECK(generated_strong_plans());
    CHECK(paragraph_break_edges_and_middle());
    CHECK(whitespace_paragraph_breaks());
    CHECK(generated_paragraph_break_rejections());
    CHECK(generated_paragraph_break_failure_and_lifetime());
    CHECK(generated_paragraph_break_histories());
    CHECK(generated_paragraph_break_association_errors());
    CHECK(generated_paragraph_break_storage_variants());
    return true;
}

static bool configured_deletion_domains(void)
{
    static const struct
    {
        const char *source;
        bool first, last, admitted;
    } cases[] = {
        {"\\document\nabc", false, true, true},
        {"-- before\n\\document\n\nabc\n", false, true, true},
        {"\\style(basic, font-size: 12pt)\n\\document(style: basic)\nabc", false, true, true},
        {"\\document\nabc\n\nTail", false, false, true},
        {"\\document\n\nBefore\n\nabc", false, true, true},
        {"\\document\n\nBefore\n\nabc\n\nAfter", false, false, true},
        {"\\document\n\n-- barrier\n\nabc", false, true, true},
        {"\\document\nabc\n\n-- barrier\n", false, false, true},
        {"\\document(style:)\nabc", false, true, true},
        {"outside\n\n\\document\nabc", false, true, true},
        {"\\document\nabc \\unknown{}", false, false, false},
        {"\\document\n\\paragraph{abc}", false, false, false},
        {"\\document\n\\widget{abc}", false, false, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        fixture f;
        CHECK(build_fixture(&f, cases[i].source, strlen(cases[i].source)));
        const size_t start = (size_t)(strstr(cases[i].source, "abc") - cases[i].source);
        litryn_authored_handle paragraph = litryn_authored_handle_null();
        litryn_authored_handle text;
        size_t comments = 0;
        for (litryn_authored_handle candidate = litryn_authored_handle_null();
             litryn_authored_result_next_node(f.authored, &candidate);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, candidate, &info) == LITRYN_OK);
            if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
                continue;
            for (size_t o = 0; o < info.origin_count; ++o)
            {
                litryn_authored_origin origin;
                CHECK(litryn_authored_result_origin(f.authored, candidate, o, &origin) ==
                      LITRYN_OK);
                if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.start == start)
                    paragraph = candidate;
            }
        }
        CHECK(litryn_authored_handle_is_valid(paragraph));
        for (size_t n = 0; n < litryn_syntax_tree_node_count(f.syntax); ++n)
        {
            litryn_syntax_node_info node;
            CHECK(litryn_syntax_tree_node(f.syntax, n, &node) == LITRYN_OK);
            comments += node.kind == LITRYN_SYNTAX_COMMENT ? 1u : 0u;
        }
        if (i == 6 || i == 7)
            CHECK(comments == 1);
        CHECK(litryn_authored_result_child(f.authored, paragraph, 0, &text) == LITRYN_OK);
        const litryn_authored_paragraph_text_request request = {.source = f.source,
                                                                .syntax = f.syntax,
                                                                .result = f.authored,
                                                                .source_id = {SOURCE_ID},
                                                                .expected_revision = 1,
                                                                .expected_length =
                                                                    strlen(cases[i].source),
                                                                .paragraph = paragraph,
                                                                .text = text};
        litryn_authored_delete_domain domain = {.start = SIZE_MAX};
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK(litryn_authored_delete_domain_query(litryn_allocator_system(), &request, &domain,
                                                  &capability, &work) == LITRYN_OK);
        CHECK((capability == LITRYN_AUTHORED_EDIT_CAPABLE) == cases[i].admitted);
        if (cases[i].admitted)
        {
            CHECK(domain.start == start && domain.end == start + 3 &&
                  domain.first == cases[i].first && domain.last == cases[i].last);
        }
        else
        {
            CHECK(domain.start == SIZE_MAX);
        }
        CHECK(litryn_source_revision(f.source) == 1);
        destroy_fixture(&f);
    }
    return true;
}

#include "test_edit_finalization.h"

static bool formatting_command_boundaries(void)
{
    static const struct
    {
        const char *before, *selected, *after, *post, *display;
        litryn_authored_wrapper_kind kind;
    } cases[] = {
        {"a\\space\\strong{word}", "word", "a\\space()word", "word", "a word",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\newline\\strong{word}", "word", "a\\newline()word", "word", "a\nword",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space\\emph{word}", "word", "a\\space()word", "word", "a word",
         LITRYN_AUTHORED_WRAPPER_EMPHASIS},
        {"a\\newline\\strong{word}", "word", "a\\newline()word", "word", "a\nword",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space\\strong{word}", "word", "a\\space()word", "word", "a word",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space\\strong{\\strong{word}}", "word", "a\\space()word", "word", "a word",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\strong{\\space}word", "\\space", "a\\space()word", "\\space()", "a word",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space\\strong{(word)}", "(word)", "a\\space()(word)", "(word)", "a (word)",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space\\strong{\n(word)}", "\n(word)", "a\\space\n(word)", "\n(word)", "a  (word)",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space \\strong{(word)}", "(word)", "a\\space (word)", "(word)", "a  (word)",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\space()\\strong{word}", "word", "a\\space()word", "word", "a word",
         LITRYN_AUTHORED_WRAPPER_STRONG},
        /* A comment in a space's header survives removing the wrapper after it. */
        {"a\\space(\n-- [keep]\n thin)\\strong{word}", "word", "a\\space(\n-- [keep]\n thin)word",
         "word", "a\xe2\x80\x89word", LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\strong{word}b", "word", "awordb", "word", "awordb", LITRYN_AUTHORED_WRAPPER_STRONG},
        {"a\\strong{word\\space}b", "word\\space", "aword\\space()b", "word\\space()", "aword b",
         LITRYN_AUTHORED_WRAPPER_STRONG},
    };

    for (size_t row = 0; row < COUNT(cases); ++row)
        for (size_t storage = 0; storage < 3; ++storage)
        {
            fixture f;
            CHECK(boundary_fixture(&f, cases[row].before, strlen(cases[row].before), storage));
            const size_t start =
                (size_t)(strstr(cases[row].before + (cases[row].selected[0] == '-' ? 3 : 0),
                                cases[row].selected) -
                         cases[row].before);
            litryn_authored_handle text;
            CHECK(find_text_at(&f, start, &text));
            const test_format_request request = inline_format_request(
                &f, text, start, strlen(cases[row].selected), LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            test_allocator_state counter = {0};
            CHECK(test_inline_format_plan_create(test_allocator_make(&counter), cases[row].kind,
                                                 &request, &plan, &disposition, &capability,
                                                 NULL) == LITRYN_OK);
            if (disposition != LITRYN_AUTHORED_EDIT_PREPARED)
                fprintf(stderr, "format command row=%zu capability=%d\n", row, (int)capability);
            CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE);
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
            CHECK(post.start ==
                      (size_t)(strstr(cases[row].after, cases[row].post) - cases[row].after) &&
                  post.length == strlen(cases[row].post));
            const size_t attempts = counter.attempts;
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                test_allocator_state failure = {.fail_on_attempt = fail};
                litryn_authored_text_edit_plan *failed = (void *)(uintptr_t)1;
                litryn_authored_edit_disposition d = LITRYN_AUTHORED_EDIT_NOOP;
                litryn_authored_edit_capability cap = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                litryn_authored_edit_measurement work = {.allocation_calls = 123};
                unsigned char saved[sizeof(work)];
                memcpy(saved, &work, sizeof(work));
                CHECK(test_inline_format_plan_create(test_allocator_make(&failure), cases[row].kind,
                                                     &request, &failed, &d, &cap,
                                                     &work) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(failed == (void *)(uintptr_t)1 && d == LITRYN_AUTHORED_EDIT_NOOP &&
                      cap == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET &&
                      memcmp(saved, &work, sizeof(work)) == 0 && allocator_balanced(&failure));
                failure.fail_on_attempt = 0;
                CHECK(test_inline_format_plan_create(test_allocator_make(&failure), cases[row].kind,
                                                     &request, &failed, &d, &cap,
                                                     &work) == LITRYN_OK);
                litryn_authored_text_edit_plan_destroy(failed);
                CHECK(allocator_balanced(&failure));
            }
            CHECK(litryn_source_compact(f.source, request.expected_revision) == LITRYN_OK);
            CHECK(apply_owned_plan(&f, plan, cases[row].after, strlen(cases[row].after), NULL));
            CHECK(boundary_supported_view(&f, cases[row].display, 0));
            CHECK(atomic_selection(&f, post.start, post.length));
            litryn_authored_text_edit_plan *stale = (void *)(uintptr_t)1;
            CHECK(test_inline_format_plan_create(litryn_allocator_system(), cases[row].kind,
                                                 &request, &stale, &disposition, &capability,
                                                 NULL) == LITRYN_ERROR_REVISION_MISMATCH);
            CHECK(stale == (void *)(uintptr_t)1);
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(allocator_balanced(&counter));
            destroy_fixture(&f);
        }

    const struct
    {
        const char *source;
        litryn_authored_edit_capability capability;
    } refused[] = {
        /* A header holding only a comment is empty options: removing the Strong would lose the
         * comment. */
        {"a\\space\\strong(\n-- [keep]\n ){word}",
         LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA},
        /* The group after the Strong is no input of it but a bare group (BARE_GROUP), whose
         * paragraph the profile refuses; removing the Strong would give it to `\\space`. */
        {"a\\strong{\\space}{tail}", LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE},
        /* At the root, read as code, removing the Strong would leave `--`: a comment. */
        {"a-\\strong{-}b", LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY},
    };

    for (size_t i = 0; i < COUNT(refused); ++i)
    {
        fixture f;
        const char *source = refused[i].source;
        CHECK(boundary_fixture(&f, source, strlen(source), 1));
        const char *selected = i == 0 ? "word" : i == 1 ? "\\space" : "-";
        const size_t start = (size_t)(strstr(source, i == 2 ? "{-" : selected) - source) + (i == 2);
        litryn_authored_handle text;
        CHECK(find_text_at(&f, start, &text));
        const test_format_request request = inline_format_request(&f, text, start, strlen(selected),
                                                                  LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              capability == refused[i].capability && source_is(f.source, source, strlen(source)));
        destroy_fixture(&f);
    }
    return true;
}

static bool retained_comment_locality(void)
{
    const size_t owners[] = {0, 100, 1000};
    const size_t widths[] = {1, 100, 1000};
    for (size_t w = 0; w < COUNT(widths); ++w)
    {
        litryn_authored_edit_measurement first = {0};
        for (size_t n = 0; n < COUNT(owners); ++n)
        {
            char source[12000];
            size_t at = 0;
            for (size_t i = 0; i < owners[n]; ++i)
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
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "X", 1);
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_authored_edit_measurement work;
            CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                        &capability, &work) == LITRYN_OK &&
                  capability == LITRYN_AUTHORED_EDIT_CAPABLE);
            if (n == 0)
                first = work;
            CHECK(work.source_bytes_copied == first.source_bytes_copied &&
                  work.context_bytes_inspected == first.context_bytes_inspected &&
                  work.allocation_calls == first.allocation_calls);
            /* The paragraph is found among the Content's children by a binary search: one
             * authored record more for each doubling of the paragraphs before it. */
            size_t doublings = 0;
            for (size_t count = owners[n] + 1; count > 1; count /= 2)
                ++doublings;
            CHECK(work.authored_records_inspected == first.authored_records_inspected + doublings);
            printf("retained-comment owners=%zu comment=%zu copied=%zu inspected=%zu "
                   "allocations=%zu syntax=%zu\n",
                   owners[n], widths[w], work.source_bytes_copied, work.context_bytes_inspected,
                   work.allocation_calls, work.syntax_records_inspected);
            litryn_authored_text_edit_plan_destroy(plan);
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
                for (size_t replace = 0; replace < 2; ++replace)
                {
                    char before[96];
                    char after[96];
                    snprintf(before, sizeof(before), "a\\%s%sword", atoms[atom], comments[comment]);
                    snprintf(after, sizeof(after), "a\\%s%sX%s", atoms[atom], comments[comment],
                             replace ? "ord" : "word");
                    const size_t start = strlen(before) - 4;
                    fixture f;
                    CHECK(boundary_fixture(&f, before, strlen(before), storage));
                    litryn_authored_handle text;
                    CHECK(find_text_at(&f, start, &text));
                    const litryn_authored_text_edit_request request =
                        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, start, replace,
                                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                        replace ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                        "X", 1);
                    if (atom == 0 && comment == 0)
                    {
                        litryn_authored_text_edit_request crossing = request;
                        crossing.selection.start = 1;
                        crossing.selection.length = start;
                        crossing.selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                        /* Text selected around a comment's whole line takes the comment with
                         * it (EDITING "Comment lines in text"); part of its line does not. */
                        litryn_authored_text_edit_plan *taken = NULL;
                        CHECK(expect_plan(&crossing, 1, start, (bytes)B("X"), 2,
                                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &taken));
                        litryn_authored_text_edit_plan_destroy(taken);
                        crossing.selection.length = start - 3; /* Ending inside the comment. */
                        CHECK(expect_unsupported(&crossing,
                                                 LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION));
                    }
                    litryn_authored_text_edit_plan *plan = NULL;
                    if (!expect_plan(&request, start, replace, (bytes)B("X"), start + 1,
                                     LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan))
                    {
                        fprintf(stderr,
                                "retained comment atom=%zu comment=%zu storage=%zu replace=%zu\n",
                                atom, comment, storage, replace);
                        return false;
                    }
                    if (atom == 0 && comment == 0 && storage == 1 && replace == 0)
                    {
                        test_allocator_state counter = {0};
                        litryn_authored_text_edit_plan *probe = NULL;
                        litryn_authored_edit_disposition disposition;
                        litryn_authored_edit_capability capability;
                        CHECK(test_text_plan_create(test_allocator_make(&counter), &request, &probe,
                                                    &disposition, &capability, NULL) == LITRYN_OK);
                        litryn_authored_text_edit_plan_destroy(probe);
                        CHECK(allocator_balanced(&counter));
                        for (size_t fail = 1; fail <= counter.attempts; ++fail)
                        {
                            test_allocator_state failure = {.fail_on_attempt = fail};
                            probe = (void *)(uintptr_t)1;
                            disposition = LITRYN_AUTHORED_EDIT_NOOP;
                            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                            CHECK(test_text_plan_create(test_allocator_make(&failure), &request,
                                                        &probe, &disposition, &capability,
                                                        NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
                            CHECK(probe == (void *)(uintptr_t)1 &&
                                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET &&
                                  allocator_balanced(&failure));
                            failure.fail_on_attempt = 0;
                            CHECK(test_text_plan_create(test_allocator_make(&failure), &request,
                                                        &probe, &disposition, &capability,
                                                        NULL) == LITRYN_OK);
                            litryn_authored_text_edit_plan_destroy(probe);
                            CHECK(allocator_balanced(&failure));
                        }
                    }
                    CHECK(litryn_source_compact(f.source, request.expected_revision) == LITRYN_OK);
                    CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
                    litryn_authored_text_edit_plan *stale = (void *)(uintptr_t)1;
                    litryn_authored_edit_disposition disposition;
                    litryn_authored_edit_capability capability;
                    CHECK(test_text_plan_create(litryn_allocator_system(), &request, &stale,
                                                &disposition, &capability,
                                                NULL) == LITRYN_ERROR_REVISION_MISMATCH &&
                          stale == (void *)(uintptr_t)1);
                    litryn_authored_text_edit_plan_destroy(plan);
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
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "Z", 1);
            litryn_authored_text_edit_plan *plan = NULL;
            CHECK(expect_plan(&request, start, 0, (bytes)B("Z"), start + 1,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
            char after[128];
            CHECK(snprintf(after, sizeof(after), "%.*sZ%s", (int)start, source, source + start) >
                  0);
            CHECK(apply_owned_plan(&f, plan, after, strlen(after), NULL));
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    }
    return true;
}

/* Literal-group payloads have no visual editing proof: typing inside one, or
 * at either edge, refuses before planning; Source editing stays available. */
static bool literal_body_edits(void)
{
    const char *sources[] = {"\\format(font-size: 14pt)[[Title]]\n",
                             "Lead \\strong[=[Title]=] tail\n", "Lead \\verb[[Title]] tail\n"};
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
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, offsets[o], 0,
                LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "]", 1);
            litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_PREPARED;
            litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                        &capability, NULL) == LITRYN_OK);
            if (plan != NULL || disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            {
                fprintf(stderr, "literal body edit admitted: source %zu offset %zu cap %d\n", i,
                        offsets[o], (int)capability);
                return false;
            }
            destroy_fixture(&f);
        }
        /* Prose beside a literal input in the same paragraph stays editable. */
        if (source[0] == 'L')
        {
            fixture f;
            CHECK(boundary_fixture(&f, source, strlen(source), 0));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 1, &text));
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, 1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_BEFORE_NEXT, "Z", 1);
            litryn_authored_text_edit_plan *plan = NULL;
            CHECK(expect_plan(&request, 1, 0, (bytes)B("Z"), 2, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              &plan));
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    }
    return true;
}

static bool content_attachment_edit_boundaries(void)
{
    /* A bare group in text is a syntax problem (BARE_GROUP, FRONTEND): its paragraph is recovery
     * content, which the format range refuses whatever the selection's neighbours. */
    CHECK(strong_unsupported("A{B}", 0, 0, 1, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE));
    CHECK(strong_unsupported("A {B}", 0, 0, 1, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE));
    /* A generated closer may not touch a literal group, which would become its input. */
    CHECK(strong_unsupported("A[[B]]", 0, 0, 1, LITRYN_AUTHORED_EDIT_WRAPPER_ON,
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
    /* The space before a brace belongs to the command header, outside editable text.
     * Deleting the separator before a literal group would attach it to the retained atom. */
    const char *const groups[] = {"a\\space {b}", "a\\space [[b]]", "a\\space() {b}",
                                  "a\\space() [[b]]"};
    for (size_t i = 0; i < COUNT(groups); ++i)
    {
        fixture f;
        const char *source = groups[i];
        CHECK(boundary_fixture(&f, source, strlen(source), 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const size_t space = (size_t)(strchr(source, ' ') - source);
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, space, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
        CHECK(expect_unsupported(&request,
                                 source[space + 1] == '{'
                                     ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION
                                     : LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        CHECK(source_is(f.source, source, strlen(source)));
        destroy_fixture(&f);
    }

    /* Deleting what parts a ^ or _ from a group would make a prose script of the group. */
    const char *const scripted_groups[] = {"m^a{b}", "H_a{b}"};
    for (size_t i = 0; i < COUNT(scripted_groups); ++i)
    {
        fixture f;
        const char *source = scripted_groups[i];
        CHECK(boundary_fixture(&f, source, strlen(source), 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 2, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
        CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY));
        CHECK(source_is(f.source, source, strlen(source)));
        destroy_fixture(&f);
    }

    /* A generated space command would attach a literal group; a separator keeps it prose. */
    const struct
    {
        const char *source, *payload;
        size_t start;
        bool refused;
    } literal_edges[] = {
        {"a [[b]]", " ", 2, true},        {"a [=[b]=]", " ", 2, true},
        {"a [b]", " ", 2, false},         {"a\\space[b", "[", 8, true},
        {"\\strong{a}[b", "[", 11, true}, {"\\strong{a} [b", "[", 12, false},
    };

    for (size_t i = 0; i < COUNT(literal_edges); ++i)
    {
        fixture f;
        const char *source = literal_edges[i].source;
        CHECK(boundary_fixture(&f, source, strlen(source), 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, literal_edges[i].start, &text));
        const litryn_authored_text_edit_request request =
            planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, text, literal_edges[i].start, 0,
                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, literal_edges[i].payload, 1);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        CHECK(test_text_plan_create(litryn_allocator_system(), &request, &plan, &disposition,
                                    &capability, NULL) == LITRYN_OK);
        CHECK(literal_edges[i].refused
                  ? plan == NULL &&
                        capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY
                  : plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    /* Any retained gap keeps the group independent, so the same edits are safe. */
    {
        fixture f;
        CHECK(build_fixture(&f, "A [[B]]", 7));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const test_format_request request =
            inline_format_request(&f, text, 0, 1, LITRYN_AUTHORED_EDIT_WRAPPER_ON);
        const strong_expected_edit edits[] = {{0, 0, B("\\strong{")}, {1, 0, B("}")}};
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_strong_plan(&request, edits, 2, 0, 1, 8, 1, &plan));
        CHECK(apply_owned_plan(&f, plan, "\\strong{A} [[B]]", 16, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    const char *gaps[] = {"", " ", "\n", "\n-- [keep]\n "};
    for (size_t g = 0; g < COUNT(gaps); ++g)
        for (size_t storage = 0; storage < 3; ++storage)
        {
            char source[96];
            char after[96];
            snprintf(source, sizeof(source), "\\strong{A}X%s{B}", gaps[g]);
            const int length = snprintf(after, sizeof(after), "\\strong{A}%s{B}", gaps[g]);
            fixture f;
            CHECK(boundary_fixture(&f, source, strlen(source), storage));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 10, &text));
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, 10, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, NULL, 0);
            if (g == 0)
            {
                CHECK(expect_unsupported(&request, LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK));
                CHECK(source_is(f.source, source, strlen(source)));
            }
            else
            {
                litryn_authored_text_edit_plan *plan = NULL;
                CHECK(expect_plan(&request, 10, 1, (bytes)B(""), 10,
                                  LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &plan));
                CHECK(apply_owned_plan(&f, plan, after, (size_t)length, NULL));
                litryn_authored_text_edit_plan_destroy(plan);
            }
            destroy_fixture(&f);
        }
    /* Only the inner wrapper is removed; the generic owner's inputs survive. */
    fixture f;
    const char before[] = "\\pair{\\strong{A}}{B}";
    CHECK(build_fixture(&f, before, sizeof(before) - 1));
    litryn_authored_handle text;
    CHECK(find_text_at(&f, 14, &text));
    const test_format_request request =
        inline_format_request(&f, text, 14, 1, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    CHECK(test_inline_format_plan_create_strong(litryn_allocator_system(), &request, &plan,
                                                &disposition, &capability, NULL) == LITRYN_OK);
    /* An unknown command's interior is outside the visual profile, which refuses its paragraph.
     * Source-mode envelope removal still preserves both outer groups. */
    CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE);
    const patch edits[] = {E(6, 8, ""), E(15, 1, "")};
    CHECK(apply_patch(&f, edits, 2, 0, "\\pair{A}{B}", 11, true, NULL));
    destroy_fixture(&f);
    return true;
}

static bool attached_header_edits(void)
{
    CHECK(heading_body_edits());
    CHECK(literal_body_edits());
    CHECK(content_attachment_edit_boundaries());
    CHECK(retained_comment_locality());
    CHECK(retained_comment_command_edit());
    CHECK(formatting_command_boundaries());
    /* Removing a wrapper must preserve the preceding bare atom's identity. */
    {
        fixture f;
        CHECK(boundary_fixture(&f, "a\\space\\strong{word}", 20, 0));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 15, &text));
        const test_format_request request =
            inline_format_request(&f, text, 15, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
        const strong_expected_edit edits[] = {{7, 8, B("()")}, {19, 1, B("")}};
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_strong_plan(&request, edits, 2, 7, 13, 9, 4, &plan));
        CHECK(apply_owned_plan(&f, plan, "a\\space()word", 13, NULL));
        CHECK(boundary_supported_view(&f, "a word", 0));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }

    const char *const headers[] = {"\\strong{"};
    for (size_t i = 0; i < COUNT(headers); ++i)
    {
        char before[128];
        const size_t head = strlen(headers[i]);
        const int written = snprintf(before, sizeof(before), "a %sword} b", headers[i]);
        CHECK(written > 0 && (size_t)written < sizeof(before));
        for (size_t storage = 0; storage < 3; ++storage)
        {
            fixture f;
            CHECK(boundary_fixture(&f, before, (size_t)written, storage));
            litryn_authored_handle text;
            CHECK(find_text_at(&f, 2 + head, &text));
            const test_format_request request =
                inline_format_request(&f, text, 2 + head, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
            const strong_expected_edit edits[] = {{2, head, B("")}, {6 + head, 1, B("")}};
            litryn_authored_text_edit_plan *plan = NULL;
            CHECK(expect_strong_plan(&request, edits, 2, 2, head + 5, 2, 4, &plan));
            CHECK(apply_owned_plan(&f, plan, "a word b", 8, NULL));
            CHECK(boundary_supported_view(&f, "a word b", 0));
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    }
    const char *const other_headers[] = {"\\emph{", "\\strong{"};
    for (size_t i = 0; i < COUNT(other_headers); ++i)
    {
        char before[96];
        const size_t head = strlen(other_headers[i]);
        const int length = snprintf(before, sizeof(before), "%sword}", other_headers[i]);
        fixture f;
        CHECK(length > 0 && boundary_fixture(&f, before, (size_t)length, 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, head, &text));
        const test_format_request request =
            inline_format_request(&f, text, head, 4, LITRYN_AUTHORED_EDIT_WRAPPER_OFF);
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        CHECK((i == 0 ? test_inline_format_plan_create_emphasis
                      : test_inline_format_plan_create_strong)(litryn_allocator_system(), &request,
                                                               &plan, &disposition, &capability,
                                                               &work) == LITRYN_OK);
        CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              litryn_authored_text_edit_plan_edit_count(plan) == 2);
        litryn_source_edit edit;
        CHECK(litryn_authored_text_edit_plan_edit(plan, 0, &edit) == LITRYN_OK && edit.start == 0 &&
              edit.delete_length == head && edit.insert_length == 0);
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == 0 && post.length == 4);
        CHECK(apply_owned_plan(&f, plan, "word", 4, NULL));
        CHECK(boundary_supported_view(&f, "word", 0));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    const char *const atoms[] = {"\\space", "\\space()", "\\newline", "\\newline()"};
    for (size_t i = 0; i < COUNT(atoms); ++i)
    {
        char before[128];
        const size_t atom_length = strlen(atoms[i]);
        const int written = snprintf(before, sizeof(before), "a%sb", atoms[i]);
        /* A bare name needs its existing source separator before the following word. */
        const bool bare = atoms[i][atom_length - 1] != ')';
        const int length = bare ? snprintf(before, sizeof(before), "a%s b", atoms[i]) : written;
        fixture f;
        CHECK(length > 0 && boundary_fixture(&f, before, (size_t)length, 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 1, atom_length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "", 0);
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_plan(&request, 1, atom_length, (bytes)B(""), 1,
                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT, &plan));
        CHECK(apply_owned_plan(&f, plan, bare ? "a b" : "ab", bare ? 3 : 2, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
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
            const litryn_authored_text_edit_request request = planner_request(
                &f, LITRYN_AUTHORED_EDIT_TEXT, text, start, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, payloads[i], 1);
            litryn_authored_text_edit_plan *plan = NULL;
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
            char display[] = {'a', a == 0 ? ' ' : '\n', payloads[i][0], 0};
            CHECK(boundary_supported_view(&f, display, 0));
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
        }
    }

    /* A letter typed or pasted after a sentence's dot would qualify the name with it
     * (`a\\newline.x`, test_parser's negative control): the name ends before the dot in the same
     * edit, which takes the dot in. A digit, or a space, after the dot leaves the name bare. */
    static const struct
    {
        const char *typed, *insert, *after, *display;
        size_t start, removed;
    } dotted[] = {
        {"x", "().x", "a\\newline().x", "a\n.x", 9, 1},
        {"xy", "().xy", "a\\newline().xy", "a\n.xy", 9, 1},
        {"5", "5", "a\\newline.5", "a\n.5", 10, 0},
        {" x", " x", "a\\newline. x", "a\n. x", 10, 0},
    };

    for (size_t i = 0; i < COUNT(dotted); ++i)
    {
        fixture f;
        CHECK(boundary_fixture(&f, "a\\newline.", 10, 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const size_t typed = strlen(dotted[i].typed), insert = strlen(dotted[i].insert);
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 10, 0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, dotted[i].typed, typed);
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_plan(&request, dotted[i].start, dotted[i].removed,
                          (bytes){dotted[i].insert, insert}, dotted[i].start + insert,
                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, &plan));
        CHECK(apply_owned_plan(&f, plan, dotted[i].after, strlen(dotted[i].after), NULL));
        CHECK(boundary_supported_view(&f, dotted[i].display, 0));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    /* A deletion that brings a letter next to the dot ends the name the same way. */
    {
        fixture f;
        CHECK(boundary_fixture(&f, "a\\newline. x", 12, 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 10, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "", 0);
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_plan(&request, 9, 2, (bytes)B("()."), 12, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          &plan));
        CHECK(apply_owned_plan(&f, plan, "a\\newline().x", 13, NULL));
        CHECK(boundary_supported_view(&f, "a\n.x", 0));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    /* Removing the separator must not extend a retained atom's maximal name (an underscore never
     * continues one). */
    const char *const separated[] = {"a\\space -b", "a\\space .b"};
    const char *const delimited[] = {"a\\space()-b", "a\\space().b"};
    const char *const displays[] = {"a -b", "a .b"};
    for (size_t i = 0; i < COUNT(separated); ++i)
    {
        fixture f;
        CHECK(boundary_fixture(&f, separated[i], 10, 1));
        litryn_authored_handle text;
        CHECK(find_text_at(&f, 0, &text));
        const litryn_authored_text_edit_request request = planner_request(
            &f, LITRYN_AUTHORED_EDIT_TEXT, text, 7, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, "", 0);
        litryn_authored_text_edit_plan *plan = NULL;
        CHECK(expect_plan(&request, 7, 1, (bytes)B("()"), 9, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          &plan));
        CHECK(apply_owned_plan(&f, plan, delimited[i], 11, NULL));
        CHECK(boundary_supported_view(&f, displays[i], 0));
        litryn_authored_text_edit_plan_destroy(plan);
        destroy_fixture(&f);
    }
    return true;
}

/* Backspace and Delete beside the paragraph break Enter writes in a formatting wrapper, closing it
 * before the blank line and opening it again after (`\\strong{a}⏎⏎\\strong{b}`, LANGUAGE §12:
 * an inline body holds no blank line), and inside a \\format's body across a blank line: the
 * planners a story's text uses, over the root Content's flow. A selection is a range (one cluster
 * for a character's Backspace or Delete); a collapsed row is Backspace (or Delete, `forward`) at a
 * paragraph's edge. Bytes and caret are exact; a NULL `after` refuses with the bytes kept. */
typedef struct wrapped_deletion
{
    const char *before, *after;
    size_t start, length;
    bool forward;
    size_t caret;
    litryn_authored_edit_affinity affinity;
} wrapped_deletion;

/* The Text holding the byte after `position` (`after`), or the byte before it. */
static bool text_beside(const fixture *f, size_t position, bool after, litryn_authored_handle *out)
{
    for (litryn_authored_handle handle = litryn_authored_handle_null();
         litryn_authored_result_next_node(f->authored, &handle);)
    {
        litryn_authored_node_info info;
        litryn_authored_origin whole;
        if (litryn_authored_result_node(f->authored, handle, &info) != LITRYN_OK ||
            info.kind != LITRYN_AUTHORED_TEXT ||
            litryn_edit_node_whole(f->authored, handle, &whole) != LITRYN_OK)
        {
            continue;
        }
        const size_t byte = after ? position : position - 1;
        if (byte >= whole.start && byte < whole.start + whole.length)
        {
            *out = handle;
            return true;
        }
    }
    return false;
}

static bool run_wrapped_deletion(const wrapped_deletion *c, size_t row)
{
    fixture f;
    CHECK(build_fixture(&f, c->before, strlen(c->before)));
    litryn_authored_handle body, first, last;
    CHECK(find_body(&f, &body));
    const bool collapsed = !c->length;
    CHECK(text_beside(&f, c->start, collapsed ? !c->forward : true, &first));
    CHECK(text_beside(&f, c->start + c->length, collapsed ? !c->forward : false, &last));
    const litryn_authored_text_edit_request r =
        planner_request(&f, LITRYN_AUTHORED_EDIT_TEXT, first, c->start, c->length,
                        collapsed && c->forward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                        collapsed && !c->forward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                 : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                        NULL, 0);
    /* A range's projection is windowed, as the range planner's is. */
    const litryn_authored_content_scope scope = {.content = body,
                                                 .records = 100000,
                                                 .bytes = 1000000,
                                                 .windowed = !collapsed,
                                                 .window_start = c->start,
                                                 .window_end = c->start + c->length};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement work;
    if (collapsed)
    {
        CHECK(litryn_authored_content_structure_plan_create(
                  litryn_allocator_system(), &r, scope,
                  c->forward ? LITRYN_AUTHORED_CONTENT_DELETE_FORWARD
                             : LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD,
                  &plan, &disposition, &capability, &work) == LITRYN_OK);
    }
    else
    {
        /* As the range planner tries them: the flow's, then one Text's. */
        bool applies = false;
        CHECK(litryn_authored_flow_delete_plan(litryn_allocator_system(), &r, last, scope, &applies,
                                               &plan, &disposition, &capability,
                                               &work) == LITRYN_OK);
        if (!applies && litryn_authored_handle_equal(first, last))
        {
            CHECK(litryn_authored_content_text_plan_create(litryn_allocator_system(), &r, scope,
                                                           &plan, &disposition, &capability,
                                                           &work) == LITRYN_OK);
        }
        else if (!applies)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
    }
    if (!c->after || !plan)
    {
        if (c->after || plan)
        {
            fprintf(stderr, "wrapped deletion row %zu: %s (capability %d)\n", row,
                    plan ? "planned" : "refused", (int)capability);
            litryn_authored_text_edit_plan_destroy(plan);
            destroy_fixture(&f);
            return false;
        }
        CHECK(disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        CHECK(oracle_equal(&f, c->before, strlen(c->before)));
        destroy_fixture(&f);
        return true;
    }
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    litryn_authored_edit_caret caret;
    CHECK(test_plan_caret(plan, &caret) == LITRYN_OK);
    /* The bytes the plan's edits leave, before it commits. */
    char actual[256];
    size_t length = 0, at = 0;
    for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        CHECK(litryn_authored_text_edit_plan_edit(plan, i, &edit) == LITRYN_OK);
        CHECK(edit.start >= at && length + (edit.start - at) + edit.insert_length < sizeof(actual));
        memcpy(actual + length, c->before + at, edit.start - at);
        length += edit.start - at;
        if (edit.insert_length)
        {
            memcpy(actual + length, edit.insert, edit.insert_length);
        }
        length += edit.insert_length;
        at = edit.start + edit.delete_length;
    }
    CHECK(length + strlen(c->before + at) < sizeof(actual));
    strcpy(actual + length, c->before + at);
    const bool exact =
        !strcmp(actual, c->after) && caret.position == c->caret && caret.affinity == c->affinity;
    if (!exact)
    {
        fprintf(stderr, "wrapped deletion row %zu: [%s] caret %zu/%d, expected [%s] %zu/%d\n", row,
                actual, caret.position, (int)caret.affinity, c->after, c->caret, (int)c->affinity);
    }
    else
    {
        litryn_authored_update_reason reason;
        CHECK(apply_owned_plan(&f, plan, c->after, strlen(c->after), &reason));
    }
    litryn_authored_text_edit_plan_destroy(plan);
    destroy_fixture(&f);
    return exact;
}

static bool wrapped_flow_deletions(void)
{
#define WD_AFTER LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
#define WD_BEFORE LITRYN_AUTHORED_EDIT_BEFORE_NEXT
    /* "Hej med" 0-6, `\strong{` 7-14, " dig. H" 15-21, `}` 22, the break 23-24 (CRLF 23-26),
     * `\strong{` 25-32, "v" 33. */
#define WD(name, between) "Hej med\\" name "{ dig. H" between "v}ordan g\xc3\xa5r?"
    static const wrapped_deletion rows[] = {
        /* A space in either paragraph, as in unwrapped text. */
        {WD("strong", "}\n\n\\strong{"), "Hej med\\strong{dig. H}\n\n\\strong{v}ordan g\xc3\xa5r?",
         15, 1, false, 15, WD_BEFORE},
        {WD("strong", "}\n\n\\strong{"), "Hej med\\strong{ dig.H}\n\n\\strong{v}ordan g\xc3\xa5r?",
         20, 1, false, 20, WD_BEFORE},
        /* Joining back: Backspace before "v", Delete after "H" (the inverse of Enter) join the
         * two wrappers of one kind into one. */
        {WD("strong", "}\n\n\\strong{"), "Hej med\\strong{ dig. Hv}ordan g\xc3\xa5r?", 33, 0, false,
         22, WD_AFTER},
        {WD("strong", "}\n\n\\strong{"), "Hej med\\strong{ dig. Hv}ordan g\xc3\xa5r?", 22, 0, true,
         22, WD_AFTER},
        {WD("strong", "}\r\n\r\n\\strong{"), "Hej med\\strong{ dig. Hv}ordan g\xc3\xa5r?", 35, 0,
         false, 22, WD_AFTER},
        {WD("emph", "}\n\n\\emph{"), "Hej med\\emph{ dig. Hv}ordan g\xc3\xa5r?", 29, 0, false, 20,
         WD_AFTER},
        {WD("strike", "}\n\n\\strike{"), "Hej med\\strike{ dig. Hv}ordan g\xc3\xa5r?", 22, 0, true,
         22, WD_AFTER},
        /* Nested wrappers pair outermost first; different kinds stay apart. */
        {"a \\strong{b \\emph{c}}\n\n\\strong{\\emph{d} e}", "a \\strong{b \\emph{cd} e}", 37, 0,
         false, 19, WD_AFTER},
        {"a \\strong{b}\n\n\\emph{c} d", "a \\strong{b}\\emph{c} d", 20, 0, false, 11, WD_AFTER},
        /* Spans as Enter splits them join back as one where their headers are the same bytes,
         * any weight's (LANGUAGE §6: 620 plans as 700's); a space in either half is deleted in
         * a window of the span, as in unwrapped text. Other headers stay apart. */
        {WD("format(font-weight: 620)", "}\n\n\\format(font-weight: 620){"),
         "Hej med\\format(font-weight: 620){dig. H}\n\n\\format(font-weight: 620){v}ordan "
         "g\xc3\xa5r?",
         33, 1, false, 33, WD_BEFORE},
        {WD("format(font-weight: 620)", "}\n\n\\format(font-weight: 620){"),
         "Hej med\\format(font-weight: 620){ dig. Hv}ordan g\xc3\xa5r?", 69, 0, false, 40,
         WD_AFTER},
        {WD("underline", "}\n\n\\underline{"), "Hej med\\underline{ dig. Hv}ordan g\xc3\xa5r?", 25,
         0, true, 25, WD_AFTER},
        {"a \\format(font-weight: 700){b}\n\n\\format(font-weight:700){c} d",
         "a \\format(font-weight: 700){b}\\format(font-weight:700){c} d", 57, 0, false, 29,
         WD_AFTER},
        {"a \\strong{\\underline{b}}\n\n\\strong{\\underline{c}} d",
         "a \\strong{\\underline{bc}} d", 45, 0, false, 22, WD_AFTER},
        /* In a \\block's body as in root text, Backspace and Delete, nested too. */
        {"\\block{x \\strong{ab}\n\n\\strong{cd} y}", "\\block{x \\strong{abcd} y}", 30, 0, false,
         19, WD_AFTER},
        {"\\block{x \\strong{ab}\n\n\\strong{cd} y}", "\\block{x \\strong{abcd} y}", 19, 0, true,
         19, WD_AFTER},
        /* There, as at the root, wrappers of different kinds stay apart, the caret at the end of
         * the earlier paragraph's text; whitespace hidden at either paragraph's edge would show:
         * refused. Nested pairs join while they match. */
        {"\\block{x \\strong{ab}\n\n\\emph{cd} y}", "\\block{x \\strong{ab}\\emph{cd} y}", 28, 0,
         false, 19, WD_AFTER},
        {"\\block{x \\strong{ab}\n\n\\emph{cd} y}", "\\block{x \\strong{ab}\\emph{cd} y}", 19, 0,
         true, 19, WD_AFTER},
        {"\\block{x \\strong{ab }\n\n\\emph{cd} y}", NULL, 29, 0, false, 0, WD_BEFORE},
        {"\\block{x \\strong{ab}\n\n\\emph{ cd} y}", NULL, 19, 0, true, 0, WD_BEFORE},
        {"\\block{x \\strong{\\emph{ab}}\n\n\\strong{\\strike{cd}} y}",
         "\\block{x \\strong{\\emph{ab}\\strike{cd}} y}", 45, 0, false, 25, WD_AFTER},
        {"\\block{x \\strong{\\emph{ab }}\n\n\\strong{\\strike{cd}} y}", NULL, 46, 0, false, 0,
         WD_BEFORE},
        /* A blank line inside a wrapper or a span is refused at lowering: no plan. */
        {"a \\strong{b\n\nc} d", NULL, 13, 0, false, 0, WD_BEFORE},
        /* An empty wrapper between the break and the caret is passed through (the flow join
         * looks inside an inline scope on the way); one holding a space, which would show,
         * refuses. */
        {"\\block{ab\n\n\\strong{}cd}", "\\block{ab\\strong{}cd}", 20, 0, false, 9, WD_AFTER},
        {"\\block{ab\n\n\\strong{ }cd}", NULL, 21, 0, false, 0, WD_BEFORE},
        {"\\block{a\n\n\\strong{b}}", "\\block{a\\strong{b}}", 18, 0, false, 8, WD_AFTER},
        /* A blank line in an inline body is a lowering error: no flow plan treats it as a
         * paragraph break. */
        {"\\block{x \\strong{a\n\nb} y}", NULL, 20, 0, false, 0, WD_BEFORE},
        {"\\block{x \\strong{a\n\nb} y}", NULL, 17, 4, false, 0, WD_BEFORE},
        {"\\block{x \\strong{a\n\nb} y}", NULL, 17, 1, false, 0, WD_BEFORE},
        {"a \\format(font-weight:700){b\n\nc} d", NULL, 30, 0, false, 0, WD_BEFORE},
    };
#undef WD
#undef WD_AFTER
#undef WD_BEFORE
    bool passed = true;
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        passed = run_wrapped_deletion(&rows[i], i) && passed;
    }
    CHECK(passed);
    puts("PASS deletion inside a wrapper across its paragraph break");
    return true;
}

/* An atom the planners write ends its name with LITRYN_EDIT_NAME_END only where what follows
 * would continue the name, make it qualified or attach to it, a hyphen always and a dot before a
 * letter (LANGUAGE "Tokens"); before anything else, a sentence's dot included, it is bare. */
static bool written_atom_name_ends(void)
{
    static const struct
    {
        int next, after;
        bool needed;
    } ends[] = {
        {'a', -1, true},   {'Z', -1, true},   {'7', -1, true},    {'(', -1, true},
        {'{', -1, true},   {'[', -1, true},   {'-', -1, true},    {'-', ' ', true},
        {'.', 'x', true},  {'.', 'X', true},  {'.', -1, false},   {'.', ' ', false},
        {'.', '5', false}, {'.', '.', false}, {'.', '\n', false}, {' ', 'a', false},
        {'\n', -1, false}, {'\r', -1, false}, {'}', -1, false},   {'\\', -1, false},
        {',', -1, false},  {')', -1, false},  {-1, -1, false},    {0xc3, -1, false},
    };

    for (size_t i = 0; i < COUNT(ends); ++i)
    {
        CHECK(litryn_edit_name_needs_end(ends[i].next, ends[i].after) == ends[i].needed);
    }

    static const struct
    {
        const char *written;
        int next, after;
        const char *kept;
        size_t mark, moved;
    } rows[] = {
        /* Before the source: a letter, a hyphen or a dot before a letter keeps the end, a space,
         * a line end, a sentence's dot, a brace or the end drop it. */
        {"a\\newline()", 'b', -1, "a\\newline()", 11, 11},
        {"a\\newline()", ' ', -1, "a\\newline", 11, 9},
        {"a\\newline()", '}', -1, "a\\newline", 11, 9},
        {"a\\newline()", -1, -1, "a\\newline", 11, 9},
        {"a\\newline()", '-', -1, "a\\newline()", 11, 11},
        {"a\\newline()", '.', 'x', "a\\newline()", 11, 11},
        {"a\\newline()", '.', ' ', "a\\newline", 11, 9},
        {"a\\newline()", '.', -1, "a\\newline", 11, 9},
        {"a\\newline()", ',', -1, "a\\newline", 11, 9},
        /* Within the bytes: the written text decides. */
        {"a\\newline()b", -1, -1, "a\\newline()b", 11, 11},
        {"a\\newline()\\newline()\\space()b", -1, -1, "a\\newline\\newline\\space()b", 21, 17},
        {"\\blankline()\n\n", 'x', -1, "\\blankline\n\n", 0, 0},
        {"\n\n\\blankline()", '}', -1, "\n\n\\blankline", 2, 2},
        {"a\\newline()-", ' ', -1, "a\\newline()-", 13, 13},
        {"a\\newline().", ' ', -1, "a\\newline.", 13, 11},
        {"a\\newline().x", -1, -1, "a\\newline().x", 13, 13},
        {"a\\newline().", 'x', -1, "a\\newline().", 13, 13},
        {"a\\newline()!", ' ', -1, "a\\newline!", 13, 11},
        {"\\space()", -1, -1, "\\space", 8, 6},
        {"\\tab() ", -1, -1, "\\tab ", 7, 5},
        /* Escaped text is never an atom, nor another command. */
        {"\\\\newline()", -1, -1, "\\\\newline()", 0, 0},
        {"\\\\\\newline()", -1, -1, "\\\\\\newline", 0, 0},
        {"\\strong()", -1, -1, "\\strong()", 9, 9},
        /* A mark inside a dropped end moves to where it was. */
        {"\\newline()", -1, -1, "\\newline", 9, 8},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        unsigned char written[64];
        size_t length = strlen(rows[i].written);
        memcpy(written, rows[i].written, length);
        size_t mark = rows[i].mark;
        litryn_edit_end_atoms(written, &length, rows[i].next, rows[i].after, &mark);
        CHECK(length == strlen(rows[i].kept) && memcmp(written, rows[i].kept, length) == 0 &&
              mark == rows[i].moved);
    }
    puts("PASS a written atom ends its name only where text would continue or attach to it");
    return true;
}

/* The answer for every pair of bytes after an atom's name (-1 past the end), as
 * tests/fixtures/name_end.inc records it, which the page's atomSource is tested against too:
 * a line for each next byte, its answer once when the byte after it changes nothing, else one for
 * each byte after it. A change to either side alone fails one of the two tests. */
static bool written_atom_name_ends_everywhere(void)
{
    static const char recorded[] =
#include "fixtures/name_end.inc"
        ;
    static char table[257 * 266];
    size_t at = 0;
    for (int next = -1; next < 256; ++next)
    {
        bool uniform = true;
        for (int after = -1; after < 256; ++after)
        {
            uniform = uniform && litryn_edit_name_needs_end(next, after) ==
                                     litryn_edit_name_needs_end(next, -1);
        }
        at += (size_t)snprintf(table + at, sizeof(table) - at, "%d ", next);
        for (int after = -1; after < (uniform ? 0 : 256); ++after)
        {
            table[at++] = litryn_edit_name_needs_end(next, after) ? '1' : '0';
        }
        table[at++] = '\n';
    }
    table[at] = 0;
    if (strcmp(table, recorded))
    {
        /* What the fixture records, to write there when the rule changes on purpose. */
        for (const char *line = table; *line;)
        {
            const char *end = strchr(line, '\n');
            printf("\"%.*s\\n\"\n", (int)(end - line), line);
            line = end + 1;
        }
    }
    CHECK(!strcmp(table, recorded));
    puts("PASS every byte pair after an atom's name is answered as the page's fixture records");
    return true;
}

static bool all_tests(void)
{
    CHECK(written_atom_name_ends());
    CHECK(written_atom_name_ends_everywhere());
    CHECK(attached_header_edits());
    CHECK(paragraph_position_validation() && paragraph_start_plans() &&
          paragraph_start_lifetime() && paragraph_start_work());
    CHECK(edit_finalization_structural());
    CHECK(edit_finalization_bytes());
    CHECK(edit_finalization_variable_batch());
    CHECK(edit_finalization_validation());
    CHECK(edit_finalization_literal_planner());
    CHECK(configured_deletion_domains());
    CHECK(primary_cases());
    CHECK(shared_variants());
    CHECK(counterexamples());
    CHECK(profile_probes());
    CHECK(generated_planner_tests());
    CHECK(wrapped_flow_deletions());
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
    if (argc == 2 && strcmp(argv[1], "--wrapped-deletion") == 0)
        return wrapped_flow_deletions() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--substring-format") == 0)
        return substring_format_plans() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--position-validation") == 0)
    {
        return paragraph_position_validation() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--paragraph-start") == 0)
    {
        return paragraph_position_validation() && paragraph_start_plans() &&
                       paragraph_start_lifetime() && paragraph_start_work()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    }

    if (argc == 2 && strcmp(argv[1], "--blankline") == 0)
    {
        return blankline_syntax() && blankline_plans() && blankline_failures() &&
                       general_blankline_failures()
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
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
