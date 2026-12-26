#include "authored_update.h"
#include "command_fixture.h"
#include "lua_runtime.h"
#include "realization_checks.h"
#include "syntax_evidence.h"
#include "typography_basis.h"
#include <stdint.h>

static litryn_luajit_command_request command_request(const fixture *f)
{
    const litryn_command_bind_request binding = binding_request(f, "unused", NULL);
    /* The helpers are a root \\lua, as in a document; a nested one is only a value site. */
    litryn_authored_handle setup = litryn_authored_handle_null();
    litryn_authored_handle root;
    litryn_authored_node_info info;
    if (litryn_authored_result_root_content(f->authored, &root) == LITRYN_OK &&
        litryn_authored_result_node(f->authored, root, &info) == LITRYN_OK)
        for (size_t i = info.child_count; i-- > 0;)
        {
            litryn_authored_handle child;
            litryn_authored_node_info n;
            if (litryn_authored_result_child(f->authored, root, i, &child) == LITRYN_OK &&
                litryn_authored_result_node(f->authored, child, &n) == LITRYN_OK &&
                n.kind == LITRYN_AUTHORED_LUA)
                setup = child;
        }
    return (litryn_luajit_command_request){
        .setup = {.source = f->source,
                  .authored = f->authored,
                  .source_id = source_id,
                  .revision = litryn_source_revision(f->source),
                  .source_length = litryn_source_length(f->source),
                  .site = setup,
                  .mode = LITRYN_LUAJIT_EVALUATE,
                  .limits = {.payload_bytes = 65536,
                             .vm_bytes = 4 * 1024 * 1024,
                             .instructions = 100000,
                             .result_bytes = 4096,
                             .diagnostic_bytes = 256,
                             .input_count = 64,
                             .native_operations = 10000,
                             .table_entries = 100000,
                             .content = {.storage_bytes = 8 * 1024 * 1024,
                                         .nodes = 20000,
                                         .edges = 40000,
                                         .text_bytes = 100000,
                                         .depth = 20000}}},
        .invocation = binding.invocation,
        .identity = 177,
        .registrations = 100,
        .registry = command_limits(),
        .binding = command_limits(),
        .declared = f->declared};
}

static bool invoke(const fixture *f, litryn_luajit_result **out, litryn_luajit_view *view)
{
    const litryn_luajit_command_request r = command_request(f);
    CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, out) == LITRYN_OK);
    CHECK(litryn_luajit_get(*out, view) == LITRYN_OK);
    if (view->outcome != LITRYN_LUAJIT_EVALUATED)
        fprintf(stderr,
                "command outcome=%d phase=%d refusal=%d binding=%d field=%zu diagnostic=%.*s\n",
                view->outcome, view->invocation.phase, view->invocation.outcome,
                view->invocation.binding.outcome, view->invocation.binding.field,
                (int)view->diagnostic_length, view->diagnostic);
    CHECK(view->outcome == LITRYN_LUAJIT_EVALUATED && view->kind == LITRYN_LUAJIT_CONTENT &&
          view->work.vm_live_bytes == 0);
    return true;
}

static bool realize(const fixture *f, const litryn_luajit_view *v, litryn_content_realization **out)
{
    litryn_content_binding bindings[64];
    size_t count = 0;
    for (size_t i = 0; i < litryn_command_binding_count(v->invocation.binding.result); ++i)
    {
        litryn_command_field field;
        litryn_command_input input;
        CHECK(litryn_command_binding_input(v->invocation.binding.result, i, &field, &input) ==
              LITRYN_OK);
        if (input.presence != LITRYN_COMMAND_ABSENT && field.type == LITRYN_COMMAND_CONTENT)
        {
            CHECK(count < 64);
            bindings[count++] = (litryn_content_binding){
                .source = f->source, .authored = f->authored, .reference = input.value.as.content};
        }
    }
    litryn_content_realize_request r = realization_request(v->content);
    r.bindings = bindings;
    r.binding_count = count;
    litryn_content_realize_report report;
    CHECK(litryn_content_realize(litryn_allocator_system(), &r, &report) == LITRYN_OK);
    if (report.outcome != LITRYN_CONTENT_REALIZED)
        fprintf(stderr, "realize outcome %d typography %d\n", report.outcome,
                report.typography_outcome);
    CHECK(report.outcome == LITRYN_CONTENT_REALIZED);
    *out = report.result;
    return true;
}

static bool examples(void)
{
    const struct
    {
        const char *source, *first, *second;
    } cases[] = {
        {"\\command(important, inputs: (prefix: \"Important: \", size: 11pt, italic: false), "
         "takes: blocks){ return "
         "doc.format({font_size=size,italic=italic,body=doc.strong({body="
         "doc.content({doc.text(prefix),body})})}) }\n"
         "\n"
         "\\important(prefix: \"Note: \", size: 10pt, italic: true){First paragraph.\n"
         "\n"
         "Second paragraph.}",
         "Note: First paragraph.", "Second paragraph."},
        {"\\command(important, inputs: (prefix: \"Important: \", size: 11pt, italic: false), "
         "takes: inline){ return "
         "doc.format({font_size=size,italic=italic,body=doc.strong({body="
         "doc.content({doc.text(prefix),body})})}) }\n"
         "\n"
         "\\important{Text.}",
         "Important: Text.", NULL},
        /* Only the body is Content from source; other inputs are values. */
        {"\\command(versus, inputs: (separator: \" versus \", right: string), takes: inline){ "
         "return join(body, separator, doc.text(right)) }\n"
         "\\lua{function join(a,s,b) return doc.content({a,doc.text(s),b}) end}\n\n"
         "\\versus(right: \"B\"){A}",
         "A versus B", NULL},
        {"\\command(versus, inputs: (separator: \" versus \", right: string), takes: inline){ "
         "doc.content({body,doc.text(separator),doc.text(right)}) }\n\n"
         "\\versus(separator: \" / \", right: \"B\"){A}",
         "A / B", NULL},
        {"\\command(pair, inputs: (right: string, caption: string), takes: inline){\n"
         "  local p = {body, doc.text(' / '), doc.text(right), doc.text(' — '), "
         "doc.text(caption)}\n"
         "  return doc.content(p)\n"
         "}\n\n"
         "\\pair(caption: \"Comparison\", right: \"B\"){A}",
         "A / B — Comparison", NULL},
        {"\\command(b, takes: inline){ doc.strong({body=body}) }\n\n\\b{important words}",
         "important words", NULL},
        {"\\command(short, takes: inline){ return doc.strong({body=body}) }\n\n"
         "\\short{Text}",
         "Text", NULL},
        {"\\command(s, inputs: (language: symbol, font-size: length), takes: inline){ "
         "doc.format({language=language, font_size=font_size, body=body}) }\n\n"
         "\\s(language: EN-gb, font-size: 10pt){Styled}",
         "Styled", NULL},
        {"\\command(tokens){ return doc.text('Registered') }\n"
         "\n"
         "\\tokens",
         "Registered", NULL},
        {"\\command(namespace){ return doc.text('Registered') }\n"
         "\n"
         "\\namespace",
         "Registered", NULL},
        {"\\command(chapter){ return doc.text('Registered') }\n"
         "\n"
         "\\chapter",
         "Registered", NULL},
        {"\\command(field){ return doc.text('Registered') }\n"
         "\n"
         "\\field",
         "Registered", NULL},
        {"\\command(cit){ return doc.text('Registered') }\n"
         "\n"
         "\\cit",
         "Registered", NULL}};

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            fixture f;
            CHECK(create(&f, cases[i].source, mode));
            litryn_luajit_result *result = NULL;
            litryn_luajit_view v;
            CHECK(invoke(&f, &result, &v));
            CHECK(v.command && v.invocation.identity == 177 &&
                  v.invocation.registration_count >= 1);
            litryn_content_realization *realized = NULL;
            CHECK(realize(&f, &v, &realized));
            litryn_luajit_destroy(result);
            destroy(&f);
            CHECK(realization_text(realized, cases[i].first, cases[i].second));
            litryn_text_itemization_view items;
            CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &items) ==
                  LITRYN_OK);
            for (size_t item = 0; item < items.item_count; ++item)
            {
                litryn_typography_context context;
                CHECK(litryn_typography_get_context(items.typography,
                                                    litryn_text_item_get(&items, item).context,
                                                    &context) == LITRYN_OK);
                if (i < 2)
                {
                    CHECK(context.values->font_size.absolute.numerator == (i == 0 ? 5u : 11u) &&
                          context.values->font_size.absolute.denominator == (i == 0 ? 36u : 72u));
                    CHECK(context.values->weight == LITRYN_TYPOGRAPHY_BOLD &&
                          context.values->style ==
                              (i == 0 ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE));
                }
                if (i == 5 || i == 6)
                    CHECK(context.values->weight == LITRYN_TYPOGRAPHY_BOLD);
                if (i == 7)
                {
                    const char *language;
                    CHECK(litryn_typography_get_text(items.typography, context.values->language,
                                                     &language) == LITRYN_OK &&
                          context.values->language.length == 5 &&
                          memcmp(language, "en-gb", 5) == 0);
                }
            }
            litryn_content_realization_destroy(realized);
        }
    puts("PASS declared important/default versus/custom pair/named Content/strong/format: "
         "canonical reusable fragmented, detached realization");
    return true;
}

static bool refusals(void)
{
    static const char x[] = "\\command(x){ return doc.text('ok') }\n";

    const struct
    {
        const char *declare, *setup, *call;
        litryn_luajit_outcome result;
        litryn_luajit_command_outcome command;
    } cases[] = {
        /* The helpers run first and return nothing. */
        {x, "return nil", "\\x", LITRYN_LUAJIT_COMMAND_ERROR, LITRYN_LUAJIT_COMMAND_SETUP_ARITY},
        {x, "", "\\y", LITRYN_LUAJIT_COMMAND_ERROR, LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME},
        /* Binding precedes the body, which would otherwise loop. */
        {"\\command(x, takes: inline){ while true do end }\n", "", "\\x",
         LITRYN_LUAJIT_COMMAND_ERROR, LITRYN_LUAJIT_COMMAND_BINDING},
        {"\\command(x, inputs: (s: length)){ while true do end }\n", "",
         "\\x(s: \\lua{while true do end})", LITRYN_LUAJIT_COMMAND_ERROR,
         LITRYN_LUAJIT_COMMAND_BINDING},
        {"\\command(x){ return 1 }\n", "", "\\x", LITRYN_LUAJIT_COMMAND_ERROR,
         LITRYN_LUAJIT_COMMAND_RETURN_TYPE},
        {"\\command(x){ }\n", "", "\\x", LITRYN_LUAJIT_RESULT_ARITY,
         LITRYN_LUAJIT_COMMAND_COMPLETE},
        {"\\command(x){ return doc.text('a'),doc.text('b') }\n", "", "\\x",
         LITRYN_LUAJIT_RESULT_ARITY, LITRYN_LUAJIT_COMMAND_COMPLETE},
        {x, "while true do end", "\\x", LITRYN_LUAJIT_INSTRUCTION_LIMIT,
         LITRYN_LUAJIT_COMMAND_COMPLETE},
        {"\\command(x){ while true do end }\n", "", "\\x", LITRYN_LUAJIT_INSTRUCTION_LIMIT,
         LITRYN_LUAJIT_COMMAND_COMPLETE},
        {"\\command(x){ local z=nil return z.x }\n", "", "\\x", LITRYN_LUAJIT_RUNTIME_ERROR,
         LITRYN_LUAJIT_COMMAND_COMPLETE},
        {"\\command(x){ return doc.text('a' }\n", "", "\\x", LITRYN_LUAJIT_COMPILE_ERROR,
         LITRYN_LUAJIT_COMMAND_COMPLETE},
        {"\\command(x){ goto done ::done:: return doc.text('a') }\n", "", "\\x",
         LITRYN_LUAJIT_COMPILE_ERROR, LITRYN_LUAJIT_COMMAND_COMPLETE},
        /* A body is its own chunk: the helpers' locals are not in scope. */
        {"\\command(x){ return doc.text(hidden .. '') }\n", "local hidden = 'h'", "\\x",
         LITRYN_LUAJIT_RUNTIME_ERROR, LITRYN_LUAJIT_COMMAND_COMPLETE},
        {x, "x = nil", "\\x", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_COMMAND_COMPLETE}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%s\\lua{%s}\n\n%s", cases[i].declare,
                       cases[i].setup, cases[i].call) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        const litryn_luajit_command_request r = command_request(&f);
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK);
        CHECK(litryn_luajit_get(result, &v) == LITRYN_OK);
        if (v.outcome != cases[i].result ||
            (v.outcome == LITRYN_LUAJIT_COMMAND_ERROR && v.invocation.outcome != cases[i].command))
            fprintf(stderr, "refusal %zu actual %d/%d expected %d/%d %.*s\n", i, v.outcome,
                    v.invocation.outcome, cases[i].result, cases[i].command,
                    (int)v.diagnostic_length, v.diagnostic);
        CHECK(v.outcome == cases[i].result && v.work.vm_live_bytes == 0);
        if (v.outcome != LITRYN_LUAJIT_EVALUATED)
            CHECK(v.content == NULL && v.invocation.binding.result == NULL);
        if (v.outcome == LITRYN_LUAJIT_COMMAND_ERROR)
            CHECK(v.invocation.outcome == cases[i].command);
        if (v.invocation.outcome == LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME)
        {
            static const char message[] = "No command has this name";
            const size_t length = strlen(cases[i].call);
            CHECK(v.invocation.phase == LITRYN_LUAJIT_BIND_PHASE && !v.has_line_range &&
                  v.invocation.whole.start == strlen(source) - length &&
                  v.invocation.whole.length == length);
            CHECK(v.diagnostic_length == sizeof(message) - 1 && !v.diagnostic_truncated &&
                  !memcmp(v.diagnostic, message, sizeof(message) - 1));
            litryn_luajit_command_request short_read = r;
            short_read.setup.limits.diagnostic_bytes = 10;
            litryn_luajit_destroy(result);
            result = NULL;
            CHECK(litryn_luajit_invoke(litryn_allocator_system(), &short_read, &result) ==
                  LITRYN_OK);
            CHECK(litryn_luajit_get(result, &v) == LITRYN_OK &&
                  v.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                  v.invocation.outcome == LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME &&
                  v.diagnostic_truncated && v.diagnostic_length == 10 &&
                  v.work.diagnostic_bytes == 10 && !memcmp(v.diagnostic, message, 10));
        }
        /* A body's error is located on its own line in the source. */
        if (v.outcome == LITRYN_LUAJIT_RUNTIME_ERROR && v.has_line_range)
            CHECK(v.line_range.start > 0 &&
                  memcmp(source + v.line_range.start, "\\command", 8) != 0);
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    puts("PASS command helper/binding/no-execution/return/termination/scope refusal matrix");
    return true;
}

/* A body's diagnostic names its own line, not the preamble's, and an error inside a helper the
 * body calls is located in the helper. */
static bool diagnostic_lines(void)
{
    const struct
    {
        const char *source, *line;
    } cases[] = {
        {"\\command(x){\n  local a = 1\n  local z = nil return z.x\n}\n\n\\x",
         "  local z = nil return z.x"},
        {"\\command(x){\r\n  local a = 1\r\n\r\n  return doc.text(a .. nil)\r\n}\n\n\\x",
         "  return doc.text(a .. nil)"},
        {"\\command(x){ return boom() }\n\\lua{function boom()\n  local z = nil\n  return "
         "z.x\nend}\n\n\\x",
         "  return z.x"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].source, 0));
        const litryn_luajit_command_request r = command_request(&f);
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK &&
              litryn_luajit_get(result, &v) == LITRYN_OK);
        const size_t length = strlen(cases[i].line);
        if (v.outcome != LITRYN_LUAJIT_RUNTIME_ERROR || !v.has_line_range ||
            v.line_range.length != length ||
            memcmp(cases[i].source + v.line_range.start, cases[i].line, length) != 0)
            fprintf(stderr, "line %zu: outcome %d range %zu+%zu %.*s\n", i, v.outcome,
                    v.line_range.start, v.line_range.length, (int)v.diagnostic_length,
                    v.diagnostic);
        CHECK(v.outcome == LITRYN_LUAJIT_RUNTIME_ERROR && v.has_line_range &&
              v.line_range.length == length &&
              memcmp(cases[i].source + v.line_range.start, cases[i].line, length) == 0);
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    puts("PASS diagnostics name the failing line of a body or of the helper it calls");
    return true;
}

/* A number's text is Lua's own, and must be the same in LuaJIT natively and PUC Lua in Wasm. The
 * negative zero is computed, not written: PUC Lua 5.1 shares one constant for the literals 0 and
 * -0 in a function, so a written -0 would make the later 1/0 negative in Wasm alone. */
static bool number_text(void)
{
    fixture f;
    CHECK(create(
        &f,
        "\\command(x, inputs: (n: number)){ return doc.text(n .. '|' .. 1/3 .. '|' .. "
        "1e15 .. '|' .. 2^53 .. '|' .. -(n*0) .. '|' .. 0.1 .. '|' .. 1e100 .. '|' .. "
        "123456789012345678 .. '|' .. 1/0 .. '|' .. -1/0 .. '|' .. 0/0 .. '|' .. -(0/0) .. '|' "
        ".. 0.1 + 0.2 .. '|' .. 123456789012345.6) }\n\n\\x(n: 2.5)",
        0));
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(invoke(&f, &result, &v));
    litryn_content_realization *realized = NULL;
    CHECK(realize(&f, &v, &realized));
    litryn_luajit_destroy(result);
    destroy(&f);
    static const char expected[] =
        "2.5|0.33333333333333|1e+15|9.007199254741e+15|-0|0.1|1e+100|1.2345678901235e+17|inf|"
        "-inf|nan|nan|0.3|1.2345678901235e+14";
    CHECK(realization_text(realized, expected, NULL));
    litryn_content_realization_destroy(realized);
    puts("PASS a number's text is the same on every engine");
    return true;
}

/* doc.show: a value as text, the same on every engine. */
static bool shown_values(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(x, inputs: (w: 9mm, s: 50%)){ return doc.show(w, 'mm') .. ' ' .. "
                 "doc.show(w) .. ' ' .. doc.show(s) .. ' ' .. doc.show(true) .. ' ' .. "
                 "doc.show(1/4) .. ' ' .. doc.show(3 * pt, 'in') }\n\n\\x",
                 0));
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(invoke(&f, &result, &v));
    litryn_content_realization *realized = NULL;
    CHECK(realize(&f, &v, &realized));
    litryn_luajit_destroy(result);
    destroy(&f);
    CHECK(realization_text(realized, "9mm 25.511811023622pt 50% true 0.25 0.041666666666667in",
                           NULL));
    litryn_content_realization_destroy(realized);
    puts("PASS doc.show writes strings, numbers, booleans, lengths in a unit and percentages");
    return true;
}

/* Constructors take what LANGUAGE §9 writes: a Lua number option and a string body. */
static bool constructor_values(void)
{
    fixture f;
    CHECK(
        create(&f,
               "\\command(x, inputs: (level: integer)){ return doc.content({doc.heading{level = 2, "
               "body = \"Method\"}, doc.heading{level = level, body = 'Forwarded'}}) }\n\n"
               "\\x(level: 3)",
               0));
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(invoke(&f, &result, &v));
    litryn_content_realization *realized = NULL;
    CHECK(realize(&f, &v, &realized));
    litryn_luajit_destroy(result);
    destroy(&f);
    CHECK(realization_text(realized, "Method", "Forwarded"));
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &items) ==
          LITRYN_OK);
    CHECK(litryn_text_paragraph_of(&items, 0)->heading_level == 2 &&
          litryn_text_paragraph_of(&items, 1)->heading_level == 3);
    litryn_content_realization_destroy(realized);
    puts("PASS constructors take a Lua number option and a string body");
    return true;
}

/* Every node of a value under `h` names the command that made it, whether its callback or the
 * document's setup did, and is copied with it. */
static bool made_by(const litryn_content_value *value, litryn_content_handle h, bool *setup,
                    bool *callback)
{
    litryn_content_node n;
    CHECK(litryn_content_inspect(value, h, &n) == LITRYN_OK);
    const litryn_content_command *c = n.generator.command;
    CHECK(c && c->identity == 177 && c->selected == 0 && c->definition_count == 2);
    CHECK(c->definitions[1].name_length == 1 && c->definitions[1].name[0] == 'y');
    CHECK(c->definitions[0].name[0] == 'x');
    *setup |= n.generator.setup_fragment;
    *callback |= !n.generator.setup_fragment;
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_content_handle child;
        CHECK(litryn_content_child(value, h, i, &child) == LITRYN_OK &&
              made_by(value, child, setup, callback));
    }
    return true;
}

static bool captures_provenance(void)
{
    /* Helpers are globals made by setup; each call starts a fresh VM, so n is 1 again. */
    const char *source = "\\command(x, inputs: (word: \"X\"), takes: inline){\n"
                         "  n = n + 1\n"
                         "  if n ~= 1 then return nil end\n"
                         "  return doc.content({prefix, doc.text(word), body})\n"
                         "}\n"
                         "\\command(y){ return nil }\n"
                         "\\lua{prefix = doc.text('P') n = 0}\n\n\\x{B}";
    fixture f;
    CHECK(create(&f, source, 0));
    for (size_t attempt = 0; attempt < 2; ++attempt)
    {
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(invoke(&f, &result, &v));
        CHECK(v.invocation.selected == 0);
        bool setup = false;
        bool callback = false;
        CHECK(made_by(v.content, litryn_content_root(v.content), &setup, &callback) && setup &&
              callback);
        litryn_content_realization *realized = NULL;
        CHECK(realize(&f, &v, &realized));
        litryn_luajit_destroy(result);
        CHECK(realization_text(realized, "PXB", NULL));
        litryn_content_realization_destroy(realized);
    }
    destroy(&f);
    puts("PASS copied defaults, helper globals, fresh call state, call and setup provenance of "
         "each node, a text apart from both");
    return true;
}

static bool allocation_failures(void)
{
    const char *sources[] = {"\\command(x, inputs: (prefix: \"P\"), takes: inline){ return "
                             "doc.content({doc.text(prefix),body}) }\n"
                             "\n"
                             "\\x(prefix: \"Q\\u{1f642}\"){B}",
                             "\\command(x, inputs: (size: 11pt)){ return doc.text('bad') }\n"
                             "\n"
                             "\\x(size: 1pt/0)",
                             "\\command(x){ return (1*pt)/0 }\n"
                             "\n"
                             "\\x"};
    for (size_t scenario = 0; scenario < 3; ++scenario)
    {
        fixture f;
        CHECK(create(&f, sources[scenario], 0));
        const litryn_luajit_command_request r = command_request(&f);
        test_allocator_state state = {0};
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_invoke(test_allocator_make(&state), &r, &result) == LITRYN_OK);
        CHECK(litryn_luajit_get(result, &v) == LITRYN_OK);
        const litryn_luajit_outcome expected = v.outcome;
        CHECK(expected == (scenario == 0   ? LITRYN_LUAJIT_EVALUATED
                           : scenario == 1 ? LITRYN_LUAJIT_COMMAND_ERROR
                                           : LITRYN_LUAJIT_NATIVE_ERROR));
        const size_t attempts = state.attempts;
        litryn_luajit_destroy(result);
        CHECK(state.live_count == 0);
        for (size_t failure = 1; failure <= attempts; ++failure)
        {
            state = (test_allocator_state){.fail_on_attempt = failure};
            result = (litryn_luajit_result *)(uintptr_t)1;
            const litryn_result status =
                litryn_luajit_invoke(test_allocator_make(&state), &r, &result);
            if (status != LITRYN_ERROR_OUT_OF_MEMORY)
                fprintf(stderr, "failure scenario %zu attempt %zu status %d\n", scenario, failure,
                        status);
            CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY &&
                  result == (litryn_luajit_result *)(uintptr_t)1);
            CHECK(state.live_count == 0 && !state.metadata_error);
            state.fail_on_attempt = 0;
            CHECK(litryn_luajit_invoke(test_allocator_make(&state), &r, &result) == LITRYN_OK);
            CHECK(litryn_luajit_get(result, &v) == LITRYN_OK && v.outcome == expected);
            if (scenario == 0)
            {
                litryn_content_realization *realized = NULL;
                CHECK(realize(&f, &v, &realized));
                CHECK(realization_text(realized, "Q🙂B", NULL));
                litryn_content_realization_destroy(realized);
            }
            if (scenario == 1)
                CHECK(v.invocation.binding.quantity_outcome == LITRYN_QUANTITY_DIVIDE_BY_ZERO);
            if (scenario == 2)
                CHECK(v.quantity_outcome == LITRYN_QUANTITY_DIVIDE_BY_ZERO);
            litryn_luajit_destroy(result);
            CHECK(state.live_count == 0 && !state.metadata_error);
        }
        printf("PASS command failure/retry scenario %zu: %zu allocator attempts\n", scenario,
               attempts);
        destroy(&f);
    }
    return true;
}

static bool repeated_contexts(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(twice, takes: inline){ local "
                 "child=doc.format({font_size=(2*em),body=body}) return "
                 "doc.content({doc.format({font_size=(10*pt),body=child}),doc."
                 "format({font_size=(20*pt),body=child})}) }\n"
                 "\n"
                 "\\twice{X}",
                 0));
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(invoke(&f, &result, &v));
    litryn_content_realization *realized = NULL;
    CHECK(realize(&f, &v, &realized));
    litryn_luajit_destroy(result);
    destroy(&f);
    CHECK(realization_text(realized, "XX", NULL));
    litryn_text_itemization_view items;
    CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &items) ==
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
    }
    CHECK(basis[0] != basis[1] && items.mapping_count == 2);
    CHECK(litryn_text_mapping_get(&items, 0).origin.start ==
              litryn_text_mapping_get(&items, 1).origin.start &&
          litryn_text_mapping_get(&items, 0).origin.length ==
              litryn_text_mapping_get(&items, 1).origin.length);
    CHECK(litryn_text_mapping_get(&items, 0).owner.occurrence !=
          litryn_text_mapping_get(&items, 1).owner.occurrence);
    litryn_content_realization_destroy(realized);
    puts("PASS shared authored body twice: exact repeated origins, distinct occurrences and "
         "20pt/40pt em bases");
    return true;
}

static bool limits_locality(void)
{
    const char *selected = "\\command(x, inputs: (prefix: \"P\"), takes: inline){ return "
                           "doc.content({doc.text(prefix),body}) }\n"
                           "\n"
                           "\\x{B}";
    const size_t sizes[] = {0, 100, 1000};
    litryn_luajit_work baseline = {0};
    litryn_command_work binding = {0};
    size_t registry_visits = 0;
    for (unsigned mode = 0; mode < 2; ++mode)
        for (size_t k = 0; k < 3; ++k)
        {
            char source[20000];
            size_t used = 0;
            for (size_t i = 0; i < sizes[k]; ++i)
            {
                memcpy(source + used, "other\n\n", 7);
                used += 7;
            }
            memcpy(source + used, selected, strlen(selected) + 1);
            fixture f;
            CHECK(create(&f, source, mode));
            litryn_luajit_command_request r = command_request(&f);
            litryn_luajit_result *result = NULL;
            litryn_luajit_view v;
            CHECK(invoke(&f, &result, &v));
            if (k == 0 && mode == 0)
            {
                baseline = v.work;
                binding = v.invocation.binding.work;
                registry_visits = v.invocation.registry_visits;
            }
            CHECK(v.work.source_bytes == baseline.source_bytes &&
                  v.work.native_operations == baseline.native_operations &&
                  v.work.inputs_marshaled == baseline.inputs_marshaled &&
                  v.invocation.registry_visits == registry_visits &&
                  v.invocation.binding.work.source_bytes == binding.source_bytes &&
                  v.invocation.binding.work.entries == binding.entries &&
                  v.invocation.binding.work.allocations == binding.allocations);
            printf("command work storage=%u unrelated=%zu payload=%zu native=%llu registry=%zu "
                   "binding_entries=%zu binding_bytes=%zu binding_allocations=%zu\n",
                   mode, sizes[k], v.work.source_bytes,
                   (unsigned long long)v.work.native_operations, v.invocation.registry_visits,
                   v.invocation.binding.work.entries, v.invocation.binding.work.source_bytes,
                   v.invocation.binding.work.allocations);
            const litryn_u64 operations = v.work.native_operations;
            const size_t tables = v.work.table_entries;
            litryn_luajit_destroy(result);
            if (k == 0 && mode == 0)
            {
                r.setup.limits.native_operations = operations;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK);
                CHECK(litryn_luajit_get(result, &v) == LITRYN_OK &&
                      v.outcome == LITRYN_LUAJIT_EVALUATED);
                litryn_luajit_destroy(result);
                r.setup.limits.native_operations = operations - 1;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK);
                CHECK(litryn_luajit_get(result, &v) == LITRYN_OK &&
                      v.outcome == LITRYN_LUAJIT_NATIVE_LIMIT);
                litryn_luajit_destroy(result);
                r = command_request(&f);
                r.setup.limits.table_entries = tables;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK);
                CHECK(litryn_luajit_get(result, &v) == LITRYN_OK &&
                      v.outcome == LITRYN_LUAJIT_EVALUATED);
                litryn_luajit_destroy(result);
                r.registry.storage_bytes = 1;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK);
                CHECK(litryn_luajit_get(result, &v) == LITRYN_OK &&
                      v.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                      v.invocation.outcome == LITRYN_LUAJIT_COMMAND_LIMIT);
                litryn_luajit_destroy(result);
                r = command_request(&f);
                ++r.setup.revision;
                result = (litryn_luajit_result *)(uintptr_t)1;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) ==
                          LITRYN_ERROR_REVISION_MISMATCH &&
                      result == (litryn_luajit_result *)(uintptr_t)1);
            }
            destroy(&f);
        }
    puts("PASS command cumulative native/table quotas and fixed selected-site locality");
    return true;
}

static bool source_updates(void)
{
    const char *texts[] = {"\\command(x, inputs: (prefix: \"P\"), takes: inline){ return "
                           "doc.content({doc.text(prefix),body}) }\n"
                           "\n"
                           "\\x{A}",
                           "\\command(x, inputs: (prefix: \"Q\"), takes: inline){ return "
                           "doc.content({doc.text(prefix),body}) }\n"
                           "\n"
                           "\\x{A}",
                           "\\command(x, inputs: (prefix: \"Q\"), takes: inline){ return "
                           "doc.content({doc.text(prefix),body}) }\n"
                           "\n"
                           "\\x(prefix: \"R\"){A}",
                           "\\command(x, inputs: (prefix: \"Q\"), takes: inline){ return "
                           "doc.content({doc.text(prefix),body}) }\n"
                           "\n"
                           "\\x(prefix: 12){A}",
                           "\\x(prefix: \"S\"){B}\n"
                           "\n"
                           "\\command(x, inputs: (prefix: \"Q\"), takes: inline){ return "
                           "doc.content({doc.text(prefix),body}) }\n"};
    const char *expected[] = {"PA", "QA", "RA", NULL, "SB"};
    fixture f;
    CHECK(create(&f, texts[0], 2));
    const litryn_allocator a = litryn_allocator_system();
    litryn_authored_result *initial = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_authored_update_initialize(a, f.source, f.syntax, source_id, &initial, &sidecar,
                                            NULL) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    f.authored = initial;
    litryn_luajit_result *prior = NULL;
    litryn_luajit_view prior_view;
    CHECK(invoke(&f, &prior, &prior_view));
    for (size_t i = 1; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        const litryn_luajit_command_request stale = command_request(&f);
        const size_t old_length = strlen(texts[i - 1]);
        const size_t new_length = strlen(texts[i]);
        size_t prefix = 0;
        size_t suffix = 0;
        while (prefix < old_length && prefix < new_length &&
               texts[i - 1][prefix] == texts[i][prefix])
            ++prefix;
        while (suffix < old_length - prefix && suffix < new_length - prefix &&
               texts[i - 1][old_length - suffix - 1] == texts[i][new_length - suffix - 1])
            ++suffix;
        const litryn_u64 revision = litryn_source_revision(f.source);
        const litryn_source_edit edit = {prefix, old_length - prefix - suffix, texts[i] + prefix,
                                         new_length - prefix - suffix};
        const litryn_text_change change = {prefix, edit.delete_length, edit.insert_length};
        const litryn_text_transition transition = {revision,   revision + 1, old_length,
                                                   new_length, &change,      1};
        CHECK(litryn_source_apply(f.source, revision, &edit, 1) == LITRYN_OK);
        litryn_luajit_result *untouched = (litryn_luajit_result *)(uintptr_t)1;
        CHECK(litryn_luajit_invoke(a, &stale, &untouched) == LITRYN_ERROR_REVISION_MISMATCH &&
              untouched == (litryn_luajit_result *)(uintptr_t)1);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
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
        CHECK(litryn_source_compact(f.source, revision + 1) == LITRYN_OK);
        litryn_authored_result *full = NULL;
        CHECK(litryn_authored_lower_full(a, f.source, f.syntax, source_id, &full) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f.authored, full, &equal) == LITRYN_OK && equal);
        CHECK(fixture_declare(&f));
        for (size_t route = 0; route < 2; ++route)
        {
            const litryn_luajit_command_request q = command_request(&f);
            litryn_luajit_result *result = NULL;
            litryn_luajit_view v;
            CHECK(litryn_luajit_invoke(a, &q, &result) == LITRYN_OK &&
                  litryn_luajit_get(result, &v) == LITRYN_OK);
            if (expected[i] != NULL)
            {
                CHECK(v.outcome == LITRYN_LUAJIT_EVALUATED && v.revision == revision + 1);
                litryn_content_realization *realized = NULL;
                CHECK(realize(&f, &v, &realized));
                CHECK(realization_text(realized, expected[i], NULL));
                litryn_content_realization_destroy(realized);
            }
            else
                CHECK(v.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                      v.invocation.outcome == LITRYN_LUAJIT_COMMAND_BINDING);
            litryn_luajit_destroy(result);
            litryn_authored_result *swap = f.authored;
            f.authored = full;
            full = swap;
        }
        litryn_authored_result_destroy(full);
        litryn_luajit_view still;
        CHECK(litryn_luajit_get(prior, &still) == LITRYN_OK &&
              still.content == prior_view.content && still.revision == prior_view.revision);
    }
    litryn_luajit_destroy(prior);
    litryn_authored_sidecar_destroy(sidecar);
    destroy(&f);
    puts("PASS command incremental syntax/authored updates, fresh binding, compaction, relocation, "
         "stale refusal and prior result lifetime");
    return true;
}

static bool typed_inputs(void)
{
    const char *sources[] = {
        "\\command(x, inputs: (n: number, l: length, r: percentage, s: string, b: "
        "boolean), takes: inline){ if n~=0.1 or l~=(6*pt)+(em*1/2) "
        "or r~=doc.percent(70) or s~='A\\000\xf0\x9f\x99\x82' or "
        "b~=false then return nil end return body }\n"
        "\n"
        "\\x(n: 0.1, l: 6pt + 0.5em, r: 70%, s: \"A\\u{0}\\u{1f642}\", b: false){exact}",
        /* A number is a Lua number: past 2^53 it is the nearest binary64. */
        "\\command(x, inputs: (n: number)){ if n~=2^53 or n+0~=n then "
        "return nil end return doc.text('exact') }\n"
        "\n"
        "\\x(n: 9007199254740993)",
        "\\command(x, inputs: (word: \\choice([exact, other])), subject: word){ "
        "doc.text(word) }\n\n\\x(exact)",
        "\\command(x, takes: inline){ return doc.content({doc.text('exact'),body}) }\n"
        "\n"
        "\\x{}",
        "\\command(x, takes: inline){ doc.emph({body=body}) }\n\n\\x{exact}",
        "\\command(x, takes: inline){ doc.strong({body=body}) }\n\n\\x{exact}",
        "\\command(x, takes: inline){ doc.strike({body=body}) }\n\n\\x{exact}",
        "\\command(x){ return doc.text('exact') }\n"
        "\\lua{caller=... if caller~=nil then return nil end }\n"
        "\n"
        "\\x\n"
        "\n"
        "\\lua{while true do end}"};
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, sources[i], 0));
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(invoke(&f, &result, &v));
        litryn_content_realization *realized = NULL;
        CHECK(realize(&f, &v, &realized));
        CHECK(realization_text(realized, "exact", NULL));
        if (i >= 4 && i <= 6)
        {
            litryn_text_itemization_view items;
            litryn_typography_context context;
            CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized), &items) ==
                      LITRYN_OK &&
                  items.item_count == 1);
            CHECK(litryn_typography_get_context(items.typography,
                                                litryn_text_item_get(&items, 0).context,
                                                &context) == LITRYN_OK);
            CHECK(i == 4   ? context.values->style == LITRYN_TYPOGRAPHY_ITALIC
                  : i == 5 ? context.values->weight == LITRYN_TYPOGRAPHY_BOLD
                           : context.values->decoration == LITRYN_TYPOGRAPHY_STRIKE &&
                                 context.values->weight == LITRYN_TYPOGRAPHY_NORMAL_WEIGHT);
        }
        litryn_content_realization_destroy(realized);
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    const char *nested[] = {"\\unknown{Nested}", "\\lua{while true do end}", "\\unknown(x: )"};
    for (size_t i = 0; i < sizeof(nested) / sizeof(nested[0]); ++i)
    {
        char source[512];
        CHECK(snprintf(source, sizeof(source),
                       "\\command(x, takes: inline){ return body }\n"
                       "\n"
                       "\\x{%s}",
                       nested[i]) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(invoke(&f, &result, &v));
        litryn_command_field field;
        litryn_command_input input;
        CHECK(litryn_command_binding_input(v.invocation.binding.result, 0, &field, &input) ==
              LITRYN_OK);
        const litryn_content_binding body = {
            .source = f.source, .authored = f.authored, .reference = input.value.as.content};
        litryn_content_realize_request q = realization_request(v.content);
        q.bindings = &body;
        q.binding_count = 1;
        litryn_content_realize_report report;
        const litryn_result realized =
            litryn_content_realize(litryn_allocator_system(), &q, &report);
        if (realized != LITRYN_OK || report.outcome != LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT)
            fprintf(stderr, "nested %zu status=%d outcome=%d typography=%d\n", i, realized,
                    report.outcome, report.typography_outcome);
        CHECK(realized == LITRYN_OK &&
              report.outcome == LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT &&
              report.result == NULL);
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    puts("PASS exact source number/length/percentage, UTF-8/NUL strings, false, choice subject, "
         "empty Content, emph/strong/strike, no nested execution");
    return true;
}

static bool realization_failures(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(x, takes: inline){ return doc.content({doc.text('P'),body}) }\n"
                 "\n"
                 "\\x{B}",
                 0));
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(invoke(&f, &result, &v));
    litryn_command_field field;
    litryn_command_input input;
    CHECK(litryn_command_binding_input(v.invocation.binding.result, 0, &field, &input) ==
          LITRYN_OK);
    const litryn_content_binding body = {
        .source = f.source, .authored = f.authored, .reference = input.value.as.content};
    litryn_content_realize_request q = realization_request(v.content);
    q.bindings = &body;
    q.binding_count = 1;
    test_allocator_state state = {0};
    litryn_content_realize_report report;
    CHECK(litryn_content_realize(test_allocator_make(&state), &q, &report) == LITRYN_OK &&
          report.outcome == LITRYN_CONTENT_REALIZED);
    const size_t attempts = state.attempts;
    const size_t peak = report.work.peak_bytes;
    litryn_content_realization_destroy(report.result);
    CHECK(state.live_count == 0);
    for (size_t i = 1; i <= attempts; ++i)
    {
        state = (test_allocator_state){.fail_on_attempt = i};
        litryn_content_realize_report sentinel;
        memset(&sentinel, 0x51, sizeof(sentinel));
        report = sentinel;
        CHECK(litryn_content_realize(test_allocator_make(&state), &q, &report) ==
              LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memcmp(&report, &sentinel, sizeof(report)) == 0 && state.live_count == 0 &&
              !state.metadata_error);
        state.fail_on_attempt = 0;
        CHECK(litryn_content_realize(test_allocator_make(&state), &q, &report) == LITRYN_OK &&
              report.outcome == LITRYN_CONTENT_REALIZED);
        CHECK(realization_text(report.result, "PB", NULL));
        litryn_content_realization_destroy(report.result);
        CHECK(state.live_count == 0);
    }
    q.limits.storage_bytes = peak;
    CHECK(litryn_content_realize(litryn_allocator_system(), &q, &report) == LITRYN_OK &&
          report.outcome == LITRYN_CONTENT_REALIZED);
    litryn_content_realization_destroy(report.result);
    q.limits.storage_bytes = peak - 1;
    CHECK(litryn_content_realize(litryn_allocator_system(), &q, &report) == LITRYN_OK &&
          report.outcome == LITRYN_CONTENT_REALIZE_LIMIT && report.result == NULL);
    printf("PASS detached command realization allocator retries=%zu, peak storage boundary=%zu\n",
           attempts, peak);
    litryn_luajit_destroy(result);
    destroy(&f);
    return true;
}

static bool expansion_limits(void)
{
    for (unsigned empty = 0; empty < 2; ++empty)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source),
                       "\\command(x){ local c=doc.text('%s') for i=1,20 do c=doc.content({c,c}) "
                       "end return c }\n"
                       "\n"
                       "\\x",
                       empty ? "" : "X") > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(invoke(&f, &result, &v));
        litryn_content_realize_request q = realization_request(v.content);
        q.limits.visits = 32;
        litryn_content_realize_report report;
        CHECK(litryn_content_realize(litryn_allocator_system(), &q, &report) == LITRYN_OK &&
              report.outcome == LITRYN_CONTENT_REALIZE_LIMIT &&
              report.limit == LITRYN_FLOW_LIMIT_VISITS && report.result == NULL);
        CHECK(report.work.native_visits <= 32);
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    puts("PASS successful compact command graphs: empty/nonempty exponential expansion refuses "
         "at independent realization visit limit");
    return true;
}

static bool independent_axes(void)
{
    for (size_t axis = 0; axis < 4; ++axis)
    {
        litryn_command_work control = {0};
        for (size_t count = 1; count <= 100; count *= 10)
        {
            char source[30000];
            size_t used = 0;
            int n = 0;
            if (axis == 2)
                for (size_t i = 0; i < count; ++i)
                {
                    n = snprintf(source + used, sizeof(source) - used,
                                 "\\command(other%zu){ return doc.text('unused') }\n", i);
                    CHECK(n > 0 && (size_t)n < sizeof(source) - used);
                    used += (size_t)n;
                }
            n = snprintf(source + used, sizeof(source) - used, "\\command(x%s",
                         axis == 1   ? ", inputs: ("
                         : axis == 3 ? ", inputs: (s: string)"
                                     : "");
            CHECK(n > 0);
            used += (size_t)n;
            if (axis == 1)
                for (size_t i = 0; i < count; ++i)
                {
                    n = snprintf(source + used, sizeof(source) - used, "%sp%zu: false",
                                 i ? ", " : "", i);
                    CHECK(n > 0 && (size_t)n < sizeof(source) - used);
                    used += (size_t)n;
                }
            n = snprintf(source + used, sizeof(source) - used,
                         "%s, takes: inline){ return body }\n\n\\x", axis == 1 ? ")" : "");
            CHECK(n > 0);
            used += (size_t)n;
            if (axis == 3)
            {
                memcpy(source + used, "(s: \"", 5);
                used += 5;
                memset(source + used, 'S', count);
                used += count;
                memcpy(source + used, "\")", 2);
                used += 2;
            }
            source[used++] = '{';
            const size_t paragraphs = axis == 0 ? count : 1;
            for (size_t i = 0; i < paragraphs; ++i)
            {
                memcpy(source + used, "Text.\n\n", 7);
                used += 7;
            }
            source[used++] = '}';
            source[used] = 0;
            fixture f;
            CHECK(create(&f, source, 0));
            litryn_luajit_command_request r = command_request(&f);
            r.registrations = 200;
            litryn_luajit_result *result = NULL;
            litryn_luajit_view v;
            CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK &&
                  litryn_luajit_get(result, &v) == LITRYN_OK &&
                  v.outcome == LITRYN_LUAJIT_EVALUATED);
            if (count == 1)
                control = v.invocation.binding.work;
            if (axis == 0)
                CHECK(v.invocation.binding.work.entries == control.entries &&
                      v.invocation.binding.work.source_bytes == control.source_bytes &&
                      v.invocation.binding.work.allocations == control.allocations);
            if (axis == 1)
                CHECK(v.invocation.binding.work.fields == count + 1);
            if (axis == 2)
                CHECK(v.invocation.registration_count == count + 1);
            if (axis == 3)
                CHECK(v.invocation.binding.work.decoded_bytes == count &&
                      v.invocation.binding.work.source_bytes == count + 2);
            printf("command axis=%s count=%zu source=%zu hooks=%llu native=%llu VM_peak=%zu "
                   "registry_visits=%zu registry_peak=%zu fields=%zu binding_bytes=%zu "
                   "binding_allocations=%zu\n",
                   axis == 0   ? "body-paragraphs"
                   : axis == 1 ? "fields"
                   : axis == 2 ? "registry"
                               : "String-bytes",
                   count, v.work.source_bytes, (unsigned long long)v.work.hook_polls,
                   (unsigned long long)v.work.native_operations, v.work.vm_peak_bytes,
                   v.invocation.registry_visits, v.invocation.registry_peak_bytes,
                   v.invocation.binding.work.fields, v.invocation.binding.work.source_bytes,
                   v.invocation.binding.work.allocations);
            litryn_luajit_destroy(result);
            destroy(&f);
        }
    }
    puts("PASS separate forwarded-subtree, schema-field, registry-size and String-byte work axes");
    return true;
}

static bool escaped_binding_budget(void)
{
    for (unsigned mode = 0; mode < 3; ++mode)
        for (unsigned infinite = 0; infinite < 2; ++infinite)
        {
            char source[4096];
            int n = snprintf(source, sizeof(source),
                             "\\command(x, inputs: (s: string)){ %s }\n"
                             "\n"
                             "\\x(s: \"",
                             infinite ? "while true do end" : "return doc.text('ok')");
            CHECK(n > 0);
            size_t used = (size_t)n;
            for (size_t i = 0; i < 256; ++i)
            {
                memcpy(source + used, "\\u{41}", 6);
                used += 6;
            }
            memcpy(source + used, "\")", 3);
            fixture f;
            CHECK(create(&f, source, mode));
            litryn_luajit_command_request q = command_request(&f);
            q.binding.bytes = 64;
            litryn_luajit_result *result = NULL;
            litryn_luajit_view v;
            CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &result) == LITRYN_OK &&
                  litryn_luajit_get(result, &v) == LITRYN_OK);
            CHECK(v.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                  v.invocation.phase == LITRYN_LUAJIT_BIND_PHASE &&
                  v.invocation.outcome == LITRYN_LUAJIT_COMMAND_BINDING &&
                  v.invocation.binding.outcome == LITRYN_COMMAND_LIMIT &&
                  v.invocation.binding.work.flow.exceeded == LITRYN_FLOW_LIMIT_BYTES &&
                  v.invocation.binding.work.flow.bytes == 62 && v.content == NULL &&
                  v.invocation.binding.result == NULL &&
                  v.invocation.binding.work.decoded_bytes == 0);
            litryn_luajit_destroy(result);
            if (!infinite)
            {
                q.binding.bytes = 1538;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &result) == LITRYN_OK &&
                      litryn_luajit_get(result, &v) == LITRYN_OK &&
                      v.outcome == LITRYN_LUAJIT_EVALUATED &&
                      v.invocation.binding.work.decoded_bytes == 256 &&
                      v.invocation.binding.work.flow.bytes == 1538);
                litryn_content_realization *realized = NULL;
                CHECK(realize(&f, &v, &realized) && realization_text(realized, "ok", NULL));
                litryn_content_realization_destroy(realized);
                litryn_luajit_result *refused = NULL;
                litryn_luajit_view refusal;
                litryn_luajit_view retained;
                q.binding.bytes = 64;
                CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &refused) == LITRYN_OK &&
                      litryn_luajit_get(refused, &refusal) == LITRYN_OK &&
                      refusal.invocation.binding.work.flow.exceeded == LITRYN_FLOW_LIMIT_BYTES &&
                      refusal.content == NULL && refusal.invocation.binding.result == NULL);
                CHECK(litryn_luajit_get(result, &retained) == LITRYN_OK &&
                      retained.content == v.content &&
                      retained.outcome == LITRYN_LUAJIT_EVALUATED &&
                      retained.invocation.binding.work.decoded_bytes == 256);
                CHECK(realize(&f, &retained, &realized) && realization_text(realized, "ok", NULL));
                litryn_content_realization_destroy(realized);
                litryn_luajit_destroy(refused);
                litryn_luajit_destroy(result);
            }
            destroy(&f);
        }
    puts("PASS escaped String command BIND byte refusal: no Content/partial binding, looping "
         "callback unreachable, exact-budget retry");
    return true;
}

static bool explicit_page_context(void)
{
    static const struct
    {
        litryn_u32 page;
        const char *call, *expected;
    } cases[] = {{1, "doc.page_number()", "1"},
                 {32, "doc.page_number()", "xxxii"}, /* The page's label, in its numbering. */
                 {UINT32_MAX, "doc.page_number()", "4294967295"},
                 {0, "doc.page_number()", NULL},
                 {1, "doc.page_number(1)", NULL},
                 {1, "doc.page_number(nil)", NULL}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source),
                       "\\command(folio){ return %s }\n"
                       "\n"
                       "\\folio",
                       cases[i].call) > 0);
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_luajit_command_request q = command_request(&f);
        q.setup.page_number = cases[i].page;
        q.setup.page_label = cases[i].expected ? cases[i].expected : "";
        q.setup.page_label_length = strlen(q.setup.page_label);
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &result) == LITRYN_OK &&
              litryn_luajit_get(result, &v) == LITRYN_OK);
        if (cases[i].expected)
        {
            CHECK(v.outcome == LITRYN_LUAJIT_EVALUATED);
            litryn_content_realization *realized = NULL;
            CHECK(realize(&f, &v, &realized) &&
                  realization_text(realized, cases[i].expected, NULL));
            litryn_content_realization_destroy(realized);
        }
        else if (!cases[i].page)
        {
            /* With no page context, a text owner's own text: a page field, settled at layout. */
            litryn_content_node node;
            CHECK(v.outcome == LITRYN_LUAJIT_EVALUATED && v.content &&
                  litryn_content_inspect(v.content, litryn_content_root(v.content), &node) ==
                      LITRYN_OK &&
                  node.kind == LITRYN_CONTENT_PAGE_NUMBER);
        }
        else
        {
            CHECK(v.outcome == LITRYN_LUAJIT_CONTENT_ERROR &&
                  v.content_outcome == LITRYN_CONTENT_INVALID_INPUT &&
                  v.operation == LITRYN_LUAJIT_OP_PAGE_NUMBER && !v.content);
        }
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    /* A page's label of any length (LANGUAGE §12 "Limits"): 63, 64 and 301 bytes are written
     * whole; a length near SIZE_MAX is refused before anything is held. */
    static const size_t lengths[] = {63, 64, 301};
    char label[302];
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        for (size_t i = 0; i < lengths[k]; ++i)
        {
            label[i] = (char)('a' + i % 26);
        }
        label[lengths[k]] = 0;
        fixture f;
        CHECK(create(&f, "\\command(folio){ return doc.page_number() }\n\n\\folio", 0));
        litryn_luajit_command_request q = command_request(&f);
        q.setup.page_number = 7;
        q.setup.page_label = label;
        q.setup.page_label_length = lengths[k];
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &result) == LITRYN_OK &&
              litryn_luajit_get(result, &v) == LITRYN_OK && v.outcome == LITRYN_LUAJIT_EVALUATED);
        litryn_content_realization *realized = NULL;
        CHECK(realize(&f, &v, &realized) && realization_text(realized, label, NULL));
        litryn_content_realization_destroy(realized);
        litryn_luajit_destroy(result);
        if (k == 2)
        {
            q.setup.page_label_length = SIZE_MAX - 8;
            result = NULL;
            CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &result) ==
                      LITRYN_ERROR_OVERFLOW &&
                  !result);
            q.setup.page_label = NULL;
            q.setup.page_label_length = 1;
            CHECK(litryn_luajit_invoke(litryn_allocator_system(), &q, &result) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  !result);
        }
        destroy(&f);
    }
    puts("PASS page labels of 63, 64 and 301 bytes written whole by doc.page_number(); a length "
         "near SIZE_MAX refused");
    return true;
}

static bool preparation_replay(void)
{
    const char *source = "\\command(stamp){ n=n+1; return doc.text(n==1 and 'first' or 'later') }\n"
                         "\\lua{n=0; }\n"
                         "\n"
                         "\\stamp";
    fixture f;
    CHECK(create(&f, source, 2));
    litryn_luajit_command_request call = command_request(&f);
    const litryn_luajit_setup_request request = {.setup = call.setup,
                                                 .identity = call.identity,
                                                 .registrations = call.registrations,
                                                 .registry = call.registry,
                                                 .declared = call.declared};
    litryn_luajit_result *prepared = NULL;
    litryn_luajit_view p;
    CHECK(litryn_luajit_prepare(litryn_allocator_system(), &request, &prepared) == LITRYN_OK);
    CHECK(litryn_luajit_get(prepared, &p) == LITRYN_OK && p.outcome == LITRYN_LUAJIT_PREPARED &&
          p.content == NULL && p.invocation.binding.result == NULL &&
          p.invocation.registration_count == 1 && p.invocation.manifest_length > 0 &&
          p.work.vm_live_bytes == 0);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_replay(litryn_allocator_system(), &call, prepared, &result) ==
              LITRYN_OK);
        CHECK(litryn_luajit_get(result, &v) == LITRYN_OK && v.outcome == LITRYN_LUAJIT_EVALUATED &&
              v.invocation.manifest_length == p.invocation.manifest_length &&
              memcmp(v.invocation.manifest, p.invocation.manifest, p.invocation.manifest_length) ==
                  0);
        litryn_content_realization *r = NULL;
        CHECK(realize(&f, &v, &r) && realization_text(r, "first", NULL));
        litryn_content_realization_destroy(r);
        litryn_luajit_destroy(result);
    }
    /* A different page instance must not borrow a prepared registration result,
     * even when source, setup and callback bytes are otherwise identical. */
    call.setup.page_number = 2;
    litryn_luajit_result *refused = prepared;
    CHECK(litryn_luajit_replay(litryn_allocator_system(), &call, prepared, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          refused == prepared);
    /* Nor a page of the same place with another label. */
    call.setup.page_number = 1;
    call.setup.page_label = "i";
    call.setup.page_label_length = 1;
    CHECK(litryn_luajit_replay(litryn_allocator_system(), &call, prepared, &refused) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          refused == prepared);
    litryn_luajit_destroy(prepared);
    destroy(&f);
    puts("PASS setup preparation and isolated replay: owned manifest, zero setup output, fresh "
         "capture");
    return true;
}

/* One real callback proves execution: it fails if reached, so a binding refusal
 * must carry its own outcome, phase, zero callback count and a useful sentence. */
static bool schema_constraints(void)
{
    static const char setup[] =
        "\\command(note, inputs: (kind: \\choice([info, warn]), level: integer, gap: 6pt, share: "
        "50%), subject: kind, takes: inline){ doc.text(kind) }";

    const struct
    {
        const char *call;
        litryn_command_outcome outcome;
        const char *message;
    } cases[] = {
        {"\\note(level: 1){A}", LITRYN_COMMAND_BOUND, NULL},
        {"\\note(warn, level: 6, gap: 1in, share: 100%){A}", LITRYN_COMMAND_BOUND, NULL},
        {"\\note(kind: warn, level: 1, gap: 0pt, share: 0%){A}", LITRYN_COMMAND_BOUND, NULL},
        {"\\note(\"warn\", level: 1){A}", LITRYN_COMMAND_TYPE_ERROR,
         "option `kind` expects a symbol"},
        {"\\note(loud, level: 1){A}", LITRYN_COMMAND_NOT_IN_ENUM,
         "option `kind` must be one of: info, warn"},
        {"\\note(level: 1.5){A}", LITRYN_COMMAND_NOT_INTEGER, "option `level` must be a whole"},
        {"\\note(level: 2pt){A}", LITRYN_COMMAND_TYPE_ERROR, "option `level` expects a number"},
        {"\\note{A}", LITRYN_COMMAND_MISSING_INPUT, "option `level` is required, a number"},
        {"\\note(level: 1, gap: 1px){A}", LITRYN_COMMAND_QUANTITY_ERROR,
         "option `gap` expects a length; this value uses an unknown unit"},
        {"\\note(level: 1, other: 1){A}", LITRYN_COMMAND_UNKNOWN_INPUT,
         "has no such option; it accepts: gap, kind, level, share"},
        {"\\note(info, kind: warn, level: 1){A}", LITRYN_COMMAND_DUPLICATE_INPUT,
         "option `kind` is supplied more than once"},
        {"\\note(level: 1, warn){A}", LITRYN_COMMAND_POSITIONAL_INPUT,
         "only the first argument, the subject, may omit its name"},
        {"\\note(level: 1)", LITRYN_COMMAND_INPUT_COUNT, "expects 1 attached Content input(s)"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%s\n\n%s", setup, cases[i].call) > 0);
        fixture f;
        CHECK(create(&f, source, (unsigned)(i % 3)));
        const litryn_luajit_command_request r = command_request(&f);
        litryn_luajit_result *result = NULL;
        litryn_luajit_view v;
        CHECK(litryn_luajit_invoke(litryn_allocator_system(), &r, &result) == LITRYN_OK);
        CHECK(litryn_luajit_get(result, &v) == LITRYN_OK);
        if (cases[i].outcome == LITRYN_COMMAND_BOUND)
        {
            if (v.outcome != LITRYN_LUAJIT_EVALUATED)
                fprintf(stderr, "constraint %zu: outcome %d, diagnostic %.*s\n", i, v.outcome,
                        (int)v.diagnostic_length, v.diagnostic);
            CHECK(v.outcome == LITRYN_LUAJIT_EVALUATED && v.work.callback_executions == 1);
        }
        else
        {
            if (v.invocation.binding.outcome != cases[i].outcome ||
                v.diagnostic_length < strlen(cases[i].message) ||
                memcmp(v.diagnostic, cases[i].message, strlen(cases[i].message)) != 0)
                fprintf(stderr, "constraint %zu: binding %d, diagnostic %.*s\n", i,
                        v.invocation.binding.outcome, (int)v.diagnostic_length, v.diagnostic);
            CHECK(v.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                  v.invocation.outcome == LITRYN_LUAJIT_COMMAND_BINDING &&
                  v.invocation.phase == LITRYN_LUAJIT_BIND_PHASE &&
                  v.invocation.binding.outcome == cases[i].outcome && v.content == NULL &&
                  v.work.callback_executions == 0 && v.work.setup_executions == 1);
            CHECK(v.diagnostic_length >= strlen(cases[i].message) &&
                  memcmp(v.diagnostic, cases[i].message, strlen(cases[i].message)) == 0);
        }
        litryn_luajit_destroy(result);
        destroy(&f);
    }
    puts("PASS choices, integer and required inputs, subjects and explained refusal before the "
         "body");
    return true;
}

/* Generated Strings are text: markup, comments and literal delimiters stay bytes. */
static bool generated_strings_stay_literal(void)
{
    static const char markup[] = "\\\\strong{not bold} -- [[x]] \\\\lua{error()}";
    static const char expected[] = "\\strong{not bold} -- [[x]] \\lua{error()}";
    char source[256];
    CHECK(snprintf(source, sizeof(source),
                   "\\command(x){ return doc.text('%s') }\n"
                   "\n"
                   "\\x",
                   markup) > 0);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_luajit_result *result = NULL;
    litryn_luajit_view v;
    CHECK(invoke(&f, &result, &v));
    litryn_content_realization *r = NULL;
    CHECK(realize(&f, &v, &r) && realization_text(r, expected, NULL));
    litryn_content_realization_destroy(r);
    litryn_luajit_destroy(result);
    destroy(&f);
    puts("PASS generated markup-looking Strings remain literal Text");
    return true;
}

int main(void)
{
    if (!schema_constraints() || !generated_strings_stay_literal() || !explicit_page_context() ||
        !preparation_replay() || !escaped_binding_budget() || !examples() || !refusals() ||
        !number_text() || !shown_values() || !constructor_values() || !diagnostic_lines() ||
        !captures_provenance() || !allocation_failures() || !repeated_contexts() ||
        !limits_locality() || !source_updates() || !typed_inputs() || !realization_failures() ||
        !expansion_limits() || !independent_axes())
        return 1;
    puts("PASS explicit schema-bound commands");
    return 0;
}
