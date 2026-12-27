static bool same_change(litryn_optimizer_regions_change c, size_t first, size_t end)
{
    return c.first == first && c.end == end;
}

/* What a wrap's blocks and shapes change is the regions they stand in, and with the columns' change
 * one range. Past the regions only the last one's measure is read. */
static bool changed_rooms(void)
{
    enum
    {
        REGIONS = 9
    };

    litryn_paragraph_region regions[REGIONS];
    litryn_u64 shaped[REGIONS] = {0};
    for (size_t i = 0; i < REGIONS; ++i)
        regions[i] = (litryn_paragraph_region){35, 25};
    litryn_paragraph_wrap was[] = {{1, 2, 9, 0, 10, false},
                                   {4, 2, 9, 0, 10, false},
                                   {6, 2, 9, 0, 10, false},
                                   {6, 4, 9, 20, 30, true}};
    litryn_paragraph_wrap now[4];
    memcpy(now, was, sizeof(now));
    litryn_paragraph_flow f = {
        .regions = regions, .region_count = REGIONS, .wraps = was, .wrap_count = 4};
    const litryn_optimizer_regions_change none = {.first = SIZE_MAX};
    litryn_optimizer_region_store s = {0};
    CHECK(litryn_optimizer_region_store_init(&s, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_optimizer_regions_stage(&s, &f) == LITRYN_OK);
    f.wraps = now;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), SIZE_MAX, 0));
    now[1].top = 3;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 4, 5));
    now[1].region = 5; /* From one region to the next. */
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 4, 6));
    now[1] = was[1];
    now[3].column = false;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 6, 7));
    now[3] = was[3];
    f.wrap_count = 3; /* The last taken away. */
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 6, 7));
    f.wrap_count = 0;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 1, 7));
    f.wrap_count = 4;
    f.shaped = shaped;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), SIZE_MAX, 0));
    shaped[3] = 7;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 3, 4));
    CHECK(litryn_optimizer_regions_stage(&s, &f) == LITRYN_OK);
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), SIZE_MAX, 0));
    f.shaped = NULL;
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, none), 3, 4));
    f.shaped = shaped;
    /* The last region's extent moves no text past it, its measure does. */
    regions[REGIONS - 1].extent = 24;
    now[0].left = 1;
    litryn_optimizer_regions_change c = litryn_optimizer_columns_changed(&s, &f);
    CHECK(same_change(c, REGIONS - 2, REGIONS));
    CHECK(!litryn_optimizer_regions_stand(&s, &f, &c, REGIONS - 1) &&
          litryn_optimizer_regions_stand(&s, &f, &c, REGIONS));
    CHECK(same_change(litryn_optimizer_rooms_changed(&s, &f, c), 1, REGIONS));
    regions[REGIONS - 1].measure = 34;
    CHECK(!litryn_optimizer_regions_stand(&s, &f, &c, REGIONS));
    litryn_optimizer_region_store_destroy(&s);
    return true;
}

/* A page inserted at 5 reverses the side through 10. The next boundary
 * restores the original phase. The final four samples repeat two sides. */
static bool repeated_regions(void)
{
    const litryn_paragraph_region_range old[] = {{0, 0, 2}};
    const litryn_paragraph_region_range ranges[] = {{0, 0, 2}, {5, 2, 2}, {11, 4, 4}};
    const litryn_paragraph_region samples[] = {{35, 25}, {65, 26}, {35, 25}, {65, 26},
                                               {65, 26}, {35, 25}, {65, 26}, {35, 25}};
    const unsigned char starts[] = {7, 11, 7, 11, 11, 7, 11, 7};
    const unsigned char kinds[] = {0, 4, 0, 4, 4, 0, 4, 0};
    const litryn_layout_unit lengths[] = {0, 14, 0, 14, 14, 0, 14, 0};
    const litryn_layout_unit metrics[] = {10, 8};
    litryn_paragraph_flow f = {.regions = samples,
                               .region_map = {old, 1},
                               .vertical = region_height,
                               .region_starts = starts,
                               .first_kinds = kinds,
                               .first_lengths = lengths,
                               .first_metrics = metrics,
                               .first_count = 1};
    litryn_optimizer_region_store a = {0}, b = {0};
    CHECK(litryn_optimizer_region_store_init(&a, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_optimizer_region_store_init(&b, litryn_allocator_system()) == LITRYN_OK);
    const size_t sizes[] = {17, 103, 264, 100000001};
    for (size_t k = 0; k < sizeof(sizes) / sizeof(*sizes); ++k)
    {
        f.region_count = sizes[k];
        f.region_map = (litryn_paragraph_region_map){old, 1};
        CHECK(litryn_optimizer_regions_stage(&a, &f) == LITRYN_OK);
        /* Text in a region reads the extent of the one after it. */
        f.region_map = (litryn_paragraph_region_map){ranges, 3};
        litryn_optimizer_regions_change c = litryn_optimizer_columns_changed(&a, &f);
        CHECK(c.first == 4 && c.end == 11);
        CHECK(litryn_optimizer_regions_stage(&b, &f) == LITRYN_OK);
        CHECK(b.count == sizes[k] && b.ranges.length == 3 && b.samples.length == 8);
        c = litryn_optimizer_columns_changed(&b, &f);
        CHECK(c.first == SIZE_MAX && litryn_optimizer_regions_stand(&b, &f, &c, 0));
        /* The last one taken away: where it is higher than the one before it, text anywhere may
         * have gone on to it. */
        const size_t last = --f.region_count;
        c = litryn_optimizer_columns_changed(&b, &f);
        CHECK(c.first == (litryn_optimizer_region_at(&b, last)->extent == 26 ? 0 : last - 1) &&
              c.end == SIZE_MAX && !litryn_optimizer_regions_stand(&b, &f, &c, last));
    }
    litryn_optimizer_region_store_destroy(&a);
    litryn_optimizer_region_store_destroy(&b);
    f.region_count = 17;
    for (size_t fail = 1; fail <= 2; ++fail)
    {
        test_allocator_state mem = {.fail_on_attempt = fail};
        litryn_optimizer_region_store trial = {0};
        CHECK(litryn_optimizer_region_store_init(&trial, test_allocator_make(&mem)) == LITRYN_OK);
        CHECK(litryn_optimizer_regions_stage(&trial, &f) == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_optimizer_region_store_destroy(&trial);
        CHECK(!mem.live_count && !mem.metadata_error);
    }
    litryn_paragraph_region expanded[17];
    unsigned char pages[17], flags[17];
    litryn_layout_unit offsets[17];
    for (size_t i = 0; i < 17; ++i)
    {
        const bool right = (i % 2 != 0) != (i >= 5 && i < 11);
        expanded[i] = right ? (litryn_paragraph_region){65, 26} : (litryn_paragraph_region){35, 25};
        pages[i] = right ? 11 : 7;
        flags[i] = right ? LITRYN_FLOW_FIRST_LENGTH : 0;
        offsets[i] = right ? 14 : 0;
    }
    litryn_paragraph_flow flat = f;
    flat.region_map = (litryn_paragraph_region_map){0};
    flat.regions = expanded;
    flat.region_starts = pages;
    flat.first_kinds = flags;
    flat.first_lengths = offsets;
    setup s = {0};
    backend backend_data = {.concat = true};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, "a\\newline()b\\newline()c\\newline()d", 0, &backend_data,
                  LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    litryn_paragraph_optimizer_request q = request(&s, h, &backend_data, &p, 35);
    const unsigned char side = 5;
    f.break_before = flat.break_before = &side;
    f.break_count = flat.break_count = 1;
    size_t floor = 0;
    f.start_regions = flat.start_regions = &floor;
    f.start_region_count = flat.start_region_count = 1;
    litryn_paragraph_reuse *store;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &store) == LITRYN_OK);
    for (floor = 0; floor < 17; ++floor)
    {
        litryn_paragraph_optimizer_report ref, actual;
        litryn_paragraph_optimizer_view x, y;
        q.flow = &flat;
        CHECK(optimize(&q, &ref, &x));
        q.flow = &f;
        litryn_paragraph_optimizer_request warm = q;
        warm.reuse = store;
        static const unsigned char id[] = "repeated columns";
        warm.reuse_identity = id;
        warm.reuse_identity_length = sizeof(id);
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &warm, NULL,
                                                           &actual) == LITRYN_OK &&
              actual.result);
        CHECK(litryn_paragraph_optimizer_get(actual.result, &y) == LITRYN_OK &&
              value_fingerprint(&x) == value_fingerprint(&y));
        litryn_paragraph_optimizer_destroy(ref.result);
        litryn_paragraph_optimizer_destroy(actual.result);
    }
    litryn_paragraph_reuse_destroy(store);
    floor = 0;
    const litryn_paragraph_region_range invalid[][2] = {
        {{1, 0, 1}, {5, 1, 1}}, {{0, 0, 0}, {5, 0, 2}},  {{0, 0, 6}, {5, 6, 1}},
        {{0, 0, 2}, {5, 1, 2}}, {{0, 0, 2}, {17, 2, 1}}, {{0, 0, 1}, {0, 1, 1}}};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
    {
        f.region_map = (litryn_paragraph_region_map){invalid[i], 2};
        litryn_paragraph_optimizer_report r;
        CHECK(litryn_paragraph_optimizer_build(litryn_allocator_system(), &q, &r) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* Each right-aligned span begins in the second column of its frame.
     * Its explicit baseline is 14 units down, two past the line's ascent.
     * All four bands must use that column's baseline. */
    const litryn_paragraph_region_range frames = {0, 0, 3};
    const litryn_paragraph_region cols[] = {{35, 25}, {35, 25}, {35, 25}};
    const unsigned char frame_starts[] = {3, 0, 0};
    const unsigned span = 2;
    const bool right = true;
    const litryn_layout_unit width = 70;
    f = (litryn_paragraph_flow){.regions = cols,
                                .region_count = 12,
                                .region_map = {&frames, 1},
                                .region_starts = frame_starts,
                                .vertical = region_height,
                                .first_kinds = kinds,
                                .first_lengths = lengths,
                                .first_metrics = metrics,
                                .first_count = 1,
                                .span_count = 1,
                                .span_columns = &span,
                                .span_right = &right,
                                .span_measures = &width};
    litryn_paragraph_optimizer_report spans;
    litryn_paragraph_optimizer_view view;
    CHECK(optimize(&q, &spans, &view) && view.line_count == 4 && view.region_count == 4);
    for (size_t i = 0; i < view.line_count; ++i)
    {
        const litryn_paragraph_flow_line placed =
            litryn_paragraph_optimizer_line_at(view.result, i).flow;
        CHECK(placed.region == i && placed.block_start == 2 && view.bands[i].first_column == 1);
    }
    litryn_paragraph_optimizer_destroy(spans.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}

/* A line of 20, or where it holds a Q, by its leading, of 40. */
static litryn_result leading_height(void *user, const litryn_line_compose_view *v, size_t line,
                                    litryn_paragraph_vertical *out)
{
    const litryn_result status = region_height(user, v, line, out);
    const litryn_layout_unit parts = out->above > 12 ? 2 : 1;
    *out =
        (litryn_paragraph_vertical){.above = 12 * parts, .below = 8 * parts, .leading = 20 * parts};
    return status;
}

/* A column's first line stands with its baseline by its own leading (LITRYN_FLOW_FIRST_LEADING),
 * not its paragraph's: below the first column's a line of 20, a larger one below the second's. */
static bool leading_first_lines(void)
{
    setup s = {0};
    backend b = {.concat = true};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, "a\\newline()b\\newline()Q\\newline()d", 0, &b, LITRYN_TYPESETTING_LTR));
    litryn_hyphenation_result *h;
    CHECK(hyphenate(&s, &l, &h));
    const litryn_paragraph_region regions[] = {{35, 50}, {35, 100}};
    const unsigned char kinds[] = {LITRYN_FLOW_FIRST_LEADING, LITRYN_FLOW_FIRST_LEADING};
    const litryn_layout_unit lengths[2] = {0};
    const litryn_layout_unit metrics[2] = {0};
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = 2,
                                        .vertical = leading_height,
                                        .first_kinds = kinds,
                                        .first_lengths = lengths,
                                        .first_metrics = metrics,
                                        .first_count = 1};
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 35);
    q.flow = &flow;
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    CHECK(optimize(&q, &r, &v) && v.line_count == 4);

    const struct
    {
        size_t region;
        litryn_layout_unit top, leading;
    } expected[] = {{0, 8, 20}, {0, 28, 20}, {1, 16, 40}, {1, 56, 20}};

    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_paragraph_flow_line placed =
            litryn_paragraph_optimizer_line_at(v.result, i).flow;
        CHECK(placed.region == expected[i].region && placed.block_start == expected[i].top &&
              placed.leading == expected[i].leading);
    }
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    puts("PASS a column's first line by its own leading");
    return true;
}
