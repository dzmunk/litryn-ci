#include "authored_check.h"
#include "authored_reuse_hooks.h"
#include "authored_update.h"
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
    CHECK(litryn_source_apply(f->source, revision, &edit, 1) == LITRYN_OK);
    if (litryn_source_revision(f->source) == revision)
        return true;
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
        fprintf(stderr, "batch expected reason %d got %d regions=%zu parser_full=%d root=%d\n",
                expected_reason, (int)m.reason, evidence->region_count, evidence->full_fallback,
                evidence->root_issues);
        for (size_t i = 0; i < evidence->region_count; ++i)
        {
            const litryn_syntax_evidence_region r =
                litryn_syntax_evidence_regions_const(evidence)[i];
            size_t first;
            size_t selected;
            size_t visits = 0;
            bool safe;
            (void)litryn_authored_reuse_select(f->result, r.old_start, r.old_length, &first,
                                               &selected, &safe, &visits);
            fprintf(stderr,
                    "  r%zu bytes=%zu/%zu -> %zu/%zu records=%zu..%zu select=%zu/%zu safe=%d\n", i,
                    r.old_start, r.old_length, r.new_start, r.new_length, r.new_first, r.new_end,
                    first, selected, safe);
        }
    }
    CHECK(expected_reason < 0 || (int)m.reason == expected_reason);
    CHECK(m.evidence_regions == evidence->region_count);
    if (out_regions != NULL)
        *out_regions = evidence->region_count;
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
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));
    CHECK(step(&f, find_bytes(&f, "Body") + 1, 1, "od", 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    CHECK(step(&f, 0, litryn_source_length(f.source), initial, sizeof(initial) - 1, -1, NULL));
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));
    CHECK(step(&f, 1, 1, "o", 1, LITRYN_AUTHORED_UPDATE_LOCAL, NULL));
    const char definition[] = "\\tokens(body: 12pt)\n";
    CHECK(step(&f, 0, 0, definition, sizeof(definition) - 1, -1, NULL));
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));
    CHECK(step(&f, 0, sizeof(definition) - 1, "", 0, -1, NULL));
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));
    CHECK(step(&f, 0, 0, "-- comment\n", 11, -1, NULL));
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));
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
        "Before.\n\nAfter.",
    };
    const size_t counts[] = {0, 1, 1, 1, 1, 2, 1, 1, 1, 0, 1, 0};
    const bool valid[] = {false, true,  true,  true,  false, false,
                          false, false, false, false, true,  false};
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
        CHECK(step(&f, a, old - a - tail, states[i] + a, next - a - tail, -1, NULL));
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
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));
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
    CHECK(step(&f, find_bytes(&f, "Keep"), 4, "Retain", 6, -1, &measurement));
    CHECK(measurement.full_lower_calls == 1);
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
        CHECK(measurement.full_lower_calls == 0 && litryn_authored_sidecar_reusable(f.sidecar));
        CHECK(step(&f, 0, sizeof(definition) - 1, "", 0, -1, NULL));
        CHECK(litryn_authored_sidecar_reusable(f.sidecar));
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
        CHECK(step_batch(&f, edits, 2, -1, &regions, &measurement));
        CHECK(measurement.reason != LITRYN_AUTHORED_UPDATE_LOCAL &&
              measurement.full_lower_calls == 1);
        CHECK(step(&f, 0, 10, "", 0, -1, NULL));
        CHECK(litryn_authored_sidecar_reusable(f.sidecar));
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

/* A heading's site issue depends on siblings on its line: incremental lowering
 * must agree with full lowering as text is added to and removed from that line. */
static bool heading_site_updates(void)
{
    const char *sources[] = {"A\n\\heading(level: 1){X}\nB",
                             "\\story(s,through:[]){\\heading(level: 2){X}}"};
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
    CHECK(litryn_authored_sidecar_reusable(f.sidecar));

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

/* The handles of the tree in preorder, children then entries, at most `capacity`; their count. */
static size_t preorder_handles(const litryn_authored_result *r, litryn_u32 *out, size_t capacity)
{
    litryn_authored_handle stack[256];
    size_t depth = 0;
    size_t count = 0;
    stack[depth++] = litryn_authored_result_root(r);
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
        CHECK(m.body_spliced && m.full_lower_calls == 0 && m.body_span_count == 6 && m.body_paired);
        for (size_t i = 0; i < 6; ++i)
        {
            CHECK(m.body_spans[i].first == i && m.body_spans[i].count == 1 &&
                  m.body_spans[i].made == 1 && m.body_spans[i].change_first == i &&
                  m.body_spans[i].change_count == 1);
        }
    }
    /* Two carets: a letter in paragraph 1 and a break in paragraph 4, which makes two. */
    {
        const litryn_source_edit edits[2] = {{find_bytes(&f, "Para 1") + 4, 0, "x", 1},
                                             {find_bytes(&f, "Para 4 of") + 6, 1, "\n\n", 2}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == 2 && !m.body_paired);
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
    /* Emptying the first paragraph and the last together: their bytes join the gaps. */
    {
        const size_t first = find_bytes(&f, "APara 0");
        const size_t last = find_bytes(&f, "Para 5 of the brook.");
        const litryn_source_edit edits[2] = {{first, sizeof("APara 0B of the brook.") - 1, "", 0},
                                             {last, sizeof("Para 5 of the brook.") - 1, "", 0}};
        CHECK(step_batch(&f, edits, 2, LITRYN_AUTHORED_UPDATE_LOCAL, NULL, &m));
        CHECK(m.body_spliced && m.body_span_count == 2 && m.body_spans[0].made == 0 &&
              m.body_spans[1].made == 0);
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

static bool all_tests(void)
{
    CHECK(story_edits_lower_only_their_declaration());
    CHECK(story_edits_lower_only_their_paragraphs());
    CHECK(story_paragraph_edits_keep_handles());
    CHECK(story_edits_in_several_paragraphs_splice_each());
    CHECK(body_endpoint_updates());
    CHECK(story_shape_edits_match_full_lowering());
    CHECK(heading_site_updates());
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
