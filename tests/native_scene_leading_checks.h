/* Lines by their leading in the native scene: in em, that of each line's largest text (LANGUAGE
 * §6). */
#ifndef LITRYN_NATIVE_SCENE_LEADING_CHECKS_H
#define LITRYN_NATIVE_SCENE_LEADING_CHECKS_H

/* A text and what it is set as: each line's height, a list's marker's its own line, a note's lines
 * after the text's, in points, and where `baselines` names them, how far each baseline stands below
 * its frame's top. */
typedef struct leading_case
{
    const char *name, *style, *frame, *text;
    double heights[8]; /* A height of zero ends them. */
    double baselines[8];
} leading_case;

#define BIG "\\format(font-size:40pt){Big}"

static const leading_case leading_cases[] = {
    {"a paragraph's first word larger", "", "", BIG " words\\newline()plain\\newline()plain",
     .heights = {48, 14.4, 14.4}},
    {"a middle word", "", "", "plain\\newline()two " BIG " words\\newline()plain",
     .heights = {14.4, 48, 14.4}},
    {"the last word", "", "", "plain\\newline()plain\\newline()plain " BIG,
     .heights = {14.4, 14.4, 48}},
    {"all its text larger", "", "", "\\format(font-size:40pt){Big words\\newline()again}\n\nplain",
     .heights = {48, 48, 14.4}},
    {"all its text smaller", "", "",
     "\\format(font-size:8pt){Small words\\newline()again}\n\nplain", .heights = {9.6, 9.6, 14.4}},
    {"its own size, and smaller and larger text", "", "",
     "\\block(font-size:20pt){one\\newline()\\format(font-size:8pt){small}\\newline()"
     "\\format(font-size:30pt){large} one}",
     .heights = {24, 9.6, 36}},
    {"two sizes on a line", "", "",
     "\\format(font-size:20pt){one} \\format(font-size:30pt){two} plain\\newline()"
     "\\format(font-size:20pt){one} plain",
     .heights = {36, 24}},
    {"bold and italic text of one size", "", "",
     "plain \\strong{bold} \\emph{italic}\\newline()plain", .heights = {14.4, 14.4}},
    {"empty paragraphs", "", "",
     "plain\n\n\\blankline()\n\n\\block(font-size:20pt){\\blankline()}\n\nplain",
     .heights = {14.4, 14.4, 24, 14.4}},
    {"a list's item", "", "", "\\list{\\item{" BIG " words\\newline()more}\\item{plain}}",
     .heights = {14.4, 48, 14.4, 14.4, 14.4}},
    {"an item in an item", "", "", "\\list{\\item{\\list{\\item{" BIG " words\\newline()more}}}}",
     .heights = {14.4, 14.4, 48, 14.4}},
    {"a table's cell", "", "",
     "\\table(stroke:none){\\row{\\cell{" BIG " words\\newline()more} | plain}}",
     .heights = {48, 14.4, 14.4}},
    {"a footnote, at 0.85em", "", "", "one\\footnote{" BIG " words\\newline()more}\n\nplain",
     .heights = {14.4, 14.4, 12.24, 48, 12.24}},
    {"a larger space at a line's end, by the paragraph composer", "", "",
     "\\block(composer:paragraph,end-indent:250pt){Water and wind and\\format(font-size:40pt){ }"
     "weed and mud}",
     .heights = {48, 14.4}},
    {"a larger space at a line's end, by the line composer", "", "",
     "\\block(composer:line,end-indent:250pt){Water and wind and\\format(font-size:40pt){ }"
     "weed and mud}",
     .heights = {48, 14.4}},
    {"an absolute leading, a line growing for taller text", "", "",
     "\\block(leading:15pt){plain\\newline()two " BIG "\\newline()plain}",
     .heights = {15, 44.297, 15}},
    {"a leading written in em", "", "",
     "\\block(leading:2em){plain\\newline()" BIG "\\newline()plain}", .heights = {24, 80, 24}},
    {"the text's leading in em", ",leading:1.5em", "", "plain\\newline()" BIG "\\newline()plain",
     .heights = {18, 60, 18}},
    {"an em and a length", "", "", "\\block(leading:1em + 6pt){plain\\newline()" BIG "}",
     .heights = {18, 46.26}},
    {"superscripts and taller objects", "", "",
     "x^{2} y\\newline()" BIG "^{2}\\newline()plain \\group(width:5mm,height:20mm,anchor:inline)"
     "{\\sq} words",
     .heights = {14.4, 48, 60.016}},
    {"small capitals the face lacks, and capitals", "", "",
     "\\format(caps:small){small}\\newline()\\format(caps:small,font-size:40pt){Big} words"
     "\\newline()\\format(caps:all){all}",
     .heights = {14.4, 48, 14.4}},
    {"the baseline grid", ",baseline-grid-align:true", "",
     BIG " words\\newline()plain\\newline()plain", .heights = {48, 14.4, 14.4},
     .baselines = {36, 72, 90}},
    {"the first baseline by its text", "", "", BIG " words\\newline()plain", .heights = {48, 14.4},
     .baselines = {35.645, 57.799}},
    {"a larger first line on both sides of an object", "",
     ")\n  \\rectangle(x:3.5in,y:0.5in,width:1in,height:1in,wrap:bounds",
     BIG " one\\newline()two\\newline()plain", .heights = {48, 14.4, 14.4},
     .baselines = {35.645, 35.645, 57.799}},
    {"the first baseline by its leading", "", ",first-baseline:leading",
     BIG " words\\newline()plain", .heights = {48, 14.4}, .baselines = {48, 70.154}},
    {"the first baseline by smaller text's leading", "", ",first-baseline:leading",
     "\\format(font-size:8pt){small} \\newline()plain", .heights = {9.6, 14.4},
     .baselines = {9.6, 22.892}},
};

#undef BIG

/* A document of one text, its display read. */
typedef struct leading_text
{
    fixture f;
    litryn_publishing_report graph;
    litryn_document_report document;
    litryn_native_presentation p;
    litryn_text_display_view d;
} leading_text;

/* `text` set at 12pt in a frame 5in wide from an inch in, with a style's further options and the
 * frame's. */
static bool leading_set(litryn_font_opentype *fonts, const char *family, const char *style,
                        const char *frame, const char *text, leading_text *out)
{
    char source[2048];
    const int n = snprintf(
        source, sizeof(source),
        "\\style(basic,font-family:%s,font-size:12pt,align:start,space-before:0pt,"
        "space-after:0pt%s)\n"
        "\\document(style:basic%s)\n"
        "\\artwork(sq){\\rectangle(x:0mm,y:0mm,width:5mm,height:20mm,fill:(r:9,g:9,b:9))}\n"
        "\\page(p,width:7in,height:8in,bleed:0in){\n"
        "  \\frame(f,x:1in,y:1in,width:5in,height:6in,inset:0in%s)\n"
        "}\n"
        "\\story(s,through:[f]){%s}\n",
        family, style, strstr(style, "grid") ? ",baseline-grid:18pt" : "", frame, text);
    CHECK(n > 0 && (size_t)n < sizeof(source));
    litryn_native_report report;
    litryn_result result;
    CHECK(split_capture(fonts, source, &out->f, &out->graph, &out->document, &out->p, &report,
                        &result));
    if (result != LITRYN_OK)
        fprintf(stderr, "%d hint %u of\n%s", (int)result, (unsigned)report.hint, source);
    CHECK(result == LITRYN_OK && !out->p.layout.overset);
    return litryn_text_display_get(litryn_render_frame_display(out->p.frame), &out->d) == LITRYN_OK;
}

static void leading_drop(leading_text *t)
{
    litryn_native_presentation_destroy(&t->p);
    litryn_document_destroy(t->document.result);
    litryn_document_report_release(&t->document);
    litryn_publishing_report_destroy(&t->graph);
    destroy(&t->f);
}

/* Whether two texts' glyphs are of one size at one place each. */
static bool leading_same(const litryn_text_display_view *a, const litryn_text_display_view *b)
{
    bool same = a->line_count == b->line_count && a->draw_count == b->draw_count;
    for (size_t i = 0; same && i < a->draw_count; ++i)
    {
        const litryn_text_draw x = litryn_text_display_draw_at(a, i);
        const litryn_text_draw y = litryn_text_display_draw_at(b, i);
        same = x.geometry.inline_origin == y.geometry.inline_origin &&
               x.geometry.block_origin == y.geometry.block_origin &&
               litryn_text_display_style_at(a, x.style).materialized_size ==
                   litryn_text_display_style_at(b, y.style).materialized_size;
    }
    return same;
}

/* Text `c` set in Tinos on lines at its leading, in points. */
static bool leading_is(litryn_font_opentype *fonts, const leading_case *c)
{
    leading_text t;
    CHECK(leading_set(fonts, "\"Tinos\"", c->style, c->frame, c->text, &t));
    const litryn_text_display_view d = t.d;
    const double point = (double)LITRYN_LAYOUT_ONE_INCH / 72;
    size_t lines = 0;
    while (lines < 8 && c->heights[lines] > 0)
        ++lines;
    bool same = d.line_count == lines;
    for (size_t i = 0; i < d.line_count; ++i)
    {
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&d, i);
        const double height = (double)(line.block_end - line.block_start) / point;
        const double baseline = (double)(line.baseline - LITRYN_LAYOUT_ONE_INCH) / point;
        const bool stands = i < lines && fabs(height - c->heights[i]) < 0.002 &&
                            (!(c->baselines[0] > 0) || fabs(baseline - c->baselines[i]) < 0.002);
        if (!stands)
            fprintf(stderr, "leading of %s, line %zu: height %.3f, baseline %.3f\n", c->name, i,
                    height, baseline);
        same = same && stands;
    }
    leading_drop(&t);
    return same;
}

/* A paragraph whose text is all at one size of its own is set as one of that size, its drop cap
 * too. */
static bool leading_sized(litryn_font_opentype *fonts)
{
    static const char *const sizes[] = {"8pt", "40pt"};
    static const char *const options[] = {"composer:line", "composer:paragraph", "drop-cap:2",
                                          "leading:1.5em"};
    static const char words[] = "Water and wind and weed and mud and more of all of them, on "
                                "lines enough for a cap to stand beside.";
    for (size_t k = 0; k < 8; ++k)
    {
        const char *const size = sizes[k & 1], *const option = options[k / 2];
        char text[2][512];
        leading_text t[2];
        (void)snprintf(text[0], sizeof(text[0]), "\\block(%s,font-size:%s){%s}\n\nplain", option,
                       size, words);
        (void)snprintf(text[1], sizeof(text[1]), "\\block(%s){\\format(font-size:%s){%s}}\n\nplain",
                       option, size, words);
        for (size_t i = 0; i < 2; ++i)
            CHECK(leading_set(fonts, "\"Tinos\"", "", "", text[i], &t[i]));
        if (!leading_same(&t[0].d, &t[1].d))
            fprintf(stderr, "text all at %s with %s\n", size, option);
        CHECK(leading_same(&t[0].d, &t[1].d));
        leading_drop(&t[0]);
        leading_drop(&t[1]);
    }
    return true;
}

/* A face standing in for a text's first family changes no line's height (LANGUAGE "Selection"),
 * whichever composer sets it. */
static bool leading_stand_in(void)
{
    litryn_vector tinos, japanese;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/tinos/Tinos-Regular.ttf", &tinos));
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/droid-japanese/DroidSansJapanese.ttf",
                       &japanese));
    const litryn_font_opentype_face faces[] = {
        {.family = "Tinos",
         .family_length = 5,
         .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
         .file = {.bytes = tinos.data, .length = tinos.length}},
        {.family = "Japanese",
         .family_length = 8,
         .style = LITRYN_TYPOGRAPHY_NORMAL_STYLE,
         .file = {.bytes = japanese.data, .length = japanese.length}}};
    test_allocator_state a = {0};
    litryn_font_opentype *fonts = NULL;
    CHECK(litryn_font_opentype_create_faces(test_allocator_make(&a), 1, faces, 2,
                                            (litryn_font_resource_limits){8, 64000000, 128000000},
                                            &fonts) == LITRYN_OK);
    static const char *const leadings[] = {"9pt", "1.2em"};
    for (size_t k = 0; k < 4; ++k)
    {
        char text[256];
        (void)snprintf(text, sizeof(text), "\\block(leading:%s,composer:%s){One \xe6\xb8\xaf two}",
                       leadings[k & 1], k / 2 ? "line" : "paragraph");
        leading_text t;
        CHECK(leading_set(fonts, "[\"Tinos\", \"Japanese\"]", "", "", text, &t));
        CHECK(t.d.line_count == 1);
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(&t.d, 0);
        const double height =
            (double)(line.block_end - line.block_start) * 72 / (double)LITRYN_LAYOUT_ONE_INCH;
        /* At 9pt, Tinos's own extents at 12pt: 0.891 and 0.216 of it. */
        const double expected = k & 1 ? 14.4 : 12 * (1825.0 + 443) / 2048;
        if (fabs(height - expected) > 0.002)
            fprintf(stderr, "%s: %.3f\n", text, height);
        CHECK(fabs(height - expected) < 0.002);
        leading_drop(&t);
    }
    litryn_font_opentype_destroy(fonts);
    litryn_vector_destroy(&tinos);
    litryn_vector_destroy(&japanese);
    CHECK(!a.live_count && !a.metadata_error);
    return true;
}

static bool native_line_leading(litryn_font_opentype *fonts)
{
    bool all = true;
    for (size_t i = 0; i < sizeof(leading_cases) / sizeof(*leading_cases); ++i)
        all = leading_is(fonts, &leading_cases[i]) && all;
    CHECK(all && leading_sized(fonts) && leading_stand_in());
    puts("PASS a leading in em is each line's largest text's: larger and smaller words, whole "
         "paragraphs, empty ones, items, cells, small capitals, a drop cap, the first baseline and "
         "the baseline grid; an absolute one every line's; a face standing in changes none");
    return true;
}

#endif
