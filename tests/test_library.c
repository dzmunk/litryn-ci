/* The core-only target links no Lua VM, so reading a library cannot execute anything:
 * each library here also carries Lua that would fail if it ever ran. */
#include "command_fixture.h"
#include "library.h"
#include "typography.h"
#include <stdio.h>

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
    char long_path[300];
    memset(long_path, 'a', sizeof(long_path));
    memcpy(long_path + 300 - 7, ".litryn", 7);
    CHECK(!litryn_library_path_valid((const unsigned char *)long_path, sizeof(long_path)));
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
        {"\\style(a, base: gone)\n", "(a", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-size: true)\n", "true", LITRYN_LIBRARY_DECLARATION},
        /* The paragraph box is not yet a library style's. */
        {"\\style(a, font-size: 9pt, fill: black)\n", "fill:", LITRYN_LIBRARY_DECLARATION},
        /* A text property's value is one it takes, as in a document. */
        {"\\style(a, caps: big)\n", "big", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, tracking: 2pt)\n", "2pt", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, stylistic-sets: [21])\n", "[21]", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, color: nowhere)\n", "nowhere", LITRYN_LIBRARY_DECLARATION},
        /* A text stroke is `none` or a line of paint, width and join; overprint one of its words.
         */
        {"\\style(a, text-stroke: true)\n", "true", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, text-stroke: (dash: [1pt]))\n", "(dash", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, text-stroke: (width: 1em))\n", "(width", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, text-stroke: 1pt)\n", "1pt", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, overprint: true)\n", "true", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, overprint: ink)\n", "ink", LITRYN_LIBRARY_DECLARATION},
        {"\\style(a, font-size: \\lua{return 1})\n", "\\lua{return 1}", LITRYN_LIBRARY_DECLARATION},
        {"\\command(lua){ return nil }\n", "\\command(lua)", LITRYN_LIBRARY_MANIFEST},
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
    CHECK(!local->library && &view.styles[local->base] == lead);
    CHECK(&view.styles[lead->base] == body);
    /* A merged declaration's origin is the \use in the document, never library offsets. */
    CHECK(body->declaration.start == 0 &&
          body->declaration.length == strlen("\\use(house, file: "
                                             "\"styles/house.litryn\")"));
    /* Library paragraph values reach the chain. */
    litryn_authored_handle records[LITRYN_PUBLISHING_STYLE_DEPTH];
    size_t count = 0;
    litryn_publishing_paragraph paragraph;
    CHECK(litryn_publishing_named_style(report.result, f.source, source_id, f.authored,
                                        "house.lead", records, &count, &paragraph) == LITRYN_OK);
    CHECK(count == 2 && !litryn_authored_handle_is_valid(records[0]));
    CHECK(paragraph.specified != 0);
    CHECK(view.resource_count == 0);
    /* A library style is immutable from the document's graph. */
    char edit[256];
    litryn_publishing_style_plan plan;
    CHECK(litryn_publishing_style_paragraph(
              report.result, f.source, source_id, litryn_source_revision(f.source), "house.body",
              LITRYN_PUBLISHING_KEEP_WITH_NEXT, false, (litryn_quantity_length){0}, 1, edit,
              sizeof(edit), &plan) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_publishing_destroy(report.result);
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
    const litryn_quantity_length x = view.frames[0].lengths[LITRYN_PUBLISHING_X];
    const litryn_quantity_length y = view.frames[0].lengths[LITRYN_PUBLISHING_Y];
    CHECK(x.absolute.numerator == 3 && x.absolute.denominator == 4 && !x.em.numerator);
    CHECK(y.absolute.numerator == 1 && y.absolute.denominator == 4);
    litryn_publishing_destroy(report.result);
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
    litryn_publishing_destroy(report.result);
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
        litryn_publishing_destroy(report.result);
        destroy(&f);
    }
    litryn_library_bank_destroy(bank);
    puts("PASS a library's outline arrives qualified");
    return true;
}

/* A library's colours, spot inks, lines, strings and records arrive whole and qualified
 * (LANGUAGE_12 §12 "Names"): its spot ink is the document's ink of that name, once, and a record's
 * fields read as `house.card.width`. Its styles take every text property its document's do. */
static bool library_values_arrive_whole(void)
{
    static const char library[] =
        "\\let(rust: (c: 0%, m: 60%, y: 80%, k: 10%), "
        "gold: (spot: \"Gold\", fallback: (c: 0%, m: 20%, y: 90%, k: 0%)), "
        "rule: (paint: gold, width: 0.5pt), edition: \"Third\", "
        "card: (width: 2in, ink: rust, edge: rule))\n"
        "\\style(label, caps: small, tracking: 0.05em, stylistic-sets: [1, 3], color: gold, "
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
    CHECK(gold && gold->ink.space == LITRYN_INK_SPOT && gold->ink.spot == 0);
    CHECK(rule && rule->kind == LITRYN_PUBLISHING_VALUE_LINE && rule->line.ink.spot == 0);
    CHECK(edition && edition->kind == LITRYN_PUBLISHING_VALUE_STRING &&
          !strcmp(edition->string, "Third"));
    CHECK(width && width->kind == LITRYN_PUBLISHING_VALUE_QUANTITY &&
          &view.values[width->record] == value_named(view.values, view.value_count, "house.card"));
    CHECK(value_named(view.fields, view.field_count, "house.card.edge")->kind ==
          LITRYN_PUBLISHING_VALUE_LINE);
    CHECK(view.frame_count == 1 &&
          view.frames[0].lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator == 2);
    litryn_publishing_destroy(report.result);
    destroy(&f);

    /* Its style's typed properties, read once in its own names. */
    litryn_library_module *m = NULL;
    CHECK(litryn_library_module_create(litryn_allocator_system(), library, strlen(library), &m) ==
          LITRYN_OK);
    const litryn_library_view lv = litryn_library_module_view(m);
    CHECK(lv.problem.outcome == LITRYN_LIBRARY_VALID && lv.style_count == 3);
    const litryn_library_style *label = &lv.styles[0];
    CHECK(label->typed_count == 6 && !strcmp(label->color.spot, "Gold"));
    CHECK(label->lined[0] && !label->lined[2] && !strcmp(label->line_paint[0].spot, "Gold"));
    bool sets = false, caps = false;
    for (size_t k = 0; k < label->typed_count; ++k)
    {
        sets |= label->typed[k].kind == LITRYN_PRESENTATION_STYLISTIC_SETS &&
                label->typed[k].as.choice == 5u; /* Sets 1 and 3. */
        caps |= label->typed[k].kind == LITRYN_PRESENTATION_CAPS && label->typed[k].as.choice == 1u;
    }
    CHECK(sets && caps);
    /* Its text stroke is a line of paint, width and join, its ink the spot's name. */
    const litryn_library_style *outlined = &lv.styles[1], *plain = &lv.styles[2];
    CHECK(outlined->typed_count == 2 && outlined->lined[3] &&
          !strcmp(outlined->line_paint[3].spot, "Gold") &&
          outlined->lines[3].written ==
              (LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN) &&
          outlined->lines[3].width.absolute.numerator != 0);
    CHECK(outlined->typed[1].kind == LITRYN_PRESENTATION_OVERPRINT &&
          outlined->typed[1].as.choice == 3);
    CHECK(plain->typed_count == 2 && !plain->lined[3] && !plain->typed[0].as.boolean &&
          plain->typed[1].as.choice == 0);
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
    destroy(&f);
    static const char two[] = "\\use(house, file: \"styles/house.litryn\")\n"
                              "\\use(other, file: \"styles/other.litryn\")\n";
    CHECK(create(&f, two, 0));
    report = graph(&f, bank);
    CHECK(report.outcome != LITRYN_PUBLISHING_READY &&
          report.hint == LITRYN_PUBLISHING_HINT_LIBRARY_SPOT &&
          report.origin.start == (size_t)(strstr(two, "\\use(other") - two));
    destroy(&f);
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
        litryn_publishing_outcome outcome;
        litryn_publishing_dependency_kind kind;
    } cases[] = {
        {"\\use(x, file: \"gone.litryn\")\n", LITRYN_PUBLISHING_DEPENDENCY,
         LITRYN_PUBLISHING_DEPENDENCY_MISSING},
        {"\\use(x, file: \"../house.litryn\")\n", LITRYN_PUBLISHING_DEPENDENCY,
         LITRYN_PUBLISHING_DEPENDENCY_PATH},
        {"\\use(x, file: \"bad.litryn\")\n", LITRYN_PUBLISHING_DEPENDENCY,
         LITRYN_PUBLISHING_DEPENDENCY_LIBRARY},
        {"\\use(x, file: \"house.litryn\", sha256: \"00000000000000000000000000000000"
         "00000000000000000000000000000000\")\n",
         LITRYN_PUBLISHING_DEPENDENCY, LITRYN_PUBLISHING_DEPENDENCY_PIN},
        {"\\use(x, file: \"house.litryn\")\n\\use(x, file: \"bad.litryn\")\n",
         LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {"\\use(x, file: \"house.litryn\")\n\\use(y, file: \"house.litryn\")\n",
         LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {"\\use(a.b, file: \"house.litryn\")\n", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
        {"\\use(file: \"house.litryn\")\n", LITRYN_PUBLISHING_STRUCTURE,
         LITRYN_PUBLISHING_DEPENDENCY_NONE},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].doc, 0));
        const litryn_publishing_report report = graph(&f, bank);
        CHECK(report.outcome == cases[i].outcome);
        CHECK(report.dependency.kind == cases[i].kind);
        CHECK(!report.result);
        if (cases[i].kind != LITRYN_PUBLISHING_DEPENDENCY_NONE)
        {
            CHECK(report.origin.start == 0 && report.origin.length != 0);
        }
        if (cases[i].kind == LITRYN_PUBLISHING_DEPENDENCY_LIBRARY)
        {
            /* Located in the library's own bytes: its prose starts after two blank lines. */
            CHECK(report.dependency.start == 2 && report.dependency.message);
            CHECK(!strcmp(report.dependency.path, "bad.litryn"));
        }
        destroy(&f);
    }
    /* Without a bank any \use is a missing dependency. */
    fixture f;
    CHECK(create(&f, "\\use(x, file: \"house.litryn\")\n", 0));
    CHECK(graph(&f, NULL).dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING);
    destroy(&f);
    litryn_library_bank_destroy(bank);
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
    litryn_publishing_destroy(before.result);
    litryn_publishing_destroy(after.result);
    destroy(&f);
    /* No library ceiling (ROADMAP D11): past the former 16 every file is admitted; a refused path.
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
            litryn_publishing_destroy(report.result);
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

/* A book (LANGUAGE_12 §7): composed from the bank's modules, each origin in its own file, the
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
                                        f.authored, bank, NULL, NULL, &book, &refusal);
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
            litryn_publishing_destroy(graph.result);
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

int main(void)
{
    return paths_are_bounded() && module_keeps_its_own_identity() &&
                   admission_refuses_in_the_library_bytes() && qualified_styles_resolve() &&
                   qualified_value_functions() && library_outlines_arrive_qualified() &&
                   library_values_arrive_whole() && refusals_name_the_declaration() &&
                   bank_reuses_by_digest_and_graphs_retain() && allocation_failure_is_clean() &&
                   books_compose_and_fail_cleanly()
               ? 0
               : 1;
}
