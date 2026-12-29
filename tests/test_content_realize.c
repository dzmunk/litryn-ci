#include "authored_reuse.h"
#include "authored_update.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "realization_checks.h"
#include "syntax_evidence.h"
#include "text_bytes.h"
#include "typography_basis.h"
#include <stdint.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
} fixture;

static const litryn_source_id source_id = {103};

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

static litryn_result heading_at(litryn_content_builder *b, unsigned level,
                                litryn_content_handle body, litryn_content_outcome *outcome,
                                litryn_content_handle *out)
{
    litryn_content_setting setting = {.kind = LITRYN_CONTENT_SETTING_QUANTITY, .key = "level"};
    litryn_quantity_outcome evaluated;
    litryn_result status = litryn_quantity_scalar(level, 1, false, &evaluated, &setting.quantity);
    return status != LITRYN_OK ? status
                               : litryn_content_native(b, LITRYN_CONTENT_HEADING, &body, 1,
                                                       &setting, 1, outcome, out);
}

static bool create(fixture *f, const char *text, unsigned mode)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), text, strlen(text), &f->source) ==
          LITRYN_OK);
    if (mode == 2)
    {
        for (size_t i = 0; i < strlen(text); ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = text + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax, source_id,
                                     &f->authored) == LITRYN_OK);
    if (mode == 1)
    {
        litryn_authored_result *reusable = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reusable, NULL) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f->authored, reusable, &equal) == LITRYN_OK &&
              equal);
        litryn_authored_result_destroy(f->authored);
        f->authored = reusable;
    }
    return true;
}

#include "binding_order_checks.h"

static litryn_content_builder *builder_new(void)
{
    litryn_content_builder *b = NULL;
    const litryn_content_limits limits = {64 * 1024 * 1024, 50000, 100000, 1000000, 40000};
    if (litryn_content_builder_create(litryn_allocator_system(), limits,
                                      (litryn_content_generator){.identity = 73}, &b) != LITRYN_OK)
        return NULL;
    return b;
}

static bool text(litryn_content_builder *b, const char *s, litryn_content_handle *h)
{
    litryn_content_outcome o;
    CHECK(litryn_content_text(b, (const unsigned char *)s, strlen(s), &o, h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    return true;
}

static bool sequence(litryn_content_builder *b, const litryn_content_handle *parts, size_t count,
                     litryn_content_handle *h)
{
    litryn_content_outcome o;
    CHECK(litryn_content_sequence(b, parts, count, &o, h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    return true;
}

static bool wrap(litryn_content_builder *b, litryn_content_kind k, litryn_content_handle body,
                 const litryn_content_property *p, size_t count, litryn_content_handle *h)
{
    litryn_content_outcome o;
    CHECK(litryn_content_presentation(b, k, body, p, count, &o, h) == LITRYN_OK &&
          o == LITRYN_CONTENT_BUILT);
    return true;
}

static bool finish(litryn_content_builder *b, litryn_content_handle h, litryn_content_value **v)
{
    litryn_content_outcome o;
    CHECK(litryn_content_finish(b, h, &o, v) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    return true;
}

static bool realize(const litryn_content_realize_request *request, litryn_content_realize_report *r)
{
    CHECK(litryn_content_realize(litryn_allocator_system(), request, r) == LITRYN_OK);
    if (r->outcome != LITRYN_CONTENT_REALIZED)
        fprintf(stderr, "realization outcome=%d typography=%d quantity=%d limit=%d\n", r->outcome,
                r->typography_outcome, r->quantity_outcome, r->limit);
    CHECK(r->outcome == LITRYN_CONTENT_REALIZED && r->result != NULL);
    return true;
}

static bool generated(void)
{
    const litryn_content_kind kinds[] = {LITRYN_CONTENT_STRONG, LITRYN_CONTENT_EMPHASIS,
                                         LITRYN_CONTENT_STYLE};
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_content_builder *b = builder_new();
        CHECK(b != NULL);
        litryn_content_handle p[3];
        litryn_content_handle body;
        litryn_content_handle root;
        CHECK(text(b, "Before ", &p[0]) && text(b, "A.\n\nB.", &body) && text(b, " after.", &p[2]));
        const litryn_content_property prop = {.kind = LITRYN_PRESENTATION_STRONG,
                                              .as.choice = LITRYN_TYPOGRAPHY_BOLD};
        CHECK(wrap(b, kinds[k], body, k == 2 ? &prop : NULL, k == 2 ? 1 : 0, &p[1]) &&
              sequence(b, p, 3, &root));
        litryn_content_value *v = NULL;
        CHECK(finish(b, root, &v));
        litryn_content_builder_destroy(b);
        litryn_content_realize_request request = realization_request(v);
        litryn_content_realize_report report;
        CHECK(realize(&request, &report) &&
              realization_text(report.result, "Before A.", "B. after."));
        litryn_text_itemization_view items;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(report.result),
                                          &items) == LITRYN_OK);
        CHECK(!items.has_source);
        for (size_t i = 0; i < items.item_count; ++i)
        {
            const litryn_text_item item_value = litryn_text_item_get(&items, i);
            const litryn_text_item *item = &item_value;
            if (item->kind != LITRYN_TEXT_ITEM_TEXT)
                continue;
            litryn_typography_context c;
            CHECK(litryn_typography_get_context(items.typography, item->context, &c) == LITRYN_OK);
            const bool inside = *text_at(&items, item->logical_start) == 'A' ||
                                *text_at(&items, item->logical_start) == 'B';
            /* The outside prefix also starts B, distinguish it by its length. */
            const bool styled = inside && item->logical_length == 2;
            CHECK((c.values->weight == LITRYN_TYPOGRAPHY_BOLD) == (styled && (k == 0 || k == 2)));
            CHECK((c.values->style == LITRYN_TYPOGRAPHY_ITALIC) == (styled && k == 1));
        }
        request.inline_only = true;
        litryn_content_realize_report refused;
        CHECK(litryn_content_realize(litryn_allocator_system(), &request, &refused) == LITRYN_OK &&
              refused.outcome == LITRYN_CONTENT_REALIZE_INLINE_ONLY && refused.result == NULL);
        litryn_content_destroy(v);
        CHECK(realization_text(report.result, "Before A.", "B. after."));
        litryn_content_realization_destroy(report.result);
    }
    puts("PASS: native realization four crossing wrappers, contexts, detached graph lifetime and "
         "inline restriction");
    return true;
}

static bool whitespace(void)
{
    const struct
    {
        const char *a, *b, *c, *first, *second;
    } cases[] = {
        {"a ", " b", " c", "a b c", NULL},
        {"a", "", "b", "ab", NULL},
        {"a\n", "b", "", "a b", NULL},
        {"a\n", "\nb", "", "a", "b"},
        {"a\r", "\nb", "", "a b", NULL},
        {"a\r", "\r\nb", "", "a", "b"},
        {" \t\r\n", "\r\n", " ", "", NULL},
        {"\\strong{literal}", " --[[note]]", " $x$", "\\strong{literal} --[[note]] $x$", NULL},
        {"a\n\n", "\n\n", "b", "a", "b"},
        {"e", "\xcc\x81", " 😀 אב", "e\xcc\x81 😀 אב", NULL},
        /* The characters that end a line. */
        {"a \xe2\x80\xa8", " b\xe2\x80\xa9", "\xc2\x85 c", "a\nb\n\nc", NULL},
        /* A run that is no text: one U+FFFD in each text holding one. */
        {"a\x01", "\x7f\xc2\x9f", " b", "a\xef\xbf\xbd\xef\xbf\xbd b", NULL}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        litryn_content_builder *b = builder_new();
        litryn_content_handle p[3];
        litryn_content_handle root;
        CHECK(b && text(b, cases[i].a, &p[0]) && text(b, cases[i].b, &p[1]) &&
              text(b, cases[i].c, &p[2]));
        CHECK(wrap(b, LITRYN_CONTENT_STYLE, p[1], NULL, 0, &p[1]) && sequence(b, p, 3, &root));
        litryn_content_value *v = NULL;
        CHECK(finish(b, root, &v));
        litryn_content_builder_destroy(b);
        litryn_content_realize_request request = realization_request(v);
        litryn_content_realize_report report;
        CHECK(realize(&request, &report) &&
              realization_text(report.result, cases[i].first, cases[i].second));
        litryn_content_realization_destroy(report.result);
        litryn_content_destroy(v);
    }
    for (unsigned c = 1; c < 128; ++c)
    {
        if (c >= 32 && c != 127)
            continue;
        if (c == '\t' || c == '\n' || c == '\r')
            continue;
        const char s[] = {'a', (char)c, 'b', 0};
        litryn_content_builder *b = builder_new();
        litryn_content_handle h;
        litryn_content_value *v = NULL;
        CHECK(b && text(b, s, &h) && finish(b, h, &v));
        litryn_content_builder_destroy(b);
        litryn_content_realize_request request = realization_request(v);
        litryn_content_realize_report report;
        CHECK(realize(&request, &report) && realization_text(report.result,
                                                             "a\xef\xbf\xbd"
                                                             "b",
                                                             NULL));
        litryn_content_realization_destroy(report.result);
        litryn_content_destroy(v);
    }
    puts("PASS: generated whitespace seams, split CRLF/blank lines, literal data, Unicode and "
         "controls");
    return true;
}

static bool shared_contexts(void)
{
    litryn_content_builder *b = builder_new();
    litryn_content_handle word;
    litryn_content_handle child;
    litryn_content_handle p[2];
    litryn_content_handle root;
    CHECK(b && text(b, "X", &word));
    litryn_content_property size = {
        .kind = LITRYN_PRESENTATION_SIZE,
        .as.size = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {{0, 1, false}, {2, 1, false}}}};
    CHECK(wrap(b, LITRYN_CONTENT_STYLE, word, &size, 1, &child));
    size.as.size.as.length = (litryn_quantity_length){{5, 36, false}, {0, 1, false}};
    CHECK(wrap(b, LITRYN_CONTENT_STYLE, child, &size, 1, &p[0]));
    size.as.size.as.length.absolute = (litryn_quantity_rational){5, 18, false};
    CHECK(wrap(b, LITRYN_CONTENT_STYLE, child, &size, 1, &p[1]) && sequence(b, p, 2, &root));
    litryn_content_value *v = NULL;
    CHECK(finish(b, root, &v));
    litryn_content_builder_destroy(b);
    litryn_content_realize_request request = realization_request(v);
    litryn_content_realize_report report;
    CHECK(realize(&request, &report) && realization_text(report.result, "XX", NULL));
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(report.result), &items) ==
              LITRYN_OK &&
          items.item_count == 2);
    size_t basis[2];
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_typography_context c;
        CHECK(litryn_typography_get_context(
                  items.typography, litryn_text_item_get(&items, i).context, &c) == LITRYN_OK);
        CHECK(c.values->font_size.absolute.numerator == 5 &&
              c.values->font_size.absolute.denominator == (i == 0 ? 18u : 9u));
        basis[i] = test_context_basis(items.typography, &c, LITRYN_TYPOGRAPHY_FONT_SIZE);
        CHECK(c.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].owner.domain == LITRYN_FLOW_GENERATED);
    }
    CHECK(basis[0] != basis[1] && litryn_text_mapping_get(&items, 0).owner.occurrence !=
                                      litryn_text_mapping_get(&items, 1).owner.occurrence);
    litryn_content_realization_destroy(report.result);
    litryn_content_destroy(v);
    puts("PASS: shared 2em value resolves per occurrence to 20pt/40pt with distinct bases");
    return true;
}

static bool limits_failures(void)
{
    litryn_content_builder *b = builder_new();
    litryn_content_handle h;
    litryn_content_handle p[2];
    CHECK(b && text(b, " a\n\nb ", &h));
    litryn_content_value *v = NULL;
    CHECK(finish(b, h, &v));
    litryn_content_realize_request request = realization_request(v);
    test_allocator_state state = {0};
    litryn_content_realize_report report;
    CHECK(litryn_content_realize(test_allocator_make(&state), &request, &report) == LITRYN_OK &&
          report.outcome == LITRYN_CONTENT_REALIZED);
    const size_t attempts = state.attempts;
    litryn_content_realization_destroy(report.result);
    CHECK(state.live_count == 0);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        state = (test_allocator_state){.fail_on_attempt = fail};
        litryn_content_realize_report sentinel = {.outcome = LITRYN_CONTENT_REALIZE_INLINE_ONLY,
                                                  .result = (void *)(uintptr_t)1};
        litryn_content_realize_report out = sentinel;
        CHECK(litryn_content_realize(test_allocator_make(&state), &request, &out) ==
                  LITRYN_ERROR_OUT_OF_MEMORY &&
              memcmp(&out, &sentinel, sizeof(out)) == 0 && state.live_count == 0);
        state.fail_on_attempt = 0;
        CHECK(litryn_content_realize(test_allocator_make(&state), &request, &out) == LITRYN_OK &&
              out.outcome == LITRYN_CONTENT_REALIZED && realization_text(out.result, "a", "b"));
        litryn_content_realization_destroy(out.result);
        CHECK(state.live_count == 0);
    }
    litryn_content_destroy(v);
    for (size_t empty = 0; empty < 2; ++empty)
    {
        CHECK(text(b, empty ? "" : "X", &h));
        for (size_t i = 0; i < 40; ++i)
        {
            p[0] = p[1] = h;
            CHECK(sequence(b, p, 2, &h));
        }
        CHECK(finish(b, h, &v));
        request = realization_request(v);
        request.limits.visits = 100;
        CHECK(litryn_content_realize(litryn_allocator_system(), &request, &report) == LITRYN_OK &&
              report.outcome == LITRYN_CONTENT_REALIZE_LIMIT &&
              report.limit == LITRYN_FLOW_LIMIT_VISITS && report.result == NULL &&
              report.work.native_visits <= 100);
        litryn_content_destroy(v);
    }
    litryn_content_builder_destroy(b);
    printf("PASS: realization allocation sweep=%zu retries, nonempty/empty exponential DAG bounded "
           "refusal\n",
           attempts);
    return true;
}

static bool binding_root(fixture *f, size_t ordinal, litryn_content_binding *out)
{
    litryn_authored_reference root;
    CHECK(litryn_authored_result_reference(f->authored, litryn_authored_result_root(f->authored), 0,
                                           &root) == LITRYN_OK);
    *out = (litryn_content_binding){.source = f->source,
                                    .authored = f->authored,
                                    .reference = {.input_ordinal = ordinal,
                                                  .identity = 71,
                                                  .version = 9,
                                                  .source_id = source_id,
                                                  .revision = litryn_source_revision(f->source),
                                                  .source_length = litryn_source_length(f->source),
                                                  .content = root.target}};
    return true;
}

static bool authored_leaf(litryn_content_builder *b, const litryn_content_binding *binding,
                          litryn_content_handle *h)
{
    litryn_content_outcome o;
    CHECK(litryn_content_authored(b, binding, &o, h) == LITRYN_OK && o == LITRYN_CONTENT_BUILT);
    return true;
}

static bool references(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, "First.\n\nSecond.", mode));
        litryn_content_binding binding;
        CHECK(binding_root(&f, 7, &binding));
        litryn_content_builder *b = builder_new();
        litryn_content_handle p[2];
        litryn_content_handle root;
        CHECK(b && text(b, "Important: ", &p[0]) && authored_leaf(b, &binding, &p[1]) &&
              sequence(b, p, 2, &root) && wrap(b, LITRYN_CONTENT_STRONG, root, NULL, 0, &root));
        litryn_content_value *v = NULL;
        CHECK(finish(b, root, &v));
        litryn_content_builder_destroy(b);
        litryn_content_realize_request request = realization_request(v);
        request.bindings = &binding;
        request.binding_count = 1;
        litryn_content_realize_report r;
        CHECK(realize(&request, &r) && realization_text(r.result, "Important: First.", "Second."));
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result), &view) ==
              LITRYN_OK);
        bool generated_seen = false, authored_seen = false;
        for (size_t i = 0; i < view.mapping_count; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_get(&view, i);
            litryn_content_occurrence o;
            CHECK(litryn_content_realization_occurrence(r.result, &(litryn_content_cursor){0},
                                                        m.owner.occurrence, &o) == LITRYN_OK);
            litryn_typography_context c;
            CHECK(litryn_typography_get_context(view.typography, m.context, &c) == LITRYN_OK &&
                  c.values->weight == LITRYN_TYPOGRAPHY_BOLD);
            if (m.owner.domain == LITRYN_FLOW_GENERATED)
            {
                generated_seen = true;
                CHECK(m.generated_length != 0);
            }
            else
            {
                authored_seen = true;
                CHECK(o.has_reference && o.reference.input_ordinal == 7 &&
                      o.reference.content.index == binding.reference.content.index &&
                      m.origin.length != 0);
            }
        }
        CHECK(generated_seen && authored_seen && view.has_source);
        CHECK(litryn_typography_authored(view.typography) == NULL);
        litryn_authored_source_entry metadata;
        CHECK(litryn_typography_source(view.typography, &metadata) == LITRYN_OK &&
              metadata.length == litryn_source_length(f.source));
        litryn_text_itemize_report sentinel_items = {.outcome = LITRYN_TEXT_ITEMIZE_INVALID_UTF8,
                                                     .result = (void *)(uintptr_t)1};
        litryn_text_itemize_report declined = sentinel_items;
        CHECK(litryn_text_itemize(litryn_allocator_system(), f.source, source_id, view.typography,
                                  &declined) == LITRYN_ERROR_INVALID_ARGUMENT &&
              memcmp(&declined, &sentinel_items, sizeof(declined)) == 0);
        request.binding_count = 0;
        litryn_content_realize_report refused;
        CHECK(litryn_content_realize(litryn_allocator_system(), &request, &refused) == LITRYN_OK &&
              refused.outcome == LITRYN_CONTENT_REALIZE_UNAVAILABLE_REFERENCE &&
              refused.result == NULL);
        request.binding_count = 1;
        binding.reference.version++;
        refused.result = (void *)(uintptr_t)1;
        CHECK(litryn_content_realize(litryn_allocator_system(), &request, &refused) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              refused.result == (void *)(uintptr_t)1);
        binding.reference.version--;
        litryn_content_binding duplicates[] = {binding, binding};
        request.bindings = duplicates;
        request.binding_count = 2;
        CHECK(litryn_content_realize(litryn_allocator_system(), &request, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        request.bindings = &binding;
        request.binding_count = 1;
        CHECK(litryn_source_compact(f.source, litryn_source_revision(f.source)) == LITRYN_OK);
        CHECK(realize(&request, &refused) &&
              realization_text(refused.result, "Important: First.", "Second."));
        litryn_content_realization_destroy(refused.result);
        destroy(&f);
        litryn_content_destroy(v);
        CHECK(realization_text(r.result, "Important: First.", "Second."));
        litryn_content_realization_destroy(r.result);
    }
    const char *bad[] = {"Okay. \\widget{hidden}", "\\lua{return 55}", "\\unknown{Heading}",
                         "\\blankline(bad: 1)",    "\\document{no}",   "\\document\n\nText."};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, bad[i], 0));
        litryn_content_binding binding;
        CHECK(binding_root(&f, 0, &binding));
        litryn_content_builder *b = builder_new();
        litryn_content_handle h;
        litryn_content_value *v = NULL;
        CHECK(b && authored_leaf(b, &binding, &h) && finish(b, h, &v));
        litryn_content_builder_destroy(b);
        litryn_content_realize_request q = realization_request(v);
        q.bindings = &binding;
        q.binding_count = 1;
        litryn_content_realize_report r;
        CHECK(litryn_content_realize(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
              r.outcome != LITRYN_CONTENT_REALIZED && r.result == NULL);
        if (i == 5)
        {
            CHECK(r.outcome == LITRYN_CONTENT_REALIZE_DOCUMENT_REQUIRED);
            litryn_authored_construct_info call;
            CHECK(litryn_authored_result_construct(f.authored, r.authored_subject, &call) ==
                      LITRYN_OK &&
                  call.core_form == LITRYN_AUTHORED_CORE_DOCUMENT);
        }
        litryn_content_destroy(v);
        destroy(&f);
    }
    puts("PASS: Important prefix/source body => Important: First. | Second.; checked bindings, "
         "compaction, lifetimes and unsupported tails");
    return true;
}

static bool defaults(void)
{
    const char *sources[] = {"\\style(basic, font-size: 1.2em, language: "
                             "\"EN-gb\")\n\\document(style: basic)\n\n\\unknown{unused}",
                             "\\unknown{unused}\n\n\\style(basic, font-size: 1.2em, language: "
                             "\"EN-gb\")\n\\document(style: basic)"};
    for (size_t pos = 0; pos < 2; ++pos)
    {
        fixture f;
        CHECK(create(&f, sources[pos], (unsigned)pos));
        litryn_content_builder *b = builder_new();
        litryn_content_handle p[4];
        litryn_content_handle h;
        litryn_content_handle inner;
        CHECK(b && text(b, "R", &p[0]) && text(b, "L", &p[1]) && text(b, "N", &inner) &&
              text(b, "R", &p[3]));
        litryn_content_property size = {.kind = LITRYN_PRESENTATION_SIZE,
                                        .as.size = {.kind = LITRYN_QUANTITY_LENGTH,
                                                    .as.length = {{0, 1, false}, {1, 2, false}}}};
        CHECK(wrap(b, LITRYN_CONTENT_STYLE, inner, &size, 1, &p[2]));
        const litryn_content_handle children[] = {p[1], p[2]};
        CHECK(sequence(b, children, 2, &h));
        size.as.size.as.length.em = (litryn_quantity_rational){3, 2, false};
        CHECK(wrap(b, LITRYN_CONTENT_STYLE, h, &size, 1, &h));
        const litryn_content_handle outer[] = {p[0], h, p[3]};
        CHECK(sequence(b, outer, 3, &h));
        litryn_content_value *v = NULL;
        CHECK(finish(b, h, &v));
        litryn_content_builder_destroy(b);
        const litryn_content_document_context document = {
            .source = f.source, .authored = f.authored, .source_id = source_id};
        litryn_content_realize_request q = realization_request(v);
        q.document = &document;
        litryn_content_realize_report r;
        CHECK(realize(&q, &r) && realization_text(r.result, "RLNR", NULL));
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result), &view) ==
                  LITRYN_OK &&
              view.item_count == 4);
        const size_t den[] = {6, 4, 8, 6};
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_typography_context c;
            CHECK(litryn_typography_get_context(
                      view.typography, litryn_text_item_get(&view, i).context, &c) == LITRYN_OK &&
                  c.values->font_size.absolute.numerator == 1 &&
                  c.values->font_size.absolute.denominator == den[i]);
            const char *language;
            CHECK(litryn_typography_get_text(view.typography, c.values->language, &language) ==
                      LITRYN_OK &&
                  c.values->language.length == 5 && memcmp(language, "en-gb", 5) == 0);
            CHECK(c.properties[LITRYN_TYPOGRAPHY_FONT_SIZE].rank ==
                  (i == 0 || i == 3 ? LITRYN_TYPOGRAPHY_DOCUMENT_DEFAULT
                                    : LITRYN_TYPOGRAPHY_LOCAL_OVERRIDE));
        }
        litryn_content_realization_destroy(r.result);
        litryn_content_destroy(v);
        destroy(&f);
    }
    puts("PASS: explicit early/late defaults 10pt -> 12pt/18pt/9pt/12pt without visiting unrelated "
         "unknown siblings");
    return true;
}

static bool budgets(void)
{
    litryn_content_builder *b = builder_new();
    litryn_content_handle h;
    litryn_content_value *value = NULL;
    CHECK(b && text(b, "  a\n\nb  ", &h) && finish(b, h, &value));
    litryn_content_builder_destroy(b);
    litryn_content_realize_request q = realization_request(value);
    litryn_content_realize_report r;
    CHECK(realize(&q, &r));
    const litryn_content_realize_work work = r.work;
    for (size_t axis = 0; axis < 6; ++axis)
        for (size_t side = 0; side < 3; ++side)
        {
            litryn_content_realize_request varied = q;
            size_t *cap = axis == 0   ? &varied.limits.visits
                          : axis == 1 ? &varied.limits.inspected_bytes
                          : axis == 2 ? &varied.limits.records
                          : axis == 3 ? &varied.limits.logical_bytes
                          : axis == 4 ? &varied.limits.depth
                                      : &varied.limits.storage_bytes;
            const size_t used = axis == 0   ? work.flow.visits
                                : axis == 1 ? work.flow.bytes
                                : axis == 2 ? work.flow.records
                                : axis == 3 ? work.flow.logical
                                : axis == 4 ? work.depth
                                            : work.peak_bytes;
            if (side == 0 && used <= 1)
                continue;
            *cap = side == 0 ? used - 1 : side == 1 ? used : used + 1;
            litryn_content_realize_report result;
            CHECK(litryn_content_realize(litryn_allocator_system(), &varied, &result) == LITRYN_OK);
            if (side == 0)
                CHECK(result.outcome == LITRYN_CONTENT_REALIZE_LIMIT && result.result == NULL);
            else
            {
                CHECK(result.outcome == LITRYN_CONTENT_REALIZED &&
                      realization_text(result.result, "a", "b"));
                litryn_content_realization_destroy(result.result);
            }
            CHECK(realization_text(r.result, "a", "b"));
        }
    litryn_content_realization_destroy(r.result);
    litryn_content_destroy(value);
    puts("PASS: measured visit/byte/record/logical/depth/storage below/at/above quotas and "
         "prior-result preservation");
    return true;
}

static bool locality(void)
{
    const size_t counts[] = {0, 100, 1000};
    for (unsigned mode = 0; mode < 2; ++mode)
        for (size_t position = 0; position < 2; ++position)
        {
            litryn_content_realize_work expected = {0};
            for (size_t row = 0; row < 3; ++row)
            {
                char source[20000];
                size_t used = 0;
                const char *config =
                    "\\style(basic, font-size: 1.2em)\n\\document(style: basic)\n\n";
                if (position == 0)
                {
                    memcpy(source + used, config, strlen(config));
                    used += strlen(config);
                }
                for (size_t i = 0; i < counts[row]; ++i)
                {
                    memcpy(source + used, "Other.\n\n", 8);
                    used += 8;
                }
                const char *selected = "\\widget{First.\n\nSecond.}\n\n";
                memcpy(source + used, selected, strlen(selected));
                used += strlen(selected);
                if (position == 1)
                {
                    memcpy(source + used, config, strlen(config));
                    used += strlen(config);
                }
                source[used] = 0;
                fixture f;
                CHECK(create(&f, source, mode));
                litryn_content_binding binding;
                CHECK(binding_root(&f, 99, &binding));
                litryn_authored_handle call;
                CHECK(litryn_authored_result_child(f.authored, binding.reference.content,
                                                   counts[row] + (position == 0 ? 2 : 0),
                                                   &call) == LITRYN_OK);
                litryn_authored_entry entry;
                CHECK(litryn_authored_result_entry(f.authored, call, 0, &entry) == LITRYN_OK &&
                      entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
                binding.reference.content = entry.target;
                litryn_content_builder *b = builder_new();
                litryn_content_handle h;
                litryn_content_value *v = NULL;
                CHECK(b && authored_leaf(b, &binding, &h) && finish(b, h, &v));
                litryn_content_builder_destroy(b);
                litryn_content_document_context document = {
                    .source = f.source, .authored = f.authored, .source_id = source_id};
                litryn_content_realize_request q = realization_request(v);
                q.bindings = &binding;
                q.binding_count = 1;
                q.document = &document;
                litryn_content_realize_report r;
                CHECK(realize(&q, &r) && realization_text(r.result, "First.", "Second."));
                printf("realization locality reusable=%u config_position=%zu unrelated=%zu "
                       "native=%zu authored=%zu bytes=%zu records=%zu allocations=%zu peak=%zu\n",
                       mode, position, counts[row], r.work.native_visits, r.work.authored_visits,
                       r.work.flow.bytes, r.work.flow.records, r.work.allocations,
                       r.work.peak_bytes);
                if (row == 0)
                    expected = r.work;
                else
                    CHECK(r.work.native_visits == expected.native_visits &&
                          r.work.authored_visits == expected.authored_visits &&
                          r.work.flow.bytes == expected.flow.bytes &&
                          r.work.flow.records == expected.flow.records &&
                          r.work.allocations == expected.allocations &&
                          r.work.peak_bytes == expected.peak_bytes);
                litryn_content_realization_destroy(r.result);
                litryn_content_destroy(v);
                destroy(&f);
            }
        }
    puts("PASS: selected realization/default queries independent of 0/100/1000 unrelated owners");
    return true;
}

static bool source_updates(void)
{
    const char *sources[] = {"First.", "A\n\nB.", "\\strong{A}\n\n\\strong{B.}", "A\n-- [note]\nB.",
                             "Final."};
    const char *first[] = {"First.", "A", "A", "A B.", "Final."};
    const char *second[] = {NULL, "B.", "B.", NULL, NULL};
    fixture f;
    CHECK(create(&f, sources[0], 2));
    litryn_authored_result *initial = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                            source_id, &initial, &sidecar, NULL) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    f.authored = initial;
    for (size_t i = 1; i < 5; ++i)
    {
        const litryn_u64 rev = litryn_source_revision(f.source);
        const size_t old = litryn_source_length(f.source);
        const size_t length = strlen(sources[i]);
        const litryn_source_edit edit = {0, old, sources[i], length};
        const litryn_text_change change = {0, old, length};
        const litryn_text_transition transition = {rev, rev + 1, old, length, &change, 1};
        CHECK(litryn_source_apply(f.source, rev, &edit, 1) == LITRYN_OK &&
              litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_result *next = NULL;
        litryn_authored_sidecar *next_sidecar = NULL;
        CHECK(litryn_authored_update(f.authored, sidecar, f.source, f.syntax, source_id,
                                     &transition, evidence, &next, &next_sidecar,
                                     NULL) == LITRYN_OK);
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_sidecar_destroy(sidecar);
        litryn_authored_result_destroy(f.authored);
        f.authored = next;
        sidecar = next_sidecar;
        CHECK(litryn_source_compact(f.source, rev + 1) == LITRYN_OK);
        litryn_authored_result *full = NULL;
        CHECK(litryn_authored_lower_full(litryn_allocator_system(), f.source, f.syntax, source_id,
                                         &full) == LITRYN_OK);
        for (size_t route = 0; route < 2; ++route)
        {
            fixture selected = f;
            if (route)
                selected.authored = full;
            litryn_content_binding binding;
            CHECK(binding_root(&selected, 0, &binding));
            litryn_content_builder *b = builder_new();
            litryn_content_handle h;
            litryn_content_value *v = NULL;
            CHECK(b && authored_leaf(b, &binding, &h) && finish(b, h, &v));
            litryn_content_builder_destroy(b);
            litryn_content_realize_request q = realization_request(v);
            q.bindings = &binding;
            q.binding_count = 1;
            litryn_content_realize_report r;
            CHECK(realize(&q, &r) && realization_text(r.result, first[i], second[i]));
            litryn_content_occurrence origin;
            CHECK(litryn_content_realization_occurrence(r.result, &(litryn_content_cursor){0}, 0,
                                                        &origin) == LITRYN_OK &&
                  origin.has_reference && binding.reference.revision == rev + 1 &&
                  origin.reference.content.index == binding.reference.content.index);
            litryn_content_realization_destroy(r.result);
            litryn_content_destroy(v);
        }
        litryn_authored_result_destroy(full);
    }
    litryn_authored_sidecar_destroy(sidecar);
    destroy(&f);
    puts("PASS: actual lexer/CST/authored update, fresh realization and same-revision compaction "
         "with explicitly rebound references");
    return true;
}

static bool mixed_failures(void)
{
    for (size_t bad = 0; bad < 2; ++bad)
    {
        fixture f;
        CHECK(create(
            &f,
            bad ? "\\style(basic, font-size: 0pt)\n\\document(style: basic)\n\nText."
                : "\\style(basic, font-family: \"Family\", language: \"DE\", "
                  "font-size: 6pt + 0.5em)\n\\document(style: basic)\n\nA\\space()\\newline()B.",
            0));
        litryn_content_binding binding;
        CHECK(binding_root(&f, 0, &binding));
        litryn_content_builder *b = builder_new();
        litryn_content_handle h;
        litryn_content_value *v = NULL;
        CHECK(b && authored_leaf(b, &binding, &h) && finish(b, h, &v));
        litryn_content_builder_destroy(b);
        litryn_content_document_context document = {
            .source = f.source, .authored = f.authored, .source_id = source_id};
        litryn_content_realize_request q = realization_request(v);
        q.document = &document;
        q.bindings = &binding;
        q.binding_count = 1;
        test_allocator_state state = {0};
        litryn_content_realize_report report;
        const litryn_content_realize_outcome expected =
            bad ? LITRYN_CONTENT_REALIZE_INVALID_PRESENTATION : LITRYN_CONTENT_REALIZED;
        CHECK(litryn_content_realize(test_allocator_make(&state), &q, &report) == LITRYN_OK &&
              report.outcome == expected);
        const size_t attempts = state.attempts;
        litryn_content_realization_destroy(report.result);
        CHECK(!state.live_count && !state.metadata_error);
        for (size_t i = 1; i <= attempts; ++i)
        {
            state = (test_allocator_state){.fail_on_attempt = i};
            litryn_content_realize_report sentinel = {.outcome = LITRYN_CONTENT_REALIZE_INLINE_ONLY,
                                                      .result = (void *)(uintptr_t)1};
            litryn_content_realize_report out = sentinel;
            CHECK(litryn_content_realize(test_allocator_make(&state), &q, &out) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  memcmp(&out, &sentinel, sizeof(out)) == 0 && !state.live_count &&
                  !state.metadata_error);
            state.fail_on_attempt = 0;
            CHECK(litryn_content_realize(test_allocator_make(&state), &q, &out) == LITRYN_OK &&
                  out.outcome == expected);
            if (!bad)
                CHECK(realization_text(out.result, "A \nB.", NULL));
            else
                CHECK(out.result == NULL &&
                      out.typography_outcome == LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            litryn_content_realization_destroy(out.result);
            CHECK(!state.live_count && !state.metadata_error);
        }
        printf("PASS: mixed reference/default realization allocator sweep bad=%zu attempts=%zu "
               "exact retry verified\n",
               bad, attempts);
        litryn_content_destroy(v);
        destroy(&f);
    }
    return true;
}

static bool chunks(void)
{
    const char *samples[] = {"Hello, Litryn!", "a \t\r\n b", "a\r\n \t\r\nb", " \r\n\r\n ",
                             "a\n\n\n\nb"};
    const char *first[] = {"Hello, Litryn!", "a b", "a", "", "a"};
    const char *second[] = {NULL, NULL, "b", NULL, "b"};
    /* The bytes that end a paragraph, of no mapping. */
    const size_t breaks[] = {0, 0, 2, 2, 3};
    for (size_t c = 0; c < 5; ++c)
    {
        for (size_t split = 0; split <= strlen(samples[c]); ++split)
        {
            litryn_content_builder *b = builder_new();
            litryn_content_handle p[3];
            litryn_content_handle root;
            litryn_content_value *v = NULL;
            litryn_content_outcome o;
            CHECK(b &&
                  litryn_content_text(b, (const unsigned char *)samples[c], split, &o, &p[0]) ==
                      LITRYN_OK &&
                  o == LITRYN_CONTENT_BUILT);
            CHECK(text(b, "", &p[1]) && wrap(b, LITRYN_CONTENT_STRONG, p[1], NULL, 0, &p[1]) &&
                  text(b, samples[c] + split, &p[2]) &&
                  wrap(b, LITRYN_CONTENT_STYLE, p[2], NULL, 0, &p[2]) && sequence(b, p, 3, &root) &&
                  finish(b, root, &v));
            litryn_content_builder_destroy(b);
            litryn_content_realize_request q = realization_request(v);
            litryn_content_realize_report r;
            CHECK(realize(&q, &r) && realization_text(r.result, first[c], second[c]));
            litryn_text_itemization_view view;
            CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result), &view) ==
                  LITRYN_OK);
            size_t covered = 0;
            for (size_t i = 0; i < view.mapping_count; ++i)
            {
                CHECK(litryn_text_mapping_get(&view, i).owner.domain == LITRYN_FLOW_GENERATED);
                covered += litryn_text_mapping_get(&view, i).generated_length;
            }
            CHECK(covered + breaks[c] == strlen(samples[c]));
            litryn_content_realization_destroy(r.result);
            litryn_content_destroy(v);
        }
    }
    litryn_content_builder *b = builder_new();
    litryn_content_handle p[2];
    litryn_content_handle root;
    litryn_content_value *v = NULL;
    CHECK(b && text(b, "Hello, ", &p[0]) && text(b, "Litryn!", &p[1]) &&
          wrap(b, LITRYN_CONTENT_STRONG, p[1], NULL, 0, &p[1]) && sequence(b, p, 2, &root) &&
          finish(b, root, &v));
    litryn_content_builder_destroy(b);
    litryn_content_realize_request q = realization_request(v);
    litryn_content_realize_report r;
    CHECK(realize(&q, &r) && realization_text(r.result, "Hello, Litryn!", NULL));
    litryn_text_itemization_view view;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result), &view) ==
          LITRYN_OK);
    CHECK(view.item_count == 3);
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_typography_context context;
        CHECK(litryn_typography_get_context(view.typography, litryn_text_item_get(&view, i).context,
                                            &context) == LITRYN_OK);
        CHECK(context.values->weight ==
              (i == 2 ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT));
    }
    litryn_content_realization_destroy(r.result);
    litryn_content_destroy(v);
    puts("PASS: C Hello exact marks; every ASCII chunk boundary, empty wrappers and mapping "
         "coverage");
    return true;
}

static bool independent_work(void)
{
    size_t previous_visits = 0;
    size_t previous_bytes = 0;
    for (size_t n = 1; n <= 1000; n *= 10)
    {
        char buffer[3001];
        for (size_t i = 0; i < n; ++i)
        {
            buffer[3 * i] = 'x';
            buffer[3 * i + 1] = '\n';
            buffer[3 * i + 2] = '\n';
        }
        buffer[3 * n] = 0;
        fixture f;
        CHECK(create(&f, buffer, 0));
        litryn_content_binding binding;
        CHECK(binding_root(&f, 0, &binding));
        litryn_content_builder *b = builder_new();
        litryn_content_handle h;
        litryn_content_value *v = NULL;
        CHECK(b && authored_leaf(b, &binding, &h) && finish(b, h, &v));
        litryn_content_builder_destroy(b);
        litryn_content_realize_request q = realization_request(v);
        q.bindings = &binding;
        q.binding_count = 1;
        litryn_content_realize_report r;
        CHECK(realize(&q, &r));
        CHECK(r.work.flow.visits > previous_visits && r.work.source_bytes > previous_bytes);
        previous_visits = r.work.flow.visits;
        previous_bytes = r.work.source_bytes;
        printf("PASS: selected subtree paragraphs=%zu visits=%zu source_bytes=%zu\n", n,
               previous_visits, previous_bytes);
        litryn_content_realization_destroy(r.result);
        litryn_content_destroy(v);
        destroy(&f);
    }
    litryn_content_builder *b = builder_new();
    litryn_content_handle h;
    litryn_content_value *v = NULL;
    CHECK(b && text(b, "x", &h));
    for (size_t i = 0; i < 10000; ++i)
        CHECK(wrap(b, LITRYN_CONTENT_STRONG, h, NULL, 0, &h));
    CHECK(finish(b, h, &v));
    litryn_content_builder_destroy(b);
    litryn_content_realize_request q = realization_request(v);
    /* Room for 10001 contexts, whatever a context's size: this case measures depth alone. */
    q.limits.storage_bytes = 256 * 1024 * 1024;
    litryn_content_realize_report r;
    CHECK(realize(&q, &r) && realization_text(r.result, "x", NULL) && r.work.depth == 10001);
    litryn_content_realization_destroy(r.result);
    q.limits.depth = 10000;
    CHECK(litryn_content_realize(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
          r.outcome == LITRYN_CONTENT_REALIZE_LIMIT && r.limit == LITRYN_FLOW_LIMIT_DEPTH &&
          r.result == NULL);
    litryn_content_destroy(v);
    puts("PASS: iterative 10000-wrapper realization/destruction and exact depth refusal");
    return true;
}

static bool authored_flow(void)
{
    const struct
    {
        const char *source, *first, *second;
    } cases[] = {
        {"Before\n\\strong{important words}\nafter.", "Before important words after.", NULL},
        {"Before \\strong{A.}\n\n\\strong{B.} after.", "Before A.", "B. after."},
        {"Before \\emph{A.}\r\r\\emph{B.} after.", "Before A.", "B. after."},
        {"Before \\strong{A.}\r\n\r\n\\strong{B.} after.", "Before A.", "B. after."},
        {"Before \\format(font-weight: 700){A.}\n\n\\format(font-weight: 700){B.} after.",
         "Before A.", "B. after."},
        {"a \\format{ b} c", "a b c", NULL},
        {"a\n-- [note]\nb \\space()\\space()\\newline()\\newline() c", "a b   \n\nc", NULL},
        {"\\strong{One \\format(italic: true){two.}}\n\n\\strong{\\format(italic: true){Three.} "
         "Four.}",
         "One two.", "Three. Four."},
        {"a\\{b\\} c", "a{b} c", NULL}};

    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_content_binding binding;
            CHECK(binding_root(&f, 0, &binding));
            litryn_content_builder *b = builder_new();
            litryn_content_handle h;
            litryn_content_value *v = NULL;
            CHECK(b && authored_leaf(b, &binding, &h) && finish(b, h, &v));
            litryn_content_builder_destroy(b);
            litryn_content_realize_request q = realization_request(v);
            q.bindings = &binding;
            q.binding_count = 1;
            litryn_content_realize_report r;
            CHECK(realize(&q, &r) && realization_text(r.result, cases[i].first, cases[i].second));
            litryn_text_itemization_view view;
            CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result), &view) ==
                  LITRYN_OK);
            litryn_typography_request tq = {.source = f.source,
                                            .source_id = source_id,
                                            .authored = f.authored,
                                            .baseline = q.baseline};
            litryn_typography_resolution tr;
            CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
                  tr.outcome == LITRYN_TYPOGRAPHY_RESOLVED);
            litryn_text_itemize_report ir;
            CHECK(litryn_text_itemize(litryn_allocator_system(), f.source, source_id, tr.result,
                                      &ir) == LITRYN_OK &&
                  ir.outcome == LITRYN_TEXT_ITEMIZED);
            litryn_text_itemization_view oracle;
            CHECK(litryn_text_itemization_get(ir.result, &oracle) == LITRYN_OK &&
                  view.utf8_length == oracle.utf8_length && same_text(&view, &oracle) &&
                  view.paragraph_count == oracle.paragraph_count &&
                  view.mapping_count == oracle.mapping_count);
            for (size_t j = 0; j < view.mapping_count; ++j)
            {
                CHECK(litryn_text_mapping_get(&view, j).origin.start ==
                          litryn_text_mapping_get(&oracle, j).origin.start &&
                      litryn_text_mapping_get(&view, j).origin.length ==
                          litryn_text_mapping_get(&oracle, j).origin.length &&
                      litryn_text_mapping_get(&view, j).role ==
                          litryn_text_mapping_get(&oracle, j).role);
            }
            litryn_content_occurrence sentinel = {.parent = 987};
            litryn_content_occurrence out = sentinel;
            CHECK(litryn_content_realization_occurrence(r.result, &(litryn_content_cursor){0},
                                                        SIZE_MAX,
                                                        &out) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  memcmp(&out, &sentinel, sizeof(out)) == 0);
            litryn_text_itemization_destroy(ir.result);
            litryn_typography_destroy(tr.result);
            litryn_content_realization_destroy(r.result);
            litryn_content_destroy(v);
            destroy(&f);
        }
    }
    puts("PASS: authored adapter independent flow/atom expectations and source mapping oracle in "
         "three storage modes");
    return true;
}

static bool escaped_property_budget(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
        for (unsigned defaults = 0; defaults < 2; ++defaults)
        {
            char source[2048];
            const char *open =
                defaults ? "\\style(basic, font-family: \"" : "\\format(font-family: \"";
            size_t used = strlen(open);
            memcpy(source, open, used);
            for (size_t i = 0; i < 256; ++i)
            {
                memcpy(source + used, "\\u{41}", 6);
                used += 6;
            }
            const char *close = defaults ? "\")\n\\document(style: basic)\n\nX" : "\"){X}";
            memcpy(source + used, close, strlen(close) + 1);
            fixture f;
            CHECK(create(&f, source, mode));
            litryn_content_binding binding;
            CHECK(binding_root(&f, 0, &binding));
            litryn_content_builder *b = builder_new();
            litryn_content_handle root;
            litryn_content_value *value = NULL;
            CHECK(b && authored_leaf(b, &binding, &root) && finish(b, root, &value));
            litryn_content_builder_destroy(b);
            litryn_content_realize_request q = realization_request(value);
            q.bindings = &binding;
            q.binding_count = 1;
            const litryn_content_document_context document = {
                .source = f.source, .authored = f.authored, .source_id = source_id};
            if (defaults)
                q.document = &document;
            litryn_content_realize_report prior;
            CHECK(realize(&q, &prior) && realization_text(prior.result, "X", NULL));
            const size_t charge = prior.work.flow.bytes;
            CHECK(charge >= 1536 && prior.work.typography.source_bytes < 100);
            const size_t caps[] = {64, charge - 1, charge, charge + 1};
            for (size_t i = 0; i < 4; ++i)
            {
                q.limits.inspected_bytes = caps[i];
                litryn_content_realize_report r;
                CHECK(litryn_content_realize(litryn_allocator_system(), &q, &r) == LITRYN_OK);
                if (i < 2)
                    CHECK(r.outcome == LITRYN_CONTENT_REALIZE_LIMIT &&
                          r.limit == LITRYN_FLOW_LIMIT_BYTES && r.result == NULL &&
                          r.work.flow.bytes <= caps[i]);
                else
                {
                    CHECK(r.outcome == LITRYN_CONTENT_REALIZED && r.work.flow.bytes == charge);
                    litryn_content_realization_destroy(r.result);
                }
                CHECK(realization_text(prior.result, "X", NULL));
            }
            litryn_text_itemization_view items;
            litryn_typography_context context;
            const char *family;
            CHECK(litryn_text_itemization_get(litryn_content_realization_items(prior.result),
                                              &items) == LITRYN_OK &&
                  items.item_count == 1 &&
                  litryn_typography_get_context(items.typography,
                                                litryn_text_item_get(&items, 0).context,
                                                &context) == LITRYN_OK &&
                  context.values->font_family.length == 256 &&
                  litryn_typography_get_text(items.typography, context.values->font_family,
                                             &family) == LITRYN_OK);
            for (size_t i = 0; i < 256; ++i)
                CHECK(family[i] == 'A');
            litryn_content_realization_destroy(prior.result);
            litryn_content_destroy(value);
            destroy(&f);
        }
    puts("PASS bounded escaped family: authored local/default typography, byte-only refusal, exact "
         "boundary/retry and prior realization intact");
    return true;
}

/* The item search against a linear scan over a view whose middle chunks hold no items (persistent
 * empty paragraphs): every bound, every position, every hint. */
static bool item_search_matches_scan(const litryn_text_itemization_view *v)
{
    size_t empty = 0;
    litryn_text_cursor chunks = {0};
    for (size_t c = 0; c + 1 < v->chunk_count; ++c)
    {
        empty += !litryn_text_place_at(&chunks, v->chunks, c)->chunk->item_count;
    }
    CHECK(empty);
    const litryn_text_item_bound bounds[] = {LITRYN_TEXT_ITEM_ENDS_PAST,
                                             LITRYN_TEXT_ITEM_ENDS_AT_OR_PAST,
                                             LITRYN_TEXT_ITEM_STARTS_AT_OR_PAST};
    for (size_t b = 0; b < 3; ++b)
    {
        for (size_t x = 0; x <= v->utf8_length + 1; ++x)
        {
            size_t expected = v->item_count;
            for (size_t i = 0; i < v->item_count; ++i)
            {
                const litryn_text_item t = litryn_text_item_get(v, i);
                const size_t end = t.logical_start + t.logical_length;
                if (b == 0 ? end > x : b == 1 ? end >= x : t.logical_start >= x)
                {
                    expected = i;
                    break;
                }
            }
            for (size_t h = 0; h <= v->item_count + 1; ++h)
            {
                for (size_t start = 0; start < v->chunk_count; ++start)
                {
                    litryn_text_cursor at = {0};
                    (void)litryn_text_cursor_seek(&at, v->chunks, start);
                    size_t probes = 0;
                    CHECK(litryn_text_item_search(v, &at, bounds[b], x,
                                                  h > v->item_count ? SIZE_MAX : h,
                                                  &probes) == expected);
                }
            }
        }
    }
    return true;
}

static bool persistent_empty(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, "A\n\n\\blankline()\n\n\\blankline()\n\nB", mode));
        litryn_content_binding binding;
        CHECK(binding_root(&f, 0, &binding));
        litryn_content_builder *builder = builder_new();
        litryn_content_handle h;
        litryn_content_value *value = NULL;
        CHECK(builder && authored_leaf(builder, &binding, &h) && finish(builder, h, &value));
        litryn_content_builder_destroy(builder);
        litryn_content_realize_request q = realization_request(value);
        q.bindings = &binding;
        q.binding_count = 1;
        test_allocator_state memory = {0};
        litryn_content_realize_report report;
        CHECK(litryn_content_realize(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
              report.result);
        const size_t sites = memory.attempts;
        litryn_text_itemization_view view;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(report.result), &view) ==
              LITRYN_OK);
        CHECK(view.paragraph_count == 4 && view.utf8_length == 2 && text_reads(&view, 0, "AB", 2) &&
              report.work.flow.persistent_empty == 2);
        CHECK(item_search_matches_scan(&view));
        for (size_t i = 1; i < 3; ++i)
        {
            const litryn_text_paragraph p_at = litryn_text_paragraph_get(&view, i);
            const litryn_text_paragraph *p = &p_at;
            CHECK(p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY &&
                  p->logical_start == 1 && !p->logical_length && !p->item_count &&
                  !p->mapping_count && p->marker_origin.length == 12 &&
                  p->identity.domain == LITRYN_FLOW_AUTHORED);
        }
        CHECK(litryn_text_paragraph_get(&view, 1).identity.occurrence !=
                  litryn_text_paragraph_get(&view, 2).identity.occurrence &&
              !litryn_authored_handle_equal(litryn_text_paragraph_get(&view, 1).owner,
                                            litryn_text_paragraph_get(&view, 2).owner));
        for (size_t limit = 1; limit <= 3; ++limit)
        {
            q.limits.persistent_empty = limit;
            litryn_content_realize_report limited;
            CHECK(litryn_content_realize(litryn_allocator_system(), &q, &limited) == LITRYN_OK);
            if (limit < 2)
                CHECK(!limited.result && limited.outcome == LITRYN_CONTENT_REALIZE_LIMIT &&
                      limited.limit == LITRYN_FLOW_LIMIT_EMPTY);
            else
                CHECK(limited.result && limited.work.flow.persistent_empty == 2);
            litryn_content_realization_destroy(limited.result);
        }
        q.limits.persistent_empty = 10000;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            test_allocator_state allocation = {.fail_on_attempt = fail};
            litryn_content_realize_report candidate = report;
            CHECK(litryn_content_realize(test_allocator_make(&allocation), &q, &candidate) ==
                      LITRYN_ERROR_OUT_OF_MEMORY &&
                  candidate.result == report.result && !allocation.live_count);
            allocation.fail_on_attempt = 0;
            CHECK(litryn_content_realize(test_allocator_make(&allocation), &q, &candidate) ==
                      LITRYN_OK &&
                  candidate.result);
            litryn_content_realization_destroy(candidate.result);
            CHECK(!allocation.live_count && !allocation.metadata_error);
        }
        q.inline_only = true;
        litryn_content_realize_report refused;
        CHECK(litryn_content_realize(litryn_allocator_system(), &q, &refused) == LITRYN_OK &&
              !refused.result && refused.outcome == LITRYN_CONTENT_REALIZE_INLINE_ONLY);
        litryn_content_realization_destroy(report.result);
        CHECK(!memory.live_count && !memory.metadata_error);
        litryn_content_destroy(value);
        destroy(&f);
        printf("persistent-empty realization storage=%u allocation sites=%zu, below/at/above count "
               "limit\n",
               mode, sites);
    }
    return true;
}

static bool headings(void)
{
    const char *bodies[] = {"Title æ\ncontinued", "", " \t", "A\n\nB"};
    for (unsigned level = 1; level <= 3; ++level)
        for (size_t k = 0; k < 4; ++k)
        {
            litryn_content_builder *b = builder_new();
            litryn_content_handle body, heading, root, parts[3];
            litryn_content_outcome outcome;
            CHECK(b && text(b, bodies[k], &body));
            CHECK(heading_at(b, 0, body, &outcome, &heading) == LITRYN_OK &&
                  outcome == LITRYN_CONTENT_INVALID_INPUT);
            CHECK(heading_at(b, 7, body, &outcome, &heading) == LITRYN_OK &&
                  outcome == LITRYN_CONTENT_INVALID_INPUT);
            CHECK(heading_at(b, level, body, &outcome, &heading) == LITRYN_OK &&
                  outcome == LITRYN_CONTENT_BUILT);
            CHECK(text(b, "Before", &parts[0]) && text(b, "After", &parts[2]));
            parts[1] = heading;
            CHECK(sequence(b, parts, 3, &root));
            litryn_content_value *v = NULL;
            CHECK(finish(b, root, &v));
            litryn_content_builder_destroy(b);
            litryn_content_realize_request q = realization_request(v);
            litryn_content_realize_report r;
            test_allocator_state memory = {0};
            CHECK(litryn_content_realize(test_allocator_make(&memory), &q, &r) == LITRYN_OK);
            if (k == 3) /* Two paragraphs; one with no text is its kind's empty line. */
                CHECK(r.result == NULL && r.outcome != LITRYN_CONTENT_REALIZED);
            else
            {
                CHECK(r.result != NULL && r.outcome == LITRYN_CONTENT_REALIZED);
                litryn_text_itemization_view items;
                CHECK(litryn_text_itemization_get(litryn_content_realization_items(r.result),
                                                  &items) == LITRYN_OK);
                CHECK(items.paragraph_count == 3 &&
                      litryn_text_paragraph_of(&items, 0)->heading_level == 0 &&
                      litryn_text_paragraph_of(&items, 1)->heading_level == level &&
                      litryn_text_paragraph_of(&items, 2)->heading_level == 0);
                litryn_typography_context context;
                CHECK(litryn_typography_get_context(items.typography,
                                                    litryn_text_paragraph_get(&items, 1).context,
                                                    &context) == LITRYN_OK);
                CHECK(context.values->weight == LITRYN_TYPOGRAPHY_BOLD);
                const litryn_u64 n[] = {5, 25, 11}, d[] = {24, 144, 72};
                CHECK(context.values->font_size.absolute.numerator == n[level - 1] &&
                      context.values->font_size.absolute.denominator == d[level - 1]);
            }
            litryn_content_realization_destroy(r.result);
            CHECK(memory.live_count == 0);
            if (k == 0 && level == 1)
            {
                for (size_t fail = 1; fail <= memory.attempts; ++fail)
                {
                    test_allocator_state broken = {.fail_on_attempt = fail};
                    litryn_content_realize_report candidate = {0};
                    CHECK(litryn_content_realize(test_allocator_make(&broken), &q, &candidate) ==
                          LITRYN_ERROR_OUT_OF_MEMORY);
                    CHECK(candidate.result == NULL && broken.live_count == 0);
                }
                q.baseline.font_size.absolute.numerator = UINT64_MAX;
                q.baseline.font_size.absolute.denominator = 1;
                CHECK(litryn_content_realize(litryn_allocator_system(), &q, &r) == LITRYN_OK &&
                      r.result == NULL && r.typography_outcome == LITRYN_TYPOGRAPHY_OVERFLOW);
            }
            litryn_content_destroy(v);
        }
    return true;
}

static bool paragraph_scopes(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f,
                     "\\style(s,font-size:18pt,leading:26pt,composer:line)\n"
                     "\\page(p,width:6in,height:8in,bleed:0in)\n"
                     "\\story(body,through:[]){A\n\n\\block(s){B}}\n",
                     mode));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_publishing_view model;
        CHECK(litryn_publishing_get(graph.result, &model) == LITRYN_OK);
        litryn_content_binding binding;
        CHECK(binding_root(&f, 0, &binding));
        binding.reference.content = model.stories[0].body;
        litryn_content_builder *b = builder_new();
        litryn_content_handle children[3], root;
        litryn_content_value *value;
        CHECK(b && text(b, "X", &children[0]) && authored_leaf(b, &binding, &children[1]) &&
              text(b, "Y", &children[2]) && sequence(b, children, 3, &root) &&
              finish(b, root, &value));
        litryn_content_builder_destroy(b);
        litryn_content_document_context document = {.source = f.source,
                                                    .source_id = source_id,
                                                    .authored = f.authored,
                                                    .publishing = graph.result};
        litryn_content_realize_request q = realization_request(value);
        q.document = &document;
        q.bindings = &binding;
        q.binding_count = 1;
        litryn_content_realize_report report;
        CHECK(realize(&q, &report));
        litryn_text_itemization_view v;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(report.result), &v) ==
                  LITRYN_OK &&
              v.paragraph_count == 3 && v.utf8_length == 4 && text_reads(&v, 0, "XABY", 4));
        CHECK(litryn_text_paragraph_get(&v, 0).logical_start == 0 &&
              litryn_text_paragraph_get(&v, 0).logical_length == 2 &&
              !litryn_text_paragraph_of(&v, 0)->paragraph_defaults->specified);
        CHECK(litryn_text_paragraph_get(&v, 1).logical_start == 2 &&
              litryn_text_paragraph_get(&v, 1).logical_length == 1 &&
              litryn_text_paragraph_of(&v, 1)->paragraph_defaults->specified == 1);
        CHECK(litryn_text_paragraph_get(&v, 2).logical_start == 3 &&
              litryn_text_paragraph_get(&v, 2).logical_length == 1 &&
              !litryn_text_paragraph_of(&v, 2)->paragraph_defaults->specified);
        litryn_content_realization_destroy(report.result);
        /* The nonexecuting authored adapter selects the same actual story and
         * must establish the same explicit scope edges without native events. */
        const litryn_typography_request tq = {.source = f.source,
                                              .source_id = source_id,
                                              .authored = f.authored,
                                              .publishing = graph.result,
                                              .baseline = q.baseline};
        litryn_typography_resolution tr;
        CHECK(litryn_typography_resolve(litryn_allocator_system(), &tq, &tr) == LITRYN_OK &&
              tr.result);
        litryn_text_itemize_report ir = {0};
        const litryn_result itemized =
            litryn_text_itemize(litryn_allocator_system(), f.source, source_id, tr.result, &ir);
        if (itemized != LITRYN_OK || !ir.result)
            fprintf(stderr,
                    "paragraph authored adapter mode=%u status=%u outcome=%u contexts=%zu\n", mode,
                    itemized, ir.outcome, ir.work.contexts);
        CHECK(itemized == LITRYN_OK && ir.result);
        CHECK(litryn_text_itemization_get(ir.result, &v) == LITRYN_OK && v.paragraph_count == 2 &&
              v.utf8_length == 2 && text_reads(&v, 0, "AB", 2) &&
              !litryn_text_paragraph_of(&v, 0)->paragraph_defaults->specified &&
              litryn_text_paragraph_of(&v, 1)->paragraph_defaults->specified == 1);
        litryn_text_itemization_destroy(ir.result);
        if (!mode)
        {
            test_allocator_state memory = {0};
            CHECK(litryn_text_itemize(test_allocator_make(&memory), f.source, source_id, tr.result,
                                      &ir) == LITRYN_OK &&
                  ir.result);
            const size_t attempts = memory.attempts;
            litryn_text_itemization_destroy(ir.result);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                memory.fail_on_attempt = memory.attempts + fail;
                const litryn_text_itemize_report marker = {.outcome =
                                                               LITRYN_TEXT_ITEMIZE_INLINE_ONLY};
                ir = marker;
                CHECK(litryn_text_itemize(test_allocator_make(&memory), f.source, source_id,
                                          tr.result, &ir) == LITRYN_ERROR_OUT_OF_MEMORY &&
                      !memcmp(&ir, &marker, sizeof(ir)) && !memory.live_count &&
                      !memory.metadata_error);
            }
        }
        litryn_typography_destroy(tr.result);
        q.inline_only = true;
        CHECK(litryn_content_realize(litryn_allocator_system(), &q, &report) == LITRYN_OK &&
              !report.result && report.outcome == LITRYN_CONTENT_REALIZE_INLINE_ONLY);
        litryn_content_destroy(value);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS standalone paragraph scope, generated sibling restoration and inline-only refusal");
    return true;
}

int main(void)
{
    if (!paragraph_scopes() || !headings() || !persistent_empty() || !binding_order(false) ||
        !escaped_property_budget() || !authored_flow() || !chunks() || !independent_work() ||
        !source_updates() || !mixed_failures() || !budgets() || !locality() || !references() ||
        !defaults() || !generated() || !whitespace() || !shared_contexts() || !limits_failures())
        return 1;
    puts("PASS: native Content realization");
    return 0;
}
