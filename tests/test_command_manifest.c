/* The core-only target links no Lua VM, so every query here is non-executing by
 * construction: each fixture also carries Lua that would fail if it ever ran. */
#include "command_fixture.h"
#include "command_manifest.h"
#include "command_names.h"
#include "command_value.h"
#include <stdint.h>

static const char failing_setup[] = "\\lua{error('setup must not run')}\n";

static bool bytes_are(litryn_command_bytes b, const char *text)
{
    return b.length == strlen(text) && (b.length == 0 || memcmp(b.data, text, b.length) == 0);
}

static bool collect(const fixture *f, litryn_command_manifest_report *out)
{
    CHECK(litryn_command_manifest_collect(litryn_allocator_system(), f->source, source_id,
                                          f->authored, NULL, out) == LITRYN_OK);
    return true;
}

static int fraction(char *out, size_t size, litryn_quantity_rational v, const char *unit)
{
    const char *sign = v.negative ? "-" : "";
    const unsigned long long n = v.numerator, d = v.denominator;
    return d == 1 ? snprintf(out, size, "%s%llu%s", sign, n, unit)
                  : snprintf(out, size, "%s%llu/%llu%s", sign, n, d, unit);
}

/* A quantity by its exact parts: `1/12in`, `0in + 1em`, `50%` as `1/2 of`, `8deg`, `3`. */
static int quantity_text(char *out, size_t size, litryn_quantity q)
{
    if (q.kind != LITRYN_QUANTITY_LENGTH)
        return q.kind == LITRYN_QUANTITY_RATIO   ? fraction(out, size, q.as.ratio, " of")
               : q.kind == LITRYN_QUANTITY_ANGLE ? fraction(out, size, q.as.angle, "deg")
                                                 : fraction(out, size, q.as.scalar, "");
    const int n = fraction(out, size, q.as.length.absolute, "in");
    if (!q.as.length.em.numerator)
        return n;
    const int plus = snprintf(out + n, size - (size_t)n, " + ");
    return n + plus + fraction(out + n + plus, size - (size_t)(n + plus), q.as.length.em, "em");
}

/* A declaration in one line: its name, what it takes and returns, then each input, in the order of
 * their names, by name, type, choices and default, a list's by its count, with `first` at the one
 * written without its name. */
static bool declared_as(const litryn_command_manifest *manifest, size_t index, const char *line)
{
    static const char *const takes[] = {"none", "inline", "blocks"};
    static const char *const returns[] = {"inline", "blocks", "visual"};
    char out[1024];
    litryn_command_manifest_entry e;
    CHECK(litryn_command_manifest_entry_at(manifest, index, &e) == LITRYN_OK);
#define SAY(...) at += (size_t)snprintf(out + at, sizeof(out) - at, __VA_ARGS__)
    size_t at = 0;
    SAY("%.*s: %s, %s", (int)e.id.length, e.id.data, takes[e.takes],
        !e.has_body                                 ? "value"
        : e.returns != LITRYN_COMMAND_RETURNS_VALUE ? returns[e.returns]
        : e.result_integer                          ? "integer"
                                                    : litryn_command_type_name(e.result));
    for (size_t i = 0; i < litryn_command_signature_count(e.signature); ++i)
    {
        litryn_command_field f;
        CHECK(litryn_command_signature_field(e.signature, i, &f) == LITRYN_OK);
        if (f.ordered)
            continue;
        SAY("; %.*s%s %s", (int)f.name.length, f.name.data, f.subject ? " first" : "",
            f.integer ? "integer" : litryn_command_type_name(f.type));
        for (size_t k = 0; k < f.choice_count; ++k)
            SAY("%s%.*s", k ? "|" : " ", (int)f.choices[k].length, f.choices[k].data);
        if (!f.has_default)
            continue;
        SAY(" = ");
        const litryn_command_value *v = &f.default_value;
        if (f.type == LITRYN_COMMAND_STRING || f.type == LITRYN_COMMAND_SYMBOL)
            SAY("%.*s", (int)v->as.string.length, v->as.string.data);
        else if (f.type == LITRYN_COMMAND_BOOLEAN)
            SAY("%s", v->as.boolean ? "true" : "false");
        else if (f.type == LITRYN_COMMAND_COLOR)
            SAY("#%06x", (unsigned)v->rgb);
        else if (f.type == LITRYN_COMMAND_LIST)
            SAY("%zu items", litryn_command_list_count(v->as.string));
        else
            at += (size_t)quantity_text(out + at, sizeof(out) - at, v->as.quantity);
    }
#undef SAY
    CHECK(at < sizeof(out));
    if (strcmp(out, line) != 0)
        fprintf(stderr, "%s\nnot %s\n", out, line);
    CHECK(strcmp(out, line) == 0);
    return true;
}

static const char note[] =
    "\\command(note,\n"
    "  inputs: (\n"
    "    kind: \\choice([info, warn]),\n"
    "    level: integer,\n"
    "    gap: 6pt,\n"
    "    share: percentage,\n"
    "    urgent: false,\n"
    "    width: length,\n"
    "    tone: sand,\n"
    "    lua-looking: \"\\\\lua{error()}\"),\n"
    "  subject: kind,\n"
    "  takes: inline){ error('a body must not run') }\n"
    "\\command(plain){ error('a body must not run') }\n"
    "\\command(b, takes: blocks, returns: blocks){ error('a body must not run') }\n"
    "\\command(gutter, inputs: (n: 1, w: 4.5mm), subject: n, value: (n - 1/2) * w + 1mm)\n";

static bool reads_declarations(void)
{
    char source[2048];
    CHECK(snprintf(source, sizeof(source), "%s%s\nProse with \\note{a call}.\n", failing_setup,
                   note) > 0);
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, source, mode));
        litryn_command_manifest_report r;
        CHECK(collect(&f, &r));
        if (r.outcome != LITRYN_COMMAND_MANIFEST_VALID)
            fprintf(stderr, "manifest: %s\n", r.message);
        CHECK(r.outcome == LITRYN_COMMAND_MANIFEST_VALID && r.message == NULL);
        CHECK(litryn_command_manifest_count(r.result) == 4 &&
              litryn_command_manifest_has_lua(r.result));
        litryn_command_manifest_entry e;
        CHECK(litryn_command_manifest_entry_at(r.result, 3, &e) == LITRYN_OK && !e.has_body &&
              litryn_authored_handle_is_valid(e.value) && e.takes == LITRYN_COMMAND_TAKES_NONE);
        CHECK(litryn_command_manifest_entry_at(r.result, 0, &e) == LITRYN_OK);
        /* The body is located, not read: its payload is the Lua between the braces. */
        static const char body[] = " error('a body must not run') ";
        CHECK(e.has_body && e.body.length == sizeof(body) - 1 &&
              memcmp(source + e.body.start, body, sizeof(body) - 1) == 0);
        /* Nothing retained: the result outlives source and snapshot. */
        destroy(&f);
        CHECK(bytes_are(e.id, "note") && e.takes == LITRYN_COMMAND_TAKES_INLINE &&
              e.returns == LITRYN_COMMAND_RETURNS_INLINE);
        CHECK(litryn_command_signature_count(e.signature) == 9);
        litryn_command_field field;
        /* The body first, then the inputs by name. */
        CHECK(litryn_command_signature_field(e.signature, 0, &field) == LITRYN_OK);
        CHECK(field.ordered && bytes_are(field.name, "body") &&
              field.type == LITRYN_COMMAND_CONTENT);
        CHECK(litryn_command_signature_field(e.signature, 2, &field) == LITRYN_OK);
        CHECK(bytes_are(field.name, "kind") && field.subject && field.choice_count == 2 &&
              bytes_are(field.choices[1], "warn") && field.has_default &&
              bytes_are(field.default_value.as.string, "info"));
        CHECK(litryn_command_signature_field(e.signature, 3, &field) == LITRYN_OK);
        CHECK(bytes_are(field.name, "level") && field.integer && !field.has_default &&
              field.type == LITRYN_COMMAND_SCALAR);
        CHECK(litryn_command_signature_field(e.signature, 7, &field) == LITRYN_OK);
        CHECK(bytes_are(field.name, "urgent") && field.type == LITRYN_COMMAND_BOOLEAN &&
              field.has_default && !field.default_value.as.boolean);
        CHECK(litryn_command_manifest_entry_at(r.result, 2, &e) == LITRYN_OK);
        CHECK(e.takes == LITRYN_COMMAND_TAKES_BLOCKS && e.returns == LITRYN_COMMAND_RETURNS_BLOCKS);
        CHECK(litryn_command_manifest_find(
                  r.result, (litryn_command_bytes){(const unsigned char *)"b", 1}) == 2);
        CHECK(litryn_command_manifest_find(
                  r.result, (litryn_command_bytes){(const unsigned char *)"z", 1}) == SIZE_MAX);
        CHECK(
            declared_as(r.result, 0,
                        "note: inline, inline; gap length = 1/12in; kind first symbol info|warn = "
                        "info; level integer; lua-looking string = \\lua{error()}; share "
                        "percentage; tone symbol = sand; urgent boolean = false; width length") &&
            declared_as(r.result, 1, "plain: none, inline") &&
            declared_as(r.result, 2, "b: blocks, blocks") &&
            declared_as(r.result, 3,
                        "gutter: none, value; n first number = 1; w length = 45/254in"));
        litryn_command_manifest_destroy(r.result);
    }
    puts("PASS command declarations read as data, detached, each input as it is declared");
    return true;
}

static bool binds_with_declared_schema(void)
{
    /* The same VM-free binder checks a call against the declaration with no interpreter. */
    const struct
    {
        const char *call;
        litryn_command_outcome outcome;
    } calls[] = {
        {"\\note(loud, level: 1, share: 5%, width: 1in){A}", LITRYN_COMMAND_NOT_IN_ENUM},
        {"\\note(warn, level: 1/2, share: 5%, width: 1in){A}", LITRYN_COMMAND_NOT_INTEGER},
        {"\\note(warn, level: 2, share: 5%){A}", LITRYN_COMMAND_MISSING_INPUT},
        {"\\note(warn, level: 2, share: 5%, width: 1in){A}", LITRYN_COMMAND_BOUND},
    };

    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
    {
        fixture f;
        char source[2048];
        CHECK(snprintf(source, sizeof(source), "%s%s\n", note, calls[i].call) > 0);
        CHECK(create(&f, source, 0));
        litryn_command_manifest_report r;
        CHECK(collect(&f, &r) && r.outcome == LITRYN_COMMAND_MANIFEST_VALID);
        litryn_command_manifest_entry e;
        CHECK(litryn_command_manifest_entry_at(r.result, 0, &e) == LITRYN_OK);
        litryn_authored_handle root, child = litryn_authored_handle_null();
        CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f.authored, root, &info) == LITRYN_OK);
        bool found = false;
        for (size_t j = 0; j < info.child_count && !found; ++j)
        {
            CHECK(litryn_authored_result_child(f.authored, root, j, &child) == LITRYN_OK);
            litryn_authored_node_info n;
            bool declaration = false;
            CHECK(litryn_authored_result_node(f.authored, child, &n) == LITRYN_OK);
            CHECK(litryn_command_manifest_is_declaration(f.source, source_id, f.authored, child,
                                                         &declaration) == LITRYN_OK);
            found = n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !declaration;
        }
        CHECK(found);
        litryn_command_bind_request request = binding_request(&f, "note", e.signature);
        request.invocation = child;
        litryn_command_report report;
        CHECK(litryn_command_bind(litryn_allocator_system(), &request, &report) == LITRYN_OK);
        if (report.outcome != calls[i].outcome)
            fprintf(stderr, "call %zu outcome %d\n", i, report.outcome);
        CHECK(report.outcome == calls[i].outcome);
        litryn_command_binding_destroy(report.result);
        litryn_command_manifest_destroy(r.result);
        destroy(&f);
    }
    puts("PASS a declaration validates a call through the binder without an interpreter");
    return true;
}

static bool refuses_located(void)
{
    const struct
    {
        const char *source;
        litryn_command_manifest_outcome outcome;
        const char *message;
    } cases[] = {
        {"\\command", LITRYN_COMMAND_MANIFEST_STRUCTURE, "name first"},
        {"\\command{ }", LITRYN_COMMAND_MANIFEST_STRUCTURE, "name first"},
        {"\\command(a{ }", LITRYN_COMMAND_MANIFEST_STRUCTURE, "complete"},
        {"\\command(a)", LITRYN_COMMAND_MANIFEST_STRUCTURE, "Lua in braces"},
        {"\\command(\"a\"){ }", LITRYN_COMMAND_MANIFEST_VALUE, "name first"},
        {"\\command(a.b){ }", LITRYN_COMMAND_MANIFEST_VALUE, "name first"},
        {"\\command(a, b){ }", LITRYN_COMMAND_MANIFEST_STRUCTURE, "named options"},
        {"\\command(a, takes: inline, takes: blocks){ }", LITRYN_COMMAND_MANIFEST_STRUCTURE,
         "once"},
        {"\\command(lua){ }", LITRYN_COMMAND_MANIFEST_NAME, "reserved"},
        {"\\command(command){ }", LITRYN_COMMAND_MANIFEST_NAME, "reserved"},
        {"\\command(glossary){ }", LITRYN_COMMAND_MANIFEST_NAME, "reserved"},
        {"\\command(_a){ }", LITRYN_COMMAND_MANIFEST_VALUE, "name first"},
        {"\\command(a){ }\n\\command(a){ }", LITRYN_COMMAND_MANIFEST_DUPLICATE, "already"},
        {"\\command(a, parent: b){ }", LITRYN_COMMAND_MANIFEST_UNKNOWN_FIELD, "accepts"},
        {"\\command(a, value: 1){ }", LITRYN_COMMAND_MANIFEST_STRUCTURE, "not both"},
        {"\\command(a, value: 1, takes: inline)", LITRYN_COMMAND_MANIFEST_STRUCTURE,
         "takes no body"},
        {"\\command(a, value: 1, returns: inline)", LITRYN_COMMAND_MANIFEST_STRUCTURE,
         "takes no body"},
        {"\\command(a, inputs: (s: \"x\"), value: 1)", LITRYN_COMMAND_MANIFEST_SCHEMA,
         "numbers, integers, lengths or percentages"},
        {"\\command(a, inputs: (n: 1), value: n * m)", LITRYN_COMMAND_MANIFEST_VALUE,
         "names only the command's inputs"},
        {"\\command(a, inputs: (n: 1), value: \\b(n))", LITRYN_COMMAND_MANIFEST_VALUE,
         "arithmetic of the command's inputs"},
        {"\\command(a, value: \"1\")", LITRYN_COMMAND_MANIFEST_VALUE,
         "arithmetic of the command's inputs"},
        {"\\command(a, inputs: 1){ }", LITRYN_COMMAND_MANIFEST_VALUE, "record"},
        {"\\command(a, inputs: (x: (y: 1))){ }", LITRYN_COMMAND_MANIFEST_VALUE, "RGB colour"},
        {"\\command(a, inputs: (x: \\lua{error()})){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "default value"},
        {"\\command(a, inputs: (x: \\choice)){ }", LITRYN_COMMAND_MANIFEST_VALUE, "list of names"},
        {"\\command(a, inputs: (x: \\choice([\"a\"]))){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "list of names"},
        {"\\command(a, inputs: (x: \\choice([a, a]))){ }", LITRYN_COMMAND_MANIFEST_SCHEMA,
         "repeated choices"},
        {"\\command(a, inputs: (x: \\other([a]))){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "default value"},
        {"\\command(a, inputs: (x: 1px)){ }", LITRYN_COMMAND_MANIFEST_VALUE, "number, a length"},
        {"\\command(a, inputs: (x: 1in + 5%)){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "number, a length"},
        {"\\command(a, inputs: (x: [1, [2]])){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "A list default holds"},
        {"\\command(a, inputs: (x: [1, house.y])){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "A list default holds"},
        {"\\command(a, inputs: (x: (c: 0, m: 0, y: 0, k: 1))){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "RGB colour"},
        {"\\command(a, inputs: (x: angle), value: x * 2)", LITRYN_COMMAND_MANIFEST_SCHEMA,
         "numbers, integers, lengths or percentages"},
        {"\\command(a, inputs: (doc: 1)){ }", LITRYN_COMMAND_MANIFEST_NAME, "reserved in Lua"},
        {"\\command(a, inputs: (mm: 1)){ }", LITRYN_COMMAND_MANIFEST_NAME, "reserved in Lua"},
        {"\\command(a, inputs: (while: 1)){ }", LITRYN_COMMAND_MANIFEST_NAME, "reserved in Lua"},
        {"\\command(a, inputs: (x: 1, x: 2)){ }", LITRYN_COMMAND_MANIFEST_DUPLICATE, "named twice"},
        {"\\command(a, subject: x){ }", LITRYN_COMMAND_MANIFEST_SCHEMA, "names one of"},
        {"\\command(a, subject: \"x\", inputs: (x: 1)){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "names one of"},
        {"\\command(a, takes: all){ }", LITRYN_COMMAND_MANIFEST_VALUE, "inline, blocks or none"},
        {"\\command(a, returns: content){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "a value type such as length"},
        {"\\command(a, returns: \"length\"){ }", LITRYN_COMMAND_MANIFEST_VALUE,
         "a value type such as length"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[1024];
        const int prefix = (int)strlen(failing_setup);
        CHECK(snprintf(source, sizeof(source), "%s%s", failing_setup, cases[i].source) > 0);
        fixture f;
        CHECK(create(&f, source, (unsigned)(i % 3)));
        litryn_command_manifest_report r;
        CHECK(collect(&f, &r));
        if (r.outcome != cases[i].outcome || r.message == NULL ||
            strstr(r.message, cases[i].message) == NULL)
            fprintf(stderr, "case %zu outcome %d: %s\n", i, r.outcome,
                    r.message ? r.message : "(none)");
        CHECK(r.outcome == cases[i].outcome && r.result != NULL && r.message != NULL &&
              strstr(r.message, cases[i].message) != NULL);
        /* Located at the actual declaration, after the Lua site. */
        CHECK(r.origin.start >= (size_t)prefix && r.origin.length != 0 &&
              r.origin.start + r.origin.length <= strlen(source));
        litryn_command_manifest_destroy(r.result);
        destroy(&f);
    }
    /* A declaration inside prose or a nested group is not a declaration. */
    const char *not_root[] = {"\\strong{\\command(1){ }}", "\\package.command(a){ }",
                              "\\story(s, through: []){\\command(a){ }}"};
    for (size_t i = 0; i < sizeof(not_root) / sizeof(not_root[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, not_root[i], 0));
        litryn_command_manifest_report r;
        CHECK(collect(&f, &r) && r.outcome == LITRYN_COMMAND_MANIFEST_VALID);
        CHECK(litryn_command_manifest_count(r.result) == 0);
        litryn_command_manifest_destroy(r.result);
        destroy(&f);
    }
    /* `takes: none` is the default written out. */
    fixture f;
    CHECK(create(&f, "\\command(a, takes: none){ }", 0));
    litryn_command_manifest_report r;
    CHECK(collect(&f, &r) && r.outcome == LITRYN_COMMAND_MANIFEST_VALID);
    litryn_command_manifest_entry e;
    CHECK(litryn_command_manifest_count(r.result) == 1 &&
          litryn_command_manifest_entry_at(r.result, 0, &e) == LITRYN_OK &&
          e.takes == LITRYN_COMMAND_TAKES_NONE);
    litryn_command_manifest_destroy(r.result);
    destroy(&f);
    CHECK(litryn_command_reserved((const unsigned char *)"command", 7));
    puts("PASS declaration refusals are located and explained");
    return true;
}

static bool declares(const char *name, bool reserved)
{
    char source[128];
    CHECK(snprintf(source, sizeof(source), "\\command(%s){ }", name) > 0);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_command_manifest_report r;
    CHECK(collect(&f, &r));
    if (reserved != (r.outcome == LITRYN_COMMAND_MANIFEST_NAME))
    {
        fprintf(stderr, "\\command(%s): outcome %d\n", name, (int)r.outcome);
    }
    CHECK(reserved == (r.outcome == LITRYN_COMMAND_MANIFEST_NAME));
    litryn_command_manifest_destroy(r.result);
    destroy(&f);
    return true;
}

/* One reserved list (LANGUAGE §12 "Names"): every built-in command's name and every planned one
 * is refused as a command's, and an ordinary name is not. */
static bool reserves_every_built_in(void)
{
    for (size_t i = 0; litryn_command_at(i); ++i)
    {
        CHECK(declares(litryn_command_at(i)->name, true));
    }
#define PLANNED(name) CHECK(declares(name, true));
    LITRYN_PLANNED_COMMANDS(PLANNED)
#undef PLANNED
    return declares("tide-table", false);
}

/* The numbers below `count`, each between `left` and `right`, and all between two texts; the caller
 * frees it. */
static char *numbered(const char *before, const char *left, size_t count, const char *right,
                      const char *after)
{
    const size_t size = strlen(before) + strlen(after) + 1 +
                        count * (strlen(left) + strlen(right) + 3 * sizeof(size_t));
    char *text = malloc(size);
    if (!text)
    {
        return NULL;
    }
    size_t at = (size_t)snprintf(text, size, "%s", before);
    for (size_t i = 0; i < count; ++i)
    {
        at += (size_t)snprintf(text + at, size - at, "%s%zu%s", left, i, right);
    }
    (void)snprintf(text + at, size - at, "%s", after);
    return text;
}

/* The text declares `count` commands, each found by its name, or is refused with `told`. */
static bool declares_count(char *text, size_t count, const char *told)
{
    fixture f;
    CHECK(text && create(&f, text, 0));
    free(text);
    litryn_command_manifest_report r;
    CHECK(collect(&f, &r));
    if (told)
    {
        CHECK(r.outcome != LITRYN_COMMAND_MANIFEST_VALID && strstr(r.message, told) != NULL);
    }
    else
    {
        CHECK(r.outcome == LITRYN_COMMAND_MANIFEST_VALID &&
              litryn_command_manifest_count(r.result) == count);
        for (size_t i = 0; i < count; ++i)
        {
            litryn_command_manifest_entry e;
            CHECK(litryn_command_manifest_entry_at(r.result, i, &e) == LITRYN_OK &&
                  litryn_command_manifest_find(r.result, e.id) == i);
        }
        CHECK(litryn_command_manifest_find(r.result, bytes("none")) == SIZE_MAX);
    }
    litryn_command_manifest_destroy(r.result);
    destroy(&f);
    return true;
}

/* A text declares any number of commands, each as long as it is; two things are bounded (LANGUAGE
 * "Limits"), the inputs, which become Lua locals, and what a value: nests. */
static bool any_number_and_length_of_commands(void)
{
    CHECK(declares_count(numbered("", "\\command(c", 3000, ", inputs: (gap: 6pt)){ }\n", ""), 3000,
                         NULL));
    CHECK(declares_count(numbered("", "\\command(c", 3000, "){ }\n", "\\command(c1702){ }\n"), 0,
                         "already declared"));
    CHECK(declares_count(
        numbered("\\command(long){\n", "local v", 40000, " = 'some words of Lua'\n", "}\n"), 1,
        NULL));
    for (size_t over = 0; over < 2; ++over)
    {
        CHECK(declares_count(
            numbered("\\command(many, inputs: (last: 1", ", p", 127 + over, ": 1", ")){ }\n"), 1,
            over ? "at most 128 inputs" : NULL));
        CHECK(declares_count(
            numbered("\\command(sum, inputs: (n: 1), value: n", " + ", 127 + over, "", ")\n"), 1,
            over ? "at most 127 operations" : NULL));
    }
    puts("PASS any number of commands of any length, 128 inputs and 127 nested operations of a "
         "value: are declared, and one more of either is refused");
    return true;
}

/* Each allocation point fails cleanly and a retry publishes a complete manifest. */
static bool atomic(void)
{
    fixture f;
    CHECK(create(&f, note, 0));
    size_t attempts = 0;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_command_manifest_report staged = {.outcome = LITRYN_COMMAND_MANIFEST_STRUCTURE};
        const litryn_result status = litryn_command_manifest_collect(
            test_allocator_make(&state), f.source, source_id, f.authored, NULL, &staged);
        ++attempts;
        if (status == LITRYN_OK)
        {
            CHECK(staged.outcome == LITRYN_COMMAND_MANIFEST_VALID &&
                  litryn_command_manifest_count(staged.result) == 4);
            litryn_command_manifest_destroy(staged.result);
            CHECK(state.live_count == 0);
            break;
        }
        CHECK(status == LITRYN_ERROR_OUT_OF_MEMORY &&
              staged.outcome == LITRYN_COMMAND_MANIFEST_STRUCTURE && state.live_count == 0);
    }
    destroy(&f);
    printf("PASS manifest %zu allocator retries\n", attempts);
    return true;
}

/* A value function evaluates exactly with no interpreter: this target links none. */
typedef struct value_scope
{
    const fixture *f;
    const litryn_command_manifest *manifest;
    litryn_command_value_report last;
} value_scope;

static litryn_result value_call(void *user, litryn_authored_handle invocation,
                                litryn_quantity_outcome *outcome, litryn_quantity *value,
                                bool *contextual)
{
    value_scope *scope = user;
    const litryn_command_value_request request = {.source = scope->f->source,
                                                  .source_id = source_id,
                                                  .authored = scope->f->authored,
                                                  .invocation = invocation,
                                                  .manifest = scope->manifest,
                                                  .declaring_source = scope->f->source,
                                                  .declaring_id = source_id,
                                                  .declaring_authored = scope->f->authored,
                                                  .limits = command_limits()};
    if (litryn_command_value_evaluate(litryn_allocator_system(), &request, NULL, &scope->last) !=
        LITRYN_OK)
        return LITRYN_ERROR_INVALID_ARGUMENT;
    *outcome = scope->last.outcome == LITRYN_COMMAND_VALUE_EVALUATED ? LITRYN_QUANTITY_EVALUATED
               : scope->last.outcome == LITRYN_COMMAND_VALUE_QUANTITY
                   ? scope->last.quantity
                   : LITRYN_QUANTITY_INVALID_VALUE;
    *value = scope->last.value;
    *contextual = scope->last.contextual;
    return LITRYN_OK;
}

/* The option value of the first root \let, evaluated with value functions in scope. */
static bool value_of(const char *call, litryn_command_value_outcome expected, const char *inches)
{
    char source[1024];
    CHECK(snprintf(source, sizeof(source),
                   "%s\\command(gutter, inputs: (n: 1, w: 4.5mm), subject: n, value: n * w)\n"
                   "\\command(half, inputs: (m: length), subject: m, value: m / 2)\n"
                   "\\command(script){ return doc.text('x') }\n"
                   "\\let(at: %s)\n",
                   failing_setup, call) > 0);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_command_manifest_report declared;
    CHECK(collect(&f, &declared) && declared.outcome == LITRYN_COMMAND_MANIFEST_VALID);
    litryn_authored_handle root, let = litryn_authored_handle_null();
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK &&
          litryn_authored_result_node(f.authored, root, &info) == LITRYN_OK);
    CHECK(litryn_authored_result_child(f.authored, root, info.child_count - 1, &let) == LITRYN_OK);
    litryn_authored_entry e;
    CHECK(litryn_authored_result_entry(f.authored, let, 0, &e) == LITRYN_OK);
    CHECK(litryn_authored_result_entry(f.authored, e.target, 0, &e) == LITRYN_OK);
    value_scope scope = {.f = &f, .manifest = declared.result};
    const litryn_quantity_names names = {&scope, NULL, value_call};
    litryn_quantity_evaluation q;
    CHECK(litryn_quantity_evaluate_named(litryn_allocator_system(), f.source, source_id, f.authored,
                                         e.target, &names, NULL, &q) == LITRYN_OK);
    if (scope.last.outcome != expected)
        fprintf(stderr, "value %s: outcome %d binding %d quantity %d\n", call, scope.last.outcome,
                scope.last.binding, scope.last.quantity);
    CHECK(scope.last.outcome == expected);
    if (inches)
    {
        char text[64] = "";
        (void)quantity_text(text, sizeof(text), q.value);
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || strcmp(text, inches) != 0)
            fprintf(stderr, "value %s = %s\n", call, text);
        CHECK(q.outcome == LITRYN_QUANTITY_EVALUATED && strcmp(text, inches) == 0);
    }
    else
        CHECK(q.outcome != LITRYN_QUANTITY_EVALUATED);
    litryn_command_manifest_destroy(declared.result);
    destroy(&f);
    return true;
}

static bool evaluates_value_functions(void)
{
    CHECK(value_of("\\gutter(2)", LITRYN_COMMAND_VALUE_EVALUATED, "45/127in"));
    CHECK(value_of("\\gutter", LITRYN_COMMAND_VALUE_EVALUATED, "45/254in"));
    CHECK(value_of("\\gutter(n: 3, w: 1in)", LITRYN_COMMAND_VALUE_EVALUATED, "3in"));
    CHECK(value_of("\\half(1in)", LITRYN_COMMAND_VALUE_EVALUATED, "1/2in"));
    CHECK(value_of("\\half(2em)", LITRYN_COMMAND_VALUE_EVALUATED, "0in + 1em"));
    CHECK(value_of("\\half", LITRYN_COMMAND_VALUE_BINDING, NULL));
    CHECK(value_of("\\half(\"1in\")", LITRYN_COMMAND_VALUE_BINDING, NULL));
    CHECK(value_of("\\gutter(2, n: 3)", LITRYN_COMMAND_VALUE_BINDING, NULL));
    CHECK(value_of("\\gutter(1/0)", LITRYN_COMMAND_VALUE_BINDING, NULL));
    CHECK(value_of("\\script", LITRYN_COMMAND_VALUE_KIND, NULL));
    CHECK(value_of("\\missing(2)", LITRYN_COMMAND_VALUE_UNKNOWN, NULL));
    puts("PASS value functions evaluate exactly with no interpreter: subject, defaults, em kept "
         "for the use, binding, kind and unknown refusals");
    return true;
}

/* The input kinds beyond quantities (LANGUAGE §12 "Inputs"): types, list and colour defaults,
 * and every kind of result (§9a), each in the schema consumers read. */
static bool reads_input_kinds(void)
{
    static const char kinds[] =
        "\\command(swatch, inputs: (turn: angle, tilt: 8deg, tone: color, fill: paint,\n"
        "  badge: geometry, dash: list, gaps: [3pt, 2.5mm, 50%, \"a \\\"b\\\"\", left, true, 2],\n"
        "  ink: (r: 30, g: 60, b: 90)), returns: length){ error('a body must not run') }\n"
        "\\command(art, returns: visual){ error('a body must not run') }\n"
        "\\command(count, returns: integer){ error('a body must not run') }\n";
    char source[2048];
    CHECK(snprintf(source, sizeof(source), "%s%s", failing_setup, kinds) > 0);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_command_manifest_report r;
    CHECK(collect(&f, &r));
    if (r.outcome != LITRYN_COMMAND_MANIFEST_VALID)
        fprintf(stderr, "manifest: %s\n", r.message);
    CHECK(r.outcome == LITRYN_COMMAND_MANIFEST_VALID);
    destroy(&f);
    litryn_command_manifest_entry e;
    CHECK(litryn_command_manifest_entry_at(r.result, 0, &e) == LITRYN_OK);
    CHECK(e.returns == LITRYN_COMMAND_RETURNS_VALUE && e.result == LITRYN_COMMAND_LENGTH);
    litryn_command_field field;
    bool saw_list = false, saw_colour = false, saw_tilt = false;
    for (size_t i = 0; i < litryn_command_signature_count(e.signature); ++i)
    {
        CHECK(litryn_command_signature_field(e.signature, i, &field) == LITRYN_OK);
        if (bytes_are(field.name, "gaps"))
        {
            CHECK(field.type == LITRYN_COMMAND_LIST && field.has_default &&
                  litryn_command_list_count(field.default_value.as.string) == 7);
            size_t cursor = 0;
            litryn_command_value item;
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_LENGTH);
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_LENGTH);
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_RATIO);
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_STRING && bytes_are(item.as.string, "a \"b\""));
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_SYMBOL && bytes_are(item.as.string, "left"));
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_BOOLEAN && item.as.boolean);
            CHECK(litryn_command_list_next(field.default_value.as.string, &cursor, &item) &&
                  item.type == LITRYN_COMMAND_SCALAR);
            CHECK(!litryn_command_list_next(field.default_value.as.string, &cursor, &item));
            saw_list = true;
        }
        if (bytes_are(field.name, "ink"))
        {
            CHECK(field.type == LITRYN_COMMAND_COLOR && field.has_default &&
                  field.default_value.rgb == 0x1e3c5au);
            saw_colour = true;
        }
        if (bytes_are(field.name, "tilt"))
        {
            CHECK(field.type == LITRYN_COMMAND_ANGLE && field.has_default &&
                  field.default_value.as.quantity.kind == LITRYN_QUANTITY_ANGLE);
            saw_tilt = true;
        }
    }
    CHECK(saw_list && saw_colour && saw_tilt);
    CHECK(litryn_command_manifest_entry_at(r.result, 1, &e) == LITRYN_OK &&
          e.returns == LITRYN_COMMAND_RETURNS_VISUAL);
    CHECK(litryn_command_manifest_entry_at(r.result, 2, &e) == LITRYN_OK &&
          e.returns == LITRYN_COMMAND_RETURNS_VALUE && e.result == LITRYN_COMMAND_SCALAR &&
          e.result_integer);
    CHECK(declared_as(r.result, 0,
                      "swatch: none, length; badge geometry; dash list; fill paint; gaps list = 7 "
                      "items; ink color = #1e3c5a; tilt angle = 8deg; tone color; turn angle") &&
          declared_as(r.result, 1, "art: none, visual") &&
          declared_as(r.result, 2, "count: none, integer"));
    litryn_command_manifest_destroy(r.result);
    return true;
}

/* A `\choice` of any number of names and a list of any number of items (LANGUAGE "Limits"): past
 * the 64 and 256 once fixed, read as declared and bound in a call. */
static bool any_number_of_choices_and_items(void)
{
    static char source[32768];
    size_t at = (size_t)snprintf(source, sizeof(source),
                                 "%s\\command(many, inputs: (kind: \\choice([", failing_setup);
    for (int i = 0; i < 100; ++i)
    {
        at += (size_t)snprintf(source + at, sizeof(source) - at, "%sc%d", i ? ", " : "", i);
    }
    at += (size_t)snprintf(source + at, sizeof(source) - at, "]), items: [");
    for (int i = 0; i < 300; ++i)
    {
        at += (size_t)snprintf(source + at, sizeof(source) - at, "%s%dpt", i ? ", " : "", i + 1);
    }
    at += (size_t)snprintf(
        source + at, sizeof(source) - at,
        "]), subject: kind){ error('a body must not run') }\n\\many(c99, items: [");
    for (int i = 0; i < 300; ++i)
    {
        at += (size_t)snprintf(source + at, sizeof(source) - at, "%s%dpt", i ? ", " : "", i + 2);
    }
    at += (size_t)snprintf(source + at, sizeof(source) - at, "])\n");
    CHECK(at < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_command_manifest_report r;
    CHECK(collect(&f, &r));
    if (r.outcome != LITRYN_COMMAND_MANIFEST_VALID)
        fprintf(stderr, "manifest: %s\n", r.message);
    CHECK(r.outcome == LITRYN_COMMAND_MANIFEST_VALID);
    litryn_command_manifest_entry e;
    CHECK(litryn_command_manifest_entry_at(r.result, 0, &e) == LITRYN_OK);
    bool choices = false, items = false;
    for (size_t k = 0; k < litryn_command_signature_count(e.signature); ++k)
    {
        litryn_command_field field;
        CHECK(litryn_command_signature_field(e.signature, k, &field) == LITRYN_OK);
        choices |= bytes_are(field.name, "kind") && field.choice_count == 100 &&
                   bytes_are(field.choices[99], "c99");
        items |= bytes_are(field.name, "items") && field.has_default &&
                 litryn_command_list_count(field.default_value.as.string) == 300;
    }
    CHECK(choices && items);
    litryn_authored_handle root, child = litryn_authored_handle_null();
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_node(f.authored, root, &info) == LITRYN_OK);
    bool found = false;
    for (size_t j = 0; j < info.child_count && !found; ++j)
    {
        CHECK(litryn_authored_result_child(f.authored, root, j, &child) == LITRYN_OK);
        litryn_authored_node_info n;
        bool declaration = false;
        CHECK(litryn_authored_result_node(f.authored, child, &n) == LITRYN_OK);
        CHECK(litryn_command_manifest_is_declaration(f.source, source_id, f.authored, child,
                                                     &declaration) == LITRYN_OK);
        found = n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !declaration;
    }
    CHECK(found);
    litryn_command_bind_request request = binding_request(&f, "many", e.signature);
    request.invocation = child;
    litryn_command_report report;
    CHECK(litryn_command_bind(litryn_allocator_system(), &request, &report) == LITRYN_OK);
    if (report.outcome != LITRYN_COMMAND_BOUND)
        fprintf(stderr, "many: outcome %d\n", report.outcome);
    CHECK(report.outcome == LITRYN_COMMAND_BOUND);
    litryn_command_binding_destroy(report.result);
    litryn_command_manifest_destroy(r.result);
    destroy(&f);
    puts("PASS a \\choice of 100 names and lists of 300 items are declared and bound whole");
    return true;
}

/* Equal items of a list have equal bytes, whatever lay in their records between the fields, and
 * read back as they were. */
static bool equal_items_have_equal_bytes(void)
{
    static const unsigned char before[] = {0xaa, 0x55};
    const litryn_quantity_rational first = {.numerator = 3, .denominator = 2};
    const litryn_quantity_rational second = {.numerator = 5, .denominator = 7, .negative = true};
    litryn_vector lists[2];
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(litryn_vector_init(&lists[k], litryn_allocator_system(), 1, 1) == LITRYN_OK);
        for (int type = LITRYN_COMMAND_BOOLEAN; type <= LITRYN_COMMAND_ANGLE; ++type)
        {
            litryn_command_value item;
            memset(&item, before[k], sizeof(item));
            item.type = (litryn_command_type)type;
            if (type == LITRYN_COMMAND_BOOLEAN)
            {
                item.as.boolean = true;
                CHECK(litryn_command_list_append(&lists[k], &item) == LITRYN_OK);
                continue;
            }
            litryn_quantity *value = &item.as.quantity;
            value->kind = (litryn_quantity_kind)(type - LITRYN_COMMAND_SCALAR);
            litryn_quantity_rational *at[] = {&value->as.length.absolute, &value->as.length.em};
            for (size_t i = 0; i < (type == LITRYN_COMMAND_LENGTH ? 2u : 1u); ++i)
            {
                const litryn_quantity_rational *from = i ? &second : &first;
                at[i]->numerator = from->numerator;
                at[i]->denominator = from->denominator;
                at[i]->negative = from->negative;
            }
            CHECK(litryn_command_list_append(&lists[k], &item) == LITRYN_OK);
        }
    }
    CHECK(lists[0].length == lists[1].length &&
          !memcmp(lists[0].data, lists[1].data, lists[0].length));
    const litryn_command_bytes list = {.data = lists[0].data, .length = lists[0].length};
    size_t cursor = 0;
    litryn_command_value item;
    CHECK(litryn_command_list_next(list, &cursor, &item) && item.as.boolean);
    for (int type = LITRYN_COMMAND_SCALAR; type <= LITRYN_COMMAND_ANGLE; ++type)
    {
        CHECK(litryn_command_list_next(list, &cursor, &item) &&
              item.type == (litryn_command_type)type &&
              item.as.quantity.kind == (litryn_quantity_kind)(type - LITRYN_COMMAND_SCALAR) &&
              litryn_quantity_rational_same(item.as.quantity.as.length.absolute, first));
        CHECK(type != LITRYN_COMMAND_LENGTH ||
              litryn_quantity_rational_same(item.as.quantity.as.length.em, second));
    }
    CHECK(!litryn_command_list_next(list, &cursor, &item) && cursor == list.length);
    item = (litryn_command_value){.type = LITRYN_COMMAND_RATIO,
                                  .as.quantity.kind = LITRYN_QUANTITY_LENGTH};
    CHECK(litryn_command_list_append(&lists[0], &item) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_vector_destroy(&lists[0]);
    litryn_vector_destroy(&lists[1]);
    return true;
}

int main(void)
{
    if (!reads_declarations() || !binds_with_declared_schema() || !refuses_located() ||
        !reserves_every_built_in() || !any_number_and_length_of_commands() || !atomic() ||
        !evaluates_value_functions() || !reads_input_kinds() ||
        !any_number_of_choices_and_items() || !equal_items_have_equal_bytes())
        return 1;
    puts("PASS non-executing command manifest");
    return 0;
}
