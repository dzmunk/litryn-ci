/* `hyphenate-across` (LANGUAGE §6): how short texts are set whose words may break after every
 * third letter, in regions a few lines high: a letter, a space and a hyphen are 10, 10 and 5 wide,
 * and a line that nothing stretches or shortens within its tolerance is worse set. */

enum
{
    ACROSS_REGIONS = 4,
    ACROSS_SET = 160,
    /* Of litryn_paragraph_flow.region_starts: a region that opens a page, a left or a right one. */
    PAGE = 3,
    LEFT = 7,
    RIGHT = 11
};

typedef struct across_case
{
    const char *name, *text;
    litryn_layout_unit measure;
    unsigned char high[ACROSS_REGIONS];   /* The lines each region holds. */
    unsigned char narrower;               /* The regions a letter narrower, a bit each. */
    unsigned char starts[ACROSS_REGIONS]; /* litryn_paragraph_flow.region_starts. */
    unsigned char before, after;          /* The fewest lines on each side of a split. */
    int64_t stretch;                      /* Of a space; zero for ragged text. */
    unsigned lanes;                       /* Its lines go through as many in each region. */
    /* Its lines where a hyphen may end every region, none, and all but one before a page turn
     * (NULL: as every): '-' for an automatic hyphen, '/' before a line in the same region, ':' in
     * its next lane and '|' in a later region. */
    const char *set[3];
} across_case;

/* With `store`, as an edit sets it, from what the last text set there was found to be. */
static bool across_set(const across_case *c, unsigned char across, litryn_paragraph_reuse *store,
                       char set[ACROSS_SET])
{
    litryn_paragraph_region regions[ACROSS_REGIONS];
    for (size_t i = 0; i < ACROSS_REGIONS; ++i)
        regions[i] = (litryn_paragraph_region){
            .measure =
                (c->lanes ? c->measure * c->lanes : c->measure) - (c->narrower >> i & 1u ? 10 : 0),
            .extent = c->high[i] ? 20 * (litryn_layout_unit)c->high[i] * FREE_UNIT : FREE_UNIT};
    const litryn_paragraph_keep keep = {.minimum_before = c->before, .minimum_after = c->after};
    free_flow sized = {0};
    const litryn_paragraph_flow flow = {.regions = regions,
                                        .region_count = ACROSS_REGIONS,
                                        .vertical = free_height,
                                        .vertical_user = &sized,
                                        .vertical_intrinsic = free_certify,
                                        .region_starts = c->starts,
                                        .keeps = &keep,
                                        .keep_count = 1,
                                        .split_lanes = c->lanes ? &c->lanes : NULL,
                                        .split_measures = c->lanes ? &c->measure : NULL,
                                        .split_count = c->lanes != 0};
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    spacing p = {.stretch = c->stretch};
    size_t every = 3;
    CHECK(prepare(&s, c->text, 0, &b, LITRYN_TYPESETTING_LTR));
    const litryn_hyphenation_request points = {
        .linebreak = s.breaks.result, .provider = provide_every, .provider_user = &every};
    litryn_hyphenation_report h;
    CHECK(litryn_hyphenation_discover(litryn_allocator_system(), &points, &h) == LITRYN_OK &&
          h.result);
    litryn_paragraph_optimizer_request q = request(&s, h.result, &b, &p, regions[0].measure);
    q.flow = &flow;
    q.scoring.across = across;
    q.start_aligned = !c->stretch;
    q.spacing_policy = c->stretch ? q.spacing_policy : NULL;
    litryn_paragraph_optimizer_report r;
    litryn_paragraph_optimizer_view v;
    if (store)
    {
        static const unsigned char identity[] = "hyphens at a region's end";
        q.reuse = store;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        const litryn_paragraph_interactive_options with = {.spacing_intrinsic = intrinsic,
                                                           .spacing_intrinsic_user = &p,
                                                           .discretionary_intrinsic =
                                                               certify_bounded,
                                                           .discretionary_intrinsic_user = &b};
        CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &with,
                                                           &r) == LITRYN_OK &&
              r.result && litryn_paragraph_optimizer_get(r.result, &v) == LITRYN_OK);
    }
    else
    {
        CHECK(optimize(&q, &r, &v) && differential(&q, true, false, NULL));
    }
    size_t n = 0;
    litryn_paragraph_flow_line from = {0};
    for (size_t i = 0; i < v.line_count; ++i)
    {
        const litryn_paragraph_optimizer_line l = litryn_paragraph_optimizer_line_at(v.result, i);
        if (i)
            set[n++] = l.flow.region != from.region ? '|' : l.flow.lane != from.lane ? ':' : '/';
        from = l.flow;
        CHECK(n + l.selected.visible_end - l.selected.logical_start + 3 < ACROSS_SET);
        for (size_t k = l.selected.logical_start; k < l.selected.visible_end; ++k)
            set[n++] = c->text[k];
        n -= n && set[n - 1] == ' ';
        if (l.selected.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
            set[n++] = '-';
    }
    set[n] = 0;
    litryn_paragraph_optimizer_destroy(r.result);
    litryn_hyphenation_destroy(h.result);
    cleanup(&s);
    return true;
}

static bool hyphens_across_regions(void)
{
    static const across_case cases[] = {
        {.name = "a word goes whole to the next column",
         .text = "aaaa bbbb ccccc dddddd eeee",
         .measure = 200,
         .high = {1, 2, 2, 2},
         .set = {"aaaa bbbb ccccc ddd-|ddd eeee", "aaaa bbbb ccccc|dddddd eeee"}},
        {.name = "pages that face none",
         .text = "aaaa bbbb ccccc dddddd eeee",
         .measure = 200,
         .high = {1, 2, 2, 2},
         .starts = {PAGE, PAGE, PAGE, PAGE},
         .set = {"aaaa bbbb ccccc ddd-|ddd eeee", "aaaa bbbb ccccc|dddddd eeee",
                 "aaaa bbbb ccccc|dddddd eeee"}},
        {.name = "from a right page to a left one",
         .text = "aa bb ccccc ddddddddd",
         .measure = 190,
         .high = {1, 2, 1, 9},
         .starts = {RIGHT, LEFT, RIGHT, LEFT},
         .before = 3,
         .stretch = 20,
         .set = {"aa bb ccccc dddddd-|ddd", "aa bb ccccc ddd-|dddddd", "aa bb ccccc ddd-|dddddd"}},
        {.name = "from a left page to the right one it faces",
         .text = "aa bb ccccc ddddddddd",
         .measure = 190,
         .high = {1, 2, 1, 9},
         .starts = {LEFT, RIGHT, LEFT, RIGHT},
         .before = 3,
         .stretch = 20,
         .set = {"aa bb ccccc dddddd-|ddd", "aa bb ccccc ddd-|dddddd", "aa bb ccccc dddddd-|ddd"}},
        {.name = "a page turn behind a region that holds nothing",
         .text = "aaaaaaaa bbbbbb ccc",
         .measure = 80,
         .high = {1, 1, 0, 9},
         .starts = {PAGE, 0, PAGE, 0},
         .after = 2,
         .set = {"aaaaaa-|aa bbb-|bbb ccc", "aaaaaaaa|bbbbbb|ccc", "aaaaaaaa|bbbbbb|ccc"}},
        {.name = "a hyphen that keeps a line from being stretched too far stays",
         .text = "a bbbbbbbbbb",
         .measure = 90,
         .high = {1, 9, 9, 9},
         .before = 2,
         .after = 2,
         .stretch = 20,
         .set = {"a bbbbbb-|bbbb"}},
        {.name = "a hyphen that keeps a word in its column stays",
         .text = "a bbbbbbbbbb",
         .measure = 80,
         .high = {1, 9, 9, 9},
         .before = 3,
         .after = 1,
         .stretch = 5,
         .set = {"a bbb-|bbbbbbb"}},
        {.name = "a line after a split is as many as asked for",
         .text = "aaaaaaaaa bbbbbb ccccccc",
         .measure = 90,
         .high = {2, 3, 1, 9},
         .before = 1,
         .after = 1,
         .stretch = 10,
         .set = {"aaaaaa-/aaa bbb-|bbb ccc-/cccc", "aaaaaaaaa/bbbbbb|ccccccc"}},
        {.name = "a hyphen that keeps two lines after a split stays",
         .text = "aaaaaaaaa bbbbbb ccccccc",
         .measure = 90,
         .high = {2, 3, 1, 9},
         .before = 1,
         .after = 2,
         .stretch = 10,
         .set = {"aaaaaa-/aaa bbb-|bbb ccc-/cccc"}},
        {.name = "on to a narrower column, a line after a split",
         .text = "aaaaaaaaa bbbbb ccccccccc dddddd ee",
         .measure = 100,
         .high = {3, 0, 2, 9},
         .narrower = 1u << 2,
         .before = 2,
         .after = 1,
         .stretch = 10,
         .set = {"aaaaaa-/aaa bbb-/bb cccccc-|ccc ddd-/ddd ee",
                 "aaaaaa-/aaa bbbbb/ccccccccc|dddddd ee"}},
        {.name = "on to a narrower column, two lines after a split",
         .text = "aaaaaaaaa bbbbb ccccccccc dddddd ee",
         .measure = 100,
         .high = {3, 0, 2, 9},
         .narrower = 1u << 2,
         .before = 2,
         .after = 2,
         .stretch = 10,
         .set = {"aaaaaa-/aaa bbb-/bb cccccc-|ccc ddd-/ddd ee"}},
        {.name = "lanes are no columns",
         .text = "a b ccccccccc dddddd eeeeeee f",
         .measure = 90,
         .high = {1, 3, 1, 9},
         .before = 2,
         .after = 2,
         .stretch = 25,
         .lanes = 2,
         .set = {"a b:cccccc-|ccc ddd-/ddd eee-:eeee f", "a b:ccccccccc|dddddd:eeeeeee f"}},
        {.name = "what the first try may not take the second does not either",
         .text = "aaaaaa b cccc ddddddddd eeeeeeee",
         .measure = 110,
         .high = {0, 3, 2, 9},
         .after = 2,
         .set = {"aaaaaa b/cccc ddd-|dddddd eee-/eeeee", "aaaaaa/b cccc|ddddddddd/eeeeeeee"}},
    };

    enum
    {
        CASES = sizeof(cases) / sizeof(*cases)
    };

    /* Each by itself; then as edits, each case under one rule after another and each rule over one
     * case after another. */
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &store) == LITRYN_OK);
    for (size_t i = 0; i < 9 * CASES; ++i)
    {
        const size_t k = i % (3 * CASES);
        const bool over = i >= 6 * CASES;
        const across_case *c = &cases[over ? k % CASES : k / 3];
        const unsigned char rule = (unsigned char)(over ? k / CASES : k % 3);
        const char *expected = c->set[rule] ? c->set[rule] : c->set[0];
        char set[ACROSS_SET];
        CHECK(across_set(c, rule, i < 3 * CASES ? NULL : store, set));
        if (strcmp(set, expected))
            fprintf(stderr, "%s, %u: %s, not %s\n", c->name, rule, set, expected);
        CHECK(!strcmp(set, expected));
    }
    litryn_paragraph_reuse_destroy(store);
    printf("PASS hyphens at a region's end\n");
    return true;
}
