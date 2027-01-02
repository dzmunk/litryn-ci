/* Shared values and geometric relationships: exact resolution, located refusals, and planners
 * that keep an authored relationship unless the author chooses to replace it. */
#include "command_binding.h"
#include "graph_problems.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "png_fixture.h"
#include "publishing.h"
#include "test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ID ((litryn_source_id){91})

typedef struct doc
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_publishing_report report;
    litryn_publishing_view view;
    litryn_u64 revision;
} doc;

static void doc_close(doc *d)
{
    litryn_publishing_report_destroy(&d->report);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (doc){0};
}

/* A document read, before any graph of it. */
static bool doc_read(doc *d, const char *text)
{
    litryn_allocator a = litryn_allocator_system();
    *d = (doc){0};
    CHECK(litryn_source_create(a, text, strlen(text), &d->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d->syntax) == LITRYN_OK);
    d->revision = litryn_source_revision(d->source);
    CHECK(litryn_token_stream_lex(d->tokens, d->source, d->revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, d->revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, d->source, d->syntax, ID, &d->authored) == LITRYN_OK);
    return true;
}

static bool doc_open_bank(doc *d, const char *text, const litryn_library_bank *bank)
{
    CHECK(doc_read(d, text));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), d->source, ID, d->authored,
                                            NULL, bank, &d->report) == LITRYN_OK);
    graph_first_problem(&d->report);
    if (d->report.result)
    {
        CHECK(litryn_publishing_get(d->report.result, &d->view) == LITRYN_OK);
    }
    return true;
}

/* A project's PNG header: r.png is 8 by 6 pixels, s.png 6 by 8. */
static void supply_png(litryn_library_bank *bank, const char *path, uint32_t w, uint32_t h)
{
    unsigned char bytes[PNG_FIXTURE_BYTES];
    const size_t length = png_fixture(w, h, 0, 0, 2, bytes);
    CHECK(litryn_library_bank_supply_asset(bank, path, bytes, length) == LITRYN_OK);
}

/* In a project holding one file, r.png. */
static bool doc_open(doc *d, const char *text)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    supply_png(bank, "r.png", 8, 6);
    const bool opened = doc_open_bank(d, text, bank);
    litryn_library_bank_destroy(bank);
    return opened;
}

static litryn_quantity_length inches_of(litryn_u64 numerator, litryn_u64 denominator)
{
    return (litryn_quantity_length){.absolute = {numerator, denominator, false},
                                    .em = {0, 1, false}};
}

static bool same_inches(litryn_quantity_length q, litryn_u64 numerator, litryn_u64 denominator)
{
    return q.absolute.numerator == numerator && q.absolute.denominator == denominator &&
           !q.absolute.negative && !q.em.numerator;
}

#define BODY(field) \
    "\\story(s,through:[f]){x}\n" \
    "\\page(p,width:8in,height:9in){\\frame(f,x:" field ",y:1in,width:2in,height:2in)}\n"

/* A shared margin and a width derived from known dimensions, resolved exactly. */
static bool resolves_relationships(void)
{
    doc d;
    CHECK(doc_open(&d, "\\let(measure:(sheet - 2 * margin - gutter) / 3)\n"
                       "\\let(sheet:8.5in)\n"
                       "\\let(margin:0.75in)\n"
                       "\\let(gutter:1in / 3)\n"
                       "\\story(s,through:[f]){x}\n"
                       "\\page(p,width:sheet,height:11in){\n"
                       "\\frame(f,x:margin + measure,y:margin,width:measure,height:2in)\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(d.view.value_count == 4 && d.view.value_binding_count == 4);
    const litryn_publishing_frame *f = litryn_publishing_frame_at(d.view.order, 0).definition;
    /* (8.5 - 1.5 - 1/3) / 3 = 20/9; forward references resolve; no rounding. */
    CHECK(same_inches(f->lengths[LITRYN_PUBLISHING_WIDTH], 20, 9));
    CHECK(same_inches(f->lengths[LITRYN_PUBLISHING_X], 107, 36));
    CHECK(same_inches(f->lengths[LITRYN_PUBLISHING_Y], 3, 4));
    CHECK(same_inches(litryn_publishing_page_definition_at(d.view.order, 0)->paper->width, 17, 2));
    /* measure, margin twice... every read is an edge of the graph, at its own bytes. */
    CHECK(d.view.value_use_count == 8);
    doc_close(&d);
    puts("PASS values resolve exactly, in any order, through a dependency graph");
    return true;
}

/* A value with no reader, a Ratio at a stated basis, and a lone name that means something else. */
static bool reads_by_kind(void)
{
    doc d;
    CHECK(doc_open(&d, "\\let(clear:50%)\n"
                       "\\let(spare:1)\n"
                       "\\let(cols:2)\n"
                       "\\let(lens:\\ellipse(width:1in,height:1in))\n"
                       "\\story(s,through:[f]){x}\n"
                       "\\page(p,width:8in,height:9in){\n"
                       "\\group(opacity:clear,clip:lens){\\rectangle(x:0in,"
                       "y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))}\n"
                       "\\frame(f,x:1in,y:1in,width:4in,height:2in,columns:cols)\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_frame_at(d.view.order, 0).definition->columns == 2);
    doc_close(&d);
    puts("PASS a Ratio and a Scalar read through a name at their own fields");
    return true;
}

/* A record's field holds any value (LANGUAGE §12 "Names"): a colour, a line or a string as well
 * as a number, read by its name in any order of declaration. */
static bool fields_hold_every_kind(void)
{
    doc d;
    CHECK(doc_open(&d, "\\let(accent:c.ink, w:c.w * 2)\n"
                       "\\let(c:(ink:(r:1,g:2,b:3), edge:(paint:c.ink, width:1pt), title:\"T\", "
                       "w:1in))\n"
                       "\\page(p,width:8in,height:9in){\\rectangle(x:0in,y:0in,width:w,"
                       "height:1in,fill:accent,stroke:c.edge)}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    const litryn_publishing_value_kind kinds[] = {
        LITRYN_PUBLISHING_VALUE_COLOR, LITRYN_PUBLISHING_VALUE_LINE, LITRYN_PUBLISHING_VALUE_STRING,
        LITRYN_PUBLISHING_VALUE_QUANTITY};
    const char *const names[] = {"c.ink", "c.edge", "c.title", "c.w"};
    for (size_t k = 0; k < 4; ++k)
    {
        bool found = false;
        for (size_t i = 0; i < d.view.field_count; ++i)
        {
            found |= !strcmp(d.view.fields[i].id, names[k]) && d.view.fields[i].kind == kinds[k] &&
                     !strcmp(d.view.values[d.view.fields[i].record].id, "c");
        }
        CHECK(found);
    }
    /* Shared values lists the declarations alone: a field is its record's. */
    CHECK(d.view.value_count == 3);
    doc_close(&d);
    puts("PASS a record's fields hold colours, lines, strings and numbers, in any order");
    return true;
}

/* A string holds as many bytes as it is written with (LANGUAGE §12 "Limits"): a `\\let` string, an
 * artwork's string input's default and the string a use gives it, each kilobytes long, are held
 * whole, and every allocation of the build failing in turn fails it cleanly, leaking nothing. */
static bool long_strings(void)
{
    enum
    {
        LONG = 5000
    };

    char *long_text = malloc(LONG + 1), *given = malloc(LONG + 1), *text = malloc(4 * LONG);
    CHECK(long_text && given && text);
    for (size_t i = 0; i < LONG; ++i)
    {
        long_text[i] = (char)('a' + i % 26);
        given[i] = (char)('A' + i % 26);
    }
    long_text[LONG] = given[LONG] = 0;
    snprintf(text, 4 * LONG,
             "\\let(note: \"%s\")\n"
             "\\artwork(tag, inputs: (words: \"%s\")){\\frame(x: 0mm, y: 4mm, width: 30mm, "
             "height: 10mm){\\words}}\n"
             "\\page(p, width: 8in, height: 9in){\\tag(x: 1in, y: 1in, words: \"%s\")}\n",
             long_text, long_text, given);
    doc d;
    CHECK(doc_open(&d, text));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    const litryn_publishing_value *note = NULL;
    for (size_t i = 0; i < d.view.value_count; ++i)
    {
        note = strcmp(d.view.values[i].id, "note") ? note : &d.view.values[i];
    }
    CHECK(note && note->kind == LITRYN_PUBLISHING_VALUE_STRING &&
          !strcmp(d.view.strings + note->string, long_text));
    CHECK(d.view.input_count == 1 && !strcmp(d.view.strings + d.view.inputs[0].string, long_text));
    CHECK(d.view.input_string_count == 1 &&
          !strcmp(d.view.strings + d.view.input_strings[0].string, given));
    size_t failure = 1;
    for (;; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report report = {0};
        const litryn_result r = litryn_publishing_build_libraries(
            test_allocator_make(&memory), d.source, ID, d.authored, NULL, NULL, &report);
        const bool built = r == LITRYN_OK && report.outcome == LITRYN_PUBLISHING_READY;
        if (built)
        {
            litryn_publishing_view view;
            CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK &&
                  view.input_string_count == 1 &&
                  !strcmp(view.strings + view.input_strings[0].string, given));
        }
        litryn_publishing_report_destroy(&report);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (memory.attempts < failure)
        {
            CHECK(built);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    doc_close(&d);
    free(long_text);
    free(given);
    free(text);
    printf("PASS 5000-byte strings are held whole, and survive each of %zu allocation failures\n",
           failure - 1);
    return true;
}

/* An empty string is a value like any other: decoded to no bytes, which has no storage, it is
 * held and listed as a string (the decoded copy reads none of it). */
static bool empty_string_value(void)
{
    doc d;
    CHECK(doc_open(&d, "\\let(blank:\"\", word:\"w\")\n"
                       "\\page(p,width:8in,height:9in){}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.value_count == 2);
    for (size_t i = 0; i < d.view.value_count; ++i)
    {
        CHECK(d.view.values[i].kind == LITRYN_PUBLISHING_VALUE_STRING);
    }
    doc_close(&d);
    puts("PASS an empty string is a shared value as any string is");
    return true;
}

/* Every refusal is located at the bytes that own the problem and says why. */
static bool refusals_are_located(void)
{
    const struct
    {
        const char *source, *at;
        litryn_publishing_outcome outcome;
        litryn_publishing_hint hint;
    } cases[] = {
        {BODY("nowhere"), "nowhere", LITRYN_PUBLISHING_REFERENCE,
         LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN},
        {BODY("1in + nowhere"), "nowhere", LITRYN_PUBLISHING_REFERENCE,
         LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN},
        {"\\let(a:b + 1in)\n\\let(b:a * 2)\n", "a:b", LITRYN_PUBLISHING_CYCLE,
         LITRYN_PUBLISHING_HINT_VALUE_CYCLE},
        {"\\let(a:a)\n", "a:a", LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_VALUE_CYCLE},
        /* Strings, records and lists are values (LANGUAGE §3), but no number. */
        {"\\let(a:\"text\")\n" BODY("a"), "a,y:", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_VALUE_KIND},
        {"\\let(a:[1in, 2in])\n" BODY("a"), "a,y:", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_VALUE_KIND},
        {"\\let(a:(w:1in))\n" BODY("a.h"), "a.h,y:", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_VALUE_FIELD},
        {"\\let(a:1in)\n" BODY("a.w"), "a.w,y:", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_VALUE_FIELD},
        /* A field reading itself is a cycle at its record, not a recursion without end. */
        {"\\let(a:(w:a.w))\n" BODY("a.w"), "a:(w", LITRYN_PUBLISHING_CYCLE,
         LITRYN_PUBLISHING_HINT_VALUE_CYCLE},
        {"\\let(a:1in)\n\\let(b:a + 1)\n", "a + 1", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_VALUE_TYPE},
        {"\\let(a:4096in)\n\\let(b:a * 2)\n", "a * 2", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW},
        {"\\let(a:4096in)\n" BODY("a * 2"), "a * 2", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW},
        {"\\let(a:1in)\n" BODY("a + 1"), "a + 1", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_TYPE},
        {"\\let(a:1em)\n" BODY("a"), "a,y:", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_CONTEXT},
        {"\\let(a:50%)\n" BODY("a"), "a,y:", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_CONTEXT},
        {"\\let(a:2)\n" BODY("a"), "a,y:", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_KIND},
        /* A frame's x may be negative; its width may not. */
        {"\\let(a:0in - 1in)\n\\story(s,through:[f]){x}\n"
         "\\page(p,width:8in,height:9in){\\frame(f,x:a,y:1in,width:a,height:2in)}\n",
         "a,height", LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_VALUE_KIND},
        {"\\let(a:1in, a:2in)\n", "a:2in", LITRYN_PUBLISHING_DUPLICATE,
         LITRYN_PUBLISHING_HINT_DECLARATION_NAME},
        {"\\let(a:1in)\n\\let(a:2in)\n", "a:2in", LITRYN_PUBLISHING_DUPLICATE,
         LITRYN_PUBLISHING_HINT_DECLARATION_NAME},
        /* \\lua{} is the root's helpers: in a field it is located, never run (in story text,
         * content assembly locates it: litryn.library_commands). */
        {BODY("\\lua{return 1}"), "\\lua{return 1}", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_NESTED_LUA},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        doc d;
        CHECK(doc_open(&d, cases[i].source));
        const char *found = strstr(cases[i].source, cases[i].at);
        CHECK(found);
        if (d.report.outcome != cases[i].outcome || d.report.hint != cases[i].hint ||
            d.report.origin.start != (size_t)(found - cases[i].source))
        {
            fprintf(stderr, "case %zu: outcome %d hint %d at %zu\n", i, (int)d.report.outcome,
                    (int)d.report.hint, d.report.origin.start);
            return false;
        }
        CHECK(litryn_publishing_hint_message(cases[i].hint));
        doc_close(&d);
    }
    puts("PASS unknown names, cycles, kinds, overflow, missing context and misplaced Lua are "
         "located "
         "refusals");
    return true;
}

#define GUTTER "\\command(gutter, inputs: (n: 1, w: 4.5mm), subject: n, value: n * w)\n"

/* A value function's call in a field is computed natively and read as a relationship; one that
 * cannot give a value is refused at the call. */
static bool value_functions(void)
{
    doc d;
    CHECK(doc_open(&d, GUTTER "\\let(margin: 1in)\n" BODY("\\gutter(2)")));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    /* 2 * 4.5mm = 9mm = 45/127in, exactly. */
    CHECK(same_inches(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X], 45,
        127));
    CHECK(d.view.value_binding_count == 1 && d.view.value_bindings[0].first_value == SIZE_MAX);
    CHECK(litryn_publishing_reads_value(
        d.report.result,
        litryn_publishing_frame_at(d.view.order, 0).definition->origins[LITRYN_PUBLISHING_X]));
    char bytes[4096];
    litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS] = {0};
    lengths[LITRYN_PUBLISHING_X] = inches_of(2, 1);
    litryn_publishing_geometry_plan plan;
    CHECK(litryn_publishing_frame_geometry(d.report.result, d.source, ID, d.revision, "f",
                                           1u << LITRYN_PUBLISHING_X, lengths, bytes, sizeof(bytes),
                                           &plan, LITRYN_FORM_EXACT) == LITRYN_ERROR_RELATIONSHIP);
    doc_close(&d);
    /* A call is an operand of arithmetic, in a field and in a shared value: 9mm + 1mm. */
    CHECK(doc_open(&d, GUTTER BODY("\\gutter(2) + 1mm")));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              50, 127));
    doc_close(&d);
    CHECK(doc_open(&d, GUTTER "\\let(wide: \\gutter(2) + 1mm)\n" BODY("wide / 2")));
    if (d.report.outcome != LITRYN_PUBLISHING_READY)
        fprintf(stderr, "let call: outcome %d hint %d\n", d.report.outcome, d.report.hint);
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              25, 127));
    doc_close(&d);
    /* An argument may read a shared value or another call: 3 * 4.5mm, and 4.5 * 4.5mm. */
    CHECK(doc_open(&d, GUTTER "\\let(cols: 3)\n" BODY("\\gutter(cols)")));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              135, 254));
    doc_close(&d);
    CHECK(doc_open(&d, GUTTER BODY("\\gutter(\\gutter(1) / 1mm)")));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              405, 508));
    doc_close(&d);
    /* Calls nest in arguments with no limit of the language (LANGUAGE "Limits"): nine and
     * fourteen deep are read; deeper, the source's nesting meets the parser's bound, a syntax
     * error at the bracket that goes past. */
    for (unsigned depth = 9; depth <= 15; ++depth)
    {
        char field[1024] = {0}, source[2048];
        for (unsigned i = 0; i < depth; ++i)
            strcat(field, "\\gutter(");
        strcat(field, "1)");
        for (unsigned i = 1; i < depth; ++i)
            strcat(field, " / 1mm)");
        snprintf(source, sizeof(source),
                 "%s\\story(s,through:[f]){x}\n"
                 "\\page(p,width:8in,height:9in){\\frame(f,x:%s,y:1in,width:2in,height:2in)}\n",
                 "\\command(gutter, inputs: (n: 1), subject: n, value: n * 1mm)\n", field);
        CHECK(doc_open(&d, source));
        if (depth < 15)
            CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
                  same_inches(litryn_publishing_frame_at(d.view.order, 0)
                                  .definition->lengths[LITRYN_PUBLISHING_X],
                              5, 127));
        else
            CHECK(d.report.outcome != LITRYN_PUBLISHING_READY);
        doc_close(&d);
    }
    /* Named arguments override the defaults. */
    CHECK(doc_open(&d, GUTTER BODY("\\gutter(n: 3, w: 1in)")));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              3, 1));
    doc_close(&d);

    const struct
    {
        const char *source, *at;
        litryn_publishing_outcome outcome;
        litryn_publishing_hint hint;
    } cases[] = {
        {BODY("\\missing(2)"), "\\missing", LITRYN_PUBLISHING_REFERENCE,
         LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN},
        {"\\command(script){ return doc.text('x') }\n" BODY("\\script"), "\\script,",
         LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_COMMAND_KIND},
        {GUTTER BODY("\\gutter(\"x\")"), "\\gutter(\"", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_COMMAND_CALL},
        {GUTTER BODY("\\gutter(3, m: 1in)"), "m: 1in", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {GUTTER BODY("\\house.gutter(2)"), "\\house", LITRYN_PUBLISHING_REFERENCE,
         LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN},
        {GUTTER BODY("\\gutter(nowhere)"), "nowhere", LITRYN_PUBLISHING_REFERENCE,
         LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(doc_open(&d, cases[i].source));
        const char *found = strstr(cases[i].source, cases[i].at);
        CHECK(found);
        if (d.report.outcome != cases[i].outcome || d.report.hint != cases[i].hint ||
            d.report.origin.start != (size_t)(found - cases[i].source))
        {
            fprintf(stderr, "call case %zu: outcome %d hint %d at %zu\n", i, (int)d.report.outcome,
                    (int)d.report.hint, d.report.origin.start);
            return false;
        }
        CHECK(litryn_publishing_hint_message(cases[i].hint) != NULL);
        doc_close(&d);
    }
    puts("PASS value functions in fields: exact, read as relationships, refused at the call");
    return true;
}

/* No value ceiling (DEVELOPMENT "No artificial limits"): 300 values admit, and a 300-link chain
 * resolves without recursing. */
enum
{
    MANY_VALUES = 300
};

static bool bounded(void)
{
    char *text = malloc(64 * 1024);
    CHECK(text);
    size_t used = 0;
    for (size_t i = 0; i < MANY_VALUES; ++i)
    {
        used += (size_t)snprintf(text + used, 64 * 1024 - used, "\\let(v%zu:1)\n", i);
    }
    doc d = {0};
    litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_source_create(a, text, used, &d.source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d.tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d.syntax) == LITRYN_OK);
    d.revision = litryn_source_revision(d.source);
    CHECK(litryn_token_stream_lex(d.tokens, d.source, d.revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d.syntax, d.source, d.tokens, d.revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, d.source, d.syntax, ID, &d.authored) == LITRYN_OK);
    CHECK(litryn_publishing_build_libraries(a, d.source, ID, d.authored, NULL, NULL, &d.report) ==
              LITRYN_OK &&
          d.report.outcome == LITRYN_PUBLISHING_READY);
    doc_close(&d);
    /* A long chain resolves, each link through the one before it. */
    used = 0;
    used += (size_t)snprintf(text + used, 64 * 1024 - used, "\\let(v0:1in)\n");
    for (size_t i = 1; i < MANY_VALUES; ++i)
    {
        used += (size_t)snprintf(text + used, 64 * 1024 - used, "\\let(v%zu:v%zu)\n", i, i - 1);
    }
    CHECK(doc_open(&d, text));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(same_inches(d.view.values[MANY_VALUES - 1].value.as.length, 1, 1));
    doc_close(&d);
    free(text);
    puts("PASS 300 values, and a 300-link chain resolves");
    return true;
}

static const char related[] =
    "\\let(margin:1in)\n"
    "\\let(lead:18pt)\n"
    "\\style(body,leading:lead)\n"
    "\\story(s,through:[f]){x}\n"
    "\\paginate(b,margin:(left:margin)){y}\n"
    "\\page(p,width:8in,height:9in){\n"
    "\\frame(f,x:margin,y:1in,width:2in,height:2in)\n"
    "\\rectangle(x:margin,y:1in,width:1in,height:1in,fill:(r:1,g:2,b:3))\n"
    "\\image(\"r.png\",x:margin,y:1in,width:1in)\n"
    "\\group(x:margin,y:0in){\\rectangle(x:0in,y:0in,width:1in,"
    "height:1in,fill:(r:1,g:2,b:3))}\n"
    "\\line(x:1in,y:1in,to:(x:margin - 1in,y:1in))\n"
    "}\n";

/* A drag or an inspector edit refuses at a field reading a value; a field that does not goes on. */
static bool planners_keep_relationships(void)
{
    doc d;
    CHECK(doc_open(&d, related));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing *g = d.report.result;
    char bytes[8192];

    litryn_quantity_length frame_values[LITRYN_PUBLISHING_FRAME_LENGTHS] = {0};
    frame_values[LITRYN_PUBLISHING_X] = inches_of(2, 1);
    frame_values[LITRYN_PUBLISHING_Y] = inches_of(2, 1);
    litryn_publishing_geometry_plan geometry;
    CHECK(litryn_publishing_frame_geometry(
              g, d.source, ID, d.revision, "f", 1u << LITRYN_PUBLISHING_X, frame_values, bytes,
              sizeof(bytes), &geometry, LITRYN_FORM_EXACT) == LITRYN_ERROR_RELATIONSHIP);
    CHECK(litryn_publishing_frame_geometry(
              g, d.source, ID, d.revision, "f", 1u << LITRYN_PUBLISHING_Y, frame_values, bytes,
              sizeof(bytes), &geometry, LITRYN_FORM_EXACT) == LITRYN_OK);
    /* Asking for the value it already has is not an overwrite. */
    frame_values[LITRYN_PUBLISHING_X] = inches_of(1, 1);
    CHECK(litryn_publishing_frame_geometry(
              g, d.source, ID, d.revision, "f",
              (1u << LITRYN_PUBLISHING_X) | (1u << LITRYN_PUBLISHING_Y), frame_values, bytes,
              sizeof(bytes), &geometry, LITRYN_FORM_EXACT) == LITRYN_OK);
    CHECK(geometry.count == 1);

    litryn_source_edit edit;
    CHECK(litryn_publishing_sequence_set(g, d.source, ID, d.revision, "b", 5, inches_of(2, 1), 0,
                                         bytes, sizeof(bytes), &edit) == LITRYN_ERROR_RELATIONSHIP);
    CHECK(litryn_publishing_sequence_set(g, d.source, ID, d.revision, "b", 2, inches_of(2, 1), 0,
                                         bytes, sizeof(bytes), &edit) == LITRYN_OK);

    litryn_publishing_style_plan style;
    CHECK(litryn_publishing_style_paragraph(
              g, d.source, ID, d.revision, "body", LITRYN_PUBLISHING_LEADING, false,
              inches_of(1, 3), 0, bytes, sizeof(bytes), &style) == LITRYN_ERROR_RELATIONSHIP);

    /* A move in Layers states the reason, for each thing that moves by a field it reads: the
     * shapes, the image and the group have no id, so they are `#N`. A line's `to:` reads the
     * margin here, but it is in the line's own coordinates (LANGUAGE §12): moving the line
     * changes only its x and y, which read nothing, so it moves. */
    char image[24] = {0}, group[24] = {0}, rectangle[24] = {0}, line[24] = {0};
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        const litryn_publishing_node *n = &d.view.nodes[i];
        if (n->kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
            snprintf(image, sizeof(image), "#%zu", i);
        }
        if (n->kind == LITRYN_PUBLISHING_NODE_GROUP)
        {
            snprintf(group, sizeof(group), "#%zu", i);
        }
        if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC && !rectangle[0])
        {
            snprintf(rectangle, sizeof(rectangle), "#%zu", i);
        }
        if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC &&
            d.view.graphics[n->object].kind == LITRYN_PUBLISHING_LINE)
        {
            snprintf(line, sizeof(line), "#%zu", i);
        }
    }
    CHECK(image[0] && group[0] && rectangle[0] && line[0]);
    const char *const moved[] = {"f", rectangle, image, group, line};
    for (size_t i = 0; i < 5; ++i)
    {
        const bool movable = moved[i] == line;
        const char *const id = moved[i];
        const litryn_publishing_tree_request request = {.action = LITRYN_PUBLISHING_TREE_TRANSLATE,
                                                        .ids = &id,
                                                        .count = 1,
                                                        .dx = inches_of(1, 4),
                                                        .dy = inches_of(1, 4)};
        litryn_publishing_arrange_plan plan = {0};
        litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
        const litryn_result r = litryn_publishing_tree_action(
            litryn_allocator_system(), g, d.source, ID, d.revision, &request, &plan, &refusal);
        if (movable)
        {
            /* Its x and y only, each replaced in place; `to:` is not touched. */
            CHECK(r == LITRYN_OK && refusal == LITRYN_PUBLISHING_TREE_ACCEPTED &&
                  plan.edits.length == 2);
            const litryn_source_edit *edits = plan.edits.data;
            const char *to = strstr(related, "to:(x:margin - 1in");
            CHECK(to);
            for (size_t k = 0; k < plan.edits.length; ++k)
            {
                CHECK(edits[k].start + edits[k].delete_length < (size_t)(to - related));
                CHECK(edits[k].insert_length == 6 && !memcmp(edits[k].insert, "1.25in", 6));
            }
            litryn_publishing_arrange_plan_destroy(&plan);
            continue;
        }
        CHECK(r == LITRYN_ERROR_INVALID_ARGUMENT);
        if (refusal != LITRYN_PUBLISHING_TREE_RELATIONSHIP)
        {
            fprintf(stderr, "%s: refusal %d\n", moved[i], (int)refusal);
            return false;
        }
        litryn_publishing_arrange_plan_destroy(&plan);
    }
    doc_close(&d);
    puts("PASS a drag, a panel and an inspector each refuse to overwrite a field reading a value");
    return true;
}

/* Applies one edit to the source and reports the graph that results. */
static bool applied(doc *d, const litryn_source_edit *edit, const char *expected)
{
    const size_t length = litryn_source_length(d->source);
    char *text = malloc(length + edit->insert_length + 1);
    CHECK(text);
    CHECK(litryn_source_copy(d->source, d->revision, 0, edit->start, text) == LITRYN_OK);
    memcpy(text + edit->start, edit->insert, edit->insert_length);
    CHECK(litryn_source_copy(d->source, d->revision, edit->start + edit->delete_length,
                             length - edit->start - edit->delete_length,
                             text + edit->start + edit->insert_length) == LITRYN_OK);
    const size_t produced = length - edit->delete_length + edit->insert_length;
    text[produced] = 0;
    const bool same = strstr(text, expected) != NULL;
    if (!same)
    {
        fprintf(stderr, "source:\n%s\nexpected to contain: %s\n", text, expected);
    }
    doc_close(d);
    CHECK(doc_open(d, text));
    free(text);
    return same;
}

/* The author's two choices: change the shared definition, or fix this field. */
static bool choices(void)
{
    doc d;
    char bytes[1024];
    litryn_source_edit edit;
    CHECK(doc_open(&d, "\\let(margin:1in)\n"
                       "\\story(s,through:[f]){x}\n"
                       "\\story(o,through:[g]){y}\n"
                       "\\page(p,width:8in,height:9in){\n"
                       "\\frame(f,x:margin,y:margin / 2,width:2in,height:2in)\n"
                       "\\frame(g,x:margin,y:1in,width:2in,height:2in)\n"
                       "}\n"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);

    /* The definition: every user follows, and the literal fields stay as they were. */
    CHECK(litryn_publishing_value_set(d.report.result, d.source, ID, d.revision, "margin", "1.5in",
                                      5, bytes, sizeof(bytes), &edit) == LITRYN_OK);
    CHECK(applied(&d, &edit, "\\let(margin:1.5in)"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(same_inches(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X], 3,
        2));
    CHECK(same_inches(
        litryn_publishing_frame_at(d.view.order, 1).definition->lengths[LITRYN_PUBLISHING_X], 3,
        2));
    CHECK(same_inches(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_Y], 3,
        4));

    /* A new shared value is one declaration; nothing reads it yet. */
    CHECK(litryn_publishing_value_set(d.report.result, d.source, ID, d.revision, "gutter",
                                      "margin / 3", 10, bytes, sizeof(bytes), &edit) == LITRYN_OK);
    CHECK(applied(&d, &edit, "\\let(gutter: margin / 3)"));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.value_count == 2);

    /* An expression has no length ceiling (DEVELOPMENT "No artificial limits"): 300 terms, past the
     * former 512 bytes. */
    {
        char longer[300 * 9 + 1];
        size_t n = 0;
        for (int i = 0; i < 300; ++i)
        {
            n += (size_t)snprintf(longer + n, sizeof(longer) - n, "%smargin", i ? " + " : "");
        }
        static char wide[sizeof(longer) + 256];
        CHECK(litryn_publishing_value_set(d.report.result, d.source, ID, d.revision, "spread",
                                          longer, n, wide, sizeof(wide), &edit) == LITRYN_OK);
        CHECK(edit.insert_length > 512 && edit.insert_length < sizeof(wide));
    }

    /* A local override: the exact value it has now, at that one field. The other stays bound. */
    const litryn_publishing_frame first = *litryn_publishing_frame_at(d.view.order, 0).definition;
    CHECK(litryn_publishing_reads_value(d.report.result, first.origins[LITRYN_PUBLISHING_X]));
    CHECK(litryn_publishing_value_fix(d.report.result, d.source, ID, d.revision,
                                      first.origins[LITRYN_PUBLISHING_X].start, bytes,
                                      sizeof(bytes), &edit) == LITRYN_OK);
    CHECK(applied(&d, &edit, "\\frame(f,x:1.5in,y:margin / 2"));
    CHECK(same_inches(
        litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X], 3,
        2));
    CHECK(!litryn_publishing_reads_value(
        d.report.result,
        litryn_publishing_frame_at(d.view.order, 0).definition->origins[LITRYN_PUBLISHING_X]));
    CHECK(litryn_publishing_reads_value(
        d.report.result,
        litryn_publishing_frame_at(d.view.order, 1).definition->origins[LITRYN_PUBLISHING_X]));
    /* Now the field is an ordinary literal, and an ordinary edit works. */
    litryn_quantity_length frame_values[LITRYN_PUBLISHING_FRAME_LENGTHS] = {0};
    frame_values[LITRYN_PUBLISHING_X] = inches_of(2, 1);
    litryn_publishing_geometry_plan geometry;
    CHECK(litryn_publishing_frame_geometry(
              d.report.result, d.source, ID, d.revision, "f", 1u << LITRYN_PUBLISHING_X,
              frame_values, bytes, sizeof(bytes), &geometry, LITRYN_FORM_EXACT) == LITRYN_OK);

    /* Fixing a field that holds no relationship, and a library's definition, refuse. */
    CHECK(litryn_publishing_value_fix(d.report.result, d.source, ID, d.revision,
                                      litryn_publishing_frame_at(d.view.order, 0)
                                          .definition->origins[LITRYN_PUBLISHING_WIDTH]
                                          .start,
                                      bytes, sizeof(bytes),
                                      &edit) == LITRYN_ERROR_INVALID_ARGUMENT);
    doc_close(&d);
    puts("PASS change the definition and fix one field are separate, exact source writes");
    return true;
}

#define PLACED(file) "\\page(p,width:4in,height:4in){\\image(" file ",x:0in,y:0in,width:1in)}\n"
/* The digest of r.png's bytes, an 8 by 6 header. */
#define X_DIGEST "685f859a5ad2fc0616c32a210731bd88910ce8629836e8f7206fa1473897164e"

/* An image names its file, `\image("r.png")`: located by the project's path rule, optionally
 * pinned, each refusal located at the image that names it. */
static bool image_files(void)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    supply_png(bank, "r.png", 8, 6);
    supply_png(bank, "s.png", 6, 8);

    const struct
    {
        const char *source;
        litryn_publishing_outcome outcome;
        litryn_publishing_hint hint;
        litryn_publishing_dependency_kind dependency;
    } cases[] = {
        {PLACED("\"../r.png\""), LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_IMAGE_PATH,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {PLACED("\"/r.png\""), LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_IMAGE_PATH,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {PLACED("\"r.gif\""), LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_IMAGE_PATH,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {PLACED("\"a\\\\r.png\""), LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_IMAGE_PATH,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {PLACED("\"none.png\""), LITRYN_PUBLISHING_DEPENDENCY, LITRYN_PUBLISHING_HINT_FILE_MISSING,
         LITRYN_PUBLISHING_DEPENDENCY_MISSING},
        {PLACED("\"s.png\",sha256:\"" X_DIGEST "\""), LITRYN_PUBLISHING_DEPENDENCY,
         LITRYN_PUBLISHING_HINT_FILE_PIN, LITRYN_PUBLISHING_DEPENDENCY_PIN},
        /* A figure's picture is located the same way, at the picture. */
        {"\\paginate(s){\\figure{\\group(width:1in,height:1in){\\image(\"none.png\")}}}\n",
         LITRYN_PUBLISHING_DEPENDENCY, LITRYN_PUBLISHING_HINT_FILE_MISSING,
         LITRYN_PUBLISHING_DEPENDENCY_MISSING},
        {"\\paginate(s){\\figure{\\group(width:1in,height:1in){\\image(\"r.png\",sha256:\"" X_DIGEST
         "0\")}}\n\n\\figure{\\group(width:1in,height:1in){\\image(\"s.png\",sha256:\"" X_DIGEST
         "\")}}}\n",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PIN_FORM,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        doc d;
        CHECK(doc_open_bank(&d, cases[i].source, bank));
        /* A digest that is not one is located at the digest. */
        const char *at = cases[i].hint == LITRYN_PUBLISHING_HINT_PIN_FORM
                             ? strstr(cases[i].source, "sha256:") + strlen("sha256:")
                             : strstr(cases[i].source, "\\image");
        const size_t expected = (size_t)(at - cases[i].source);
        if (d.report.outcome != cases[i].outcome || d.report.hint != cases[i].hint ||
            d.report.origin.start != expected || d.report.dependency.kind != cases[i].dependency ||
            (cases[i].dependency && !d.report.dependency.asset))
        {
            fprintf(stderr, "case %zu: outcome %d hint %d at %zu\n", i, (int)d.report.outcome,
                    (int)d.report.hint, d.report.origin.start);
            return false;
        }
        CHECK(litryn_publishing_hint_message(cases[i].hint));
        doc_close(&d);
    }

    /* Two images naming one file share its row; a pin of its bytes is admitted. */
    doc d;
    CHECK(doc_open_bank(&d,
                        "\\page(p,width:4in,height:4in){\\image(\"r.png\",x:0in,y:0in,"
                        "width:1in)\n\\image(\"r.png\",sha256:\"" X_DIGEST "\",x:1in,y:0in,"
                        "width:1in)\n\\image(\"s.png\",x:2in,y:0in,width:1in)}\n"
                        "\\paginate(s){\\figure{\\group(width:1in,height:1in){"
                        "\\image(\"r.png\")}}}\n",
                        bank));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    CHECK(d.view.resource_count == 2 && !strcmp(d.view.resources[0].path, "r.png") &&
          d.view.resources[0].pinned && !strcmp(d.view.resources[1].path, "s.png") &&
          !d.view.resources[1].pinned);
    CHECK(d.view.image_count == 3 &&
          !memcmp(d.view.images[0].digest, d.view.images[1].digest, 32) &&
          !memcmp(d.view.images[0].digest, d.view.resources[0].digest, 32) &&
          memcmp(d.view.images[2].digest, d.view.images[0].digest, 32) &&
          !d.view.images[0].pinned && d.view.images[1].pinned);
    doc_close(&d);

    /* One file pinned to two digests refuses at the second image, the one differing first. */
    const char *twice = "\\page(p,width:4in,height:4in){\\image(\"r.png\",sha256:\"" X_DIGEST
                        "\",x:0in,y:0in,width:1in)\n\\image(\"r.png\",sha256:\""
                        "a2c4a8aaa0c0c84d16d9b5a0d8e3af2c3eea4ec4d2b7b10f2b1f0e3f8e6a3c11\","
                        "x:1in,y:0in,width:1in)}\n";
    CHECK(doc_open_bank(&d, twice, bank));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_DEPENDENCY &&
          d.report.hint == LITRYN_PUBLISHING_HINT_FILE_PIN &&
          d.report.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_PIN &&
          d.report.origin.start ==
              (size_t)(strstr(twice, "\\image(\"r.png\",sha256:\"a2") - twice));
    doc_close(&d);

    /* There is no digest-only image: an image names its file, at the image. */
    const char *bare = PLACED("sha256:\"" X_DIGEST "\"");
    CHECK(doc_open_bank(&d, bare, bank));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_UNSUPPORTED &&
          d.report.hint == LITRYN_PUBLISHING_HINT_IMAGE_FILE &&
          d.report.origin.start == (size_t)(strstr(bare, "\\image") - bare) &&
          litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_IMAGE_FILE));
    doc_close(&d);
    litryn_library_bank_destroy(bank);
    puts("PASS an image names its file: located, optionally pinned, shared by path");
    return true;
}

/* `\resource` is no command, and `resource:` no option of an image: each is refused exactly as
 * any unknown name is. */
static bool resource_is_unknown(void)
{
    const char *const pairs[][2] = {
        {"\\resource(id:r,path:\"r.png\")\n", "\\nonesuch(id:r,path:\"r.png\")\n"},
        {PLACED("\"r.png\",resource:r"), PLACED("\"r.png\",nonesuch:r")},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        doc removed;
        doc unknown;
        CHECK(doc_open(&removed, pairs[i][0]));
        CHECK(doc_open(&unknown, pairs[i][1]));
        CHECK(removed.report.outcome != LITRYN_PUBLISHING_READY);
        CHECK(removed.report.outcome == unknown.report.outcome &&
              removed.report.hint == unknown.report.hint &&
              removed.report.origin.start == unknown.report.origin.start &&
              removed.report.origin.length == unknown.report.origin.length);
        doc_close(&removed);
        doc_close(&unknown);
    }
    puts("PASS \\resource and an image's resource: are unknown names");
    return true;
}

/* A document built with a table of Lua-valued calls' values, as a host builds it. */
static bool doc_open_values(doc *d, const char *text, litryn_publishing_lua_values *values)
{
    CHECK(doc_read(d, text));
    CHECK(litryn_publishing_build_values(litryn_allocator_system(), d->source, ID, d->authored,
                                         NULL, NULL, NULL, values, NULL, NULL,
                                         &d->report) == LITRYN_OK);
    graph_first_problem(&d->report);
    if (d->report.result)
    {
        CHECK(litryn_publishing_get(d->report.result, &d->view) == LITRYN_OK);
    }
    return true;
}

static bool refused_at(const doc *d, const char *text, const char *at, litryn_publishing_hint hint)
{
    const char *found = strstr(text, at);
    if (!found || d->report.hint != hint || d->report.origin.start != (size_t)(found - text))
    {
        fprintf(stderr, "refused %d hint %d at %zu; expected hint %d at %s\n",
                (int)d->report.outcome, (int)d->report.hint, d->report.origin.start, (int)hint, at);
    }
    CHECK(found && d->report.outcome == LITRYN_PUBLISHING_UNSUPPORTED && d->report.hint == hint &&
          d->report.origin.start == (size_t)(found - text));
    return true;
}

/* A `returns: visual` call (LANGUAGE §9) is a miss marked visual, answered with its visual's
 * source spelling, which the build reads where the call stands: every row it adds is generated and
 * located at the call. A spelling the readers refuse is refused at the call; every allocation of
 * the build failing in turn fails it cleanly, leaking nothing, and the last attempt builds it. */
static bool lua_visuals(void)
{
    const litryn_allocator a = litryn_allocator_system();
    static const char text[] = "\\command(drawn, returns: visual){ return 1 }\n"
                               "\\page(p,width:4in,height:4in){\n  \\drawn()\n}\n";
    const size_t call = (size_t)(strstr(text, "\\drawn()") - text);
    litryn_publishing_lua_values *values = NULL;
    CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
    doc d;
    CHECK(doc_open_values(&d, text, values));
    CHECK(refused_at(&d, text, "\\drawn()", LITRYN_PUBLISHING_HINT_LUA_TRUST));
    litryn_publishing_lua_miss miss;
    CHECK(litryn_publishing_lua_values_misses(values) == 1 &&
          litryn_publishing_lua_values_miss(values, 0, &miss) == LITRYN_OK && miss.visual &&
          !strcmp(miss.command, "drawn") && miss.origin.start == call);
    doc_close(&d);
    static const char drawn[] = "\\group{\\rectangle(x: 1mm, y: 1mm, width: 2mm, height: 2mm, "
                                "fill: (r: 1, g: 2, b: 3)) \\ellipse(x: 4mm, y: 1mm, width: 2mm, "
                                "height: 2mm)}";
    CHECK(litryn_publishing_lua_values_draw(values, 0, LITRYN_PUBLISHING_LUA_VALUE,
                                            (const unsigned char *)drawn,
                                            sizeof(drawn) - 1) == LITRYN_OK);
    CHECK(doc_open_values(&d, text, values));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY && d.view.node_count == 4 &&
          d.view.graphic_count == 2);
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        CHECK(d.view.nodes[i].generated);
    }
    for (size_t i = 0; i < d.view.graphic_count; ++i)
    {
        CHECK(d.view.graphics[i].whole.start == call &&
              d.view.graphics[i].whole.length == strlen("\\drawn()"));
    }

    /* Each allocation of the build failing in turn. */
    size_t failure = 1;
    for (;; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report report = {0};
        const litryn_result r =
            litryn_publishing_build_values(test_allocator_make(&memory), d.source, ID, d.authored,
                                           NULL, NULL, NULL, values, NULL, NULL, &report);
        const bool built = r == LITRYN_OK && report.outcome == LITRYN_PUBLISHING_READY;
        if (built)
        {
            litryn_publishing_view view;
            CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK &&
                  view.node_count == 4 && view.graphic_count == 2);
        }
        litryn_publishing_report_destroy(&report);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (memory.attempts < failure)
        {
            CHECK(built); /* No attempt failed: the complete build. */
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY); /* Never a refusal, nor a partial graph. */
    }
    doc_close(&d);
    litryn_publishing_lua_values_destroy(values);

    /* A spelling the readers refuse (no width) is refused at the call. */
    CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
    CHECK(doc_open_values(&d, text, values));
    doc_close(&d);
    static const char partial[] = "\\rectangle(x: 1mm, y: 1mm, height: 2mm)";
    CHECK(litryn_publishing_lua_values_draw(values, 0, LITRYN_PUBLISHING_LUA_VALUE,
                                            (const unsigned char *)partial,
                                            sizeof(partial) - 1) == LITRYN_OK);
    CHECK(doc_open_values(&d, text, values));
    CHECK(d.report.outcome != LITRYN_PUBLISHING_READY && d.report.origin.start == call);
    doc_close(&d);
    litryn_publishing_lua_values_destroy(values);
    printf("PASS a Lua-drawn visual reads its spelling at the call, generated, and survives each "
           "of %zu allocation failures\n",
           failure - 1);
    return true;
}

#define WIDTH \
    "\\command(column-width, inputs: (count: 2), subject: count, returns: length){ (180 - " \
    "(count - 1) * 5) / count * mm }\n"

/* Lua-valued calls in options (LANGUAGE §9): the build runs no Lua, reads each call's value
 * from its caller's table by the exact bound call, and reports every call without one; with no
 * table, or with misses, the graph is refused where the first call stands. No Lua runs here: the
 * answers are this test's. */
static bool lua_valued_options(void)
{
    const litryn_allocator a = litryn_allocator_system();
    doc d;
    const char *one = WIDTH BODY("\\column-width(3)");
    CHECK(doc_open(&d, one));
    CHECK(refused_at(&d, one, "\\column-width(3)", LITRYN_PUBLISHING_HINT_LUA_TRUST));
    doc_close(&d);

    litryn_publishing_lua_values *values = NULL;
    CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
    CHECK(doc_open_values(&d, one, values));
    CHECK(refused_at(&d, one, "\\column-width(3)", LITRYN_PUBLISHING_HINT_LUA_TRUST));
    CHECK(litryn_publishing_lua_values_misses(values) == 1 &&
          litryn_publishing_lua_values_count(values) == 0);
    litryn_publishing_lua_miss miss;
    CHECK(litryn_publishing_lua_values_miss(values, 0, &miss) == LITRYN_OK);
    CHECK(!strcmp(miss.command, "column-width") && !miss.library[0] && !miss.module &&
          miss.kind == LITRYN_QUANTITY_LENGTH && !miss.integer &&
          miss.origin.start == (size_t)(strstr(one, "\\column-width(3)") - one));
    litryn_command_field field;
    litryn_command_input input;
    CHECK(litryn_command_binding_count(miss.bound) == 1 &&
          litryn_command_binding_input(miss.bound, 0, &field, &input) == LITRYN_OK &&
          input.value.as.quantity.as.scalar.numerator == 3);
    const litryn_quantity two_inches = {.kind = LITRYN_QUANTITY_LENGTH,
                                        .as.length = inches_of(2, 1)};
    CHECK(litryn_publishing_lua_values_answer(values, 0, LITRYN_PUBLISHING_LUA_VALUE, two_inches) ==
          LITRYN_OK);
    CHECK(litryn_publishing_lua_values_misses(values) == 0 &&
          litryn_publishing_lua_values_count(values) == 1);
    doc_close(&d);
    CHECK(doc_open_values(&d, one, values));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              2, 1));
    CHECK(litryn_publishing_lua_values_misses(values) == 0);
    doc_close(&d);
    /* Another argument is another call; the same call twice is one. */
    const char *three = WIDTH "\\let(w: \\column-width(3))\n"
                              "\\story(s,through:[f]){x}\n"
                              "\\page(p,width:8in,height:9in){\\frame(f,x:\\column-width(2),"
                              "y:\\column-width(3),width:w,height:2in)}\n";
    CHECK(doc_open_values(&d, three, values));
    CHECK(litryn_publishing_lua_values_misses(values) == 1);
    CHECK(litryn_publishing_lua_values_miss(values, 0, &miss) == LITRYN_OK &&
          litryn_command_binding_input(miss.bound, 0, &field, &input) == LITRYN_OK &&
          input.value.as.quantity.as.scalar.numerator == 2);
    const litryn_quantity one_inch = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = inches_of(1, 1)};
    CHECK(litryn_publishing_lua_values_answer(values, 0, LITRYN_PUBLISHING_LUA_VALUE, one_inch) ==
          LITRYN_OK);
    doc_close(&d);
    CHECK(doc_open_values(&d, three, values));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_X],
              1, 1) &&
          same_inches(
              litryn_publishing_frame_at(d.view.order, 0).definition->lengths[LITRYN_PUBLISHING_Y],
              2, 1) &&
          same_inches(litryn_publishing_frame_at(d.view.order, 0)
                          .definition->lengths[LITRYN_PUBLISHING_WIDTH],
                      2, 1));
    doc_close(&d);
    litryn_publishing_lua_values_destroy(values);

    /* Every call one build meets is a miss, past the stand-in of the first. */
    CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
    const char *both = WIDTH "\\story(s,through:[f]){x}\n"
                             "\\page(p,width:\\column-width(1),height:9in){\\frame(f,x:1in,"
                             "y:1in,width:\\column-width(4),height:2in)}\n";
    CHECK(doc_open_values(&d, both, values));
    CHECK(refused_at(&d, both, "\\column-width(1)", LITRYN_PUBLISHING_HINT_LUA_TRUST));
    CHECK(litryn_publishing_lua_values_misses(values) == 2);
    doc_close(&d);
    /* Left without a value, they are met anew where the next build reads them, each once. */
    const char *moved = "\n" WIDTH "\\story(s,through:[f]){x}\n"
                        "\\page(p,width:\\column-width(4),height:9in){\\frame(f,x:1in,"
                        "y:1in,width:\\column-width(1),height:2in)}\n";
    CHECK(doc_open_values(&d, moved, values));
    CHECK(litryn_publishing_lua_values_misses(values) == 2 &&
          litryn_publishing_lua_values_count(values) == 0);
    CHECK(litryn_publishing_lua_values_miss(values, 0, &miss) == LITRYN_OK &&
          miss.origin.start == (size_t)(strstr(moved, "\\column-width(4)") - moved));
    CHECK(litryn_publishing_lua_values_miss(values, 1, &miss) == LITRYN_OK &&
          miss.origin.start == (size_t)(strstr(moved, "\\column-width(1)") - moved));
    doc_close(&d);
    CHECK(doc_open_values(&d, both, values));
    CHECK(litryn_publishing_lua_values_misses(values) == 2);
    doc_close(&d);
    /* A failed call, and one of another kind than declared, refuse where they stand. */
    CHECK(litryn_publishing_lua_values_answer(values, 0, LITRYN_PUBLISHING_LUA_FAILED, one_inch) ==
          LITRYN_OK);
    CHECK(litryn_publishing_lua_values_answer(values, 1, LITRYN_PUBLISHING_LUA_KIND, one_inch) ==
          LITRYN_OK);
    CHECK(doc_open_values(&d, both, values));
    CHECK(refused_at(&d, both, "\\column-width(1)", LITRYN_PUBLISHING_HINT_LUA_FAILED));
    doc_close(&d);
    litryn_publishing_lua_values_destroy(values);
    /* A value of another kind the same: a miss again, whatever was answered after it. */
    static const char inks[] =
        "\\command(ink, inputs: (n: 1), subject: n, returns: color){ return 1 }\n"
        "\\let(a: \\ink(1))\n\\let(b: \\ink(2))\n"
        "\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:a)"
        "\\rectangle(x:2in,y:2in,width:1in,height:1in,fill:b)}\n";
    static const char blue[] = "(r: 0, g: 0, b: 255)";
    CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
    CHECK(doc_open_values(&d, inks, values));
    CHECK(litryn_publishing_lua_values_misses(values) == 2);
    CHECK(litryn_publishing_lua_values_draw(values, 1, LITRYN_PUBLISHING_LUA_VALUE,
                                            (const unsigned char *)blue,
                                            sizeof(blue) - 1) == LITRYN_OK);
    doc_close(&d);
    CHECK(doc_open_values(&d, inks, values));
    CHECK(refused_at(&d, inks, "\\ink(1)", LITRYN_PUBLISHING_HINT_LUA_TRUST));
    CHECK(litryn_publishing_lua_values_misses(values) == 1 &&
          litryn_publishing_lua_values_count(values) == 1);
    doc_close(&d);
    litryn_publishing_lua_values_destroy(values);

    /* Arguments are data computed with no Lua: a name of a value that read a Lua-valued call, em
     * or percent, and an input Lua cannot take from an option, are refused at the argument. */
    const struct
    {
        const char *source, *at;
        litryn_publishing_hint hint;
    } cases[] = {
        {WIDTH "\\let(cols: \\column-width(2) / 1in)\n" BODY("\\column-width(cols)"), "cols)",
         LITRYN_PUBLISHING_HINT_LUA_ARGUMENT},
        {WIDTH "\\let(cols: \\column-width(2) / 1in)\n\\let(more: cols + 1)\n" BODY(
             "\\column-width(more)"),
         "more)", LITRYN_PUBLISHING_HINT_LUA_ARGUMENT},
        {"\\command(half, inputs: (w: 1in), subject: w, returns: length){ w / 2 }\n" BODY(
             "\\half(2em)"),
         "2em", LITRYN_PUBLISHING_HINT_LUA_ARGUMENT},
        {"\\command(tinted, inputs: (c: color), subject: c, returns: length){ 1 * mm }\n" BODY(
             "\\tinted(red)"),
         "\\tinted", LITRYN_PUBLISHING_HINT_LUA_ARGUMENT},
        {"\\command(label, returns: string){ 'x' }\n" BODY("\\label"), "\\label,",
         LITRYN_PUBLISHING_HINT_COMMAND_KIND},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(litryn_publishing_lua_values_create(a, &values) == LITRYN_OK);
        CHECK(doc_open_values(&d, cases[i].source, values));
        /* What the first round lacks is answered, as a host would, before the argument shows. */
        for (size_t n = litryn_publishing_lua_values_misses(values); n; --n)
        {
            CHECK(litryn_publishing_lua_values_answer(values, n - 1, LITRYN_PUBLISHING_LUA_VALUE,
                                                      one_inch) == LITRYN_OK);
        }
        doc_close(&d);
        CHECK(doc_open_values(&d, cases[i].source, values));
        if (!refused_at(&d, cases[i].source, cases[i].at, cases[i].hint))
        {
            fprintf(stderr, "Lua-valued option case %zu: outcome %d hint %d at %zu\n", i,
                    (int)d.report.outcome, (int)d.report.hint, d.report.origin.start);
            return false;
        }
        doc_close(&d);
        litryn_publishing_lua_values_destroy(values);
    }

    /* A library's own value cannot come from Lua: no document's trust covers its build. */
    static const char library[] = WIDTH "\\let(w: \\column-width(2))\n";
    litryn_library_module *module = NULL;
    CHECK(litryn_library_module_create(a, library, strlen(library), &module) == LITRYN_OK);
    const litryn_library_view view = litryn_library_module_view(module);
    CHECK(view.problem.outcome == LITRYN_LIBRARY_DECLARATION &&
          view.problem.start == (size_t)(strstr(library, "\\column-width(2)") - library) &&
          !strcmp(view.problem.message,
                  litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_LUA_LIBRARY)));
    litryn_library_module_release(module);
    puts("PASS Lua-valued calls in options: read from the caller's table by the exact call, misses "
         "reported, arguments and kinds refused where written");
    return true;
}

/* The document built as a host does: every call waiting for its answer gets one, `failing` for an
 * argument of 5 or more to a command whose name does not begin with q, a value otherwise, until a
 * build finds none without. *asked is how many that were. */
static bool answered(doc *d, litryn_publishing_lua_values *values,
                     litryn_publishing_lua_answer failing, size_t *asked)
{
    static const char drawn[] = "\\rectangle(width: 2mm, height: 2mm)";
    const litryn_quantity one_inch = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = inches_of(1, 1)};
    *asked = 0;
    for (size_t misses = 1; misses;)
    {
        litryn_publishing_report_destroy(&d->report);
        CHECK(litryn_publishing_build_values(litryn_allocator_system(), d->source, ID, d->authored,
                                             NULL, NULL, NULL, values, NULL, NULL,
                                             &d->report) == LITRYN_OK);
        misses = litryn_publishing_lua_values_misses(values);
        for (size_t i = 0; i < misses; ++i)
        {
            litryn_publishing_lua_miss miss;
            litryn_command_field field;
            litryn_command_input input;
            if (!litryn_publishing_lua_values_waiting(values, i))
            {
                continue;
            }
            CHECK(litryn_publishing_lua_values_miss(values, i, &miss) == LITRYN_OK);
            CHECK(litryn_command_binding_input(miss.bound, 0, &field, &input) == LITRYN_OK);
            const litryn_publishing_lua_answer answer =
                miss.command[0] != 'q' && input.value.as.quantity.as.scalar.numerator >= 5
                    ? failing
                    : LITRYN_PUBLISHING_LUA_VALUE;
            CHECK((miss.visual
                       ? litryn_publishing_lua_values_draw(
                             values, i, answer, (const unsigned char *)drawn, sizeof(drawn) - 1)
                       : litryn_publishing_lua_values_answer(values, i, answer, one_inch)) ==
                  LITRYN_OK);
            ++*asked;
        }
    }
    CHECK(d->report.outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(d->report.result, &d->view) == LITRYN_OK);
    return true;
}

#define SLOW \
    "\\command(slow, inputs: (n: 1), subject: n, returns: length){ return 1 }\n" \
    "\\command(quick, inputs: (n: 1), subject: n, returns: length){ return 1 }\n" \
    "\\command(shown, inputs: (n: 1), subject: n, returns: visual){ return 1 }\n"
#define SIZED(call) "\\format(font-size: " call "){x} "

/* A command one of whose calls met a limit (SCRIPTING "Limits of one call"): that is told where the
 * reading meets it first, no call of the command after it is run or told, and what calls before it
 * gave stands, for a later call of the same arguments too. In every text the call with 5 is told
 * and one with 6 is not run; the calls of another command are. The one with 8 is unfinished, which
 * syntax tells, so it silences none. */
static bool limits_are_met_once(void)
{
    const struct
    {
        const char *source;
        size_t asked, untold;
    } cases[] = {
        /* Shared values, in their order, before the pages. */
        {SLOW "\\let(a: \\slow(1))\n\\let(b: \\slow(5))\n\\let(c: \\slow(6))\n\\let(d: \\slow(1))\n"
              "\\let(e: \\quick(6))\n"
              "\\page(p, width: 8in, height: 9in){\\rectangle(x: \\slow(6), y: \\slow(1), "
              "width: 1in, height: 1in)}\n",
         3, 2},
        /* Options in text, in the order written. */
        {SLOW "\\paginate(t){" SIZED("\\slow(1)") SIZED("\\slow(5)") SIZED("\\slow(6)")
             SIZED("\\slow(1)") SIZED("\\quick(6)") "\n\n" SIZED("\\slow(7)") "}\n",
         3, 2},
        /* What a value takes comes before what a text does, wherever they stand. */
        {SLOW "\\paginate(t){" SIZED("\\slow(6)") "}\n\\let(a: \\slow(5))\n", 1, 1},
        /* A visual command's calls in text, in the order written too. */
        {SLOW "\\paginate(t){A \\shown(1), \\shown(5) and \\shown(6).\n\nA \\shown(1) and "
              "\\strong{\\shown(7)}.}\n",
         2, 2},
        {SLOW "\\paginate(t){A \\shown(5).\n\nA \\shown(1) and \\shown(2).}\n", 1, 2},
        /* On a page, which is read before the text. */
        {SLOW "\\paginate(t){A \\shown(6).}\n"
              "\\page(p, width: 8in, height: 9in){\\shown(2)\n\\shown(5)\n\\shown(6)}\n",
         2, 2},
        /* Two commands each meet their own. */
        {SLOW "\\paginate(t){" SIZED("\\slow(5)") "\\shown(5) " SIZED("\\slow(6)") "\\shown(6)}\n",
         2, 2},
        {SLOW "\\paginate(t){" SIZED("\\slow(8) + ") SIZED("\\slow(5)") SIZED("\\slow(6)") "}\n", 2,
         2},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const char *const text = cases[i].source;
        litryn_publishing_lua_values *values = NULL;
        CHECK(litryn_publishing_lua_values_create(litryn_allocator_system(), &values) == LITRYN_OK);
        doc d;
        size_t asked = 0;
        CHECK(doc_read(&d, text));
        CHECK(answered(&d, values, LITRYN_PUBLISHING_LUA_LIMIT, &asked));
        size_t told = 0;
        size_t fives = 0;
        for (const char *at = text; (at = strstr(at, "(5)")); ++at)
        {
            ++fives;
        }
        for (size_t k = 0; k < d.view.problem_count; ++k)
        {
            const litryn_publishing_problem *p = &d.view.problems[k];
            const char *const call = strchr(text + p->origin.start, '(');
            const bool first = litryn_publishing_problem_told(p);
            told += first;
            CHECK(call && text[p->origin.start] == '\\' && (call[1] == '5') == first &&
                  p->hint == (call[1] == '8' ? LITRYN_PUBLISHING_HINT_NONE
                                             : LITRYN_PUBLISHING_HINT_LUA_LIMIT));
        }
        if (asked != cases[i].asked || told != fives ||
            d.view.problem_count != told + cases[i].untold)
        {
            fprintf(stderr, "limits case %zu: %zu asked, %zu told of %zu problems\n", i, asked,
                    told, d.view.problem_count);
            return false;
        }
        /* The same table and text again: nothing is asked, the same is told. */
        const size_t problems = d.view.problem_count;
        CHECK(answered(&d, values, LITRYN_PUBLISHING_LUA_LIMIT, &asked) && !asked &&
              d.view.problem_count == problems);
        doc_close(&d);
        litryn_publishing_lua_values_destroy(values);
    }
    puts("PASS a limit of one call is met once by each command and told once");
    return true;
}

/* However many calls in a text's options give no value, the graph is built as often: an error is
 * told at each, a limit at the first. */
static bool failing_calls_cost_no_builds(void)
{
    size_t builds = 0;
    for (size_t count = 4; count <= 400; count *= 10)
    {
        char text[32768];
        size_t length = (size_t)snprintf(text, sizeof(text), "%s\\paginate(t){", SLOW);
        for (size_t i = 0; i < count; ++i)
        {
            length += (size_t)snprintf(text + length, sizeof(text) - length,
                                       SIZED("\\slow(%zu)") "\n\n", i + 5);
        }
        snprintf(text + length, sizeof(text) - length, "}\n");
        for (int limited = 0; limited < 2; ++limited)
        {
            litryn_publishing_lua_values *values = NULL;
            CHECK(litryn_publishing_lua_values_create(litryn_allocator_system(), &values) ==
                  LITRYN_OK);
            doc d;
            size_t asked = 0;
            CHECK(doc_read(&d, text));
            CHECK(answered(&d, values,
                           limited ? LITRYN_PUBLISHING_LUA_LIMIT : LITRYN_PUBLISHING_LUA_FAILED,
                           &asked));
            size_t told = 0;
            for (size_t k = 0; k < d.view.problem_count; ++k)
            {
                told += litryn_publishing_problem_told(&d.view.problems[k]);
            }
            CHECK(d.view.problem_count == count && told == (limited ? 1 : count) && asked == told);
            builds = builds ? builds : d.report.builds;
            if (d.report.builds != builds)
            {
                fprintf(stderr, "%zu failing calls: %zu builds, not %zu\n", count, d.report.builds,
                        builds);
                return false;
            }
            doc_close(&d);
            litryn_publishing_lua_values_destroy(values);
        }
    }
    puts("PASS the graph is built as often for one failing call as for many");
    return true;
}

/* Shapes written in text and as a figure's picture (LANGUAGE §5, §8): each is drawn as an
 * unnamed artwork holding it alone, keyed by its spelling (two spelled alike are one owner), with
 * no name any listing shows, its natural size its bounds; the build survives each of its
 * allocations failing in turn, never a refusal nor a partial graph, leaking nothing. */
static bool drawn_pictures(void)
{
    static const char text[] =
        "\\let(rust: (r: 180, g: 80, b: 40))\n"
        "\\paginate(t){A \\rectangle(width: 2mm, height: 3mm, fill: rust) and "
        "\\rectangle(width: 2mm, height: 3mm, fill: rust) and \\group{\\ellipse(x: 1mm, width: "
        "4mm, "
        "height: 2mm, fill: rust)}.\n\n\\figure(f){\\line(to: (x: 5mm, y: 6mm))}}\n";
    doc d;
    CHECK(doc_open_values(&d, text, NULL));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    static const double sizes[3][2] = {{2, 3}, {5, 2}, {5, 6}};
    bool seen[3] = {false, false, false};
    size_t drawn = 0;
    for (size_t i = 0; i < d.view.owner_count; ++i)
    {
        const litryn_publishing_owner *o = &d.view.owners[i];
        if (!o->drawn[0])
        {
            continue;
        }
        CHECK(drawn < 3 && o->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !o->id[0] &&
              o->drawn[0] == '*' && strlen(o->drawn) == 1 + 62 && o->sized);
        /* In millimetres (inches times 25.4); the walk meets them in node order. */
        double mm[2];
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const litryn_quantity_rational r = o->natural[axis].absolute;
            CHECK(!r.negative);
            mm[axis] = (double)r.numerator / (double)r.denominator * 25.4;
        }
        size_t k = 0;
        while (k < 3 && (seen[k] || mm[0] < sizes[k][0] - 1e-9 || mm[0] > sizes[k][0] + 1e-9 ||
                         mm[1] < sizes[k][1] - 1e-9 || mm[1] > sizes[k][1] + 1e-9))
        {
            ++k;
        }
        if (k == 3)
        {
            fprintf(stderr, "drawn picture %zu: %g x %g mm\n", drawn, mm[0], mm[1]);
        }
        CHECK(k < 3);
        seen[k] = true;
        /* The group is drawn as one on a page is: itself, and the ellipse in it. */
        CHECK(o->end == o->first + (k == 1 ? 2 : 1));
        CHECK(litryn_publishing_artwork_is(o, o->drawn) && !litryn_publishing_artwork_is(o, ""));
        ++drawn;
    }
    CHECK(drawn == 3);
    size_t failure = 1;
    for (;; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report report = {0};
        const litryn_result r =
            litryn_publishing_build_values(test_allocator_make(&memory), d.source, ID, d.authored,
                                           NULL, NULL, NULL, NULL, NULL, NULL, &report);
        const bool built = r == LITRYN_OK && report.outcome == LITRYN_PUBLISHING_READY;
        litryn_publishing_report_destroy(&report);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (memory.attempts < failure)
        {
            CHECK(built);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }
    doc_close(&d);
    printf("PASS shapes in text and figures are drawn as unnamed artworks keyed by spelling, and "
           "survive each of %zu allocation failures\n",
           failure - 1);
    return true;
}

int main(void)
{
    return resolves_relationships() && reads_by_kind() && fields_hold_every_kind() &&
                   empty_string_value() && long_strings() && refusals_are_located() && bounded() &&
                   planners_keep_relationships() && choices() && image_files() &&
                   resource_is_unknown() && value_functions() && lua_valued_options() &&
                   lua_visuals() && limits_are_met_once() && failing_calls_cost_no_builds() &&
                   drawn_pictures()
               ? 0
               : 1;
}
