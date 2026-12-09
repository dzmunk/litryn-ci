/* What a stranger's PDF reader finds in composed output, included by the composition output test.
 * Everything here comes from running poppler's tools over the shipped `litryn compile` and from
 * the reader above, never from the emitter. Each check says so and is skipped when its tool is
 * absent. */
#ifndef LITRYN_TEST_PDF_READING_H
#define LITRYN_TEST_PDF_READING_H

static bool tool_available(const char *name, const char *probe)
{
    char command[256];
    snprintf(command, sizeof(command), "%s > /dev/null 2>&1", probe);
    if (system(command) == 0)
    {
        return true;
    }
    printf("SKIP %s is not available\n", name);
    return false;
}

/* Run a tool that prints to its standard output on work/name.pdf and read what it printed. */
static bool tool_read(const char *tool, const char *flags, const char *name, bytes *out)
{
    char command[2048], path[1024];
    snprintf(path, sizeof(path), "%s/%s.out", work, name);
    snprintf(command, sizeof(command), "%s %s '%s/%s.pdf' > '%s' 2>/dev/null", tool, flags, work,
             name, path);
    CHECK(run(command) == 0);
    return read_file(path, out);
}

static bool pdftotext_read(const char *flags, const char *name, bytes *out)
{
    char command[2048], path[1024];
    snprintf(path, sizeof(path), "%s/%s.txt", work, name);
    snprintf(command, sizeof(command), "pdftotext %s '%s/%s.pdf' '%s'", flags, work, name, path);
    CHECK(run(command) == 0);
    return read_file(path, out);
}

typedef struct word_box
{
    double left, top, right, bottom;
} word_box;

/* The first box pdftotext -bbox reports for exactly this word. */
static bool word_at(const bytes *boxes, const char *word, word_box *out)
{
    char tail[256];
    snprintf(tail, sizeof(tail), "\">%s</word>", word);
    const unsigned char *end = find_in(boxes->data, boxes->length, tail);
    if (!end)
    {
        fprintf(stderr, "no box for %s in:\n%s\n", word, (const char *)boxes->data);
        return false;
    }
    const unsigned char *at = end;
    while (at > boxes->data && memcmp(at, "<word ", 6))
    {
        --at;
    }
    CHECK(sscanf((const char *)at, "<word xMin=\"%lf\" yMin=\"%lf\" xMax=\"%lf\" yMax=\"%lf\"",
                 &out->left, &out->top, &out->right, &out->bottom) == 4);
    return true;
}

static bool close_to(double a, double b, double tolerance)
{
    if (a - b > tolerance || b - a > tolerance)
    {
        fprintf(stderr, "%f is not within %f of %f\n", a, tolerance, b);
        return false;
    }
    return true;
}

static bool in_order(const bytes *text, const char *const *words)
{
    const unsigned char *at = text->data;
    for (; *words; ++words)
    {
        at = find_in(at, text->length - (size_t)(at - text->data), *words);
        if (!at)
        {
            fprintf(stderr, "%s is missing or out of order in:\n%s\n", *words,
                    (const char *)text->data);
            return false;
        }
    }
    return true;
}

static bool same_pixels(const char *a, const char *b)
{
    char command[2048];
    snprintf(command, sizeof(command),
             "pdftoppm -r 50 '%s/%s.pdf' '%s/%s' && pdftoppm -r 50 '%s/%s.pdf' '%s/%s' && "
             "cmp '%s/%s-1.ppm' '%s/%s-1.ppm'",
             work, a, work, a, work, b, work, b, work, a, work, b);
    return run(command) == 0;
}

#define READING_PAGE(first, second) \
    "\\style(basic, objective:fit-first,align:start)\n\\document(style: basic, " \
    "reading-order:[" first ", " second "])\n" \
    "\\story(lead,through:[over]){Alpha office find effect.}\n" \
    "\\story(after,through:[under]){Beta painted underneath.}\n" \
    "\\page(p,width:6in,height:9in){\n" \
    "\\frame(under,x:1in,y:4in,width:4in,height:1in)\n" \
    "\\frame(over,x:1in,y:1in,width:4in,height:1in)\n" \
    "}\n"

/* The stream's order is reading order, chosen by the document; paint keeps the tree's. */
/* OpenType properties (LANGUAGE_12 §6) shape through the face's features: Source Serif's ffi
 * ligature is one glyph unless `ligatures: false`, and small capitals are other glyphs. */
static size_t glyph_uses(const char *body, const char *name)
{
    char source[1024], extra[1200];
    snprintf(source, sizeof(source),
             "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
             "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt)\n"
             "\\document(style: basic)\n"
             "\\paginate(t, width: 4in, height: 3in){%s}\n",
             body);
    snprintf(extra, sizeof(extra), "--format svg --library-root '%s/tests/fonts/source-serif'",
             root);
    bytes svg = {0};
    if (!output_of(source, name, ".svg", extra, &svg))
    {
        return SIZE_MAX;
    }
    size_t uses = 0;
    for (const unsigned char *at = svg.data;
         (at = find_in(at, svg.length - (size_t)(at - svg.data), "<use ")) != NULL; ++at)
    {
        ++uses;
    }
    bytes_free(&svg);
    return uses;
}

/* One drawn glyph of an SVG proof (text_svg's data-draw): its glyph, block origin, materialized
 * size and exact size, and its cluster's logical start. */
typedef struct drawn_glyph
{
    unsigned long long glyph, logical, size_numerator, size_denominator;
    long long block, materialized;
} drawn_glyph;

/* The glyphs of a one-line SVG proof, in drawing order; SIZE_MAX when none could be read. */
static size_t drawn_glyphs(const bytes *svg, drawn_glyph *out, size_t capacity)
{
    size_t count = 0;
    for (const unsigned char *at = svg->data;
         (at = find_in(at, svg->length - (size_t)(at - svg->data), "data-draw=\"3 ")) != NULL; ++at)
    {
        unsigned long long line, face, upem, sn, sd, cluster, length;
        long long inline_origin;
        drawn_glyph g;
        if (count == capacity ||
            sscanf((const char *)at + 12,
                   "%llu %llu %llu %lld %lld %lld %llu %llu %llu %llu %llu %llu %llu %llu", &line,
                   &face, &g.glyph, &inline_origin, &g.block, &g.materialized, &g.size_numerator,
                   &g.size_denominator, &upem, &sn, &sd, &cluster, &g.logical, &length) != 14)
        {
            return SIZE_MAX;
        }
        out[count++] = g;
    }
    return count;
}

/* The glyph drawn for the character at `logical`, or NULL. */
static const drawn_glyph *drawn_at(const drawn_glyph *glyphs, size_t count,
                                   unsigned long long logical)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (glyphs[i].logical == logical)
        {
            return &glyphs[i];
        }
    }
    return NULL;
}

/* Inline maths (LANGUAGE_12 §12) as drawn, exactly: set in STIX Two Math (face 5, after Tinos's
 * four), the x in math italic at 12pt on the baseline, the 2 at the face's script size, 70%:
 * 8.4pt, 7/60 inch, raised by SuperscriptShiftUp (360 units) after x's advance and italic
 * correction (569 units), each place materialized once. Without the maths face the maths is
 * refused where it stands (3153); an unknown name inside it at its bytes (3150). */
/* The inline maths `notation`, alone in a line in STIX Two Math at 12pt, as SVG: the glyph id and
 * inline position (1/2^32 inch) of its drawn glyphs after the first space's, in order. */
static size_t maths_drawn(const char *notation, const char *name, long long glyph[4],
                          long long inline_at[4])
{
    char extra[1200], source[256];
    snprintf(extra, sizeof(extra),
             "--format svg --math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'",
             root);
    snprintf(source, sizeof(source), "\\paginate(t, width: 4in, height: 3in){Set \\(%s\\) here.}\n",
             notation);
    bytes svg = {0};
    if (!output_of(source, name, ".svg", extra, &svg))
    {
        return 0;
    }
    size_t n = 0;
    const unsigned char *at = svg.data;
    for (size_t k = 0; n < 4; ++k)
    {
        at = find_in(at, svg.length - (size_t)(at - svg.data), "data-draw=\"3 0 5 ");
        if (!at || sscanf((const char *)at + 17, "%lld %lld", &glyph[n], &inline_at[n]) != 2)
        {
            break;
        }
        at += 17;
        n += k > 0; /* The first is the space before the maths. */
    }
    bytes_free(&svg);
    return n;
}

static bool math_evidence(void)
{
    enum
    {
        CAP = 64
    };

    drawn_glyph g[CAP];
    bytes svg = {0};
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--format svg --math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'",
             root);
    /* "Set " 0-3, the maths 4 (one object), " here." after it. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n", "maths-inline",
                    ".svg", extra, &svg));
    const size_t n = drawn_glyphs(&svg, g, CAP);
    CHECK(n != SIZE_MAX);
    const drawn_glyph *x = NULL, *two = NULL;
    for (size_t i = 0; i < n; ++i)
    {
        if (g[i].logical == 4 && g[i].glyph == 3354)
        {
            x = &g[i];
        }
        if (g[i].logical == 4 && g[i].glyph == 4275)
        {
            two = &g[i];
        }
    }
    CHECK(x && two);
    const long long inch = 4294967296LL;
    CHECK(x->size_numerator == 1 && x->size_denominator == 6 && two->size_numerator == 7 &&
          two->size_denominator == 60);
    CHECK(x->block - two->block == (360 * inch + 3000) / 6000);
    /* The face column of a drawn glyph: the second number after "3 ". */
    CHECK(find_in(svg.data, svg.length, "data-draw=\"3 0 5 3354 ") != NULL);
    long long x_inline = 0, two_inline = 0;
    const unsigned char *at = find_in(svg.data, svg.length, "data-draw=\"3 0 5 3354 ");
    CHECK(at && sscanf((const char *)at + 22, "%lld", &x_inline) == 1);
    at = find_in(svg.data, svg.length, "data-draw=\"3 0 5 4275 ");
    CHECK(at && sscanf((const char *)at + 22, "%lld", &two_inline) == 1);
    CHECK(two_inline - x_inline == (569 * inch + 3000) / 6000);
    bytes_free(&svg);

    /* MATH kerns (OpenType MathKernInfo): P's subscript tucks under its bowl by P's bottom-right
     * kern and the x's top-left one at 70%, about 249 units: it stands 228993340 (1/2^32 inch)
     * after P where a group {P}, which has no corner, puts it at P's advance, 569 units. */
    long long glyphs[4], places[4];
    CHECK(maths_drawn("P_x", "maths-kern", glyphs, places) == 2);
    CHECK(places[1] - places[0] == 228993340);
    CHECK(maths_drawn("{P}_x", "maths-unkerned", glyphs, places) == 2);
    CHECK(places[1] - places[0] == (569 * inch + 3000) / 6000);
    /* A hat over x is the face's own (glyph 732); over xy, a wider variant (1396). */
    CHECK(maths_drawn("\\hat{x}", "maths-hat", glyphs, places) == 2 && glyphs[1] == 732);
    CHECK(maths_drawn("\\hat{xy}", "maths-wide-hat", glyphs, places) == 3 && glyphs[2] == 1396);

    /* No maths face: refused at the maths (3153). An unknown name: at its bytes (3150). */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n",
                     "maths-no-face", ".pdf", "") == 3);
    char path[1024];
    bytes message = {0};
    snprintf(path, sizeof(path), "%s/maths-no-face.err", work);
    CHECK(
        read_file(path, &message) &&
        strstr((const char *)message.data, "maths-no-face.litryn:1:43: this maths cannot be set"));
    bytes_free(&message);
    /* A character the maths face has no glyph for: refused at the maths (3153). */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){Set \\(x + \xe4\xb8\xad\\) here.}\n",
                     "maths-no-glyph", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-no-glyph.err", work);
    CHECK(
        read_file(path, &message) &&
        strstr((const char *)message.data, "maths-no-glyph.litryn:1:43: this maths cannot be set"));
    bytes_free(&message);
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){Set \\(x + \\strong{y}\\) here.}\n",
                     "maths-name", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-name.err", work);
    CHECK(
        read_file(path, &message) &&
        strstr((const char *)message.data, "maths-name.litryn:1:49: maths has no name like this"));
    bytes_free(&message);

    /* A numbered \\equation: its maths centred on the measure's middle, its number, "(1)" in the
     * text's face, ending at the measure; \\ref reads the number. Measure 3in from 0.5in. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in, margin: 0.5in){Before\n"
                    "\\equation(e, numbering: arabic){x}\nafter \\ref(e).}\n",
                    "maths-equation", ".svg", extra, &svg));
    long long maths_x = 0, close_x = 0;
    /* Line 1 is the equation's. */
    at = find_in(svg.data, svg.length, "data-draw=\"3 1 5 3354 ");
    CHECK(at && sscanf((const char *)at + 22, "%lld", &maths_x) == 1);
    /* Tinos's ")" (glyph 12): the number's last glyph, then the reference's on line 2. */
    at = find_in(svg.data, svg.length, "data-draw=\"3 1 1 12 ");
    CHECK(at && sscanf((const char *)at + 20, "%lld", &close_x) == 1);
    CHECK(maths_x > 2 * inch - inch / 8 && maths_x < 2 * inch);
    CHECK(close_x > 3 * inch + inch / 4 && close_x < 3 * inch + inch / 2);
    CHECK(find_in(svg.data, svg.length, "data-draw=\"3 2 1 12 ") != NULL);
    bytes_free(&svg);
    /* A wrong name inside an equation is refused at its bytes, before any inline maths after it. */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){A\n\\equation{x &= \\foo}\n"
                     "b \\(a & b\\).}\n",
                     "maths-equation-name", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-equation-name.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data, "maths-equation-name.litryn:2:16: maths has no name"));
    bytes_free(&message);
    return true;
}

/* `math-font` (LANGUAGE_12 §6): maths set in a declared family's face, here STIX Two Math
 * declared as "House Math" beside one Tinos face, with no --math-font: its x is that face's glyph
 * 3354 (face 2, after Tinos); a `\\format` sets it for its text; a declared family named STIX Two
 * Math is the one used; a family whose face has no MATH table, and one no \\font declares, are
 * refused at the maths (3154). */
static bool math_font_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra), "--format svg --library-root '%s/tests/fonts'", root);
#define HOUSE_MATH(style, body) \
    "\\font(\"Tinos\", file: \"tinos/Tinos-Regular.ttf\")\n" \
    "\\font(\"House Math\", file: \"stix-two-math/STIXTwoMath-Regular.otf\")\n" \
    "\\style(plain, font-family: \"Tinos\", font-size: 12pt" style ")\n" \
    "\\document(style: plain)\n" \
    "\\paginate(t, width: 4in, height: 3in){" body "}\n"
    bytes svg = {0};
    CHECK(output_of(HOUSE_MATH(", math-font: \"House Math\"", "Set \\(x^2\\) here."),
                    "math-font-declared", ".svg", extra, &svg));
    CHECK(find_in(svg.data, svg.length, "data-draw=\"3 0 2 3354 ") != NULL);
    bytes_free(&svg);
    CHECK(output_of(HOUSE_MATH("", "Set \\format(math-font: \"House Math\"){\\(x\\)} here."),
                    "math-font-format", ".svg", extra, &svg));
    CHECK(find_in(svg.data, svg.length, "data-draw=\"3 0 2 3354 ") != NULL);
    bytes_free(&svg);
    /* A declared family named as the release's maths face is the one used, with the release's
     * face added after it (face 3) too. */
    char both[2400];
    snprintf(both, sizeof(both),
             "%s --math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", extra, root);
    CHECK(output_of("\\font(\"Tinos\", file: \"tinos/Tinos-Regular.ttf\")\n"
                    "\\font(\"STIX Two Math\", file: \"stix-two-math/STIXTwoMath-Regular.otf\")\n"
                    "\\style(plain, font-family: \"Tinos\")\n\\document(style: plain)\n"
                    "\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n",
                    "math-font-named-release", ".svg", both, &svg));
    CHECK(find_in(svg.data, svg.length, "data-draw=\"3 0 2 3354 ") != NULL);
    bytes_free(&svg);
    /* Tinos has no MATH table; "Missing" is no declared family: each refused at the maths. */
    const char *const refused[][2] = {
        {HOUSE_MATH(", math-font: \"Tinos\"", "Set \\(x^2\\) here."), "math-font-no-table"},
        {HOUSE_MATH(", math-font: \"Missing\"", "Set \\(x^2\\) here."), "math-font-missing"}};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(compile_as(refused[i][0], refused[i][1], ".pdf", extra + strlen("--format svg ")) ==
              3);
        char path[1024], want[256];
        bytes message = {0};
        snprintf(path, sizeof(path), "%s/%s.err", work, refused[i][1]);
        snprintf(want, sizeof(want), "%s.litryn:5:43: math-font names a family of a declared",
                 refused[i][1]);
        CHECK(read_file(path, &message) && strstr((const char *)message.data, want));
        bytes_free(&message);
    }
#undef HOUSE_MATH
    puts("PASS math-font: maths in a declared face with a MATH table, refused at the maths where "
         "the family has none or is not declared");
    return true;
}

/* Prose scripts (LANGUAGE_12 §12) as drawn, exactly. Tinos has no superior or inferior glyphs:
 * its scripts are synthesized at 7/12 of 12pt, 7pt, the superscript's baseline 4pt up and the
 * subscript's 2pt down, each materialized once (Q31.32 inches), the glyphs the plain ones. Source
 * Serif has `sups` for both, and `subs` for 2 but not Q: its `2`s are other glyphs at 12pt on the
 * baseline, and a subscript holding a Q is synthesized whole. pdftotext reads the plain text. */
static bool script_evidence(void)
{
    enum
    {
        CAP = 160
    };

    drawn_glyph g[CAP];
    bytes svg = {0};
    /* H2O x2 2: H 0, 2 1, O 2, space 3, x 4, 2 5, space 6, 2 7. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){H_{2}O x^{2} 2}\n", "scripts-tinos",
                    ".svg", "", &svg));
    size_t n = drawn_glyphs(&svg, g, CAP);
    bytes_free(&svg);
    CHECK(n != SIZE_MAX);
    const drawn_glyph *h = drawn_at(g, n, 0), *sub = drawn_at(g, n, 1), *sup = drawn_at(g, n, 5),
                      *plain = drawn_at(g, n, 7);
    CHECK(h && sub && sup && plain);
    const long long inch = 4294967296LL;
    CHECK(sub->size_numerator == 7 && sub->size_denominator == 72 && sup->size_numerator == 7 &&
          sup->size_denominator == 72 && plain->size_numerator == 1 &&
          plain->size_denominator == 6);
    CHECK(sub->materialized == (7 * inch + 36) / 72 && plain->materialized == (inch + 3) / 6);
    CHECK(sub->block - h->block == (2 * inch + 36) / 72); /* 119304647: 2pt down. */
    CHECK(h->block - sup->block == (4 * inch + 36) / 72); /* 238609294: 4pt up. */
    CHECK(plain->block == h->block && sub->glyph == plain->glyph && sup->glyph == plain->glyph);

    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s/tests/fonts/source-serif'", root);
    static const char serif[] = "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
                                "\\style(basic, font-family: \"Source Serif 4\", font-size: 12pt)\n"
                                "\\document(style: basic)\n"
                                "\\paginate(t, width: 4in, height: 3in){%s}\n";
    char source[1024];
    /* H2O x2 2 x2Q: as above, then space 8, x 9, 2 10, Q 11. */
    snprintf(source, sizeof(source), serif, "H_{2}O x^{2} 2 x_{2Q}");
    char svg_extra[1300];
    snprintf(svg_extra, sizeof(svg_extra), "--format svg %s", extra);
    CHECK(output_of(source, "scripts-serif", ".svg", svg_extra, &svg));
    n = drawn_glyphs(&svg, g, CAP);
    bytes_free(&svg);
    CHECK(n != SIZE_MAX);
    h = drawn_at(g, n, 0);
    sub = drawn_at(g, n, 1);
    sup = drawn_at(g, n, 5);
    plain = drawn_at(g, n, 7);
    const drawn_glyph *mixed = drawn_at(g, n, 10), *q = drawn_at(g, n, 11);
    CHECK(h && sub && sup && plain && mixed && q);
    CHECK(sub->glyph != plain->glyph && sup->glyph != plain->glyph && sub->glyph != sup->glyph);
    CHECK(sub->size_numerator == 1 && sub->size_denominator == 6 && sup->size_numerator == 1 &&
          sup->size_denominator == 6 && sub->block == h->block && sup->block == h->block);
    CHECK(mixed->glyph == plain->glyph && mixed->size_numerator == 7 &&
          mixed->size_denominator == 72 && q->size_denominator == 72 &&
          mixed->block - h->block == (2 * inch + 36) / 72 && q->block == mixed->block);

    /* A space in a script needs no glyph of its own: `x^{s t}` takes Source Serif's superiors. */
    snprintf(source, sizeof(source), serif, "x^{s t} s");
    CHECK(output_of(source, "scripts-serif-space", ".svg", svg_extra, &svg));
    n = drawn_glyphs(&svg, g, CAP);
    bytes_free(&svg);
    CHECK(n != SIZE_MAX);
    const drawn_glyph *superior = drawn_at(g, n, 1), *t = drawn_at(g, n, 3),
                      *ordinary = drawn_at(g, n, 5);
    CHECK(superior && t && ordinary && superior->glyph != ordinary->glyph &&
          superior->size_denominator == 6 && t->size_denominator == 6 &&
          superior->block == ordinary->block);

    /* A script never changes its line's height: the 12pt glyphs of a paragraph stand on the same
     * baselines with scripts as without. */
    static const char lines[] =
        "\\paginate(t, width: 1.6in, height: 4in, margin: 0.1in){one two three four five six "
        "seven %s and %s eight nine ten eleven twelve thirteen}\n";
    static const char *const forms[2][2] = {{"H2O", "m2"}, {"H_{2}O", "m^{2}"}};
    long long baselines[2][8];
    size_t counts[2] = {0, 0};
    for (size_t form = 0; form < 2; ++form)
    {
        char text[512];
        snprintf(text, sizeof(text), lines, forms[form][0], forms[form][1]);
        CHECK(output_of(text, form ? "scripts-pitch" : "plain-pitch", ".svg", "", &svg));
        n = drawn_glyphs(&svg, g, CAP);
        bytes_free(&svg);
        CHECK(n != SIZE_MAX);
        for (size_t i = 0; i < n; ++i)
        {
            if (g[i].size_denominator != 6 ||
                (counts[form] && baselines[form][counts[form] - 1] == g[i].block))
            {
                continue;
            }
            CHECK(counts[form] < 8);
            baselines[form][counts[form]++] = g[i].block;
        }
    }
    CHECK(counts[0] >= 3 && counts[0] == counts[1]);
    for (size_t i = 0; i < counts[0]; ++i)
    {
        CHECK(baselines[0][i] == baselines[1][i]);
    }

    /* Search and copy read the plain characters, on both paths. */
    snprintf(source, sizeof(source), serif, "H_{2}O and m^{2}");
    CHECK(output_of(source, "scripts-serif-text", ".pdf", extra, &svg));
    bytes_free(&svg);
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){H_{2}O and m^{2}}\n",
                    "scripts-tinos-text", ".pdf", "", &svg));
    bytes_free(&svg);
    if (run("pdftotext -v > /dev/null 2>&1") == 0)
    {
        static const char *const names[] = {"scripts-serif-text", "scripts-tinos-text"};
        for (size_t i = 0; i < 2; ++i)
        {
            bytes text = {0};
            CHECK(pdftotext_read("", names[i], &text));
            CHECK(find_in(text.data, text.length, "H2O and m2") != NULL);
            bytes_free(&text);
        }
    }
    /* A script holds no other: refused at the inner one, with its sentence. */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){a^{b^{c}}}\n", "scripts-nested",
                     ".pdf", "") == 3);
    char err[1024];
    snprintf(err, sizeof(err), "%s/scripts-nested.err", work);
    bytes message = {0};
    CHECK(read_file(err, &message));
    CHECK(find_in(message.data, message.length,
                  ":1:43: a superscript or subscript holds no other") != NULL);
    bytes_free(&message);
    puts("PASS prose scripts: synthesized and OpenType glyphs exactly, plain text for search");
    return true;
}

static bool opentype_evidence(void)
{
    CHECK(glyph_uses("office", "ligatures") == 4);
    CHECK(glyph_uses("\\format(ligatures: false){office}", "no-ligatures") == 6);
    bytes plain = {0}, small = {0};
    CHECK(glyph_uses("Caps", "caps-plain") == 4 &&
          glyph_uses("\\format(caps: small){Caps}", "caps-small") == 4);
    char path[1024];
    snprintf(path, sizeof(path), "%s/caps-plain.svg", work);
    CHECK(read_file(path, &plain));
    snprintf(path, sizeof(path), "%s/caps-small.svg", work);
    CHECK(read_file(path, &small));
    CHECK(plain.length != small.length || memcmp(plain.data, small.data, plain.length));
    bytes_free(&plain);
    bytes_free(&small);
    /* A small-caps word broken by hyphenation keeps its small capitals on both sides: the narrow
     * setting draws every outline of the wide one, and one more, the hyphen. */
    bytes wide = {0}, narrow = {0};
    static const char *const measures[2] = {"5in", "1.6in"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[1024], extra[1200], name[32];
        snprintf(source, sizeof(source),
                 "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
                 "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt, "
                 "hyphenate: true)\n\\document(style: basic)\n"
                 "\\paginate(t, width: %s, height: 3in, margin: 0.1in){\\format(caps: "
                 "small){uncharacteristically}}\n",
                 measures[i]);
        snprintf(extra, sizeof(extra), "--format svg --library-root '%s/tests/fonts/source-serif'",
                 root);
        snprintf(name, sizeof(name), "measure-%zu", i);
        CHECK(output_of(source, name, ".svg", extra, i ? &narrow : &wide));
    }
    size_t only_narrow = 0, only_wide = 0;
    for (size_t pass = 0; pass < 2; ++pass)
    {
        const bytes *from = pass ? &narrow : &wide, *in = pass ? &wide : &narrow;
        for (const unsigned char *at = from->data;
             (at = find_in(at, from->length - (size_t)(at - from->data), "<path id=\"g")) != NULL;
             ++at)
        {
            const unsigned char *d = find_in(at, from->length - (size_t)(at - from->data), " d=\"");
            const unsigned char *end =
                d ? find_in(d + 4, from->length - (size_t)(d + 4 - from->data), "\"") : NULL;
            CHECK(d && end);
            char outline[8192];
            const size_t length = (size_t)(end - d);
            CHECK(length < sizeof(outline));
            memcpy(outline, d, length);
            outline[length] = 0;
            if (!find_in(in->data, in->length, outline))
            {
                ++*(pass ? &only_narrow : &only_wide);
            }
        }
    }
    CHECK(only_wide == 0 && only_narrow == 1);
    bytes_free(&wide);
    bytes_free(&narrow);
    puts("PASS OpenType: ligatures and small capitals change the glyphs shaped");
    return true;
}

/* Gradients (LANGUAGE_12 §5): an axial shading in the shared resources, filled through the
 * shape's own path, and the same gradient in SVG. */
static bool gradient_evidence(void)
{
    static const char source[] = "\\let(sea:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)]))\n"
                                 "\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:2in,"
                                 "height:1in,fill:sea)}\n";
    bytes pdf = {0}, svg = {0};
    CHECK(output_of(source, "gradient", ".pdf", "", &pdf));
    CHECK(find_in(pdf.data, pdf.length,
                  "/Shading << /sh0 << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [1.000000000 "
                  "1.500000000 3.000000000 1.500000000 ] /Extend [true true] /Function << "
                  "/FunctionType 2 /Domain [0 1] /C0 [1.000000000 0.000000000 0.000000000 ] /C1 "
                  "[0.000000000 0.000000000 1.000000000 ] /N 1 >>"));
    CHECK(find_in(pdf.data, pdf.length, "re W n /sh0 sh"));
    bytes_free(&pdf);
    CHECK(output_of(source, "gradient", ".svg", "--format svg", &svg));
    CHECK(find_in(svg.data, svg.length,
                  "<linearGradient id=\"litryn-gradient-0_1\" gradientUnits=\"userSpaceOnUse\" "
                  "x1=\"1.000000000\" y1=\"1.500000000\" x2=\"3.000000000\" y2=\"1.500000000\">"
                  "<stop offset=\"0.000000000\" stop-color=\"#ff0000\"/><stop "
                  "offset=\"1.000000000\" stop-color=\"#0000ff\"/></linearGradient>") &&
          find_in(svg.data, svg.length, "fill=\"url(#litryn-gradient-0_1)\""));
    bytes_free(&svg);
    /* A shape's gradient spans the shape's own bounds, not its origin. */
    static const char ring[] = "\\let(ring:\\subtract{\\ellipse(x:1in,y:1in,width:2in,height:2in)"
                               "\\ellipse(x:1.5in,y:1.5in,width:1in,height:1in)})\n"
                               "\\page(p,width:4in,height:4in){\\ring(x:0in,y:0in,"
                               "fill:\\linear-gradient([black,white]))}\n";
    CHECK(output_of(ring, "ring", ".pdf", "", &pdf));
    CHECK(find_in(pdf.data, pdf.length,
                  "/Coords [1.000000000 2.000000000 3.000000000 2.000000000 ]") &&
          find_in(pdf.data, pdf.length, "W n /sh0 sh"));
    bytes_free(&pdf);
    puts("PASS gradients: a PDF shading and an SVG gradient fill the shape");
    return true;
}

/* Page numbers (LANGUAGE_12 §7): the folios print each page's label and the last page's, and the
 * PDF's /PageLabels give a reader the same labels. */
static bool page_label_evidence(void)
{
    static const char source[] =
        "\\document(width:4in,height:4in,decorations:[folio])\n"
        "\\artwork(folio){\\frame(n,x:0.5in,y:3.5in,width:3in,height:0.4in){"
        "Folio \\page-number{} of \\page-count{}}}\n"
        "\\page(cover,numbering:none)\n"
        "\\paginate(front,numbering:roman){Preface.}\n"
        "\\paginate(body,start:1,numbering:\"x-{n}\"){Body.}\n";
    bytes pdf = {0}, text = {0};
    CHECK(output_of(source, "labels", ".pdf", "", &pdf));
    CHECK(find_in(pdf.data, pdf.length,
                  "/PageLabels << /Nums [0 << >> 1 << /S /r /St 2 >> 2 << /S /D /P "
                  "<FEFF0078002D> >> ] >>"));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    CHECK(pdftotext_read("-raw", "labels", &text));
    CHECK(find_in(text.data, text.length, "Folio of x-1") &&
          find_in(text.data, text.length, "Folio ii of x-1") &&
          find_in(text.data, text.length, "Folio x-1 of x-1"));
    bytes_free(&text);
    puts("PASS page labels: folios and /PageLabels agree");
    return true;
}

/* The document's identity is written into its PDF (LANGUAGE_12 §7), read back by pdfinfo. */
static bool identity_evidence(void)
{
    static const char source[] = "\\document(title:\"Lower Reach\",author:\"Survey Office\","
                                 "description:\"A river report\",keywords:[\"river\",\"survey\"])\n"
                                 "\\paginate(t){Text.}\n";
    bytes pdf = {0}, info = {0};
    CHECK(output_of(source, "identity", ".pdf", "", &pdf));
    CHECK(find_in(pdf.data, pdf.length, "/DisplayDocTitle true"));
    bytes_free(&pdf);
    if (!tool_available("pdfinfo", "pdfinfo -v"))
    {
        return true;
    }
    char command[2048], path[1024];
    snprintf(path, sizeof(path), "%s/identity.info", work);
    snprintf(command, sizeof(command), "pdfinfo '%s/identity.pdf' > '%s'", work, path);
    CHECK(run(command) == 0 && read_file(path, &info));
    CHECK(find_in(info.data, info.length, "Lower Reach") &&
          find_in(info.data, info.length, "Survey Office") &&
          find_in(info.data, info.length, "A river report") &&
          find_in(info.data, info.length, "river, survey"));
    bytes_free(&info);
    puts("PASS identity: title, author, subject and keywords in the PDF");
    return true;
}

/* A page written partway through a paragraph that crosses pages follows the page holding the
 * paragraph's lines before it, not its last line's: anchors are found line by line. */
static bool written_page_in_paragraph_evidence(void)
{
    char source[32768];
    size_t used = (size_t)snprintf(source, sizeof(source), "\\paginate(text){Opening words. ");
    used += (size_t)snprintf(source + used, sizeof(source) - used,
                             "\\page(map){\\frame(caption,x:1in,y:1in,width:3in,height:1in)"
                             "{MAPPAGE}} ");
    for (int i = 0; i < 400; ++i)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used,
                                 "the same paragraph runs on with word %d ", i);
    }
    used += (size_t)snprintf(source + used, sizeof(source) - used, "}\n");
    CHECK(used < sizeof(source));
    bytes pdf = {0}, text = {0};
    CHECK(output_of(source, "written-in-paragraph", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    CHECK(pdftotext_read("-raw", "written-in-paragraph", &text));
    /* The map is the second page: the first holds the opening, and the paragraph goes on after. */
    const unsigned char *first = find_in(text.data, text.length, "\f");
    CHECK(first && find_in(text.data, (size_t)(first - text.data), "Opening words."));
    const unsigned char *second =
        find_in(first + 1, text.length - (size_t)(first + 1 - text.data), "\f");
    CHECK(second && find_in(first, (size_t)(second - first), "MAPPAGE"));
    CHECK(find_in(second, text.length - (size_t)(second - text.data), "runs on with word"));
    bytes_free(&text);
    puts("PASS written page in a paragraph: after the page of the lines before it");
    return true;
}

/* A block written inside a paragraph sits inside it (LANGUAGE_12 §12): written on its own lines or
 * within one, the same PDF (P9: where a line breaks never matters); the text after it goes on with
 * no first indent and no space before, at the margin, where after a blank line it is a paragraph
 * of its own, indented. */
static bool block_in_paragraph_evidence(void)
{
    static const char *const blocks[] = {
        "\\list{\\item{One}\\item{Two}}",
        "\\verbatim{x = 1}",
        "\\table{\\row{a | b}}",
        "\\equation{x^2}",
        "\\quote{Quoted words.}",
        "\\figure{\\group(width:10mm,height:10mm,alt:\"x\"){\\mark}\\caption{A caption.}}"};
    /* Between "Before the block" and the block, and between it and "after the block.". */
    static const char *const seams[][2] = {{"\n", "\n"}, {" ", " "}, {"\n\n", "\n\n"}};
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    const bool reading = tool_available("pdftotext", "pdftotext -v");
    for (size_t k = 0; k < sizeof(blocks) / sizeof(blocks[0]); ++k)
    {
        bytes pdf[3] = {{0}};
        for (size_t f = 0; f < 3; ++f)
        {
            char body[512], source[1024], name[48];
            snprintf(body, sizeof(body), "Before the block%s%s%safter the block.", seams[f][0],
                     blocks[k], seams[f][1]);
            snprintf(source, sizeof(source),
                     "\\style(book,first-indent:6mm,space-before:10pt,space-after:4pt)\n"
                     "\\document(style:book)\n"
                     "\\artwork(mark){\\rectangle(x:0mm,y:0mm,width:10mm,height:10mm,fill:black)}\n"
                     "\\paginate(t,width:5in,height:6in,margin:0.5in){First paragraph.\n\n%s\n\n"
                     "Last.}\n",
                     body);
            snprintf(name, sizeof(name), "block-in-paragraph-%zu-%zu", k, f);
            CHECK(output_of(source, name, ".pdf", extra, &pdf[f]));
            /* For tags the block is a sibling, and the text after it a P marked continuing. */
            CHECK(
                count(&pdf[f], "/A << /O /UserProperties /P [ << /N (Continues) /V true >> ] >>") ==
                (f < 2 ? 1u : 0u));
            CHECK(count(&pdf[f], "/MarkInfo << /Marked true /UserProperties true >>") ==
                  (f < 2 ? 1u : 0u));
            if (reading)
            {
                bytes boxes = {0};
                word_box after, last;
                CHECK(pdftotext_read("-bbox", name, &boxes));
                CHECK(word_at(&boxes, "after", &after) && word_at(&boxes, "Last.", &last));
                /* The margin is 36pt; a first indent 6mm, about 17pt. */
                CHECK(f < 2 ? close_to(after.left, 36, 0.01)
                            : close_to(after.left, last.left, 0.01));
                CHECK(last.left > 50);
                bytes_free(&boxes);
            }
        }
        CHECK(pdf[0].length == pdf[1].length && !memcmp(pdf[0].data, pdf[1].data, pdf[0].length));
        CHECK(pdf[0].length != pdf[2].length || memcmp(pdf[0].data, pdf[2].data, pdf[0].length));
        for (size_t f = 0; f < 3; ++f)
        {
            bytes_free(&pdf[f]);
        }
    }
    /* An anchored visual is no such block: the text after it is a paragraph of its own. A block
     * that begins its paragraph (after a heading) is continued in layout, with no lead to tag. */
    static const char *const others[] = {
        "\\group(width:10mm,height:10mm,alt:\"x\",anchor:above){\\mark}\nafter the block.",
        "\\group(width:5mm,height:5mm,alt:\"x\",anchor:outside){\\mark}\nafter the block.",
        "\n\\heading{Head}\n\\list{\\item{One}}\nafter the block."};
    for (size_t k = 0; k < sizeof(others) / sizeof(others[0]); ++k)
    {
        char source[1024], name[48];
        snprintf(source, sizeof(source),
                 "\\style(book,first-indent:6mm,space-before:10pt,space-after:4pt)\n"
                 "\\document(style:book)\n"
                 "\\artwork(mark){\\rectangle(x:0mm,y:0mm,width:10mm,height:10mm,fill:black)}\n"
                 "\\paginate(t,width:5in,height:6in,margin:0.5in){First paragraph.\n\nLead.\n%s\n\n"
                 "Last.}\n",
                 others[k]);
        snprintf(name, sizeof(name), "block-in-paragraph-other-%zu", k);
        bytes pdf = {0};
        CHECK(output_of(source, name, ".pdf", extra, &pdf));
        CHECK(count(&pdf, "/N (Continues)") == 0);
        bytes_free(&pdf);
        if (reading)
        {
            bytes boxes = {0};
            word_box after, last;
            CHECK(pdftotext_read("-bbox", name, &boxes));
            CHECK(word_at(&boxes, "after", &after) && word_at(&boxes, "Last.", &last));
            CHECK(k < 2 ? close_to(after.left, last.left, 0.01) : close_to(after.left, 36, 0.01));
            bytes_free(&boxes);
        }
    }
    /* The text after a block continues its paragraph, so it takes no drop cap: its first word
     * stays whole, where a drop cap would set its first letter apart. */
    if (reading)
    {
        bytes pdf = {0}, boxes = {0};
        word_box after;
        CHECK(output_of("\\style(book,drop-cap:2)\n\\document(style:book)\n"
                        "\\paginate(t,width:5in,height:6in,margin:0.5in){Lead words here.\n"
                        "\\verbatim{x}\nafter the block goes on.}\n",
                        "block-in-paragraph-cap", ".pdf", extra, &pdf));
        CHECK(pdftotext_read("-bbox", "block-in-paragraph-cap", &boxes));
        CHECK(word_at(&boxes, "after", &after));
        bytes_free(&boxes);
        bytes_free(&pdf);
    }
    puts(
        "PASS block in a paragraph: one PDF on its own lines or in one, the text after it goes on");
    return true;
}

/* A page written inside a paginate's text follows the page its position falls on: the page before
 * it holds the last paragraph written before it (LANGUAGE_12 §4 rule 3). */
static bool written_page_evidence(void)
{
    char source[16384];
    size_t used = (size_t)snprintf(source, sizeof(source), "\\paginate(text){");
    for (int i = 0; i < 40; ++i)
    {
        used +=
            (size_t)snprintf(source + used, sizeof(source) - used,
                             "Before %d, a paragraph of the opening with words to fill it.\n\n", i);
    }
    used += (size_t)snprintf(source + used, sizeof(source) - used,
                             "\\page(map){\\frame(caption,x:1in,y:1in,width:3in,height:1in)"
                             "{MAPPAGE}}\n\n");
    for (int i = 0; i < 40; ++i)
    {
        used +=
            (size_t)snprintf(source + used, sizeof(source) - used,
                             "After %d, a paragraph of the closing with words to fill it.\n\n", i);
    }
    CHECK(used + 4 < sizeof(source));
    memcpy(source + used - 2, "}\n", 3);
    bytes pdf = {0}, text = {0};
    CHECK(output_of(source, "written-page", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    CHECK(pdftotext_read("-raw", "written-page", &text));
    const unsigned char *map = find_in(text.data, text.length, "MAPPAGE");
    CHECK(map);
    /* Pages are separated by form feeds: the page before the map's is its form feed's page. */
    const unsigned char *page = map;
    while (page > text.data && page[-1] != '\f')
    {
        --page;
    }
    CHECK(page > text.data);
    const unsigned char *previous = page - 1;
    while (previous > text.data && previous[-1] != '\f')
    {
        --previous;
    }
    const size_t span = (size_t)(page - previous);
    CHECK(find_in(previous, span, "Before 39,") &&
          !find_in(map, text.length - (size_t)(map - text.data), "Before"));
    bytes_free(&text);
    puts("PASS written page: after the page its position falls on");
    return true;
}

/* A page written in a paginate's text beside endnotes (LANGUAGE_12 §8): a collected note stands
 * where its \\endnotes is, never where its mark is, so a page written before \\endnotes follows the
 * text before it and precedes the notes, and one written after \\endnotes follows the notes. */
static bool written_page_beside_endnotes_evidence(void)
{
    for (int after = 0; after < 2; ++after)
    {
        char source[16384];
        size_t used = (size_t)snprintf(source, sizeof(source), "\\paginate(text){");
        for (int i = 0; i < 30; ++i)
        {
            used += (size_t)snprintf(source + used, sizeof(source) - used,
                                     "Before %d, a paragraph with a note\\endnote{NOTE %d, its "
                                     "text.} and words to fill it.\n\n",
                                     i, i);
        }
        static const char page[] = "\\page(map){\\frame(caption,x:1in,y:1in,width:3in,height:1in)"
                                   "{MAPPAGE}}\n\n";
        used += (size_t)snprintf(source + used, sizeof(source) - used, "%s\\endnotes\n\n%s",
                                 after ? "" : page, after ? page : "");
        used += (size_t)snprintf(source + used, sizeof(source) - used, "Closing words.\n}\n");
        CHECK(used + 1 < sizeof(source));
        bytes pdf = {0}, text = {0};
        CHECK(output_of(source, "written-page-notes", ".pdf", "", &pdf));
        bytes_free(&pdf);
        if (!tool_available("pdftotext", "pdftotext -v"))
        {
            return true;
        }
        CHECK(pdftotext_read("-raw", "written-page-notes", &text));
        const unsigned char *map = find_in(text.data, text.length, "MAPPAGE");
        CHECK(map);
        const size_t before = (size_t)(map - text.data);
        const size_t rest = text.length - before;
        CHECK(find_in(text.data, before, "Before 29,"));
        /* Before \\endnotes, the last notes follow the map (notes may start on its page before
         * it, as any text after a written page); after it, every note precedes the map. */
        CHECK(after ? find_in(text.data, before, "NOTE 29,") && !find_in(map, rest, "NOTE")
                    : find_in(map, rest, "NOTE 29,") && !find_in(text.data, before, "NOTE 29,"));
        bytes_free(&text);
    }
    puts(
        "PASS a page written before \\endnotes precedes the notes, one written after follows them");
    return true;
}

static bool reading_order_evidence(void)
{
    bytes pdf = {0}, text = {0};
    CHECK(output_of(READING_PAGE("lead", "after"), "read-lead", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(output_of(READING_PAGE("after", "lead"), "read-after", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    CHECK(pdftotext_read("-raw", "read-lead", &text));
    CHECK(in_order(&text, (const char *const[]){"Alpha office find effect.",
                                                "Beta painted underneath.", NULL}));
    bytes_free(&text);
    CHECK(pdftotext_read("-raw", "read-after", &text));
    CHECK(in_order(&text, (const char *const[]){"Beta painted underneath.",
                                                "Alpha office find effect.", NULL}));
    bytes_free(&text);
    if (tool_available("pdftoppm", "pdftoppm -v"))
    {
        CHECK(same_pixels("read-lead", "read-after"));
    }
    puts("PASS reading order: extraction follows the document's order, pixels do not move");
    return true;
}

/* Each word's box is where it paints, at its own size on a line of mixed sizes. */
static bool text_position_evidence(void)
{
    static const char mixed[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){\\format(font-"
        "size:40pt){Big} small \\format(font-size:8pt){tiny} end.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    static const char alone[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){small}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    static const char justified[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:justify){First words "
        "spread across the whole measure of this frame until they wrap onto one more line here.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:3in,height:1in)}\n";
    bytes pdf = {0}, a = {0}, b = {0};
    CHECK(output_of(mixed, "mixed-size", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(output_of(alone, "alone-size", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(output_of(justified, "justified", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    CHECK(pdftotext_read("-bbox", "mixed-size", &a));
    CHECK(pdftotext_read("-bbox", "alone-size", &b));
    word_box big, small, tiny, reference;
    CHECK(word_at(&a, "Big", &big) && word_at(&a, "small", &small) && word_at(&a, "tiny", &tiny));
    CHECK(word_at(&b, "small", &reference));
    /* The frame's left edge is 72pt; small keeps its unmixed width and height. */
    CHECK(close_to(big.left, 72, 0.01));
    CHECK(close_to(small.right - small.left, reference.right - reference.left, 0.01));
    CHECK(close_to(small.bottom - small.top, reference.bottom - reference.top, 0.01));
    CHECK(tiny.bottom - tiny.top < small.bottom - small.top);
    CHECK(small.bottom - small.top < big.bottom - big.top);
    bytes_free(&a);
    bytes_free(&b);
    /* A justified first line reaches the frame's right edge, 288pt. */
    CHECK(pdftotext_read("-bbox", "justified", &a));
    word_box last;
    CHECK(word_at(&a, "First", &big));
    CHECK(close_to(big.left, 72, 0.01));
    CHECK(word_at(&a, "this", &last) || word_at(&a, "frame", &last));
    CHECK(last.right <= 288.01);
    bytes_free(&a);
    puts("PASS text position: each word at its own size and place, mixed or justified");
    return true;
}

/* One glyph may read as many characters, and a hyphen a line break inserted is not a character. */
static bool text_mapping_evidence(void)
{
    char prepare[2048];
    snprintf(prepare, sizeof(prepare),
             "mkdir -p '%s/ligature-font' && for face in Regular Bold Italic BoldItalic; do "
             "cp '%s/tests/fonts/source-serif/SourceSerif4-Regular.ttf' "
             "\"%s/ligature-font/Tinos-$face.ttf\"; done",
             work, root, work);
    CHECK(run(prepare) == 0);
    static const char ligatures[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){The office finds "
        "an efficient flow.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    char source[1024], command[4096], path[1024];
    snprintf(source, sizeof(source), "%s/ligature.litryn", work);
    CHECK(write_text(source, ligatures));
    snprintf(command, sizeof(command),
             "'%s' compile '%s' -o '%s/ligature.pdf' --font-dir '%s/ligature-font' 2>/dev/null",
             litryn, source, work, work);
    CHECK(run(command) == 0);
    snprintf(path, sizeof(path), "%s/ligature.pdf", work);
    bytes pdf = {0};
    CHECK(read_file(path, &pdf));
    /* This font's ffi and fl are single glyphs: three and two characters in the map. */
    CHECK(count(&pdf, "<006600660069>") == 1 && count(&pdf, "<0066006C>") == 1);
    bytes_free(&pdf);
    static const char hyphenated[] =
        "\\story(s,through:[f]){\\block(objective:score-only,align:justify,hyphenate:true){"
        "Extraordinarily incomprehensibilities characteristically internationalization of "
        "hyphenation demonstrating representations extraordinarily.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:2.5in,height:3.5in)}\n";
    CHECK(output_of(hyphenated, "hyphenated", ".pdf", "", &pdf));
    /* The inserted hyphen is U+00AD in the map; no hyphen character reads as written text. */
    CHECK(count(&pdf, "<00AD>") == 1 && !count(&pdf, "<2010>"));
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-raw", "ligature", &text));
        CHECK(count(&text, "The office finds an efficient flow."));
        bytes_free(&text);
    }
    puts("PASS text mapping: ligatures read as their letters, an inserted hyphen as U+00AD");
    return true;
}

/* A group's transform moves a frame's text with it, its clip governs it, and nothing invisible is
 * offered. */
static bool text_scope_evidence(void)
{
#define WORD_FRAME(options) \
    "\\story(s,through:[f]){\\block(objective:fit-first,align:start){Turned words " \
    "here.}}\n" \
    "\\page(p,width:6in,height:9in){\\group" options "{\\frame(f,x:1in,y:1in," \
    "width:4in,height:1in)}}\n"
    bytes pdf = {0};
    CHECK(output_of(WORD_FRAME(""), "scope-plain", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(output_of(WORD_FRAME("(scale:150%)"), "scope-scaled", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(output_of(WORD_FRAME("(rotation:-90deg,origin:(x:1in,y:1in))"), "scope-turned", ".pdf",
                    "", &pdf));
    bytes_free(&pdf);
    /* Under opacity the outlines are in a transparency form, and the text stays on the page, inside
     * the clip of its scope, so no form has to be opened to find it. */
    CHECK(output_of(WORD_FRAME("(opacity:50%,clip:\\rectangle(x:1in,y:1in,width:1in,"
                               "height:1in))"),
                    "scope-clipped", ".pdf", "", &pdf));
    const unsigned char *page, *form;
    size_t page_length, form_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(pdf_form_stream(&pdf, 0, &form, &form_length));
    CHECK(!find_in(form, form_length, "BT\n"));
    const unsigned char *text = find_in(page, page_length, "BT\n");
    CHECK(text);
    /* Two clips: the one before the form that paints, and the one the text replays. */
    CHECK(count_in(page, (size_t)(text - page), "W n\n") == 2);
    CHECK(count_in(page, page_length, "/T0 1 Tf") == 1);
    bytes_free(&pdf);
    /* Fully transparent: nothing shows, and nothing is offered. */
    CHECK(output_of(WORD_FRAME("(opacity:0%)"), "scope-clear", ".pdf", "", &pdf));
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(!find_in(page, page_length, "BT\n"));
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        bytes a = {0}, b = {0};
        CHECK(pdftotext_read("-bbox", "scope-plain", &a));
        word_box plain, moved;
        CHECK(word_at(&a, "Turned", &plain));
        bytes_free(&a);
        CHECK(pdftotext_read("-bbox", "scope-scaled", &b));
        CHECK(word_at(&b, "Turned", &moved));
        CHECK(close_to(moved.right - moved.left, (plain.right - plain.left) * 1.5, 0.1));
        bytes_free(&b);
        CHECK(pdftotext_read("-bbox", "scope-turned", &b));
        CHECK(word_at(&b, "Turned", &moved));
        /* A quarter turn makes the word as tall as it was wide. */
        CHECK(close_to(moved.bottom - moved.top, plain.right - plain.left, 0.1));
        bytes_free(&b);
    }
#undef WORD_FRAME
    puts("PASS text scope: transforms and clips apply to the text, invisible text is not offered");
    return true;
}

/* Each page's running text appears once on that page, however many pages repeat it. */
static bool repeated_furniture_evidence(void)
{
    static const char source[] =
        "\\style(quiet,font-size:9pt,composer:line)\n"
        "\\artwork(running){\\frame(head,x:1in,y:0.5in,width:4in,height:0.5in,style:quiet){"
        "Running head}}\n"
        "\\page(one,width:6in,height:9in,decorations:[running]){\n"
        "\\frame(f,x:1in,y:2in,width:4in,height:1in)\n"
        "}\n"
        "\\page(two,width:6in,height:9in,decorations:[running]){\n"
        "\\frame(g,x:1in,y:2in,width:4in,height:1in)\n"
        "}\n"
        "\\story(s,through:[f,g]){Body words on the first "
        "page.\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}"
        "\\newline{}\\newline{}Body words on the second page.}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "furniture", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    for (int page = 1; page <= 2; ++page)
    {
        char flags[64];
        snprintf(flags, sizeof(flags), "-f %d -l %d -raw", page, page);
        bytes text = {0};
        CHECK(pdftotext_read(flags, "furniture", &text));
        CHECK(count(&text, "Running head") == 1);
        /* The body comes first: furniture is read after what the document says. */
        CHECK(in_order(&text, (const char *const[]){"Body words", "Running head", NULL}));
        bytes_free(&text);
    }
    puts("PASS repeated furniture: once per page, after the page's own text");
    return true;
}

typedef struct annotation
{
    double rect[4]; /* left, bottom, right, top; y up, in points. */
    bool quad;
    char action[256];
} annotation;

/* Every link annotation in the file, in object order, by this reader and not the emitter's. */
static size_t annotations_of(const bytes *pdf, annotation *out, size_t capacity)
{
    size_t found = 0;
    const unsigned char *at = pdf->data;
    while ((at = find_in(at, pdf->length - (size_t)(at - pdf->data), "/Subtype /Link")) != NULL)
    {
        const unsigned char *end = find_in(at, pdf->length - (size_t)(at - pdf->data), "endobj");
        if (!end || found == capacity)
        {
            return found;
        }
        const size_t length = (size_t)(end - at);
        const unsigned char *rect = find_in(at, length, "/Rect [");
        const unsigned char *action = find_in(at, length, "/A <<");
        annotation *a = &out[found++];
        *a = (annotation){.quad = find_in(at, length, "/QuadPoints [") != NULL};
        if (rect)
        {
            sscanf((const char *)rect + 7, "%lf %lf %lf %lf", &a->rect[0], &a->rect[1], &a->rect[2],
                   &a->rect[3]);
        }
        if (action)
        {
            const size_t rest = (size_t)(end - action);
            const size_t copied = rest < sizeof(a->action) - 1 ? rest : sizeof(a->action) - 1;
            memcpy(a->action, action, copied);
            a->action[copied] = 0;
        }
        at = end;
    }
    return found;
}

#define LINK_PAGES(styles, reference) \
    styles "\\story(s,through:[f,g]){\\block(objective:fit-first,align:start){\n" \
           "\\heading(start,level:1){Opening words}\n\n" \
           "Some words before " \
           "\\link(\"https://example.org/a b(c)é\"){a link whose words run across the " \
           "wrapped line of this frame} and after. See \\link(far){the far part}" reference \
           ".\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}" \
           "\\newline{}\\newline{}\\newline{}\\newline{}\\newline{}\n\n" \
           "\\heading(far,level:2){Far heading}\n\n" \
           "Closing words.}}\n" \
           "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:2.5in," \
           "height:3in)}\n" \
           "\\page(q,width:6in,height:9in){\\frame(g,x:1.5in,y:2in,width:3in," \
           "height:2in)}\n"

/* What a link is: real annotations placed over its words, whatever it looks like. */
static bool link_evidence(void)
{
    bytes plain = {0}, styled = {0};
    CHECK(output_of(LINK_PAGES("", ", \\ref(far)"), "links", ".pdf", "", &plain));
    /* Declaring how links look changes the look, and nothing about where or what they are. */
    CHECK(output_of(LINK_PAGES("\\style(link, for: \\link,color:(r:0,g:0,b:200),underline:true)\n",
                               ", \\ref(far)"),
                    "links-styled", ".pdf", "", &styled));
    annotation a[16], b[16];
    const size_t count_a = annotations_of(&plain, a, 16);
    const size_t count_b = annotations_of(&styled, b, 16);
    /* Two lines of the external link, the internal link, and the reference's generated text. */
    CHECK(count_a >= 4 && count_a == count_b);
    size_t external = 0, internal = 0;
    for (size_t i = 0; i < count_a; ++i)
    {
        CHECK(!strcmp(a[i].action, b[i].action));
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(close_to(a[i].rect[k], b[i].rect[k], 0.001));
        }
        external += strstr(a[i].action, "/S /URI") != NULL;
        internal += strstr(a[i].action, "/S /GoTo /D /far") != NULL;
    }
    CHECK(external >= 2 && internal >= 2);
    CHECK(!count(&plain, "/JavaScript") && !count(&plain, "/Launch"));
    /* The address is ASCII: the space and the é are percent-encoded (hex of "%20" and "%C3%A9"). */
    CHECK(count(&plain, "253230") >= 2 && count(&plain, "254333254139") >= 2);
    bytes_free(&styled);
    if (!tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes_free(&plain);
        return true;
    }
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "-url", "links", &report));
    CHECK(count(&report, "https://example.org/a%20b(c)%C3%A9") >= 2);
    bytes_free(&report);
    CHECK(tool_read("pdfinfo", "-dests", "links", &report));
    /* Each target is named with its page and place: Far heading's line is in the second frame,
     * 1.5in from the left, on page two, level with where pdftotext finds the heading. */
    const unsigned char *far = find_in(report.data, report.length, "\"far\"");
    CHECK(far && find_in(report.data, report.length, "\"start\""));
    unsigned long page = 0;
    double left = 0, top = 0;
    const unsigned char *line = far;
    while (line > report.data && line[-1] != '\n')
    {
        --line;
    }
    CHECK(sscanf((const char *)line, "%lu [ XYZ %lf %lf", &page, &left, &top) == 3 ||
          sscanf((const char *)line, " %lu [ XYZ %lf %lf", &page, &left, &top) == 3);
    CHECK(page == 2 && close_to(left, 108, 0.01));
    bytes_free(&report);
    bytes heading = {0};
    word_box far_word;
    CHECK(pdftotext_read("-f 2 -l 2 -bbox", "links", &heading));
    CHECK(word_at(&heading, "Far", &far_word));
    CHECK(close_to(648 - top, far_word.top, 4));
    bytes_free(&heading);
    /* Over the words: each annotation's box holds the words pdftotext finds on its line. */
    bytes boxes = {0};
    CHECK(pdftotext_read("-bbox", "links", &boxes));
    word_box first, last_word;
    CHECK(word_at(&boxes, "a", &first));
    CHECK(word_at(&boxes, "frame", &last_word));
    CHECK(first.top < last_word.top); /* The link wraps. */
    bool over_first = false, over_last = false;
    const double page_height = 648;
    for (size_t i = 0; i < count_a; ++i)
    {
        if (!strstr(a[i].action, "/S /URI"))
        {
            continue;
        }
        const double top_edge = page_height - a[i].rect[3];
        const double bottom_edge = page_height - a[i].rect[1];
        over_first |= close_to(a[i].rect[0], first.left, 0.01) &&
                      (first.top + first.bottom) / 2 > top_edge &&
                      (first.top + first.bottom) / 2 < bottom_edge;
        over_last |= a[i].rect[2] > last_word.right - 0.01 &&
                     (last_word.top + last_word.bottom) / 2 > top_edge &&
                     (last_word.top + last_word.bottom) / 2 < bottom_edge;
    }
    CHECK(over_first && over_last);
    bytes_free(&boxes);
    bytes_free(&plain);
    /* Under a turn the box still surrounds the word, and the real corners are given as well. */
    static const char turned[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){Before "
        "\\link(\"https://example.org\"){turned} after.}}\n"
        "\\page(p,width:6in,height:9in){\\group(rotation:-90deg,origin:(x:1in,y:1in)){"
        "\\frame(f,x:1in,y:1in,width:4in,height:1in)}}\n";
    CHECK(output_of(turned, "link-turned", ".pdf", "", &plain));
    annotation one[2];
    CHECK(annotations_of(&plain, one, 2) == 1 && one[0].quad);
    CHECK(pdftotext_read("-bbox", "link-turned", &boxes));
    CHECK(word_at(&boxes, "turned", &first));
    CHECK(close_to(page_height - one[0].rect[3], first.top, 0.01));
    CHECK(close_to(page_height - one[0].rect[1], first.bottom, 0.01));
    bytes_free(&boxes);
    bytes_free(&plain);
    /* In a turned table cell (LANGUAGE_12 §8) the box turns with the words: a quarter-turned
     * link's box stands upright along them, a half-turned one's over them upside down. */
    static const char cells[] =
        "\\paginate(s){\\table{\\row{\\cell(rotation:90deg){see \\link(\"https://example.org\"){"
        "the site}} | \\cell(rotation:180deg){go \\link(\"https://example.org/b\"){there}} | "
        "x}}\n\n"
        "After.}\n";
    CHECK(output_of(cells, "link-cells", ".pdf", "", &plain));
    annotation two[3];
    CHECK(annotations_of(&plain, two, 3) == 2);
    CHECK(pdftotext_read("-bbox", "link-cells", &boxes));
    static const char *const held[3] = {"the", "site", "there"};
    for (size_t k = 0; k < 3; ++k)
    {
        word_box w;
        CHECK(word_at(&boxes, held[k], &w));
        const annotation *box = &two[k < 2 ? 0 : 1];
        const double x = (w.left + w.right) / 2, y = page_height - (w.top + w.bottom) / 2;
        CHECK(x > box->rect[0] && x < box->rect[2] && y > box->rect[1] && y < box->rect[3]);
    }
    /* Turned a quarter: narrower across than along. */
    CHECK(two[0].rect[2] - two[0].rect[0] < two[0].rect[3] - two[0].rect[1]);
    bytes_free(&boxes);
    bytes_free(&plain);
    puts("PASS links: annotations over their words, URI and GoTo, across lines and pages, turned "
         "with their text");
    return true;
}

/* Reads one PDF's own bookkeeping: every marked sequence on a page must be named, under the same
 * type, by the entry the parent tree holds for its MCID. Nothing here trusts the emitter's order.
 */
static bool parent_tree_agrees(const bytes *pdf, size_t page, size_t *sequences)
{
    const unsigned char *stream;
    size_t stream_length;
    CHECK(pdf_page_stream(pdf, page, &stream, &stream_length));
    const unsigned char *nums = find_in(pdf->data, pdf->length, "/Nums [ ");
    CHECK(nums);
    char key[32];
    /* Pages hold the first keys, in order. */
    const unsigned char *array = nums + 8;
    for (size_t p = 0; p < page; ++p)
    {
        array = find_in(array, pdf->length - (size_t)(array - pdf->data), "] ");
        CHECK(array);
        array += 2;
    }
    snprintf(key, sizeof(key), "%zu [ ", page);
    CHECK(!memcmp(array, key, strlen(key)));
    array += strlen(key);
    size_t mcid = 0;
    const unsigned char *at = stream;
    const unsigned char *end = stream + stream_length;
    while ((at = find_in(at, (size_t)(end - at), " << /MCID ")) != NULL)
    {
        const unsigned char *name = at;
        while (name > stream && *name != '/')
        {
            --name;
        }
        const size_t name_length = (size_t)(at - name);
        CHECK(strtoul((const char *)at + 10, NULL, 10) == mcid);
        char *after = NULL;
        const unsigned long object = strtoul((const char *)array, &after, 10);
        CHECK(object && !memcmp(after, " 0 R ", 5));
        array = (const unsigned char *)after + 5;
        const unsigned char *element;
        size_t element_length;
        CHECK(pdf_object(pdf, object, &element, &element_length));
        char want[32];
        snprintf(want, sizeof(want), "/S %.*s ", (int)name_length, (const char *)name);
        CHECK(find_in(element, element_length, "/Type /StructElem"));
        CHECK(find_in(element, element_length, want));
        ++mcid;
        at += 10;
    }
    CHECK(array[0] == ']');
    *sequences = mcid;
    return true;
}

static bool struct_shows(const bytes *tree, const char *const *lines)
{
    return in_order(tree, lines);
}

/* The tagged profile, read back by poppler's own structure reader and by the parser above. */
static bool tagged_structure_evidence(void)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/examples/tagged-publication.litryn", root);
    bytes source = {0}, pdf = {0};
    CHECK(read_file(path, &source));
    CHECK(output_of((const char *)source.data, "tagged", ".pdf", "", &pdf));
    bytes_free(&source);
    /* The catalog says so, the document says its language, every page says its key. */
    CHECK(count(&pdf, "/MarkInfo << /Marked true >> /StructTreeRoot ") == 1);
    CHECK(count(&pdf, "/Type /StructTreeRoot") == 1);
    CHECK(count(&pdf, "/Lang (en-us)") + count(&pdf, "/Lang (en-US)") == 1);
    CHECK(count(&pdf, "/S /Span /P ") == 1 && count(&pdf, "/Lang (fr) ") == 1);
    CHECK(count(&pdf, "/StructParents 0 ") == 1 && count(&pdf, "/StructParents 1 ") == 1);
    /* What is not the document is marked apart: the band, the outlines, and the running head. */
    const unsigned char *page;
    size_t page_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(count_in(page, page_length, "/Artifact << /Type /Pagination >> BDC") == 1);
    const unsigned char *band = find_in(page, page_length, "/Artifact BMC\nq\n");
    CHECK(band && find_in(band, page_length - (size_t)(band - page), "0.25")); /* Its height. */
    CHECK(find_in(page, page_length, "/Figure << /MCID "));
    /* Marked content balances on every page, and a text object never straddles it. */
    for (size_t p = 0; p < 2; ++p)
    {
        CHECK(pdf_page_stream(&pdf, p, &page, &page_length));
        CHECK(count_in(page, page_length, " BDC\n") + count_in(page, page_length, " BMC\n") ==
              count_in(page, page_length, "EMC\n"));
        CHECK(count_in(page, page_length, "BT\n") == count_in(page, page_length, "ET\n"));
        size_t sequences = 0;
        CHECK(parent_tree_agrees(&pdf, p, &sequences));
        CHECK(sequences > 0);
    }
    /* Every link fragment is an annotation with its own parent tree key and an OBJR to it. */
    annotation links[16];
    const size_t link_count = annotations_of(&pdf, links, 16);
    CHECK(link_count >= 5);
    CHECK(count(&pdf, "/StructParent ") == link_count);
    CHECK(count(&pdf, "/Type /OBJR") == link_count);
    bytes_free(&pdf);
    if (!tool_available("pdfinfo", "pdfinfo -v"))
    {
        return true;
    }
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "", "tagged", &report));
    CHECK(count(&report, "Tagged:          yes") == 1);
    bytes_free(&report);
    CHECK(tool_read("pdfinfo", "-struct-text", "tagged", &report));
    CHECK(struct_shows(&report, (const char *const[]){
                                    "Document\n", "  H1 (block)\n    \"What a reader is told\"\n",
                                    "  P (block)\n    \"Read on to \"\n    Link (inline)\n"
                                    "      \"the details on the next page\"\n      Object ",
                                    "    Link (inline)\n      \"project page",
                                    "  L (block)\n    LI (block)\n      Lbl (block)\n"
                                    "        \"1.\"\n      LBody (block)\n        P (block)\n"
                                    "          \"A numbered item",
                                    /* The nested list is inside its item's body. */
                                    "        L (block)\n          LI (block)\n"
                                    "            Lbl (block)\n",
                                    "                \"A nested point.\"",
                                    "  Figure [\"A gradient from dark to light\"]",
                                    "    Caption\n      \"Figure 1. The gradient",
                                    "  H2 (block)\n    \"The details\"\n",
                                    /* The generated reference is a link and reads in place. */
                                    "    Link (inline)\n      \"Figure 1\"\n      Object ",
                                    /* Its footnote reads at its mark, its French as a Span. */
                                    "    Note (inline)\n      Lbl (block)\n        \"1\"\n"
                                    "      P (block)\n        \"Written as its picture's alt.\"\n",
                                    "    Span (inline)\n      \"comme il se doit\"\n",
                                    /* A quotation holds its own paragraphs. */
                                    "  BlockQuote\n    P (block)\n      \"A quotation",
                                    /* Painted first of all, read last of all. */
                                    "\"A sidebar painted first and read last.\"", NULL}));
    /* Furniture is on both pages and not in the document. */
    CHECK(!count(&report, "The tagged publication"));
    bytes_free(&report);
    bytes text = {0};
    CHECK(pdftotext_read("-raw", "tagged", &text));
    CHECK(count(&text, "The tagged publication") == 2);
    bytes_free(&text);
    puts("PASS tagged structure: headings, lists, quotation, figure, links and order, read back by "
         "poppler");
    return true;
}

/* An item whose body opens with a nested list (LANGUAGE_12 §12) is tagged as any item: its label,
 * then its body holding the nested list, whose items hold theirs; the next item follows. */
static bool tagged_nested_list_first(void)
{
    static const char source[] =
        "\\paginate(p,width:4in,height:4in,margin:0.5in){\\list(kind: numbered){\\item{"
        "\\list(kind: numbered){\\item{inner}\\item{second}}}\\item{outer}}}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "tag-nested-first", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /L ") == 2 && count(&pdf, "/S /LI ") == 4 &&
          count(&pdf, "/S /Lbl ") == 4);
    bytes_free(&pdf);
    if (!tool_available("pdfinfo", "pdfinfo -v"))
    {
        return true;
    }
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "-struct-text", "tag-nested-first", &report));
    CHECK(struct_shows(
        &report, (const char *const[]){"  L (block)\n    LI (block)\n      Lbl (block)\n"
                                       "        \"1.\"\n      LBody (block)\n        L (block)\n"
                                       "          LI (block)\n            Lbl (block)\n"
                                       "              \"1.\"\n            LBody (block)\n"
                                       "              P (block)\n                \"inner\"\n",
                                       "              \"second\"\n    LI (block)\n"
                                       "      Lbl (block)\n        \"2.\"\n",
                                       "          \"outer\"\n", NULL}));
    bytes_free(&report);
    puts("PASS tagged nested list at an item's start: the inner list in the item's body");
    return true;
}

/* A table's structure (LANGUAGE_12 §8), read back by the parser above and by poppler: a Table
 * holding its Caption, a THead of TH column headers and a TBody of TD cells, one TR a row; a cell
 * spanning rows or columns says so; an empty cell is still a TD; the header row repeated on the
 * next page is pagination furniture, in no element. */
static bool tagged_table_evidence(void)
{
    static const char source[] =
        "\\story(s,through:[f,g]){\\block(objective:fit-first,align:start){Before.\n\n"
        "\\table(header-rows:1){\\caption{The tides.}\n"
        "\\row{Time | Height | Note}\n"
        "\\row{\\cell(row-span:2){06:12} | 2.4 m | High}\n"
        "\\row{\\cell(span:2){Calm}}\n"
        "\\row{a |  | c}\n"
        "\\row{d | e | f}\n\\row{g | h | i}\n\\row{j | k | l}\n\\row{m | n | o}}\n\n"
        "After.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1.75in)}\n"
        "\\page(q,width:6in,height:9in){\\frame(g,x:1in,y:1in,width:4in,height:5in)}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "tag-table", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Table ") == 1 && count(&pdf, "/S /Caption ") == 1);
    CHECK(count(&pdf, "/S /THead ") == 1 && count(&pdf, "/S /TBody ") == 1 &&
          !count(&pdf, "/S /TFoot "));
    CHECK(count(&pdf, "/S /TR ") == 8 && count(&pdf, "/S /TH ") == 3 &&
          count(&pdf, "/S /TD ") == 19);
    CHECK(count(&pdf, "/Scope /Column ") == 3 && count(&pdf, "/RowSpan 2 ") == 1 &&
          count(&pdf, "/ColSpan 2 ") == 1);
    /* Broken onto the second page, its header row painted there again as furniture. */
    for (size_t p = 0; p < 2; ++p)
    {
        const unsigned char *page;
        size_t page_length;
        CHECK(pdf_page_stream(&pdf, p, &page, &page_length));
        CHECK(count_in(page, page_length, " BDC\n") + count_in(page, page_length, " BMC\n") ==
              count_in(page, page_length, "EMC\n"));
        CHECK(!p || count_in(page, page_length, "/Artifact << /Type /Pagination >> BDC") >= 1);
        size_t sequences = 0;
        CHECK(parent_tree_agrees(&pdf, p, &sequences));
        CHECK(sequences > 0);
    }
    bytes_free(&pdf);
    if (!tool_available("pdfinfo", "pdfinfo -v"))
    {
        return true;
    }
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "-struct-text", "tag-table", &report));
    CHECK(struct_shows(&report, (const char *const[]){
                                    "\"Before.\"", "  Table", "    Caption",
                                    "\"Table 1. The tides.\"", "    THead", "      TR",
                                    "        TH", "\"Time\"", "    TBody", "      TR", "        TD",
                                    "\"06:12\"", "\"Calm\"", "\"m\"", "\"After.\"", NULL}));
    /* Read once: the repetition is not in the document. */
    CHECK(count(&report, "\"Time\"") == 1);
    bytes_free(&report);
    /* Painted on both pages all the same. */
    bytes text = {0};
    CHECK(pdftotext_read("-raw", "tag-table", &text));
    CHECK(count(&text, "Time") == 2);
    bytes_free(&text);
    /* A list in a cell is read inside its TD, the cell beside it after it. */
    static const char listed[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){"
        "\\table{\\row{\\cell{\\list{\\item{One}\n\\item{Two}}} | Beside}}}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:5in)}\n";
    CHECK(output_of(listed, "tag-table-list", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(tool_read("pdfinfo", "-struct-text", "tag-table-list", &report));
    CHECK(struct_shows(&report,
                       (const char *const[]){"  Table", "    TBody", "      TR", "        TD",
                                             "          L", "            LI", "\"One\"", "\"Two\"",
                                             "        TD", "\"Beside\"", NULL}));
    bytes_free(&report);
    puts("PASS tagged tables: Table, Caption, THead and TBody, TR, TH and TD with their spans, an "
         "empty cell kept, the repeated header row furniture, read back by poppler");
    return true;
}

/* A paragraph across pages is one element; a figure in a transparency group stays reachable. */
/* A non-printing layer (LANGUAGE_12 §12): its content lays out and its pages stay, but nothing of
 * it is painted, offered as text, tagged, linked or named in output, and nothing may refer to it.
 * The same document with the layer printing is the control. */
#define NON_PRINTING(listed, ref) \
    "\\document(layers:[art,notes],default-layer:art" listed ")\n" \
    "\\story(s,through:[f]){\\heading(shown,level:1){Printed heading}\n\n" \
    "Printed words here" ref ".}\n" \
    "\\story(n,through:[g]){\\heading(hidden,level:1){Hidden heading}\n\n" \
    "Hidden words here, \\link(shown){a hidden link}.}\n" \
    "\\page(p,width:6in,height:9in){\n" RECT_AT( \
        "0in", "0in", "1in", "1in", "1", "2", \
        "3") "\\frame(f,x:1in,y:1in,width:4in,height:2in)\n" \
             "\\group(layer:notes){\n" RECT_AT( \
                 "2in", "6in", "1in", "1in", "44", "55", \
                 "66") "\\image(\"resources/gradient.png\",x:0in,y:7in,width:1in)\n" \
                       "\\frame(g,x:1in,y:4in,width:4in,height:1.5in)}\n" \
                       "}\n" \
                       "\\page(q,width:6in,height:9in){\\group(layer:notes){" RECT_AT( \
                           "1in", "1in", "1in", "1in", "101", "102", "103") "}}\n"

/* How many paint records in facts end in no stroke, colour r, g, b, and no image. */
static size_t facts_paint(const bytes *facts, unsigned r, unsigned g, unsigned b)
{
    const uint64_t words[5] = {0, r, g, b, 0};
    unsigned char needle[40];
    for (size_t i = 0; i < 40; ++i)
    {
        needle[i] = (unsigned char)(words[i / 8] >> (8 * (i % 8)));
    }
    size_t found = 0;
    for (size_t i = 0; i + sizeof(needle) <= facts->length; ++i)
    {
        found += !memcmp(facts->data + i, needle, sizeof(needle));
    }
    return found;
}

static bool non_printing_evidence(void)
{
    bytes pdf = {0}, shown = {0}, svg = {0}, facts = {0};
    CHECK(output_of(NON_PRINTING(",non-printing:[notes]", ""), "np", ".pdf", "", &pdf));
    CHECK(output_of(NON_PRINTING("", ""), "np-shown", ".pdf", "", &shown));
    /* 1, 2, 3 over 255 prints; 44, 55, 66 and 101, 102, 103 do not, nor the image. */
    const char *kept = "0.003921569 0.007843137 0.011764706 rg";
    const char *marked = "0.172549020 0.215686275 0.258823529 rg";
    const char *under = "0.396078431 0.400000000 0.403921569 rg";
    CHECK(count(&pdf, kept) == 1 && !count(&pdf, marked) && !count(&pdf, under));
    CHECK(count(&shown, kept) == 1 && count(&shown, marked) == 1 && count(&shown, under) == 1);
    CHECK(!count(&pdf, "/Subtype /Image") && count(&shown, "/Subtype /Image") == 1); /* Opaque. */
    /* Its pages stay: a page holding only non-printing content is still a page. */
    CHECK(count(&pdf, "/Type /Page ") == 2 && count(&shown, "/Type /Page ") == 2);
    /* Not tagged: one heading, one paragraph, and no link, where the control has two of each. */
    CHECK(count(&pdf, "/S /H1") == 1 && count(&pdf, "/S /P ") == 1 && !count(&pdf, "/S /Link"));
    CHECK(count(&shown, "/S /H1") == 2 && count(&shown, "/S /P ") == 2 &&
          count(&shown, "/S /Link") == 1);
    /* Its heading is no bookmark either. */
    CHECK(count(&pdf, "/Dest [") == 1 && count(&shown, "/Dest [") == 2);
    CHECK(!count(&pdf, "/Subtype /Link"));
    const unsigned char *page;
    size_t page_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length) && balanced(page, page_length));
    /* The standalone page and the facts leave its paint out too. */
    static const char one_page[] =
        "\\document(layers:[art,notes],default-layer:art,non-printing:[notes])\n"
        "\\story(n,through:[g]){Hidden words.}\n" PAGE_OPEN RECT_AT(
            "0in", "0in", "1in", "1in", "1", "2",
            "3") "\\group(layer:notes){\n" RECT_AT("2in", "6in", "1in", "1in", "44", "55",
                                                   "66") "\\image(\"resources/"
                                                         "gradient.png\",x:0in,y:"
                                                         "7in,width:1in)\n"
                                                         "\\frame(g,x:1in,y:4in,width:4in,"
                                                         "height:1.5in)}\n}\n";
    CHECK(output_of(one_page, "np-page", ".svg", "", &svg));
    CHECK(count(&svg, "#010203") == 1 && !count(&svg, "#2c3742") && !count(&svg, "data:image") &&
          !count(&svg, "<use "));
    CHECK(output_of(NON_PRINTING(",non-printing:[notes]", ""), "np-facts", ".ltf", "", &facts));
    /* A drawn shape has no name in the facts: its record ends with its stroke, its colour and no
     * image, five little-endian words. */
    CHECK(facts_paint(&facts, 1, 2, 3) == 1 && !facts_paint(&facts, 44, 55, 66) &&
          !facts_paint(&facts, 101, 102, 103));
    CHECK(count(&facts, "Printed words") == 1 && !count(&facts, "Hidden"));
    bytes_free(&pdf);
    bytes_free(&shown);
    bytes_free(&svg);
    bytes_free(&facts);
    /* A reference to it refuses at the reference, as a missing target does. */
    CHECK(compile_as(NON_PRINTING(",non-printing:[notes]", ", see \\ref(hidden)"), "np-ref", ".pdf",
                     "") == 7);
    CHECK(compile_as(NON_PRINTING("", ", see \\ref(hidden)"), "np-ref-shown", ".pdf", "") == 0);
    /* By layer: a decoration whose artwork is on it, with its repeated text; a paginate whose
     * text is on it; and a page written in a paginate's text holding only its content, which is
     * still a page. */
#define BY_LAYER(listed) \
    "\\document(layers:[art,notes],default-layer:art" listed ")\n" \
    "\\artwork(stamp){\\group(layer:notes){" RECT_AT( \
        "4in", "0.3in", "1in", "0.4in", "44", "55", \
        "66") "\\frame(stamp-text,x:4in,y:0.8in,width:1.5in,height:0.5in){Stampwords}}}\n" \
              "\\paginate(body,decorations:[stamp]){Bodywords here.\n\n" \
              "\\page(w){\\group(layer:notes){" RECT_AT( \
                  "1in", "1in", "1in", "1in", "44", "55", \
                  "66") "}}\n\nMore bodywords.}\n" \
                        "\\paginate(memo,layer:notes){\\heading(memo-head,level:1){Memoheading}" \
                        "\n\nMemowords.}\n"
    CHECK(output_of(BY_LAYER(",non-printing:[notes]"), "np-layer", ".pdf", "", &pdf));
    CHECK(output_of(BY_LAYER(""), "np-layer-shown", ".pdf", "", &shown));
    CHECK(count(&pdf, "/Type /Page ") == 3 && count(&shown, "/Type /Page ") == 3);
    CHECK(!count(&pdf, marked) && count(&shown, marked) == 3);
    CHECK(!count(&pdf, "/S /H1") && count(&shown, "/S /H1") == 1);
    bytes_free(&pdf);
    bytes_free(&shown);
#undef BY_LAYER
    /* Read with poppler: the printed words only. */
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("", "np", &text));
        CHECK(count(&text, "Printed words") == 1 && !count(&text, "Hidden"));
        bytes_free(&text);
        CHECK(pdftotext_read("", "np-shown", &text));
        CHECK(count(&text, "Hidden words") == 1);
        bytes_free(&text);
        CHECK(pdftotext_read("", "np-layer", &text));
        CHECK(count(&text, "Bodywords") == 1 && !count(&text, "Stampwords") &&
              !count(&text, "Memo"));
        bytes_free(&text);
        CHECK(pdftotext_read("", "np-layer-shown", &text));
        CHECK(count(&text, "Stampwords") >= 1 && count(&text, "Memowords") == 1);
        bytes_free(&text);
    }
    if (tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes report = {0};
        CHECK(tool_read("pdfinfo", "-struct-text", "np", &report));
        CHECK(count(&report, "Printed heading") == 1 && !count(&report, "Hidden"));
        bytes_free(&report);
    }
    puts("PASS non-printing layer: laid out and paged, absent from PDF, SVG, facts, text and tags; "
         "no reference to it");
    return true;
}

#undef NON_PRINTING

/* Bookmarks (LANGUAGE_12 §7): each heading read in the tag tree is an outline item titled with its
 * plain text (its number, maths as TeX, scripts' plain characters, no soft hyphen, no note mark,
 * white space collapsed), nested under the nearest heading before it of a lower level, going to
 * the first line it is read on; a document without headings has no outline. */
static bool bookmark_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    bytes pdf = {0};
    CHECK(output_of("\\style(for: \\heading(level: 1), numbering: \"{n}\", break-before: page)\n"
                    "\\paginate(t, width: 4in, height: 5in){"
                    "\\heading(level: 1){Area of \\(\\pi r^2\\)   discs\\footnote{A note.}}\n\n"
                    "Text.\n\n\\heading(level: 3){Deep H_{2}O\\-ish}\n\nText.\n\n"
                    "\\heading(level: 2){Second & <third>}\n\nText.\n\n"
                    "\\heading(level: 1){The \\(\\frac{a}{b}\\) chapter}\n\nMore.\n}\n",
                    "bookmarks", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/Type /Outlines /First ") == 1 && count(&pdf, "/Outlines ") == 2);
    CHECK(count(&pdf, "/Dest [") == 4);
    /* "1 Area of \pi r^2 discs", open over its two, then its sibling. */
    CHECK(count(&pdf, "/Title <FEFF0031002000410072006500610020006F00660020005C0070006900200072005E"
                      "0032002000640069007300630073> ") == 1);
    CHECK(count(&pdf, "/Count 2 /Dest [") == 1 && count(&pdf, "/Count 4 >>") == 1);
    bytes_free(&pdf);
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){Only \\emph{prose}.}\n", "no-bookmarks",
                    ".pdf", "", &pdf));
    CHECK(!count(&pdf, "/Outlines") && !count(&pdf, "/Dest ["));
    bytes_free(&pdf);
    if (!tool_available("pdftohtml", "pdftohtml -v"))
    {
        return true;
    }
    bytes outline = {0};
    CHECK(tool_read("pdftohtml", "-xml -stdout -i", "bookmarks", &outline));
    CHECK(count(&outline, "<outline>\n<item page=\"1\">1 Area of \\pi r^2 discs</item>\n<outline>\n"
                          "<item page=\"1\">Deep H2Oish</item>\n"
                          "<item page=\"1\">Second &amp; &lt;third&gt;</item>\n</outline>\n"
                          "<item page=\"2\">2 The \\frac{a}{b} chapter</item>\n</outline>") == 1);
    bytes_free(&outline);
    puts("PASS bookmarks: headings as a nested outline of plain titles, read by poppler");
    return true;
}

/* Note and Span (LANGUAGE_12 §7, tags from structure, in reading order): a footnote is a Note read
 * where its mark stands, the mark its Lbl and its paragraphs inside it, wherever it was written (a
 * cell, an item); its number where it is set repeats the mark and is no element. A run in another
 * language than its paragraph's is a Span with its /Lang, inside the link it is written in, holding
 * the maths written in it. Endnotes stay the items of their list. */
static bool note_span_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    bytes pdf = {0};
    CHECK(output_of("\\paginate(t, width: 4in, height: 4in){First\\footnote{Note one.} paragraph "
                    "\\link(\"https://example.org\"){in a \\format(language: de){deutsch \\(x^2\\) "
                    "Wort} link}.\n\nSecond \\format(language: de){deutsch Wort} paragraph"
                    "\\endnote{End note.}.\n\n\\format(language: fr){Un paragraphe "
                    "\\format(language: en-US){English} fin.}\n\n"
                    "\\table{\\row{Cell\\footnote{In a cell.} | b}}\n\n\\endnotes\n}\n",
                    "notes-spans", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Note ") == 2 && count(&pdf, "/S /Span ") == 3);
    CHECK(count(&pdf, "/S /Span /P ") == 3 && count(&pdf, "/Lang (de) ") == 2 &&
          count(&pdf, "/Lang (en-us) /K") == 1);
    const unsigned char *page;
    size_t page_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length) && balanced(page, page_length));
    size_t sequences = 0;
    CHECK(parent_tree_agrees(&pdf, 0, &sequences) && sequences > 0);
    bytes_free(&pdf);
    if (!tool_available("pdfinfo", "pdfinfo -v") || !tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "-struct-text", "notes-spans", &report));
    CHECK(struct_shows(
        &report,
        (const char *const[]){
            "  P (block)\n    \"First\"\n    Note (inline)\n      Lbl (block)\n        \"1\"\n"
            "      P (block)\n        \"Note one.\"\n    \" paragraph \"\n    Link (inline)\n"
            "      \"in a \"\n      Span (inline)\n        \"deutsch \"\n        Formula "
            "[\"x^2\"]\n",
            "        \"Wort\"\n      \" link\"\n",
            "    \"Second \"\n    Span (inline)\n      \"deutsch Wort\"\n    \" paragraph1.\"\n",
            "    \"Un paragraphe \"\n    Span (inline)\n      \"English\"\n    \" fin.\"\n",
            "        TD\n          P (block)\n            \"Cell\"\n            Note (inline)\n"
            "              Lbl (block)\n                \"2\"\n              P (block)\n"
            "                \"In a cell.\"\n",
            "    LI (block)\n      Lbl (block)\n        \"1\"\n      LBody (block)\n"
            "        P (block)\n          \"End note.\"\n",
            NULL}));
    bytes_free(&report);
    bytes text = {0};
    CHECK(pdftotext_read("-raw", "notes-spans", &text));
    CHECK(in_order(&text, (const char *const[]){"First1 paragraph in a deutsch x^2", "Wort link.",
                                                "Second deutsch Wort paragraph1.",
                                                "Un paragraphe English fin.", NULL}));
    bytes_free(&text);
    puts("PASS notes and spans: a footnote's Note at its mark, a language's Span, read by poppler");
    return true;
}

/* The MathML a Formula element's associated file holds, read through the PDF's own objects: the
 * `which`-th Formula's /AF to its file specification, its /EF to the embedded file, its /Length
 * bytes of stream. */
static bool associated_mathml(const bytes *pdf, size_t which, const unsigned char **text,
                              size_t *length)
{
    const unsigned char *end = pdf->data + pdf->length;
    const unsigned char *at = pdf->data;
    for (size_t k = 0; k <= which; ++k)
    {
        at = find_in(at, (size_t)(end - at), "/S /Formula ");
        CHECK(at);
        at += 12;
    }
    const unsigned char *stop = find_in(at, (size_t)(end - at), "endobj");
    const unsigned char *af = stop ? find_in(at, (size_t)(stop - at), "/AF [") : NULL;
    CHECK(af);
    char header[160];
    snprintf(header, sizeof(header), "\n%ld 0 obj\n<< /Type /Filespec ",
             strtol((const char *)af + 5, NULL, 10));
    const unsigned char *spec = find_in(pdf->data, pdf->length, header);
    CHECK(spec && find_in(spec, (size_t)(end - spec), "/AFRelationship /Supplement /EF << /F "));
    const unsigned char *ef = find_in(spec, (size_t)(end - spec), "/EF << /F ");
    snprintf(header, sizeof(header),
             "\n%ld 0 obj\n<< /Type /EmbeddedFile /Subtype /application#2Fmathml+xml /Length ",
             strtol((const char *)ef + 10, NULL, 10));
    const unsigned char *file = find_in(pdf->data, pdf->length, header);
    CHECK(file);
    char *after = NULL;
    const long n = strtol((const char *)file + strlen(header), &after, 10);
    CHECK(n > 0 && !strncmp(after, " >>\nstream\n", 11));
    *text = (const unsigned char *)after + 11;
    *length = (size_t)n;
    CHECK(*text + n + 10 <= end && !memcmp(*text + n, "\nendstream", 10));
    return true;
}

/* Maths in the tagged profile (LANGUAGE_12 §12): each inline maths and each equation a Formula
 * whose /Alt is its TeX source, read among its paragraph's text, inside the link it is written in;
 * its text, an /ActualText span over the object, is the notation, so a reader copies and finds
 * `x^2` where the page shows the maths, never U+FFFC. */
static bool math_tagging_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    bytes pdf = {0};
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here, "
                    "\\link(\"https://example.org\"){then \\(y\\)} and\n"
                    "\\equation{a &= b \\\\ c &= d}\nafter.}\n",
                    "maths-tagged", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 3);
    CHECK(count(&pdf, "/Alt <FEFF0078005E0032> ") == 1);
    /* Each Formula's MathML is its associated file, inline maths or an equation's. */
    CHECK(count(&pdf, "/AFRelationship /Supplement ") == 3);
    const unsigned char *mathml;
    size_t mathml_length;
    CHECK(associated_mathml(&pdf, 0, &mathml, &mathml_length));
    static const char squared[] =
        "<math xmlns=\"http://www.w3.org/1998/Math/MathML\"><semantics><mrow><msup><mi>"
        "\xf0\x9d\x91\xa5</mi><mn>2</mn></msup></mrow><annotation encoding=\"application/x-tex\">"
        "x^2</annotation></semantics></math>";
    CHECK(mathml_length == sizeof(squared) - 1 && !memcmp(mathml, squared, mathml_length));
    CHECK(associated_mathml(&pdf, 2, &mathml, &mathml_length));
    CHECK(find_in(mathml, mathml_length, " display=\"block\"><semantics><mrow><mtable ") &&
          find_in(mathml, mathml_length, "a &amp;= b \\\\ c &amp;= d</annotation>"));
    CHECK(count(&pdf, "/Span << /ActualText <FEFF0078005E0032> >> BDC") == 1);
    CHECK(count(&pdf, "/Span << /ActualText <FEFF0079> >> BDC") == 1);
    const unsigned char *page;
    size_t page_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(count_in(page, page_length, " BDC\n") + count_in(page, page_length, " BMC\n") ==
          count_in(page, page_length, "EMC\n"));
    CHECK(count_in(page, page_length, "BT\n") == count_in(page, page_length, "ET\n"));
    size_t sequences = 0;
    CHECK(parent_tree_agrees(&pdf, 0, &sequences));
    CHECK(sequences > 0);
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v") || !tool_available("pdfinfo", "pdfinfo -v"))
    {
        return true;
    }
    bytes text = {0};
    CHECK(pdftotext_read("-raw", "maths-tagged", &text));
    CHECK(in_order(&text, (const char *const[]){"Set x^2 here, then y and", "a &= b \\\\ c &= d",
                                                "after.", NULL}));
    CHECK(!count(&text, "\xef\xbf\xbc"));
    bytes_free(&text);
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "-struct-text", "maths-tagged", &report));
    CHECK(struct_shows(
        &report, (const char *const[]){
                     "  P (block)\n    \"Set \"\n    Formula [\"x^2\"]\n",
                     "    Link (inline)\n      \"then \"\n      Formula [\"y\"]\n",
                     "  P (block)\n    \"\t\"\n    Formula [\"a &= b \\\\ c &= d\"]\n", NULL}));
    bytes_free(&report);
    puts("PASS maths tagging: a Formula with its TeX as /Alt, read as the notation by poppler");
    return true;
}

/* Inline maths in a footnote, an endnote and a table's cells (LANGUAGE_12 §12), as in any
 * paragraph: set in its line, a Formula in its note's or cell's paragraph, read as its TeX; a
 * header row repeated after its table's break reads its maths again as furniture, in no element.
 * A heading's maths is still refused where it is written. */
static bool math_site_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    char source[4096];
    int at = snprintf(source, sizeof(source),
                      "\\paginate(t, width: 4in, height: 3in){Text\\footnote{A note with "
                      "\\(\\frac{a}{b^2}\\).} and\\endnote{An endnote with \\(\\sqrt{y}\\).} more."
                      "\n\n\\table(header-rows: 1){\\row{Name | \\(\\sum_i x_i\\)}\n");
    for (int i = 0; i < 12; ++i)
    {
        at += snprintf(source + at, sizeof(source) - (size_t)at,
                       "\\row{Row %d | \\(\\pi r_%d\\)}\n", i, i);
    }
    snprintf(source + at, sizeof(source) - (size_t)at, "}\n\nAfter.\n\n\\endnotes\n}\n");
    bytes pdf = {0};
    CHECK(output_of(source, "maths-sites", ".pdf", extra, &pdf));
    /* The header's, twelve cells', the footnote's and the endnote's. */
    CHECK(count(&pdf, "/S /Formula ") == 15);
    for (size_t p = 0; p < 4; ++p)
    {
        const unsigned char *page;
        size_t page_length;
        if (!pdf_page_stream(&pdf, p, &page, &page_length))
        {
            break;
        }
        CHECK(count_in(page, page_length, " BDC\n") + count_in(page, page_length, " BMC\n") ==
              count_in(page, page_length, "EMC\n"));
        size_t sequences = 0;
        CHECK(parent_tree_agrees(&pdf, p, &sequences));
    }
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v") && tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-raw", "maths-sites", &text));
        CHECK(in_order(&text, (const char *const[]){"Name \\sum_i x_i", "Row 0 \\pi r_0",
                                                    "Row 11 \\pi r_11", "After.",
                                                    "An endnote with \\sqrt{y}.", NULL}));
        CHECK(count(&text, "A note with \\frac{a}{b^2}.") == 1);
        CHECK(count(&text, "\\sum_i x_i") >= 2); /* Its header, repeated after the break. */
        CHECK(!count(&text, "\xef\xbf\xbc"));
        bytes_free(&text);
        bytes report = {0};
        CHECK(tool_read("pdfinfo", "-struct-text", "maths-sites", &report));
        /* The footnote's maths reads in its Note, at its mark, before the table. */
        CHECK(struct_shows(&report,
                           (const char *const[]){"Note (inline)", "Formula [\"\\frac{a}{b^2}\"]",
                                                 "TH", "Formula [\"\\sum_i x_i\"]", "TD",
                                                 "Formula [\"\\pi r_0\"]", NULL}));
        CHECK(count(&report, "Formula [\"\\sum_i x_i\"]") == 1);
        bytes_free(&report);
    }
    /* A heading's and a caption's maths: set where they stand, and set again from their titles in
     * contents entries, running heads and title references, each a Formula reading as its TeX. */
    static const char *const titled =
        "\\document(decorations: (rest: [head]))\n"
        "\\style(for: \\heading(level: 1), numbering: \"{n}\", break-before: page)\n"
        "\\artwork(head){\\frame(h, x: 0.5in, y: 0.1in, width: 3in, height: 0.3in)"
        "{\\ref(\\heading(level: 1), show: title)}}\n"
        "\\paginate(t, width: 4in, height: 3in){\\contents(depth: 1)\n\n"
        "\\heading(area, level: 1){Area of \\(\\pi r^2\\) discs}\n\n"
        "See \\ref(area, show: title).\n\n"
        "\\table{\\row{a | b}\\caption{Values of \\(x_i\\)}}\n\n"
        "\\contents(\\table)\n\n"
        "\\figure(ramp){\\group(width: 1in, height: 0.4in, alt: \"A ramp\")"
        "{\\image(\"resources/gradient.png\")}\\caption{Ramp of \\(s^2\\)}}\n\n"
        "As \\ref(ramp, show: title) shows.\n\n"
        "\\heading(level: 1){The \\(\\frac{a}{b}\\) chapter}\n\nMore.}\n";
    CHECK(output_of(titled, "maths-titles", ".pdf", extra, &pdf));
    /* Two contents entries, two headings, two title references, two captions and the table's
     * entry; the running heads' maths is furniture's, untagged. There is no list of figures
     * (`\\contents(\\figure)` is refused); the headings' bookmarks read their maths as TeX. */
    CHECK(count(&pdf, "/S /Formula ") == 9);
    CHECK(count(&pdf, "/Dest [") == 2);
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v") && tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-raw", "maths-titles", &text));
        CHECK(in_order(
            &text, (const char *const[]){
                       "Area of \\pi r^2 discs", "2 The \\frac{a}{b} chapter", "Area of \\pi r^2",
                       "Area of \\pi r^2 discs.", "Table 1. Values of x_i", "Table 1 Values of x_i",
                       "Figure 1. Ramp of s^2", "As Ramp of s^2 shows.", "Area of \\pi r^2 discs",
                       "2 The \\frac{a}{b} chapter", "Area of \\pi r^2 discs", NULL}));
        CHECK(!count(&text, "\xef\xbf\xbc"));
        bytes_free(&text);
        bytes report = {0};
        CHECK(tool_read("pdfinfo", "-struct-text", "maths-titles", &report));
        CHECK(struct_shows(&report, (const char *const[]){"Formula [\"\\pi r^2\"]", "H1",
                                                          "Formula [\"\\pi r^2\"]", "Caption",
                                                          "Formula [\"x_i\"]", NULL}));
        bytes_free(&report);
    }
    /* Set again in a contents' own `math-font`, an undeclared family is refused at the contents. */
    CHECK(compile_as("\\style(for: \\contents, math-font: \"Nope\")\n"
                     "\\paginate(t, width: 4in, height: 3in){\\contents(depth: 1)\n\n"
                     "\\heading(level: 1){On \\(x^2\\)}\n\nText.}\n",
                     "maths-contents-font", ".pdf", extra) == 3);
    char path[1024];
    bytes message = {0};
    snprintf(path, sizeof(path), "%s/maths-contents-font.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data, "maths-contents-font.litryn:2:39: math-font names"));
    bytes_free(&message);
    /* A prose script holds no maths, and a heading or caption no equation: refused where written.
     */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){On x^{\\(y\\)} here.}\n",
                     "maths-script", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-script.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data, "maths-script.litryn:1:45: maths is not set here"));
    bytes_free(&message);
    /* Nor does a title its reference reads there carry its maths in: refused at the reference. */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){\\heading(h){On \\(x^2\\)}\n\n"
                     "See m^{\\ref(h, show: title)} here.}\n",
                     "maths-script-title", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-script-title.err", work);
    CHECK(
        read_file(path, &message) &&
        strstr((const char *)message.data, "maths-script-title.litryn:3:8: maths is not set here"));
    bytes_free(&message);
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){\\heading{On \\equation{y}}}\n",
                     "maths-heading", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-heading.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data, "maths-heading.litryn:1:51: maths is not set here"));
    bytes_free(&message);
    /* An equation in a footnote, an endnote, a list item and a quote: a block of its own there,
     * indented with its item, numbered in reading order (a footnote's after its text, as its body
     * is entered there, \\endnotes or not) and read by \\ref. */
    static const char *const nested =
        "\\style(for: \\equation, numbering: arabic)\n"
        "\\paginate(t, width: 4in, height: 5in){Text\\footnote{A note \\equation(fn){x = "
        "\\frac{1}{2}} after.} more\\endnote{End \\equation{y^2 = 1} too.}.\n\n"
        "\\list{\\item{One \\equation{a + b = c} two}\\item{Three}}\n\n"
        "\\quote{Quoted \\equation(q){e^{i\\pi} = -1} so, see \\ref(q) and \\ref(fn).}\n\n"
        "\\endnotes}\n"
        "\\paginate(u, width: 4in, height: 5in){Other \\equation{z} text.}\n";
    CHECK(output_of(nested, "maths-blocks", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 5);
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-raw", "maths-blocks", &text));
        CHECK(in_order(&text, (const char *const[]){
                                  "One", "a + b = c (1)", "two", "Quoted", "e^{i\\pi} = -1 (2)",
                                  "so, see (2) and (4).", "End", "y^2 = 1 (3)", "A note",
                                  "x = \\frac{1}{2} (4)", "after.", "z (5)", NULL}));
        bytes_free(&text);
    }
    /* An included file's maths is set from that file's bytes, and a wrong name in it is refused
     * at its own line and column. The part is longer than the main file, and text follows its
     * equation in the same paragraph and in another: every byte of it is read in its own file,
     * and the book's PDF is the one the same text in one file makes. */
    char part[1024], library[2400];
    snprintf(part, sizeof(part), "%s/maths-part.litryn", work);
    snprintf(library, sizeof(library), "%s --library-root '%s'", extra, work);
    static const char *const main_file =
        "\\paginate(t, width: 4in, height: 3in){Main \\(a\\).}\n\\include(\"maths-part.litryn\")\n";
    static const char part_text[] =
        "\\paginate(p, width: 4in, height: 3in){Part \\(x^2\\) and, running on past the main "
        "file's last byte,\n\\equation{y = \\frac{1}{2}}\nend of it.\n\nA second paragraph.}\n";
    CHECK(write_text(part, part_text));
    CHECK(output_of(main_file, "maths-included", ".pdf", library, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 3);
    char one_file[1024];
    snprintf(one_file, sizeof(one_file),
             "\\paginate(t, width: 4in, height: 3in){Main \\(a\\).}\n%s", part_text);
    bytes alone = {0};
    CHECK(output_of(one_file, "maths-included-one", ".pdf", library, &alone));
    CHECK(pdf.length == alone.length && !memcmp(pdf.data, alone.data, pdf.length));
    bytes_free(&alone);
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-raw", "maths-included", &text));
        CHECK(in_order(&text, (const char *const[]){"Main a.", "Part x^2 and", "y = \\frac{1}{2}",
                                                    "end of it.", "A second paragraph.", NULL}));
        bytes_free(&text);
    }
    CHECK(write_text(part, "\\paginate(p, width: 4in, height: 3in){Part \\(x + \\foo\\).}\n"));
    CHECK(compile_as(main_file, "maths-included-name", ".pdf", library) == 3);
    snprintf(path, sizeof(path), "%s/maths-included-name.err", work);
    CHECK(
        read_file(path, &message) &&
        strstr((const char *)message.data, "maths-part.litryn:1:50: maths has no name like this"));
    bytes_free(&message);
    puts("PASS maths in notes, tables, headings, captions, contents, running heads and included "
         "files, equations in notes, items and quotes: set, tagged and read as TeX");
    return true;
}

/* Inline maths broken across lines and pages (math_parse.h): one Formula, its TeX read once where
 * it starts and nothing where it continues; marked content balanced on every page. Kept whole by
 * \nobreak, the same maths overflows its line, refused. */
static bool math_break_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
#define LONG_MATHS \
    "a^2 + 2ab + b^2 = (a + b)^2 = c^2 + d^2 + e^2 + f^2 + g^2 + h^2 + k^2 + m^2 + n^2 + p^2"
    static const char tex[] = LONG_MATHS;
    char source[2048];
    snprintf(source, sizeof(source),
             "\\paginate(t, width: 3in, height: 0.95in, margin: 0.3in){Lead words, then \\(%s\\) "
             "and the "
             "words after it.}\n",
             tex);
    bytes pdf = {0};
    CHECK(output_of(source, "maths-broken", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 1);
    /* Its TeX where it starts, nothing on each line it continues on. */
    CHECK(count(&pdf, "/Span << /ActualText <FEFF> >> BDC") >= 1);
    size_t pages = 0;
    for (size_t p = 0; p < 4; ++p)
    {
        const unsigned char *page;
        size_t page_length;
        if (!pdf_page_stream(&pdf, p, &page, &page_length))
        {
            break;
        }
        ++pages;
        CHECK(count_in(page, page_length, " BDC\n") + count_in(page, page_length, " BMC\n") ==
              count_in(page, page_length, "EMC\n"));
        CHECK(count_in(page, page_length, "BT\n") == count_in(page, page_length, "ET\n"));
        size_t sequences = 0;
        CHECK(parent_tree_agrees(&pdf, p, &sequences));
    }
    CHECK(pages >= 2); /* The maths continues on the next page. */
    bytes_free(&pdf);
    /* TeX's penalty decides: here the maths moves whole to the next line rather than break after
     * its = or a + (with no penalty there it breaks inside, leaving the first line fuller). */
    CHECK(output_of("\\paginate(t, width: 3in, height: 3in, margin: 0.3in){one two three "
                    "\\(a^2 + 2ab + b^2 = (a + b)^2\\) and the words after it.}\n",
                    "maths-whole", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 1 && !count(&pdf, "/Span << /ActualText <FEFF> >> BDC"));
    bytes_free(&pdf);
    /* Kept on one line, it cannot fit. */
    snprintf(source, sizeof(source),
             "\\paginate(t, width: 3in, height: 0.95in, margin: 0.3in){Lead \\nobreak{\\(%s\\)} "
             "after.}\n",
             tex);
    CHECK(compile_as(source, "maths-kept", ".pdf", extra) == 7);
    if (tool_available("pdftotext", "pdftotext -v") && tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-raw", "maths-broken", &text));
        CHECK(count(&text, tex) == 1 && count(&text, "a^2") == 1);
        CHECK(in_order(&text, (const char *const[]){"Lead words", tex, "after it.", NULL}));
        bytes_free(&text);
        bytes report = {0};
        CHECK(tool_read("pdfinfo", "-struct-text", "maths-broken", &report));
        CHECK(count(&report, "Formula [\"" LONG_MATHS "\"]") == 1);
        bytes_free(&report);
    }
#undef LONG_MATHS
    puts("PASS maths broken across lines and pages: one Formula, its TeX read once");
    return true;
}

/* The glyphs of an SVG page's first ink glyph id (the first <use> not of the empty glyph g0): their
 * x and y, in order, at most `capacity`. */
static double magnitude(double v)
{
    return v < 0 ? -v : v;
}

static size_t svg_glyph_places(const bytes *svg, double *x, double *y, size_t capacity)
{
    char id[32] = "";
    size_t count = 0;
    const unsigned char *at = svg->data, *end = svg->data + svg->length;
    while ((at = find_in(at, (size_t)(end - at), "<use href=\"#")) != NULL)
    {
        at += 12;
        const unsigned char *quote = find_in(at, (size_t)(end - at), "\"");
        const unsigned char *matrix = find_in(at, (size_t)(end - at), "matrix(");
        if (!quote || !matrix || (size_t)(quote - at) >= sizeof(id))
        {
            break;
        }
        char this_id[32];
        memcpy(this_id, at, (size_t)(quote - at));
        this_id[quote - at] = 0;
        if (!id[0] && strcmp(this_id, "g0"))
        {
            strcpy(id, this_id);
        }
        double m[6];
        if (strcmp(this_id, id) || count == capacity ||
            sscanf((const char *)matrix + 7, "%lf %lf %lf %lf %lf %lf", &m[0], &m[1], &m[2], &m[3],
                   &m[4], &m[5]) != 6)
        {
            continue;
        }
        x[count] = m[4];
        y[count++] = m[5];
    }
    return count;
}

/* Inline maths' medium spaces take a justified line's change as TeX's \medmuskip does (LANGUAGE
 * "Maths"): in a formula of x + x + ... broken over two lines, the first line's x's stand evenly
 * apart, nearer than the last line's (unjustified, at the natural spacing), all of it shrunk; in
 * a narrower measure the first line stretches. Aligned to the start, every line keeps the natural
 * spacing. */
static bool math_glue_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/tests/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    static const char *const aligns[] = {"justify", "start"};
    static const char *const widths[] = {"2in", "1.4in"};
    double natural = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "\\style(b, align: %s)\n\\document(style: b)\n\\paginate(t, width: %s, height: "
                 "2in, margin: 0.25in){\\(x + x + x + x + x + x + x + x + x + x + x + x\\)}\n",
                 aligns[k & 1u], widths[k / 2]);
        char name[64];
        snprintf(name, sizeof(name), "maths-glue-%zu", k);
        bytes svg = {0};
        CHECK(output_of(source, name, ".svg", extra, &svg));
        double x[16], y[16];
        const size_t count = svg_glyph_places(&svg, x, y, 16);
        bytes_free(&svg);
        CHECK(count == 12);
        /* The first line's x's, and where the last line starts. */
        size_t first = 1, final = 0;
        while (first < count && y[first] == y[0])
        {
            ++first;
        }
        for (size_t i = 1; i < count; ++i)
        {
            final = y[i] != y[i - 1] ? i : final;
        }
        CHECK(first >= 3 && first < count && final + 1 < count);
        const double step = x[1] - x[0], last = x[final + 1] - x[final];
        for (size_t i = 1; i + 1 < first; ++i)
        {
            CHECK(magnitude((x[i + 1] - x[i]) - step) < 1e-8);
        }
        natural = k ? natural : last; /* Unjustified, the last line's is the natural one. */
        CHECK(magnitude(last - natural) < 1e-8);
        if (k & 1u)
        {
            CHECK(magnitude(step - natural) < 1e-8); /* Aligned to the start: natural. */
        }
        else
        {
            /* Justified at 2in it shrinks to fit two more x's on the first line; at 1.4in it
             * stretches. */
            CHECK(k == 0 ? step < natural - 1e-4 : step > natural + 1e-4);
        }
    }
    puts("PASS justified maths: its medium spaces shrink and stretch evenly, start-aligned none");
    return true;
}

static bool tagged_edge_evidence(void)
{
#define FADED_FIGURE(alt) \
    "\\story(s,through:[f]){\\block(objective:fit-first,align:start){Words before.\n\n" \
    "\\figure{\\group(width:1in,height:1in,fit:contain,alt:\"" alt \
    "\"){\\image(\"resources/gradient.png\")}\\caption{Its words.}}\n\n" \
    "Words after.}}\n" \
    "\\page(p,width:6in,height:9in){\\group(opacity:50%){\\frame(f,x:1in,y:1in," \
    "width:4in,height:5in)}}\n"
    bytes pdf = {0};
    CHECK(output_of(FADED_FIGURE("A faded square"), "tag-faded", ".pdf", "", &pdf));
    /* The image paints inside the form, so its reader needs the form as well as the page. */
    const unsigned char *form;
    size_t form_length;
    CHECK(pdf_form_stream(&pdf, 0, &form, &form_length));
    CHECK(find_in(form, form_length, "/Figure << /MCID 0 >> BDC"));
    CHECK(count(&pdf, "/Stm ") == 1);
    CHECK(count(&pdf, "/StructParents 1 ") == 1); /* One page, so the form holds key one. */
    bytes_free(&pdf);
    /* Written as empty, the description says the figure is decoration; its caption is not. */
    CHECK(output_of(FADED_FIGURE(""), "tag-decor", ".pdf", "", &pdf));
    CHECK(!count(&pdf, "/S /Figure") && !count(&pdf, "/Figure << /MCID"));
    CHECK(count(&pdf, "/S /Caption") == 1);
    bytes_free(&pdf);
    /* What cannot show is not in the document, a figure no more than its text. */
    static const char clear[] =
        "\\story(s,through:[f]){\\figure{\\group(width:1in,height:1in,fit:contain,"
        "alt:\"Unseen\"){\\image(\"resources/gradient.png\")}\\caption{"
        "Unseen.}}}\n"
        "\\page(p,width:6in,height:9in){\\group("
        "opacity:0%){\\frame(f,x:1in,y:1in,width:4in,"
        "height:5in)}}\n";
    CHECK(output_of(clear, "tag-clear", ".pdf", "", &pdf));
    CHECK(!count(&pdf, "/S /Figure") && !count(&pdf, "/S /Caption") && !count(&pdf, "/MCID"));
    bytes_free(&pdf);
#undef FADED_FIGURE
    /* A caption written before its picture is read first, inside the figure it describes. */
    static const char above[] =
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){Words "
        "before.\n\n\\figure{\\caption{Its words.}\n"
        "\\group(width:1in,height:1in,fit:contain,alt:\"Over it\"){"
        "\\image(\"resources/gradient.png\")}}\n\n"
        "Words after.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,"
        "height:5in)}\n";
    CHECK(output_of(above, "tag-above", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Figure") == 1 && count(&pdf, "/S /Caption") == 1);
    bytes_free(&pdf);
    /* A paragraph on two pages is one element with a place on each. */
    static const char across[] =
        "\\story(s,through:[f,g]){\\block(objective:fit-first,align:start){One paragraph "
        "with enough words that it runs on past the single short frame of its first page and "
        "finishes on the second page of this document, in one element.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:2in,height:0.5in)}\n"
        "\\page(q,width:6in,height:9in){\\frame(g,x:1in,y:1in,width:2in,height:3in)}\n";
    CHECK(output_of(across, "tag-across", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /P ") == 1);
    const unsigned char *element = find_in(pdf.data, pdf.length, "/S /P ");
    CHECK(element);
    const unsigned char *close =
        find_in(element, pdf.length - (size_t)(element - pdf.data), "endobj");
    CHECK(close);
    /* Both pages are named among its marked content. */
    const unsigned char *first = find_in(element, (size_t)(close - element), "/Pg ");
    CHECK(first);
    const unsigned long pg = strtoul((const char *)first + 4, NULL, 10);
    char other[40];
    snprintf(other, sizeof(other), "/Pg %lu 0 R", pg + 3);
    CHECK(find_in(element, (size_t)(close - element), other));
    bytes_free(&pdf);
    /* A language differs where the source says so, and only there. */
    static const char languages[] =
        "\\style(basic,language:\"da\")\n"
        "\\document(style:basic)\n"
        "\\story(s,through:[f]){\\block(objective:fit-first,align:start){Dansk tekst.\n"
        "\n"
        "\\block(language:\"en-gb\"){English words.}}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}"
        "\n";
    CHECK(output_of(languages, "tag-language", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/Lang (da)") == 1 && count(&pdf, "/Lang (en-gb)") == 1);
    bytes_free(&pdf);
    /* A publication with nothing to read is still a well formed tagged file. */
    static const char blank[] =
        "\\page(p,width:6in,height:9in){" RECT_AT("1in", "1in", "1in", "1in", "1", "2", "3") "}\n";
    CHECK(output_of(blank, "tag-blank", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Document") == 1 && count(&pdf, "/Artifact BMC") == 1);
    bytes_free(&pdf);
    if (tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes report = {0};
        CHECK(tool_read("pdfinfo", "-struct-text", "tag-faded", &report));
        CHECK(in_order(&report,
                       (const char *const[]){"\"Words before.\"", "Figure [\"A faded square\"]",
                                             "Caption", "\"Words after.\"", NULL}));
        bytes_free(&report);
        CHECK(tool_read("pdfinfo", "-struct-text", "tag-above", &report));
        CHECK(
            in_order(&report, (const char *const[]){"\"Words before.\"", "Figure [\"Over it\"]",
                                                    "\n    Caption\n      \"Figure 1. Its words.\"",
                                                    "\"Words after.\"", NULL}));
        bytes_free(&report);
        CHECK(tool_read("pdfinfo", "", "tag-blank", &report));
        CHECK(count(&report, "Tagged:          yes") == 1);
        bytes_free(&report);
    }
    puts("PASS tagged edges: forms, decorative figures, a caption written first, spanning "
         "paragraphs, languages, blank");
    return true;
}

/* A figure's caption is set where it is written: above its picture when written first, below
 * when written after, and kept with the picture across a page either way. */
static bool figure_caption_order(void)
{
#define CAPTIONED(lines, body) \
    "\\paginate(t,width:5in,height:4in,margin:0.5in){" lines "\\figure{" body "}\n\nWords " \
    "after.}\n"
#define PICTURE \
    "\\group(width:1in,height:1in,fit:contain,alt:\"A\"){\\image(\"resources/gradient.png\")}"

    static const struct
    {
        const char *name, *source, *word;
        bool above;
    } orders[] = {
        {"caption-above", CAPTIONED("Words before.\n\n", "\\caption{Over.}\n" PICTURE), "Over.",
         true},
        {"caption-below", CAPTIONED("Words before.\n\n", PICTURE "\n\\caption{Under.}"), "Under.",
         false},
    };

    for (size_t i = 0; i < sizeof(orders) / sizeof(orders[0]); ++i)
    {
        bytes pdf = {0}, boxes = {0}, svg = {0};
        char name[48];
        CHECK(output_of(orders[i].source, orders[i].name, ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", orders[i].name, &boxes));
        word_box caption;
        CHECK(word_at(&boxes, orders[i].word, &caption));
        snprintf(name, sizeof(name), "%s-svg", orders[i].name);
        CHECK(output_of(orders[i].source, name, ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        CHECK(painted);
        double x, y, width, height;
        CHECK(sscanf((const char *)painted,
                     "<image x=\"%lf\" y=\"%lf\" width=\"%lf\" height=\"%lf\"", &x, &y, &width,
                     &height) == 4);
        /* The SVG is in inches from the top, as pdftotext's boxes are in points. */
        CHECK(orders[i].above ? caption.bottom <= y * 72 : caption.top >= (y + height) * 72);
        bytes_free(&pdf);
        bytes_free(&boxes);
        bytes_free(&svg);
    }
    /* Eight lines leave room on the first page for one more line, not for the picture: the
     * caption written first goes over with it. */
#define EIGHT "L0.\n\nL1.\n\nL2.\n\nL3.\n\nL4.\n\nL5.\n\nL6.\n\nL7.\n\n"
    static const char room[] =
        "\\paginate(t,width:5in,height:4in,margin:0.5in){" EIGHT "Over.\n\nWords after.}\n";
    static const char kept[] = CAPTIONED(EIGHT, "\\caption{Over.}\n" PICTURE);
    bytes pdf = {0}, text = {0};
    CHECK(output_of(room, "caption-room", ".pdf", "", &pdf));
    CHECK(pdftotext_read("-layout", "caption-room", &text));
    const unsigned char *feed = find_in(text.data, text.length, "\f");
    const unsigned char *over = find_in(text.data, text.length, "Over.");
    CHECK(feed && over && over < feed);
    bytes_free(&pdf);
    bytes_free(&text);
    CHECK(output_of(kept, "caption-kept", ".pdf", "", &pdf));
    CHECK(pdftotext_read("-layout", "caption-kept", &text));
    feed = find_in(text.data, text.length, "\f");
    const unsigned char *last = find_in(text.data, text.length, "L7.");
    over = find_in(text.data, text.length, "Figure 1. Over.");
    CHECK(feed && last && over && last < feed && over > feed);
    bytes_free(&pdf);
    bytes_free(&text);
#undef EIGHT
#undef PICTURE
#undef CAPTIONED
    puts("PASS figure captions: above or below as written, kept with the picture");
    return true;
}

/* An anchored figure (LANGUAGE_12 §5): `anchor: above` is where a figure stands already, `align`
 * places it within its column (a 4in measure here, a 1in picture), and the anchors not placed yet
 * are refused where written, a figure's and a table's alike. */
static bool figure_anchor_align(void)
{
#define ALIGNED(options) \
    "\\paginate(t,width:5in,height:4in,margin:0.5in){Words before.\n\n\\figure(" options \
    "){\\group(width:1in,height:1in,fit:contain,alt:\"A\"){\\image(\"resources/gradient.png\")}}" \
    "\n\nWords after.}\n"

    static const struct
    {
        const char *name, *options;
        double x;
    } rows[] = {
        {"figure-start", "anchor:above", 0.5},
        {"figure-center", "anchor:above,align:center", 2.0},
        {"figure-end", "align:end", 3.5},
    };

    /* A sized group written in text is anchored too, at its own options. */
#define GROUP_TEXT(options) \
    "\\paginate(t,width:5in,height:4in,margin:0.5in){Words before.\n\n\\group(width:1in," \
    "height:1in,fit:contain,alt:\"A\"" options "){\\image(\"resources/gradient.png\")}\n\nWords " \
    "after.}\n"

    static const struct
    {
        const char *name, *source;
        double x;
    } groups[] = {
        {"group-above", GROUP_TEXT(",anchor:above"), 0.5},
        {"group-end", GROUP_TEXT(",anchor:above,align:end"), 3.5},
    };

    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); ++i)
    {
        bytes svg = {0};
        CHECK(output_of(groups[i].source, groups[i].name, ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\"", &x) == 1);
        CHECK(x > groups[i].x - 0.001 && x < groups[i].x + 0.001);
        /* A group is no figure: no figure number, tag or editor figure. */
        CHECK(!find_in(svg.data, svg.length, "data-figure"));
        bytes_free(&svg);
    }

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        char source[1024];
        snprintf(source, sizeof(source), ALIGNED("%s"), rows[i].options);
        bytes svg = {0};
        CHECK(output_of(source, rows[i].name, ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        CHECK(painted);
        double x, y;
        CHECK(sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        if (x < rows[i].x - 0.001 || x > rows[i].x + 0.001)
            fprintf(stderr, "%s: picture at x %f, wanted %f\n", rows[i].name, x, rows[i].x);
        CHECK(x > rows[i].x - 0.001 && x < rows[i].x + 0.001);
        bytes_free(&svg);
    }

    /* In its line (`inline`, a visual's default, LANGUAGE_12 §5): its box's left edge where its
     * line starts, at the margin, and its top there too, the line as high as the box; one after
     * text stands on that line's baseline, its bottom there, its left edge after the text. */
    static const struct
    {
        const char *name, *source;
        double x, y;
    } inline_rows[] = {
        {"inline-start",
         "\\paginate(t,width:5in,height:4in,margin:0.5in){\\group(width:1in,height:1in,"
         "fit:stretch){\\image(\"resources/gradient.png\")} words after it.}\n",
         0.5, 0.5},
        {"inline-default", GROUP_TEXT(""), 0.5, -1},
        {"inline-named", GROUP_TEXT(",anchor:inline"), 0.5, -1},
    };

    for (size_t i = 0; i < sizeof(inline_rows) / sizeof(inline_rows[0]); ++i)
    {
        bytes svg = {0};
        CHECK(output_of(inline_rows[i].source, inline_rows[i].name, ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        if (x < inline_rows[i].x - 0.001 || x > inline_rows[i].x + 0.001 ||
            (inline_rows[i].y >= 0 &&
             (y < inline_rows[i].y - 0.001 || y > inline_rows[i].y + 0.001)))
            fprintf(stderr, "%s: inline picture at %f %f\n", inline_rows[i].name, x, y);
        CHECK(x > inline_rows[i].x - 0.001 && x < inline_rows[i].x + 0.001);
        CHECK(inline_rows[i].y < 0 ||
              (y > inline_rows[i].y - 0.001 && y < inline_rows[i].y + 0.001));
        CHECK(!find_in(svg.data, svg.length, "data-figure"));
        bytes_free(&svg);
    }
    {
        /* After "Words before." on its first line, 1in high: its bottom on that line's baseline,
         * which is 1in below the margin; the text before it keeps its own size. */
        bytes svg = {0};
        CHECK(output_of("\\paginate(t,width:5in,height:4in,margin:0.5in){Words before "
                        "\\group(width:1in,height:1in,fit:stretch){\\image(\"resources/"
                        "gradient.png\")} after.}\n",
                        "inline-after", ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        CHECK(x > 0.6 && x < 2.5 && y > 0.499 && y < 0.501);
        bytes_free(&svg);
        bytes pdf = {0};
        CHECK(output_of("\\paginate(t,width:5in,height:4in,margin:0.5in){Words before "
                        "\\group(width:1in,height:1in,fit:stretch){\\image(\"resources/"
                        "gradient.png\")} after.}\n",
                        "inline-after", ".pdf", "", &pdf));
        bytes_free(&pdf);
    }
    static const char *const refused[] = {
        ALIGNED("anchor:inside"), ALIGNED("anchor:inline"), ALIGNED("anchor:outside"),
        ALIGNED("anchor:sideways"), ALIGNED("align:left"),
        "\\paginate(t){\\table(anchor:bottom){\\row{a | b}}}\n",
        /* In a margin, an inch wide beside a half-inch margin; an object above inside a line;
         * `align` on one in its line; one in its line in a heading, a caption, a note or a table's
         * header row. */
        GROUP_TEXT(",anchor:outside"),
        "\\paginate(t){A "
        "\\group(width:1in,height:1in,anchor:above){\\image(\"resources/gradient.png\")} "
        "B.}\n",
        "\\paginate(t){A "
        "\\group(width:1in,height:1in,align:end){\\image(\"resources/gradient.png\")} B.}\n",
        "\\paginate(t){\\heading{A "
        "\\group(width:1in,height:1in){\\image(\"resources/gradient.png\")} B}}\n",
        "\\paginate(t){\\figure{\\group(width:1in,height:1in){\\image(\"resources/gradient.png\")}"
        "\n\\caption{A \\group(width:1in,height:1in){\\image(\"resources/gradient.png\")}}}}\n",
        "\\paginate(t){A\\footnote{B "
        "\\group(width:1in,height:1in){\\image(\"resources/gradient.png\")}}.}\n",
        "\\paginate(t){\\table(header-rows:1){\\row{a "
        "\\group(width:1in,height:1in){\\image(\"resources/gradient.png\")} | b}\n"
        "\\row{c | d}}}\n"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "anchor-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
    }
    bytes pdf = {0};
    CHECK(output_of("\\paginate(t){\\table(anchor:above){\\row{a | b}}}\n", "table-above", ".pdf",
                    "", &pdf));
    bytes_free(&pdf);
    /* In a body row's cell, upright and turned with its text, an image stands in its line. */
    CHECK(output_of("\\paginate(t){\\table{\\row{a "
                    "\\group(width:0.5in,height:0.25in){\\image(\"resources/gradient.png\")} | "
                    "\\cell(rotation:90deg){b "
                    "\\group(width:0.5in,height:0.25in){\\image(\"resources/gradient.png\")}}}}}\n",
                    "table-cell-image", ".pdf", "", &pdf));
    bytes_free(&pdf);
#undef ALIGNED
#undef GROUP_TEXT
    puts("PASS anchored figures and groups: above, aligned in the column; in their line on its "
         "baseline; other anchors and objects above inside a line refused");
    return true;
}

/* Natural sizes (LANGUAGE_12 §5): a bare image in text at its file's size or scaled in proportion
 * by the one length it writes, a group with no box at its picture's (an image's from its file, an
 * artwork's from its bounds, the far corner from its origin), each placed as a sized one; and the
 * refusals, located: both lengths on a bare image, one on a group, a fit with no box, an artwork
 * with nothing right of and below its origin, a shape in text. gradient.png is 8 x 6 pixels with no
 * stated resolution: 8/72 in by 6/72 in. */
static bool natural_size_objects(void)
{
    static const char source[] =
        "\\artwork(mark){\\rectangle(x:0.25in,width:1in,height:0.5in,fill:black)}\n"
        "\\paginate(t,width:5in,height:4in,margin:0.5in){Words before.\n\n"
        "\\group(alt:\"A\",anchor:above,align:end){\\mark}\n\n"
        "\\image(\"resources/gradient.png\",width:1in,anchor:above)\n\n"
        "Words \\image(\"resources/gradient.png\",height:0.5in) after "
        "\\group(alt:\"B\"){\\image(\"resources/gradient.png\")}.\n\n"
        "\\figure(f){\\group(alt:\"C\"){\\image(\"resources/gradient.png\")}}}\n";
    bytes svg = {0};
    CHECK(output_of(source, "natural-sizes", ".svg", "--format svg", &svg));
    static const double boxes[][3] = {
        {0.5, 1.0, 0.75}, {-1, 2.0 / 3, 0.5}, {-1, 8.0 / 72, 6.0 / 72}, {0.5, 8.0 / 72, 6.0 / 72}};
    const unsigned char *at = svg.data;
    for (size_t i = 0; i < 4; ++i)
    {
        const unsigned char *painted = find_in(at, svg.length - (size_t)(at - svg.data), "<image ");
        double x, y, w, h;
        CHECK(painted && sscanf((const char *)painted,
                                "<image x=\"%lf\" y=\"%lf\" width=\"%lf\" height=\"%lf\"", &x, &y,
                                &w, &h) == 4);
        CHECK(boxes[i][0] < 0 || (x > boxes[i][0] - 0.001 && x < boxes[i][0] + 0.001));
        CHECK(w > boxes[i][1] - 0.001 && w < boxes[i][1] + 0.001);
        CHECK(h > boxes[i][2] - 0.001 && h < boxes[i][2] + 0.001);
        at = painted + 1;
    }
    /* The artwork's box is 1.25in wide (its rectangle from 0.25in to 1.25in), set at the column's
     * end: its origin 3.25in from the page's left edge. */
    const unsigned char *scope = find_in(svg.data, svg.length, "<g data-scope=\"1\" transform=");
    double a, b, c, d, e, f;
    CHECK(scope && sscanf((const char *)scope,
                          "<g data-scope=\"1\" transform=\"matrix(%lf %lf %lf %lf %lf %lf", &a, &b,
                          &c, &d, &e, &f) == 6);
    CHECK(e > 3.249 && e < 3.251);
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "natural-sizes", ".pdf", "", &pdf));
    bytes_free(&pdf);

    static const struct
    {
        const char *source, *message;
    } refused[] = {
        {"\\paginate(t){A \\image(\"resources/gradient.png\",width:1in,height:1in) B.}\n",
         "an image takes width or height, not both"},
        {"\\paginate(t){A \\group(width:1in){\\image(\"resources/gradient.png\")} B.}\n",
         "a group's box is its width and its height"},
        {"\\paginate(t){A \\group(fit:contain){\\image(\"resources/gradient.png\")} B.}\n",
         "fit, content-align and clip fit a picture to its group's box"},
        {"\\artwork(m){\\rectangle(x:-1in,y:-1in,width:0.5in,height:0.5in,fill:black)}\n"
         "\\paginate(t){A \\group{\\m} B.}\n",
         "this picture has no natural size"},
        {"\\paginate(t){A \\rectangle(width:1in,height:1in,fill:black) B.}\n",
         "a shape written in text is not placed yet"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "natural-refused-%zu", i);
        CHECK(compile_as(refused[i].source, name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].message))
            fprintf(stderr, "%s: %s", name, (const char *)message.data);
        CHECK(find_in(message.data, message.length, refused[i].message));
        bytes_free(&message);
    }
    puts("PASS natural sizes: bare images and boxless groups in text and figures, refusals "
         "located");
    return true;
}

/* An artwork's use written directly in text (LANGUAGE_12 §5): in its line at its natural size,
 * painted exactly as the same use held in a \\group with no box; its `alt` changes no paint. Other
 * anchors (lowering sets an object on its own lines before declarations are known), a size and an
 * input on it are refused, located. */
static bool artwork_uses_in_text(void)
{
#define USE_HEAD \
    "\\artwork(mark){\\rectangle(x:0.25in,width:1in,height:0.5in,fill:black)}\n" \
    "\\paginate(t,width:5in,height:4in,margin:0.5in){Words "
    static const char direct[] = USE_HEAD "\\mark before, then \\mark(alt:\"M\") after.}\n";
    static const char held[] = USE_HEAD "\\group{\\mark} before, then \\group{\\mark} after.}\n";
#undef USE_HEAD
    bytes a = {0}, b = {0};
    CHECK(output_of(direct, "uses-direct", ".svg", "--format svg", &a));
    CHECK(output_of(held, "uses-held", ".svg", "--format svg", &b));
    CHECK(find_in(a.data, a.length, "data-scope=\"1\""));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
    /* Tagged alike: each object in its line is content of its paragraph, no Figure of its own. */
    CHECK(output_of(direct, "uses-direct", ".pdf", "", &a));
    CHECK(output_of(held, "uses-held", ".pdf", "", &b));
    CHECK(count(&a, "/S /Figure") == 0 && count(&b, "/S /Figure") == 0);
    CHECK(count(&a, "/S /P") == count(&b, "/S /P") && count(&a, "/S /P") > 0);
    bytes_free(&a);
    bytes_free(&b);

    static const struct
    {
        const char *source, *message;
    } refused[] = {
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){A \\m(anchor:outside) B.}\n",
         "an artwork's use written in text is placed in its line only yet"},
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){A \\m(width:1in) B.}\n",
         "no option of this name"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "use-refused-%zu", i);
        CHECK(compile_as(refused[i].source, name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].message))
            fprintf(stderr, "%s: %s", name, (const char *)message.data);
        CHECK(find_in(message.data, message.length, refused[i].message));
        bytes_free(&message);
    }
    puts("PASS artwork uses in text: in their line at their natural size, painted as a held use; "
         "other anchors and a size refused, located");
    return true;
}

/* A figure's picture written directly (LANGUAGE_12 §5, §8): a bare image at its file's size or
 * scaled in proportion by one length, a use of an artwork at its natural size with its own `alt`;
 * a caption written first read before the picture in tagged PDF; an object anchored in text a
 * Figure with its own alternative text, decoration without; a use elsewhere in text refused, and
 * an unknown name in a figure an unknown command. gradient.png is 8 x 6 pixels at 72 ppi. */
static bool figure_pictures(void)
{
    static const char source[] =
        "\\artwork(mark){\\rectangle(x:0.25in,width:1in,height:0.5in,fill:black)}\n"
        "\\paginate(t,width:5in,height:6in,margin:0.5in){Words before.\n\n"
        "\\figure(a){\\image(\"resources/gradient.png\",alt:\"Natural\")}\n\n"
        "\\figure(b){\\caption{Over.}\n\\image(\"resources/gradient.png\",width:1in,alt:\"Wide\")}"
        "\n\n\\figure(c){\\mark(alt:\"Mark\")\n\\caption{Under.}}\n\n"
        "\\group(alt:\"Said\",anchor:above){\\mark}\n\n"
        "\\group(anchor:above){\\mark}\n\nWords after.}\n";
    bytes svg = {0};
    CHECK(output_of(source, "figure-pictures", ".svg", "--format svg", &svg));
    static const double boxes[][2] = {{8.0 / 72, 6.0 / 72}, {1.0, 0.75}};
    const unsigned char *at = svg.data;
    for (size_t i = 0; i < 2; ++i)
    {
        const unsigned char *painted = find_in(at, svg.length - (size_t)(at - svg.data), "<image ");
        double x, y, w, h;
        CHECK(painted && sscanf((const char *)painted,
                                "<image x=\"%lf\" y=\"%lf\" width=\"%lf\" height=\"%lf\"", &x, &y,
                                &w, &h) == 4);
        CHECK(x > 0.499 && x < 0.501);
        CHECK(w > boxes[i][0] - 0.001 && w < boxes[i][0] + 0.001);
        CHECK(h > boxes[i][1] - 0.001 && h < boxes[i][1] + 0.001);
        at = painted + 1;
    }
    /* Three figures for the editor (a numbered picture each), the anchored groups none. */
    CHECK(find_in(svg.data, svg.length, "data-figure=\"t 2\""));
    CHECK(!find_in(svg.data, svg.length, "data-figure=\"t 3\""));
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "figure-pictures", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Figure") == 4 && count(&pdf, "/S /Caption") == 2);
    bytes_free(&pdf);
    if (tool_available("pdfinfo", "pdfinfo -v"))
    {
        bytes report = {0};
        CHECK(tool_read("pdfinfo", "-struct-text", "figure-pictures", &report));
        CHECK(in_order(&report,
                       (const char *const[]){
                           "\"Words before.\"", "Figure [\"Natural\"]", "Figure [\"Wide\"]",
                           /* Its caption, written first, read before its picture. */
                           "    Caption\n      \"Figure 2. Over.\"\n    \"\"\n",
                           "Figure [\"Mark\"]", "    \"\"\n    Caption\n", "\"Figure 3. Under.\"",
                           "Figure [\"Said\"]", "\"Words after.\"", NULL}));
        bytes_free(&report);
    }

    static const struct
    {
        const char *source, *message;
    } refused[] = {
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){A \\m(anchor:above) B.}\n",
         "an artwork's use written in text is placed in its line only yet"},
        {"\\paginate(t){\\figure{\\nosuch}}\n", "unknown command \\nosuch"},
        {"\\paginate(t){\\figure{\\image(\"resources/gradient.png\",width:1in,height:1in)}}\n",
         "an image takes width or height, not both"},
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){\\figure{\\m(width:1in)}}\n",
         "no option of this name"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "picture-refused-%zu", i);
        CHECK(compile_as(refused[i].source, name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].message))
            fprintf(stderr, "%s: %s", name, (const char *)message.data);
        CHECK(find_in(message.data, message.length, refused[i].message));
        bytes_free(&message);
    }
    puts("PASS figure pictures: a bare image and an artwork's use as the picture, captions read "
         "as written, anchored objects tagged by their alt");
    return true;
}

/* The baseline of the first glyph painted after `from` in an SVG: its transform's last number. */
static bool glyph_baseline(const bytes *svg, const unsigned char *from, double *y)
{
    const unsigned char *at =
        find_in(from, svg->length - (size_t)(from - svg->data), "transform=\"matrix(");
    double a, b, c, d, e;
    return at && sscanf((const char *)at, "transform=\"matrix(%lf %lf %lf %lf %lf %lf", &a, &b, &c,
                        &d, &e, y) == 6;
}

/* Objects at their column's top or bottom (LANGUAGE_12 §5): a figure anchored `top` stands at its
 * column's top with its caption, the text written before it below them; one anchored `bottom` at
 * its foot, the text after it moving up; two at the top stack in order; one that does not fit
 * where its anchor line falls goes on with that line to the next column, leaving the column short;
 * one taller than a column is refused (overset); and the first cut refuses them with footnotes,
 * balance, in a list, inside a line and on a table. */
static bool anchored_edges(void)
{
#define EDGE_PAGE "\\paginate(t,width:5in,height:4in,margin:0.5in){"
#define EDGE_GROUP(options) \
    "\\group(width:1in,height:1in,fit:stretch,alt:\"A\"" options \
    "){\\image(\"resources/gradient.png\")}"
    /* Top, with its caption: the picture at the column's top (0.5in), the caption below it, and
     * the paragraph written before it below both. */
    {
        bytes svg = {0};
        CHECK(output_of(EDGE_PAGE "Words before.\n\n\\figure(anchor:top){" EDGE_GROUP(
                            "") "\n"
                                "\\caption{The caption.}}\n\nWords after.}\n",
                        "edge-top", ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y, before;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        if (y < 0.499 || y > 0.501)
            fprintf(stderr, "edge-top: picture at %f\n", y);
        CHECK(x > 0.499 && x < 0.501 && y > 0.499 && y < 0.501);
        /* The first text painted is "Words before.", now below the picture and its caption. */
        CHECK(glyph_baseline(&svg, svg.data, &before) && before > 1.6);
        CHECK(find_in(svg.data, svg.length, "data-figure"));
        bytes_free(&svg);
    }
    /* Bottom: the group at the column's foot (3.5in less its inch), the text after it moving up
     * under the text before it. */
    {
        bytes svg = {0}, above = {0};
        CHECK(output_of(EDGE_PAGE "Words before.\n\n" EDGE_GROUP(",anchor:bottom") "\n\nWords "
                                                                                   "after.}\n",
                        "edge-bottom", ".svg", "--format svg", &svg));
        CHECK(output_of(EDGE_PAGE "Words before.\n\nWords after.}\n", "edge-none", ".svg",
                        "--format svg", &above));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        if (y < 2.499 || y > 2.501)
            fprintf(stderr, "edge-bottom: picture at %f\n", y);
        CHECK(y > 2.499 && y < 2.501);
        /* The text stands as it would with no object at all: every glyph on the same baseline. */
        const unsigned char *text = svg.data, *plain = above.data;
        size_t glyphs = 0;
        for (;;)
        {
            double here, there;
            const bool more = glyph_baseline(&svg, text, &here);
            CHECK(more == glyph_baseline(&above, plain, &there));
            if (!more)
            {
                break;
            }
            CHECK(here > there - 0.000001 && here < there + 0.000001);
            text = find_in(text, svg.length - (size_t)(text - svg.data), "transform=\"matrix(") + 1;
            plain =
                find_in(plain, above.length - (size_t)(plain - above.data), "transform=\"matrix(") +
                1;
            ++glyphs;
        }
        CHECK(glyphs > 20);
        bytes_free(&svg);
        bytes_free(&above);
    }
    /* Two at the top stack in order, each its after-space (none here) from the next. */
    {
        bytes svg = {0};
        CHECK(output_of("\\style(flat,space-after:0pt)\n\\document(style:flat)\n" EDGE_PAGE
                        "Words.\n\n" EDGE_GROUP(",anchor:top") "\n\nMore.\n\n" EDGE_GROUP(
                            ",anchor:top") "\n\nLast.}\n",
                        "edge-stack", ".svg", "--format svg", &svg));
        const unsigned char *first = find_in(svg.data, svg.length, "<image ");
        CHECK(first);
        const unsigned char *second =
            find_in(first + 1, svg.length - (size_t)(first + 1 - svg.data), "<image ");
        double x, y1, y2;
        CHECK(second && sscanf((const char *)first, "<image x=\"%lf\" y=\"%lf\"", &x, &y1) == 2 &&
              sscanf((const char *)second, "<image x=\"%lf\" y=\"%lf\"", &x, &y2) == 2);
        if (y1 < 0.499 || y1 > 0.501 || y2 < 1.499 || y2 > 1.501)
            fprintf(stderr, "edge-stack: pictures at %f and %f\n", y1, y2);
        CHECK(y1 > 0.499 && y1 < 0.501 && y2 > 1.499 && y2 < 1.501);
        bytes_free(&svg);
    }
    /* A table in the same column moves past the object as any text does, its row whole. */
    {
        bytes svg = {0};
        CHECK(output_of(EDGE_PAGE "\\table(stroke:(r:0,g:0,b:0)){\\row(min-height:1in){\\cell("
                                  "vertical-align:bottom){a} | b}\n\\row{c | d}}\n\n" EDGE_GROUP(
                                      ",anchor:top") "\n\nAfter.}\n",
                        "edge-table", ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y, row;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        CHECK(y > 0.499 && y < 0.501);
        CHECK(glyph_baseline(&svg, svg.data, &row) && row > 1.5);
        bytes_free(&svg);
    }
    /* Ten lines fill most of the column: the object and its anchor line do not fit after them, so
     * both go to the next page, the object at its top, and the first page holds the ten alone. */
    {
        char source[4096];
        size_t n = (size_t)snprintf(source, sizeof(source), "%s",
                                    "\\style(flat,leading:14pt,space-after:0pt)\n"
                                    "\\document(style:flat)\n" EDGE_PAGE);
        for (int k = 0; k < 10; ++k)
        {
            n += (size_t)snprintf(source + n, sizeof(source) - n, "Line %d.\n\n", k);
        }
        snprintf(source + n, sizeof(source) - n, "%s",
                 EDGE_GROUP(",anchor:top") "\n\nAnchor line.}\n");
        bytes pdf = {0}, text = {0};
        CHECK(output_of(source, "edge-next", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-raw", "edge-next", &text));
        const unsigned char *feed = find_in(text.data, text.length, "\f");
        const unsigned char *anchor = find_in(text.data, text.length, "Anchor line.");
        const unsigned char *last = find_in(text.data, text.length, "Line 9.");
        CHECK(feed && anchor && last && last < feed && anchor > feed);
        bytes_free(&pdf);
        bytes_free(&text);
        /* On the second page the anchor line stands below the object at its column's top: an
         * inch below the 0.5in margin, 108pt down. */
        bytes boxes = {0};
        CHECK(pdftotext_read("-bbox -f 2 -l 2", "edge-next", &boxes));
        word_box anchor_box;
        CHECK(word_at(&boxes, "Anchor", &anchor_box));
        if (anchor_box.top < 100 || anchor_box.top > 130)
            fprintf(stderr, "edge-next: anchor line at %f\n", anchor_box.top);
        CHECK(anchor_box.top > 100 && anchor_box.top < 130); /* Its glyphs reach a little above. */
        bytes_free(&boxes);
    }
    static const char *const refused[] = {
        /* Taller than its column: no column holds it with its anchor line. */
        EDGE_PAGE "A.\n\n\\group(width:1in,height:3.5in,anchor:top){\\image(\"resources/"
                  "gradient.png\")}\n\nB.}\n",
        /* Not yet: beside footnotes, in columns that balance, in a list item, inside a line, on a
         * table. */
        EDGE_PAGE "A\\footnote{N}.\n\n" EDGE_GROUP(",anchor:top") "\n\nB.}\n",
        "\\paginate(t,width:5in,height:4in,margin:0.5in,columns:2,column-balance:true){A."
        "\n\n" EDGE_GROUP(",anchor:top") "\n\nB.}\n",
        EDGE_PAGE "\\list{\\item{A.\n\n" EDGE_GROUP(",anchor:bottom") "\n\nB.}}}\n",
        EDGE_PAGE "A " EDGE_GROUP(",anchor:top") " B.}\n",
        EDGE_PAGE "\\table(anchor:top){\\row{a | b}}}\n",
        "\\style(boxed,fill:(r:230,g:230,b:250),inset:6pt)\n" EDGE_PAGE
        "\\block(boxed){A.\n\n" EDGE_GROUP(",anchor:top") "\n\nB.}}\n",
        EDGE_PAGE "\\table(header-rows:1){\\row{a | b}\n\\row{c | d}}\n\n" EDGE_GROUP(
            ",anchor:top") "\n\nB.}\n",
    };
    static const char *const says[] = {"overset",        "plain columns",
                                       "plain columns",  "not placed from a list",
                                       "not valid here", "this anchor is not placed yet",
                                       "paragraph box",  "plain columns"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "edge-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, says[i]))
            fprintf(stderr, "%s: %.*s\n", name, (int)message.length, (const char *)message.data);
        CHECK(find_in(message.data, message.length, says[i]));
        bytes_free(&message);
    }
#undef EDGE_PAGE
#undef EDGE_GROUP
    puts("PASS objects at a column's top and bottom: placed there with their captions, stacked, "
         "taken on with their anchor line, the text kept in order; overset and first-cut cases "
         "refused located");
    return true;
}

/* Margin notes (LANGUAGE_12 §5): an object anchored `outside` or `inside` stands in the page
 * margin, one gutter (4mm) from the text, its top at its anchor line's top, and moves no text;
 * without a binding outside is the right margin and inside the left, with one the side follows
 * the page; notes in one margin stack a gutter apart; one leaving its page or margin, one written
 * last in its text, one with a caption or an `align`, and one in a list are refused. */
static bool anchored_margins(void)
{
#define MARGIN_PAGE "\\paginate(t,width:5in,height:4in,margin:0.75in){"
#define MARGIN_NOTE(options) \
    "\\group(width:0.5in,height:0.5in,fit:stretch,alt:\"A\"" options \
    "){\\image(\"resources/gradient.png\")}"

    static const struct
    {
        const char *name, *anchor;
        double x;
    } sides[] = {{"margin-outside", ",anchor:outside", 4.25 + 20.0 / 127},
                 {"margin-inside", ",anchor:inside", 0.75 - 20.0 / 127 - 0.5}};

    bytes plain = {0};
    CHECK(output_of(MARGIN_PAGE "Words before.\n\nWords after.\n\nLast.}\n", "margin-none", ".svg",
                    "--format svg", &plain));
    for (size_t i = 0; i < sizeof(sides) / sizeof(sides[0]); ++i)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 MARGIN_PAGE "Words before.\n\n%s\n\nWords after.\n\n%s\n\nLast.}\n",
                 i ? MARGIN_NOTE(",anchor:inside") : MARGIN_NOTE(",anchor:outside"),
                 i ? MARGIN_NOTE(",anchor:inside") : MARGIN_NOTE(",anchor:outside"));
        bytes svg = {0};
        CHECK(output_of(source, sides[i].name, ".svg", "--format svg", &svg));
        const unsigned char *first = find_in(svg.data, svg.length, "<image ");
        CHECK(first);
        const unsigned char *second =
            find_in(first + 1, svg.length - (size_t)(first + 1 - svg.data), "<image ");
        double x1, y1, x2, y2;
        CHECK(second && sscanf((const char *)first, "<image x=\"%lf\" y=\"%lf\"", &x1, &y1) == 2 &&
              sscanf((const char *)second, "<image x=\"%lf\" y=\"%lf\"", &x2, &y2) == 2);
        if (x1 < sides[i].x - 0.001 || x1 > sides[i].x + 0.001)
            fprintf(stderr, "%s: note at %f, wanted %f\n", sides[i].name, x1, sides[i].x);
        CHECK(x1 > sides[i].x - 0.001 && x1 < sides[i].x + 0.001 && x2 > x1 - 0.001 &&
              x2 < x1 + 0.001);
        /* Its top at "Words after."'s line top, a line below the margin; the second stacked below
         * the first, a gutter apart, though its own anchor line is higher. */
        CHECK(y1 > 0.95 && y1 < 1.1);
        CHECK(y2 > y1 + 0.5 + 20.0 / 127 - 0.001 && y2 < y1 + 0.5 + 20.0 / 127 + 0.001);
        /* The text stands as it would with no note. */
        const unsigned char *text = svg.data, *was = plain.data;
        size_t glyphs = 0;
        for (;;)
        {
            double here, there;
            const bool more = glyph_baseline(&svg, text, &here);
            CHECK(more == glyph_baseline(&plain, was, &there));
            if (!more)
            {
                break;
            }
            CHECK(here > there - 0.000001 && here < there + 0.000001);
            text = find_in(text, svg.length - (size_t)(text - svg.data), "transform=\"matrix(") + 1;
            was =
                find_in(was, plain.length - (size_t)(was - plain.data), "transform=\"matrix(") + 1;
            ++glyphs;
        }
        CHECK(glyphs > 20);
        bytes_free(&svg);
    }
    bytes_free(&plain);
    /* With a binding, the first page is a right page unless `first-page: left`: outside is the
     * right margin there, the left one on a left page. */
    static const char *const bound[] = {"\\document(binding:left)\n",
                                        "\\document(binding:left,first-page:left)\n"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "%s" MARGIN_PAGE "A.\n\n" MARGIN_NOTE(",anchor:outside") "\n\nB.}\n", bound[i]);
        bytes svg = {0};
        CHECK(output_of(source, i ? "margin-left-page" : "margin-right-page", ".svg",
                        "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        CHECK(i ? x < 0.75 - 0.5 : x > 4.25);
        bytes_free(&svg);
    }
    static const char *const refused[] = {
        /* Taller than the page allows below its anchor line; wider than its margin; written last;
         * with a caption; with `align`; in a list. */
        MARGIN_PAGE "A.\n\n\\group(width:0.5in,height:3in,anchor:outside){\\image(\"resources/"
                    "gradient.png\")}\n\nB.}\n",
        MARGIN_PAGE "A.\n\n\\group(width:1in,height:0.5in,anchor:inside){\\image(\"resources/"
                    "gradient.png\")}\n\nB.}\n",
        MARGIN_PAGE "A.\n\n" MARGIN_NOTE(",anchor:outside") "}\n",
        MARGIN_PAGE "A.\n\n\\figure(anchor:outside){" MARGIN_NOTE("") "\n\\caption{C.}}\n\nB.}\n",
        MARGIN_PAGE "A.\n\n" MARGIN_NOTE(",anchor:outside,align:end") "\n\nB.}\n",
        MARGIN_PAGE "\\list{\\item{A.\n\n" MARGIN_NOTE(",anchor:outside") "\n\nB.}}}\n",
    };
    static const char *const says[] = {"a margin note stands",     "a margin note stands",
                                       "a margin note stands",     "has no caption yet",
                                       "does not take this value", "not placed from a list"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "margin-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, says[i]))
            fprintf(stderr, "%s: %.*s\n", name, (int)message.length, (const char *)message.data);
        CHECK(find_in(message.data, message.length, says[i]));
        bytes_free(&message);
    }
#undef MARGIN_PAGE
#undef MARGIN_NOTE
    puts("PASS margin notes: in the margin away from or towards the binding, a gutter from the "
         "text at their anchor lines, stacked, moving no text; those that cannot stand refused");
    return true;
}

/* Spanning objects (LANGUAGE_12 §5): `span: all` or a number of columns sets a figure, with its
 * caption, or an anchored group across its frame's columns, and `align` places it within their
 * width; one in its line or in a margin spans nothing, and a span is all or 2 to 16. */
static bool anchored_spans(void)
{
#define SPAN_PAGE \
    "\\paginate(t,width:6in,height:4in,margin:0.5in,columns:3,gutter:0.25in){Words before.\n\n"
#define SPAN_PICTURE \
    "\\group(width:1in,height:1in,fit:stretch,alt:\"A\"){\\image(\"resources/gradient.png\")}"

    /* Three columns of (5in - 0.5in) / 3 = 1.5in: in its column, across two, across all. */
    static const struct
    {
        const char *name, *source;
        double x;
    } rows[] = {
        {"span-none", SPAN_PAGE "\\figure(align:end){" SPAN_PICTURE "}\n\nAfter.}\n", 1.0},
        {"span-two", SPAN_PAGE "\\figure(span:2,align:end){" SPAN_PICTURE "}\n\nAfter.}\n", 2.75},
        {"span-all", SPAN_PAGE "\\figure(span:all,align:center){" SPAN_PICTURE "}\n\nAfter.}\n",
         2.5},
        {"span-group",
         SPAN_PAGE "\\group(width:1in,height:1in,fit:stretch,anchor:above,span:all,"
                   "align:end){\\image(\"resources/gradient.png\")}\n\nAfter.}\n",
         4.5},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        bytes svg = {0};
        CHECK(output_of(rows[i].source, rows[i].name, ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        if (x < rows[i].x - 0.001 || x > rows[i].x + 0.001)
            fprintf(stderr, "%s: picture at %f, wanted %f\n", rows[i].name, x, rows[i].x);
        CHECK(x > rows[i].x - 0.001 && x < rows[i].x + 0.001);
        bytes_free(&svg);
    }
    /* Its caption spans with it: one line across all three columns, where a column's measure
     * would wrap it. */
    {
        bytes pdf = {0}, text = {0};
        CHECK(output_of(SPAN_PAGE "\\figure(span:all){" SPAN_PICTURE
                                  "\n\\caption{A caption long enough to need a second line in one "
                                  "column.}}\n\nAfter.}\n",
                        "span-caption", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-raw", "span-caption", &text));
        CHECK(find_in(text.data, text.length,
                      "A caption long enough to need a second line in one column."));
        bytes_free(&pdf);
        bytes_free(&text);
    }
    static const char *const refused[] = {
        SPAN_PAGE "\\figure(span:1){" SPAN_PICTURE "}\n\nAfter.}\n",
        SPAN_PAGE "\\figure(span:17){" SPAN_PICTURE "}\n\nAfter.}\n",
        SPAN_PAGE
        "A \\group(width:0.2in,height:0.2in,span:all){\\image(\"resources/gradient.png\")} "
        "B.}\n",
        SPAN_PAGE "\\figure(anchor:outside,span:all){\\group(width:0.2in,height:0.2in){\\image("
                  "\"resources/gradient.png\")}}\n\nAfter.}\n",
        SPAN_PAGE "\\figure(anchor:top,span:all){" SPAN_PICTURE "}\n\nAfter.}\n",
    };
    static const char *const says[] = {"out of range", "out of range", "does not take this value",
                                       "does not take this value", "plain columns"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "span-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, says[i]))
            fprintf(stderr, "%s: %.*s\n", name, (int)message.length, (const char *)message.data);
        CHECK(find_in(message.data, message.length, says[i]));
        bytes_free(&message);
    }
#undef SPAN_PAGE
#undef SPAN_PICTURE
    puts("PASS spanning objects: across two or all columns with their captions, aligned within "
         "their width; spans in a line, in a margin or out of range refused");
    return true;
}

/* Every word box pdftotext -bbox reports: calls `visit` with each; false stops. */
static bool each_word(const bytes *boxes, bool (*visit)(void *, const word_box *), void *user)
{
    const unsigned char *at = boxes->data;
    for (;;)
    {
        at = find_in(at, boxes->length - (size_t)(at - boxes->data), "<word ");
        if (!at)
        {
            return true;
        }
        word_box w;
        CHECK(sscanf((const char *)at, "<word xMin=\"%lf\" yMin=\"%lf\" xMax=\"%lf\" yMax=\"%lf\"",
                     &w.left, &w.top, &w.right, &w.bottom) == 4);
        if (!visit(user, &w))
        {
            return false;
        }
        ++at;
    }
}

/* A band of a page in points, and what the words meeting it must keep to. */
typedef struct wrap_band
{
    double top, bottom, left, right; /* The words meeting the band stay within [left, right]. */
    size_t met, wide;                /* Words meeting it, and words below it past `right`. */
} wrap_band;

static bool within_band(void *user, const word_box *w)
{
    wrap_band *band = user;
    if (w->bottom > band->top + 1 && w->top < band->bottom - 1)
    {
        ++band->met;
        if (w->left < band->left - 0.5 || w->right > band->right + 0.5)
        {
            fprintf(stderr, "a word at %f..%f, %f..%f leaves the wrap's interval %f..%f\n", w->left,
                    w->right, w->top, w->bottom, band->left, band->right);
            return false;
        }
    }
    else if (w->top >= band->bottom && w->right > band->right + 1)
    {
        ++band->wide;
    }
    return true;
}

/* How far right the words meeting a band reach: `right` grows to the furthest. */
static bool reach_in_band(void *user, const word_box *w)
{
    wrap_band *band = user;
    if (w->bottom > band->top + 1 && w->top < band->bottom - 1)
    {
        ++band->met;
        band->right = w->right > band->right ? w->right : band->right;
    }
    return true;
}

/* A group's wrap around a frame of its own (STATUS "Text wrap", W2c): in the band, words right of
 * `own` are the frame's, standing where it puts them; every other word keeps left of `right`. */
typedef struct own_band
{
    double top, bottom, right, own;
    size_t story, frame;
} own_band;

static bool beside_own(void *user, const word_box *w)
{
    own_band *band = user;
    if (w->bottom > band->top + 1 && w->top < band->bottom - 1)
    {
        if (w->left >= band->own)
        {
            ++band->frame;
        }
        else if (w->right > band->right + 0.5)
        {
            fprintf(stderr, "a word at %f..%f enters the group's wrap\n", w->left, w->right);
            return false;
        }
        else
        {
            ++band->story;
        }
    }
    return true;
}

/* Text on both sides (STATUS "Text wrap"): the words meeting a band keep out of [left, right] and
 * stand on both sides of it; `pairs` counts the lines with words on both sides. */
typedef struct both_band
{
    double top, bottom, left, right;
    size_t on_left, on_right;
} both_band;

static bool beside_both(void *user, const word_box *w)
{
    both_band *band = user;
    if (w->bottom > band->top + 1 && w->top < band->bottom - 1)
    {
        if (w->right > band->left + 0.5 && w->left < band->right - 0.5)
        {
            fprintf(stderr, "a word at %f..%f, %f..%f enters the wrap at %f..%f\n", w->left,
                    w->right, w->top, w->bottom, band->left, band->right);
            return false;
        }
        band->on_left += w->right <= band->left + 0.5;
        band->on_right += w->left >= band->right - 0.5;
    }
    return true;
}

/* Where lines actually fall (W5): no word enters a wrap's box, its gap included (points). */
typedef struct clear_box
{
    double left, top, right, bottom;
    size_t words;
} clear_box;

static bool outside_box(void *user, const word_box *w)
{
    clear_box *box = user;
    ++box->words;
    if (w->right > box->left + 0.5 && w->left < box->right - 0.5 && w->bottom > box->top + 1 &&
        w->top < box->bottom - 1)
    {
        fprintf(stderr, "a word at %f..%f, %f..%f stands in the wrap at %f..%f, %f..%f\n", w->left,
                w->right, w->top, w->bottom, box->left, box->right, box->top, box->bottom);
        return false;
    }
    return true;
}

/* `wrap: outline` (W3), `wrap-side: left`: every word meeting the ellipse's height (centre cx, cy,
 * half-axes a, b, points) ends left of the ellipse's leftmost x across the word's height, with
 * half a point of slack; `past` counts the words ending right of its box's left edge, which only
 * the outline lets them reach. */
typedef struct beside_outline
{
    double cx, cy, a, b;
    size_t met, past;
} beside_outline;

static bool left_of_outline(void *user, const word_box *w)
{
    beside_outline *o = user;
    const double top = w->top + 1, bottom = w->bottom - 1;
    if (bottom <= o->cy - o->b || top >= o->cy + o->b)
    {
        return true;
    }
    /* Its nearest height to the centre: where the ellipse reaches furthest left. */
    const double y = o->cy < top ? top : o->cy > bottom ? bottom : o->cy;
    const double t = (y - o->cy) / o->b;
    ++o->met;
    o->past += w->right > o->cx - o->a + 0.5;
    /* Its end, half a point in, at least as far from the centre as the outline (squared). */
    const double d = o->cx - w->right + 0.5;
    if (d < 0 || d * d < o->a * o->a * (1 - t * t))
    {
        fprintf(stderr, "a word at %f..%f, %f..%f enters the outline\n", w->left, w->right, w->top,
                w->bottom);
        return false;
    }
    return true;
}

/* Text wrap (LANGUAGE_12 §5): a rectangle, ellipse or image on a page wraps the story in a frame
 * beside it: across its height and gap the lines keep to the interval its side leaves, below it
 * they take the frame's whole measure again; `jump` keeps every line off its band; `wrap-ignore`
 * on the frame lets it pass; what W1 does not take is refused located. */
static bool text_wrap_layout(void)
{
#define WRAP_PAGE(object, frame) \
    "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in" frame \
    ")\n" object "\n}\n\\story(s,through:[a]){Lorem ipsum dolor sit amet, consectetur adipiscing " \
    "elit, sed do eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim " \
    "veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. " \
    "Duis aute irure dolor in reprehenderit in voluptate velit esse cillum dolore eu fugiat " \
    "nulla pariatur. Excepteur sint occaecat cupidatat non proident.}\n"

    static const struct
    {
        const char *name, *source;
        double top, bottom, left, right;
    } rows[] = {
        /* Its box from 1in to 2in down, 2.5in across, a 0.1in gap: lines from 0.9in to 2.1in
         * keep left of 2.4in (172.8pt). */
        {"wrap-bounds",
         WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:bounds,wrap-gap:0.1in)",
                   ""),
         64.8, 151.2, 36, 172.8},
        /* At the left, `right`: lines keep right of it. */
        {"wrap-right",
         WRAP_PAGE("\\ellipse(x:0.5in,y:1in,width:1.5in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:bounds,wrap-side:right)",
                   ""),
         72, 144, 144, 324},
        /* W2: the same box drawn in a moved group, as a line from its start to its end (its
         * stroke not counted), and as a path's bounds. */
        {"wrap-group",
         WRAP_PAGE("\\group(x:0.5in,y:0.5in){\\rectangle(x:2in,y:0.5in,width:2in,height:1in,"
                   "fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in)}",
                   ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-line",
         WRAP_PAGE("\\line(x:2.5in,y:1in,to:(x:2in,y:1in),wrap:bounds,wrap-gap:0.1in)", ""), 64.8,
         151.2, 36, 172.8},
        {"wrap-path",
         WRAP_PAGE("\\path(x:2.5in,y:1in,fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in){"
                   "\\to(x:2in,y:0in) \\to(x:2in,y:1in) \\to(x:0in,y:1in) \\close}",
                   ""),
         64.8, 151.2, 36, 172.8},
        /* Under a clipping group, its box within the clip's (LANGUAGE_12 §12): a 3in bar from
         * 0.5in clipped to 2.5in on would keep the text right of it, but shows from 2.5in to
         * 3.5in only, so the text keeps left of it, as beside wrap-bounds's box. Inline, named,
         * and in a moved group whose clip moves with it. */
        {"wrap-clip",
         WRAP_PAGE("\\group(clip:\\rectangle(x:2.5in,y:0in,width:2in,height:4in)){\\rectangle("
                   "x:0.5in,y:1in,width:3in,height:1in,fill:(r:200,g:180,b:150),wrap:bounds,"
                   "wrap-gap:0.1in)}",
                   ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-clip-named",
         "\\let(window: \\rectangle(x:2.5in,y:0in,width:2in,height:4in))\n" WRAP_PAGE(
             "\\group(clip:window){\\rectangle(x:0.5in,y:1in,width:3in,height:1in,"
             "fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in)}",
             ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-clip-moved",
         WRAP_PAGE("\\group(x:0.5in,y:0.5in,clip:\\rectangle(x:2in,y:0in,width:2in,height:3in)){"
                   "\\rectangle(x:0in,y:0.5in,width:3in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:bounds,wrap-gap:0.1in)}",
                   ""),
         64.8, 151.2, 36, 172.8},
        /* clip: bounds with a fit: the clip is the group's box in its own coordinates, outside
         * the fit. A 6in bar covered into a 1in box at 2.5in spans the page and would leave no
         * room; clipped to the box, 2.5in to 3.5in, the text keeps left of it. */
        {"wrap-clip-fit",
         WRAP_PAGE("\\group(x:2.5in,y:1in,width:1in,height:1in,fit:cover,clip:bounds){"
                   "\\rectangle(x:0in,y:0in,width:6in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:bounds)}",
                   ""),
         72, 144, 36, 180},
        /* A cropped image: placed at a negative x in its group, shown from 2.5in to 4.5in. */
        {"wrap-clip-image",
         WRAP_PAGE("\\group(x:2.5in,y:1in,width:2in,height:1in,clip:bounds){\\image("
                   "\"resources/gradient.png\",x:-0.5in,y:0in,width:3in,wrap:bounds)}",
                   ""),
         72, 144, 36, 180},
        /* A mask does not narrow it: a masked rectangle wraps its own box. */
        {"wrap-mask",
         "\\artwork(spot){\\rectangle(x:0in,y:0in,width:0.5in,height:0.5in,fill:(r:255,g:255,"
         "b:255))}\n" WRAP_PAGE("\\group(mask:spot){\\rectangle(x:2.5in,y:1in,width:2in,"
                                "height:1in,fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in)}",
                                ""),
         64.8, 151.2, 36, 172.8},
        /* A group's wrap (W2c): around what its children show, the union of their boxes, within
         * its own clip; a drawn outline's bounds from its x and y. */
        {"wrap-group-union",
         WRAP_PAGE("\\group(wrap:bounds,wrap-gap:0.1in){\\rectangle(x:2.5in,y:1in,width:1in,"
                   "height:0.5in,fill:(r:200,g:180,b:150)) \\ellipse(x:3in,y:1.5in,width:1in,"
                   "height:0.5in,fill:(r:200,g:180,b:150))}",
                   ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-group-clip",
         WRAP_PAGE("\\group(wrap:bounds,wrap-gap:0.1in,clip:\\rectangle(x:2.5in,y:0in,width:2in,"
                   "height:4in)){\\rectangle(x:0.5in,y:1in,width:3in,height:1in,fill:(r:200,"
                   "g:180,b:150))}",
                   ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-outline-drawn",
         "\\let(lens: \\ellipse(width:1in,height:1in))\n" WRAP_PAGE(
             "\\lens(x:2.5in,y:1in,fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in)", ""),
         64.8, 151.2, 36, 172.8},
        /* A use of an artwork (W2d): around what its artwork shows there, its inputs applied. A
         * 2in bar given by the use's input, from 0.5in, keeps the text right of it; at its
         * default width, 0.5in, the text would start at 1.1in. */
        {"wrap-use",
         "\\artwork(tag, inputs: (w: 0.5in)){\\rectangle(x:0in,y:0in,width:w,height:1in,"
         "fill:(r:200,g:180,b:150))}\n" WRAP_PAGE("\\tag(x:0.5in,y:1in,w:2in,wrap:bounds,"
                                                  "wrap-gap:0.1in)",
                                                  ""),
         64.8, 151.2, 187.2, 324},
        /* A frame in a moved group: the wrap meets its columns where they stand on the page. */
        {"wrap-frame-moved",
         "\\page(p,width:5in,height:4in){\n\\group(x:0.25in,y:0.25in){\\frame(a,x:0.25in,"
         "y:0.25in,width:4in,height:3in)}\n\\rectangle(x:2.5in,y:1in,width:2in,height:1in,"
         "fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in)\n}\n\\story(s,through:[a]){Lorem "
         "ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut "
         "labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation "
         "ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in "
         "reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur.}\n",
         64.8, 151.2, 36, 172.8},
        /* Inside an artwork (W2e): its rectangle where a use places it, a group's union in it,
         * a nested use's, and under a clip in it; a decoration's, around what its artwork shows
         * on its page. */
        {"wrap-artwork-leaf",
         "\\artwork(tag){\\rectangle(x:0in,y:0in,width:2in,height:1in,fill:(r:200,g:180,b:150),"
         "wrap:bounds,wrap-gap:0.1in)}\n" WRAP_PAGE("\\tag(x:2.5in,y:1in)", ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-artwork-group",
         "\\artwork(tag){\\group(wrap:bounds,wrap-gap:0.1in){\\rectangle(x:0in,y:0in,width:1in,"
         "height:0.5in,fill:(r:200,g:180,b:150)) \\ellipse(x:0.5in,y:0.5in,width:1in,height:0.5in,"
         "fill:(r:200,g:180,b:150))}}\n" WRAP_PAGE("\\tag(x:2.5in,y:1in)", ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-artwork-nested",
         "\\artwork(tag){\\rectangle(x:0in,y:0in,width:2in,height:1in,fill:(r:200,g:180,b:150))}"
         "\n\\artwork(sign){\\tag(x:0.5in,y:0.25in,wrap:bounds,wrap-gap:0.1in)}\n" WRAP_PAGE(
             "\\sign(x:2in,y:0.75in)", ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-artwork-clip",
         "\\artwork(tag){\\group(clip:\\rectangle(x:1in,y:0in,width:3in,height:2in)){\\rectangle("
         "x:-1in,y:0in,width:3in,height:1in,fill:(r:200,g:180,b:150),wrap:bounds,wrap-gap:0.1in)}}"
         "\n" WRAP_PAGE("\\tag(x:1.5in,y:1in)", ""),
         64.8, 151.2, 36, 172.8},
        {"wrap-decoration",
         "\\artwork(folio){\\rectangle(x:2.5in,y:1in,width:2in,height:1in,fill:(r:200,g:180,"
         "b:150))}\n\\page(p,width:5in,height:4in,decorations:[\\folio(wrap:bounds,wrap-gap:"
         "0.1in)]){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n}\n\\story(s,through:[a])"
         "{Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor "
         "incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud "
         "exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure "
         "dolor in reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur.}"
         "\n",
         64.8, 151.2, 36, 172.8},
        /* An image, its natural size scaled to 2in wide. */
        {"wrap-image",
         WRAP_PAGE("\\image(\"resources/gradient.png\",x:2.5in,y:1in,width:2in,wrap:bounds)", ""),
         72, 144, 36, 180},
        /* A zero gap is none. */
        {"wrap-gap-zero",
         WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:bounds,wrap-gap:0pt)",
                   ""),
         72, 144, 36, 180},
        /* No line beside it. */
        {"wrap-jump",
         WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:1in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:jump)",
                   ""),
         72, 144, 0, 0},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(rows[i].source, rows[i].name, ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", rows[i].name, &boxes));
        wrap_band band = {rows[i].top, rows[i].bottom, rows[i].left, rows[i].right, 0, 0};
        if (!each_word(&boxes, within_band, &band))
        {
            fprintf(stderr, "%s\n", rows[i].name);
            return false;
        }
        /* Beside it some words, none for a jump; below it the whole measure again. */
        if (rows[i].right > 0 ? !band.met : band.met)
            fprintf(stderr, "%s: %zu words meet the band\n", rows[i].name, band.met);
        CHECK(rows[i].right > 0 ? band.met > 0 : band.met == 0);
        CHECK(rows[i].right <= 0 || rows[i].left > 36 || band.wide > 0);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* wrap-side: both: the text runs on from the left stretch into the right one; its box from
     * 1in to 2in down, 2in to 3in across, so the words meeting that band keep out of 144..216pt
     * and stand on both sides of it. */
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(WRAP_PAGE("\\rectangle(x:2in,y:1in,width:1in,height:1in,"
                                  "fill:(r:200,g:180,b:150),wrap:bounds,wrap-side:both)",
                                  ""),
                        "wrap-both", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", "wrap-both", &boxes));
        both_band band = {72, 144, 144, 216, 0, 0};
        CHECK(each_word(&boxes, beside_both, &band));
        if (!band.on_left || !band.on_right)
            fprintf(stderr, "wrap-both: %zu words left, %zu right\n", band.on_left, band.on_right);
        CHECK(band.on_left > 2 && band.on_right > 2);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* Footnotes beside a wrap (W5): the text keeps to the interval as in wrap-bounds, and the note
     * stands in its area at the column's foot, below the wrap (its words end within a descent of
     * the frame's foot, 252pt). */
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(
            "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
            "\\rectangle(x:2.5in,y:1in,width:2in,height:1in,fill:(r:200,g:180,b:150),wrap:bounds,"
            "wrap-gap:0.1in)\n}\n\\story(s,through:[a]){Lorem ipsum dolor sit amet, consectetur "
            "adipiscing elit\\footnote{Footnoted text runs across the whole measure of the column "
            "below the wrap, as notes do with no wrap at all.}, sed do eiusmod tempor incididunt "
            "ut "
            "labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation "
            "ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in "
            "reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur.}\n",
            "wrap-footnote", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", "wrap-footnote", &boxes));
        wrap_band band = {64.8, 151.2, 36, 172.8, 0, 0};
        CHECK(each_word(&boxes, within_band, &band));
        CHECK(band.met > 0);
        /* The note's first word, below the wrap and at the frame's foot (3.5in, 252pt); its last
         * reaching past the wrap's left edge. */
        const unsigned char *note = find_in(boxes.data, boxes.length, ">Footnoted</word>");
        const unsigned char *last = find_in(boxes.data, boxes.length, ">all.</word>");
        CHECK(note && last);
        const unsigned char *at = note, *end = last;
        while (at > boxes.data && memcmp(at, "<word ", 6))
            --at;
        while (end > boxes.data && memcmp(end, "<word ", 6))
            --end;
        word_box first = {0}, final = {0};
        CHECK(sscanf((const char *)at, "<word xMin=\"%lf\" yMin=\"%lf\" xMax=\"%lf\" yMax=\"%lf\"",
                     &first.left, &first.top, &first.right, &first.bottom) == 4);
        CHECK(sscanf((const char *)end, "<word xMin=\"%lf\" yMin=\"%lf\" xMax=\"%lf\" yMax=\"%lf\"",
                     &final.left, &final.top, &final.right, &final.bottom) == 4);
        if (first.top < 151.2 || final.bottom > 255)
            fprintf(stderr, "wrap-footnote: note from %f to %f\n", first.top, final.bottom);
        CHECK(first.top >= 151.2 && final.bottom <= 255);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* Objects at a column's top or bottom beside a wrap (W5b): a line an object moves meets no
     * wrap where it was set nor where it moves to, so no word of the wrapped page enters the
     * wrap's box: a block at the column's top above a wrap low in the column, at its foot below a
     * wrap high in it, and at the top of a column whose wrap is on the next page. */
    {
#define EDGE_LOREM \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation."
#define EDGE_STORY(first, second, anchor) \
    "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:0.6in,fill:(r:90,g:120,b:200))}\n" \
    "\\page(p1,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n" first \
    "\n}\n\\page(p2,width:5in,height:4in){\n\\frame(b,x:0.5in,y:0.5in,width:4in,height:3in)" \
    "\n" second "\n}\n\\story(s,through:[a,b]){" EDGE_LOREM "\n\n" EDGE_LOREM \
    "\n\n\\group(anchor:" anchor ",width:1in,height:0.6in){\\tag}\n\n" EDGE_LOREM \
    "\n\n" EDGE_LOREM "}\n"

        static const struct
        {
            const char *name, *source, *page;
            double top, bottom;
        } edges[] = {
            {"wrap-edge-top",
             EDGE_STORY("\\rectangle(x:2.5in,y:2.9in,width:2in,height:0.5in,wrap:bounds)", "",
                        "top"),
             "-bbox -f 1 -l 1", 208.8, 244.8},
            {"wrap-edge-bottom",
             EDGE_STORY("\\rectangle(x:2.5in,y:0.5in,width:2in,height:0.4in,wrap:bounds)", "",
                        "bottom"),
             "-bbox -f 1 -l 1", 36, 64.8},
            {"wrap-edge-next",
             EDGE_STORY("", "\\rectangle(x:2.5in,y:1.3in,width:2in,height:0.6in,wrap:bounds)",
                        "top"),
             "-bbox -f 2 -l 2", 93.6, 136.8},
        };

        for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i)
        {
            bytes pdf = {0}, boxes = {0};
            CHECK(output_of(edges[i].source, edges[i].name, ".pdf", "", &pdf));
            CHECK(pdftotext_read(edges[i].page, edges[i].name, &boxes));
            clear_box box = {180, edges[i].top, 324, edges[i].bottom, 0};
            if (!each_word(&boxes, outside_box, &box))
            {
                fprintf(stderr, "%s\n", edges[i].name);
                return false;
            }
            CHECK(box.words > 20);
            bytes_free(&pdf);
            bytes_free(&boxes);
        }
    }
    /* `wrap: outline` (W3): an ellipse 2.5in to 4.5in across, 1in to 2.5in down, its text kept
     * left of it: the lines near its top and foot run past its box's left edge, each to its
     * outline there. */
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(WRAP_PAGE("\\ellipse(x:2.5in,y:1in,width:2in,height:1.5in,"
                                  "fill:(r:200,g:180,b:150),wrap:outline,wrap-side:left)",
                                  ""),
                        "wrap-outline", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", "wrap-outline", &boxes));
        beside_outline o = {252, 126, 72, 54, 0, 0};
        CHECK(each_word(&boxes, left_of_outline, &o));
        if (o.met < 8 || o.past < 2)
            fprintf(stderr, "wrap-outline: %zu words meet it, %zu past its box\n", o.met, o.past);
        CHECK(o.met >= 8 && o.past >= 2);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* A group's wrap holds its frame's box and never reaches the frame's own text (LANGUAGE_12
     * §12): a rectangle and a captioned frame below it, 2.5in to 4.5in across, 1in to 2in down;
     * the story keeps left of 2.4in, the caption's words stand in their frame from 2.5in. */
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(WRAP_PAGE("\\group(wrap:bounds,wrap-gap:0.1in){\\rectangle(x:2.5in,y:1in,"
                                  "width:1in,height:0.5in,fill:(r:200,g:180,b:150)) \\frame(cap,"
                                  "x:2.5in,y:1.5in,width:2in,height:0.5in){Caption words.}}",
                                  ""),
                        "wrap-group-frame", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", "wrap-group-frame", &boxes));
        own_band band = {64.8, 151.2, 172.8, 179, 0, 0};
        CHECK(each_word(&boxes, beside_own, &band));
        if (band.frame != 2 || !band.story)
            fprintf(stderr, "wrap-group-frame: %zu story words, %zu frame words\n", band.story,
                    band.frame);
        CHECK(band.frame == 2 && band.story > 0);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* A use's own text beside another object's wrap, its frame directly in the artwork and in a
     * group moved within it: the words keep left of the rectangle (2in across, 0.4in to 0.8in
     * down) where both stand on the page. */
    for (size_t moved = 0; moved < 2; ++moved)
    {
        bytes pdf = {0}, boxes = {0};
        static const char *const sources[2] = {
            "\\artwork(note){\\frame(t,x:0in,y:0in,width:3in,height:1in){\\body}}\n",
            "\\artwork(note){\\group(x:0.25in,y:0.1in){\\frame(t,x:0in,y:0in,width:3in,height:"
            "1in){\\body}}}\n"};
        char source[1024];
        snprintf(source, sizeof(source),
                 "%s\\page(p,width:5in,height:4in){\n\\note(x:0.5in,y:0.5in){Harbour notes run "
                 "on here for a while so that the lines fill the frame and meet the rectangle "
                 "beside them.}\n\\rectangle(x:2in,y:0.4in,width:1in,height:0.4in,fill:(r:200,"
                 "g:180,b:150),wrap:bounds)\n}\n",
                 sources[moved]);
        CHECK(output_of(source, moved ? "wrap-use-beside-moved" : "wrap-use-beside", ".pdf", "",
                        &pdf));
        CHECK(pdftotext_read("-bbox", moved ? "wrap-use-beside-moved" : "wrap-use-beside", &boxes));
        wrap_band band = {28.8, 57.6, 36, 144, 0, 0};
        CHECK(each_word(&boxes, within_band, &band));
        CHECK(band.met > 0);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* A use's own text takes no wrap from the use itself (LANGUAGE_12 §12): its words stand in its
     * artwork's frame at 2.5in, where its own wrap would have sent them past it. */
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(
            "\\artwork(note){\\frame(t,x:0in,y:0in,width:1.5in,height:1in){\\body}}\n" WRAP_PAGE(
                "\\note(x:2.5in,y:1in,wrap:bounds,wrap-gap:0.1in){Harbour notes.}", ""),
            "wrap-use-text", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", "wrap-use-text", &boxes));
        const unsigned char *own = find_in(boxes.data, boxes.length, ">Harbour</word>");
        CHECK(own);
        const unsigned char *word = own;
        while (word > boxes.data && memcmp(word, "<word ", 6))
        {
            --word;
        }
        double x = 0;
        CHECK(sscanf((const char *)word, "<word xMin=\"%lf\"", &x) == 1 && x > 179 && x < 182);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* A decoration on a paginate's later pages (W2e): its generated second page wraps around the
     * bar (3in across, 1in to 2in down), its first page, which has none, does not. */
    {
        bytes pdf = {0}, first = {0}, second = {0};
        CHECK(output_of(
            "\\artwork(bar){\\rectangle(x:3in,y:1in,width:1.5in,height:1in,fill:(r:200,"
            "g:180,b:150))}\n\\paginate(t,width:5in,height:4in,margin:0.5in,decorations:("
            "first:[],rest:[\\bar(wrap:bounds)])){Lorem ipsum dolor sit amet, consectetur "
            "adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore magna "
            "aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris "
            "nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in "
            "reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla "
            "pariatur. Excepteur sint occaecat cupidatat non proident, sunt in culpa qui "
            "officia deserunt mollit anim id est laborum.\n\nLorem ipsum dolor sit amet, "
            "consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et "
            "dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation "
            "ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure "
            "dolor in reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla "
            "pariatur.\n\nExcepteur sint occaecat cupidatat non proident, sunt in culpa "
            "qui officia deserunt mollit anim id est laborum. Lorem ipsum dolor sit amet, "
            "consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et "
            "dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation "
            "ullamco laboris nisi ut aliquip ex ea commodo consequat.}\n",
            "wrap-decoration-rest", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox -f 1 -l 1", "wrap-decoration-rest", &first));
        CHECK(pdftotext_read("-bbox -f 2 -l 2", "wrap-decoration-rest", &second));
        wrap_band plain = {72, 144, 36, 324, 0, 0}, wrapped = {72, 144, 36, 216, 0, 0};
        CHECK(each_word(&first, within_band, &plain) && each_word(&second, within_band, &wrapped));
        /* The first page's lines run past the bar's left edge; the second's keep left of it. */
        wrap_band past = {72, 144, 36, 0, 0, 0};
        CHECK(each_word(&first, reach_in_band, &past));
        CHECK(plain.met > 0 && wrapped.met > 0 && past.right > 230);
        bytes_free(&pdf);
        bytes_free(&first);
        bytes_free(&second);
    }
    /* Artworks nested nine uses deep compose, with no wrap and with one at the bottom, which
     * wraps through every use (paint takes them so deep; the walk descends only where a wrap is).
     */
    for (size_t wrapped = 0; wrapped < 2; ++wrapped)
    {
        char source[2048];
        int at = snprintf(source, sizeof(source),
                          "\\artwork(a0){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:200,"
                          "g:180,b:150)%s)}\n",
                          wrapped ? ",wrap:bounds" : "");
        for (int i = 1; i < 10; ++i)
        {
            at += snprintf(source + at, sizeof(source) - (size_t)at,
                           "\\artwork(a%d){\\a%d(x:0.1in,y:0in)}\n", i, i - 1);
        }
        snprintf(source + at, sizeof(source) - (size_t)at, "%s",
                 WRAP_PAGE("\\a9(x:1.6in,y:1in)", ""));
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(source, "wrap-deep", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", "wrap-deep", &boxes));
        /* The bar at 2.5in to 3.5in, 1in to 2in: wrapped, the lines beside it keep left of it. */
        wrap_band band = {72, 144, 36, wrapped ? 180 : 324, 0, 0};
        CHECK(each_word(&boxes, within_band, &band) && band.met > 0);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* A spread's own child across the spine (W2e: a spread's children are its artwork's) wraps
     * both its pages (LANGUAGE_12 §12): the bar from 4in to 6in of the spread keeps the first
     * page's lines left of 4in and the second's right of its 1in. */
    {
        static const char lorem[] =
            "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor "
            "incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud "
            "exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. ";
        char source[4096];
        snprintf(source, sizeof(source),
                 "\\spread{\n\\page(a,width:5in,height:4in){\\frame(fa,x:0.5in,y:0.5in,width:4in,"
                 "height:3in)}\n\\page(b,width:5in,height:4in){\\frame(fb,x:0.5in,y:0.5in,width:"
                 "4in,height:3in)}\n\\rectangle(x:4in,y:1in,width:2in,height:1in,fill:(r:200,g:180,"
                 "b:150),wrap:bounds)\n}\n\\story(s,through:[fa,fb]){%s%s\n\n%s%s\n\n%s%s}\n",
                 lorem, lorem, lorem, lorem, lorem, lorem);
        bytes pdf = {0}, first = {0}, second = {0};
        CHECK(output_of(source, "wrap-spread", ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox -f 1 -l 1", "wrap-spread", &first));
        CHECK(pdftotext_read("-bbox -f 2 -l 2", "wrap-spread", &second));
        wrap_band left = {72, 144, 36, 288, 0, 0}, right = {72, 144, 72, 324, 0, 0};
        CHECK(each_word(&first, within_band, &left) && each_word(&second, within_band, &right));
        CHECK(left.met > 0 && right.met > 0);
        bytes_free(&pdf);
        bytes_free(&first);
        bytes_free(&second);
    }
    /* A rectangle inside an artwork wraps that use's own text beside it, as any object's; a group
     * holding both never reaches its own frame (LANGUAGE_12 §12). The frame 0.5in to 3.5in across
     * at 0.5in down, the rectangle 2.5in to 3.5in, 0.5in to 1in down. */
    for (size_t grouped = 0; grouped < 2; ++grouped)
    {
        bytes pdf = {0}, boxes = {0};
        static const char *const artworks[2] = {
            "\\artwork(note){\\frame(t,x:0in,y:0in,width:3in,height:1.5in){\\body}\n"
            "\\rectangle(x:2in,y:0in,width:1in,height:0.5in,fill:(r:200,g:180,b:150),"
            "wrap:bounds)}\n",
            "\\artwork(note){\\group(wrap:bounds){\\frame(t,x:0in,y:0in,width:3in,height:1.5in){"
            "\\body}\n\\rectangle(x:2in,y:0in,width:1in,height:0.5in,fill:(r:200,g:180,"
            "b:150))}}\n"};
        char source[1024];
        snprintf(source, sizeof(source),
                 "%s\\page(p,width:5in,height:4in){\n\\note(x:0.5in,y:0.5in){Harbour notes run "
                 "on here for a while so that the lines fill the frame and meet the rectangle "
                 "beside them, and then some more.}\n}\n",
                 artworks[grouped]);
        const char *name = grouped ? "wrap-artwork-own-group" : "wrap-artwork-own";
        CHECK(output_of(source, name, ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", name, &boxes));
        wrap_band band = {36, 72, 36, 0, 0, 0};
        CHECK(each_word(&boxes, reach_in_band, &band));
        if (grouped ? band.right < 200 : band.right > 180.5)
            fprintf(stderr, "%s: words reach %f\n", name, band.right);
        CHECK(band.met > 0 && (grouped ? band.right > 200 : band.right <= 180.5));
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    /* A frame with wrap-ignore takes no wrap, and a clip that hides its object leaves nothing to
     * wrap: in both the text is as with no object at all. */
    for (size_t hidden = 0; hidden < 2; ++hidden)
    {
        bytes a = {0}, b = {0}, ta = {0}, tb = {0};
        CHECK(output_of(
            hidden ? WRAP_PAGE("\\group(clip:\\rectangle(x:0in,y:0in,width:1in,height:1in)){"
                               "\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap:bounds)}",
                               "")
                   : WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap:bounds)",
                               ",wrap-ignore:true"),
            "wrap-ignored", ".pdf", "", &a));
        CHECK(output_of(WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in)", ""),
                        "wrap-absent", ".pdf", "", &b));
        CHECK(pdftotext_read("-bbox", "wrap-ignored", &ta));
        CHECK(pdftotext_read("-bbox", "wrap-absent", &tb));
        const unsigned char *x = find_in(ta.data, ta.length, "<word ");
        const unsigned char *y = find_in(tb.data, tb.length, "<word ");
        CHECK(x && y && ta.length - (size_t)(x - ta.data) == tb.length - (size_t)(y - tb.data) &&
              !memcmp(x, y, ta.length - (size_t)(x - ta.data)));
        bytes_free(&a);
        bytes_free(&b);
        bytes_free(&ta);
        bytes_free(&tb);
    }
    static const char *const refused[] = {
        WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap:\\ellipse(width:1in,"
                  "height:1in))",
                  ""),
        /* W3 follows no line's outline, and none under a clip. */
        WRAP_PAGE("\\line(x:2.5in,y:1in,to:(x:1in,y:1in),wrap:outline)", ""),
        WRAP_PAGE("\\group(width:2in,height:1in,clip:bounds){\\rectangle(x:2.5in,y:1in,width:2in,"
                  "height:1in,wrap:outline)}",
                  ""),
        WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap-gap:2pt)", ""),
        WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap:bounds,wrap-gap:-2pt)", ""),
        WRAP_PAGE("\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap:bounds,"
                  "wrap-side:towards-spine)",
                  ""),
        /* An object written in text (W2e): its place follows layout; refused at its wrap, a
         * group at the column's top, a figure in a margin and a table. */
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n}\n"
        "\\story(s,through:[a]){A.\n\n\\group(anchor:top,width:1in,height:1in,wrap:bounds){"
        "\\tag}\n\nB.}\n",
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:3in,height:3in)\n}\n"
        "\\story(s,through:[a]){A.\n\n\\figure(anchor:outside,wrap-gap:2pt){\\group(width:0.3in,"
        "height:0.3in,alt:\"x\"){\\tag}}\n\nB.}\n",
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n}\n"
        "\\story(s,through:[a]){A.\n\n\\table(wrap:jump){\\row{\\cell{a}}}\n\nB.}\n",
        /* A use's wrap written wrongly refuses once its artwork is known; with no such artwork
         * the name stays unknown. */
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n" WRAP_PAGE(
            "\\tag(x:2.5in,y:1in,wrap-gap:2pt)", ""),
        WRAP_PAGE("\\nosuch(x:2.5in,y:1in,wrap-gap:2pt)", ""),
        "\\artwork(folio){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\page(p,width:5in,height:4in,decorations:[\\folio(wrap:bounds,wrap-side:middle)]){\n"
        "\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n}\n\\story(s,through:[a]){A.}\n",
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:1in,width:2in,height:1in,wrap:bounds)\n}\n"
        "\\story(s,through:[a]){A.\n\n\\list{\\item{One}\\item{Two}}}\n",
        /* An object at a column's top moving lines into a wrap (3160). */
        EDGE_STORY("\\rectangle(x:2.5in,y:1.3in,width:2in,height:0.6in,wrap:bounds)", "", "top"),
        /* A wrap reaching into the footnotes at its column's foot: at the note's text. */
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:3in,width:2in,height:0.4in,wrap:bounds)\n}\n"
        "\\story(s,through:[a]){Text\\footnote{A note.}.}\n",
    };
    static const char *const says[] = {"not set yet",
                                       "wrap: outline follows",
                                       "wrap: outline follows",
                                       "go with wrap",
                                       "geometry",
                                       "with a binding",
                                       "does not wrap text yet",
                                       "does not wrap text yet",
                                       "does not wrap text yet",
                                       "go with wrap",
                                       "a page tree body holds",
                                       "largest, left or right",
                                       "a list beside a wrap",
                                       "moves that column's lines",
                                       "reaches into the footnotes"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "wrap-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, says[i]))
            fprintf(stderr, "%s: %.*s\n", name, (int)message.length, (const char *)message.data);
        CHECK(find_in(message.data, message.length, says[i]));
        bytes_free(&message);
    }
#undef WRAP_PAGE
#undef EDGE_STORY
#undef EDGE_LOREM
    puts("PASS text wrap: lines keep to the interval beside a shape or image, jump past it, and "
         "take the whole measure below it; wrap-ignore passes; what W1 does not take refused");
    return true;
}

/* Inside an ellipse centred at cx, cy with half-axes a, b (points), grown by `slack`. */
typedef struct inside_ellipse
{
    double cx, cy, a, b, slack;
    size_t words, outside;
} inside_ellipse;

static bool within_ellipse(void *user, const word_box *w)
{
    inside_ellipse *e = user;
    ++e->words;
    const double xs[2] = {w->left, w->right}, ys[2] = {w->top, w->bottom};
    for (size_t i = 0; i < 4; ++i)
    {
        /* A glyph's box takes its line's band: its corners, a little inside, stay in. */
        const double dx = (xs[i & 1] - e->cx) / (e->a + e->slack),
                     dy = (ys[i >> 1] - e->cy) / (e->b + e->slack);
        if (dx * dx + dy * dy > 1)
        {
            ++e->outside;
            return true;
        }
    }
    return true;
}

/* Each `<use …/>` element of an SVG in order, joined. */
static bool svg_uses(const bytes *svg, bytes *out)
{
    const unsigned char *at = svg->data;
    for (;;)
    {
        at = find_in(at, svg->length - (size_t)(at - svg->data), "<use href=");
        if (!at)
        {
            return true;
        }
        const unsigned char *end = find_in(at, svg->length - (size_t)(at - svg->data), "/>");
        CHECK(end);
        const size_t n = (size_t)(end - at) + 2;
        unsigned char *grown = realloc(out->data, out->length + n);
        CHECK(grown);
        memcpy(grown + out->length, at, n);
        out->data = grown;
        out->length += n;
        at = end;
    }
}

/* Shaped frames (LANGUAGE_12 §5; STATUS "Shaped frames"): every word set inside an ellipse frame
 * and a triangle, with its inset; the frame's paint follows the shape; what S1 does not take is
 * refused with its sentence. */
static bool shaped_frame_layout(void)
{
#define SHAPED_TEXT \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut " \
    "labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco " \
    "laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in reprehenderit in " \
    "voluptate velit esse cillum dolore eu fugiat nulla pariatur."
    static const char ellipse[] =
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:\\ellipse(width:4in,"
        "height:3in),inset:0.1in,fill:(r:238,g:228,b:205)){" SHAPED_TEXT "}\n}\n";
    bytes pdf = {0}, boxes = {0};
    CHECK(output_of(ellipse, "shaped-ellipse", ".pdf", "", &pdf));
    CHECK(pdftotext_read("-bbox", "shaped-ellipse", &boxes));
    /* Centre (3in, 2.5in), half-axes 2in and 1.5in; a word's box may reach past its line's
     * band by its glyphs' ascent, so a point of slack. */
    inside_ellipse e = {216, 180, 144, 108, 1, 0, 0};
    CHECK(each_word(&boxes, within_ellipse, &e));
    if (e.outside || e.words < 20)
        fprintf(stderr, "shaped-ellipse: %zu of %zu words outside\n", e.outside, e.words);
    CHECK(e.words >= 20 && !e.outside);
    bytes_free(&pdf);
    bytes_free(&boxes);
    /* In a moved group (S2): laid out in its frame's coordinates, its words inside the ellipse
     * where the group's move puts it. */
    static const char moved[] =
        "\\page(p,width:6in,height:5in){\n\\group(x:0.5in,y:0.25in){\\frame(a,x:0.5in,y:0.75in,"
        "shape:\\ellipse(width:4in,height:3in),inset:0.1in){" SHAPED_TEXT "}}\n}\n";
    CHECK(output_of(moved, "shaped-moved", ".pdf", "", &pdf));
    CHECK(pdftotext_read("-bbox", "shaped-moved", &boxes));
    e = (inside_ellipse){216, 180, 144, 108, 1, 0, 0};
    CHECK(each_word(&boxes, within_ellipse, &e));
    if (e.outside || e.words < 20)
        fprintf(stderr, "shaped-moved: %zu of %zu words outside\n", e.outside, e.words);
    CHECK(e.words >= 20 && !e.outside);
    bytes_free(&pdf);
    bytes_free(&boxes);
    /* In an artwork (S2): its use's instance laid out in the artwork's coordinates, its words
     * inside the ellipse where the use puts it. */
    static const char used[] =
        "\\artwork(seal){\\frame(t,x:0.5in,y:0.75in,shape:\\ellipse(width:4in,height:3in))"
        "{" SHAPED_TEXT "}}\n\\page(p,width:6in,height:5in){\n\\seal(x:0.5in,"
        "y:0.25in)\n}\n";
    CHECK(output_of(used, "shaped-used", ".pdf", "", &pdf));
    CHECK(pdftotext_read("-bbox", "shaped-used", &boxes));
    e = (inside_ellipse){216, 180, 144, 108, 1, 0, 0};
    CHECK(each_word(&boxes, within_ellipse, &e));
    if (e.outside || e.words < 20)
        fprintf(stderr, "shaped-used: %zu of %zu words outside\n", e.outside, e.words);
    CHECK(e.words >= 20 && !e.outside);
    bytes_free(&pdf);
    bytes_free(&boxes);
    /* Turned, scaled and nested (S2): its draws and its outline's paint are the same frame's on
     * the page, to the byte, inside the groups' scopes, whose transforms compose with them once. */
    static const char *const groups[][2] = {
        {"\\group(x:0.5in,y:0.25in,rotation:30deg){", "}"},
        {"\\group(x:0.25in,scale:80%){", "}"},
        {"\\group(rotation:-15deg){\\group(x:0.5in,scale:120%){", "}}"}};
    for (size_t g = 0; g < 3; ++g)
    {
        char plain[1024], grouped[1024];
        CHECK(snprintf(plain, sizeof(plain),
                       "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:\\ellipse("
                       "width:4in,height:3in),inset:0.1in,stroke:black){%s}\n}\n",
                       SHAPED_TEXT) > 0);
        CHECK(snprintf(grouped, sizeof(grouped),
                       "\\page(p,width:6in,height:5in){\n%s\\frame(a,x:1in,y:1in,shape:\\ellipse("
                       "width:4in,height:3in),inset:0.1in,stroke:black){%s}%s\n}\n",
                       groups[g][0], SHAPED_TEXT, groups[g][1]) > 0);
        bytes a = {0}, b = {0}, ua = {0}, ub = {0};
        CHECK(output_of(plain, "shaped-plain", ".svg", "", &a));
        CHECK(output_of(grouped, "shaped-grouped", ".svg", "", &b));
        CHECK(svg_uses(&a, &ua) && svg_uses(&b, &ub));
        CHECK(ua.length > 1000 && ua.length == ub.length && !memcmp(ua.data, ub.data, ua.length));
        const unsigned char *outline = find_in(a.data, a.length, "<path data-graphic=");
        const unsigned char *grouped_outline = find_in(b.data, b.length, "<path data-graphic=");
        const unsigned char *scope = find_in(b.data, b.length, "<g data-scope=");
        CHECK(outline && grouped_outline && scope && scope < grouped_outline);
        const unsigned char *end = find_in(outline, a.length - (size_t)(outline - a.data), "/>");
        CHECK(end && !memcmp(outline, grouped_outline, (size_t)(end - outline)));
        bytes_free(&a);
        bytes_free(&b);
        bytes_free(&ua);
        bytes_free(&ub);
    }
    static const char *const refused[] = {
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,width:2in,shape:\\ellipse("
        "width:4in,height:3in)){Text.}\n}\n",
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,corner:2mm,shape:\\ellipse("
        "width:4in,height:3in)){Text.}\n}\n",
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:3in){Text.}\n}\n",
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:\\ellipse(width:4in,"
        "height:3in)){Text\\footnote{A note.}.}\n}\n",
        "\\artwork(seal,inputs:(w:2in)){\\frame(t,x:0in,y:0in,shape:\\ellipse(width:w,"
        "height:2in)){Text.}}\n\\page(p,width:6in,height:5in){\\seal(x:0in,y:0in,w:3in)}\n",
    };
    static const char *const says[] = {"a shaped frame takes", "a shaped frame takes",
                                       "a shaped frame takes", "in a shaped frame",
                                       "an artwork input is written as the whole"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "shaped-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, says[i]))
            fprintf(stderr, "%s: %.*s\n", name, (int)message.length, (const char *)message.data);
        CHECK(find_in(message.data, message.length, says[i]));
        bytes_free(&message);
    }
#undef SHAPED_TEXT
    puts("PASS shaped frames: every word inside an ellipse frame with its inset, in a moved group "
         "and an artwork's use too; turned, scaled and nested groups draw it as on the page; what "
         "S2 does not take refused");
    return true;
}

/* Each glyph's place in an SVG page (its `<use>` transform's translation), in order, up to
 * `capacity`; *count of them. */
static bool use_places(const bytes *svg, double *x, double *y, size_t capacity, size_t *count)
{
    *count = 0;
    const unsigned char *at = svg->data;
    for (;;)
    {
        at = find_in(at, svg->length - (size_t)(at - svg->data), "<use href=");
        if (!at)
        {
            return true;
        }
        const unsigned char *m = find_in(at, svg->length - (size_t)(at - svg->data), "matrix(");
        CHECK(m && *count < capacity);
        double a, b, c, d;
        CHECK(sscanf((const char *)m, "matrix(%lf %lf %lf %lf %lf %lf)", &a, &b, &c, &d, &x[*count],
                     &y[*count]) == 6);
        ++*count;
        at = m;
    }
}

/* A frame's vertical-align (LANGUAGE_12 §5; STATUS "Frame alignment and growth"): its composed
 * lines, two columns of them, move down together, by the least room its columns leave (center
 * half of it, rounded down), each glyph as far and none sideways; justify spreads a column's room
 * between its lines, its first line staying and its last ending at the foot. */
static bool frame_alignment_layout(void)
{
#define ALIGNED_TEXT \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut labore et dolore magna aliqua.\n\nUt enim ad minim veniam, quis nostrud exercitation " \
    "ullamco laboris nisi ut aliquip ex ea commodo consequat."
    static const char *const aligns[] = {"top", "center", "bottom", "justify"};

    enum
    {
        GLYPHS = 4096
    };

    static double xs[4][GLYPHS], ys[4][GLYPHS];
    size_t counts[4];
    for (size_t k = 0; k < 4; ++k)
    {
        char source[1024], name[32];
        CHECK(snprintf(source, sizeof(source),
                       "\\style(b,leading:15pt)\n\\document(style:b)\n"
                       "\\page(p,width:6in,height:6in){\n\\frame(a,x:1in,y:1in,width:4in,"
                       "height:4in,inset:0.25in,columns:2,gutter:0.25in,vertical-align:%s){"
                       "%s}\n}\n",
                       aligns[k], ALIGNED_TEXT) > 0);
        snprintf(name, sizeof(name), "aligned-%s", aligns[k]);
        bytes svg = {0};
        CHECK(output_of(source, name, ".svg", "", &svg));
        CHECK(use_places(&svg, xs[k], ys[k], GLYPHS, &counts[k]));
        bytes_free(&svg);
        CHECK(counts[k] == counts[0] && counts[k] > 100);
    }
    /* The page is 6in square: the SVG's units are inches. The text fills one column partly. */
    double lowest = 0, highest = 6;
    for (size_t i = 0; i < counts[0]; ++i)
    {
        lowest = ys[0][i] > lowest ? ys[0][i] : lowest;
        highest = ys[0][i] < highest ? ys[0][i] : highest;
    }
    CHECK(lowest < 4);
    const double moved[2] = {ys[1][0] - ys[0][0], ys[2][0] - ys[0][0]};
    /* Bottom: the last baseline within a descent of the foot (1in + 4in less the inset). */
    CHECK(moved[1] > 0.5 && lowest + moved[1] < 4.75 && lowest + moved[1] > 4.6);
    CHECK(moved[0] > 0.25 && moved[0] * 2 < moved[1] + 1e-6 && moved[0] * 2 > moved[1] - 1e-6);
    for (size_t k = 1; k < 3; ++k)
    {
        for (size_t i = 0; i < counts[0]; ++i)
        {
            CHECK(xs[k][i] == xs[0][i]);
            const double d = ys[k][i] - ys[0][i] - moved[k - 1];
            CHECK(d < 1e-6 && d > -1e-6);
        }
    }
    /* Justify: the first line stays, the last ends where bottom's does, every glyph keeps its x
     * and none moves up. */
    double justified = 0;
    for (size_t i = 0; i < counts[0]; ++i)
    {
        CHECK(xs[3][i] == xs[0][i] && ys[3][i] >= ys[0][i] - 1e-9);
        CHECK(ys[0][i] != highest || ys[3][i] == ys[0][i]);
        justified = ys[3][i] > justified ? ys[3][i] : justified;
    }
    CHECK(justified - (lowest + moved[1]) < 1e-6 && justified - (lowest + moved[1]) > -1e-6);
#undef ALIGNED_TEXT
    puts("PASS frame vertical-align: center and bottom move a frame's lines down together, by "
         "half and all of its room; justify spreads them to its foot; none moves sideways");
    return true;
}

/* A frame's first-baseline (LANGUAGE_12 §5; STATUS "Frame alignment and growth"): each column's
 * first baseline that far below the column's top, its next lines a leading apart from it; ascent
 * writes what no option writes, a length stands exactly, leading a leading below, cap-height and
 * x-height above ascent's and in that order; on the baseline grid the line goes down to its grid
 * line. */
static bool first_baseline_layout(void)
{
#define FIRST_TEXT \
    "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt " \
    "ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation " \
    "ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in " \
    "reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur."
    static const char *const kinds[] = {"",
                                        ",first-baseline:ascent",
                                        ",first-baseline:0pt",
                                        ",first-baseline:18pt",
                                        ",first-baseline:leading",
                                        ",first-baseline:cap-height",
                                        ",first-baseline:x-height"};

    enum
    {
        GLYPHS = 4096,
        KINDS = sizeof(kinds) / sizeof(kinds[0])
    };

    static double xs[GLYPHS], ys[GLYPHS], plain_xs[GLYPHS], plain_ys[GLYPHS];
    double first[KINDS][2], second[KINDS][2];
    size_t plain = 0;
    for (size_t k = 0; k < KINDS; ++k)
    {
        char source[1536], name[32];
        /* Two 1.5in columns from x 1.25in, their tops at y 1.25in, 15pt lines. */
        CHECK(snprintf(source, sizeof(source),
                       "\\style(b,leading:15pt)\n\\document(style:b)\n"
                       "\\page(p,width:6in,height:6in){\n\\frame(a,x:1in,y:1in,width:3.5in,"
                       "height:2.5in,inset:0.25in,columns:2,gutter:0in%s){%s}\n}\n",
                       kinds[k], FIRST_TEXT) > 0);
        snprintf(name, sizeof(name), "first-baseline-%zu", k);
        bytes svg = {0};
        CHECK(output_of(source, name, ".svg", "", &svg));
        size_t count = 0;
        CHECK(use_places(&svg, xs, ys, GLYPHS, &count));
        bytes_free(&svg);
        if (!k)
        {
            plain = count;
            memcpy(plain_xs, xs, sizeof(xs));
            memcpy(plain_ys, ys, sizeof(ys));
        }
        /* Ascent sets every glyph where no option does. */
        CHECK(k != 1 || (count == plain && !memcmp(xs, plain_xs, count * sizeof(double)) &&
                         !memcmp(ys, plain_ys, count * sizeof(double))));
        CHECK(count > 50);
        for (size_t c = 0; c < 2; ++c)
        {
            first[k][c] = second[k][c] = 7;
            for (size_t i = 0; i < count; ++i)
            {
                if ((xs[i] < 2.75) == (c == 0) && ys[i] < first[k][c])
                {
                    first[k][c] = ys[i];
                }
            }
            for (size_t i = 0; i < count; ++i)
            {
                if ((xs[i] < 2.75) == (c == 0) && ys[i] > first[k][c] + 1e-6 &&
                    ys[i] < second[k][c])
                {
                    second[k][c] = ys[i];
                }
            }
            CHECK(first[k][c] < 7 && second[k][c] < 7);
            /* The next line a leading below, wherever the first stands. */
            CHECK(second[k][c] - first[k][c] > 15.0 / 72 - 1e-6 &&
                  second[k][c] - first[k][c] < 15.0 / 72 + 1e-6);
        }
    }
    for (size_t c = 0; c < 2; ++c)
    {
        CHECK(first[2][c] > 1.25 - 1e-6 && first[2][c] < 1.25 + 1e-6);
        CHECK(first[3][c] > 1.25 + 0.25 - 1e-6 && first[3][c] < 1.25 + 0.25 + 1e-6);
        CHECK(first[4][c] > 1.25 + 15.0 / 72 - 1e-6 && first[4][c] < 1.25 + 15.0 / 72 + 1e-6);
        CHECK(first[6][c] < first[5][c] && first[5][c] < first[1][c] && first[6][c] > 1.25);
    }
    /* On a 12pt grid from the column's top: 18pt goes down to 24pt. */
    static const char grid[] =
        "\\style(b,leading:12pt,baseline-grid-align:true)\n\\document(style:b,baseline-grid:"
        "12pt)\n\\page(p,width:6in,height:6in){\n\\frame(a,x:1in,y:1in,width:3.5in,height:4in,"
        "inset:0.25in,first-baseline:18pt){" FIRST_TEXT "}\n}\n";
    bytes svg = {0};
    CHECK(output_of(grid, "first-baseline-grid", ".svg", "", &svg));
    size_t count = 0;
    CHECK(use_places(&svg, xs, ys, GLYPHS, &count));
    bytes_free(&svg);
    double top = 7;
    for (size_t i = 0; i < count; ++i)
    {
        top = ys[i] < top ? ys[i] : top;
    }
    CHECK(top > 1.25 + 24.0 / 72 - 1e-6 && top < 1.25 + 24.0 / 72 + 1e-6);
#undef FIRST_TEXT
    puts(
        "PASS frame first-baseline: each column's first baseline at ascent, a length, the leading, "
        "the cap height and the x-height below its top, its next lines a leading on; on the grid "
        "the next grid line");
    return true;
}

/* A word's box centre near an ellipse's outline, in points. */
typedef struct near_ellipse
{
    double cx, cy, a, b, slack;
    size_t words, far;
} near_ellipse;

static bool near_outline(void *user, const word_box *w)
{
    near_ellipse *e = user;
    ++e->words;
    const double x = (w->left + w->right) / 2 - e->cx, y = (w->top + w->bottom) / 2 - e->cy;
    /* Between the outline grown and shrunk by the slack. */
    const double outer = (x / (e->a + e->slack)) * (x / (e->a + e->slack)) +
                         (y / (e->b + e->slack)) * (y / (e->b + e->slack));
    const double inner = (x / (e->a - e->slack)) * (x / (e->a - e->slack)) +
                         (y / (e->b - e->slack)) * (y / (e->b - e->slack));
    if (outer > 1 || inner < 1)
    {
        ++e->far;
    }
    return true;
}

/* Text on a path in the outputs (STATUS "Text on a path"): around an ellipse, for each effect,
 * its SVG draws each glyph with the matrix its data-draw's axes give (the inline axis, and the
 * block axis the rotation's plus the shear it carries where it has one) at its size's scale, a
 * rotation for rainbow, vertical block axes for skew, horizontal inline axes for ribbon, the
 * identity for stair; its PDF's text, read back, is its words, each near the outline. */
static bool path_text_output(void)
{
    static const char *const effects[] = {"rainbow", "skew", "ribbon", "stair", "gravity"};
    for (size_t e = 0; e < 5; ++e)
    {
        char source[512], name[32];
        CHECK(snprintf(source, sizeof(source),
                       "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,along:\\ellipse("
                       "width:4in,height:3in),path-effect:%s,stroke:(r:180,g:80,b:40)){Round the "
                       "harbour the tide comes in and goes out again twice a day}\n}\n",
                       effects[e]) > 0);
        snprintf(name, sizeof(name), "path-ellipse-%s", effects[e]);
        bytes svg = {0};
        CHECK(output_of(source, name, ".svg", "", &svg));
        size_t turned = 0, sheared = 0;
        const unsigned char *at = svg.data;
        for (;;)
        {
            at = find_in(at, svg.length - (size_t)(at - svg.data), "<use href=\"#g");
            if (!at)
            {
                break;
            }
            const unsigned char *draw =
                find_in(at, svg.length - (size_t)(at - svg.data), "data-draw=\"");
            CHECK(draw);
            long long f[19] = {0};
            int n = 0;
            const char *p = (const char *)draw + 11;
            for (; n < 19; ++n)
            {
                char *end;
                f[n] = strtoll(p, &end, 10);
                if (end == p)
                {
                    break;
                }
                p = end;
                if (*p == '"')
                {
                    ++n;
                    break;
                }
            }
            /* Version, then fourteen fields, then the inline axis and the shear. */
            CHECK(n == 15 || n == 17 || n == 19);
            double m[6];
            const unsigned char *t =
                find_in(draw, svg.length - (size_t)(draw - svg.data), "matrix(");
            CHECK(t && sscanf((const char *)t, "matrix(%lf %lf %lf %lf %lf %lf)", &m[0], &m[1],
                              &m[2], &m[3], &m[4], &m[5]) == 6);
            if (n >= 17)
            {
                const double a = (double)f[15] / 4294967296.0, b = (double)f[16] / 4294967296.0;
                const double c = (double)(-f[16] + f[17]) / 4294967296.0,
                             d = (double)(f[15] + f[18]) / 4294967296.0;
                const double size = (double)f[6] / 4294967296.0 / (double)f[9];
                CHECK(close_to(a * a + b * b, 1, 1e-6));
                /* matrix(sx a, sx b, -sy c, -sy d): its columns the axes, its scale the size's
                 * (to the nine decimals SVG is written with). */
                CHECK(close_to(m[0], size * a, 1e-8) && close_to(m[1], size * b, 1e-8) &&
                      close_to(m[2], -size * c, 1e-8) && close_to(m[3], -size * d, 1e-8));
                CHECK(close_to(m[4], (double)f[4] / 4294967296.0, 1e-8) &&
                      close_to(m[5], (double)f[5] / 4294967296.0, 1e-8));
                /* Each effect's axes (LANGUAGE "Text on a path"). */
                CHECK(e == 0 || e == 4 ? n == 17 && close_to(c * c + d * d, 1, 1e-6)
                      : e == 1         ? c == 0 && (d == 1 || d == -1)
                      : e == 2         ? b == 0 && (a == 1 || a == -1)
                                       : a == 1 && b == 0 && c == 0 && d == 1);
                ++turned;
                sheared += n == 19;
            }
            at = t;
        }
        if (turned < 40 || (sheared != 0) != (e == 1 || e == 2))
        {
            fprintf(stderr, "%s: %zu turned draws, %zu sheared\n", name, turned, sheared);
        }
        CHECK(turned >= 40 && (sheared != 0) == (e == 1 || e == 2));
        bytes_free(&svg);
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(source, name, ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", name, &boxes));
        /* Centre (3in, 2.5in), half-axes 2in and 1.5in, in points; a word's centre within a
         * quarter inch of the outline it stands on. */
        near_ellipse near = {216, 180, 144, 108, 18, 0, 0};
        CHECK(each_word(&boxes, near_outline, &near));
        if (near.words < 12 || near.far)
        {
            fprintf(stderr, "%s: %zu words, %zu far from the outline\n", name, near.words,
                    near.far);
        }
        CHECK(near.words >= 12 && !near.far);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
    puts("PASS text on a path: SVG draws in the axes they carry, at their size, for every effect; "
         "the PDF's words read back near their ellipse");
    return true;
}

/* Text on a path in a group (STATUS "Text on a path", T2d): laid out in its frame's coordinates,
 * so its glyphs' draws are those of the same frame directly on the page, to the byte, inside the
 * group's scope, whose transform composes with them once. */
static bool path_text_in_group(void)
{
    static const char *const effects[] = {"rainbow", "skew", "gravity", "rainbow"};
    for (size_t e = 0; e < 4; ++e)
    {
        /* The last turned and scaled, a group's whole transform composed once. */
        const char *transform = e < 3 ? "rotation:30deg" : "rotation:30deg,scale:80%";
        char plain[512], grouped[512];
        CHECK(snprintf(plain, sizeof(plain),
                       "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,along:\\ellipse("
                       "width:3in,height:2in),path-effect:%s){Round the harbour the tide comes in "
                       "and goes out again}\n}\n",
                       effects[e]) > 0);
        CHECK(snprintf(grouped, sizeof(grouped),
                       "\\page(p,width:6in,height:5in){\n\\group(x:0.5in,y:0.25in,%s){"
                       "\\frame(a,x:1in,y:1in,along:\\ellipse(width:3in,height:2in),path-effect:%s)"
                       "{Round the harbour the tide comes in and goes out again}}\n}\n",
                       transform, effects[e]) > 0);
        bytes a = {0}, b = {0}, ua = {0}, ub = {0};
        CHECK(output_of(plain, "path-plain", ".svg", "", &a));
        CHECK(output_of(grouped, "path-grouped", ".svg", "", &b));
        CHECK(svg_uses(&a, &ua) && svg_uses(&b, &ub));
        CHECK(ua.length > 1000 && ua.length == ub.length && !memcmp(ua.data, ub.data, ua.length));
        /* The group's scope, turned, holds them. */
        const unsigned char *scope = find_in(b.data, b.length, "<g data-scope=");
        const unsigned char *first = find_in(b.data, b.length, "<use href=");
        CHECK(scope && first && scope < first &&
              find_in(scope, (size_t)(first - scope),
                      e < 3 ? "transform=\"matrix(0.866025404" : "transform=\"matrix(0.692820323"));
        bytes_free(&a);
        bytes_free(&b);
        bytes_free(&ua);
        bytes_free(&ub);
    }
    /* In an artwork, its use moved as a group moves the same frame: the same draws in the same
     * scope, in the artwork's coordinates. */
    {
        static const char plain[] =
            "\\page(p,width:6in,height:5in){\n\\group(x:0.5in,y:0.25in){\\frame(a,x:0.5in,"
            "y:0.75in,along:\\ellipse(width:3in,height:2in)){Round the harbour the tide comes in "
            "and goes out again}}\n}\n";
        static const char used[] =
            "\\artwork(sign){\\frame(t,x:0.5in,y:0.75in,along:\\ellipse(width:3in,height:2in))"
            "{Round the harbour the tide comes in and goes out again}}\n"
            "\\page(p,width:6in,height:5in){\n\\sign(x:0.5in,y:0.25in)\n}\n";
        bytes a = {0}, b = {0}, ua = {0}, ub = {0};
        CHECK(output_of(plain, "path-plain", ".svg", "", &a));
        CHECK(output_of(used, "path-used", ".svg", "", &b));
        CHECK(svg_uses(&a, &ua) && svg_uses(&b, &ub));
        CHECK(ua.length > 1000 && ua.length == ub.length && !memcmp(ua.data, ub.data, ua.length));
        bytes_free(&a);
        bytes_free(&b);
        bytes_free(&ua);
        bytes_free(&ub);
    }
    puts("PASS text on a path in a group and an artwork: its draws are the same frame's on the "
         "page, to the byte, inside the group's turned scope");
    return true;
}

#define HEBREW_FRAME(alignment, words, y, frame) \
    "\\story(s" y ",through:[" frame "]){\\block(objective:fit-first,align:" alignment "){" words \
    "}}\n"

/* Writing direction comes from the text: a right-to-left paragraph starts at the right, and
 * `start` and `end` are logical. Tinos carries Hebrew. */
static bool writing_direction_evidence(void)
{
    /* Shalom olam: two words, the first read is the one on the right. */
#define SHALOM "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"
#define OLAM "\xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d"
    static const char source[] = HEBREW_FRAME("start", SHALOM " " OLAM, "1", "a")
        HEBREW_FRAME("center", SHALOM " " OLAM, "2", "b")
            HEBREW_FRAME("end", SHALOM " " OLAM, "3", "c")
                HEBREW_FRAME("start", SHALOM " Latin " OLAM, "4", "d") HEBREW_FRAME(
                    "end", "Latin first", "5", "e") "\\page(p,width:6in,height:9in){\n"
                                                    "\\frame(a,x:1in,y:1in,width:4in,height:1in)\n"
                                                    "\\frame(b,x:1in,y:2in,width:4in,height:1in)\n"
                                                    "\\frame(c,x:1in,y:3in,width:4in,height:1in)\n"
                                                    "\\frame(d,x:1in,y:4in,width:4in,height:1in)\n"
                                                    "\\frame(e,x:1in,y:5in,width:4in,height:1in)\n"
                                                    "}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "direction", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    /* poppler reports each right-to-left word with its letters in visual order. */
#define MOLAHS "\xd7\x9d\xd7\x95\xd7\x9c\xd7\xa9"
#define MALO "\xd7\x9d\xd7\x9c\xd7\x95\xd7\xa2"
    bytes boxes = {0};
    CHECK(pdftotext_read("-bbox", "direction", &boxes));
    /* Walk the boxes in stream order, one frame's pair at a time. */
    const unsigned char *at = boxes.data;
    double y_of[3][2];
    for (size_t row = 0; row < 3; ++row)
    {
        word_box left, right;
        bytes rest = {(unsigned char *)at, boxes.length - (size_t)(at - boxes.data)};
        CHECK(word_at(&rest, MALO, &left));
        at = find_in(at, rest.length, MALO) + 1;
        rest = (bytes){(unsigned char *)at, boxes.length - (size_t)(at - boxes.data)};
        CHECK(word_at(&rest, MOLAHS, &right));
        at = find_in(at, rest.length, MOLAHS) + 1;
        /* The word read first is on the right, on one line. */
        CHECK(left.right < right.left && close_to(left.top, right.top, 0.01));
        y_of[row][0] = left.left;
        y_of[row][1] = right.right;
    }
    /* Start is the right edge (360pt), end the left edge (72pt), center is centered. */
    CHECK(close_to(y_of[0][1], 360, 0.01));
    CHECK(close_to(y_of[2][0], 72, 0.01));
    CHECK(close_to((y_of[1][0] + y_of[1][1]) / 2, 216, 0.01));
    /* A left-to-right paragraph's end is the right edge: the same word means the opposite side. */
    word_box first;
    CHECK(word_at(&boxes, "first", &first));
    CHECK(close_to(first.right, 360, 0.01));
    bytes_free(&boxes);
    /* What it reads as: first-read word first, and the embedded Latin between its neighbours. */
    bytes text = {0};
    CHECK(pdftotext_read("", "direction", &text));
    CHECK(count(&text, SHALOM " " OLAM) == 3);
    CHECK(count(&text, SHALOM) == 4 && count(&text, "Latin") == 2);
    bytes_free(&text);
#undef SHALOM
#undef OLAM
#undef MOLAHS
#undef MALO
    puts("PASS writing direction: start and end are logical, center is symmetric, reads in order");
    return true;
}

/* Every glyph an SVG draws, in drawing order: its line on its page and its exact x. */
static size_t svg_glyphs(const bytes *svg, unsigned long long *line, long long *x, size_t cap)
{
    size_t n = 0;
    const unsigned char *at = svg->data;
    for (;;)
    {
        const size_t left = svg->length - (size_t)(at - svg->data);
        const unsigned char *draw = find_in(at, left, "data-draw=\"3 ");
        if (!draw || n == cap)
        {
            return n;
        }
        unsigned long long face, glyph;
        if (sscanf((const char *)draw + 13, "%llu %llu %llu %lld", &line[n], &face, &glyph,
                   &x[n]) != 4)
        {
            return 0;
        }
        ++n;
        at = draw + 13;
    }
}

/* Fixed letter spacing (LANGUAGE_12 §6): each glyph moves by the spacing of the letters before it,
 * one rounded amount of 0.25em of 12pt each and none after a line's last letter, so a centred line
 * moves by half of three, a justified line's last letter still meets the frame's edge, a word reads
 * three amounts wider in the PDF, and a narrow paragraph takes more lines. */
static bool tracking_evidence(void)
{
#define TRACKING_PAGE "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:%s,height:4in)}\n"
    static const char *const align[] = {"start", "center"};
    const long long amount = 178956971; /* round(round(2^32 / 6) / 4) */
    for (size_t a = 0; a < 2; ++a)
    {
        long long x[2][8];
        unsigned long long line[8];
        for (size_t tracked = 0; tracked < 2; ++tracked)
        {
            char source[512];
            snprintf(source, sizeof(source),
                     "\\story(s,through:[f]){\\block(align:%s){%sHHHH%s}}\n" TRACKING_PAGE,
                     align[a], tracked ? "\\format(tracking:0.25em){" : "", tracked ? "}" : "",
                     "4in");
            bytes svg = {0};
            CHECK(output_of(source, "tracking", ".svg", "", &svg));
            CHECK(svg_glyphs(&svg, line, x[tracked], 8) == 4);
            bytes_free(&svg);
        }
        for (size_t k = 0; k < 4; ++k)
        {
            const long long moved = x[1][k] - x[0][k];
            const long long expected =
                a ? (long long)k * amount - (3 * amount + 1) / 2 : (long long)k * amount;
            if (moved - expected > 1 || expected - moved > 1)
            {
                fprintf(stderr, "tracking %s glyph %zu moved %lld, not %lld\n", align[a], k, moved,
                        expected);
                return false;
            }
            CHECK(a || moved == expected);
        }
    }
    /* A narrow paragraph's lines: more with tracking, as many or fewer with negative tracking. */
    static const char words[] = "The pilots read the channel from the colour of the water before "
                                "the tide turns, and the harbour master writes down what they saw.";
    static const char *const amounts[] = {"0em", "0.1em", "-0.05em"};
    size_t lines[3];
    for (size_t i = 0; i < 3; ++i)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "\\story(s,through:[f]){\\block(align:start){\\format(tracking:%s){%s}}}"
                 "\n" TRACKING_PAGE,
                 amounts[i], words, "2in");
        bytes svg = {0};
        CHECK(output_of(source, "tracking-lines", ".svg", "", &svg));
        static unsigned long long at[512];
        static long long xs[512];
        const size_t n = svg_glyphs(&svg, at, xs, 512);
        CHECK(n > 50);
        lines[i] = 0;
        for (size_t g = 0; g < n; ++g)
        {
            lines[i] = at[g] + 1 > lines[i] ? (size_t)at[g] + 1 : lines[i];
        }
        bytes_free(&svg);
    }
    if (!(lines[1] > lines[0] && lines[2] <= lines[0]))
    {
        fprintf(stderr, "tracking lines %zu %zu %zu\n", lines[0], lines[1], lines[2]);
        return false;
    }
    /* The PDF: the word three amounts wider, and a justified tracked line flush with the frame. */
    bytes pdf = {0};
    static const char *const pdfs[] = {"tracking-plain", "tracking-wide", "tracking-justified"};
    for (size_t i = 0; i < 3; ++i)
    {
        char source[1024];
        snprintf(source, sizeof(source),
                 "\\story(s,through:[f]){\\block(align:%s){%s%s%s}}\n" TRACKING_PAGE,
                 i == 2 ? "justify,word-spacing:(max:200%)" : "start",
                 i == 2 ? "\\format(tracking:0.05em){"
                 : i    ? "\\format(tracking:0.25em){"
                        : "",
                 i == 2 ? "Wide sea and grey sky: the boats go out at dawn and come in at dusk, "
                          "and all of us on the quay can see the nets as they lift."
                        : "HHHH",
                 i ? "}" : "", "3in");
        CHECK(output_of(source, pdfs[i], ".pdf", "", &pdf));
        bytes_free(&pdf);
    }
#undef TRACKING_PAGE
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    bytes a = {0}, b = {0};
    word_box plain, wide, first, last;
    CHECK(pdftotext_read("-bbox", pdfs[0], &a) && pdftotext_read("-bbox", pdfs[1], &b));
    CHECK(word_at(&a, "HHHH", &plain) && word_at(&b, "HHHH", &wide));
    CHECK(close_to(plain.left, 72, 0.01) && close_to(wide.left, 72, 0.01));
    CHECK(close_to((wide.right - wide.left) - (plain.right - plain.left), 9, 0.01));
    bytes_free(&a);
    bytes_free(&b);
    CHECK(pdftotext_read("-bbox", pdfs[2], &a));
    CHECK(word_at(&a, "Wide", &first));
    CHECK(close_to(first.left, 72, 0.01));
    /* The first line's last word ends at the frame's right edge, 288pt: its last letter takes no
     * spacing. */
    last.right = 0;
    for (const unsigned char *at = a.data;
         (at = find_in(at, a.length - (size_t)(at - a.data), "<word ")) != NULL; at += 6)
    {
        word_box w;
        CHECK(sscanf((const char *)at, "<word xMin=\"%lf\" yMin=\"%lf\" xMax=\"%lf\" yMax=\"%lf\"",
                     &w.left, &w.top, &w.right, &w.bottom) == 4);
        if (w.top - first.top < 0.5 && first.top - w.top < 0.5 && w.right > last.right)
        {
            last = w;
        }
    }
    CHECK(close_to(last.right, 288, 0.01));
    bytes_free(&a);
    /* Tabs: a start stop's text stands at the stop after tracked text (the pen counts its
     * spacing), and tracked text before an end stop ends at the stop (its last letter takes
     * none). The frame starts at 72pt: the stops are at 144pt and 216pt. */
    static const char tabbed[] =
        "\\style(row,tab-stops:[1in,(at:2in,align:end)])\n"
        "\\story(s,through:[f]){\\block(row){\\format(tracking:0.2em){Name}\\tab "
        "Value\\tab \\format(tracking:0.2em){12.50}}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:3in,height:4in)}\n";
    CHECK(output_of(tabbed, "tracking-tabs", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(pdftotext_read("-bbox", "tracking-tabs", &a));
    word_box value, price;
    CHECK(word_at(&a, "Value", &value) && word_at(&a, "12.50", &price));
    CHECK(close_to(value.left, 144, 0.01) && close_to(price.right, 216, 0.01));
    bytes_free(&a);
    puts("PASS tracking: glyphs move by each letter's spacing, none after a line's last; centred, "
         "wider in the PDF, more lines");
    return true;
}
#endif
