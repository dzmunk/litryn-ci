/* The core-only target links no Lua VM, so reading a library cannot execute anything:
 * each library here also carries Lua that would fail if it ever ran. */
#include "authored_edit.h"
#include "command_fixture.h"
#include "graph_problems.h"
#include "library.h"
#include "typography.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char house[] = "\\lua{error('library setup must not run')}\n"
                            "\\style(body, font-size: 11pt, language: "
                            "en-US, space-after: 7pt)\n"
                            "\n"
                            "\\style(lead, base: body, font-size: 14pt, "
                            "font-weight: 700)\n"
                            "\\command(note, takes: inline){ return body }\n";

static bool supply(litryn_library_bank *bank, const char *path, const char *bytes)
{
    CHECK(litryn_library_bank_supply(bank, path, bytes, strlen(bytes)) == LITRYN_OK);
    return true;
}

static litryn_publishing_report graph(const fixture *f, const litryn_library_bank *bank)
{
    litryn_publishing_report report = {.outcome = LITRYN_PUBLISHING_GEOMETRY};
    (void)litryn_publishing_build_libraries(litryn_allocator_system(), f->source, source_id,
                                            f->authored, NULL, bank, &report);
    graph_first_problem(&report);
    return report; /* No fixture expects GEOMETRY: an operational failure fails the test. */
}

static const litryn_publishing_style *style_named(const litryn_publishing_view *view,
                                                  const char *id)
{
    for (size_t i = 0; i < view->style_count; ++i)
    {
        if (!strcmp(view->styles[i].id, id))
        {
            return &view->styles[i];
        }
    }
    return NULL;
}

static bool paths_are_bounded(void)
{
    static const char *const good[] = {"a.litryn", "styles/house.litryn", "a-b/c_d/e.f.litryn"};
    static const char *const bad[] = {
        "",
        ".litryn/",
        "/abs.litryn",
        "../up.litryn",
        "a/../b.litryn",
        "a/./b.litryn",
        "a//b.litryn",
        "a\\b.litryn",
        "a b.litryn",
        "a.txt",
        "é.litryn",
        "a/",
        "C:/x.litryn",
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(*good); ++i)
    {
        CHECK(litryn_library_path_valid((const unsigned char *)good[i], strlen(good[i])));
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
    {
        CHECK(!litryn_library_path_valid((const unsigned char *)bad[i], strlen(bad[i])));
    }
    /* A path of any length (LANGUAGE "Limits"). */
    char long_path[300];
    memset(long_path, 'a', sizeof(long_path));
    memcpy(long_path + 300 - 7, ".litryn", 7);
    CHECK(litryn_library_path_valid((const unsigned char *)long_path, sizeof(long_path)));
    return true;
}

static bool module_keeps_its_own_identity(void)
{
    litryn_library_module *m = NULL;
    CHECK(litryn_library_module_create(litryn_allocator_system(), house, strlen(house), &m) ==
          LITRYN_OK);
    const litryn_library_view v = litryn_library_module_view(m);
    CHECK(v.problem.outcome == LITRYN_LIBRARY_VALID);
    CHECK(v.source_id.value != source_id.value && (v.source_id.value >> 63) == 1);
    CHECK(litryn_source_length(v.source) == strlen(house));
    CHECK(litryn_authored_handle_is_valid(v.setup));
    CHECK(v.style_count == 2 && litryn_command_manifest_count(v.manifest) == 1);
    CHECK(v.styles[1].typed_count == 2);
    litryn_library_module_release(m);
    return true;
}

static bool admission_refuses_in_the_library_bytes(void)
{
    const struct
    {
        const char *bytes, *subject;
        litryn_library_outcome outcome;
    } cases[] = {
        {"\\style(a)\nSome prose.\n", "Some prose.", LITRYN_LIBRARY_ADMISSION},
        {"\\page(p, width: 6in, height: 9in)\n", "\\page", LITRYN_LIBRARY_ADMISSION},
        {"\\frame(f, x: 0in, y: 0in, width: 1in, height: 1in)\n", "\\frame",
         LITRYN_LIBRARY_ADMISSION},
        {"\\story(s, through: []){x}\n", "\\story", LITRYN_LIBRARY_ADMISSION},
        {"\\paginate(main){x}\n", "\\paginate", LITRYN_LIBRARY_ADMISSION},
        {"\\style(basic, font-size: 12pt)\n\\document(style: basic)\n", "\\document",
         LITRYN_LIBRARY_ADMISSION},
        {"\\use(x, file: \"x.litryn\")\n", "\\use", LITRYN_LIBRARY_ADMISSION},
        /* A library holds no pictures: \\resource is no declaration of any kind. */
        {"\\resource(id: r, path: \"r.png\")\n", "\\resource", LITRYN_LIBRARY_ADMISSION},
        {"\\lua{}\n\\lua{}\n", "\\lua{}\n", LITRYN_LIBRARY_ADMISSION},
        {"\\style(a, base: gone)\n", "gone", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-size: true)\n", "true", LITRYN_LIBRARY_DECLARATION},
        /* A paragraph box's value is one it takes, read in the library's own names, where the
         * library declares it. */
        {"\\style(a, font-size: 9pt, corner: 1em)\n", "1em", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, fill: 3pt)\n", "3pt", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, box-width: wide)\n", "wide", LITRYN_LIBRARY_DECLARATION},
        /* A text property's value is one it takes, as in a document. */
        {"\\style(a, caps: big)\n", "big", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, tracking: 2pt)\n", "2pt", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, stylistic-sets: [21])\n", "[21]", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, color: nowhere)\n", "nowhere", LITRYN_LIBRARY_DECLARATION},
        /* A text stroke is `none` or a line of paint, width and join; overprint one of its words.
         */
        {"\\style(a, text-stroke: true)\n", "true", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, text-stroke: (dash: [1pt]))\n", "(dash", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, text-stroke: (width: 0em))\n", "(width", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, text-stroke: 1pt)\n", "1pt", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, overprint: true)\n", "true", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, overprint: ink)\n", "ink", LITRYN_LIBRARY_DECLARATION},
        /* A character transform is its kind, in source's range. */
        {"\\style(a, slant: 86deg)\n", "86deg", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, horizontal-scale: 0%)\n", "0%", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, baseline-shift: 50%)\n", "50%", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, vertical-scale: 2pt)\n", "2pt", LITRYN_LIBRARY_DECLARATION},
        /* A weight is a whole number from 1 to 1000 and a width a Ratio in thousandths. */
        {"\\style(a, font-weight: 0)\n", "0", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-weight: 450.5)\n", "450.5", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-width: 87.55%)\n", "87.55%", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-width: 2pt)\n", "2pt", LITRYN_LIBRARY_DECLARATION},
        /* Italic is true, false or toggle. */
        {"\\style(a, italic: flip)\n", "flip", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, italic: 1)\n", "1", LITRYN_LIBRARY_DECLARATION},
        /* `features` is a list of tags no other property sets, each once. */
        {"\\style(a, features: [\"liga\"])\n", "[\"liga\"]", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, features: [\"zero\", \"-zero\"])\n", "[\"zero\"", LITRYN_LIBRARY_DECLARATION},
        /* One tag alone is the list of it, refused as that tag would be. */
        {"\\style(a, features: \"liga\")\n", "\"liga\"", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, features: zero)\n", "zero)", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, features: [zero])\n", "[zero]", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-size: \\lua{return 1})\n", "\\lua{return 1}", LITRYN_LIBRARY_DECLARATION},
        {"\\command(lua){ return nil }\n", "\\command(lua)", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a\n", "", LITRYN_LIBRARY_SYNTAX},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        litryn_library_module *m = NULL;
        CHECK(litryn_library_module_create(litryn_allocator_system(), cases[i].bytes,
                                           strlen(cases[i].bytes), &m) == LITRYN_OK);
        const litryn_library_view v = litryn_library_module_view(m);
        CHECK(v.problem.outcome == cases[i].outcome);
        CHECK(v.problem.message && v.problem.message[0]);
        CHECK(v.problem.start <= strlen(cases[i].bytes));
        if (cases[i].subject[0])
        {
            CHECK(strstr(cases[i].bytes + v.problem.start, cases[i].subject) ==
                  cases[i].bytes + v.problem.start);
        }
        litryn_library_module_release(m);
    }
    return true;
}

static bool qualified_styles_resolve(void)
{
    static const char doc[] = "\\use(house, file: \"styles/house.litryn\")\n"
                              "\\style(local, base: house.lead, font-size: 9pt)\n"
                              "\\paginate(s){\\block(house.body){Styled.\n"
                              "\n"
                              "\\format(house.lead){Text}}}\n";
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "styles/house.litryn", house));
    fixture f;
    CHECK(create(&f, doc, 0));
    litryn_publishing_report report = graph(&f, bank);
    CHECK(report.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK);
    CHECK(view.use_count == 1 && !view.uses[0].pinned);
    CHECK(!strcmp(view.uses[0].library, "house") &&
          !strcmp(view.uses[0].path, "styles/house.litryn"));
    const litryn_publishing_style *body = style_named(&view, "house.body");
    const litryn_publishing_style *lead = style_named(&view, "house.lead");
    const litryn_publishing_style *local = style_named(&view, "local");
    CHECK(body && lead && local);
    CHECK(!style_named(&view, "body") && !style_named(&view, "lead"));
    CHECK(body->library && !litryn_authored_handle_is_valid(body->properties));
    CHECK(body->property_specified ==
          ((1u << LITRYN_PRESENTATION_SIZE) | (1u << LITRYN_PRESENTATION_LANGUAGE)));
    CHECK(lead->property_specified ==
          ((1u << LITRYN_PRESENTATION_SIZE) | (1u << LITRYN_PRESENTATION_STRONG)));
    CHECK(!body->property_values[LITRYN_PRESENTATION_SIZE].length);
    CHECK(!local->library && &view.styles[local->base] == lead);
    CHECK(&view.styles[lead->base] == body);
    /* A merged declaration's origin is the \use in the document, never library offsets. */
    CHECK(body->declaration.start == 0 &&
          body->declaration.length == strlen("\\use(house, file: "
                                             "\"styles/house.litryn\")"));
    /* Library paragraph values reach the chain. */
    size_t leaf = SIZE_MAX;
    litryn_publishing_paragraph paragraph;
    CHECK(litryn_publishing_named_style(report.result, f.source, source_id, f.authored,
                                        "house.lead", &leaf, &paragraph) == LITRYN_OK);
    CHECK(
        leaf < view.style_count && !litryn_authored_handle_is_valid(view.styles[leaf].properties) &&
        view.styles[leaf].base != SIZE_MAX && view.styles[view.styles[leaf].base].base == SIZE_MAX);
    CHECK(paragraph.specified != 0);
    CHECK(view.resource_count == 0);
    /* A library style is immutable from the document's graph. */
    char edit[256];
    litryn_publishing_style_plan plan;
    CHECK(litryn_publishing_style_paragraph(
              report.result, f.source, source_id, litryn_source_revision(f.source), "house.body",
              LITRYN_PUBLISHING_KEEP_WITH_NEXT, false, (litryn_quantity_length){0}, 1, edit,
              sizeof(edit), &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    litryn_library_bank_destroy(bank);
    return true;
}

/* A library's value function, called qualified in a document's field, evaluates in the library's
 * own source with no Lua. */
static bool qualified_value_functions(void)
{
    static const char doc[] = "\\use(house, file: \"styles/house.litryn\")\n"
                              "\\story(s, through: [f]){x}\n"
                              "\\page(p, width: 8in, height: 9in){\\frame(f, x: "
                              "\\house.gutter(3), y: \\house.gutter, width: 2in, height: 2in)}\n";
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "styles/house.litryn",
                 "\\command(gutter, inputs: (n: 1), subject: n, value: n * 1in / 4)\n"));
    fixture f;
    CHECK(create(&f, doc, 0));
    litryn_publishing_report report = graph(&f, bank);
    CHECK(report.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK && view.frame_count == 1);
    const litryn_quantity_length x =
        litryn_publishing_frame_at(view.order, 0).definition->lengths[LITRYN_PUBLISHING_X];
    const litryn_quantity_length y =
        litryn_publishing_frame_at(view.order, 0).definition->lengths[LITRYN_PUBLISHING_Y];
    CHECK(x.absolute.numerator == 3 && x.absolute.denominator == 4 && !x.em.numerator);
    CHECK(y.absolute.numerator == 1 && y.absolute.denominator == 4);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    /* Unqualified, the library's command is not the document's. */
    CHECK(create(&f,
                 "\\use(house, file: \"styles/house.litryn\")\n"
                 "\\story(s, through: [f]){x}\n"
                 "\\page(p, width: 8in, height: 9in){\\frame(f, x: \\gutter(3), y: 1in, "
                 "width: 2in, height: 2in)}\n",
                 0));
    report = graph(&f, bank);
    CHECK(report.outcome == LITRYN_PUBLISHING_REFERENCE &&
          report.hint == LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN);
    destroy(&f);
    litryn_library_bank_destroy(bank);
    puts("PASS a library's value function evaluates in its own source, reached only qualified");
    return true;
}

static const litryn_publishing_value *value_named(const litryn_publishing_value *values,
                                                  size_t count, const char *id)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (!strcmp(values[i].id, id))
        {
            return &values[i];
        }
    }
    return NULL;
}

/* A library's outline arrives qualified as its other values do, one row of the document's holding
 * the library's geometry: a group clips by it, and a name the library lacks refuses. */
static bool library_outlines_arrive_qualified(void)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "styles/house.litryn",
                 "\\let(margin: 1in, lens: \\ellipse(width: 1in, height: 1in))\n"));
    fixture f;
    CHECK(create(&f, "\\use(house, file: \"styles/house.litryn\")\n", 0));
    litryn_publishing_report report = graph(&f, bank);
    CHECK(report.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK && view.value_count == 2 &&
          view.shape_count == 1 && !strcmp(view.shapes[0].id, "house.lens") &&
          view.shapes[0].imported && view.shapes[0].segment_count);
    const litryn_publishing_value *lens = value_named(view.values, view.value_count, "house.lens");
    CHECK(lens && lens->kind == LITRYN_PUBLISHING_VALUE_OUTLINE && lens->shape == 0);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    static const char *const clipped[] = {"house.lens", "house.nothing"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\use(house, file: \"styles/house.litryn\")\n"
                 "\\page(p, width: 8in, height: 9in){\\group(clip: %s){"
                 "\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: black)}}\n",
                 clipped[i]);
        CHECK(create(&f, source, 0));
        report = graph(&f, bank);
        CHECK(i ? report.outcome == LITRYN_PUBLISHING_REFERENCE && !report.result
                : report.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_report_destroy(&report);
        destroy(&f);
    }
    litryn_library_bank_destroy(bank);
    puts("PASS a library's outline arrives qualified");
    return true;
}

/* The graph's spot inks are those `listed`, in order, to a NULL, or with none the colour problem of
 * a record of the document's; every allocation failure of the build leaves nothing behind. */
static bool spots_listed(const fixture *f, const litryn_library_bank *bank,
                         const char *const *listed)
{
    for (size_t failure = 1;; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_publishing_report report = {0};
        const litryn_result built = litryn_publishing_build_libraries(
            test_allocator_make(&memory), f->source, source_id, f->authored, NULL, bank, &report);
        CHECK(built == LITRYN_OK || built == LITRYN_ERROR_OUT_OF_MEMORY);
        if (built == LITRYN_OK && listed[0])
        {
            litryn_publishing_view view;
            CHECK(report.outcome == LITRYN_PUBLISHING_READY &&
                  litryn_publishing_get(report.result, &view) == LITRYN_OK);
            size_t count = 0;
            for (; listed[count]; ++count)
            {
                CHECK(count < view.spot_count && !strcmp(view.spots[count].name, listed[count]));
            }
            CHECK(view.spot_count == count);
        }
        else if (built == LITRYN_OK)
        {
            graph_first_problem(&report);
            CHECK(report.outcome != LITRYN_PUBLISHING_READY &&
                  report.hint == LITRYN_PUBLISHING_HINT_COLOR);
        }
        litryn_publishing_report_destroy(&report);
        CHECK(!memory.live_count && !memory.metadata_error);
        if (memory.attempts < failure)
        {
            CHECK(built == LITRYN_OK);
            return true;
        }
    }
}

/* A library's colours, spot inks, lines, strings and records arrive whole and qualified
 * (LANGUAGE §12 "Names"): its spot ink is the document's ink of that name, once, and a record's
 * fields read as `house.card.width`. Its styles take every text property its document's do. */
static bool library_values_arrive_whole(void)
{
    static const char library[] =
        "\\let(rust: (c: 0%, m: 60%, y: 80%, k: 10%), "
        "gold: (spot: \"Gold\", fallback: (c: 0%, m: 20%, y: 90%, k: 0%)), "
        "rule: (paint: gold, width: 0.5pt), edition: \"Third\", "
        "card: (width: 2in, ink: rust, edge: rule))\n"
        "\\style(lead-in, caps: small, tracking: 0.05em, stylistic-sets: [1, 3], color: gold, "
        "underline: rule, strike: true, for: \\footnote)\n"
        "\\style(outlined, text-stroke: (paint: gold, width: 0.6pt, join: round), "
        "overprint: both)\n"
        "\\style(plain, text-stroke: none, overprint: none)\n";
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "styles/house.litryn", library));
    fixture f;
    CHECK(create(&f,
                 "\\let(gold: (spot: \"Gold\", fallback: (c: 0%, m: 20%, y: 90%, k: 0%)))\n"
                 "\\use(house, file: \"styles/house.litryn\")\n"
                 "\\story(s, through: [f]){x}\n"
                 "\\page(p, width: 8in, height: 9in){\\frame(f, x: 1in, y: 1in, "
                 "width: house.card.width, height: 2in, fill: house.card.ink, "
                 "stroke: house.rule)}\n",
                 0));
    litryn_publishing_report report = graph(&f, bank);
    CHECK(report.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(report.result, &view) == LITRYN_OK);
    const litryn_publishing_value *rust = value_named(view.values, view.value_count, "house.rust");
    const litryn_publishing_value *gold = value_named(view.values, view.value_count, "house.gold");
    const litryn_publishing_value *rule = value_named(view.values, view.value_count, "house.rule");
    const litryn_publishing_value *edition =
        value_named(view.values, view.value_count, "house.edition");
    const litryn_publishing_value *width =
        value_named(view.fields, view.field_count, "house.card.width");
    CHECK(rust && rust->kind == LITRYN_PUBLISHING_VALUE_COLOR &&
          rust->ink.space == LITRYN_INK_CMYK);
    /* One Gold, the document's: the library's names it and finds it. */
    CHECK(view.spot_count == 1 && !strcmp(view.spots[0].name, "Gold"));
    const litryn_u64 named = view.spots[0].digest;
    CHECK(gold && gold->ink.space == LITRYN_INK_SPOT && gold->ink.spot == named);
    CHECK(rule && rule->kind == LITRYN_PUBLISHING_VALUE_LINE && rule->line.ink.spot == named);
    CHECK(edition && edition->kind == LITRYN_PUBLISHING_VALUE_STRING &&
          !strcmp(view.strings + edition->string, "Third"));
    CHECK(width && width->kind == LITRYN_PUBLISHING_VALUE_QUANTITY &&
          &view.values[width->record] == value_named(view.values, view.value_count, "house.card"));
    CHECK(value_named(view.fields, view.field_count, "house.card.edge")->kind ==
          LITRYN_PUBLISHING_VALUE_LINE);
    CHECK(view.frame_count == 1 && litryn_publishing_frame_at(view.order, 0)
                                           .definition->lengths[LITRYN_PUBLISHING_WIDTH]
                                           .absolute.numerator == 2);
    litryn_publishing_report_destroy(&report);
    destroy(&f);

    /* Its style's typed properties, read once in its own names. */
    litryn_library_module *m = NULL;
    CHECK(litryn_library_module_create(litryn_allocator_system(), library, strlen(library), &m) ==
          LITRYN_OK);
    const litryn_library_view lv = litryn_library_module_view(m);
    CHECK(lv.problem.outcome == LITRYN_LIBRARY_VALID && lv.style_count == 3);
    const litryn_library_style *label = &lv.styles[0];
    CHECK(label->typed_count == 6 && label->ink.spot == named);
    CHECK(label->lined[0] && !label->lined[2] && label->lines[0].ink.spot == named);
    bool sets = false, caps = false;
    for (size_t k = 0; k < label->typed_count; ++k)
    {
        sets |= label->typed[k].kind == LITRYN_PRESENTATION_STYLISTIC_SETS &&
                label->typed[k].as.choice == 5u; /* Sets 1 and 3. */
        caps |= label->typed[k].kind == LITRYN_PRESENTATION_CAPS && label->typed[k].as.choice == 1u;
    }
    CHECK(sets && caps);
    /* Its text stroke is a line of paint, width and join, its ink the spot's. */
    const litryn_library_style *outlined = &lv.styles[1], *plain = &lv.styles[2];
    CHECK(
        outlined->typed_count == 2 && outlined->lined[3] && outlined->lines[3].ink.spot == named &&
        outlined->lines[3].written == (LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN) &&
        outlined->lines[3].width.absolute.numerator != 0);
    CHECK(outlined->typed[1].kind == LITRYN_PRESENTATION_OVERPRINT &&
          outlined->typed[1].as.choice == 3);
    CHECK(plain->typed_count == 2 && !plain->lined[3] && !plain->typed[0].as.boolean &&
          plain->typed[1].as.choice == 0);
    litryn_library_module_release(m);

    /* A weight other than 400 and 700, and a width, as source writes them; italic's toggle. */
    static const char heavy[] =
        "\\style(heavy, font-weight: 530, font-width: 87.5%)\n\\style(flip, italic: toggle)\n"
        "\\style(upright, italic: false)\n";
    CHECK(litryn_library_module_create(litryn_allocator_system(), heavy, strlen(heavy), &m) ==
          LITRYN_OK);
    const litryn_library_view hv = litryn_library_module_view(m);
    CHECK(hv.problem.outcome == LITRYN_LIBRARY_VALID && hv.styles[0].typed_count == 2);
    CHECK(hv.styles[0].typed[0].kind == LITRYN_PRESENTATION_STRONG &&
          hv.styles[0].typed[0].as.choice == 530 &&
          hv.styles[0].typed[1].kind == LITRYN_PRESENTATION_FONT_WIDTH &&
          hv.styles[0].typed[1].as.size.as.ratio.numerator == 7 &&
          hv.styles[0].typed[1].as.size.as.ratio.denominator == 8);
    CHECK(hv.style_count == 3 && hv.styles[1].typed_count == 1 &&
          hv.styles[1].typed[0].kind == LITRYN_PRESENTATION_EMPHASIS &&
          hv.styles[1].typed[0].as.choice == LITRYN_CONTENT_ITALIC_TOGGLE &&
          hv.styles[2].typed[0].as.choice == LITRYN_CONTENT_UPRIGHT);
    litryn_library_module_release(m);

    /* Its OpenType feature list, canonical as source's: sorted, `+` or `-` and each tag. */
    static const char featured[] = "\\style(slashed, features: [\"zero\", \"-calt\", "
                                   "\"case\"])\n\\style(plain, features: [])\n"
                                   "\\style(spaced, kerning: optical)\n";
    CHECK(litryn_library_module_create(litryn_allocator_system(), featured, strlen(featured), &m) ==
          LITRYN_OK);
    const litryn_library_view fv = litryn_library_module_view(m);
    CHECK(fv.problem.outcome == LITRYN_LIBRARY_VALID && fv.style_count == 3 &&
          fv.styles[0].typed_count == 1 && fv.styles[1].typed_count == 1);
    CHECK(fv.styles[0].typed[0].kind == LITRYN_PRESENTATION_FEATURES &&
          fv.styles[0].typed[0].as.text.length == 15 &&
          !memcmp(fv.styles[0].typed[0].as.text.data, "-calt+case+zero", 15));
    CHECK(fv.styles[1].typed[0].kind == LITRYN_PRESENTATION_FEATURES &&
          fv.styles[1].typed[0].as.text.length == 0);
    /* `kerning: optical`, the word's index as source reads it (metrics, none, optical). */
    CHECK(fv.styles[2].typed_count == 1 &&
          fv.styles[2].typed[0].kind == LITRYN_PRESENTATION_KERNING &&
          fv.styles[2].typed[0].as.choice == 2);
    litryn_library_module_release(m);

    /* Its character transforms, each its exact quantity. */
    static const char leaning[] = "\\style(leaning, slant: 12deg, horizontal-scale: 80%, "
                                  "vertical-scale: 150%, baseline-shift: -0.2em)\n";
    CHECK(litryn_library_module_create(litryn_allocator_system(), leaning, strlen(leaning), &m) ==
          LITRYN_OK);
    const litryn_library_view tv = litryn_library_module_view(m);
    CHECK(tv.problem.outcome == LITRYN_LIBRARY_VALID && tv.style_count == 1 &&
          tv.styles[0].typed_count == 4);
    for (size_t k = 0; k < 4; ++k)
    {
        const litryn_content_property *t = &tv.styles[0].typed[k];
        const litryn_quantity_rational r =
            t->kind == LITRYN_PRESENTATION_BASELINE_SHIFT ? t->as.size.as.length.em
            : t->kind == LITRYN_PRESENTATION_SLANT        ? t->as.size.as.angle
                                                          : t->as.size.as.ratio;
        CHECK(t->kind == LITRYN_PRESENTATION_SLANT ? t->as.size.kind == LITRYN_QUANTITY_ANGLE &&
                                                         r.numerator == 12 && r.denominator == 1
              : t->kind == LITRYN_PRESENTATION_HORIZONTAL_SCALE
                  ? r.numerator == 4 && r.denominator == 5
              : t->kind == LITRYN_PRESENTATION_VERTICAL_SCALE
                  ? r.numerator == 3 && r.denominator == 2
                  : t->kind == LITRYN_PRESENTATION_BASELINE_SHIFT && r.numerator == 1 &&
                        r.denominator == 5 && r.negative);
    }
    litryn_library_module_release(m);

    /* A spot name has one fallback: the document's other Gold is the colour problem where it is
     * written, and a second library's other Gold refuses at that library's \\use. */
    static const char other[] = "\\let(gold: (spot: \"Gold\", fallback: (c: 0%, m: 30%, y: 90%, "
                                "k: 0%)))\n";
    CHECK(supply(bank, "styles/other.litryn", other));
    CHECK(create(&f,
                 "\\use(house, file: \"styles/house.litryn\")\n\\let(gold: (spot: \"Gold\", "
                 "fallback: (c: 0%, m: 30%, y: 90%, k: 0%)))\n",
                 0));
    report = graph(&f, bank);
    CHECK(report.outcome != LITRYN_PUBLISHING_READY && report.hint == LITRYN_PUBLISHING_HINT_COLOR);
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    static const char two[] = "\\use(house, file: \"styles/house.litryn\")\n"
                              "\\use(other, file: \"styles/other.litryn\")\n";
    CHECK(create(&f, two, 0));
    report = graph(&f, bank);
    CHECK(report.outcome != LITRYN_PUBLISHING_READY &&
          report.hint == LITRYN_PUBLISHING_HINT_LIBRARY_SPOT &&
          report.origin.start == (size_t)(strstr(two, "\\use(other") - two));
    litryn_publishing_report_destroy(&report);
    destroy(&f);

    /* Every ink is listed where the document reads it first, a library's all at its \use: the same
     * declarations written there in the document give the same list. */
#define INK(name) "(spot: \"" name "\", fallback: (c: 0%, m: 20%, y: 90%, k: 0%))"
#define INKS_USED "\\use(inks, file: \"styles/inks.litryn\")\n"
    static const char inks[] = "\\let(two: " INK("Two") ", gold: " INK("Gold") ")\n";
    CHECK(supply(bank, "styles/inks.litryn", inks));

    static const struct
    {
        const char *before, *read, *after;
        const char *listed[5];
    } lists[] = {
        {"\\let(one: " INK("One") ")\n",
         INKS_USED,
         "\\let(again: " INK("Two") ", three: " INK("Three") ")\n",
         {"One", "Two", "Gold", "Three"}},
        {"\\let(one: " INK("One") ")\n",
         inks,
         "\\let(again: " INK("Two") ", three: " INK("Three") ")\n",
         {"One", "Two", "Gold", "Three"}},
        {"\\let(own: " INK("Gold") ")\n", INKS_USED, "", {"Gold", "Two"}},
        /* Another fallback is the document's colour problem before the \use too. */
        {"\\let(own: (spot: \"Gold\", fallback: (c: 0%, m: 30%, y: 90%, k: 0%)))\n",
         INKS_USED,
         "",
         {NULL}},
    };

#undef INKS_USED
#undef INK
    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i)
    {
        char doc[1024];
        const int length =
            snprintf(doc, sizeof(doc), "%s%s%s", lists[i].before, lists[i].read, lists[i].after);
        CHECK(length > 0 && (size_t)length < sizeof(doc));
        CHECK(create(&f, doc, 0));
        CHECK(spots_listed(&f, bank, lists[i].listed));
        destroy(&f);
    }
    litryn_library_bank_destroy(bank);
    puts("PASS a library's colours, spot inks, lines, strings and records arrive whole and "
         "qualified");
    return true;
}

static bool refusals_name_the_declaration(void)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "house.litryn", "\\style(a)\n"));
    CHECK(supply(bank, "bad.litryn", "\n\nProse.\n"));

    const struct
    {
        const char *doc;
        litryn_publishing_hint hint;
        const char *about; /* What is said of it, or NULL. */
    } cases[] = {
        {"\\use(x, file: \"gone.litryn\")\n", LITRYN_PUBLISHING_HINT_FILE_MISSING, NULL},
        {"\\use(x, file: \"../house.litryn\")\n", LITRYN_PUBLISHING_HINT_LIBRARY_PATH, NULL},
        /* Located in the library's own bytes: its prose starts after two blank lines. */
        {"\\use(x, file: \"bad.litryn\")\n", LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED,
         "bad.litryn:3:1: "},
        {"\\use(x, file: \"house.litryn\", sha256: \"00000000000000000000000000000000"
         "00000000000000000000000000000000\")\n",
         LITRYN_PUBLISHING_HINT_FILE_PIN, NULL},
        {"\\use(x, file: \"house.litryn\")\n\\use(x, file: \"bad.litryn\")\n",
         LITRYN_PUBLISHING_HINT_USE_TWICE, NULL},
        {"\\use(x, file: \"house.litryn\")\n\\use(y, file: \"house.litryn\")\n",
         LITRYN_PUBLISHING_HINT_USE_TWICE, NULL},
        {"\\use(a.b, file: \"house.litryn\")\n", LITRYN_PUBLISHING_HINT_NAME_FORM, NULL},
        {"\\use(file: \"house.litryn\")\n", LITRYN_PUBLISHING_HINT_OPTION_REQUIRED, NULL},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].doc, 0));
        litryn_publishing_report report = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &report) == LITRYN_OK);
        /* The \use is left out, and the document stands without it. */
        litryn_publishing_view view;
        CHECK(report.outcome == LITRYN_PUBLISHING_READY &&
              litryn_publishing_get(report.result, &view) == LITRYN_OK);
        CHECK(view.problem_count == 1);
        const litryn_publishing_problem *const told = view.problems;
        if (told->hint != cases[i].hint)
        {
            fprintf(stderr, "case %zu: hint %d\n", i, (int)told->hint);
        }
        CHECK(told->hint == cases[i].hint && told->origin.length);
        CHECK(cases[i].about
                  ? told->about && !strncmp(told->about, cases[i].about, strlen(cases[i].about)) &&
                        told->about[strlen(cases[i].about)]
                  : !told->about);
        litryn_publishing_report_destroy(&report);
        destroy(&f);
    }
    /* Without a bank any \use is a missing dependency. */
    fixture f;
    CHECK(create(&f, "\\use(x, file: \"house.litryn\")\n", 0));
    litryn_publishing_report missing = graph(&f, NULL);
    CHECK(missing.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING);
    litryn_publishing_report_destroy(&missing);
    destroy(&f);
    litryn_library_bank_destroy(bank);
    return true;
}

/* Each fault of a library costs only what holds it: the rest declares what it did, and the first is
 * told. */
static bool faults_cost_themselves(void)
{
    static const struct
    {
        const char *text, *said;
        size_t styles, commands;
    } cases[] = {
        {"\\style(a, font-size: 11pt, leading: wide)\n", "", 2, 1},
        {"\\style(a, font-size: 11qt, leading: 14pt)\n", "", 2, 1},
        {"\\style(a, colour: red)\n", "", 2, 1},
        {"\\style(a, font-size: 11pt\n\n", "", 2, 1},
        {"Prose.\n\n", "a library admits only", 1, 1},
        {"\\sty\n\n", "a library admits only", 1, 1},
        {"\\document(font-size: 11pt)\n", "a library has no", 1, 1},
        {"\\use(x, file: \"house.litryn\")\n", "a library cannot use", 1, 1},
        {"\\lua{f = 1}\n\\lua{g = 1}\n", "a library has at most one", 1, 1},
        {"\\command(twice, takes: all){ return nil }\n", "", 1, 1},
        {"\\command(wide, value: 1in)\n", "", 1, 1},
        {"\\let(w: )\n", "", 1, 1},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char text[512];
        /* One that closes nothing takes the rest of its paragraph, so the sound ones come first. */
        (void)snprintf(text, sizeof(text),
                       "\\style(body, font-size: 10pt)\n\\command(wide, value: 2in)\n\n%s",
                       cases[i].text);
        litryn_library_module *m = NULL;
        CHECK(litryn_library_module_create(litryn_allocator_system(), text, strlen(text), &m) ==
              LITRYN_OK);
        const litryn_library_view v = litryn_library_module_view(m);
        if (!v.graph || v.style_count != cases[i].styles ||
            litryn_command_manifest_count(v.manifest) != cases[i].commands ||
            v.problem.outcome == LITRYN_LIBRARY_VALID || v.problem.line < 4)
        {
            fprintf(stderr, "case %zu: %zu styles, %zu commands, outcome %d, line %zu: %s\n", i,
                    v.style_count, litryn_command_manifest_count(v.manifest),
                    (int)v.problem.outcome, v.problem.line,
                    v.problem.message ? v.problem.message : "");
        }
        CHECK(v.graph && v.style_count == cases[i].styles &&
              litryn_command_manifest_count(v.manifest) == cases[i].commands);
        CHECK(v.problem.outcome != LITRYN_LIBRARY_VALID && v.problem.line >= 4);
        CHECK(!strncmp(v.problem.message, cases[i].said, strlen(cases[i].said)));
        litryn_library_module_release(m);
    }
    /* A document's text is no library, whatever it declares. */
    static const char *const texts[] = {"\\style(a)\n\\paginate(t){Text.}\n", "\\page(p){}\n",
                                        "\\include(\"a.litryn\")\n"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
    {
        litryn_library_module *m = NULL;
        CHECK(litryn_library_module_create(litryn_allocator_system(), texts[i], strlen(texts[i]),
                                           &m) == LITRYN_OK);
        const litryn_library_view v = litryn_library_module_view(m);
        CHECK(!v.graph && !v.manifest && v.authored &&
              v.problem.outcome == LITRYN_LIBRARY_ADMISSION);
        litryn_library_module_release(m);
    }
    puts("PASS a library stands without what is wrong in it, and a document's text is none");
    return true;
}

/* A \command that cannot be declared as written is left out and told, whatever is wrong with it:
 * the others are declared, and the text stands. */
static bool wrong_commands_cost_themselves(void)
{
    static const struct
    {
        const char *text;
        litryn_publishing_hint hint;
    } cases[] = {
        {"\\command(wide, value: 2in)", LITRYN_PUBLISHING_HINT_DECLARATION_NAME},
        {"\\command(strong, value: 1in)", LITRYN_PUBLISHING_HINT_COMMAND_DECLARATION},
        {"\\command(a, inputs: (body: 1), value: 1in)", LITRYN_PUBLISHING_HINT_COMMAND_DECLARATION},
        {"\\command(a, zz: 1, value: 1in)", LITRYN_PUBLISHING_HINT_COMMAND_FORM},
        {"\\command()", LITRYN_PUBLISHING_HINT_COMMAND_FORM},
        {"\\command(a)", LITRYN_PUBLISHING_HINT_COMMAND_FORM},
        {"\\command(a, inputs: 5, value: 1in)", LITRYN_PUBLISHING_HINT_COMMAND_FORM},
        {"\\command(a, inputs: (w: zz), value: 1in)", LITRYN_PUBLISHING_HINT_COMMAND_FORM},
        {"\\command(a, takes: all){ return nil }", LITRYN_PUBLISHING_HINT_COMMAND_FORM},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        /* Twice in the document, before and after what is sound. */
        char text[512];
        (void)snprintf(text, sizeof(text),
                       "\\command(wide, value: 1in)\n%s\n\\paginate(t){One two.}\n%s\n"
                       "\\command(tall, value: 2in)\n",
                       cases[i].text, cases[i].text);
        fixture f = {0};
        CHECK(create(&f, text, 0));
        litryn_publishing_report r = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &r) == LITRYN_OK);
        litryn_publishing_view v;
        CHECK(r.outcome == LITRYN_PUBLISHING_READY &&
              litryn_publishing_get(r.result, &v) == LITRYN_OK);
        if (v.problem_count != 2 || v.problems[0].hint != cases[i].hint)
        {
            fprintf(stderr, "%s: %zu problems, the first %u\n", cases[i].text, v.problem_count,
                    v.problem_count ? (unsigned)v.problems[0].hint : 0u);
        }
        CHECK(v.problem_count == 2 && v.problems[0].hint == cases[i].hint &&
              v.problems[1].hint == cases[i].hint && v.single_story_count == 1);
        CHECK(litryn_command_manifest_count(litryn_publishing_commands(r.result, 0)) == 2);
        litryn_publishing_report_destroy(&r);
        destroy(&f);
    }
    puts("PASS a wrong \\command is left out alone, and the others are declared");
    return true;
}

static bool bank_reuses_by_digest_and_graphs_retain(void)
{
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "a.litryn", house));
    const litryn_library_module *first = litryn_library_bank_find(bank, "a.litryn");
    const litryn_u64 generation = litryn_library_bank_generation(bank);
    /* Identical bytes: no new module, no staleness. */
    CHECK(supply(bank, "a.litryn", house));
    CHECK(litryn_library_bank_find(bank, "a.litryn") == first);
    CHECK(litryn_library_bank_generation(bank) == generation);
    /* The same bytes at a second path share the parsed module. */
    CHECK(supply(bank, "b.litryn", house));
    CHECK(litryn_library_bank_find(bank, "b.litryn") == first);
    fixture f;
    CHECK(create(&f, "\\use(h, file: \"a.litryn\")\n", 0));
    litryn_publishing_report before = graph(&f, bank);
    CHECK(before.outcome == LITRYN_PUBLISHING_READY);
    /* Different bytes: fresh module and fresh resolution; the old graph stays readable. */
    CHECK(supply(bank, "b.litryn", "\\style(z)\n"));
    CHECK(supply(bank, "a.litryn", "\\style(y)\n"));
    CHECK(litryn_library_bank_generation(bank) != generation);
    litryn_publishing_report after = graph(&f, bank);
    CHECK(after.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view old_view, new_view;
    CHECK(litryn_publishing_get(before.result, &old_view) == LITRYN_OK);
    CHECK(litryn_publishing_get(after.result, &new_view) == LITRYN_OK);
    CHECK(style_named(&old_view, "h.body") && !style_named(&new_view, "h.body"));
    CHECK(old_view.styles[0].library->typed_count == 2);
    CHECK(memcmp(old_view.uses[0].digest, new_view.uses[0].digest, 32));
    CHECK(style_named(&new_view, "h.y"));
    litryn_publishing_report_destroy(&before);
    litryn_publishing_report_destroy(&after);
    destroy(&f);
    /* No library ceiling (DEVELOPMENT "No artificial limits"): past the former 16 every file is
     * admitted; a refused path.
     */
    for (int i = 0; i < 40; ++i)
    {
        char path[32];
        snprintf(path, sizeof(path), "n%d.litryn", i);
        CHECK(supply(bank, path, ""));
    }
    CHECK(litryn_library_bank_count(bank) >= 40);
    CHECK(litryn_library_bank_supply(bank, "../x.litryn", "", 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_library_bank_destroy(bank);
    return true;
}

static bool allocation_failure_is_clean(void)
{
    static const char doc[] = "\\use(h, file: \"a.litryn\")\n"
                              "\n"
                              "\\paginate(s){\\format(h.body){T}}\n";
    bool completed = false;
    for (size_t failure = 0; failure < 20000 && !completed; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure + 1};
        const litryn_allocator allocator = test_allocator_make(&memory);
        litryn_library_bank *bank = NULL;
        litryn_result r = litryn_library_bank_create(allocator, &bank);
        if (r == LITRYN_OK)
        {
            r = litryn_library_bank_supply(bank, "a.litryn", house, strlen(house));
        }
        if (r == LITRYN_OK)
        {
            fixture f;
            CHECK(create(&f, doc, 0));
            litryn_publishing_report report = {0};
            r = litryn_publishing_build_libraries(allocator, f.source, source_id, f.authored, NULL,
                                                  bank, &report);
            CHECK(r != LITRYN_OK || report.outcome == LITRYN_PUBLISHING_READY);
            litryn_publishing_report_destroy(&report);
            destroy(&f);
        }
        litryn_library_bank_destroy(bank);
        CHECK(!memory.live_count && !memory.metadata_error);
        CHECK(r == LITRYN_OK || r == LITRYN_ERROR_OUT_OF_MEMORY);
        completed = r == LITRYN_OK && memory.attempts < failure + 1;
    }
    CHECK(completed);
    return true;
}

/* A staged image is visible to the trial alone. Try every allocation, cancel a
 * successful reservation, then install it. Cross a growth of the asset table. */
static bool staged_images(void)
{
    test_allocator_state memory = {0};
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(test_allocator_make(&memory), &bank) == LITRYN_OK);
    for (unsigned i = 0; i < 10; ++i)
    {
        const size_t held = memory.live_bytes;
        const litryn_u64 generation = litryn_library_bank_generation(bank);
        char name[32];
        snprintf(name, sizeof(name), "picture-%u.png", i);
        const uint32_t spans[2] = {i, i + 1};
        const size_t size = strlen(name);
        litryn_library_asset asset;
        litryn_library_addition *file = NULL;
        for (size_t fail = 1; !file; ++fail)
        {
            memory.fail_on_attempt = memory.attempts + fail;
            const litryn_result r =
                litryn_library_bank_stage_image(bank, name, name, size, spans, 1, &file);
            memory.fail_on_attempt = 0;
            CHECK(litryn_library_bank_generation(bank) == generation &&
                  litryn_library_bank_asset_count(bank) == i &&
                  !litryn_library_bank_asset(bank, name, &asset));
            CHECK(file ? r == LITRYN_OK
                       : r == LITRYN_ERROR_OUT_OF_MEMORY && memory.live_bytes == held);
        }
        const litryn_library_bank *trial = litryn_library_bank_for_trial(bank, file);
        CHECK(litryn_library_bank_generation(trial) == generation + 1 &&
              litryn_library_bank_asset_count(trial) == i + 1 &&
              litryn_library_bank_asset(trial, name, &asset) && asset.length == size &&
              !memcmp(asset.bytes, name, size) && asset.outline_rows == 1 &&
              !memcmp(asset.outline, spans, sizeof(spans)));
        litryn_library_bank_finish_image(bank, file, false);
        CHECK(memory.live_bytes == held && litryn_library_bank_generation(bank) == generation &&
              !litryn_library_bank_asset(bank, name, &asset));
        CHECK(litryn_library_bank_stage_image(bank, name, name, size, spans, 1, &file) ==
              LITRYN_OK);
        litryn_library_bank_finish_image(bank, file, true);
        CHECK(litryn_library_bank_generation(bank) == generation + 1);
        for (size_t j = 0; j <= i; ++j)
        {
            const litryn_library_asset old = litryn_library_bank_asset_at(bank, j);
            CHECK(old.length == strlen(old.path) && !memcmp(old.bytes, old.path, old.length) &&
                  old.outline_rows == 1 && old.outline[0] == j && old.outline[1] == j + 1);
        }
    }
    litryn_library_bank_destroy(bank);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* At the same byte offset two files can hold unrelated content. The text around
 * an edit belongs to the file open in the session, even inside a book. */
static bool book_text_in_own_file(void)
{
    const char *const main = "\\style(quiet, color: gray)\n"
                             "\\paginate(opening){\\heading{AA}}\n"
                             "\\include(\"chapter.litryn\")\n"
                             "\\paginate(closing){\\heading{CC}}\n";
    const char *const chapter = "\\paginate(river){\\heading{BB}}\n";
    const char *const words[] = {"AA", "BB", "CC"};
    const litryn_allocator allocator = litryn_allocator_system();
    for (size_t i = 0; i < 3; ++i)
    {
        const bool within = i == 1;
        const char *const text = within ? chapter : main;
        const size_t at = (size_t)(strstr(text, words[i]) - text);
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(allocator, &bank) == LITRYN_OK);
        CHECK(supply(bank, within ? "book.litryn" : "chapter.litryn", within ? main : chapter));
        fixture f;
        CHECK(create(&f, text, 0));
        litryn_library_book book;
        litryn_publishing_report report;
        CHECK(litryn_library_book_compose(allocator, f.source, f.syntax, source_id, f.authored,
                                          bank, within ? "book.litryn" : NULL,
                                          within ? "chapter.litryn" : NULL, NULL, &book,
                                          &report) == LITRYN_OK);
        CHECK(report.outcome == LITRYN_PUBLISHING_READY && book.count == 1 && book.authored);
        litryn_authored_handle body;
        litryn_authored_origin whole;
        CHECK(litryn_edit_content_at(book.authored, at, &body) == LITRYN_OK &&
              litryn_edit_node_whole(book.authored, body, &whole) == LITRYN_OK &&
              !whole.source_entry && whole.start == at - 1 && whole.length == 4);
        litryn_library_book_destroy(&book);
        litryn_publishing_report_destroy(&report);
        destroy(&f);
        litryn_library_bank_destroy(bank);
    }
    return true;
}

/* A book (LANGUAGE §7): composed from the bank's modules, each origin in its own file, the
 * graph the same as for the text written in one file; every allocation failure of the
 * composition leaves nothing behind and an empty book. */
static bool books_compose_and_fail_cleanly(void)
{
    const char *const one = "\\style(note, font-size: 9pt, leading: 11pt)\n"
                            "\\paginate(one){\\block(note){One.}}\n";
    const char *const two = "\\paginate(two){Two.}\n";
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(supply(bank, "ch/one.litryn", one) && supply(bank, "ch/two.litryn", two));
    fixture f;
    CHECK(create(&f, "\\include(\"ch/one.litryn\")\n\\include(\"ch/two.litryn\")\n", 0));
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state memory = {.fail_on_attempt = attempt};
        litryn_library_book book;
        litryn_publishing_report refusal;
        const litryn_result r =
            litryn_library_book_compose(test_allocator_make(&memory), f.source, f.syntax, source_id,
                                        f.authored, bank, NULL, NULL, NULL, &book, &refusal);
        if (r == LITRYN_OK)
        {
            CHECK(refusal.outcome == LITRYN_PUBLISHING_READY && book.count == 2 && book.authored);
            CHECK(litryn_authored_result_source_count(book.authored) == 3);
            litryn_publishing_report graph = {0};
            CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                    book.authored, NULL, bank,
                                                    &graph) == LITRYN_OK);
            CHECK(graph.outcome == LITRYN_PUBLISHING_READY);
            litryn_publishing_view view;
            CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK);
            CHECK(view.story_count == 2 && view.style_count == 1 &&
                  view.stories[0].whole.source_entry == 1 &&
                  view.stories[1].whole.source_entry == 2 &&
                  view.styles[0].whole.source_entry == 1);
            litryn_publishing_report_destroy(&graph);
            litryn_library_book_destroy(&book);
            CHECK(!memory.live_count && !memory.metadata_error);
            if (memory.attempts < attempt)
            {
                break; /* No allocation failed: every one was swept. */
            }
            continue;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !book.authored && !book.files);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    /* Uncomposed, the graph refuses rather than drop the files' pages. */
    litryn_publishing_report alone = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank,
                                            &alone) == LITRYN_ERROR_INVALID_ARGUMENT);
    destroy(&f);
    litryn_library_bank_destroy(bank);
    return true;
}

/* A face's file built from its tables: OS/2 (usWeightClass, usWidthClass, fsType, fsSelection),
 * a name table of the given records and, when `axis` is given, an fvar listing that one axis. */
typedef struct name_record
{
    unsigned platform, encoding, language, id;
    const char *text; /* UTF-16BE pairs for Windows, ASCII for Macintosh. */
    size_t length;
} name_record;

static void put16(unsigned char *at, unsigned v)
{
    at[0] = (unsigned char)(v >> 8);
    at[1] = (unsigned char)v;
}

static void put32(unsigned char *at, size_t v)
{
    put16(at, (unsigned)(v >> 16));
    put16(at + 2, (unsigned)(v & 0xffff));
}

static size_t face_file(unsigned char *out, unsigned weight, unsigned width, unsigned type,
                        unsigned selection, const name_record *names, size_t name_count,
                        const char *axis)
{
    const size_t tables = axis ? 3 : 2, os2 = 12 + 16 * tables, name = os2 + 80;
    memset(out, 0, 4096);
    put32(out, 0x00010000);
    put16(out + 4, (unsigned)tables);
    memcpy(out + 12, "OS/2", 4);
    put32(out + 12 + 8, os2);
    put32(out + 12 + 12, 78);
    put16(out + os2 + 4, weight);
    put16(out + os2 + 6, width);
    put16(out + os2 + 8, type);
    put16(out + os2 + 62, selection);
    size_t strings = 0;
    put16(out + name + 2, (unsigned)name_count);
    put16(out + name + 4, (unsigned)(6 + 12 * name_count));
    for (size_t i = 0; i < name_count; ++i)
    {
        unsigned char *record = out + name + 6 + 12 * i;
        put16(record, names[i].platform);
        put16(record + 2, names[i].encoding);
        put16(record + 4, names[i].language);
        put16(record + 6, names[i].id);
        put16(record + 8, (unsigned)names[i].length);
        put16(record + 10, (unsigned)strings);
        memcpy(out + name + 6 + 12 * name_count + strings, names[i].text, names[i].length);
        strings += names[i].length;
    }
    const size_t name_length = 6 + 12 * name_count + strings;
    memcpy(out + 28, "name", 4);
    put32(out + 28 + 8, name);
    put32(out + 28 + 12, name_length);
    size_t end = name + name_length;
    if (axis)
    {
        const size_t fvar = (end + 3) & ~(size_t)3;
        memcpy(out + 44, "fvar", 4);
        put32(out + 44 + 8, fvar);
        put32(out + 44 + 12, 16 + 20);
        put16(out + fvar, 1);
        put16(out + fvar + 4, 16);
        put16(out + fvar + 8, 1);
        put16(out + fvar + 10, 20);
        memcpy(out + fvar + 16, axis, 4);
        end = fvar + 36;
    }
    return end;
}

/* A collection (`ttcf`, version 1) of two face files, each table's offset moved to where its face
 * now lies; its length. */
static size_t collection_of(unsigned char *out, const unsigned char *first, size_t first_length,
                            const unsigned char *second, size_t second_length)
{
    const size_t at[2] = {20, (20 + first_length + 3) & ~(size_t)3};
    const unsigned char *face[2] = {first, second};
    const size_t length[2] = {first_length, second_length};
    memset(out, 0, at[1] + second_length);
    memcpy(out, "ttcf", 4);
    put32(out + 4, 0x00010000u);
    put32(out + 8, 2);
    for (size_t f = 0; f < 2; ++f)
    {
        put32(out + 12 + 4 * f, at[f]);
        memcpy(out + at[f], face[f], length[f]);
        const size_t tables = (size_t)face[f][4] << 8 | face[f][5];
        for (size_t t = 0; t < tables; ++t)
        {
            unsigned char *record = out + at[f] + 12 + 16 * t;
            put32(record + 8, ((size_t)record[8] << 24 | (size_t)record[9] << 16 |
                               (size_t)record[10] << 8 | record[11]) +
                                  at[f]);
        }
    }
    return at[1] + second_length;
}

/* Whether a described face's family name is `want`, written whole. */
static bool family_is(const litryn_font_file_face *face, const char *want)
{
    char *family = malloc(face->family_length + 1);
    bool same = false;
    if (family)
    {
        litryn_font_file_family(face, family);
        same = face->family_length == strlen(want) && !strcmp(family, want);
    }
    free(family);
    return same;
}

/* A font file describes the face a \font declares from it (LANGUAGE "Fonts"): its typographic
 * family, weight, width and style as written, and its licence's embedding permission. */
static bool font_files_describe_their_faces(void)
{
    static unsigned char file[4096];
    /* "Hōuse" in UTF-16BE, with a supplementary-plane letter after it. */
    static const char house16[] = "\0H\x01\x4d\0u\0s\0e\0 \xd8\x35\xdc\x00";
    const name_record names[] = {
        {3, 1, 0x409, 1, "\0H\0o\0u\0s\0e\0 \0L", 14},
        {3, 1, 0x409, 16, house16, sizeof(house16) - 1},
        {1, 0, 0, 1, "Mac Name", 8},
    };
    litryn_font_file_face face;
    size_t length = face_file(file, 300, 3, 0, 0x0001, names, 3, NULL);
    CHECK(litryn_font_file_describe(file, length, 0, &face));
    CHECK(family_is(&face, "H\xc5\x8duse \xf0\x9d\x90\x80"));
    CHECK(face.weight == 300 && face.width == 750 && face.italic &&
          face.embedding == LITRYN_FONT_EMBEDDING_INSTALLABLE);
    /* A variable axis covers its field; 400 and 100% are left unwritten; oblique is italic. */
    length = face_file(file, 600, 7, 0, 0x0200, names + 2, 1, "wght");
    CHECK(litryn_font_file_describe(file, length, 0, &face) && family_is(&face, "Mac Name") &&
          face.weight == 0 && face.width == 1250 && face.italic);
    length = face_file(file, 400, 5, 0, 0, names, 1, "wdth");
    CHECK(litryn_font_file_describe(file, length, 0, &face) && family_is(&face, "House L") &&
          face.weight == 0 && face.width == 0 && !face.italic);
    /* The old hundreds' digit, and a class past 900. */
    length = face_file(file, 7, 5, 0, 0, names, 1, NULL);
    CHECK(litryn_font_file_describe(file, length, 0, &face) && face.weight == 700);
    length = face_file(file, 950, 5, 0, 0, names, 1, NULL);
    CHECK(litryn_font_file_describe(file, length, 0, &face) && face.weight == 900);

    /* fsType: the least restrictive permission set, unless subsetting or outlines are refused. */
    static const struct
    {
        unsigned type;
        litryn_font_embedding embedding;
    } types[] = {
        {0x0000, LITRYN_FONT_EMBEDDING_INSTALLABLE}, {0x0002, LITRYN_FONT_EMBEDDING_RESTRICTED},
        {0x0004, LITRYN_FONT_EMBEDDING_PREVIEW},     {0x0008, LITRYN_FONT_EMBEDDING_EDITABLE},
        {0x0006, LITRYN_FONT_EMBEDDING_PREVIEW},     {0x000c, LITRYN_FONT_EMBEDDING_EDITABLE},
        {0x0100, LITRYN_FONT_EMBEDDING_RESTRICTED},  {0x0208, LITRYN_FONT_EMBEDDING_RESTRICTED},
    };

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i)
    {
        length = face_file(file, 400, 5, types[i].type, 0, names, 1, NULL);
        CHECK(litryn_font_file_embedding(file, length, 0) == types[i].embedding);
        CHECK(litryn_font_file_describe(file, length, 0, &face) &&
              face.embedding == types[i].embedding);
    }
    /* No single face's directory, or no family name: nothing described, installable. */
    length = face_file(file, 400, 5, 0x0002, 0, names, 1, NULL);
    CHECK(!litryn_font_file_describe(file, 20, 0, &face) &&
          litryn_font_file_embedding(file, 20, 0) == LITRYN_FONT_EMBEDDING_INSTALLABLE);
    memcpy(file, "ttcf", 4);
    CHECK(!litryn_font_file_describe(file, length, 0, &face) &&
          litryn_font_file_embedding(file, length, 0) == LITRYN_FONT_EMBEDDING_INSTALLABLE);
    /* A collection: each face described by its index, its tables where the file puts them. */
    static unsigned char faces[2][4096], both[8192];
    const size_t light = face_file(faces[0], 300, 5, 0x0004, 0, names, 1, NULL);
    const size_t bold = face_file(faces[1], 700, 5, 0x0002, 0, names + 2, 1, NULL);
    length = collection_of(both, faces[0], light, faces[1], bold);
    CHECK(litryn_font_file_face_count(both, length) == 2 &&
          litryn_font_file_face_count(faces[0], light) == 1 &&
          !litryn_font_file_face_count(both, 11));
    CHECK(litryn_font_file_describe(both, length, 0, &face) && family_is(&face, "House L") &&
          face.weight == 300 && face.embedding == LITRYN_FONT_EMBEDDING_PREVIEW);
    CHECK(litryn_font_file_describe(both, length, 1, &face) && family_is(&face, "Mac Name") &&
          face.weight == 700 && face.embedding == LITRYN_FONT_EMBEDDING_RESTRICTED);
    CHECK(litryn_font_file_has_table(both, length, 1, "name") &&
          !litryn_font_file_has_table(both, length, 1, "MATH"));
    CHECK(!litryn_font_file_describe(both, length, 2, &face) &&
          !litryn_font_file_describe(faces[0], light, 1, &face));
    /* A collection cut short in its second face's directory describes only the first. */
    const size_t second = (20 + light + 3) & ~(size_t)3;
    CHECK(litryn_font_file_describe(both, second + 8, 0, &face) &&
          !litryn_font_file_describe(both, second + 8, 1, &face));
    /* A family name of any length the name table holds, here 700 letters, is read whole. */
    {
        static char wide[1400], letters[701];
        for (size_t i = 0; i < 700; ++i)
        {
            wide[2 * i + 1] = letters[i] = (char)('a' + i % 26);
        }
        const name_record long_name[] = {{3, 1, 0x409, 1, wide, sizeof(wide)}};
        length = face_file(file, 400, 5, 0, 0, long_name, 1, NULL);
        CHECK(litryn_font_file_describe(file, length, 0, &face) && face.family_length == 700 &&
              family_is(&face, letters));
    }
    const name_record control[] = {{3, 1, 0x409, 1, "\0A\0\x07", 4}};
    length = face_file(file, 400, 5, 0, 0, control, 1, NULL);
    CHECK(!litryn_font_file_describe(file, length, 0, &face));
    CHECK(!litryn_font_file_describe(NULL, 0, 0, &face) &&
          litryn_font_file_embedding(NULL, 0, 0) == LITRYN_FONT_EMBEDDING_INSTALLABLE);
    /* A real face: Tinos Bold Italic. */
    FILE *f = fopen(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-BoldItalic.ttf", "rb");
    CHECK(f != NULL);
    static unsigned char tinos[1 << 20];
    length = fread(tinos, 1, sizeof(tinos), f);
    fclose(f);
    CHECK(litryn_font_file_describe(tinos, length, 0, &face) && family_is(&face, "Tinos") &&
          face.weight == 700 && face.width == 0 && face.italic &&
          face.embedding == LITRYN_FONT_EMBEDDING_INSTALLABLE);
    puts("PASS font files describe their family, fields and embedding permission");
    return true;
}

int main(void)
{
    return paths_are_bounded() && module_keeps_its_own_identity() &&
                   admission_refuses_in_the_library_bytes() && qualified_styles_resolve() &&
                   qualified_value_functions() && library_outlines_arrive_qualified() &&
                   library_values_arrive_whole() && refusals_name_the_declaration() &&
                   faults_cost_themselves() && wrong_commands_cost_themselves() &&
                   bank_reuses_by_digest_and_graphs_retain() && allocation_failure_is_clean() &&
                   staged_images() && book_text_in_own_file() && books_compose_and_fail_cleanly() &&
                   font_files_describe_their_faces()
               ? 0
               : 1;
}
