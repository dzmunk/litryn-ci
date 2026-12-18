#ifndef LITRYN_FONT_MARGIN_CHECKS_H
#define LITRYN_FONT_MARGIN_CHECKS_H
#ifdef LITRYN_TEXT_OPTIMIZER

/* Optical margin alignment from a face's own margin data (TEXT_COMPOSITION "Optical margin
 * alignment"): the margin fixture (tests/fonts/margin-bounds) lists `lfbd` and `rtbd` amounts for
 * some glyphs; each edge it lists hangs by its amount as a share of the cluster's advance, an edge
 * it does not list takes microtype's, and Tinos, which has neither feature, reads nothing. */

/* A provider whose "Tinos" is the margin fixture in every role, or Tinos itself. */
static bool margin_fonts(test_allocator_state *a, bool bounds, litryn_font_opentype **out)
{
    if (!bounds)
    {
        return open_fonts(a, out, 0);
    }
    litryn_vector file;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/margin-bounds/MarginBounds-Regular.ttf",
                       &file));
    litryn_font_resource resources[4];
    for (size_t i = 0; i < 4; ++i)
    {
        resources[i] = (litryn_font_resource){.bytes = file.data, .length = file.length};
    }
    CHECK(litryn_font_opentype_create(test_allocator_make(a), UINT64_MAX, "Tinos", 5, resources,
                                      (litryn_font_resource_limits){4, 4000000, 8000000},
                                      out) == LITRYN_OK);
    litryn_vector_destroy(&file);
    return true;
}

typedef struct margin_line
{
    size_t paragraph;
    litryn_layout_unit left, right, origin, advance;
    litryn_margin_protrusion_source left_source, right_source;
} margin_line;

/* Each allocation of a layout with the fixture's margin data failing in turn, the provider's
 * reading of the face's features (phase 0) and then the layout's own (phase 1): each refuses
 * without leaking, and a layout that succeeds sets `expect`'s hangs. */
static bool margin_failures(const litryn_text_layout_request *base, const margin_line *expect,
                            size_t count)
{
    for (int phase = 0; phase < 2; ++phase)
    {
        for (size_t n = 1;; ++n)
        {
            test_allocator_state fonts_memory = {0};
            test_allocator_state memory = {0};
            litryn_font_opentype *fonts;
            CHECK(margin_fonts(&fonts_memory, true, &fonts));
            if (phase)
            {
                memory.fail_on_attempt = n;
            }
            else
            {
                fonts_memory.fail_on_attempt = fonts_memory.attempts + n;
            }
            litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
            litryn_text_layout_request q = layout_input(base->items, fonts, &hb);
            q.face_margins = litryn_font_opentype_face_margins;
            q.face_margins_user = fonts;
            q.frames = base->frames;
            q.composition = base->composition;
            q.protrusion_tables = base->protrusion_tables;
            q.page_extent = 0;
            litryn_text_layout_report report;
            const litryn_result r = litryn_text_layout(test_allocator_make(&memory), &q, &report);
            const bool reached = phase ? memory.attempts >= n
                                       : fonts_memory.attempts >= fonts_memory.fail_on_attempt;
            if (r == LITRYN_OK && report.display)
            {
                litryn_text_display_view view;
                CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK &&
                      view.line_count == count);
                for (size_t i = 0; i < count; ++i)
                {
                    CHECK(litryn_text_display_line_placed(&view, i)->left_protrusion ==
                              expect[i].left &&
                          litryn_text_display_line_placed(&view, i)->right_protrusion ==
                              expect[i].right &&
                          litryn_text_display_line_placed(&view, i)->left_source ==
                              expect[i].left_source &&
                          litryn_text_display_line_placed(&view, i)->right_source ==
                              expect[i].right_source);
                }
                litryn_text_display_destroy(report.display);
            }
            else
            {
                CHECK(r != LITRYN_OK && reached);
            }
            litryn_font_opentype_destroy(fonts);
            CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
                  !fonts_memory.metadata_error);
            if (!reached)
            {
                break;
            }
        }
    }
    return true;
}

/* The lines of `body`, set in a 4in frame at 12pt with `styles`; with `sweep`, its allocation
 * failures too (margin_failures). */
static bool margin_layout_with(bool bounds, const char *styles, const char *body, bool sweep,
                               margin_line *out, size_t *count)
{
    char source[2048];
    const int n = snprintf(source, sizeof(source),
                           "\\style(basic, font-family:\"Tinos\",font-size:12pt%s)\n"
                           "\\document(style: basic)\n"
                           "\\page(p,width:6in,height:6in,bleed:0in){\n"
                           "  \\frame(f,x:1in,y:1in,width:4in,height:4in,inset:0in,gutter:0in)\n"
                           "}\n"
                           "\\story(s,through:[f]){%s}\n",
                           styles, body);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_document_request dq = document_request(&f);
    dq.document.publishing = graph.result;
    litryn_document_report document;
    CHECK(litryn_document_evaluate(litryn_allocator_system(), &dq, &document) == LITRYN_OK &&
          document.result);
    litryn_composition_spec policy;
    CHECK(litryn_document_composition(document.result, &policy) == LITRYN_OK);
    test_allocator_state fonts_memory = {0};
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(margin_fonts(&fonts_memory, bounds, &fonts));
    litryn_typesetting_harfbuzz_context hb = {.allocator = test_allocator_make(&memory)};
    litryn_text_layout_request q = layout_input(
        litryn_content_realization_items(litryn_document_realization(document.result)), fonts, &hb);
    q.face_margins = litryn_font_opentype_face_margins;
    q.face_margins_user = fonts;
    litryn_text_layout_frames frames = {.publishing = graph.result};
    q.frames = &frames;
    q.composition = &policy;
    q.protrusion_tables = litryn_document_protrusion_tables(document.result);
    q.page_extent = 0;
    litryn_text_layout_report report;
    CHECK(litryn_text_layout(test_allocator_make(&memory), &q, &report) == LITRYN_OK &&
          report.display && report.phase == LITRYN_TEXT_LAYOUT_READY);
    litryn_text_display_view view;
    CHECK(litryn_text_display_get(report.display, &view) == LITRYN_OK && view.line_count <= 16);
    for (size_t i = 0; i < view.line_count; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&view, i);
        out[i] = (margin_line){l.paragraph,     l.left_protrusion,        l.right_protrusion,
                               l.inline_origin, l.logical_inline_advance, l.left_source,
                               l.right_source};
    }
    *count = view.line_count;
    /* A plan store's second layout takes the first's plans and sets the same records. */
    litryn_paragraph_reuse *reuse;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &reuse) == LITRYN_OK);
    litryn_text_layout_request kept = q;
    kept.reuse = reuse;
    kept.verify_reuse = true;
    for (int pass = 0; pass < 2; ++pass)
    {
        litryn_text_layout_report warm;
        CHECK(litryn_text_layout(test_allocator_make(&memory), &kept, &warm) == LITRYN_OK &&
              warm.display);
        litryn_text_display_view again;
        CHECK(litryn_text_display_get(warm.display, &again) == LITRYN_OK &&
              again.line_count == view.line_count);
        for (size_t i = 0; i < view.line_count; ++i)
        {
            const litryn_glyph_geometry_line x = litryn_text_display_line_at(&view, i);
            const litryn_glyph_geometry_line y = litryn_text_display_line_at(&again, i);
            CHECK(x.left_protrusion == y.left_protrusion &&
                  x.right_protrusion == y.right_protrusion && x.left_source == y.left_source &&
                  x.right_source == y.right_source && x.inline_origin == y.inline_origin);
        }
        litryn_text_display_destroy(warm.display);
    }
    litryn_paragraph_reuse_destroy(reuse);
    litryn_text_display_destroy(report.display);
    CHECK(!sweep || margin_failures(&q, out, *count));
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error && !fonts_memory.live_count &&
          !fonts_memory.metadata_error);
    return true;
}

static bool margin_layout(bool bounds, const char *styles, const char *body, margin_line *out,
                          size_t *count)
{
    return margin_layout_with(bounds, styles, body, false, out, count);
}

/* A cluster of `design` units' advance at 12pt, as fragment measurement rounds it. */
static litryn_layout_unit margin_natural(int64_t design)
{
    const litryn_quantity_length twelve = {.absolute = {1, 6, false}, .em = {0, 1, false}};
    litryn_layout_unit size;
    litryn_layout_unit natural;
    if (litryn_layout_from_length(twelve, &size) != LITRYN_OK ||
        litryn_layout_scale_advance(design, size, 2048, &natural) != LITRYN_OK)
    {
        return -1;
    }
    return natural;
}

/* The font's hang of `hang` units on a glyph of `design`: its share of the rounded advance. */
static litryn_layout_unit font_hang(int64_t hang, int64_t design)
{
    const litryn_layout_unit n = margin_natural(design);
    return n / design * hang + n % design * hang / design;
}

/* microtype's `t` thousandths of a glyph of `design`. */
static litryn_layout_unit table_hang(int64_t t, int64_t design)
{
    const litryn_layout_unit n = margin_natural(design);
    return n / 1000 * t + n % 1000 * t / 1000;
}

/* The cap on a hang: what a glyph of `design` keeps at the narrowest glyph scaling, 98%. */
static litryn_layout_unit kept_hang(litryn_layout_unit hang, int64_t design)
{
    const litryn_layout_unit n = margin_natural(design);
    const litryn_layout_unit most = n / 50 * 49 + n % 50 * 49 / 50;
    return hang < most ? hang : most;
}

/* A `protrusion-amounts` table (TEXT_COMPOSITION "Optical margin alignment") sets each side it
 * lists before the face's own data and microtype's, for the document's style or a paragraph's;
 * a side it leaves unset keeps theirs. Its lines are the same composed cold and from a plan store
 * (margin_layout_with). */
static bool amounts_margins(void)
{
    static const char lines[] = "“Tea.\\newline Vh,\\newline Jam-\\newline (x)";
    margin_line hung[16];
    size_t count;
    /* The opening quote's whole advance keeps 2%; V's left is set to none, its right left to the
     * face; the full stop's right is 20%, its left unset. */
    CHECK(margin_layout_with(true,
                             ",protrusion:true,protrusion-amounts:[(characters:\"“.\",left:100%),"
                             "(characters:\".\",right:20%),(characters:\"V\",left:0%)]",
                             lines, true, hung, &count) &&
          count == 4);

    const struct
    {
        litryn_layout_unit left, right;
        litryn_margin_protrusion_source left_source, right_source;
    } expect[4] = {
        {kept_hang(table_hang(1000, 909), 909), table_hang(200, 512),
         LITRYN_MARGIN_PROTRUSION_AMOUNTS, LITRYN_MARGIN_PROTRUSION_AMOUNTS},
        {0, font_hang(280, 512), LITRYN_MARGIN_PROTRUSION_AMOUNTS, LITRYN_MARGIN_PROTRUSION_FONT},
        {0, font_hang(250, 682), LITRYN_MARGIN_PROTRUSION_FONT, LITRYN_MARGIN_PROTRUSION_FONT},
        {table_hang(100, 682), table_hang(200, 682), LITRYN_MARGIN_PROTRUSION_DEFAULT,
         LITRYN_MARGIN_PROTRUSION_DEFAULT}};

    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(hung[i].left == expect[i].left && hung[i].right == expect[i].right &&
              hung[i].left_source == expect[i].left_source &&
              hung[i].right_source == expect[i].right_source);
    }
    /* In Tinos, with no face data, the table still comes first. */
    CHECK(margin_layout(false, ",protrusion:true,protrusion-amounts:[(characters:\".\",right:20%)]",
                        lines, hung, &count) &&
          count == 4 && hung[0].right == table_hang(200, 512) &&
          hung[0].right_source == LITRYN_MARGIN_PROTRUSION_AMOUNTS &&
          hung[0].left == table_hang(300, 909) &&
          hung[0].left_source == LITRYN_MARGIN_PROTRUSION_DEFAULT);
    /* A paragraph style's table, the document's own written as none. */
    CHECK(margin_layout_with(true,
                             ",protrusion:true,protrusion-amounts:[])\n"
                             "\\style(p,protrusion-amounts:[(characters:\".\",right:20%)]",
                             "\\block(p){“Tea.}\\block{“Tea.}", true, hung, &count) &&
          count == 2);
    CHECK(hung[0].left == font_hang(400, 909) && hung[0].right == table_hang(200, 512) &&
          hung[0].left_source == LITRYN_MARGIN_PROTRUSION_FONT &&
          hung[0].right_source == LITRYN_MARGIN_PROTRUSION_AMOUNTS);
    CHECK(hung[1].right == font_hang(300, 512) &&
          hung[1].right_source == LITRYN_MARGIN_PROTRUSION_FONT);
    return true;
}

/* A line aligned to its end or centre hangs at its aligned edges, as microtype's margin kerns set
 * it in lualatex: an end-aligned line stands out past its end by its end hang, and a centred line
 * stands centred between its hangs, the line's optical advance centred in its measure. */
static bool aligned_margins(void)
{
    static const char lines[] = "Tea, then Vat.\\newline -Dash-\\newline \u201cTea.\u201d";
    static const char hebrew[] = "\xd7\x90\xd7\x91.\\newline \xd7\xa9\xd7\x91\xd7\x92";

    static const struct
    {
        bool bounds;
        const char *align, *body;
        size_t count;
    } cases[] = {{false, "end", lines, 3}, {false, "center", lines, 3},
                 {true, "end", lines, 3},  {true, "center", lines, 3},
                 {true, "end", hebrew, 2}, {true, "center", hebrew, 2}};

    const litryn_layout_unit measure = 4 * LITRYN_LAYOUT_ONE_INCH;
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        const bool rtl = cases[k].body == hebrew;
        char on[96];
        char off[96];
        char start[96];
        CHECK(snprintf(on, sizeof(on), ",protrusion:true,align:%s%s", cases[k].align,
                       rtl ? ",direction:rtl" : "") > 0 &&
              snprintf(off, sizeof(off), ",align:%s%s", cases[k].align,
                       rtl ? ",direction:rtl" : "") > 0 &&
              snprintf(start, sizeof(start), "%s", rtl ? ",direction:rtl" : "") >= 0);
        margin_line hung[16];
        margin_line plain[16];
        margin_line base[16];
        size_t hung_count;
        size_t plain_count;
        size_t base_count;
        CHECK(margin_layout(cases[k].bounds, on, cases[k].body, hung, &hung_count) &&
              hung_count == cases[k].count);
        CHECK(margin_layout(cases[k].bounds, off, cases[k].body, plain, &plain_count) &&
              plain_count == cases[k].count);
        CHECK(margin_layout(cases[k].bounds, start, cases[k].body, base, &base_count) &&
              base_count == cases[k].count);
        bool hangs = false;
        for (size_t i = 0; i < hung_count; ++i)
        {
            const margin_line *h = &hung[i];
            /* The measure's left edge: where a left-to-right start-aligned line begins. */
            const litryn_layout_unit edge =
                rtl ? base[i].origin + base[i].advance - measure : base[i].origin;
            CHECK(h->advance == plain[i].advance && h->left >= 0 && h->right >= 0);
            const litryn_layout_unit slack = measure - h->advance + h->left + h->right;
            const litryn_layout_unit expect = !strcmp(cases[k].align, "center")
                                                  ? edge + slack / 2 - h->left
                                              : rtl ? edge - h->left
                                                    : edge + slack - h->left;
            CHECK(h->origin == expect);
            /* With nothing hung the line stands where an unprotruded one does. */
            CHECK(h->left || h->right || h->origin == plain[i].origin);
            hangs |= rtl || !strcmp(cases[k].align, "center") ? h->left || h->right : h->right != 0;
        }
        CHECK(hangs);
    }
    return true;
}

static bool font_margins(void)
{
    /* The provider reads each face's lists once: the fixture's glyphs in order, each side listed
     * or not; Tinos lists none. */
    test_allocator_state memory = {0};
    litryn_font_opentype *fonts;
    CHECK(margin_fonts(&memory, true, &fonts));
    const litryn_typesetting_margin_glyph *glyphs;
    size_t count;
    CHECK(litryn_font_opentype_face_margins(fonts, (litryn_typesetting_face){1}, &glyphs, &count) ==
              LITRYN_OK &&
          count == 10);
    const litryn_typesetting_margin_glyph *again;
    size_t again_count;
    const size_t allocations = memory.attempts;
    CHECK(litryn_font_opentype_face_margins(fonts, (litryn_typesetting_face){1}, &again,
                                            &again_count) == LITRYN_OK &&
          again == glyphs && again_count == count && memory.attempts == allocations);
    unsigned left = 0;
    unsigned right = 0;
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(!i || glyphs[i - 1].glyph < glyphs[i].glyph);
        left += (glyphs[i].listed & LITRYN_TYPESETTING_MARGIN_LEFT) != 0;
        right += (glyphs[i].listed & LITRYN_TYPESETTING_MARGIN_RIGHT) != 0;
        /* J's bound moves it inward: listed, it hangs nothing. */
        CHECK(glyphs[i].left == 0 || glyphs[i].left == 60 || glyphs[i].left == 90 ||
              glyphs[i].left == 100 || glyphs[i].left == 120 || glyphs[i].left == 150 ||
              glyphs[i].left == 250 || glyphs[i].left == 400);
    }
    CHECK(left == 8 && right == 7);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error);
    CHECK(margin_fonts(&memory, false, &fonts));
    CHECK(litryn_font_opentype_face_margins(fonts, (litryn_typesetting_face){1}, &glyphs, &count) ==
              LITRYN_OK &&
          count == 0);
    litryn_font_opentype_destroy(fonts);
    CHECK(!memory.live_count && !memory.metadata_error);

    /* Left to right, each line's edges, by the advances of the fixture's (Tinos's) glyphs:
     * “ 909, . and , 512, - and ( and ) 682, V 1479 (before h, which Tinos does not kern), J 797.
     */
    static const char lines[] = "“Tea.\\newline Vh,\\newline Jam-\\newline (x)";
    margin_line font[16];
    margin_line table[16];
    size_t font_count;
    size_t table_count;
    CHECK(margin_layout_with(true, ",protrusion:true", lines, true, font, &font_count) &&
          font_count == 4);
    CHECK(margin_layout(false, ",protrusion:true", lines, table, &table_count) && table_count == 4);

    const struct
    {
        litryn_layout_unit left, right;
        litryn_margin_protrusion_source left_source, right_source;
    } expect[4] = {
        {font_hang(400, 909), font_hang(300, 512), LITRYN_MARGIN_PROTRUSION_FONT,
         LITRYN_MARGIN_PROTRUSION_FONT},
        /* V is listed by neither feature, comma by `rtbd` alone. */
        {table_hang(50, 1479), font_hang(280, 512), LITRYN_MARGIN_PROTRUSION_DEFAULT,
         LITRYN_MARGIN_PROTRUSION_FONT},
        /* J's listed left edge hangs nothing, though microtype's would hang 50. */
        {0, font_hang(250, 682), LITRYN_MARGIN_PROTRUSION_FONT, LITRYN_MARGIN_PROTRUSION_FONT},
        {table_hang(100, 682), table_hang(200, 682), LITRYN_MARGIN_PROTRUSION_DEFAULT,
         LITRYN_MARGIN_PROTRUSION_DEFAULT}};

    const struct
    {
        litryn_layout_unit left, right;
    } tinos[4] = {{table_hang(300, 909), table_hang(700, 512)},
                  {table_hang(50, 1479), table_hang(500, 512)},
                  {table_hang(50, 797), table_hang(500, 682)},
                  {table_hang(100, 682), table_hang(200, 682)}};

    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(font[i].left == expect[i].left && font[i].right == expect[i].right &&
              font[i].left_source == expect[i].left_source &&
              font[i].right_source == expect[i].right_source);
        /* A ragged line aligns its start: it stands out by its left hang. */
        CHECK(font[i].origin == table[i].origin + table[i].left - font[i].left);
        CHECK(table[i].left == tinos[i].left && table[i].right == tinos[i].right &&
              table[i].left_source == LITRYN_MARGIN_PROTRUSION_DEFAULT &&
              table[i].right_source == LITRYN_MARGIN_PROTRUSION_DEFAULT);
    }

    /* Right to left, `lfbd` is still the left edge, now the line's end, and `rtbd` the right, its
     * start: alef 1229 and shin 1450 have both, the full stop 512 `lfbd` 60; gimel is listed by
     * neither and is no letter microtype's amounts hold. */
    CHECK(margin_layout(true, ",protrusion:true,direction:rtl",
                        "\xd7\x90\xd7\x91\xd7\x92.\\newline \xd7\xa9\xd7\x91\xd7\x92", font,
                        &font_count) &&
          font_count == 2);
    CHECK(font[0].left == font_hang(60, 512) && font[0].right == font_hang(110, 1229) &&
          font[0].left_source == LITRYN_MARGIN_PROTRUSION_FONT &&
          font[0].right_source == LITRYN_MARGIN_PROTRUSION_FONT);
    CHECK(font[1].left == 0 && font[1].right == font_hang(80, 1450) &&
          font[1].left_source == LITRYN_MARGIN_PROTRUSION_NO_SOURCE &&
          font[1].right_source == LITRYN_MARGIN_PROTRUSION_FONT);
    CHECK(margin_layout(false, ",protrusion:true,direction:rtl",
                        "\xd7\x90\xd7\x91\xd7\x92.\\newline \xd7\xa9\xd7\x91\xd7\x92", table,
                        &table_count) &&
          table_count == 2);
    /* A right-to-left line aligns its start, its right edge: it stands out by its right hang. */
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(font[i].origin + font[i].advance - font[i].right ==
              table[i].origin + table[i].advance - table[i].right);
    }
    CHECK(table[0].left == 0 && table[0].right == 0 && table[1].left == 0 && table[1].right == 0);
    return amounts_margins() && aligned_margins();
}

#endif
#endif
