#include "answered_call.h"
#include "command_fixture.h"
#include "realization_checks.h"
#include <stdint.h>

#include "binding_order_checks.h"
#include "preamble_checks.h"

static litryn_assembly_request assembly_request(const fixture *f)
{
    const litryn_content_realize_request defaults = realization_request(NULL);
    return (litryn_assembly_request){
        .document = {.source = f->source, .authored = f->authored, .source_id = source_id},
        .revision = litryn_source_revision(f->source),
        .source_length = litryn_source_length(f->source),
        .identity = 913,
        .calls = 100,
        .limits = defaults.limits};
}

static bool assembled(const char *source, const char *first, const char *second, unsigned mode)
{
    fixture f;
    CHECK(create(&f, source, mode == 3 ? 2 : mode));
    CHECK(preamble_source(&f, source, mode));
    litryn_assembly_request request = assembly_request(&f);
    litryn_content_assembly *assembly = NULL;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &request, &assembly) ==
          LITRYN_OK);
    litryn_content_value *values[16] = {0};
    litryn_command_binding *bound[16] = {0};
    size_t count = 0;
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome;
    const litryn_command_field field = {
        .name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true};
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, &outcome,
                                          &signature) == LITRYN_OK &&
          outcome == LITRYN_COMMAND_BOUND);
    litryn_assembly_report report;
    for (;;)
    {
        const litryn_result status = litryn_content_assembly_next(assembly, &report);
        if (status != LITRYN_OK || (report.outcome != LITRYN_ASSEMBLY_COMPLETE &&
                                    report.outcome != LITRYN_ASSEMBLY_NEEDS_CALL))
            fprintf(stderr, "assembly source=%s status=%d outcome=%d subject=%u\n", source, status,
                    report.outcome, report.subject.index);
        CHECK(status == LITRYN_OK);
        if (report.outcome == LITRYN_ASSEMBLY_COMPLETE)
            break;
        CHECK(report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL && count < 16);
        litryn_command_bind_request q = binding_request(&f, "b", signature);
        q.invocation = report.subject;
        q.identity = 1 + count;
        litryn_command_report binding;
        CHECK(litryn_command_bind(litryn_allocator_system(), &q, &binding) == LITRYN_OK &&
              binding.outcome == LITRYN_COMMAND_BOUND);
        bound[count] = binding.result;
        litryn_command_input input;
        litryn_command_field descriptor;
        CHECK(litryn_command_binding_input(binding.result, 0, &descriptor, &input) == LITRYN_OK);
        const litryn_content_binding body = {
            .source = f.source, .authored = f.authored, .reference = input.value.as.content};
        answered_call call;
        litryn_content_builder *builder;
        const litryn_content_limits limits = {16000000, 1000, 1000, 100000, 1000};
        CHECK(answer_begin(&request.document, count, report.subject, &call) &&
              answer_builder(&call, limits, &builder));
        litryn_content_handle leaf;
        litryn_content_handle root;
        litryn_content_outcome o;
        CHECK(litryn_content_authored(builder, &body, &o, &leaf) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_presentation(builder, LITRYN_CONTENT_STRONG, leaf, NULL, 0, &o,
                                          &root) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        CHECK(litryn_content_finish(builder, root, &o, &values[count]) == LITRYN_OK &&
              o == LITRYN_CONTENT_BUILT);
        litryn_content_builder_destroy(builder);
        litryn_assembly_answer answer = answer_of(values[count], &body, 1);
        answer.inputs = binding.result;
        CHECK(litryn_content_assembly_supply(assembly, &answer) == LITRYN_OK);
        ++count;
    }
    litryn_content_realize_request realize = realization_request(NULL);
    realize.assembly = assembly;
    realize.document = &request.document;
    litryn_content_realize_report realized;
    CHECK(litryn_content_realize(litryn_allocator_system(), &realize, &realized) == LITRYN_OK);
    if (realized.outcome != LITRYN_CONTENT_REALIZED)
        fprintf(stderr, "realization source=%s outcome=%d type=%d subject=%u\n", source,
                realized.outcome, realized.typography_outcome, realized.authored_subject.index);
    CHECK(realized.outcome == LITRYN_CONTENT_REALIZED);
    CHECK(realization_text(realized.result, first, second));
    CHECK(preamble_mappings(realized.result, source));
    litryn_content_assembly_destroy(assembly);
    litryn_command_signature_destroy(signature);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_content_destroy(values[i]);
        litryn_command_binding_destroy(bound[i]);
    }
    destroy(&f);
    CHECK(realization_text(realized.result, first, second));
    litryn_content_realization_destroy(realized.result);
    return true;
}

static bool flow(void)
{
    const struct
    {
        const char *source, *first, *second;
    } cases[] = {
        {"Before\n\\b{important words}\nafter.", "Before important words after.", NULL},
        {"Before \\b{A.\n\nB.} after.", "Before A.", "B. after."},
        {"a \\b{ b} c", "a b c", NULL},
        {"Before\n\\lua{}\nafter.", "Before after.", NULL},
        {"Before\n\n\\lua{}\n\nafter.", "Before", "after."},
        {"\\b{A}\n\n\\b{B}", "A", "B"},
        {"\\b{\\b{A}}", "A", NULL},
        {"Before\r\n\\b{words}\r\nafter.", "Before words after.", NULL},
        {"Before\r\\b{words}\rafter.", "Before words after.", NULL},
        {"Before\n--\n--\n-- note\n--\n\\b{words}\nafter.", "Before words after.", NULL},
        {"Before\n\\b{words}\n-- note\n--\n--\nafter.", "Before words after.", NULL},
        {"\\style(basic, font-size: 12pt)\n\\document(style: basic)\nBefore\n\\b{words}\nafter.",
         "Before words after.", NULL},
        {"a \\strong{ b} c", "a b c", NULL},
        {"\\strong{A.}\n\n\\strong{B.}", "A.", "B."},
        {"\\format{A.}\n\n\\format{B.}", "A.", "B."},
        {"\\lua{}", "", NULL},
        {"", "", NULL},
        {"Text.", "Text.", NULL},
        {"\nText.", "Text.", NULL},
        {" \t-- comment\r\nText.", "Text.", NULL},
        {" \xef\xbb\xbf"
         "Text.",
         "\xef\xbb\xbf"
         "Text.",
         NULL},
        {"\\b{\xef\xbb\xbf"
         "Text.}",
         "\xef\xbb\xbf"
         "Text.",
         NULL}};

    for (unsigned mode = 0; mode < 4; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
            for (unsigned bom = 0; bom < 2; ++bom)
            {
                char source[4096];
                CHECK(snprintf(source, sizeof(source), "%s%s", bom ? "\xef\xbb\xbf" : "",
                               cases[i].source) > 0 ||
                      cases[i].source[0] == '\0');
                CHECK(assembled(source, cases[i].first, cases[i].second, mode));
            }
    puts("PASS native document assembly: source boundaries, independent call namespaces, nested "
         "calls, BOM-only/preamble/interior data, exact offsets, LF/CRLF/CR and "
         "canonical/reusable/fragmented/compacted storage");
    return true;
}

static bool preamble_admission(void)
{
    const char *invalid[] = {"\xef", "\xef\xbb", "\xef\xbbX"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < 3; ++i)
        {
            fixture f;
            CHECK(create(&f, invalid[i], mode));
            litryn_assembly_request q = assembly_request(&f);
            litryn_content_assembly *a;
            litryn_assembly_report report;
            CHECK(litryn_content_assembly_create(litryn_allocator_system(), &q, &a) == LITRYN_OK &&
                  litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                  report.outcome == LITRYN_ASSEMBLY_COMPLETE);
            litryn_content_realize_request r = realization_request(NULL);
            r.assembly = a;
            r.document = &q.document;
            litryn_content_realize_report result;
            /* A partial byte order mark is bytes no UTF-8 holds: it realizes, one U+FFFD standing
             * in for its run (LANGUAGE "Problems and their stand-ins"). */
            CHECK(litryn_content_realize(litryn_allocator_system(), &r, &result) == LITRYN_OK &&
                  result.outcome == LITRYN_CONTENT_REALIZED && result.result != NULL);
            litryn_content_realization_destroy(result.result);
            litryn_content_assembly_destroy(a);
            destroy(&f);
        }
    for (size_t limit = 2; limit <= 4; ++limit)
    {
        fixture f;
        CHECK(create(&f, "\xef\xbb\xbf", 2));
        litryn_assembly_request q = assembly_request(&f);
        q.limits.inspected_bytes = limit;
        litryn_content_assembly *a;
        litryn_assembly_report report;
        CHECK(litryn_content_assembly_create(litryn_allocator_system(), &q, &a) == LITRYN_OK &&
              litryn_content_assembly_next(a, &report) == LITRYN_OK);
        CHECK(limit == 2
                  ? report.outcome == LITRYN_ASSEMBLY_LIMIT &&
                        report.limit == LITRYN_FLOW_LIMIT_BYTES && report.work.preamble_bytes == 0
                  : report.outcome == LITRYN_ASSEMBLY_COMPLETE && report.work.preamble_bytes == 3);
        litryn_content_assembly_destroy(a);
        destroy(&f);
    }
    CHECK(assembled("\xef\xbb\xbeX", "\xef\xbb\xbeX", NULL, 2));
    puts("PASS native preamble admission: partial bytes realize as text, three-byte "
         "quota before inspection, non-BOM Unicode retained");
    return true;
}

/* A value read nothing, made as `x` says. */
static bool plain_answer(const answered_call *x, litryn_content_value **out)
{
    litryn_content_builder *b = NULL;
    litryn_content_outcome o;
    litryn_content_handle h;
    CHECK(answer_builder(x, (litryn_content_limits){1000000, 100, 100, 1000, 100}, &b));
    CHECK(litryn_content_text(b, (const unsigned char *)"answer", 6, &o, &h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(b, h, &o, out) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(b);
    return true;
}

/* Answers that say of the call asked for what is not so. */
enum
{
    ANOTHER_CALL,
    ANOTHER_INVOCATION,
    WRITTEN_PAST_THE_END,
    ANOTHER_SOURCE,
    ANOTHER_REVISION,
    MADE_PAST_THE_END,
    LUA_WITHOUT_INPUTS,
    ANOTHER_LIBRARY_CALLER,
    INPUTS_OF_ANOTHER_NUMBER,
    INPUTS_OF_ANOTHER_CALL,
    A_STAND_IN_WITH_INPUTS,
    WRONG_ANSWERS
};

static void answer_wrong(answered_call *x, unsigned wrong, litryn_authored_handle root)
{
    litryn_content_generator *g = &x->generator;
    x->command.identity += wrong == ANOTHER_CALL;
    x->command.invocation = wrong == ANOTHER_INVOCATION ? root : x->command.invocation;
    x->command.whole.length += wrong == WRITTEN_PAST_THE_END ? g->source_length : 0;
    g->source_id.value += wrong == ANOTHER_SOURCE;
    g->revision += wrong == ANOTHER_REVISION;
    g->payload.start = wrong == MADE_PAST_THE_END ? g->source_length + 1 : 0;
    g->lua = wrong == LUA_WITHOUT_INPUTS;
    g->library_call = wrong == ANOTHER_LIBRARY_CALLER; /* It says of no source it was called in. */
}

/* The call of the first paragraph that is not `first`. */
static bool other_call(const fixture *f, litryn_authored_handle first, litryn_authored_handle *out)
{
    litryn_authored_handle paragraph;
    litryn_authored_node_info n;
    CHECK(find_kind(f->authored, litryn_authored_result_root(f->authored),
                    LITRYN_AUTHORED_PARAGRAPH, &paragraph) &&
          litryn_authored_result_node(f->authored, paragraph, &n) == LITRYN_OK);
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_node_info child;
        CHECK(litryn_authored_result_child(f->authored, paragraph, i, out) == LITRYN_OK &&
              litryn_authored_result_node(f->authored, *out, &child) == LITRYN_OK);
        if (child.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            !litryn_authored_handle_equal(*out, first))
            return true;
    }
    return false;
}

/* An assembly takes an answer to the call it asks for alone: any other leaves it asking. */
static bool answers(void)
{
    fixture f;
    CHECK(create(&f, "Before \\b{X} after \\b{Y}.", 2));
    const litryn_assembly_request r = assembly_request(&f);
    litryn_content_assembly *a = NULL;
    litryn_assembly_report report;
    litryn_authored_handle root;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL &&
          litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    litryn_command_signature *signature = NULL;
    litryn_command_outcome outcome;
    const litryn_command_field field = {
        .name = bytes("body"), .type = LITRYN_COMMAND_CONTENT, .ordered = true};
    CHECK(litryn_command_signature_create(litryn_allocator_system(), &field, 1, &outcome,
                                          &signature) == LITRYN_OK);
    litryn_authored_handle other;
    CHECK(other_call(&f, report.subject, &other));
    litryn_command_binding *bound[3] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_command_bind_request q = binding_request(&f, "b", signature);
        q.invocation = i == 2 ? other : report.subject;
        q.identity = i == 1 ? 2 : 1;
        litryn_command_report binding;
        CHECK(litryn_command_bind(litryn_allocator_system(), &q, &binding) == LITRYN_OK &&
              binding.outcome == LITRYN_COMMAND_BOUND);
        bound[i] = binding.result;
    }
    for (unsigned wrong = 0; wrong <= WRONG_ANSWERS; ++wrong)
    {
        answered_call call;
        litryn_content_value *value = NULL;
        CHECK(answer_begin(&r.document, 0, report.subject, &call));
        answer_wrong(&call, wrong, root);
        CHECK(plain_answer(&call, &value));
        litryn_assembly_answer answer = answer_of(value, NULL, 0);
        answer.inputs = wrong == LUA_WITHOUT_INPUTS         ? NULL
                        : wrong == INPUTS_OF_ANOTHER_NUMBER ? bound[1]
                        : wrong == INPUTS_OF_ANOTHER_CALL   ? bound[2]
                                                            : bound[0];
        answer.problem = wrong == A_STAND_IN_WITH_INPUTS;
        litryn_assembly_call asked;
        const bool right = wrong == WRONG_ANSWERS;
        CHECK(litryn_content_assembly_supply(a, &answer) ==
              (right ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(litryn_content_assembly_report(a, &report) == LITRYN_OK &&
              report.outcome == (right ? LITRYN_ASSEMBLY_READY : LITRYN_ASSEMBLY_NEEDS_CALL) &&
              litryn_content_assembly_call(a, 0, &asked) == LITRYN_OK &&
              asked.value == (right ? value : NULL) && asked.inputs == (right ? bound[0] : NULL));
        if (right)
        {
            CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
                  report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL && report.call == 1 &&
                  litryn_authored_handle_equal(report.subject, other));
            litryn_content_assembly_destroy(a);
        }
        litryn_content_destroy(value);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_command_binding_destroy(bound[i]);
    }
    litryn_command_signature_destroy(signature);
    destroy(&f);
    puts("PASS an assembly refuses an answer to another call, of another source or revision, "
         "written elsewhere, or with what another call read, and asks on");
    return true;
}

static bool safety(void)
{
    fixture f;
    CHECK(create(&f, "Before \\b{X} after.", 2));
    litryn_assembly_request r = assembly_request(&f);
    litryn_content_assembly *a = NULL;
    litryn_assembly_report report;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_NEEDS_CALL);
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    litryn_content_binding binding = {.source = f.source,
                                      .authored = f.authored,
                                      .reference = {.source_id = source_id,
                                                    .revision = r.revision,
                                                    .source_length = r.source_length,
                                                    .content = root,
                                                    .identity = 1,
                                                    .version = 1}};
    answered_call call;
    litryn_content_builder *builder = NULL;
    const litryn_content_limits limits = {1000000, 100, 100, 1000, 100};
    CHECK(answer_begin(&r.document, 0, report.subject, &call) &&
          answer_builder(&call, limits, &builder));
    litryn_content_handle h;
    litryn_content_outcome o;
    litryn_content_value *value = NULL;
    CHECK(litryn_content_authored(builder, &binding, &o, &h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    CHECK(litryn_content_finish(builder, h, &o, &value) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    litryn_content_builder_destroy(builder);
    const litryn_assembly_answer answer = answer_of(value, &binding, 1);
    CHECK(litryn_content_assembly_supply(a, &answer) == LITRYN_OK);
    CHECK(litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_CYCLE);
    litryn_content_assembly_destroy(a);
    litryn_content_destroy(value);
    destroy(&f);

    CHECK(create(&f, "Before\n-- comment\n--\n--\n\\strong{A.}\n\n\\strong{B.} after.", 2));
    r = assembly_request(&f);
    test_allocator_state state = {0};
    CHECK(litryn_content_assembly_create(test_allocator_make(&state), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_COMPLETE);
    const size_t attempts = state.attempts;
    litryn_content_assembly_destroy(a);
    CHECK(state.live_count == 0 && !state.metadata_error);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        a = (void *)(uintptr_t)1;
        litryn_result status = litryn_content_assembly_create(test_allocator_make(&state), &r, &a);
        if (status == LITRYN_OK)
        {
            litryn_assembly_report sentinel = {.outcome = LITRYN_ASSEMBLY_CYCLE};
            litryn_assembly_report out = sentinel;
            status = litryn_content_assembly_next(a, &out);
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY &&
                  memcmp(&out, &sentinel, sizeof(out)) == 0);
            litryn_content_assembly_destroy(a);
        }
        else
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY && a == (void *)(uintptr_t)1);
        CHECK(state.live_count == 0 && !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_content_assembly_create(test_allocator_make(&state), &r, &a) == LITRYN_OK &&
              litryn_content_assembly_next(a, &report) == LITRYN_OK &&
              report.outcome == LITRYN_ASSEMBLY_COMPLETE);
        litryn_content_assembly_destroy(a);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    r.limits.visits = 1;
    CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK &&
          litryn_content_assembly_next(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_LIMIT && report.limit == LITRYN_FLOW_LIMIT_VISITS);
    litryn_content_assembly_destroy(a);
    destroy(&f);
    puts("PASS native assembly safety: active-cycle refusal, visit admission, allocation "
         "rollback/retry");
    return true;
}

static bool same_event(const litryn_assembly_event *x, const litryn_assembly_event *y)
{
    return x->kind == y->kind && x->authored == y->authored && x->collected == y->collected &&
           x->endnotes == y->endnotes && x->place == y->place &&
           (x->place == LITRYN_ASSEMBLY_NOWHERE || x->at == y->at) &&
           litryn_authored_handle_equal(x->node, y->node) && x->occurrence == y->occurrence &&
           x->parent == y->parent && x->edge == y->edge && x->depth == y->depth &&
           x->origin.start == y->origin.start && x->origin.length == y->origin.length;
}

/* The walk's events from `i` on, each told the next note where it asks. */
static bool reads_on(litryn_content_assembly *a, const litryn_content_assembly *whole, size_t i,
                     bool tell)
{
    const size_t count = litryn_content_assembly_event_count(whole);
    litryn_assembly_event e;
    bool more = false;
    for (; i < count; ++i)
    {
        litryn_assembly_event was;
        CHECK(litryn_content_assembly_event(whole, i, &was) == LITRYN_OK);
        CHECK(litryn_content_assembly_step(a, &e, &more) == LITRYN_OK && more);
        CHECK(same_event(&e, &was));
        if (tell && e.kind == LITRYN_ASSEMBLY_NOTES)
        {
            litryn_assembly_event next = {0};
            CHECK(i + 1 == count ||
                  litryn_content_assembly_event(whole, i + 1, &next) == LITRYN_OK);
            CHECK(litryn_content_assembly_note(
                      a, next.collected ? next.node : litryn_authored_handle_null()) == LITRYN_OK);
            CHECK(litryn_content_assembly_note(a, next.node) == LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    CHECK(litryn_content_assembly_step(a, &e, &more) == LITRYN_OK && !more);
    litryn_assembly_report report;
    CHECK(litryn_content_assembly_report(a, &report) == LITRYN_OK &&
          report.outcome == LITRYN_ASSEMBLY_COMPLETE);
    return true;
}

/* The bodies open at event `i`'s place, the text's own first. */
static size_t open_at(const litryn_content_assembly *whole, size_t i,
                      litryn_assembly_level levels[16])
{
    litryn_assembly_event e;
    CHECK(litryn_content_assembly_event(whole, i, &e) == LITRYN_OK);
    size_t occurrence = i ? e.parent : e.occurrence;
    size_t count = 0;
    for (size_t k = i + 1; k-- > 0;)
    {
        CHECK(litryn_content_assembly_event(whole, k, &e) == LITRYN_OK);
        if (e.kind == LITRYN_ASSEMBLY_ENTER && e.occurrence == occurrence)
        {
            CHECK(count < 16);
            levels[count++] = (litryn_assembly_level){
                .node = e.node, .occurrence = occurrence, .collected = e.collected};
            occurrence = e.parent;
        }
    }
    for (size_t k = 0; k < count / 2; ++k)
    {
        const litryn_assembly_level swap = levels[k];
        levels[k] = levels[count - 1 - k];
        levels[count - 1 - k] = swap;
    }
    return count;
}

/* A walk read as it goes has the events of a whole one, and one going on from any place of it
 * those from there on, whatever is open. */
static bool goes_on(void)
{
    const char *cases[] = {
        "",
        "Text.",
        "\n -- a comment\nOne\nline.\n\nTwo. \\strong{ bold\ntext } on.\n\n",
        "\xef\xbb\xbf\n\nAfter a mark.\n",
        "Before\n\n\\list{\n\\item{A}\n\n\\item{B\n\nC \\list{\\item{D}\\item{E}} "
        "F}\n}\nafter\n\nend.",
        "\\block(align: start){\nOne.\n\n\\quote{Q\n\nR}\n\nTwo.\n}\n\nThree.",
        "A\\footnote{first} b.\n\n\\list{\\item{C\\footnote{second\n\nmore}}}\n\nD.\n",
        "A\\endnote{first} "
        "b\\endnote{next}.\n\n\\endnotes\n\nC\\footnote{foot}\\endnote{third}.\n\n"
        "\\endnotes D.",
        "\\endnotes",
        "\\heading(1){A \\emph{title}}\nText\r\n\r\n\\table{\\row{a | b}\n\\row{c | d}} on.",
        "\\contents\n\nA\n\\contents(depth: 2) B.\n\n\\block{\\contents\n\nC}\\contents"};
    size_t resumed = 0;
    size_t inside = 0;
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c)
        {
            fixture f;
            CHECK(create(&f, cases[c], mode));
            litryn_assembly_request r = assembly_request(&f);
            litryn_content_assembly *whole = NULL;
            litryn_assembly_report report;
            CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &whole) ==
                      LITRYN_OK &&
                  litryn_content_assembly_next(whole, &report) == LITRYN_OK &&
                  report.outcome == LITRYN_ASSEMBLY_COMPLETE);
            litryn_content_assembly *a = NULL;
            CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK);
            CHECK(reads_on(a, whole, 0, false));
            litryn_content_assembly_destroy(a);
            for (size_t i = 0; i < litryn_content_assembly_event_count(whole); ++i)
            {
                litryn_assembly_event e;
                CHECK(litryn_content_assembly_event(whole, i, &e) == LITRYN_OK);
                if (e.place == LITRYN_ASSEMBLY_NOWHERE)
                {
                    CHECK(e.kind != LITRYN_ASSEMBLY_NOTES);
                    continue;
                }
                litryn_assembly_level levels[16];
                r.open = levels;
                r.open_count = open_at(whole, i, levels);
                r.place = e.place;
                r.at = e.at;
                r.occurrence = i ? 0 : 1;
                for (size_t k = 0; k < i; ++k)
                {
                    litryn_assembly_event before;
                    CHECK(litryn_content_assembly_event(whole, k, &before) == LITRYN_OK);
                    r.occurrence += before.kind == LITRYN_ASSEMBLY_ENTER;
                }
                CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) ==
                      LITRYN_OK);
                CHECK(reads_on(a, whole, i ? i : 1, true));
                litryn_content_assembly_destroy(a);
                ++resumed;
                inside += r.open_count > 1;
            }
            litryn_content_assembly_destroy(whole);
            destroy(&f);
        }
    }
    CHECK(resumed > inside && inside > 300);
    /* A text not open so: refused. */
    fixture f;
    CHECK(create(&f, "A\n\n\\list{\\item{B}}", 1));
    litryn_assembly_request r = assembly_request(&f);
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    litryn_assembly_level levels[2] = {{.node = root}, {.node = root, .occurrence = 1}};
    r.open = levels;
    r.place = LITRYN_ASSEMBLY_CHILD;

    static const struct
    {
        size_t open_count, at;
        bool goes_on;
    } asked[] = {{1, 3, true}, {2, 3, false}, {1, 100, false}};

    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); ++i)
    {
        r.open_count = asked[i].open_count;
        r.at = asked[i].at;
        litryn_content_assembly *a = NULL;
        litryn_assembly_event e;
        litryn_assembly_report report;
        bool more = !asked[i].goes_on;
        CHECK(litryn_content_assembly_create(litryn_allocator_system(), &r, &a) == LITRYN_OK &&
              litryn_content_assembly_step(a, &e, &more) == LITRYN_OK &&
              litryn_content_assembly_report(a, &report) == LITRYN_OK);
        CHECK(more == asked[i].goes_on && (more || report.outcome == LITRYN_ASSEMBLY_UNSUPPORTED));
        litryn_content_assembly_destroy(a);
    }
    destroy(&f);
    puts("PASS an assembly read as it goes, and going on from every place of a text");
    return true;
}

/* Every allocation of a walk that goes on failing leaves nothing. */
static bool goes_on_or_leaves_nothing(void)
{
    fixture f;
    CHECK(create(&f, "A\n\n\\list{\\item{B}\n\\item{C}}\n\nD\\footnote{E}", 1));
    litryn_assembly_request r = assembly_request(&f);
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    const litryn_assembly_level text = {.node = root};
    r.open = &text;
    r.open_count = 1;
    r.place = LITRYN_ASSEMBLY_CHILD;
    r.at = 3;
    r.occurrence = 3;
    bool failed = true;
    for (size_t fail = 1; failed; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_content_assembly *a = NULL;
        litryn_result status = litryn_content_assembly_create(test_allocator_make(&state), &r, &a);
        bool more = status == LITRYN_OK;
        while (status == LITRYN_OK && more)
        {
            litryn_assembly_event e;
            status = litryn_content_assembly_step(a, &e, &more);
            if (status == LITRYN_OK && more && e.kind == LITRYN_ASSEMBLY_NOTES)
            {
                CHECK(litryn_content_assembly_note(a, litryn_authored_handle_null()) == LITRYN_OK);
            }
        }
        failed = status != LITRYN_OK;
        CHECK(!failed || status == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_content_assembly_destroy(a);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    destroy(&f);
    puts("PASS a walk going on inside a text: allocation rollback");
    return true;
}

int main(void)
{
    if (!binding_order(true) || !preamble_admission() || !flow() || !answers() || !safety() ||
        !goes_on() || !goes_on_or_leaves_nothing())
        return 1;
    return 0;
}
