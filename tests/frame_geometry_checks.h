#ifndef LITRYN_FRAME_GEOMETRY_CHECKS_H
#define LITRYN_FRAME_GEOMETRY_CHECKS_H

/* Edits of a frame's lengths. Included by test_publishing.c after what it reads and edits a source
 * with. */

/* Every edge of a frame's inset. */
#define INSET (0xfu << LITRYN_PUBLISHING_INSET_TOP)

static bool combined_geometry(void)
{
    const char text[] =
        "\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\frame(f,inset:1in,height:8in,width:3in,x:1in,y:1in,gutter:0in,columns:1)\n"
        "}\n"
        "\n"
        "\\story(s,through:[f],){Text.}\n"
        "\n"
        "\n";
    fixture f = {0};
    CHECK(prepare(&f, text));
    litryn_publishing_report report;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS] = {0};
    values[LITRYN_PUBLISHING_WIDTH] =
        (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
    for (size_t k = LITRYN_PUBLISHING_INSET_TOP; k <= LITRYN_PUBLISHING_INSET_LEFT; ++k)
    {
        values[k] = (litryn_quantity_length){.absolute = {1, 2, false}, .em = {0, 1, false}};
    }
    char bytes[128];
    memset(bytes, '!', sizeof(bytes));
    litryn_publishing_geometry_plan plan = {.count = 99}, sentinel = plan;
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           1u << LITRYN_PUBLISHING_WIDTH, values, bytes,
                                           sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    /* Typed in inches (from bit 16), so written in them. */
    const unsigned fields =
        (1u << LITRYN_PUBLISHING_WIDTH) | INSET | (LITRYN_PUBLISHING_UNIT_IN << 16);
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields | (LITRYN_PUBLISHING_UNIT_COUNT << 16), values,
                                           bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Three edges of an inset, or four that differ, are no change it writes. */
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields & ~(1u << LITRYN_PUBLISHING_INSET_LEFT), values,
                                           bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* One edit, from the first byte that changes to the last: one byte short refuses, its size
     * does. */
    const size_t span = strlen("0.5in,height:8in,width:2in");
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, span - 1, &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_LIMIT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, span, &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_OK);
    plan = sentinel;
    memset(bytes, '!', sizeof(bytes));
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_OK);
    CHECK(plan.count == 1 && plan.edit.start == (size_t)(strstr(text, "inset:1in") - text) + 6 &&
          plan.edit.delete_length == strlen("1in,height:8in,width:3in") &&
          plan.edit.insert_length == span &&
          !memcmp(plan.edit.insert, "0.5in,height:8in,width:2in", span));
    CHECK(litryn_source_apply(f.source, 1, &plan.edit, plan.count) == LITRYN_OK);
    char changed[1024];
    size_t length = litryn_source_length(f.source);
    CHECK(length < sizeof(changed));
    CHECK(litryn_source_copy(f.source, 2, 0, length, changed) == LITRYN_OK);
    changed[length] = 0;
    CHECK(outcome(changed, LITRYN_PUBLISHING_READY));
    litryn_publishing_report_destroy(&report);
    destroy(&f);

    char commented[1024];
    size_t prefix = (size_t)(strstr(text, "inset:1in") - text) + 6;
    memcpy(commented, text, prefix);
    strcpy(commented + prefix, "(1in +\n-- keep\n0in)");
    strcat(commented, text + prefix + 3);
    f = (fixture){0};
    CHECK(prepare(&f, commented));
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source,
                                            (litryn_source_id){91}, f.authored, NULL, NULL,
                                            &report) == LITRYN_OK &&
          report.result);
    plan = sentinel;
    memset(bytes, '!', sizeof(bytes));
    CHECK(litryn_publishing_frame_geometry(report.result, f.source, (litryn_source_id){91}, 1, "f",
                                           fields, values, bytes, sizeof(bytes), &plan,
                                           LITRYN_FORM_EXACT) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(!memcmp(&plan, &sentinel, sizeof(plan)) && bytes[0] == '!');
    litryn_publishing_report_destroy(&report);
    destroy(&f);
    return true;
}

/* Each edge of a frame's inset: its own over its styles', and one edge or all four written. */
static bool inset_edges(void)
{
#define INSET_PAGE(options) \
    "\\style(for: \\frame, inset: (top: 1in, left: 2in))\n" \
    "\\style(card, inset: (left: 1in, bottom: 0.5in))\n" \
    "\\page(p, width: 9in, height: 9in){\n" \
    "  \\frame(f, x: 0in, y: 0in, width: 8in, height: 8in" options "){Words.}\n}\n"

    enum
    {
        ALL = 4 /* Every edge alike. */
    };

    static const struct
    {
        const char *options;
        litryn_u64 eighths[4]; /* What each edge is, in eighths of an inch. */
        unsigned edge;         /* The one changed to a quarter of an inch, or ALL. */
        const char *written;   /* The options then. */
    } cases[] = {
        {"", {8, 0, 0, 16}, 1, ", inset: (right: 0.25in)"},
        {"", {8, 0, 0, 16}, ALL, ", inset: 0.25in"},
        {", style: card", {8, 0, 4, 8}, 0, ", style: card, inset: (top: 0.25in)"},
        {", style: card, inset: (bottom: 1in)",
         {8, 0, 8, 8},
         2,
         ", style: card, inset: (bottom: 0.25in)"},
        {", inset: 1in",
         {8, 8, 8, 8},
         3,
         ", inset: (top: 1in, right: 1in, bottom: 1in, left: 0.25in)"},
        {", inset: (top: 0.25in, right: 1in, bottom: 0.25in, left: 0.25in)",
         {2, 8, 2, 2},
         1,
         ", inset: 0.25in"},
        {", inset: (right: 1in)", {8, 8, 0, 16}, ALL, ", inset: 0.25in"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char text[1024];
        char wanted[1024];
        snprintf(text, sizeof(text), INSET_PAGE("%s"), cases[i].options);
        snprintf(wanted, sizeof(wanted), INSET_PAGE("%s"), cases[i].written);
        fixture f = {0};
        CHECK(prepare(&f, text));
        litryn_publishing_report r = {0};
        litryn_publishing_view v;
        CHECK(build_named_files(&f, text, &r) && r.result);
        CHECK(litryn_publishing_get(r.result, &v) == LITRYN_OK);
        litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS];
        memcpy(values, litryn_publishing_frame_at(v.order, 0).definition->lengths, sizeof(values));
        const unsigned fields =
            cases[i].edge == ALL ? INSET : 1u << (LITRYN_PUBLISHING_INSET_TOP + cases[i].edge);
        for (size_t e = 0; e < 4; ++e)
        {
            litryn_quantity_length *const at = &values[LITRYN_PUBLISHING_INSET_TOP + e];
            if (at->absolute.numerator * 8 != cases[i].eighths[e] * at->absolute.denominator)
            {
                fprintf(stderr, "inset case %zu, edge %zu\n", i, e);
                CHECK(false);
            }
            if (cases[i].edge == ALL || cases[i].edge == e)
            {
                at->absolute = (litryn_quantity_rational){1, 4, false};
            }
        }
        char bytes[1024];
        litryn_publishing_geometry_plan plan;
        CHECK(litryn_publishing_frame_geometry(r.result, f.source, (litryn_source_id){91}, 1, "f",
                                               fields, values, bytes, sizeof(bytes), &plan,
                                               LITRYN_FORM_EXACT) == LITRYN_OK);
        CHECK(plan.count == 1 && readable_apply(&f, &plan.edit, plan.count, wanted, NULL));
        litryn_publishing_destroy(r.result);
        destroy(&f);
    }
#undef INSET_PAGE
    puts("PASS a frame's inset by edge: over its styles', and one edge or all four written");
    return true;
}

#endif
