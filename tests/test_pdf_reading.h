/* What a stranger's PDF reader finds in composed output, included by the composition output test.
 * Everything here comes from running poppler's tools over the shipped `litryn compile` and from
 * the reader above, never from the emitter. Each check says so and is skipped when its tool is
 * absent. */
#ifndef LITRYN_TEST_PDF_READING_H
#define LITRYN_TEST_PDF_READING_H

/* The first group scope at or after `from` that writes a transform, and its matrix. A scope may
 * name its figure or object in text (`data-figure`, `data-object`, `data-free`) before it. */
static const unsigned char *scope_matrix(const unsigned char *from, const unsigned char *end,
                                         double m[6])
{
    static const char open[] = "<g data-scope=\"1\"";
    for (const unsigned char *at = from; at && at < end;)
    {
        at = find_in(at, (size_t)(end - at), open);
        const unsigned char *close = at ? memchr(at, '>', (size_t)(end - at)) : NULL;
        const unsigned char *matrix =
            close ? find_in(at, (size_t)(close - at), " transform=\"matrix(") : NULL;
        if (matrix && sscanf((const char *)matrix, " transform=\"matrix(%lf %lf %lf %lf %lf %lf)\"",
                             &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6)
        {
            return at;
        }
        at = at ? at + 1 : NULL;
    }
    return NULL;
}

static bool tool_available(const char *name, const char *probe)
{
    char command[256];
    snprintf(command, sizeof(command), "%s > /dev/null 2>&1", probe);
    if (run(command) == 0)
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
    if (!read_file(path, out))
    {
        return false;
    }
    /* Lines as LF alone: a Windows program prints CRLF. */
    size_t kept = 0;
    for (size_t k = 0; k < out->length; ++k)
    {
        if (out->data[k] != '\r' || k + 1 == out->length || out->data[k + 1] != '\n')
        {
            out->data[kept++] = out->data[k];
        }
    }
    out->length = kept;
    out->data[kept] = 0;
    return true;
}

static bool pdftotext_read(const char *flags, const char *name, bytes *out)
{
    char command[2048], path[1024];
    snprintf(path, sizeof(path), "%s/%s.txt", work, name);
    /* Lines end in LF on every system (Poppler's default on Windows is CRLF). */
    snprintf(command, sizeof(command), "pdftotext -eol unix %s '%s/%s.pdf' '%s'", flags, work, name,
             path);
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
    "\\style(basic, align:start)\n\\document(style: basic, " \
    "reading-order:[" first ", " second "])\n" \
    "\\story(lead,through:[over]){Alpha office find effect.}\n" \
    "\\story(after,through:[under]){Beta painted underneath.}\n" \
    "\\page(p,width:6in,height:9in){\n" \
    "\\frame(under,x:1in,y:4in,width:4in,height:1in)\n" \
    "\\frame(over,x:1in,y:1in,width:4in,height:1in)\n" \
    "}\n"

/* The stream's order is reading order, chosen by the document; paint keeps the tree's. */
/* OpenType properties (LANGUAGE §6) shape through the face's features: Source Serif's ffi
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

/* One drawn glyph of an SVG proof (text_svg's data-draw): its glyph, origin, materialized
 * size and exact size, and its cluster's logical start. */
typedef struct drawn_glyph
{
    unsigned long long glyph, logical, size_numerator, size_denominator;
    long long inline_at, block, materialized;
} drawn_glyph;

/* The glyphs of an SVG proof, in drawing order; SIZE_MAX when none could be read. */
static size_t drawn_glyphs(const bytes *svg, drawn_glyph *out, size_t capacity)
{
    size_t count = 0;
    for (const unsigned char *at = svg->data;
         (at = find_in(at, svg->length - (size_t)(at - svg->data), "data-draw=\"3 ")) != NULL; ++at)
    {
        unsigned long long line, face, upem, sn, sd, cluster, length;
        drawn_glyph g;
        if (count == capacity ||
            sscanf((const char *)at + 12,
                   "%llu %llu %llu %lld %lld %lld %llu %llu %llu %llu %llu %llu %llu %llu", &line,
                   &face, &g.glyph, &g.inline_at, &g.block, &g.materialized, &g.size_numerator,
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

/* Inline maths (LANGUAGE §12) as drawn, exactly: set in STIX Two Math (face 5, after Tinos's
 * four), the x in math italic at 12pt on the baseline, the 2 at the face's script size, 70%:
 * 8.4pt, 7/60 inch, raised by SuperscriptShiftUp (360 units) after x's advance and italic
 * correction (569 units), each place materialized once. Without --math-font the build's own face
 * sets it; an unknown name inside it is a problem at its bytes (3150), the maths standing in as its
 * bytes. */
/* The inline maths `notation`, alone in a line in STIX Two Math at 12pt, as SVG: the glyph id and
 * inline position (1/2^32 inch) of its drawn glyphs after the first space's, in order. */
static size_t maths_drawn(const char *notation, const char *name, long long glyph[4],
                          long long inline_at[4])
{
    char extra[1200], source[256];
    snprintf(
        extra, sizeof(extra),
        "--format svg --math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'",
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

/* Inline maths in a prose script (LANGUAGE §12), exactly: set at the script's size, 7/12 of
 * 12pt, on its baseline 4pt up or 2pt down, as the script's synthesized text is; a fraction's rule
 * moves and thins with it. Tinos at 12pt, STIX Two Math face 5. Logical bytes: x 0, the script's
 * maths 1, space 4, the maths 5, space 8, y 9, the subscript's fraction 10, space 13, fraction 14.
 */
static bool math_script_evidence(void)
{
    enum
    {
        CAP = 64
    };

    char extra[1200];
    snprintf(
        extra, sizeof(extra),
        "--format svg --math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'",
        root);
    bytes svg = {0};
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){x^{\\(x\\)} \\(x\\) "
                    "y_{\\(\\frac{a}{b}\\)} \\(\\frac{a}{b}\\)}\n",
                    "maths-in-scripts", ".svg", extra, &svg));
    drawn_glyph g[CAP];
    const size_t n = drawn_glyphs(&svg, g, CAP);
    CHECK(n != SIZE_MAX);
    const drawn_glyph *base = drawn_at(g, n, 0), *raised = NULL, *plain = NULL;
    for (size_t i = 0; i < n; ++i)
    {
        raised = g[i].logical == 1 && g[i].glyph == 3354 ? &g[i] : raised;
        plain = g[i].logical == 5 && g[i].glyph == 3354 ? &g[i] : plain;
    }
    CHECK(base && raised && plain);
    const long long inch = 4294967296LL;
    CHECK(raised->size_numerator == 7 && raised->size_denominator == 72 &&
          plain->size_numerator == 1 && plain->size_denominator == 6);
    CHECK(plain->block == base->block && base->block - raised->block == (4 * inch + 36) / 72);
    /* The two fractions' rules: the subscript's 7/12 as thick and as far from its baseline, which
     * stands 2pt below the line's. */
    long long rule[2][4];
    const unsigned char *at = svg.data;
    for (size_t k = 0; k < 2; ++k)
    {
        at = find_in(at, svg.length - (size_t)(at - svg.data), "data-rule=\"1 0 5 ");
        CHECK(at && sscanf((const char *)at + 17, "%lld %lld %lld %lld", &rule[k][0], &rule[k][1],
                           &rule[k][2], &rule[k][3]) == 4);
        ++at;
    }
    bytes_free(&svg);
    const long long thick[2] = {rule[0][3] - rule[0][1], rule[1][3] - rule[1][1]};
    const long long below = (2 * inch + 36) / 72;
    CHECK(close_to((double)thick[0], (double)thick[1] * 7 / 12, 2));
    CHECK(close_to((double)(rule[0][1] + rule[0][3]) / 2 - (double)(base->block + below),
                   ((double)(rule[1][1] + rule[1][3]) / 2 - (double)base->block) * 7 / 12, 2));
    return true;
}

/* Inline maths of any length is set: 800 equal terms, several times the extent of a part that
 * cannot break, each line's glyphs where the second line's stand, and the last term's rule with its
 * fraction. */
static bool math_long_evidence(void)
{
    enum
    {
        TERMS = 800,
        CAP = 4 * TERMS
    };

    static char source[4 * TERMS + 256];
    static drawn_glyph g[CAP];
    char extra[1200];
    snprintf(
        extra, sizeof(extra),
        "--format svg --math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'",
        root);
    size_t length =
        (size_t)snprintf(source, sizeof(source), "\\paginate(t, width: 6in, height: 30in){Set \\(");
    for (int t = 0; t < TERMS; ++t)
    {
        length += (size_t)snprintf(source + length, sizeof(source) - length, "x + ");
    }
    snprintf(source + length, sizeof(source) - length, "\\frac{a}{b}\\)}\n");
    bytes svg = {0};
    CHECK(output_of(source, "maths-long", ".svg", extra, &svg));
    const size_t n = drawn_glyphs(&svg, g, CAP);
    CHECK(n != SIZE_MAX);
    size_t second = 0, lines = 1, equal = 0;
    while (second < n && g[second].block == g[0].block)
    {
        ++second;
    }
    for (size_t i = second, start = second; i < n; ++i)
    {
        if (g[i].block > g[start].block && g[i].logical > g[start].logical + 3)
        {
            start = i;
            ++lines;
        }
        const size_t k = second + (i - start);
        if (g[i].glyph == g[k].glyph && g[i].block == g[start].block)
        {
            CHECK(close_to((double)g[i].inline_at, (double)g[k].inline_at, 2));
            ++equal;
        }
    }
    CHECK(lines > 20 && equal > 2 * (TERMS - 60));
    const unsigned char *rule = find_in(svg.data, svg.length, "data-rule=\"");
    long long from = 0, to = 0, top = 0, bottom = 0;
    CHECK(rule && sscanf((const char *)rule + 11, "%*s %*s %*s %lld %lld %lld %lld", &from, &top,
                         &to, &bottom) == 4);
    bytes_free(&svg);
    const drawn_glyph *under = &g[n - 1], *over = &g[n - 2];
    CHECK(from <= over->inline_at && over->inline_at < to && from <= under->inline_at &&
          under->inline_at < to && over->block < top && bottom < under->block);
    return true;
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
    snprintf(
        extra, sizeof(extra),
        "--format svg --math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'",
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
    /* A radical's bar is drawn whole, from where its sign ends and what it covers begins. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){Set \\(\\sqrt{x}\\) here.}\n",
                    "maths-radical", ".svg", extra, &svg));
    long long bar = 0;
    at = find_in(svg.data, svg.length, "data-rule=\"1 0 5 ");
    CHECK(at && sscanf((const char *)at + strlen("data-rule=\"1 0 5 "), "%lld", &bar) == 1);
    at = find_in(svg.data, svg.length, "data-draw=\"3 0 5 3354 ");
    CHECK(at && sscanf((const char *)at + 22, "%lld", &x_inline) == 1 && x_inline == bar);
    bytes_free(&svg);

    /* No --math-font: the build's own maths face, the same bytes as the one given. A maths face
     * that cannot be read refuses the run (exit 5). An unknown name: at its bytes (3150). */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n",
                     "maths-own-face", ".pdf", "") == 0);
    {
        char given[1200];
        snprintf(given, sizeof(given),
                 "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
        CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n",
                         "maths-given-face", ".pdf", given) == 0);
    }
    char path[1024];
    bytes message = {0}, own = {0};
    snprintf(path, sizeof(path), "%s/maths-own-face.pdf", work);
    CHECK(read_file(path, &own));
    snprintf(path, sizeof(path), "%s/maths-given-face.pdf", work);
    CHECK(read_file(path, &message));
    CHECK(own.length == message.length && !memcmp(own.data, message.data, own.length));
    bytes_free(&own);
    bytes_free(&message);
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n",
                     "maths-no-face", ".pdf", "--math-font no-such-face.otf") == 5);
    snprintf(path, sizeof(path), "%s/maths-no-face.err", work);
    CHECK(
        read_file(path, &message) &&
        strstr((const char *)message.data, "missing font: the maths face needs no-such-face.otf"));
    bytes_free(&message);
    /* A part that cannot break, past its extent: refused at the maths (3203). */
    char wide[1100];
    size_t length =
        (size_t)snprintf(wide, sizeof(wide), "\\paginate(t, width: 4in, height: 8in){Set \\(");
    memset(wide + length, 'x', 1000);
    snprintf(wide + length + 1000, sizeof(wide) - length - 1000, "\\) here.}\n");
    CHECK(compile_as(wide, "maths-wide", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-wide.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data,
                 "maths-wide.litryn:1:43: this maths has a part too large to place"));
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
    /* Maths that does not read stands in as its bytes, the rest composed: with problems allowed
     * the page is written, the problem a warning naming the close name. */
    char allowed[1300];
    snprintf(allowed, sizeof(allowed), "%s --allow-problems", extra);
    CHECK(
        compile_as("\\paginate(t, width: 4in, height: 3in){Area \\(\\pi r^2 + \\sqr{x}\\) here.}\n",
                   "maths-stand-in", ".pdf", allowed) == 0);
    snprintf(path, sizeof(path), "%s/maths-stand-in.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data,
                 "maths-stand-in.litryn:1:56: warning: maths has no name like this") &&
          strstr((const char *)message.data, "; did you mean `\\sqrt`?"));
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
    /* A wrong name inside an equation is a problem at its bytes, as is inline maths after it. */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){A\n\\equation{x &= \\foo}\n"
                     "b \\(a & b\\).}\n",
                     "maths-equation-name", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-equation-name.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data, "maths-equation-name.litryn:2:16: maths has no name"));
    bytes_free(&message);
    return true;
}

/* `math-font` (LANGUAGE §6): maths set in a declared family's face, here STIX Two Math
 * declared as "House Math" beside one Tinos face, with no --math-font: its x is that face's glyph
 * 3354 (face 2, after Tinos); a `\\format` sets it for its text; a declared family named STIX Two
 * Math is the one used; a family whose face has no MATH table, and one neither declared nor the
 * release's, are refused at the maths (3154). */
static bool math_font_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra), "--format svg --library-root '%s/dependencies/fonts'", root);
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
             "%s --math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", extra,
             root);
    CHECK(output_of("\\font(\"Tinos\", file: \"tinos/Tinos-Regular.ttf\")\n"
                    "\\font(\"STIX Two Math\", file: \"stix-two-math/STIXTwoMath-Regular.otf\")\n"
                    "\\style(plain, font-family: \"Tinos\")\n\\document(style: plain)\n"
                    "\\paginate(t, width: 4in, height: 3in){Set \\(x^2\\) here.}\n",
                    "math-font-named-release", ".svg", both, &svg));
    CHECK(find_in(svg.data, svg.length, "data-draw=\"3 0 2 3354 ") != NULL);
    bytes_free(&svg);
    /* Tinos has no MATH table; "Missing" is neither declared nor the release's: each refused at
     * the maths. */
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
        snprintf(want, sizeof(want), "%s.litryn:5:43: math-font names a family with an OpenType",
                 refused[i][1]);
        CHECK(read_file(path, &message) && strstr((const char *)message.data, want));
        bytes_free(&message);
    }
#undef HOUSE_MATH
    puts("PASS math-font: maths in a declared face with a MATH table, refused at the maths where "
         "the family has none or is not declared");
    return true;
}

/* Prose scripts (LANGUAGE §12) as drawn, exactly. Tinos has no superior or inferior glyphs:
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
    /* A script in a script, synthesized from the one holding it: 7/12 of 7pt, 49/864 inch, its
     * baseline 1/3 of 7pt over the outer's (6 1/3 pt up), a subscript there 1/6 of 7pt under it
     * (2 5/6 pt up), each place materialized once. a 0, b 1, c 2, space 3, e 4, x 5, i 6. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){a^{b^{c}} e^{x_{i}}}\n",
                    "scripts-nested", ".svg", "", &svg));
    n = drawn_glyphs(&svg, g, CAP);
    bytes_free(&svg);
    CHECK(n != SIZE_MAX);
    const drawn_glyph *a = drawn_at(g, n, 0), *b = drawn_at(g, n, 1), *c = drawn_at(g, n, 2),
                      *x = drawn_at(g, n, 5), *i = drawn_at(g, n, 6);
    CHECK(a && b && c && x && i);
    CHECK(b->size_numerator == 7 && b->size_denominator == 72 && c->size_numerator == 49 &&
          c->size_denominator == 864 && i->size_denominator == 864 &&
          c->materialized == (49 * inch + 432) / 864);
    CHECK(a->block - b->block == (4 * inch + 36) / 72 && x->block == b->block);
    CHECK(a->block - c->block == (19 * inch + 108) / 216); /* 6 1/3 pt. */
    CHECK(a->block - i->block == (17 * inch + 216) / 432); /* 2 5/6 pt. */
    /* Source Serif's superiors are not taken by a script holding another, nor in it. */
    snprintf(source, sizeof(source), serif, "x^{s^{t}} x^{s}");
    CHECK(output_of(source, "scripts-serif-nested", ".svg", svg_extra, &svg));
    n = drawn_glyphs(&svg, g, CAP);
    bytes_free(&svg);
    CHECK(n != SIZE_MAX);
    const drawn_glyph *outer = drawn_at(g, n, 1), *inner = drawn_at(g, n, 2),
                      *alone = drawn_at(g, n, 5);
    CHECK(outer && inner && alone && outer->size_denominator == 72 &&
          inner->size_denominator == 864 && alone->size_denominator == 6 &&
          outer->glyph != alone->glyph);
    /* Depth is bounded by exact arithmetic alone: 17 levels in 12pt text are set, and a script in
     * the 17th, which no exact size has, is a problem where its text starts (3201), standing at
     * the 17th's size and place. */
    char deep[256] = "\\paginate(t, width: 4in, height: 3in){a";
    for (int level = 0; level < 17; ++level)
    {
        strcat(deep, level % 2 ? "^{x" : "_{y");
    }
    const size_t innermost = strlen(deep);
    for (int level = 0; level <= 17; ++level)
    {
        strcat(deep, "}");
    }
    strcat(deep, "\n");
    CHECK(compile_as(deep, "scripts-deep", ".pdf", "") == 0);
    memmove(deep + innermost + 4, deep + innermost, strlen(deep + innermost) + 1);
    memcpy(deep + innermost, "^{z}", 4);
    CHECK(compile_as(deep, "scripts-too-deep", ".pdf", "") == 3);
    bytes message = {0};
    char path[1024], expected[160];
    snprintf(path, sizeof(path), "%s/scripts-too-deep.err", work);
    snprintf(expected, sizeof(expected),
             "scripts-too-deep.litryn:1:%zu: this script is nested too deep to be sized exactly",
             innermost + 3);
    CHECK(read_file(path, &message) && strstr((const char *)message.data, expected));
    bytes_free(&message);
    CHECK(compile_as(deep, "scripts-too-deep", ".pdf", "--allow-problems") == 0);
    puts("PASS prose scripts: synthesized and OpenType glyphs exactly, plain text for search; a "
         "script too deep to size stands in at its text");
    return true;
}

/* `features` (LANGUAGE §6) reaches shaping on every route: Source Serif's `zero` draws its
 * slashed zero where listed and its plain zero where a nearer list turns it off; `aalt`, its
 * alternates for letters, is kept on both sides of a hyphenated break (the line reshapers) and in
 * the PDF, compiled twice to the same bytes. */
static bool features_evidence(void)
{
    enum
    {
        ZEROS = 8
    };

    char source[1024], extra[1200];
    snprintf(extra, sizeof(extra), "--format svg --library-root '%s/tests/fonts/source-serif'",
             root);
    snprintf(source, sizeof(source),
             "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
             "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt)\n"
             "\\document(style: basic)\n\\style(slashed, features: [\"zero\"])\n"
             "\\paginate(t, width: 4in, height: 3in){0 \\format(slashed){0 "
             "\\format(features: [\"-zero\"]){0} \\format(features: []){0}}}\n");
    bytes svg = {0};
    CHECK(output_of(source, "features-zero", ".svg", extra, &svg));
    drawn_glyph g[ZEROS];
    CHECK(drawn_glyphs(&svg, g, ZEROS) == 7);
    bytes_free(&svg);
    /* 0 space 0 space 0 space 0: the slashed one second, the rest plain. */
    CHECK(g[0].glyph == g[4].glyph && g[0].glyph == g[6].glyph && g[0].glyph != g[2].glyph);
    bytes wide = {0}, narrow = {0};
    static const char *const measures[2] = {"5in", "1.6in"};
    for (size_t i = 0; i < 2; ++i)
    {
        char name[32];
        snprintf(source, sizeof(source),
                 "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
                 "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt, "
                 "hyphenate: true)\n\\document(style: basic)\n"
                 "\\paginate(t, width: %s, height: 3in, margin: 0.1in){\\format(features: "
                 "[\"aalt\"]){uncharacteristically}}\n",
                 measures[i]);
        snprintf(name, sizeof(name), "features-measure-%zu", i);
        CHECK(output_of(source, name, ".svg", extra, i ? &narrow : &wide));
    }
    bytes plain = {0};
    CHECK(output_of("\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
                    "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt)\n"
                    "\\document(style: basic)\n"
                    "\\paginate(t, width: 5in, height: 3in, margin: 0.1in){uncharacteristically}\n",
                    "features-measure-plain", ".svg", extra, &plain));
    /* Each setting's outlines: every alternate the wide one draws is drawn by the narrow one, which
     * adds its hyphen alone; the plain word draws other outlines. */
    size_t only_narrow = 0, only_wide = 0, only_plain = 0;
    for (size_t pass = 0; pass < 3; ++pass)
    {
        const bytes *from = pass == 0 ? &wide : pass == 1 ? &narrow : &plain;
        const bytes *in = pass == 1 ? &wide : &narrow;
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
                ++*(pass == 0 ? &only_wide : pass == 1 ? &only_narrow : &only_plain);
            }
        }
    }
    CHECK(only_wide == 0 && only_narrow == 1 && only_plain > 0);
    bytes_free(&wide);
    bytes_free(&narrow);
    bytes_free(&plain);
    /* The PDF draws them too, the same bytes twice. */
    bytes first = {0}, second = {0};
    snprintf(extra, sizeof(extra), "--library-root '%s/tests/fonts/source-serif'", root);
    snprintf(source, sizeof(source),
             "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
             "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt)\n"
             "\\document(style: basic)\n"
             "\\paginate(t, width: 4in, height: 3in){10 \\format(features: [\"zero\"]){10}}\n");
    CHECK(output_of(source, "features-first", ".pdf", extra, &first));
    CHECK(output_of(source, "features-second", ".pdf", extra, &second));
    CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
    bytes_free(&first);
    bytes_free(&second);
    return true;
}

/* The first line of an SVG proof: each drawn glyph's ID and x (the use's transform), in order. */
static size_t first_line(const bytes *svg, unsigned long long *glyphs, double *x, size_t capacity)
{
    size_t count = 0;
    double line_y = 0;
    for (const unsigned char *at = svg->data;
         (at = find_in(at, svg->length - (size_t)(at - svg->data), "<use href=\"#g")) != NULL; ++at)
    {
        unsigned a, b, c;
        unsigned long long glyph;
        double sx, sy, gx, gy;
        const unsigned char *draw =
            find_in(at, svg->length - (size_t)(at - svg->data), "data-draw=\"");
        const unsigned char *matrix =
            find_in(at, svg->length - (size_t)(at - svg->data), "matrix(");
        if (!draw || !matrix ||
            sscanf((const char *)draw + 11, "%u %u %u %llu", &a, &b, &c, &glyph) != 4 ||
            sscanf((const char *)matrix + 7, "%lf 0 0 %lf %lf %lf", &sx, &sy, &gx, &gy) != 4)
            return SIZE_MAX;
        if (count == 0)
            line_y = gy;
        if (gy != line_y || count == capacity)
            break;
        glyphs[count] = glyph;
        x[count++] = gx;
    }
    return count;
}

/* `kerning: optical` (LANGUAGE §6): the same glyphs as `metrics` and `none`, placed otherwise;
 * the PDF the same bytes twice. The adapter's test holds the exact advances against the slow
 * reference. */
static bool optical_kerning_evidence(void)
{
    enum
    {
        GLYPHS = 24
    };

    char extra[1200];
    snprintf(extra, sizeof(extra), "--format svg --library-root '%s/tests/fonts/source-serif'",
             root);
    static const char *const kernings[3] = {"optical", "metrics", "none"};
    bytes svg[3] = {{0}};
    drawn_glyph g[3][GLYPHS];
    for (size_t i = 0; i < 3; ++i)
    {
        char source[1024], name[32];
        snprintf(source, sizeof(source),
                 "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
                 "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt, kerning: %s)\n"
                 "\\document(style: basic)\n"
                 "\\paginate(t, width: 4in, height: 3in){AVATAR To Wave}\n",
                 kernings[i]);
        snprintf(name, sizeof(name), "optical-%s", kernings[i]);
        CHECK(output_of(source, name, ".svg", extra, &svg[i]));
        CHECK(drawn_glyphs(&svg[i], g[i], GLYPHS) == 14);
    }
    for (size_t k = 0; k < 14; ++k)
        CHECK(g[0][k].glyph == g[1][k].glyph && g[0][k].glyph == g[2][k].glyph);
    CHECK(svg[0].length != svg[1].length || memcmp(svg[0].data, svg[1].data, svg[0].length));
    CHECK(svg[0].length != svg[2].length || memcmp(svg[0].data, svg[2].data, svg[0].length));
    for (size_t i = 0; i < 3; ++i)
        bytes_free(&svg[i]);
    /* A line ending inside a moved pair reshapes its halves apart: before the hyphen the last
     * letter has its advance without the next letter's move, as with `none` (the hyphen moves no
     * pair), while the line's other pairs moved. */
    unsigned long long ids[2][32];
    double xs[2][32];
    size_t lengths[2];
    for (size_t i = 0; i < 2; ++i)
    {
        char source[1024], name[32];
        snprintf(source, sizeof(source),
                 "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
                 "\\style(basic, font-family: \"Source Serif 4\", font-size: 14pt, kerning: %s, "
                 "hyphenate: true)\n\\document(style: basic)\n"
                 "\\paginate(t, width: 1.2in, height: 3in, margin: 0.1in){uncharacteristically}\n",
                 i ? "none" : "optical");
        snprintf(name, sizeof(name), "optical-break-%zu", i);
        bytes out = {0};
        CHECK(output_of(source, name, ".svg", extra, &out));
        lengths[i] = first_line(&out, ids[i], xs[i], 32);
        bytes_free(&out);
    }
    const size_t n = lengths[0];
    CHECK(n >= 4 && n < 32 && n == lengths[1] && !memcmp(ids[0], ids[1], n * sizeof(**ids)));
    const double gap = (xs[0][n - 1] - xs[0][n - 2]) - (xs[1][n - 1] - xs[1][n - 2]);
    CHECK(gap < 2e-9 && gap > -2e-9); /* the proof prints nine decimals */
    CHECK(xs[0][n - 2] != xs[1][n - 2]);
    bytes first = {0}, second = {0};
    snprintf(extra, sizeof(extra), "--library-root '%s/tests/fonts/source-serif'", root);
    static const char pdf[] =
        "\\font(\"Source Serif 4\", file: \"SourceSerif4-Regular.otf\")\n"
        "\\style(basic, font-family: \"Source Serif 4\", font-size: 10pt, kerning: optical, "
        "hyphenate: true)\n\\document(style: basic)\n"
        "\\paginate(t, width: 1.6in, height: 3in, margin: 0.1in){AVATAR To Wave: an "
        "uncharacteristically "
        "overvalued voyage.}\n";
    CHECK(output_of(pdf, "optical-first", ".pdf", extra, &first));
    CHECK(output_of(pdf, "optical-second", ".pdf", extra, &second));
    CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
    bytes_free(&first);
    bytes_free(&second);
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

    /* Tinos has no small capitals: they are synthesized, each lowercase letter its capital at 7/10
     * of the size, capitals and other characters as written; `caps: all` sets every letter as its
     * capital at its own size. "Caps CAPS": C 0, a 1, p 2, s 3, space 4, C 5, A 6, P 7, S 8. */
    enum
    {
        CAPS = 40
    };

    drawn_glyph g[CAPS];
    bytes svg = {0};
    static const char *const forms[] = {"small", "all", "all-small"};
    for (size_t f = 0; f < 3; ++f)
    {
        char source[256], name[32];
        snprintf(source, sizeof(source),
                 "\\paginate(t, width: 4in, height: 3in){\\format(caps: %s){Caps} CAPS}\n",
                 forms[f]);
        snprintf(name, sizeof(name), "caps-synthesized-%zu", f);
        CHECK(output_of(source, name, ".svg", "", &svg));
        const size_t n = drawn_glyphs(&svg, g, CAPS);
        bytes_free(&svg);
        CHECK(n != SIZE_MAX);
        const drawn_glyph *c = drawn_at(g, n, 0), *a = drawn_at(g, n, 1), *s = drawn_at(g, n, 3),
                          *big_a = drawn_at(g, n, 6), *big_s = drawn_at(g, n, 8);
        CHECK(c && a && s && big_a && big_s);
        CHECK(a->glyph == big_a->glyph && s->glyph == big_s->glyph && a->block == big_a->block);
        CHECK(big_a->size_numerator == 1 && big_a->size_denominator == 6);
        if (f == 1)
        {
            CHECK(a->size_numerator == 1 && a->size_denominator == 6 && c->size_denominator == 6);
        }
        else
        {
            /* all-small synthesizes the capital C too (Tinos has no `c2sc`). */
            CHECK(a->size_numerator == 7 && a->size_denominator == 60 &&
                  c->size_denominator == (f == 2 ? 60 : 6));
        }
    }
    /* An em baseline shift is the text's own em: synthesized letters stand with their capital. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){\\format(caps: small, baseline-shift: "
                    "0.2em){Caps} CAPS}\n",
                    "caps-shifted", ".svg", "", &svg));
    {
        const size_t n = drawn_glyphs(&svg, g, CAPS);
        bytes_free(&svg);
        CHECK(n != SIZE_MAX);
        const drawn_glyph *c = drawn_at(g, n, 0), *a = drawn_at(g, n, 1), *big = drawn_at(g, n, 6);
        CHECK(c && a && big && a->block == c->block && a->size_denominator == 60 &&
              c->block < big->block);
    }
    /* Search and copy read the letters as written. */
    CHECK(output_of("\\paginate(t, width: 4in, height: 3in){\\format(caps: all){Caps} "
                    "\\format(caps: small){Small}}\n",
                    "caps-text", ".pdf", "", &svg));
    bytes_free(&svg);
    if (run("pdftotext -v > /dev/null 2>&1") == 0)
    {
        bytes text = {0};
        CHECK(pdftotext_read("", "caps-text", &text));
        CHECK(find_in(text.data, text.length, "Caps Small") != NULL);
        bytes_free(&text);
    }
    puts("PASS OpenType: ligatures and small capitals change the glyphs shaped; small capitals a "
         "face lacks synthesized, caps: all as capitals, text as written");
    return true;
}

/* Gradients (LANGUAGE §5): an axial shading in the shared resources, filled through the
 * shape's own path, and the same gradient in SVG. */
static bool gradient_evidence(void)
{
    static const char source[] = "\\let(sea:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)]))\n"
                                 "\\page(p,width:4in,height:4in){\\rectangle(x:1in,y:1in,width:2in,"
                                 "height:1in,fill:sea)}\n";
    bytes pdf = {0}, svg = {0};
    CHECK(output_of(source, "gradient", ".pdf", "", &pdf));
    CHECK(find_in(pdf.data, pdf.length,
                  "/Shading << /sh0 << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [1 "
                  "1.5 3 1.5 ] /Extend [true true] /Function << "
                  "/FunctionType 2 /Domain [0 1] /C0 [1 0 0 ] /C1 "
                  "[0 0 1 ] /N 1 >>"));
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
    CHECK(find_in(pdf.data, pdf.length, "/Coords [1 2 3 2 ]") &&
          find_in(pdf.data, pdf.length, "W n /sh0 sh"));
    bytes_free(&pdf);
    puts("PASS gradients: a PDF shading and an SVG gradient fill the shape");
    return true;
}

/* Page numbers (LANGUAGE §7): the folios print each page's label and the last page's, and the
 * PDF's /PageLabels give a reader the same labels. */
static bool page_label_evidence(void)
{
    static const char source[] =
        "\\document(width:4in,height:4in,decorations:[folio])\n"
        "\\artwork(folio){\\frame(n,x:0.5in,y:3.5in,width:3in,height:0.4in){"
        "Folio \\page-number() of \\page-count()}}\n"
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

/* A page format's prefix of any length (LANGUAGE §12 "Limits"): a 300-byte format labels its
 * page whole, in /PageLabels and in the folio the page prints. */
static bool long_page_label_evidence(void)
{
    char prefix[298];
    for (size_t i = 0; i + 1 < sizeof(prefix); ++i)
    {
        prefix[i] = (char)('a' + i % 26);
    }
    prefix[sizeof(prefix) - 1] = 0;
    char source[1024];
    snprintf(source, sizeof(source),
             "\\document(width:8in,height:4in,decorations:[folio])\n"
             "\\style(tiny,font-size:2pt)\n"
             "\\artwork(folio){\\frame(n,x:0.2in,y:3.5in,width:7.6in,height:0.4in){"
             "\\block(tiny){\\page-number}}}\n"
             "\\paginate(body,numbering:\"%s{n}\"){Body.}\n",
             prefix);
    char expected[1500];
    size_t at =
        (size_t)snprintf(expected, sizeof(expected), "/PageLabels << /Nums [0 << /S /D /P <FEFF");
    for (size_t i = 0; prefix[i]; ++i)
    {
        at += (size_t)snprintf(expected + at, sizeof(expected) - at, "00%02X",
                               (unsigned)(unsigned char)prefix[i]);
    }
    snprintf(expected + at, sizeof(expected) - at, "> >> ] >>");
    bytes pdf = {0}, text = {0};
    CHECK(output_of(source, "long-labels", ".pdf", "", &pdf));
    CHECK(find_in(pdf.data, pdf.length, expected));
    bytes_free(&pdf);
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        char folio[sizeof(prefix) + 1];
        snprintf(folio, sizeof(folio), "%s1", prefix + sizeof(prefix) - 1 - 40);
        CHECK(pdftotext_read("-raw", "long-labels", &text));
        CHECK(find_in(text.data, text.length, folio));
        bytes_free(&text);
    }
    puts("PASS a 300-byte page format labels its page whole: /PageLabels and its folio");
    return true;
}

/* `show: label-title` (LANGUAGE §8): a reference's label, a space and its title, in text and as a
 * running head, the first section on each page; the title alone and the label alone around it. */
static bool label_title_evidence(void)
{
    static const char source[] =
        "\\document(width:4in,height:4in,decorations:(rest:[head]))\n"
        "\\style(for:\\heading(level:2),numbering:\"{n}\")\n"
        "\\artwork(head){\\frame(h,x:0.5in,y:0.1in,width:3in,height:0.3in){"
        "Head \\ref(\\heading(level:2),which:first,show:label-title)}}\n"
        "\\paginate(t){\\heading(ford,level:2){The ford}\n\n"
        "See \\ref(ford,show:label-title), \\ref(ford) and \\ref(ford,show:title).\n\n"
        "\\heading(level:2,break-before:page){The weir}\n\nText.}\n";
    bytes pdf = {0}, text = {0};
    CHECK(output_of(source, "label-title", ".pdf", "", &pdf));
    bytes_free(&pdf);
    if (!tool_available("pdftotext", "pdftotext -v"))
    {
        return true;
    }
    CHECK(pdftotext_read("-raw", "label-title", &text));
    static const char *const order[] = {"See 1 The ford, 1 and The ford.", "Head 2 The weir", NULL};
    CHECK(in_order(&text, order));
    bytes_free(&text);
    puts("PASS show: label-title reads the label and the title, in text and as a running head");
    return true;
}

/* The document's identity is written into its PDF (LANGUAGE §7), read back by pdfinfo. */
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

/* A block written inside a paragraph sits inside it (LANGUAGE §12): written on its own lines or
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
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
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

    /* An anchored visual above is no such block: the text after it is a paragraph of its own, as
     * is what follows a blank line and a \\contents that lists nothing. A margin note in its
     * paragraph stands in its line and moves no text: the text after it goes on in the same line.
     * A block that begins its paragraph (after a heading or a blank line) is continued in layout,
     * with no lead to tag. Indentation changes none of this. */
    enum
    {
        ITS_OWN,
        SAME_LINE,
        AT_THE_MARGIN
    };

    static const struct
    {
        const char *text;
        int after;
    } others[] = {
        {"\\group(width:10mm,height:10mm,alt:\"x\",anchor:above){\\mark}\nafter the block.",
         ITS_OWN},
        {"\\group(width:5mm,height:5mm,alt:\"x\",anchor:outside){\\mark}\nafter the block.",
         SAME_LINE},
        {"\n\\heading{Head}\n\\list{\\item{One}}\nafter the block.", AT_THE_MARGIN},
        {"\n\\list{\\item{One}}\nafter the block.", AT_THE_MARGIN},
        {"\n    \\list{\\item{One}}\nafter the block.", AT_THE_MARGIN},
        {"\\list{\\item{One}}\n\n\\contents(\\figure)\nafter the block.", ITS_OWN},
        {"\\list{\\item{One}}\n\n    \\contents(\\figure)\nafter the block.", ITS_OWN}};

    for (size_t k = 0; k < sizeof(others) / sizeof(others[0]); ++k)
    {
        char source[1024], name[48];
        snprintf(source, sizeof(source),
                 "\\style(book,first-indent:6mm,space-before:10pt,space-after:4pt)\n"
                 "\\document(style:book)\n"
                 "\\artwork(mark){\\rectangle(x:0mm,y:0mm,width:10mm,height:10mm,fill:black)}\n"
                 "\\paginate(t,width:5in,height:6in,margin:0.5in){First paragraph.\n\nLead.\n%s\n\n"
                 "Last.}\n",
                 others[k].text);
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
            word_box lead;
            CHECK(word_at(&boxes, "after", &after) && word_at(&boxes, "Last.", &last) &&
                  word_at(&boxes, "Lead.", &lead));
            CHECK(others[k].after == ITS_OWN ? close_to(after.left, last.left, 0.01)
                  : others[k].after == SAME_LINE
                      ? close_to(after.top, lead.top, 0.01) && after.left > lead.right
                      : close_to(after.left, 36, 0.01));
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
 * it holds the last paragraph written before it (LANGUAGE §4 rule 3). */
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

/* A page written in a paginate's text beside endnotes (LANGUAGE §8): a collected note stands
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
        "\\story(s,through:[f]){\\block(align:start){\\format(font-"
        "size:40pt){Big} small \\format(font-size:8pt){tiny} end.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    static const char alone[] =
        "\\story(s,through:[f]){\\block(align:start){small}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    static const char justified[] =
        "\\story(s,through:[f]){\\block(align:justify){First words "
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
        "\\story(s,through:[f]){\\block(align:start){The office finds "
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
    CHECK(read_pdf(path, &pdf));
    /* This font's ffi and fl are single glyphs: three and two characters in the map. */
    CHECK(count(&pdf, "<006600660069>") == 1 && count(&pdf, "<0066006C>") == 1);
    bytes_free(&pdf);
    static const char hyphenated[] =
        "\\story(s,through:[f]){\\block(align:justify,hyphenate:true){"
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
    "\\story(s,through:[f]){\\block(align:start){Turned words " \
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
    /* Under opacity the glyphs are text in the transparency form, marked there, which the
     * page draws inside the clip of its scope. */
    CHECK(output_of(WORD_FRAME("(opacity:50%,clip:\\rectangle(x:1in,y:1in,width:1in,"
                               "height:1in))"),
                    "scope-clipped", ".pdf", "", &pdf));
    const unsigned char *page, *form;
    size_t page_length, form_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(pdf_form_stream(&pdf, 0, &form, &form_length));
    CHECK(find_in(form, form_length, "/P << /MCID 0 >> BDC\nq\n/ov gs\nBT\n/F0 "));
    CHECK(!find_in(page, page_length, "BT\n"));
    const unsigned char *drawn = find_in(page, page_length, "/f0 Do");
    CHECK(drawn && count_in(page, (size_t)(drawn - page), "W n\n") == 1);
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
        "\\artwork(running){\\frame(head,x:1in,y:0.5in,width:4in,height:0.5in){"
        "\\block(quiet){Running head}}}\n"
        "\\page(one,width:6in,height:9in,decorations:[running]){\n"
        "\\frame(f,x:1in,y:2in,width:4in,height:1in)\n"
        "}\n"
        "\\page(two,width:6in,height:9in,decorations:[running]){\n"
        "\\frame(g,x:1in,y:2in,width:4in,height:1in)\n"
        "}\n"
        "\\story(s,through:[f,g]){Body words on the first "
        "page.\\newline()\\newline()\\newline()\\newline()\\newline()\\newline()\\newline()"
        "\\newline()\\newline()Body words on the second page.}\n";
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
    styles "\\story(s,through:[f,g]){\\block(align:start){\n" \
           "\\heading(start,level:1){Opening words}\n\n" \
           "Some words before " \
           "\\link(\"https://example.org/a b(c)é\"){a link whose words run across the " \
           "wrapped line of this frame} and after. See \\link(far){the far part}" reference \
           ".\\newline()\\newline()\\newline()\\newline()\\newline()\\newline()\\newline()" \
           "\\newline()\\newline()\\newline()\\newline()\\newline()\n\n" \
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
    CHECK(output_of(LINK_PAGES("", ", \\ref(far, show: title)"), "links", ".pdf", "", &plain));
    /* Declaring how links look changes the look, and nothing about where or what they are. */
    CHECK(output_of(LINK_PAGES("\\style(link, for: \\link,color:(r:0,g:0,b:200),underline:true)\n",
                               ", \\ref(far, show: title)"),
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
        "\\story(s,through:[f]){\\block(align:start){Before "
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
    /* In a turned table cell (LANGUAGE §8) the box turns with the words: a quarter-turned
     * link's box stands upright along them, a half-turned one's over them upside down. */
    static const char cells[] =
        "\\paginate(s,width:6in,height:9in){\\table{\\row{\\cell(rotation:90deg){see "
        "\\link(\"https://example.org\"){"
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
    CHECK(band && find_in(band, page_length - (size_t)(band - page), ".25")); /* Its height. */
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
                                    "    Link (inline)\n      \"project\"\n      \"page, whose",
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

/* An item whose body opens with a nested list (LANGUAGE §12) is tagged as any item: its label,
 * then its body holding the nested list, whose items hold theirs; the next item follows. */
static bool tagged_nested_list_first(void)
{
    static const char source[] =
        "\\paginate(p,width:4in,height:4in,margin:0.5in){\\list(kind: numbered){\\item{"
        "\\list(kind: numbered, numbering: "
        "\"{n}.\"){\\item{inner}\\item{second}}}\\item{outer}}}\n";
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

/* A link belongs to the paragraph it is written in: one paragraph's last words and the next one's
 * first, linked to the same place, are two Link elements, each in its own paragraph. */
static bool tagged_links_by_paragraph(void)
{
    static const char source[] =
        "\\paginate(p,width:4in,height:4in,margin:0.5in){First \\link(\"https://example.org\"){one}"
        "\n\n\\link(\"https://example.org\"){Two} last.}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "tag-links", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /P ") == 2 && count(&pdf, "/S /Link ") == 2 &&
          count(&pdf, "/Type /OBJR") == 2);
    bytes_free(&pdf);
    if (!tool_available("pdfinfo", "pdfinfo -v"))
    {
        return true;
    }
    bytes report = {0};
    CHECK(tool_read("pdfinfo", "-struct-text", "tag-links", &report));
    CHECK(struct_shows(&report,
                       (const char *const[]){"  P (block)\n    \"First \"\n    Link (inline)\n"
                                             "      \"one\"\n",
                                             "  P (block)\n    Link (inline)\n      \"Two\"\n",
                                             "    \" last.\"\n", NULL}));
    bytes_free(&report);
    puts("PASS a link stays in its paragraph where the next one starts with the same");
    return true;
}

/* A table's structure (LANGUAGE §8), read back by the parser above and by poppler: a Table
 * holding its Caption, a THead of TH column headers and a TBody of TD cells, one TR a row; a cell
 * spanning rows or columns says so; an empty cell is still a TD; the header row repeated on the
 * next page is pagination furniture, in no element. */
static bool tagged_table_evidence(void)
{
    static const char source[] =
        "\\story(s,through:[f,g]){\\block(align:start){Before.\n\n"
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
        "\\story(s,through:[f]){\\block(align:start){"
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
/* A non-printing layer (LANGUAGE §12): its content lays out and its pages stay, but nothing of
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
    const char *kept = ".003921569 .007843137 .011764706 rg";
    const char *marked = ".17254902 .215686275 .258823529 rg";
    const char *under = ".396078431 .4 .403921569 rg";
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
    CHECK(compile_as(NON_PRINTING(",non-printing:[notes]", ", see \\ref(hidden, show: title)"),
                     "np-ref", ".pdf", "") == 7);
    CHECK(compile_as(NON_PRINTING("", ", see \\ref(hidden, show: title)"), "np-ref-shown", ".pdf",
                     "") == 0);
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

/* Bookmarks (LANGUAGE §7): each heading read in the tag tree is an outline item titled with its
 * plain text (its number, maths as TeX, scripts' plain characters, no soft hyphen, no note mark,
 * white space collapsed), nested under the nearest heading before it of a lower level, going to
 * the first line it is read on; a document without headings has no outline. */
static bool bookmark_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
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

/* Note and Span (LANGUAGE §7, tags from structure, in reading order): a footnote is a Note read
 * where its mark stands, the mark its Lbl and its paragraphs inside it, wherever it was written (a
 * cell, an item); its number where it is set repeats the mark and is no element. A run in another
 * language than its paragraph's is a Span with its /Lang, inside the link it is written in, holding
 * the maths written in it. Endnotes stay the items of their list. */
static bool note_span_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    bytes pdf = {0};
    CHECK(output_of("\\paginate(t, width: 4in, height: 4in, margin: 0.75in){First\\footnote{Note "
                    "one.} paragraph "
                    "\\link(\"https://example.org\"){in a \\format(language: de){deutsch \\(x^2\\) "
                    "Wort} link}.\n\nSecond \\format(language: de){deutsch Wort} paragraph"
                    "\\endnote{End note.}.\n\n\\format(language: fr){Un paragraphe "
                    "\\format(language: en-US){English} fin.}\n\n"
                    "\\table{\\row{Cell\\footnote{In a cell.} | b}}\n\n\\endnotes\n}\n",
                    "notes-spans", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Note ") == 2 && count(&pdf, "/S /Span ") == 3);
    CHECK(count(&pdf, "/S /Span /P ") == 3 && count(&pdf, "/Lang (de) ") == 2 &&
          count(&pdf, "/Lang (en-us) /Pg ") == 1);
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
            "        \" Wort\"\n      \"link\"\n",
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
    /* A raised mark stands above its line, so poppler reads it as a line of its own. */
    CHECK(in_order(&text, (const char *const[]){"First1\nparagraph in a deutsch x^2 Wort\nlink.",
                                                "Second deutsch Wort paragraph1\n.",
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

/* Maths in the tagged profile (LANGUAGE §12): each inline maths and each equation a Formula
 * whose /Alt is its TeX source, read among its paragraph's text, inside the link it is written in;
 * its text, an /ActualText span over the object, is the notation, so a reader copies and finds
 * `x^2` where the page shows the maths, never U+FFFC. */
static bool math_tagging_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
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

/* Inline maths in a footnote, an endnote and a table's cells (LANGUAGE §12), as in any
 * paragraph: set in its line, a Formula in its note's or cell's paragraph, read as its TeX; a
 * header row repeated after its table's break reads its maths again as furniture, in no element.
 * A heading's maths is still refused where it is written. */
static bool math_site_evidence(void)
{
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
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
        "\\paginate(t, width: 4in, height: 3in, margin: 0.75in){\\contents(depth: 1, page-numbers: "
        "false)\n\n"
        "\\heading(area, level: 1){Area of \\(\\pi r^2\\) discs}\n\n"
        "See \\ref(area, show: title).\n\n"
        "\\table{\\row{a | b}\\caption{Values of \\(x_i\\)}}\n\n"
        "\\contents(\\table, page-numbers: false)\n\n"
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
    /* A prose script holds maths, written in it or carried by a title its reference reads there
     * (math_script_evidence places it); a heading or caption holds no equation: refused there. */
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){On x^{\\(y\\)} here.}\n",
                     "maths-script", ".pdf", extra) == 0);
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){\\heading(h){On \\(x^2\\)}\n\n"
                     "See m^{\\ref(h, show: title)} here.}\n",
                     "maths-script-title", ".pdf", extra) == 0);
    CHECK(pdftotext_read("-raw", "maths-script-title", &message) && count(&message, "On x^2") == 2);
    bytes_free(&message);
    /* Maths in a script deep enough that its lengths have no exact value: refused there (3201).
     * A fraction 13 scripts deep is set; 14 deep it is refused at its `\\(`. */
    char deep[256] = "\\paginate(t, width: 4in, height: 3in){a";
    for (int level = 0; level < 14; ++level)
    {
        strcat(deep, level % 2 ? "^{x" : "_{y");
    }
    const size_t maths = strlen(deep);
    strcat(deep, "\\(\\frac{a}{b}\\)");
    for (int level = 0; level <= 14; ++level)
    {
        strcat(deep, "}");
    }
    strcat(deep, "\n");
    CHECK(compile_as(deep, "maths-too-deep", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-too-deep.err", work);
    char expected[160];
    snprintf(expected, sizeof(expected),
             "maths-too-deep.litryn:1:%zu: this script is nested too deep to be sized exactly",
             maths + 1);
    CHECK(read_file(path, &message) && strstr((const char *)message.data, expected));
    bytes_free(&message);
    memmove(deep + maths - 3, deep + maths, strlen(deep + maths) + 1);
    memmove(deep + strlen(deep) - 2, deep + strlen(deep) - 1, 2);
    CHECK(compile_as(deep, "maths-deep", ".pdf", extra) == 0);
    CHECK(compile_as("\\paginate(t, width: 4in, height: 3in){\\heading{On \\equation{y}}}\n",
                     "maths-heading", ".pdf", extra) == 3);
    snprintf(path, sizeof(path), "%s/maths-heading.err", work);
    CHECK(read_file(path, &message) &&
          strstr((const char *)message.data,
                 "maths-heading.litryn:1:51: an equation stands in no heading"));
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
        /* The ruled footnote area paints as one box, apart from the endnotes beside it. */
        CHECK(in_order(&text, (const char *const[]){"One", "a + b = c (1)", "two", "Quoted",
                                                    "e^{i\\pi} = -1 (2)", "so, see (2) and (4).",
                                                    "End", "y^2 = 1 (3)", "z (5)", NULL}));
        CHECK(in_order(&text,
                       (const char *const[]){"so, see (2) and (4).", "A note",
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
    static const char *const main_file = "\\paginate(t, width: 4in, height: 3in){Main "
                                         "\\(a\\).}\n\\include(\"maths-part.litryn\")\n";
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
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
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
     * its = or a + (with no penalty there it breaks inside, leaving the first line fuller). The
     * first line it leaves is within its rag zone; after three words alone it is not, and the
     * maths breaks (PARAGRAPH_OPTIMIZATION "Tolerance passes"). */
    CHECK(output_of("\\paginate(t, width: 3in, height: 3in, margin: 0.3in){one two three four "
                    "five six seven \\(a^2 + 2ab + b^2 = (a + b)^2\\) and the words after it.}\n",
                    "maths-whole", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 1 && !count(&pdf, "/Span << /ActualText <FEFF> >> BDC"));
    bytes_free(&pdf);
    /* Kept on one line, it runs past the page's text, which a warning says. */
    snprintf(source, sizeof(source),
             "\\paginate(t, width: 3in, height: 0.95in, margin: 0.3in){Lead \\nobreak{\\(%s\\)} "
             "after.}\n",
             tex);
    CHECK(output_of(source, "maths-kept", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/S /Formula ") == 1 && !count(&pdf, "/Span << /ActualText <FEFF> >> BDC"));
    bytes_free(&pdf);
    char path[1024];
    snprintf(path, sizeof(path), "%s/maths-kept.err", work);
    bytes said = {0};
    CHECK(read_file(path, &said) && count(&said, "warning: this line runs past the space") == 1);
    bytes_free(&said);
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
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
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

/* A page drawing has no line from which to inherit a Figure. Its placement owns its
 * text even when the file is used several times, or the document has no story at all. */
static bool page_image_tags(void)
{
    static const char page[] =
        "\\document(layers:[art,notes],default-layer:art,non-printing:notes)\n"
        "\\page(p,width:6in,height:9in){"
        "\\image(\"resources/river.png\",x:1in,y:1in,width:2in,alt:\"Quay\")"
        "\\image(\"resources/river.png\",x:1in,y:1in,width:2in,alt:\"\")"
        "\\image(\"resources/river.png\",x:1in,y:1in,width:2in)"
        "\\group(opacity:0%){\\image(\"resources/river.png\",alt:\"Invisible\")}"
        "\\image(\"resources/river.png\",width:2in,layer:notes,alt:\"Proof\")}\n"
        "\\page(q,width:6in,height:7in){"
        "\\image(\"resources/river.png\",x:1in,y:1in,width:2in,alt:\"Again\")}\n";
    bytes pdf = {0};
    CHECK(output_of(page, "page-photo", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Figure") == 2 && count(&pdf, "/Figure << /MCID") == 2);
    CHECK(count(&pdf, "/Alt <FEFF0041006700610069006E>") == 1);
    CHECK(count(&pdf, "/O /Layout /BBox [72 342 216 432 ]") == 1);
    CHECK(count(&pdf, "/Alt <FEFF0051007500610079>") == 1);
    CHECK(count(&pdf, "/O /Layout /BBox [72 486 216 576 ]") == 1);
    bytes_free(&pdf);
    static const char mixed[] =
        "\\story(t,through:[a]){A river.}\n"
        "\\page(p,width:6in,height:9in){\\frame(a,width:4in,height:1in)"
        "\\group(x:1in,y:1in,opacity:50%){"
        "\\image(\"resources/river.png\",x:1in,y:1in,width:2in,alt:\"Ø\")}"
        "\\image(\"resources/compass.svg\",x:4in,y:5in,width:1in,alt:\"North\")}\n";
    CHECK(output_of(mixed, "page-photo-mixed", ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Figure") == 2 && count(&pdf, "/S /P ") == 1);
    CHECK(count(&pdf, "/Alt <FEFF00D8>") == 1 &&
          count(&pdf, "/Alt <FEFF004E006F007200740068>") == 1);
    CHECK(count(&pdf, "/O /Layout /BBox [144 414 288 504 ]") == 1);
    CHECK(count(&pdf, "/Stm ") && count(&pdf, "/StructParents ") >= 2);
    bytes_free(&pdf);
    puts("PASS page pictures keep placement alt text and boxes in PDF, with or without a story");
    return true;
}

static bool tagged_edge_evidence(void)
{
#define FADED_FIGURE(alt) \
    "\\story(s,through:[f]){\\block(align:start){Words before.\n\n" \
    "\\figure{\\group(width:1in,height:1in,fit:contain,alt:\"" alt \
    "\"){\\image(\"resources/gradient.png\")}\\caption{Its words.}}\n\n" \
    "Words after.}}\n" \
    "\\page(p,width:6in,height:9in){\\group(opacity:50%){\\frame(f,x:1in,y:1in," \
    "width:4in,height:5in)}}\n"
    bytes pdf = {0};
    CHECK(output_of(FADED_FIGURE("A faded square"), "tag-faded", ".pdf", "", &pdf));
    /* The image and the text paint inside the form, so their reader needs the form as well as
     * the page: the paragraph before, the figure, its caption and the paragraph after. */
    const unsigned char *form;
    size_t form_length;
    CHECK(pdf_form_stream(&pdf, 0, &form, &form_length));
    CHECK(find_in(form, form_length, "/Figure << /MCID 1 >> BDC"));
    CHECK(count(&pdf, "/Stm ") == 4);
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
    static const char above[] = "\\story(s,through:[f]){\\block(align:start){Words "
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
        "\\story(s,through:[f,g]){\\block(align:start){One paragraph "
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
        "\\story(s,through:[f]){\\block(align:start){Dansk tekst.\n"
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

/* An anchored figure (LANGUAGE §5): `anchor: above` is where a figure stands already, `align`
 * places it within its column (a 4in measure here, a 1in picture), centred unless it says
 * otherwise, a group's alike, and the anchors not implemented are refused where written, a
 * figure's and a table's alike. */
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
        {"figure-center", "anchor:above", 2.0},
        {"figure-start", "anchor:above,align:start", 0.5},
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
        {"group-above", GROUP_TEXT(",anchor:above"), 2.0}, /* Centred, as a figure. */
        {"group-start", GROUP_TEXT(",anchor:above,align:start"), 0.5},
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

    /* In its line (`inline`, a visual's default, LANGUAGE §5): its box's left edge where its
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
        ALIGNED("anchor:inside"),
        ALIGNED("anchor:inline"),
        ALIGNED("anchor:outside"),
        ALIGNED("anchor:sideways"),
        ALIGNED("align:left"),
        "\\paginate(t){\\table(anchor:bottom){\\row{a | b}}}\n",
        /* In a margin, an inch wide beside a half-inch margin; an object above inside a line;
         * `align` on one in its line. */
        GROUP_TEXT(",anchor:outside"),
        ("\\paginate(t){A "
         "\\group(width:1in,height:1in,anchor:above){\\image(\"resources/gradient.png\")} "
         "B.}\n"),
        ("\\paginate(t){A "
         "\\group(width:1in,height:1in,align:end){\\image(\"resources/gradient.png\")} B.}\n"),
    };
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

/* Natural sizes (LANGUAGE §5): a bare image in text at its file's size or scaled in proportion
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
        {0.5 + (4 - 1.0) / 2, 1.0, 0.75}, /* Centred on its own line, as by default. */
        {-1, 2.0 / 3, 0.5},
        {-1, 8.0 / 72, 6.0 / 72},
        {0.5 + (4 - 8.0 / 72) / 2, 8.0 / 72, 6.0 / 72}}; /* The figure centred, as by default. */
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
    double m[6];
    CHECK(scope_matrix(svg.data, svg.data + svg.length, m));
    CHECK(m[4] > 3.249 && m[4] < 3.251);
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "natural-sizes", ".pdf", "", &pdf));
    bytes_free(&pdf);

    static const struct
    {
        const char *source, *message;
    } refused[] = {
        {"\\paginate(t){A \\image(\"resources/gradient.png\",width:1in,height:1in) B.}\n",
         "takes width or height to scale it, not both"},
        {"\\paginate(t){A \\group(width:1in){\\image(\"resources/gradient.png\")} B.}\n",
         "a group's box is width and height together"},
        {"\\paginate(t){A \\group(fit:contain){\\image(\"resources/gradient.png\")} B.}\n",
         "a group's box is width and height together"},
        {"\\artwork(m){\\rectangle(x:-1in,y:-1in,width:0.5in,height:0.5in,fill:black)}\n"
         "\\paginate(t){A \\group{\\m} B.}\n",
         "this picture has no size of its own"},
        {"\\paginate(t){A \\rectangle(area:page,fill:black) B.}\n",
         "area and layer place a page's objects"},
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

/* An artwork's use written directly in text (LANGUAGE §5): in its line at its natural size,
 * painted exactly as the same use held in a \\group with no box; its `alt` changes no paint. Other
 * anchors (lowering sets an object on its own lines before declarations are known), a size and an
 * input on it are refused, located. */
static bool artwork_uses_in_text(void)
{
#define USE_HEAD \
    "\\artwork(mark){\\rectangle(x:0.25in,width:1in,height:0.5in,fill:black)}\n" \
    "\\paginate(t,width:5in,height:4in,margin:0.5in){Words "
    static const char direct[] = USE_HEAD "\\mark before, then \\mark(alt:\"M\") after.}\n";
    static const char held[] =
        USE_HEAD "\\group{\\mark} before, then \\group(alt:\"M\"){\\mark} after.}\n";
#undef USE_HEAD
    bytes a = {0}, b = {0};
    CHECK(output_of(direct, "uses-direct", ".svg", "--format svg", &a));
    CHECK(output_of(held, "uses-held", ".svg", "--format svg", &b));
    CHECK(find_in(a.data, a.length, "data-scope=\"1\""));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
    /* Tagged alike: the object in its line with no alternative text is content of its paragraph,
     * the one with "M" its Figure (objects_in_text_tagged). */
    CHECK(output_of(direct, "uses-direct", ".pdf", "", &a));
    CHECK(output_of(held, "uses-held", ".pdf", "", &b));
    CHECK(count(&a, "/S /Figure") == 1 && count(&b, "/S /Figure") == 1);
    CHECK(count(&a, "/Alt <FEFF004D>") == 1 && count(&b, "/Alt <FEFF004D>") == 1);
    CHECK(count(&a, "/S /P") == count(&b, "/S /P") && count(&a, "/S /P") > 0);
    bytes_free(&a);
    bytes_free(&b);

    static const struct
    {
        const char *source, *message;
    } refused[] = {
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){A \\m(anchor:bottom) B.}\n",
         "object anchored off its line stands alone"},
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){A \\m(width:1in,height:2in) B.}\n",
         "takes width or height to scale it, not both"},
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
         "one anchored off its line beside text and two lengths refused, located");
    return true;
}

/* A shape written in text or as a figure's picture (LANGUAGE §5, §8) is drawn as an artwork
 * holding it alone, placed where the shape stands: every anchor in text, a figure's picture, a
 * group's picture at its natural size and in a box, a style, a named colour, a path and a
 * boolean, two shapes spelled alike; SVG and PDF bytes equal the same document with each shape
 * declared as an artwork and used there. Positions, a wrap, an option the shape lacks, an anchor
 * on a group's shape, a second shape in a group and a shape with no size of its own are refused,
 * located. */
static bool shapes_in_text(void)
{
#define SHAPE_HEAD \
    "\\let(rust: (r: 180, g: 80, b: 40))\n" \
    "\\style(sq, for: \\rectangle, fill: rust)\n"
#define SHAPE_PATH \
    "\\move(x: 0in, y: 0.5in) \\to(x: 0.25in, y: 0in) \\to(x: 0.5in, y: 0.5in) \\close"
#define SHAPE_UNION \
    "\\rectangle(width: 0.3in, height: 0.3in) \\ellipse(x: 0.2in, width: 0.3in, height: 0.3in)"
    static const char drawn[] = SHAPE_HEAD
        "\\paginate(t, width: 5in, height: 6in, margin: 0.5in){Words \\rectangle(width: 1in, "
        "height: 0.5in, style: sq) before \\rectangle(width: 1in, height: 0.5in, style: sq) and "
        "\\path(fill: rust){" SHAPE_PATH "} and \\union(fill: rust){" SHAPE_UNION "} and "
        "\\line(to: (x: 0.3in, y: 0.2in), stroke: rust) then\n\n"
        "\\rectangle(width: 2in, height: 0.25in, fill: rust, anchor: above, align: center)\n\n"
        "\\figure(f1){\\ellipse(width: 1in, height: 0.5in, fill: rust) \\caption{An ellipse}}\n\n"
        "\\figure(f2){\\group(width: 1in, height: 1in, alt: \"box\"){\\rectangle(x: 0.25in, y: "
        "0.25in, width: 0.5in, height: 0.5in, fill: rust)} \\caption{A group}}\n\n"
        "Also \\group{\\ellipse(width: 0.2in, height: 0.2in, fill: rust)} inline.\n\n"
        "\\rectangle(width: 0.4in, height: 0.4in, fill: rust, anchor: bottom)}\n";
    static const char declared[] = SHAPE_HEAD
        "\\artwork(a1){\\rectangle(width: 1in, height: 0.5in, style: sq)}\n"
        "\\artwork(a2){\\path(fill: rust){" SHAPE_PATH "}}\n"
        "\\artwork(a3){\\union(fill: rust){" SHAPE_UNION "}}\n"
        "\\artwork(a4){\\rectangle(width: 2in, height: 0.25in, fill: rust)}\n"
        "\\artwork(a5){\\ellipse(width: 1in, height: 0.5in, fill: rust)}\n"
        "\\artwork(a6){\\rectangle(x: 0.25in, y: 0.25in, width: 0.5in, height: 0.5in, fill: "
        "rust)}\n"
        "\\artwork(a7){\\ellipse(width: 0.2in, height: 0.2in, fill: rust)}\n"
        "\\artwork(a8){\\rectangle(width: 0.4in, height: 0.4in, fill: rust)}\n"
        "\\artwork(a9){\\line(to: (x: 0.3in, y: 0.2in), stroke: rust)}\n"
        "\\paginate(t, width: 5in, height: 6in, margin: 0.5in){Words \\a1 before \\a1 and \\a2 "
        "and \\a3 and \\a9 then\n\n"
        "\\group(anchor: above, align: center){\\a4}\n\n"
        "\\figure(f1){\\a5 \\caption{An ellipse}}\n\n"
        "\\figure(f2){\\group(width: 1in, height: 1in, alt: \"box\"){\\a6} \\caption{A group}}\n\n"
        "Also \\group{\\a7} inline.\n\n"
        "\\group(anchor: bottom){\\a8}}\n";
#undef SHAPE_HEAD
#undef SHAPE_PATH
#undef SHAPE_UNION
    static const char *const formats[][2] = {{".svg", "--format svg"}, {".pdf", ""}};
    for (size_t f = 0; f < 2; ++f)
    {
        bytes a = {0}, b = {0};
        CHECK(output_of(drawn, "shapes-drawn", formats[f][0], formats[f][1], &a));
        CHECK(output_of(declared, "shapes-declared", formats[f][0], formats[f][1], &b));
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        bytes_free(&a);
        bytes_free(&b);
    }

    static const struct
    {
        const char *source, *message;
    } refused[] = {
        {"\\paginate(t){\\figure{\\rectangle(x:1mm,width:1in,height:1in,fill:black)}}\n",
         "a figure places its picture"},
        {"\\paginate(t){A \\ellipse(area:page,fill:black) B.}\n", "area and layer place"},
        {"\\paginate(t){A \\rectangle(width:1in,height:1in,fill:black,wrap:bounds) B.}\n",
         "wraps no text"},
        {"\\paginate(t){A \\line(to:(x:1in,y:0in)) B.}\n", "this picture has no size of its own"},
        {"\\paginate(t){A \\group{\\rectangle(width:1in,height:1in,fill:black,anchor:top)} B.}\n",
         "no option of this name"},
        {"\\paginate(t){A \\rectangle(width:1in,height:1in,fill:black,bogus:1) B.}\n",
         "no option of this name"},
        {"\\paginate(t){A \\group{\\rectangle(width:1in,height:1in,fill:black) "
         "\\ellipse(width:1in,height:1in,fill:black)} B.}\n",
         "this does not belong here"},
        {"\\paginate(t){A \\group{\\rectangle(area:page,fill:black)} B.}\n",
         "area and layer place"},
        /* A visual command's call there is drawn alike: its visual needs a size too. */
        {"\\command(v, returns: visual){ return doc.line{to = {x = 1 * mm, y = 0 * mm}} }\n"
         "\\paginate(t){A \\v B.}\n",
         "this picture has no size of its own"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "shape-refused-%zu", i);
        CHECK(compile_as(refused[i].source, name, ".pdf", "--evaluate") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].message))
            fprintf(stderr, "%s: %s", name, (const char *)message.data);
        CHECK(find_in(message.data, message.length, refused[i].message));
        bytes_free(&message);
    }
    puts("PASS shapes in text and figures: drawn as an artwork holding each, every anchor, "
         "byte-equal; positions, wraps and sizeless shapes refused, located");
    return true;
}

/* Each `<image>` of an SVG stands in a line as a large letter (LANGUAGE §5): its bottom on a
 * glyph's baseline and its left edge at that glyph's origin, the object's own cluster, read from
 * the glyphs' transforms apart from the image. Returns the images found, or 0 if any is not. */
static size_t images_on_baselines(const bytes *svg)
{
    size_t found = 0;
    for (const unsigned char *at = svg->data;
         (at = find_in(at, svg->length - (size_t)(at - svg->data), "<image ")) != NULL; ++at)
    {
        double x, y, w, h;
        if (sscanf((const char *)at, "<image x=\"%lf\" y=\"%lf\" width=\"%lf\" height=\"%lf\"", &x,
                   &y, &w, &h) != 4)
        {
            return 0;
        }
        bool placed = false;
        for (const unsigned char *g = svg->data;
             !placed &&
             (g = find_in(g, svg->length - (size_t)(g - svg->data), "transform=\"matrix(")) != NULL;
             ++g)
        {
            double m[6];
            placed = sscanf((const char *)g, "transform=\"matrix(%lf %lf %lf %lf %lf %lf)", &m[0],
                            &m[1], &m[2], &m[3], &m[4], &m[5]) == 6 &&
                     m[4] - x < 1e-6 && x - m[4] < 1e-6 && m[5] - (y + h) < 1e-6 &&
                     (y + h) - m[5] < 1e-6;
        }
        if (!placed)
        {
            fprintf(stderr, "image at %f %f %f %f stands on no glyph's baseline\n", x, y, w, h);
            return 0;
        }
        ++found;
    }
    return found;
}

/* An object in its line stands in any text (LANGUAGE §5): a heading's, a caption's, a table's
 * caption, a footnote's, an endnote's and a table's header and footer rows, repeated with them
 * after each break, as in a paragraph; titles (contents, running heads, bookmarks) read its words
 * alone. */
/* Where an object is painted in a page's SVG: its first image's corner, or else its first
 * scope's translation (an artwork's), in inches. */
/* Each glyph of b is a's glyph at that place (its record byte-equal), or the same glyph moved
 * exactly (dx, dy) inches, counted in `moved`. */
static bool glyphs_moved(const bytes *a, const bytes *b, double dx, double dy, size_t *moved)
{
    const unsigned char *x = a->data, *y = b->data;
    size_t n = 0;
    *moved = 0;
    for (;;)
    {
        x = find_in(x, a->length - (size_t)(x - a->data), "<use href=\"#g");
        y = find_in(y, b->length - (size_t)(y - b->data), "<use href=\"#g");
        if (!x || !y)
        {
            return !x && !y && n;
        }
        const unsigned char *xe = memchr(x, '>', a->length - (size_t)(x - a->data));
        const unsigned char *ye = memchr(y, '>', b->length - (size_t)(y - b->data));
        if (!xe || !ye)
        {
            return false;
        }
        if (xe - x != ye - y || memcmp(x, y, (size_t)(xe - x)))
        {
            /* The same glyph (its href) at a matrix whose translation differs by exactly (dx,
             * dy); its data-draw states where it stands too, so it differs. */
            const unsigned char *xm = find_in(x, (size_t)(xe - x), "matrix(");
            const unsigned char *ym = find_in(y, (size_t)(ye - y), "matrix(");
            const unsigned char *xh = memchr(x + 10, '"', (size_t)(xe - x) - 10);
            double m[6], k[6];
            if (!xm || !ym || !xh || memcmp(x, y, (size_t)(xh - x + 1)) ||
                sscanf((const char *)xm, "matrix(%lf %lf %lf %lf %lf %lf)", &m[0], &m[1], &m[2],
                       &m[3], &m[4], &m[5]) != 6 ||
                sscanf((const char *)ym, "matrix(%lf %lf %lf %lf %lf %lf)", &k[0], &k[1], &k[2],
                       &k[3], &k[4], &k[5]) != 6)
            {
                return false;
            }
            const double ex = k[4] - m[4] - dx, ey = k[5] - m[5] - dy;
            if (m[0] != k[0] || m[1] != k[1] || m[2] != k[2] || m[3] != k[3] || ex > 1e-6 ||
                -ex > 1e-6 || ey > 1e-6 || -ey > 1e-6)
            {
                return false;
            }
            ++*moved;
        }
        x = xe;
        y = ye;
        ++n;
    }
}

static bool object_painted_at(const bytes *svg, double at[2])
{
    const unsigned char *picture = find_in(svg->data, svg->length, "<image x=\"");
    if (picture)
    {
        return sscanf((const char *)picture, "<image x=\"%lf\" y=\"%lf\"", &at[0], &at[1]) == 2;
    }
    double m[6];
    if (!scope_matrix(svg->data, svg->data + svg->length, m))
    {
        return false;
    }
    at[0] = m[4];
    at[1] = m[5];
    return true;
}

/* Every glyph drawn, in order: its `<use href` element up to its end. */
static bool same_glyphs(const bytes *a, const bytes *b)
{
    const unsigned char *x = a->data, *y = b->data;
    size_t n = 0;
    for (;;)
    {
        x = find_in(x, a->length - (size_t)(x - a->data), "<use href=\"#g");
        y = find_in(y, b->length - (size_t)(y - b->data), "<use href=\"#g");
        if (!x || !y)
        {
            return !x && !y && n;
        }
        const unsigned char *xe = memchr(x, '>', a->length - (size_t)(x - a->data));
        const unsigned char *ye = memchr(y, '>', b->length - (size_t)(y - b->data));
        if (!xe || !ye || xe - x != ye - y || memcmp(x, y, (size_t)(xe - x)))
        {
            return false;
        }
        x = xe;
        y = ye;
        ++n;
    }
}

/* `x` and `y` nudge an anchored object from where its anchor places it (LANGUAGE §5): in its
 * line (a shape, a group, an image, an artwork's use), on its own lines and in a page margin, it
 * is painted exactly that far from its place without them, and every glyph stays where it was:
 * layout places it as without them. An em nudge is refused where written (and `x` and `y` on a
 * figure's shape, which its figure places, in shapes_in_text). */
static bool nudged_objects(void)
{
#define NUDGE_PAGE "\\paginate(t, width: 5in, height: 4in, margin: 1in){"
#define NUDGE_IMAGE "\\image(\"resources/gradient.png\")"

    static const struct
    {
        const char *before, *after;
    } cases[] = {
        {"A \\rectangle(", "width: 4mm, height: 2mm, fill: black) tail."},
        {"A \\group(", "width: 0.2in, height: 0.2in){" NUDGE_IMAGE "} tail."},
        {"A \\image(\"resources/gradient.png\", ", "width: 0.2in) tail."},
        {"A \\pic(", "alt: \"Pic\") tail."},
        {"A.\n\n\\group(anchor: above, ", "width: 0.5in, height: 0.25in){" NUDGE_IMAGE "}\n\nB."},
        {"A.\n\n\\group(anchor: outside, ", "width: 0.5in, height: 0.25in){" NUDGE_IMAGE "}\n\nB."},
        /* A captionless figure, on its own lines and as a margin note in its line. */
        {"A.\n\n\\figure(",
         "align: center){\\group(width: 0.5in, height: 0.25in){" NUDGE_IMAGE "}}\n\nB."},
        {"A word\\figure(",
         "anchor: inside){\\group(width: 0.5in, height: 0.25in){" NUDGE_IMAGE "}} more.\n\nB."},
        /* A captioned figure: its caption's lines move with its picture, below it, above it and
         * at its column's top (`captioned` glyphs each, its number's too). */
        {"A.\n\n\\figure(", "align: start){\\group(width: 0.5in, height: 0.25in){" NUDGE_IMAGE
                            "}\n\\caption{Cap tail.}}\n\nB."},
        {"A.\n\n\\figure(",
         "align: end){\\caption{Over it.}\\group(width: 0.5in, height: 0.25in){" NUDGE_IMAGE
         "}}\n\nB."},
        {"A.\n\n\\figure(", "anchor: top){\\group(width: 0.5in, height: 0.25in){" NUDGE_IMAGE
                            "}\n\\caption{Long caption text that breaks over two lines of the "
                            "column it stands in.}}\n\nB."},
    };

    static const size_t captioned[] = {0, 0, 0, 0, 0, 0, 0, 0, 19, 18, 81};
    _Static_assert(sizeof(captioned) / sizeof(*captioned) == sizeof(cases) / sizeof(*cases),
                   "one count per case");

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char plain[512], nudged[512], name[64];
        static const char head[] =
            "\\artwork(pic){\\rectangle(width: 3mm, height: 3mm, fill: black)}\n" NUDGE_PAGE;
        snprintf(plain, sizeof(plain), "%s%s%s}\n", head, cases[i].before, cases[i].after);
        snprintf(nudged, sizeof(nudged), "%s%sx: 0.125in, y: -0.0625in, %s}\n", head,
                 cases[i].before, cases[i].after);
        bytes a = {0}, b = {0};
        snprintf(name, sizeof(name), "nudge-plain-%zu", i);
        CHECK(output_of(plain, name, ".svg", "--format svg", &a));
        snprintf(name, sizeof(name), "nudge-moved-%zu", i);
        CHECK(output_of(nudged, name, ".svg", "--format svg", &b));
        double from[2], to[2];
        CHECK(object_painted_at(&a, from) && object_painted_at(&b, to));
        const double dx = to[0] - from[0] - 0.125, dy = to[1] - from[1] + 0.0625;
        size_t moved = 0;
        const bool glyphs = glyphs_moved(&a, &b, 0.125, -0.0625, &moved);
        if (!(dx < 1e-6 && -dx < 1e-6 && dy < 1e-6 && -dy < 1e-6) || !glyphs ||
            moved != captioned[i])
        {
            fprintf(stderr, "nudge %zu: from %.9f %.9f to %.9f %.9f, %zu glyphs moved\n", i,
                    from[0], from[1], to[0], to[1], moved);
            return false;
        }
        bytes_free(&a);
        bytes_free(&b);
    }
    static const char *const refused[] = {
        NUDGE_PAGE "A \\group(x: 1em, width: 0.2in, height: 0.2in){" NUDGE_IMAGE "} tail.}\n",
    };
    static const char *const says[] = {"out of range"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "nudge-refused-%zu", i);
        CHECK(compile_as(refused[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, says[i]))
            fprintf(stderr, "%s: %.*s\n", name, (int)message.length, (const char *)message.data);
        CHECK(find_in(message.data, message.length, says[i]) &&
              find_in(message.data, message.length, ":1:"));
        bytes_free(&message);
    }
#undef NUDGE_IMAGE
#undef NUDGE_PAGE
    puts("PASS x and y nudge an object in text, on its own lines and in a margin from where its "
         "anchor places it, a figure's caption with its picture, every other glyph where it was");
    return true;
}

/* Each graphic path of b is a's (byte-equal) or a's with every point of its outline moved exactly
 * (dx, dy) inches, counted in `moved`. */
static bool paths_moved(const bytes *a, const bytes *b, double dx, double dy, size_t *moved)
{
    const unsigned char *x = a->data, *y = b->data;
    *moved = 0;
    for (;;)
    {
        x = find_in(x, a->length - (size_t)(x - a->data), "<path data-graphic=");
        y = find_in(y, b->length - (size_t)(y - b->data), "<path data-graphic=");
        if (!x || !y)
        {
            return !x && !y;
        }
        const unsigned char *xd = find_in(x, a->length - (size_t)(x - a->data), " d=\"");
        const unsigned char *yd = find_in(y, b->length - (size_t)(y - b->data), " d=\"");
        const unsigned char *xe =
            xd ? memchr(xd + 4, '"', a->length - (size_t)(xd + 4 - a->data)) : NULL;
        const unsigned char *ye =
            yd ? memchr(yd + 4, '"', b->length - (size_t)(yd + 4 - b->data)) : NULL;
        if (!xe || !ye)
        {
            return false;
        }
        if (xe - xd != ye - yd || memcmp(xd, yd, (size_t)(xe - xd)))
        {
            /* Commands alike; numbers in (x, y) pairs, each moved by (dx, dy). */
            const char *p = (const char *)xd + 4, *q = (const char *)yd + 4;
            size_t k = 0;
            while (p < (const char *)xe && q < (const char *)ye)
            {
                if (*p == ' ' || (*p >= 'A' && *p <= 'Z'))
                {
                    if (*p != *q)
                    {
                        return false;
                    }
                    ++p;
                    ++q;
                    continue;
                }
                char *pe, *qe;
                const double u = strtod(p, &pe), v = strtod(q, &qe);
                const double e = v - u - (k++ % 2 ? dy : dx);
                if (pe == p || qe == q || e > 1e-6 || -e > 1e-6)
                {
                    return false;
                }
                p = pe;
                q = qe;
            }
            if (p != (const char *)xe || q != (const char *)ye || k % 2)
            {
                return false;
            }
            ++*moved;
        }
        x = xe;
        y = ye;
    }
}

/* A table's `x` and `y` (LANGUAGE §5) move its fill, rules, cells' text, a picture in a cell
 * and its caption by exactly that, the text before and after it where it was; a table breaking
 * over two columns has its header row painted again at the second's top, moved alike. */
#define NUDGE_TABLE_IMAGE "\\image(\"resources/gradient.png\")"

static bool nudged_tables(void)
{
    /* `@` takes the nudge: a table's, or a figure's in a cell or a box. */
    static const struct
    {
        const char *body;
        size_t glyphs, paths;
    } cases[] = {
        {"\\table(@fill: (r: 200, g: 220, b: 240), row-rule: (width: 0.5pt, paint: black), "
         "header-rows: 1, header-style: plain, stroke: none){\\row{Aa | "
         "\\image(\"resources/gradient.png\", width: 0.2in)}\n\\row{Cc "
         "| "
         "Dd}\n\\caption{Tab cap.}}",
         24, 2},
        {"\\table(@header-rows: 1, header-style: plain, stroke: none, row-rule: (width: 0.5pt, "
         "paint: black)){\\row{Head | Er}\n"
         "\\row{1 | one}\n\\row{2 | two}\n\\row{3 | three}\n\\row{4 | four}\n\\row{5 | five}\n"
         "\\row{6 | six}\n\\row{7 | seven}\n\\row{8 | eight}\n\\row{9 | nine}\n\\row{10 | "
         "ten}\n\\row{11 | eleven}\n\\row{12 | twelve}}",
         78, 12},
        /* A captioned figure nudged in a cell and in a paragraph box: its caption moves, the
         * table's row and the box stay where layout set them. */
        {"\\table(stroke: none, fill: (r: 200, g: 220, b: 240), row-rule: (width: 0.5pt, paint: "
         "black)){\\row{"
         "\\cell{\\figure(@align: start){\\group(width: 0.3in, height: 0.2in){" NUDGE_TABLE_IMAGE
         "}\n\\caption{Cap.}}} | Bb}\n\\row{Cc | Dd}}",
         14, 0},
        {"\\block(fill: (r: 200, g: 220, b: 240)){Before.\n\n\\figure(@align: "
         "start){\\group(width: "
         "0.3in, height: 0.2in){" NUDGE_TABLE_IMAGE "}\n\\caption{Cap.}}}",
         14, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char plain[2048], nudged[2048], name[64];
        const char *at = strchr(cases[i].body, '@');
        snprintf(plain, sizeof(plain),
                 "\\style(plain, font-weight: 400, stroke: none)\n\\paginate(t, width: 5in, "
                 "height: 4.5in, columns: %s, margin: "
                 "1in){A.\n\n%.*s%s\n\nB.}\n",
                 i == 1 ? "2" : "1", (int)(at - cases[i].body), cases[i].body, at + 1);
        snprintf(nudged, sizeof(nudged),
                 "\\style(plain, font-weight: 400, stroke: none)\n\\paginate(t, width: 5in, "
                 "height: 4.5in, columns: %s, margin: 1in){A.\n\n%.*sx: "
                 "0.125in, y: -0.0625in, %s\n\nB.}\n",
                 i == 1 ? "2" : "1", (int)(at - cases[i].body), cases[i].body, at + 1);
        bytes a = {0}, b = {0};
        snprintf(name, sizeof(name), "nudge-table-plain-%zu", i);
        CHECK(output_of(plain, name, ".svg", "--format svg", &a));
        snprintf(name, sizeof(name), "nudge-table-moved-%zu", i);
        CHECK(output_of(nudged, name, ".svg", "--format svg", &b));
        size_t glyphs = 0, paths = 0;
        const bool glyphs_ok = glyphs_moved(&a, &b, 0.125, -0.0625, &glyphs);
        const bool paths_ok = paths_moved(&a, &b, 0.125, -0.0625, &paths);
        double from[2] = {0, 0}, to[2] = {0, 0};
        const bool picture = object_painted_at(&a, from) && object_painted_at(&b, to);
        const double dx = to[0] - from[0] - 0.125, dy = to[1] - from[1] + 0.0625;
        if (!glyphs_ok || !paths_ok || (i != 1 && !picture) || (i != 1 && dx > 1e-6) ||
            (i != 1 && -dx > 1e-6) || (i != 1 && dy > 1e-6) || (i != 1 && -dy > 1e-6) ||
            glyphs != cases[i].glyphs || paths != cases[i].paths)
        {
            fprintf(stderr, "table nudge %zu: glyphs %d %zu, paths %d %zu, picture %d %g %g\n", i,
                    glyphs_ok, glyphs, paths_ok, paths, picture, dx, dy);
            return false;
        }
        if (i == 1)
        {
            /* The breaking table's header row stands twice: once more than without header rows,
             * by its six glyphs. */
            char none[2048];
            snprintf(none, sizeof(none), "%.*s%s", (int)(at - cases[i].body), cases[i].body,
                     at + 1 + strlen("header-rows: 1, "));
            char whole[2300];
            snprintf(whole, sizeof(whole),
                     "\\style(plain, font-weight: 400, stroke: none)\n\\paginate(t, width: 5in, "
                     "height: 4in, columns: 2, margin: 1in){A.\n\n%s\n\nB.}\n",
                     none);
            bytes c = {0};
            CHECK(output_of(whole, "nudge-table-unheaded", ".svg", "--format svg", &c));
            size_t with = 0, without = 0;
            for (const unsigned char *u = a.data;
                 (u = find_in(u, a.length - (size_t)(u - a.data), "<use href=\"#g")); ++u)
            {
                ++with;
            }
            for (const unsigned char *u = c.data;
                 (u = find_in(u, c.length - (size_t)(u - c.data), "<use href=\"#g")); ++u)
            {
                ++without;
            }
            if (with != without + 6)
            {
                fprintf(stderr, "table nudge: %zu glyphs with a header row, %zu without\n", with,
                        without);
                return false;
            }
            bytes_free(&c);
        }
        bytes_free(&a);
        bytes_free(&b);
    }
    puts("PASS x and y nudge a table: its fill, rules, cells' text and pictures and caption move "
         "exactly, its header row painted again after a column break moved alike; a captioned "
         "figure's nudge in a cell or a paragraph box moves no row and no box; every other glyph "
         "where it was");
    return true;
}

/* The three 0.1in images of a turned cell's repeats, each on the page through the turn its scope
 * writes: its corner, and the scope's linear part (a, b, c, d of its matrix). */
static bool turned_images(const bytes *svg, double place[3][2], double turn[3][4])
{
    const unsigned char *at = svg->data;
    for (size_t k = 0; k < 3; ++k)
    {
        at = find_in(at, svg->length - (size_t)(at - svg->data),
                     "height=\"0.100000000\" style=\"image-orientation");
        CHECK(at != NULL);
        const unsigned char *opened = at;
        while (opened > svg->data && memcmp(opened, "<image ", 7))
        {
            --opened;
        }
        /* The nearest scope before it that writes its turn. */
        const unsigned char *scope = opened;
        double x = 0, y = 0, m[6] = {0};
        while (scope > svg->data && (memcmp(scope, "<g data-scope=\"1\"", 17) ||
                                     scope_matrix(scope, opened, m) != scope))
        {
            --scope;
        }
        CHECK(scope > svg->data);
        CHECK(sscanf((const char *)opened, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        place[k][0] = m[0] * x + m[2] * y + m[4];
        place[k][1] = m[1] * x + m[3] * y + m[5];
        memcpy(turn[k], m, sizeof(turn[k]));
        ++at;
    }
    return true;
}

/* The three 0.2in images of a header row's repeats, each its painted corner. */
static bool header_images(const bytes *svg, double place[3][2])
{
    const unsigned char *at = svg->data;
    for (size_t k = 0; k < 3; ++k)
    {
        at = find_in(at, svg->length - (size_t)(at - svg->data),
                     "height=\"0.200000000\" style=\"image-orientation");
        CHECK(at != NULL);
        const unsigned char *opened = at;
        while (opened > svg->data && memcmp(opened, "<image ", 7))
        {
            --opened;
        }
        CHECK(sscanf((const char *)opened, "<image x=\"%lf\" y=\"%lf\"", &place[k][0],
                     &place[k][1]) == 2);
        ++at;
    }
    return true;
}

static bool objects_in_any_text(void)
{
#define PICTURE "\\group(width:0.5in,height:0.5in,fit:stretch){\\image(\"resources/gradient.png\")}"

    static const struct
    {
        const char *name, *source;
    } sites[] = {
        {"object-heading",
         "\\paginate(t,width:5in,height:4in,margin:0.5in){\\contents(\\heading)\n\n"
         "\\heading(h){A " PICTURE " B}\n\nSee \\ref(h, show: title).}\n"},
        {"object-caption", "\\paginate(t,width:5in,height:4in,margin:0.5in){\\figure{" PICTURE
                           "\n\\caption{A " PICTURE " B}}}\n"},
        {"object-table-caption",
         "\\paginate(t,width:5in,height:4in,margin:0.5in){\\table{\\caption{A " PICTURE
         " B}\n\\row{a | b}}}\n"},
        {"object-footnote",
         "\\paginate(t,width:5in,height:4in,margin:0.5in){A\\footnote{B " PICTURE " C}.}\n"},
        {"object-endnote", "\\paginate(t,width:5in,height:4in,margin:0.5in){A\\endnote{B " PICTURE
                           " C}.\n\n\\endnotes}\n"},
    };

#undef PICTURE
    static const size_t images[] = {1, 2, 1, 1, 1};
    for (size_t i = 0; i < sizeof(sites) / sizeof(*sites); ++i)
    {
        bytes svg = {0};
        CHECK(output_of(sites[i].source, sites[i].name, ".svg", "--format svg", &svg));
        /* A figure's own picture stands on its own lines: only the caption's is in a line. */
        const size_t n = count(&svg, "<image ");
        CHECK(n == images[i]);
        if (i != 1)
        {
            CHECK(images_on_baselines(&svg) == n);
        }
        bytes_free(&svg);
    }
    /* A table's header and footer rows repeat after each break with their objects: in each of
     * three columns one image in the header and one in the footer, each on its line's baseline
     * (the second page of a longer table alike, in PDF). */
    {
        char table[8192];
        size_t n = (size_t)snprintf(
            table, sizeof(table),
            "\\paginate(t,width:7in,height:4in,margin:0.5in,columns:3,gutter:0in){\\table(header-"
            "rows:1,"
            "footer-rows:1){\\row{Head \\group(width:0.2in,height:0.2in,fit:stretch){\\image(\""
            "resources/gradient.png\")} | Two}\n");
        for (size_t r = 0; r < 24; ++r)
        {
            n += (size_t)snprintf(table + n, sizeof(table) - n, "\\row{r%zu | v%zu}\n", r, r);
        }
        snprintf(table + n, sizeof(table) - n,
                 "\\row{Foot \\group(width:0.1in,height:0.1in,fit:stretch){\\image(\"resources/"
                 "gradient.png\")} | z}}}\n");
        bytes svg = {0};
        CHECK(output_of(table, "object-repeated-rows", ".svg", "--format svg", &svg));
        CHECK(count(&svg, "<image ") == 6 && images_on_baselines(&svg) == 6);
        CHECK(count(&svg, "height=\"0.200000000\" style=\"image-orientation") == 3 &&
              count(&svg, "height=\"0.100000000\" style=\"image-orientation") == 3);
        bytes_free(&svg);
        /* A turned footer cell's picture turns with its text in each repeat: three, one per
         * column, the same place in each column. */
        char *footer = strstr(table, "\\row{Foot ");
        CHECK(footer != NULL);
        snprintf(footer, sizeof(table) - (size_t)(footer - table),
                 "\\row{\\cell(rotation: 90deg){F \\group(width:0.1in,height:0.1in,fit:stretch){"
                 "\\image(\"resources/gradient.png\")}} | z}}}\n");
        CHECK(output_of(table, "object-repeated-turned", ".svg", "--format svg", &svg));
        CHECK(count(&svg, "height=\"0.100000000\" style=\"image-orientation") == 3);
        /* Each on the page: its corner through the turn its scope writes. */
        double place[3][2] = {{0}}, turn[3][4] = {{0}};
        CHECK(turned_images(&svg, place, turn));
        /* One column's pitch apart (2in), on the 4in page; the two repeats, in full columns, at
         * one height, the last column's own row higher. */
        for (size_t k = 0; k < 2; ++k)
        {
            const double step = place[k + 1][0] - place[k][0] - 2.0;
            CHECK(step < 1e-6 && -step < 1e-6);
        }
        const double level = place[0][1] - place[1][1];
        CHECK(level < 1e-6 && -level < 1e-6 && place[2][1] < place[1][1]);
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK(place[k][1] > 0 && place[k][1] < 4);
        }
        bytes_free(&svg);
        /* Nudged (LANGUAGE §5): the turned cell's picture moved by its nudge turned with it,
         * in each repeat, the header's picture by its nudge in each, and every glyph in place. */
        bytes plain = {0}, moved = {0};
        CHECK(output_of(table, "object-repeated-plain", ".svg", "--format svg", &plain));
        static const char head_nudge[] = "x:0.03in,y:-0.02in,",
                          foot_nudge[] = "x:0.05in,y:0.025in,";
        char *head = strstr(table, "Head \\group(");
        CHECK(head != NULL && strlen(table) + 2 * sizeof(head_nudge) < sizeof(table));
        head += strlen("Head \\group(");
        memmove(head + strlen(head_nudge), head, strlen(head) + 1);
        memcpy(head, head_nudge, strlen(head_nudge));
        footer = strstr(table, "F \\group(");
        CHECK(footer != NULL);
        footer += strlen("F \\group(");
        memmove(footer + strlen(foot_nudge), footer, strlen(footer) + 1);
        memcpy(footer, foot_nudge, strlen(foot_nudge));
        CHECK(output_of(table, "object-repeated-nudged", ".svg", "--format svg", &moved));
        double nudged[3][2] = {{0}}, nudged_turn[3][4] = {{0}};
        CHECK(turned_images(&moved, nudged, nudged_turn));
        for (size_t k = 0; k < 3; ++k)
        {
            const double dx = nudged[k][0] - place[k][0] - (turn[k][0] * 0.05 + turn[k][2] * 0.025),
                         dy = nudged[k][1] - place[k][1] - (turn[k][1] * 0.05 + turn[k][3] * 0.025);
            CHECK(dx < 1e-6 && -dx < 1e-6 && dy < 1e-6 && -dy < 1e-6);
        }
        double was[3][2], now[3][2];
        CHECK(header_images(&plain, was) && header_images(&moved, now));
        for (size_t k = 0; k < 3; ++k)
        {
            const double dx = now[k][0] - was[k][0] - 0.03, dy = now[k][1] - was[k][1] + 0.02;
            CHECK(dx < 1e-6 && -dx < 1e-6 && dy < 1e-6 && -dy < 1e-6);
        }
        CHECK(same_glyphs(&plain, &moved));
        bytes_free(&plain);
        bytes_free(&moved);
    }
    /* The heading's title, in its contents entry and its reference, holds its words alone. */
    bytes pdf = {0};
    CHECK(output_of(sites[0].source, sites[0].name, ".pdf", "", &pdf));
    CHECK(count(&pdf, "/S /Figure") == 0);
    bytes_free(&pdf);
    puts("PASS an object in its line stands in a heading, a caption, a table's caption and a note "
         "as in a paragraph, its bottom on its line's baseline at its own cluster");
    return true;
}

/* How many glyphs a PDF's pages show: the two-byte codes of their TJ arrays' strings. */
static size_t shown_codes(const bytes *pdf)
{
    size_t n = 0;
    for (size_t p = 0; p < count(pdf, "/Type /Page "); ++p)
    {
        const unsigned char *page;
        size_t page_length;
        if (!pdf_page_stream(pdf, p, &page, &page_length))
        {
            return 0;
        }
        bool array = false, string = false;
        for (size_t k = 0; k < page_length; ++k)
        {
            array = page[k] == '[' ? true : page[k] == ']' ? false : array;
            string = page[k] == '<' ? array : page[k] == '>' ? false : string;
            n += string && page[k] != '<';
        }
    }
    return n / 4;
}

/* An object in its line with alternative text (LANGUAGE §5) is a Figure read among its
 * paragraph's text, with its own /Alt and a Layout /BBox where it paints, its picture and its
 * U+FFFC its marked content: a group, a bare image, an artwork's use, one in a link (the Link's
 * child), a margin note's picture, one a Lua command made and one on the next page. With none, or
 * an empty one, it is its paragraph's content, as before. */
static bool objects_in_text_tagged(void)
{
#define IN_TEXT_TAGGED(a, b, c, d, e, f, g) \
    "\\artwork(mark){\\rectangle(width:2mm,height:2mm,fill:black)}\n" \
    "\\style(turn,break-before:page)\n" \
    "\\command(made){ return doc.group{width = 3 * mm, height = 3 * mm" f \
    ", body = doc.place{'mark'}} }\n" \
    "\\paginate(t,width:5in,height:4in,margin:0.5in){Words \\mark before, then \\mark" a \
    " after, a \\group(width:3mm,height:3mm" b \
    "){\\mark} and \\image(\"resources/gradient.png\"" c \
    ") and \\link(\"https://example.org\"){in \\group(width:2mm,height:2mm" d \
    "){\\mark} link} and \\group(width:3mm,height:3mm,alt:\"\"){\\mark}, a note " \
    "\\figure(anchor:outside){\\group(width:3mm,height:3mm" e "){\\mark}} here, \\made.\n\n" \
    "\\block(turn){On the next page \\group(width:3mm,height:3mm" g "){\\mark} too.}}\n"
    static const char named[] =
        IN_TEXT_TAGGED("(alt:\"M\")", ",alt:\"Can\"", ",alt:\"Grad\"", ",alt:\"Linked\"",
                       ",alt:\"Margin\"", ", alt = 'Made'", ",alt:\"Later\"");
    static const char unnamed[] = IN_TEXT_TAGGED("", "", "", "", "", "", "");
#undef IN_TEXT_TAGGED
    bytes pdf = {0}, plain = {0};
    CHECK(output_of(named, "in-text-tagged", ".pdf", "--evaluate", &pdf));
    CHECK(output_of(unnamed, "in-text-untagged", ".pdf", "--evaluate", &plain));
    CHECK(count(&pdf, "/S /Figure") == 7 && count(&plain, "/S /Figure") == 0);
    /* Each its picture's paint and its U+FFFC in the text, on the second page too. */
    CHECK(count(&pdf, "/Figure << /MCID") == 14 && count(&plain, "/Figure << /MCID") == 0);
    CHECK(count(&pdf, "/O /Layout /BBox") == 7 && count(&pdf, "/Type /Page ") == 2);
    static const char *const alts[] = {"M", "Can", "Grad", "Linked", "Margin", "Made", "Later"};
    for (size_t i = 0; i < sizeof(alts) / sizeof(alts[0]); ++i)
    {
        char hex[64] = "/Alt <FEFF";
        for (const char *c = alts[i]; *c; ++c)
        {
            snprintf(hex + strlen(hex), sizeof(hex) - strlen(hex), "00%02X", (unsigned)*c);
        }
        strcat(hex, ">");
        const unsigned char *at = find_in(pdf.data, pdf.length, hex);
        CHECK(at && count(&pdf, hex) == 1);
        /* Read where it stands: inside its paragraph, or the link it is written in. */
        const unsigned char *element = at;
        while (element > pdf.data && memcmp(element, "/S /Figure /P ", 14))
        {
            --element;
        }
        unsigned parent = 0;
        CHECK(sscanf((const char *)element, "/S /Figure /P %u 0 R", &parent) == 1);
        char object[32];
        snprintf(object, sizeof(object), "\n%u 0 obj\n", parent);
        const unsigned char *owner = find_in(pdf.data, pdf.length, object);
        CHECK(owner);
        const char *role = i == 3 ? "/S /Link " : "/S /P ";
        const unsigned char *s_at = find_in(owner, pdf.length - (size_t)(owner - pdf.data), "/S /");
        CHECK(s_at && !memcmp(s_at, role, strlen(role)));
    }
    /* The same words in the text, the same paint. */
    CHECK(count(&pdf, "/S /P ") == count(&plain, "/S /P ") &&
          shown_codes(&pdf) == shown_codes(&plain));
    bytes_free(&pdf);
    bytes_free(&plain);
    puts(
        "PASS an object in its line with alternative text is a Figure among its paragraph's or "
        "link's text, its picture and its U+FFFC marked, boxed where it paints; a group, an image, "
        "an artwork's use, a margin note and Lua's alike; with none, its paragraph's content");
    return true;
}

/* A figure's picture written directly (LANGUAGE §5, §8): a bare image at its file's size or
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
        const double centred = 0.5 + (4 - boxes[i][0]) / 2; /* In its 4in column. */
        CHECK(x > centred - 0.001 && x < centred + 0.001);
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
         "object anchored off its line stands alone"},
        {"\\paginate(t){\\figure{\\image(\"resources/gradient.png\",width:1in,height:1in)}}\n",
         "takes width or height to scale it, not both"},
        {"\\artwork(m){\\rectangle(width:1in,height:1in,fill:black)}\n"
         "\\paginate(t){\\figure{\\m(width:1in,fit:contain)}}\n",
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
    /* A call to no command stands in as its bytes, which a figure's picture cannot be: the figure
     * stands in for it, the problem listed at the call. */
    static const char unknown[] = "\\paginate(t){Before.\n\n\\figure{\\nosuch}\n\nAfter.}\n";
    CHECK(compile_as(unknown, "picture-unknown", ".pdf", "") == 3);
    {
        char err[1024];
        snprintf(err, sizeof(err), "%s/picture-unknown.err", work);
        bytes message = {0};
        CHECK(read_file(err, &message));
        CHECK(find_in(message.data, message.length, ":3:9: no command has this name"));
        bytes_free(&message);
    }
    CHECK(compile_as(unknown, "picture-unknown-allowed", ".pdf", "--allow-problems") == 0);
    puts("PASS figure pictures: a bare image and an artwork's use as the picture, captions read "
         "as written, anchored objects tagged by their alt; a call to no command as the picture "
         "stands in with its figure");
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

/* Objects at their column's top or bottom (LANGUAGE §5): a figure anchored `top` stands at its
 * column's top with its caption, the text written before it below them; one anchored `bottom` at
 * its foot, the text after it moving up; two at the top stack in order; one that does not fit
 * where its anchor line falls goes on with that line to the next column, leaving the column short;
 * one taller than a column is refused (overset); a first line of more leading than the text's
 * stays where it is; and they are refused with footnotes, balance, in a note, in a cell, inside a
 * line, on a table and where they would move the lines of a shaped frame, which then keeps its
 * text, the object at its line. */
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
        CHECK(x > 1.999 && x < 2.001 && y > 0.499 && y < 0.501); /* Centred in its column. */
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
    /* Where a column opens with a line of more leading than the text's, the object goes to the foot
     * and that line stands as it would without it. */
    {
#define EDGE_LEADING \
    "\\document(font-size:12pt,leading:14pt,space-after:4pt)\n" EDGE_PAGE \
    "\\block(leading:28pt){Words before.}\n\n"
        bytes svg = {0}, above = {0};
        CHECK(output_of(EDGE_LEADING EDGE_GROUP(",anchor:bottom") "\n\nWords after.}\n",
                        "edge-leading", ".svg", "--format svg", &svg));
        CHECK(output_of(EDGE_LEADING "Words after.}\n", "edge-leading-none", ".svg", "--format svg",
                        &above));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y, here, there;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        CHECK(y > 2.499 && y < 2.501);
        CHECK(glyph_baseline(&svg, svg.data, &here) && glyph_baseline(&above, above.data, &there) &&
              here > there - 0.000001 && here < there + 0.000001);
        bytes_free(&svg);
        bytes_free(&above);
#undef EDGE_LEADING
    }
    /* In a shaped frame it goes to the top where every line it moves is as wide as the frame. */
#define EDGE_NOTCH \
    "\\page(p,width:5in,height:4in){\\frame(x:0.5in,y:0.5in,shape:\\path{\\to(x:0in,y:0in) " \
    "\\to(x:4in,y:0in) \\to(x:4in,y:2in) \\to(x:2in,y:2in) \\to(x:2in,y:3in) " \
    "\\to(x:0in,y:3in) \\close}){Words before.\n\n"
    {
        bytes svg = {0};
        CHECK(output_of(EDGE_NOTCH EDGE_GROUP(",anchor:top") "\n\nWords after.}}\n", "edge-notch",
                        ".svg", "--format svg", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        CHECK(y > 0.499 && y < 0.501);
        bytes_free(&svg);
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
    /* Higher than any column, an object at a column's edge stands from the top of the next one,
     * past its foot, and its anchor line goes on in the one after. */
    for (size_t bottom = 0; bottom < 2; ++bottom)
    {
        char source[1024];
        snprintf(
            source, sizeof(source),
            "\\page(p,width:5in,height:7in){\n"
            "  \\frame(a,x:0.5in,y:0.5in,width:4in,height:1in)\n"
            "  \\frame(b,x:0.5in,y:2in,width:4in,height:1in)\n"
            "  \\frame(c,x:0.5in,y:5in,width:4in,height:1in)\n"
            "}\n"
            "\\story(s,through:[a,b,c]){A.\n\n\\group(width:1in,height:2in,anchor:%s,alt:\"A\"){"
            "\\image(\"resources/gradient.png\")}\n\nB.}\n",
            bottom ? "bottom" : "top");
        bytes svg = {0};
        CHECK(output_of(source, "edge-higher", ".svg", "--format svg --allow-problems", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x = 0, y = 0;
        drawn_glyph drawn[8];
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        const size_t glyphs = drawn_glyphs(&svg, drawn, 8);
        const long long inch = 4294967296LL;
        if (y < 1.999 || y > 2.001 || glyphs != 4 || drawn[1].block > 2 * inch ||
            drawn[2].block < 5 * inch)
            fprintf(stderr, "edge-higher: the picture at %f, %zu glyphs\n", y, glyphs);
        CHECK(y > 1.999 && y < 2.001 && glyphs == 4 && drawn[1].block < 2 * inch &&
              drawn[2].block > 5 * inch);
        bytes_free(&svg);
    }
    static const char *const refused[] = {
        /* Taller than its column: no column holds it with its anchor line, a problem (3091). */
        EDGE_PAGE "A.\n\n\\group(width:1in,height:3.5in,anchor:top){\\image(\"resources/"
                  "gradient.png\")}\n\nB.}\n",
        /* Beside footnotes, in columns that balance, in a footnote, in a table's cell, inside a
         * line, on a table. */
        EDGE_PAGE "A\\footnote{N}.\n\n" EDGE_GROUP(",anchor:top") "\n\nB.}\n",
        "\\paginate(t,width:5in,height:4in,margin:0.5in,columns:2,column-balance:true){A."
        "\n\n" EDGE_GROUP(",anchor:top") "\n\nB.}\n",
        EDGE_PAGE "A\\footnote{N.\n\n" EDGE_GROUP(",anchor:bottom") "\n\nM.}.}\n",
        EDGE_PAGE "\\table{\\row{\\cell{A.\n\n" EDGE_GROUP(",anchor:top") "\n\nB.} | c}}}\n",
        EDGE_PAGE "A " EDGE_GROUP(",anchor:top") " B.}\n",
        EDGE_PAGE "\\table(anchor:top){\\row{a | b}}}\n",
        EDGE_PAGE "\\table(header-rows:1){\\row{a | b}\n\\row{c | d}}\n\n" EDGE_GROUP(
            ",anchor:top") "\n\nB.}\n",
        /* At the foot of a shape narrower there. */
        EDGE_NOTCH EDGE_GROUP(",anchor:bottom") "\n\nWords after.}}\n",
    };
    static const char *const says[] = {"no column from here on has room for this",
                                       "plain columns",
                                       "plain columns",
                                       "is placed from no footnote",
                                       "written in a table's cell is not implemented",
                                       "an object anchored off its line stands alone on its lines",
                                       "this anchor does not place this object",
                                       "plain columns",
                                       "in a shaped frame or on a path"};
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
    /* All of the shape's text stands, and the object where it is written. */
    {
        bytes svg = {0};
        CHECK(output_of(EDGE_NOTCH EDGE_GROUP(",anchor:bottom") "\n\nWords after.}}\n",
                        "edge-notch-foot", ".svg", "--format svg --allow-problems", &svg));
        const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
        double x, y, before;
        CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", &x, &y) == 2);
        CHECK(glyph_baseline(&svg, svg.data, &before) && y > before && y < 1);
        bytes_free(&svg);
    }
#undef EDGE_NOTCH
#undef EDGE_PAGE
#undef EDGE_GROUP
    puts("PASS objects at a column's top and bottom: placed there with their captions, stacked, "
         "taken on with their anchor line, the text kept in order; overset and first-cut cases "
         "refused located");
    return true;
}

/* Margin notes (LANGUAGE §5): an object anchored `outside` or `inside` stands in the page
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
         * with a caption; with `align`. */
        MARGIN_PAGE "A.\n\n\\group(width:0.5in,height:3in,anchor:outside){\\image(\"resources/"
                    "gradient.png\")}\n\nB.}\n",
        MARGIN_PAGE "A.\n\n\\group(width:1in,height:0.5in,anchor:inside){\\image(\"resources/"
                    "gradient.png\")}\n\nB.}\n",
        MARGIN_PAGE "A.\n\n" MARGIN_NOTE(",anchor:outside") "}\n",
        MARGIN_PAGE "A.\n\n\\figure(anchor:outside){" MARGIN_NOTE("") "\n\\caption{C.}}\n\nB.}\n",
        MARGIN_PAGE "A.\n\n" MARGIN_NOTE(",anchor:outside,align:end") "\n\nB.}\n",
    };
    static const char *const says[] = {"a margin note stands", "a margin note stands",
                                       "a margin note stands", "has no caption",
                                       "does not take this value"};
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

static double apart_by(double a, double b)
{
    return a > b ? a - b : b - a;
}

/* The first `<image` of an SVG output: its x and y in inches. */
static bool first_image(const char *source, const char *name, double *x, double *y)
{
    bytes svg = {0};
    CHECK(output_of(source, name, ".svg", "--format svg", &svg));
    const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
    const bool read =
        painted && sscanf((const char *)painted, "<image x=\"%lf\" y=\"%lf\"", x, y) == 2;
    bytes_free(&svg);
    return read;
}

/* An object at its column's top or bottom, or in a page margin, is placed from any text it is
 * written in (LANGUAGE "Where blocks stand"): a list item's, a paragraph box's, a note's, a
 * cell's. An item opening with one has its marker on its first line of text; a paragraph box
 * paints around the text that stays in it, not around the object at the column's edge. */
static bool edges_where_blocks_stand(void)
{
#define EDGE_PAGE "\\paginate(t,width:5in,height:4in,margin:0.5in){"
#define EDGE_GROUP(options) \
    "\\group(width:1in,height:1in,fit:stretch,alt:\"A\"" options \
    "){\\image(\"resources/gradient.png\")}"
#define MARGIN_PAGE "\\paginate(t,width:5in,height:4in,margin:0.75in){"
#define MARGIN_NOTE(options) \
    "\\group(width:0.5in,height:0.5in,fit:stretch,alt:\"A\"" options \
    "){\\image(\"resources/gradient.png\")}"
    double x = 0, y = 0;
    /* An item opening with an object at the column's top: the object there, the item's marker
     * and first line together below it. */
    static const char opening[] = EDGE_PAGE "Before.\n\n\\list(kind:numbered){\\item{" EDGE_GROUP(
        ",anchor:top") "\n\nFirst.}\n\\item{Second.}}}\n";
    bytes pdf = {0};
    CHECK(output_of(opening, "edge-item-top", ".pdf", "", &pdf));
    bytes_free(&pdf);
    CHECK(first_image(opening, "edge-item-top-image", &x, &y) && apart_by(y, 0.5) < 1e-6);
    bytes boxes = {0};
    CHECK(pdftotext_read("-bbox", "edge-item-top", &boxes));
    word_box marker, first, before;
    CHECK(word_at(&boxes, "1.", &marker) && word_at(&boxes, "First.", &first) &&
          word_at(&boxes, "Before.", &before));
    CHECK(apart_by(marker.top, first.top) < 0.01 && before.top > 108 && first.top > before.top);
    bytes_free(&boxes);
    /* An item's object at the column's foot, written after its text. */
    CHECK(first_image(EDGE_PAGE "\\list{\\item{A.\n\n" EDGE_GROUP(",anchor:bottom") "\n\nB.}}}\n",
                      "edge-item-bottom", &x, &y));
    CHECK(apart_by(y, 2.5) < 1e-6);
    /* A paragraph box with an object at the column's top paints below the object. */
    {
        static const char boxed[] = "\\style(boxed,fill:(r:230,g:230,b:250),inset:6pt)\n" EDGE_PAGE
                                    "\\block(boxed){A.\n\n" EDGE_GROUP(",anchor:top") "\n\nB.}}\n";
        bytes svg = {0};
        CHECK(output_of(boxed, "edge-box-top", ".svg", "--format svg", &svg));
        const unsigned char *box = find_in(svg.data, svg.length, " 230 230 250\" d=\"M ");
        double left = 0, top = 0;
        CHECK(box && sscanf((const char *)box, " 230 230 250\" d=\"M %lf %lf", &left, &top) == 2);
        CHECK(apart_by(left, 0.5) < 1e-6 && top > 1.5);
        bytes_free(&svg);
        CHECK(first_image(boxed, "edge-box-top-image", &x, &y) && apart_by(y, 0.5) < 1e-6);
    }
    /* Margin notes from an item's own lines, a note's text and a cell's, each in the right
     * margin. */
    static const char *const margins[] = {
        MARGIN_PAGE "\\list{\\item{A.\n\n" MARGIN_NOTE(",anchor:outside") "\n\nB.}}}\n",
        MARGIN_PAGE "A\\footnote{N" MARGIN_NOTE(",anchor:outside") " here.}.}\n",
        MARGIN_PAGE "\\table{\\row{A" MARGIN_NOTE(",anchor:outside") " cell | c}}}\n",
    };
    for (size_t i = 0; i < sizeof(margins) / sizeof(margins[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "margin-site-%zu", i);
        CHECK(first_image(margins[i], name, &x, &y));
        if (x < 4.25)
            fprintf(stderr, "%s: x %f\n", name, x);
        CHECK(x > 4.25);
    }
#undef EDGE_PAGE
#undef EDGE_GROUP
#undef MARGIN_PAGE
#undef MARGIN_NOTE
    puts("PASS objects at a column's edge and margin notes from items, boxes, notes and cells");
    return true;
}

/* The first `<image` painted from `from` on: its x and y in inches. */
static const unsigned char *image_at(const bytes *svg, const unsigned char *from, double *x,
                                     double *y)
{
    const unsigned char *at = find_in(from, svg->length - (size_t)(from - svg->data), "<image ");
    return at && sscanf((const char *)at, "<image x=\"%lf\" y=\"%lf\"", x, y) == 2 ? at : NULL;
}

/* Every glyph of `a` painted where `b` paints it, in order, `b` drawing `extra` more: an object's
 * cluster in its line holds a space's glyph that advances nothing, painted where it stands (and
 * so where the glyph after it is: the scan takes the first of two at one place as the extra). */
static bool same_glyph_places(const bytes *a, const bytes *b, size_t extra)
{
    const unsigned char *x = a->data, *y = b->data;
    size_t n = 0, skipped = 0;
    for (;;)
    {
        x = find_in(x, a->length - (size_t)(x - a->data), "<use href=\"#g");
        y = find_in(y, b->length - (size_t)(y - b->data), "<use href=\"#g");
        if (!x || !y)
        {
            return !x && !y && n && skipped == extra;
        }
        const unsigned char *xt = find_in(x, a->length - (size_t)(x - a->data), "transform=");
        const unsigned char *yt = find_in(y, b->length - (size_t)(y - b->data), "transform=");
        const unsigned char *xe = xt ? memchr(xt, '>', a->length - (size_t)(xt - a->data)) : NULL;
        const unsigned char *ye = yt ? memchr(yt, '>', b->length - (size_t)(yt - b->data)) : NULL;
        if (!xe || !ye)
        {
            return false;
        }
        /* Its place to a millionth of an inch: SVG prints each in inches to nine places, from
         * runs the object splits. */
        double p[6], q[6];
        if (sscanf((const char *)xt, "transform=\"matrix(%lf %lf %lf %lf %lf %lf", &p[0], &p[1],
                   &p[2], &p[3], &p[4], &p[5]) != 6 ||
            sscanf((const char *)yt, "transform=\"matrix(%lf %lf %lf %lf %lf %lf", &q[0], &q[1],
                   &q[2], &q[3], &q[4], &q[5]) != 6)
        {
            return false;
        }
        bool same = true;
        for (size_t k = 0; k < 6; ++k)
        {
            same &= p[k] - q[k] < 0.000001 && q[k] - p[k] < 0.000001;
        }
        if (!same)
        {
            if (++skipped > extra)
            {
                return false;
            }
            y = ye;
            continue;
        }
        x = xe;
        y = ye;
        ++n;
    }
}

/* A margin note written in a line of text (LANGUAGE §5) stands beside that line, its top at
 * the line's, as one on lines of its own stands beside the line after it; it moves no text (every
 * glyph where it is with no note, its line's breaks too), two in one line stack a gutter apart, one
 * in a line on a left page of a bound document goes to that page's outside, the left margin, and
 * one that cannot stand there is refused at the note. */
static bool margin_notes_in_lines(void)
{
#define LINE_PAGE "\\paginate(t,width:5in,height:4in,margin:0.75in){"
#define LINE_NOTE \
    "\\group(width:0.5in,height:0.25in,fit:stretch,anchor:outside){\\image(\"resources/" \
    "gradient.png\")}"
    bytes plain = {0}, own = {0}, first = {0}, third = {0};
    CHECK(output_of(LINE_PAGE "Words before.\n\nOne\\newline()Two\\newline()Three more.}\n",
                    "line-note-none", ".svg", "--format svg", &plain));
    /* Beside the line after it, on lines of its own; beside its own line, the same line. */
    CHECK(output_of(LINE_PAGE "Words before.\n\n" LINE_NOTE
                              "\n\nOne\\newline()Two\\newline()Three more.}\n",
                    "line-note-own", ".svg", "--format svg", &own));
    CHECK(output_of(LINE_PAGE "Words before.\n\nOne" LINE_NOTE
                              "\\newline()Two\\newline()Three more.}\n",
                    "line-note-first", ".svg", "--format svg", &first));
    CHECK(output_of(LINE_PAGE "Words before.\n\nOne\\newline()Two\\newline()Three" LINE_NOTE
                              " more.}\n",
                    "line-note-third", ".svg", "--format svg", &third));
    double x0, y0, x1, y1, x3, y3;
    CHECK(image_at(&own, own.data, &x0, &y0) && image_at(&first, first.data, &x1, &y1) &&
          image_at(&third, third.data, &x3, &y3));
    CHECK(x0 > 4.25 && x1 > x0 - 0.000001 && x1 < x0 + 0.000001 && y1 > y0 - 0.000001 &&
          y1 < y0 + 0.000001 && x3 > x0 - 0.000001 && x3 < x0 + 0.000001);
    CHECK(same_glyph_places(&plain, &first, 1) && same_glyph_places(&plain, &third, 1) &&
          same_glyph_places(&plain, &own, 0));
    /* A captionless figure written there stands there as the group does. */
    {
        bytes figure = {0};
        CHECK(output_of(LINE_PAGE
                        "Words before.\n\nOne\\figure(anchor:outside){"
                        "\\group(width:0.5in,height:0.25in,fit:stretch){\\image(\"resources/"
                        "gradient.png\")}}\\newline()Two\\newline()Three more.}\n",
                        "line-note-figure", ".svg", "--format svg", &figure));
        double xf, yf;
        CHECK(image_at(&figure, figure.data, &xf, &yf) && xf > x1 - 0.000001 &&
              xf < x1 + 0.000001 && yf > y1 - 0.000001 && yf < y1 + 0.000001 &&
              same_glyph_places(&plain, &figure, 1));
        bytes_free(&figure);
    }
    /* Two lines below the first: the third line's baseline less the first's. */
    double baselines[16];
    size_t lines = 0;
    for (const unsigned char *g = plain.data; lines < 16;)
    {
        double y;
        if (!glyph_baseline(&plain, g, &y))
        {
            break;
        }
        if (!lines || y > baselines[lines - 1] + 0.000001)
        {
            baselines[lines++] = y;
        }
        g = find_in(g, plain.length - (size_t)(g - plain.data), "transform=\"matrix(") + 1;
    }
    CHECK(lines == 4); /* Words before; One; Two; Three more. */
    const double pitch = baselines[3] - baselines[1];
    CHECK(y3 > y1 + pitch - 0.000001 && y3 < y1 + pitch + 0.000001);
    bytes_free(&own);
    bytes_free(&third);
    /* No part of its text's breaks: written before a comma where the line would end, the text
     * breaks as without it (the comma never starts a line), every glyph in its place. */
    {
#define BREAK_TEXT(note) \
    "\\paginate(t,width:2.25in,height:7in,margin:0.6in){Words of text and the mark" note \
    ", and Ta. Wave AV more words here, of text and others, and then a few more words.}\n"
        bytes none = {0}, noted = {0};
        CHECK(output_of(BREAK_TEXT(""), "line-note-break-none", ".svg", "--format svg", &none));
        CHECK(output_of(BREAK_TEXT("\\group(width:0.2in,height:0.2in,fit:stretch,anchor:outside){"
                                   "\\image(\"resources/gradient.png\")}"),
                        "line-note-break", ".svg", "--format svg", &noted));
#undef BREAK_TEXT
        CHECK(same_glyph_places(&none, &noted, 1));
        bytes_free(&none);
        bytes_free(&noted);
    }
    /* Two in one line: the second a gutter (4mm) below the first. */
    {
        bytes two = {0};
        CHECK(output_of(LINE_PAGE "Words before.\n\nOne" LINE_NOTE LINE_NOTE
                                  "\\newline()Two\\newline()Three more.}\n",
                        "line-note-two", ".svg", "--format svg", &two));
        double xa, ya, xb, yb;
        const unsigned char *a = image_at(&two, two.data, &xa, &ya);
        CHECK(a && image_at(&two, a + 1, &xb, &yb));
        CHECK(ya > y1 - 0.000001 && ya < y1 + 0.000001 && xb > xa - 0.000001 &&
              xb < xa + 0.000001 && yb > ya + 0.25 + 20.0 / 127 - 0.000001 &&
              yb < ya + 0.25 + 20.0 / 127 + 0.000001);
        CHECK(same_glyph_places(&plain, &two, 2));
        bytes_free(&two);
    }
    bytes_free(&first);
    bytes_free(&plain);
    /* In a line on a left page of a bound document: the outside there is the left margin. */
    {
        bytes svg = {0};
        CHECK(output_of("\\document(binding:left,first-page:left)\n" LINE_PAGE
                        "Words before.\n\nOne\\newline()Two" LINE_NOTE " more.}\n",
                        "line-note-left-page", ".svg", "--format svg", &svg));
        double x, y;
        CHECK(image_at(&svg, svg.data, &x, &y) && x < 0.75 - 0.5);
        bytes_free(&svg);
    }
    /* Taller than the page allows below its line: refused at the note. */
    {
        static const char refused[] =
            LINE_PAGE "Words before.\n\nOne\\newline()Two\\newline()Three\\group(width:0.5in,"
                      "height:3in,anchor:outside){\\image(\"resources/gradient.png\")} more.}\n";
        CHECK(compile_as(refused, "line-note-refused", ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/line-note-refused.err", work);
        bytes message = {0};
        CHECK(read_file(err, &message));
        CHECK(find_in(message.data, message.length, "a margin note stands") &&
              find_in(message.data, message.length, ":3:32:"));
        bytes_free(&message);
    }
#undef LINE_NOTE
#undef LINE_PAGE
    puts("PASS a margin note in a line stands beside it, moving no text, stacked, on its page's "
         "outside; refused at the note where it cannot stand");
    return true;
}

/* A free object (`anchor: free`, LANGUAGE "Anchored objects") stands its top left at the left
 * edge of its anchor line's column and that line's top, moved by its `x` and `y`, and moves no
 * text: on lines of its own and first in its paragraph it stands by the paragraph's first line,
 * written after text by the line holding it, in a second column by that column's edge; a wrap,
 * written, moves the text round where it stands. */
static bool free_objects(void)
{
#define FREE_PAGE "\\paginate(t,width:5in,height:4in,margin:0.75in){"
#define FREE_TEXT "One\\newline()Two\\newline()Three more.}\n"
#define FREE_OBJECT(place) \
    "\\group(width:0.5in,height:0.25in,fit:stretch,anchor:free" place "){\\image(\"resources/" \
    "gradient.png\")}"
    bytes plain = {0}, own = {0}, first = {0}, second = {0}, moved = {0};
    CHECK(output_of(FREE_PAGE "Words before.\n\n" FREE_TEXT, "free-none", ".svg", "--format svg",
                    &plain));
    CHECK(output_of(FREE_PAGE "Words before.\n\n" FREE_OBJECT("") "\n\n" FREE_TEXT, "free-own",
                    ".svg", "--format svg", &own));
    CHECK(output_of(FREE_PAGE "Words before.\n\n" FREE_OBJECT("") FREE_TEXT, "free-first", ".svg",
                    "--format svg", &first));
    CHECK(output_of(
        FREE_PAGE "Words before.\n\nOne\\newline()" FREE_OBJECT("") "Two\\newline()Three more.}\n",
        "free-second", ".svg", "--format svg", &second));
    CHECK(output_of(FREE_PAGE "Words before.\n\n" FREE_OBJECT(",x:1.5in,y:-0.125in") FREE_TEXT,
                    "free-moved", ".svg", "--format svg", &moved));
    double x0, y0, x1, y1, x2, y2, xm, ym;
    CHECK(image_at(&own, own.data, &x0, &y0) && image_at(&first, first.data, &x1, &y1) &&
          image_at(&second, second.data, &x2, &y2) && image_at(&moved, moved.data, &xm, &ym));
    /* At the column's left edge, by the line "One", below the line before it. */
    CHECK(x0 > 0.75 - 0.000001 && x0 < 0.75 + 0.000001 && y0 > 0.75 + 0.1);
    CHECK(x1 > x0 - 0.000001 && x1 < x0 + 0.000001 && y1 > y0 - 0.000001 && y1 < y0 + 0.000001);
    CHECK(xm > x0 + 1.5 - 0.000001 && xm < x0 + 1.5 + 0.000001 && ym > y0 - 0.125 - 0.000001 &&
          ym < y0 - 0.125 + 0.000001);
    /* No text moves: every glyph where it stands without one (an object in its line adds its
     * cell's glyph). */
    CHECK(same_glyph_places(&plain, &own, 0) && same_glyph_places(&plain, &first, 0) &&
          same_glyph_places(&plain, &moved, 0) && same_glyph_places(&plain, &second, 1));
    /* Written after text, by the line holding it: one line pitch below the first line's. */
    double baselines[8];
    size_t lines = 0;
    for (const unsigned char *g = plain.data; lines < 8;)
    {
        double y;
        if (!glyph_baseline(&plain, g, &y))
        {
            break;
        }
        if (!lines || y > baselines[lines - 1] + 0.000001)
        {
            baselines[lines++] = y;
        }
        g = find_in(g, plain.length - (size_t)(g - plain.data), "transform=\"matrix(") + 1;
    }
    CHECK(lines == 4);
    const double pitch = baselines[2] - baselines[1];
    CHECK(x2 > x0 - 0.000001 && x2 < x0 + 0.000001 && y2 > y0 + pitch - 0.000001 &&
          y2 < y0 + pitch + 0.000001);
    bytes_free(&own);
    bytes_free(&first);
    bytes_free(&second);
    bytes_free(&moved);
    /* In a second column, from that column's left edge: 0.75in + 1.5in + 0.5in. */
    {
        bytes columns = {0};
        CHECK(output_of("\\paginate(t,width:5in,height:4in,margin:0.75in,columns:2,gutter:0.5in){"
                        "Words before.\\break(column)" FREE_OBJECT("") "Two more.}\n",
                        "free-column", ".svg", "--format svg", &columns));
        double x, y;
        CHECK(image_at(&columns, columns.data, &x, &y) && x > 2.75 - 0.000001 &&
              x < 2.75 + 0.000001 && y > 0.75 - 0.000001 && y < 0.75 + 0.000001);
        bytes_free(&columns);
    }
    /* With a wrap, the text goes round it where it stands; without, it stands in front. */
    {
        bytes wrapped = {0};
        CHECK(output_of(FREE_PAGE "Words before.\n\n" FREE_OBJECT(",wrap:bounds") FREE_TEXT,
                        "free-wrap", ".svg", "--format svg", &wrapped));
        CHECK(!same_glyph_places(&plain, &wrapped, 0));
        bytes_free(&wrapped);
    }
    /* Written last in its text, by its own line: an empty text's column top. */
    {
        bytes alone = {0};
        CHECK(output_of(FREE_PAGE FREE_OBJECT(",x:0.25in,y:0.5in") "}\n", "free-alone", ".svg",
                        "--format svg", &alone));
        double x, y;
        CHECK(image_at(&alone, alone.data, &x, &y) && x > 1 - 0.000001 && x < 1 + 0.000001 &&
              y > 1.25 - 0.000001 && y < 1.25 + 0.000001);
        bytes_free(&alone);
    }
    bytes_free(&plain);
#undef FREE_OBJECT
#undef FREE_TEXT
#undef FREE_PAGE
    puts("PASS a free object stands from its anchor line's column edge and top, moved by x and y, "
         "moving no text but by its wrap");
    return true;
}

/* Each object written in text is painted named for the editor (`data-object`, its story and index
 * among the story's figures), and a free one with what Select may do with it (`data-free`): size a
 * shape drawn directly, an image, a use and a group, whose own options size what they draw; only
 * move a path, which its points do. One in its line is named but not free. A group fitting a use
 * scales it into its box as a page's group does (LANGUAGE "Figures"): the 3 mm artwork stretched
 * to 1 in by 0.25 in. */
static bool free_objects_named(void)
{
    static const char document[] =
        "\\artwork(pic){\\rectangle(width: 3mm, height: 3mm, fill: black)}\n"
        "\\paginate(t,width:5in,height:4in,margin:0.75in){"
        "\\rectangle(anchor: free, width: 1in, height: 0.5in, fill: black)"
        "\\group(anchor: free, x: 1in){\\rectangle(width: 1in, height: 0.5in, fill: black)}"
        "\\pic(anchor: free, x: 2in)"
        "\\path(anchor: free, y: 1in, stroke: black){\\to(x: 1in, y: 0.5in)}"
        "\\image(\"resources/gradient.png\", anchor: free, x: 3in, width: 0.5in)"
        "\\group(anchor: free, y: 2in, width: 0.5in, height: 0.25in){"
        "\\image(\"resources/gradient.png\")}"
        "\\group(anchor: free, y: 2.5in, width: 1in, height: 0.25in, fit: stretch){\\pic}"
        "Words \\pic more.}\n";
    static const char *const named[] = {"data-object=\"t 0\" data-free=\"size\"",
                                        "data-object=\"t 1\" data-free=\"size\"",
                                        "data-object=\"t 2\" data-free=\"size\"",
                                        "data-object=\"t 3\" data-free=\"move\"",
                                        "data-object=\"t 4\" data-free=\"size\"",
                                        "data-object=\"t 5\" data-free=\"size\"",
                                        "data-object=\"t 6\" data-free=\"size\"",
                                        "matrix(8.466666667 0.000000000 0.000000000 2.116666667 ",
                                        "data-object=\"t 7\" transform"};
    bytes svg = {0};
    CHECK(output_of(document, "free-named", ".svg", "--format svg", &svg));
    for (size_t i = 0; i < sizeof(named) / sizeof(*named); ++i)
    {
        if (!find_in(svg.data, svg.length, named[i]))
        {
            fprintf(stderr, "not painted: %s\n", named[i]);
            bytes_free(&svg);
            return false;
        }
    }
    bytes_free(&svg);
    puts("PASS each object in text is painted named, a free one sized by Select only where its "
         "own options size what it draws, and a group in text fits its use");
    return true;
}

/* How many glyphs `svg` paints. */
static size_t glyphs_painted(const bytes *svg)
{
    size_t n = 0;
    for (const unsigned char *g = svg->data;
         (g = find_in(g, svg->length - (size_t)(g - svg->data), "<use href=\"#g")); ++g)
    {
        ++n;
    }
    return n;
}

/* A margin note in its line between letters (LANGUAGE §5) is shaped with the text either side
 * of it, so a kern across it applies as without it: `T`, a note, `a` sets every glyph where `Ta`
 * does (Tinos kerns `Ta`, `AV` and `y.`), in a line's middle, in a line beginning at an unsafe
 * break just before the `T` or the `A` (the reshape reads across the note), on the line a word
 * hyphenated before a note ends (its right side reads across it) and on the line a word after a
 * note ends hyphenated (its left side reads back across it). Ligatures are not formed across
 * a note: Source Serif's `fi` with a note between sets `f` and `i` apart, as before. */
static bool kern_across_notes(void)
{
#define KERN_NOTE \
    "\\group(width:0.2in,height:0.2in,anchor:outside){" \
    "\\rectangle(width:0.2in,height:0.2in,fill:black)}"
#define KERN_PAGE(width) "\\paginate(t,width:" width ",height:4in,margin:0.75in){"
#define KERN_HYPHEN "\\style(basic,hyphenate:true)\n\\document(style:basic)\n"
#define KERN_OPTICAL "\\style(basic,kerning:optical)\n\\document(style:basic)\n"
#define KERN_LINE "\\style(basic,composer:line)\n\\document(style:basic)\n"

    static const struct
    {
        const char *name, *plain, *noted;
        size_t notes;
    } cases[] = {
        {"kern-middle", KERN_PAGE("5in") "Words Ta and AV, every day. More.}\n",
         KERN_PAGE("5in") "Words T" KERN_NOTE "a and A" KERN_NOTE "V, every day" KERN_NOTE
                          ". More.}\n",
         3},
        /* The second line begins at `T` (a space before it kerns): reshaped across the note. */
        {"kern-line-start", KERN_PAGE("2.7in") "Words and more Ta, then words and AV.}\n",
         KERN_PAGE("2.7in") "Words and more T" KERN_NOTE "a, then words and A" KERN_NOTE "V.}\n",
         2},
        /* The third line is `AV.`. */
        {"kern-line-start-last", KERN_PAGE("2.8in") "Words and more Ta, then words and AV.}\n",
         KERN_PAGE("2.8in") "Words and more T" KERN_NOTE "a, then words and A" KERN_NOTE "V.}\n",
         2},
        /* `Wednes-` ends the third line; `day` and its note before the full stop begin the next. */
        {"kern-hyphen",
         KERN_HYPHEN KERN_PAGE("2.3in") "Words and every Wednesday. Then everyday "
                                        "words of today.}\n",
         KERN_HYPHEN KERN_PAGE("2.3in") "Words and every Wednesday" KERN_NOTE
                                        ". Then everyday words of today.}\n",
         1},
        /* `more Ta-` ends the second line, `T`, a note, `a` and the hyphen: its left side reads
         * back across the note to the `T`. */
        {"kern-hyphen-left", KERN_LINE KERN_PAGE("2.22in") "Words and more Ta\\-ble words.}\n",
         KERN_LINE KERN_PAGE("2.22in") "Words and more T" KERN_NOTE "a\\-ble words.}\n", 1},
        /* Optical kerning pairs the letters either side of the note as well. */
        {"kern-optical", KERN_OPTICAL KERN_PAGE("5in") "Words Ta and AV, every day. Wove Tov.}\n",
         KERN_OPTICAL KERN_PAGE("5in") "Words T" KERN_NOTE "a and A" KERN_NOTE
                                       "V, every day" KERN_NOTE ". Wo" KERN_NOTE "ve T" KERN_NOTE
                                       "ov.}\n",
         5},
        {"kern-optical-line-start",
         KERN_OPTICAL KERN_PAGE("2.7in") "Words and more Ta, then words and AV.}\n",
         KERN_OPTICAL KERN_PAGE("2.7in") "Words and more T" KERN_NOTE
                                         "a, then words and A" KERN_NOTE "V.}\n",
         2},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char name[64];
        bytes plain = {0}, noted = {0};
        snprintf(name, sizeof(name), "%s-plain", cases[i].name);
        CHECK(output_of(cases[i].plain, name, ".svg", "--format svg", &plain));
        snprintf(name, sizeof(name), "%s-noted", cases[i].name);
        CHECK(output_of(cases[i].noted, name, ".svg", "--format svg", &noted));
        if (!same_glyph_places(&plain, &noted, cases[i].notes))
        {
            fprintf(stderr, "%s: glyphs not where the text without notes sets them\n",
                    cases[i].name);
        }
        CHECK(same_glyph_places(&plain, &noted, cases[i].notes));
        bytes_free(&plain);
        bytes_free(&noted);
    }
    /* A ligature across a note: each side shaped apart, the note's glyph between them. */
    {
        char dir[1100], command[4096], extra[1200];
        snprintf(dir, sizeof(dir), "%s/kern-ligature", work);
        snprintf(command, sizeof(command),
                 "mkdir -p '%s/fonts' && cp '%s/tests/fonts/source-serif/SourceSerif4-Regular.otf' "
                 "'%s/fonts/serif.otf'",
                 dir, root, dir);
        CHECK(run(command) == 0);
        snprintf(extra, sizeof(extra), "--library-root '%s' --format svg", dir);
#define SERIF_PAGE \
    "\\font(\"Source Serif 4\",file:\"fonts/serif.otf\")\n" \
    "\\style(basic,font-family:\"Source Serif " \
    "4\",font-size:12pt)\n\\document(style:basic)\n" KERN_PAGE("5in")
        bytes joined = {0}, apart = {0};
        CHECK(output_of(SERIF_PAGE "fi}\n", "kern-ligature-plain", ".svg", extra, &joined));
        CHECK(output_of(SERIF_PAGE "f" KERN_NOTE "i}\n", "kern-ligature-noted", ".svg", extra,
                        &apart));
#undef SERIF_PAGE
        CHECK(glyphs_painted(&joined) == 1 && glyphs_painted(&apart) == 3);
        bytes_free(&joined);
        bytes_free(&apart);
    }
#undef KERN_LINE
#undef KERN_OPTICAL
#undef KERN_HYPHEN
#undef KERN_PAGE
#undef KERN_NOTE
    puts("PASS a kern across a margin note in its line applies as without it, at a line's start "
         "and either side of a hyphen too, optical kerning's as well; a ligature across one is "
         "not formed");
    return true;
}

/* One element-id namespace (LANGUAGE §12 "Names"): a heading, written or generated by Lua,
 * whose id a page, frame, story or paginate already names is a duplicate id, located at the
 * heading; with no such element it composes. */
static bool element_ids_shared(void)
{
#define IDS_PAGE \
    "\\page(x,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2in,height:1in){Text}}\n"

    static const struct
    {
        const char *name, *source, *at;
    } cases[] = {
        {"ids-page", IDS_PAGE "\\paginate(main){\\heading(x,level:1){Head}\n\nText.}\n", ":2:17:"},
        {"ids-frame", IDS_PAGE "\\paginate(main){\\heading(f,level:1){Head}\n\nText.}\n", ":2:17:"},
        {"ids-paginate", "\\paginate(main){\\heading(main,level:1){Head}\n\nText.}\n", ":1:17:"},
        {"ids-lua",
         "\\command(h,returns:blocks){ return doc.heading{id = 'x', level = 1, body = 'Gen'} "
         "}\n" IDS_PAGE "\\paginate(main){\\h\n\nText.}\n",
         ":3:17:"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        CHECK(compile_as(cases[i].source, cases[i].name, ".pdf", "--evaluate") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, cases[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, "another element already has this id") ||
            !find_in(message.data, message.length, cases[i].at))
        {
            fprintf(stderr, "%s: %.*s\n", cases[i].name, (int)message.length,
                    (const char *)message.data);
        }
        CHECK(find_in(message.data, message.length, "another element already has this id") &&
              find_in(message.data, message.length, cases[i].at));
        bytes_free(&message);
    }
    CHECK(compile_as(IDS_PAGE "\\paginate(main){\\heading(y,level:1){Head}\n\nText.}\n",
                     "ids-apart", ".pdf", "") == 0);
#undef IDS_PAGE
    puts("PASS a heading named like a page, a frame or a paginate, written or generated, is a "
         "duplicate id at the heading");
    return true;
}

/* Pages, frames, stories and paginates are `\\ref` targets (LANGUAGE §8, §12): a reference to
 * one shows its page, settled as page references are; `show: number` or `title` is refused at
 * the option, and an artwork's own ids are no targets, of a reference or a link. */
static bool element_references(void)
{
    static const char source[] =
        "\\page(cover,width:5in,height:4in){\\frame(box,x:1in,y:1in,width:3in,height:2in)}\n"
        "\\story(aside,through:[box]){Cover p\\ref(cover), main p\\ref(main,show:page), box "
        "p\\ref(box,show:page), long p\\ref(long), aside p\\ref(aside).}\n"
        "\\paginate(main,width:5in,height:4in){First.\n\n\\block(break-before:page){Second.}}\n"
        "\\paginate(long,width:5in,height:4in){Long.}\n";
    CHECK(compile_as(source, "element-refs", ".pdf", "") == 0);
    bytes text = {0};
    CHECK(pdftotext_read("", "element-refs", &text));
    /* Where the story's lines break is the composer's: the text is read as one run of words. */
    for (size_t k = 0; k < text.length; ++k)
    {
        text.data[k] = text.data[k] == '\n' ? ' ' : text.data[k];
    }
    const bool read = find_in(text.data, text.length, "Cover p1, main p2, box p1, long p4,") &&
                      find_in(text.data, text.length, "aside p1.");
    if (!read)
    {
        fprintf(stderr, "%.*s\n", (int)text.length, (const char *)text.data);
    }
    CHECK(read);
    bytes_free(&text);
    /* Lua's doc.ref reads the same pages (parity with the source form). */
    static const char lua[] =
        "\\command(see,returns:inline){ return doc.ref{target = 'cover'} }\n"
        "\\command(seebox,returns:inline){ return doc.ref{target = 'box'} }\n"
        "\\page(cover,width:5in,height:4in){\\frame(box,x:1in,y:1in,width:3in,height:2in)}\n"
        "\\story(aside,through:[box]){Lua p\\see, box p\\seebox, main p\\ref(main).}\n"
        "\\paginate(main,width:5in,height:4in){First.\n\n\\block(break-before:page){Second.}}\n";
    CHECK(compile_as(lua, "element-refs-lua", ".pdf", "--evaluate") == 0);
    CHECK(pdftotext_read("", "element-refs-lua", &text));
    CHECK(find_in(text.data, text.length, "Lua p1, box p1, main p2."));
    bytes_free(&text);

    static const struct
    {
        const char *name, *source, *said;
    } refused[] = {
        {"element-ref-title", "\\paginate(main){See \\ref(main,show:title).}\n", ":1:36:"},
        {"element-ref-link",
         "\\artwork(a){\\frame(inner,x:0in,y:0in,width:1in,height:1in){Hi}}\n"
         "\\paginate(main){See \\link(inner){here}. \\a}\n",
         ":2:21:"},
        {"element-ref-artwork",
         "\\artwork(a){\\frame(inner,x:0in,y:0in,width:1in,height:1in){Hi}}\n"
         "\\paginate(main){See \\ref(inner). \\a}\n",
         ":2:21:"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].said))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
        }
        CHECK(find_in(message.data, message.length, refused[i].said));
        bytes_free(&message);
    }
    puts("PASS \\ref to a page, a frame, a story or a paginate shows its page; number, title and "
         "an artwork's ids are refused");
    return true;
}

/* A `\\link` to a page, frame, story or paginate is a PDF destination (LANGUAGE §12): a page
 * whole, a frame's top left as its x and y place it on its page, a story's and a paginate's first
 * line, as a heading's is; each link a GoTo to its name; a page no link names has none. */
static bool element_links(void)
{
    static const char source[] =
        "\\page(cover,width:4in,height:3in){\\frame(box,x:1in,y:1.5in,width:2in,height:1in){Boxed.}"
        "}\n"
        "\\paginate(main,width:4in,height:3in,margin:0.75in){To the \\link(cover){cover}, the "
        "\\link(box){box}, the \\link(side){side} and \\link(main){this}.}\n"
        "\\story(side,through:[f2]){Side text.}\n"
        "\\page(back,width:4in,height:3in){\\frame(f2,x:0.5in,y:0.5in,width:3in,height:2in)}\n";
    CHECK(compile_as(source, "element-links", ".pdf", "") == 0);
    char path[1024];
    snprintf(path, sizeof(path), "%s/element-links.pdf", work);
    bytes pdf = {0};
    CHECK(read_pdf(path, &pdf));

    /* Each destination's page object and what follows it: the cover's page is the box's, and
     * main's (the second page) and back's (the third) follow it, three objects apart. */
    static const struct
    {
        const char *name, *place;
        int page;
    } wanted[] = {
        {"/cover [", "/Fit]", 0},
        {"/box [", "/XYZ 72 108 null]", 0},
        {"/main [", "/XYZ 54 162 null]", 3},
        {"/side [", "/XYZ 36 180 null]", 6},
    };

    bool found = !find_in(pdf.data, pdf.length, "/back [");
    long first = -1;
    for (size_t i = 0; found && i < sizeof(wanted) / sizeof(*wanted); ++i)
    {
        const unsigned char *at = find_in(pdf.data, pdf.length, wanted[i].name);
        char goto_name[64];
        snprintf(goto_name, sizeof(goto_name), "/GoTo /D %.*s", (int)strlen(wanted[i].name) - 2,
                 wanted[i].name);
        long object = -1;
        char place[64] = {0};
        found = at &&
                sscanf((const char *)at + strlen(wanted[i].name), "%ld 0 R  %63[^]]", &object,
                       place) == 2 &&
                !strncmp(place, wanted[i].place, strlen(wanted[i].place) - 1) &&
                find_in(pdf.data, pdf.length, goto_name);
        first = i ? first : object;
        found = found && object == first + wanted[i].page;
        if (!found)
        {
            fprintf(stderr, "element_links: %s %ld %s\n", wanted[i].name, object, place);
        }
    }
    bytes_free(&pdf);
    CHECK(found);
    /* A frame placed by its area leads to its resolved top left; a link in a decoration's text, a
     * `\\ref` and Lua's doc.link (parity with the source form) are GoTo actions too. */
    static const char more[] =
        "\\artwork(head){\\frame(h,x:0.5in,y:0.2in,width:3in,height:0.3in){\\link(cover){Home}}}\n"
        "\\page(cover,width:4in,height:3in,margin:0.5in){\\frame(colophon,area:margins){Area.}}\n"
        "\\page(round,width:4in,height:3in){\\frame(pond,x:1in,y:1in,width:2in,height:1in){Pond.}}"
        "\n"
        "\\command(home,returns:inline){ return doc.link{target = 'round', body = doc.text('Lua')} "
        "}\n"
        "\\paginate(main,width:4in,height:3in,decorations:[head]){To \\link(colophon){it}, "
        "\\ref(pond), \\home.}\n";
    CHECK(compile_as(more, "element-links-more", ".pdf", "--evaluate") == 0);
    snprintf(path, sizeof(path), "%s/element-links-more.pdf", work);
    CHECK(read_pdf(path, &pdf));
    size_t covers = 0;
    for (const unsigned char *at = pdf.data;
         (at = find_in(at, pdf.length - (size_t)(at - pdf.data), "/GoTo /D /cover")); ++at)
    {
        ++covers;
    }
    found = covers == 1 && find_in(pdf.data, pdf.length, "/GoTo /D /colophon") &&
            find_in(pdf.data, pdf.length, "/GoTo /D /pond") &&
            find_in(pdf.data, pdf.length, "/GoTo /D /round") &&
            find_in(pdf.data, pdf.length, "/XYZ 36 180 null]");
    if (!found)
    {
        fprintf(stderr, "element_links: %zu links to cover\n", covers);
    }
    bytes_free(&pdf);
    CHECK(found);
    puts("PASS a link to a page, a frame, a story or a paginate is a PDF destination there, from "
         "source, a decoration, a reference and Lua");
    return true;
}

/* An element with the id t on the second page: written there in the text or, with `root`, after it;
 * or, where Lua makes one, the value a call standing there returns, in a line with `inline_`. */
typedef struct linked_element
{
    const char *command;
    const char *written;
    const char *made; /* NULL for none. */
    const char
        *element; /* What HTML writes it as; NULL for a page's place, which is not written. */
    bool root, inline_;
} linked_element;

static const linked_element linked_documents[] = {
    {"paginate", "\\paginate(t,width:4in,height:3in){Second.}", NULL, "p", true, false},
    {"page",
     "\\page(t,width:4in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:3in,height:2in){Boxed.}}",
     NULL, NULL, true, false},
    {"story",
     "\\story(t,through:[f]){Side text.}\n\\page(back,width:4in,height:3in){\\frame(f,x:0.5in,"
     "y:0.5in,width:3in,height:2in)}",
     NULL, "p", true, false},
    {"frame",
     "\\page(back,width:4in,height:3in){\\frame(t,x:0.5in,y:0.5in,width:3in,height:2in){Boxed.}}",
     NULL, NULL, true, false},
    {"heading", "\\heading(t){Far}", "doc.heading{id = 't', body = 'Far'}", "h1", false, false},
    {"item", "\\list(kind:numbered){\\item{Near.}\\item(t){Far.}}",
     "doc.list{kind = 'numbered', body = {doc.item{body = 'Near.'}, doc.item{id = 't', body = "
     "'Far.'}}}",
     "li", false, false},
    {"item", "\\list{\\item(t){\\table{\\row{A | B}}\n\nFar.}}",
     "doc.list{body = {doc.item{id = 't', body = doc.content{doc.table{body = {doc.row{body = "
     "{'A', "
     "'B'}}}}, '\\n\\nFar.'}}}}",
     "li", false, false},
    {"equation", "\\equation(t){x}", "doc.equation{'x', id = 't'}", "p", false, false},
    {"equation", "\\equation(t,numbering:\"({n})\"){x}",
     "doc.equation{'x', id = 't', numbering = '({n})'}", "p", false, false},
    {"figure", "\\figure(t){\\rectangle(width:1in,height:0.3in,fill:black)\\caption{One.}}",
     "doc.figure{id = 't', body = {doc.rectangle{width = 20 * mm, height = 6 * mm, fill = "
     "'black'}, doc.caption{body = 'One.'}}}",
     "figure", false, false},
    {"figure", "\\figure(t){\\caption{One.}\\rectangle(width:1in,height:0.3in,fill:black)}", NULL,
     "figure", false, false},
    {"table", "\\table(t){\\row{A | B}}",
     "doc.table{id = 't', body = {doc.row{body = {'A', 'B'}}}}", "table", false, false},
    {"table", "\\table(t){\\row{A | B}\\caption{Two.}}",
     "doc.table{id = 't', body = {doc.caption{body = 'Two.'}, doc.row{body = {'A', 'B'}}}}",
     "table", false, false},
    {"footnote", "Words.\\footnote(t){A note.\n\nMore of it.}",
     "doc.content{'Words.', doc.footnote{id = 't', body = 'A note.'}}", "aside", false, true},
    {"endnote", "Words.\\endnote(t){A note.}\n\n\\endnotes",
     "doc.content{'Words.', doc.endnote{id = 't', body = 'A note.'}}", "li", false, true},
};

/* The number and both links lead to what `name`'s document has the id t, on the second page. */
static bool linked_document(const char *name, const char *source, const char *element)
{
    char path[1024];
    CHECK(compile_as(source, name, ".pdf", "--evaluate") == 0);
    snprintf(path, sizeof(path), "%s/%s.pdf", work, name);
    bytes pdf = {0};
    CHECK(read_pdf(path, &pdf));
    long pages[2] = {0};
    long object = -1;
    const unsigned char *kids = find_in(pdf.data, pdf.length, "/Kids [");
    const unsigned char *place = find_in(pdf.data, pdf.length, "/t [");
    size_t links = 0;
    for (const unsigned char *at = pdf.data;
         (at = find_in(at, pdf.length - (size_t)(at - pdf.data), "/GoTo /D /t")); ++at)
    {
        ++links;
    }
    const bool led = kids && place &&
                     sscanf((const char *)kids, "/Kids [%ld 0 R %ld", &pages[0], &pages[1]) == 2 &&
                     sscanf((const char *)place, "/t [%ld", &object) == 1 && object == pages[1] &&
                     links == 2;
    bytes_free(&pdf);
    if (!led)
    {
        fprintf(stderr, "%s: %zu links to page object %ld of %ld and %ld\n", name, links, object,
                pages[0], pages[1]);
        return false;
    }

    CHECK(compile_as(source, name, "-html", "--evaluate --format html") == 0);
    snprintf(path, sizeof(path), "%s/%s-html/index.html", work, name);
    bytes html = {0};
    CHECK(read_file(path, &html));
    const bool shown = find_in(html.data, html.length,
                               element ? "On page <a href=\"#t\">2</a>: <a href=\"#t\">there</a>."
                                       : "On page 2: there.") != NULL;
    size_t ids = 0;
    char found[16] = "";
    for (const unsigned char *at = html.data;
         (at = find_in(at, html.length - (size_t)(at - html.data), " id=\"t\"")); ++at)
    {
        const unsigned char *open = at;
        while (open > html.data && *open != '<')
        {
            --open;
        }
        (void)sscanf((const char *)open, "<%15[a-z0-9]", found);
        /* An element has one id. */
        const unsigned char *close = find_in(open, html.length - (size_t)(open - html.data), ">");
        const unsigned char *id = open;
        while (close && (id = find_in(id, (size_t)(close - id), " id=")))
        {
            ++ids;
            ++id;
        }
    }
    const bool named = element ? ids == 1 && !strcmp(found, element) : !ids;
    if (!shown || !named)
    {
        fprintf(stderr, "%s: %zu ids, on %s:\n%.*s\n", name, ids, found, (int)html.length,
                (const char *)html.data);
    }
    bytes_free(&html);
    return shown && named;
}

/* Every command that takes an id is found by it (LANGUAGE §12): a `\\ref` shows the page it is on
 * and leads there, as a `\\link` does, in the PDF and in HTML, whether it is written or made in
 * Lua. The commands are those of the built-in list, so a new one that takes an id needs a document.
 */
static bool linked_elements(void)
{
    const size_t count = sizeof(linked_documents) / sizeof(linked_documents[0]);
    const litryn_built_in_command *command;
    for (size_t c = 0; (command = litryn_command_at(c)) != NULL; ++c)
    {
        bool has = strcmp(command->subject, "id") != 0;
        for (size_t i = 0; i < count && !has; ++i)
        {
            has = !strcmp(linked_documents[i].command, command->name);
        }
        if (!has)
        {
            fprintf(stderr, "linked_elements: no document for \\%s\n", command->name);
            return false;
        }
    }
    static const char open[] = "\\paginate(text,width:4in,height:3in,margin:0.5in){\n"
                               "On page \\ref(t,show:page): \\link(t){there}.\n";
    bool held = true;
    for (size_t i = 0; i < count; ++i)
    {
        const linked_element *e = &linked_documents[i];
        char source[2048];
        char name[64];
        snprintf(source, sizeof(source), e->root ? "%s}\n%s\n" : "%s\n\\break(page)\n\n%s\n}\n",
                 open, e->written);
        snprintf(name, sizeof(name), "linked-%zu-%s", i, e->command);
        held = linked_document(name, source, e->element) && held;
        if (e->made)
        {
            snprintf(source, sizeof(source),
                     "\\command(made,returns:%s){ return %s }\n%s\n\\break(page)\n\n\\made\n%s}\n",
                     e->inline_ ? "inline" : "blocks", e->made, open,
                     strcmp(e->command, "endnote") ? "" : "\n\\endnotes\n");
            snprintf(name, sizeof(name), "linked-%zu-%s-lua", i, e->command);
            held = linked_document(name, source, e->element) && held;
        }
    }
    CHECK(held);
    puts("PASS every command that takes an id is found by it: its page, and links in a PDF and in "
         "HTML");
    return true;
}

/* Counts `needle` in the compile's messages of `name` and checks each of `at`, the lines and
 * columns where one stands. */
static bool messages_at(const char *name, const char *needle, const char *const *at, size_t count)
{
    char err[1024];
    snprintf(err, sizeof(err), "%s/%s.err", work, name);
    bytes message = {0};
    CHECK(read_file(err, &message));
    size_t found = 0;
    for (const unsigned char *m = message.data;
         (m = find_in(m, message.length - (size_t)(m - message.data), needle)); ++m)
    {
        ++found;
    }
    bool ok = found == count;
    for (size_t i = 0; ok && i < count; ++i)
    {
        ok = find_in(message.data, message.length, at[i]) != NULL;
    }
    if (!ok)
    {
        fprintf(stderr, "%.*s\n", (int)message.length, (const char *)message.data);
    }
    bytes_free(&message);
    return ok;
}

/* A style property no use of the style applies is one warning, at the property (LANGUAGE §6,
 * §12 warnings; 4047), wherever the style is named: a `\\format`'s style setting a paragraph
 * property, a base's property reached only through a `\\format`, a `for: \\link` style's
 * paragraph property and a rectangle's style's `inset`. A property some use applies is not
 * warned: a style named by a `\\format` and a `\\block`, or by a `\\format` and a shape (the
 * colour and the fill both apply somewhere); nor an unused style's properties (it has its own
 * warning) or a library's. A wrap applies only where its object wraps: a style's wrap options
 * taken only by an object in text and a figure warn, a page object's do not. A style's name quoted
 * in a value (`\\let(named: "scripted")`) is text, which names no style: scripted's space-before
 * (8) warns as loud's does. */
static bool style_property_warnings(void)
{
    static const char source[] =
        "\\style(loud,font-weight:700,space-before:6pt)\n"
        "\\style(pair,font-weight:700,space-before:6pt)\n"
        "\\style(base-only,space-after:4pt,italic:true)\n"
        "\\style(child,base:base-only,font-weight:700)\n"
        "\\style(accent,color:(r:1,g:2,b:3),fill:(r:4,g:5,b:6))\n"
        "\\style(for:\\link,underline:true,space-before:6pt)\n"
        "\\style(card,fill:(r:1,g:2,b:3),inset:2pt)\n"
        "\\style(scripted,font-weight:700,space-before:6pt)\n"
        "\\style(idle,space-before:6pt)\n"
        "\\style(hugging,wrap:bounds,wrap-gap:2pt,fill:(r:1,g:2,b:3))\n"
        "\\style(placed,wrap:bounds,wrap-gap:2pt)\n"
        "\\style(lined,wrap:bounds)\n"
        "\\let(named:\"scripted\")\n"
        "\\artwork(dot){\\ellipse(width:2pt,height:2pt,fill:(r:1,g:2,b:3))}\n"
        "\\page(p,width:6in,height:6in){\n"
        "\\rectangle(x:0.1in,y:0.1in,width:0.2in,height:0.2in,style:accent)\n"
        "\\rectangle(x:0.4in,y:0.1in,width:0.2in,height:0.2in,style:card)\n"
        "\\rectangle(x:0.7in,y:0.1in,width:0.2in,height:0.2in,fill:(r:1,g:2,b:3),style:placed)}\n"
        "\\paginate(main){Some \\format(loud){bold} \\format(pair){both} \\format(child){kid} "
        "\\format(accent){hue} \\format(scripted){it} and \\link(\"https://example.org\"){a "
        "link} \\rectangle(width:0.1in,height:0.1in,style:hugging), \\dot(style:lined) and "
        "\\image(\"resources/gradient.png\",height:6pt,style:lined).\n\n"
        "\\figure(style:hugging){\\rectangle(width:0.2in,height:0.2in,fill:(r:1,g:2,b:3))}\n\n"
        "\\block(pair){Both.}}\n";
    CHECK(compile_as(source, "style-property", ".pdf", "") == 0);
    /* loud's space-before (1), base-only's space-after (3, through child's \format), the for:
     * \link style's space-before (6), card's inset (7), scripted's space-before (8), and
     * hugging's wrap and gap (10), which a shape in text and a figure take but never wrap by,
     * and lined's wrap (12), which a use and an image in text take; not placed's, which a page's
     * rectangle wraps by. */
    static const char *const at[] = {
        ":1:29: warning:", ":3:18: warning:",  ":6:33: warning:",  ":7:32: warning:",
        ":8:33: warning:", ":10:16: warning:", ":10:28: warning:", ":12:14: warning:"};
    CHECK(messages_at("style-property", "no use of this style applies this property", at,
                      sizeof(at) / sizeof(*at)));
    puts("PASS a style property no use of the style applies warns once, at the property");
    return true;
}

/* The document's style takes the properties that inherit (LANGUAGE "The inheritance rule", "The
 * document style"). One that is its element's own, a paragraph's box, `indent-after`, `marker` or
 * `first-line-style`, is no option of `\\document` (3018, at the option), which sets the rest as
 * without it; in the style its `style:` names, or in that one's base, it is warned of at the
 * property (4047), unless another use of the style applies it, and nothing else is told. */
static bool document_style_takes(void)
{
    static const char *const own[] = {
        "fill: (r: 1, g: 0, b: 0)",
        "stroke: black",
        "corner: 2pt",
        "inset: 2pt",
        "box-width: text",
        "indent-after: false",
        "marker: \"x\"",
        "first-line-style: small",
    };
    static const char head[] = "\\style(small, caps: small)\n";
    static const char tail[] = "\\paginate(main){One.\n\n\\list{\\item{\\format(small){Two.}}}}\n";

    /* The document's style as its own, as the base of its own, and setting nothing else. */
    static const struct
    {
        const char *rest, *document;
    } styles[] = {
        {", font-size: 14pt", "\\document(style: s)\n"},
        {", font-size: 14pt", "\\style(d, base: s)\n\\document(style: d)\n"},
        {"", "\\document(style: s)\n"},
    };

    static const char *const option[] = {":2:11: "};
    static const char *const property[] = {":2:11: warning:"};
    static const char *const none[] = {""};
    char source[1024];
    char path[1024];
    snprintf(source, sizeof(source), "%s\\document(font-size: 14pt)\n%s", head, tail);
    CHECK(compile_as(source, "document-plain", ".pdf", "") == 0);
    bytes plain;
    snprintf(path, sizeof(path), "%s/document-plain.pdf", work);
    CHECK(read_file(path, &plain));
    for (size_t i = 0; i < sizeof(own) / sizeof(*own); ++i)
    {
        snprintf(source, sizeof(source), "%s\\document(%s, font-size: 14pt)\n%s", head, own[i],
                 tail);
        CHECK(compile_as(source, "document-own", ".pdf", "") == 3);
        CHECK(messages_at("document-own", "this command has no option of this name", option, 1));
        CHECK(compile_as(source, "document-own", ".pdf", "--allow-problems") == 0);
        snprintf(path, sizeof(path), "%s/document-own.pdf", work);
        bytes set;
        CHECK(read_file(path, &set));
        const bool same = set.length == plain.length && !memcmp(set.data, plain.data, set.length);
        bytes_free(&set);
        CHECK(same);
        for (size_t k = 0; k < sizeof(styles) / sizeof(*styles); ++k)
        {
            snprintf(source, sizeof(source), "%s\\style(s, %s%s)\n%s%s", head, own[i],
                     styles[k].rest, styles[k].document, tail);
            CHECK(compile_as(source, "document-style", ".pdf", "") == 0);
            CHECK(messages_at("document-style", "no use of this style applies this property",
                              property, 1));
            CHECK(messages_at("document-style", "warning:", property, 1));
        }
        snprintf(source, sizeof(source),
                 "%s\\style(s, %s, font-size: 14pt)\n\\document(style: s)\n"
                 "\\paginate(main){\\block(s){One.}\n\n\\format(small){Two.}}\n",
                 head, own[i]);
        CHECK(compile_as(source, "document-style", ".pdf", "") == 0);
        CHECK(messages_at("document-style", "warning:", none, 0));
    }
    bytes_free(&plain);
    snprintf(source, sizeof(source),
             "%s\\style(s, font-size: 14pt, leading: 20pt, first-indent: 1em, hyphenate: false)\n"
             "\\document(style: s)\n%s",
             head, tail);
    CHECK(compile_as(source, "document-style", ".pdf", "") == 0);
    CHECK(messages_at("document-style", "warning:", none, 0));
    puts("PASS \\document takes the properties that inherit, and warns of the others in its style");
    return true;
}

/* A style that applies nothing on the element naming it is an error at the style's name in the
 * call, and a `for:` style applying nothing to the elements it names at its selector
 * (LANGUAGE §6, §12; 3280): a `\\format`'s style of paragraph properties alone, a link's of
 * a box, a block's of a group's opacity, a figure's of text properties, a rectangle's of a frame's
 * inset and a text property, a use's and an image's in text of a text property, a header row's of
 * a table's corner, and `for: \\link` setting a paragraph property alone. Through `base:` the
 * chain is one style. A style setting no property at all, as one whose last property was just
 * taken away, is no error anywhere. */
static bool style_applies_nothing(void)
{
    static const struct
    {
        const char *name, *source, *at;
    } cases[] = {
        {"nothing-format",
         "\\style(spaced,space-before:6pt)\n\\style(child,base:spaced)\n"
         "\\paginate(main){A \\format(child){word}.}\n",
         ":3:27: "},
        {"nothing-link",
         "\\style(boxed,fill:(r:1,g:2,b:3))\n"
         "\\paginate(main){A \\link(\"https://example.org\",style:boxed){link}.}\n",
         ":2:53: "},
        {"nothing-block", "\\style(faded,opacity:50%)\n\\paginate(main){\\block(faded){A.}}\n",
         ":2:24: "},
        {"nothing-figure",
         "\\style(texty,font-size:9pt)\n\\paginate(main){\\figure(f,style:texty){"
         "\\rectangle(width:1in,height:1in,fill:black)\\caption{In.}}}\n",
         ":2:33: "},
        {"nothing-shape",
         "\\style(card,inset:3mm,font-size:10pt)\n\\page(p,width:4in,height:4in){"
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,style:card)}\n",
         ":2:81: "},
        {"nothing-header",
         "\\style(rounded,corner:2pt)\n\\paginate(main){\\table(header-rows:1,"
         "header-style:rounded){\\row{a}\\row{b}}}\n",
         ":2:51: "},
        {"nothing-use-in-text",
         "\\style(big,font-size:9pt)\n\\artwork(dot){\\ellipse(width:2pt,height:2pt,"
         "fill:black)}\n\\paginate(main){A \\dot(style:big) dot.}\n",
         ":3:30: "},
        {"nothing-image-in-text",
         "\\style(big,font-size:9pt)\n\\paginate(main){A \\image(\"resources/gradient.png\","
         "height:6pt,style:big) ramp.}\n",
         ":2:68: "},
        {"nothing-for",
         "\\style(for:\\link,space-before:6pt)\n"
         "\\paginate(main){A \\link(\"https://example.org\"){link}.}\n",
         ":1:12: "},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        CHECK(compile_as(cases[i].source, cases[i].name, ".pdf", "") == 3);
        const char *const at[] = {cases[i].at};
        CHECK(messages_at(cases[i].name, "this style sets nothing this element takes", at, 1));
    }
    CHECK(
        compile_as("\\style(empty)\n\\style(built, base: empty)\n\\paginate(main){\\block(empty){"
                   "A \\format(built){b}.}\n\\rectangle(width: 1in, height: 1in, style: empty)}\n",
                   "nothing-empty", ".pdf", "") == 0);
    puts("PASS a style applying nothing on the element naming it, or to every element its for: "
         "names, is an error there; a style setting nothing is none");
    return true;
}

/* A frame in an artwork is read as a page's frame (LANGUAGE §5, §6): its `style:` is its object
 * style, so a style's fill paints it as the frame's own `fill:` does, and a style of a font size
 * alone applies nothing to it, an error at its name (3280); text needing another starting style
 * is wrapped in a \\block, which does set it. */
static bool artwork_frame_styles(void)
{
#define ARTWORK_FRAME(options, text) \
    "\\style(big,font-size:30pt)\n\\style(boxed,fill:(r:200,g:40,b:40))\n" \
    "\\artwork(folio){\\frame(t,x:0.5in,y:0.5in,width:3in,height:1in" options "){" text "}}\n" \
    "\\page(p,width:4in,height:3in,decorations:[folio])\n"

    static const struct
    {
        const char *name, *source;
    } rows[] = {
        {"artwork-frame-plain", ARTWORK_FRAME("", "Folio")},
        {"artwork-frame-wrapped", ARTWORK_FRAME("", "\\block(big){Folio}")},
        {"artwork-frame-boxed", ARTWORK_FRAME(",style:boxed", "Folio")},
        {"artwork-frame-filled", ARTWORK_FRAME(",fill:(r:200,g:40,b:40)", "Folio")},
    };

    CHECK(compile_as(ARTWORK_FRAME(",style:big", "Folio"), "artwork-frame-big", ".pdf", "") == 3);
    const char *const big[] = {":3:69: "};
    CHECK(messages_at("artwork-frame-big", "this style sets nothing this element takes", big, 1));
#undef ARTWORK_FRAME
    bytes pdf[4] = {0};
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(output_of(rows[i].source, rows[i].name, ".pdf", "", &pdf[i]));
    }
    const bool wrapped =
        pdf[0].length != pdf[1].length || memcmp(pdf[0].data, pdf[1].data, pdf[0].length);
    const bool filled =
        pdf[2].length == pdf[3].length && !memcmp(pdf[2].data, pdf[3].data, pdf[2].length) &&
        (pdf[0].length != pdf[2].length || memcmp(pdf[0].data, pdf[2].data, pdf[0].length));
    for (size_t i = 0; i < 4; ++i)
    {
        bytes_free(&pdf[i]);
    }
    CHECK(wrapped && filled);
    puts("PASS an artwork frame's style is its object style: its fill paints, a font size alone "
         "applies nothing to it, and a wrapping block sets it");
    return true;
}

/* `\\body` anywhere in an artwork frame's text (LANGUAGE §3) shows the use's body there, as a
 * scope that changes nothing: `{\\block{\\body}}` equals `{\\body}` for a body holding a reference,
 * a link, a page number and a shared value; `Tag: \\body` and `\\block(fine){\\body}` equal the
 * body's text written in their place, for a use and for a decoration's call; a use without a body
 * shows nothing there; a `\\body` in the use's body is no `\\body` of the frame's, unknown. */
static bool artwork_text_body(void)
{
#define TEXT_BODY(text, use) \
    "\\let(edition: \"Third\")\n\\style(fine,font-size:8pt)\n" \
    "\\artwork(tag){\\frame(t,x:0in,y:0in,width:3in,height:1in){" text "}}\n" \
    "\\page(p,width:4in,height:3in){\\tag(x:0.5in,y:0.5in)" use "}\n"
#define TEXT_BODY_DECORATION(text, call) \
    "\\artwork(tag){\\frame(t,x:0.5in,y:2in,width:3in,height:0.5in){" text "}}\n" \
    "\\page(p,width:4in,height:3in,decorations:[" call "])\n"
#define RICH "{See \\ref(p), \\link(p){the page}, page \\page-number and \\edition.}"

    static const struct
    {
        const char *name, *source;
    } rows[] = {
        {"text-body-whole", TEXT_BODY("\\body", RICH)},
        {"text-body-block", TEXT_BODY("\\block{\\body}", RICH)},
        {"text-body-inline", TEXT_BODY("Tag: \\body", "{Methods \\emph{in} brief}")},
        {"text-body-inline-written", TEXT_BODY("Tag: Methods \\emph{in} brief", "")},
        {"text-body-small", TEXT_BODY("\\block(fine){\\body}", "{Methods}")},
        {"text-body-small-written", TEXT_BODY("\\block(fine){Methods}", "")},
        {"text-body-none", TEXT_BODY("Tag: \\body", "")},
        {"text-body-none-written", TEXT_BODY("Tag:", "")},
        {"text-body-decoration", TEXT_BODY_DECORATION("Tag: \\body", "\\tag{Methods}")},
        {"text-body-decoration-written", TEXT_BODY_DECORATION("Tag: Methods", "tag")},
    };

    const size_t count = sizeof(rows) / sizeof(rows[0]);
    bytes pdf[sizeof(rows) / sizeof(rows[0])] = {0};
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(output_of(rows[i].source, rows[i].name, ".pdf", "", &pdf[i]));
    }
    bool pairs = true;
    for (size_t i = 0; i < count; i += 2)
    {
        const bool same = pdf[i].length == pdf[i + 1].length &&
                          !memcmp(pdf[i].data, pdf[i + 1].data, pdf[i].length);
        if (!same)
        {
            fprintf(stderr, "%s differs from %s\n", rows[i].name, rows[i + 1].name);
        }
        pairs = pairs && same;
    }
    /* The body is shown: the inline use is not the bodiless one. */
    const bool shown =
        pdf[2].length != pdf[6].length || memcmp(pdf[2].data, pdf[6].data, pdf[2].length);
    for (size_t i = 0; i < count; ++i)
    {
        bytes_free(&pdf[i]);
    }
    CHECK(pairs && shown);
    CHECK(compile_as(TEXT_BODY("Tag: \\body", "{A \\body}"), "text-body-nested", ".pdf", "") != 0);
    char err[1024];
    snprintf(err, sizeof(err), "%s/text-body-nested.err", work);
    bytes message = {0};
    CHECK(read_file(err, &message));
    const bool unknown =
        find_in(message.data, message.length, ":4:55: no command has this name") != NULL;
    if (!unknown)
    {
        fprintf(stderr, "%.*s\n", (int)message.length, (const char *)message.data);
    }
    bytes_free(&message);
    CHECK(unknown);
#undef TEXT_BODY
#undef TEXT_BODY_DECORATION
#undef RICH
    puts("PASS \\body in an artwork frame's text shows the use's body there, as a scope that "
         "changes nothing");
    return true;
}

/* A use of an artwork written in text giving it inputs (LANGUAGE §3, §5) is the artwork as those
 * inputs make it: a paint and a size, a nudge, alt, in a heading, a footnote, a table's header row,
 * as a figure's picture, in a group, an artwork with a text frame, and an artwork using one with
 * inputs at its natural size, each byte-equal (PDF) to an artwork declared with what its inputs
 * give; refusals located. */
static bool inputs_in_text(void)
{
#define INPUT_HEAD \
    "\\let(rust: (r: 180, g: 80, b: 40))\n" \
    "\\artwork(dot, inputs: (tone: (r: 0, g: 0, b: 0), size: 3mm)){\\rectangle(width: size, " \
    "height: 3mm, fill: tone)}\n" \
    "\\artwork(mark, inputs: (ink: color)){\\ellipse(width: 4mm, height: 4mm, fill: ink)}\n" \
    "\\artwork(card, inputs: (tone: (r: 0, g: 0, b: 0))){\\rectangle(width: 20mm, height: 6mm, " \
    "fill: tone) \\frame(x: 1mm, y: 0mm, width: 18mm, height: 6mm){Label}}\n"
    static const char used[] = INPUT_HEAD
        "\\artwork(pair){\\dot(size: 5mm, tone: rust) \\dot(y: 4mm)}\n"
        "\\paginate(t, width: 5in, height: 6in, margin: 0.5in){\n"
        "\\heading(level: 1){Marks \\dot(tone: rust) here}\n\n"
        "Words \\dot(tone: rust) and \\dot(size: 6mm, tone: rust, alt: \"Wide\") and "
        "\\mark(ink: rust, x: 1mm, y: -1mm) and \\dot(size: 4mm) twice \\dot(size: 4mm) and "
        "\\card(tone: rust).\\footnote{A note \\mark(ink: rust) here.}\n\n"
        "\\table(header-rows: 1, column-widths: [1fr, 1fr]){\\row{Mark \\mark(ink: rust) | Side}\n"
        "\\row{Red | Port}}\n\n"
        "\\figure(f1){\\dot(size: 9mm, tone: rust, alt: \"Big\") \\caption{A dot}}\n\n"
        "\\figure(f2){\\group(width: 1in, height: 1in){\\mark(ink: rust)} \\caption{A group}}\n\n"
        "Also \\group{\\dot(size: 2mm)} inline, and \\pair.}\n";
    static const char declared[] = INPUT_HEAD
        "\\artwork(pair){\\dot(size: 5mm, tone: rust) \\dot(y: 4mm)}\n"
        "\\artwork(a1){\\rectangle(width: 3mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a2){\\rectangle(width: 6mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a3){\\ellipse(width: 4mm, height: 4mm, fill: rust)}\n"
        "\\artwork(a4){\\rectangle(width: 4mm, height: 3mm, fill: (r: 0, g: 0, b: 0))}\n"
        "\\artwork(a6){\\rectangle(width: 20mm, height: 6mm, fill: rust) \\frame(x: 1mm, y: 0mm, "
        "width: 18mm, height: 6mm){Label}}\n"
        "\\artwork(a7){\\rectangle(width: 9mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a8){\\rectangle(width: 2mm, height: 3mm, fill: (r: 0, g: 0, b: 0))}\n"
        "\\paginate(t, width: 5in, height: 6in, margin: 0.5in){\n"
        "\\heading(level: 1){Marks \\a1 here}\n\n"
        "Words \\a1 and \\a2(alt: \"Wide\") and \\a3(x: 1mm, y: -1mm) and \\a4 twice \\a4 and "
        "\\a6.\\footnote{A note \\a3 here.}\n\n"
        "\\table(header-rows: 1, column-widths: [1fr, 1fr]){\\row{Mark \\a3 | Side}\n"
        "\\row{Red | Port}}\n\n"
        "\\figure(f1){\\a7(alt: \"Big\") \\caption{A dot}}\n\n"
        "\\figure(f2){\\group(width: 1in, height: 1in){\\a3} \\caption{A group}}\n\n"
        "Also \\group{\\a8} inline, and \\group(width: 5mm, height: 7mm){\\pair}.}\n";
    /* The PDF: an SVG numbers each graphic by its row, which the declarations' order decides. */
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "inputs-used", ".pdf", "", &a));
    CHECK(output_of(declared, "inputs-declared", ".pdf", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);

    static const struct
    {
        const char *use, *message;
    } refused[] = {
        {"\\dot(tone: 2mm)", "a use gives each input a value of its kind"},
        {"\\dot(bogus: 1, tone: rust)", "no option of this name"},
        {"\\dot(tone: rust, layer: x)", "area and layer place a page's objects"},
        {"\\dot(tone: rust){Hi}", "this does not belong here"},
        {"\\mark", "an input with no default"},
        {"\\group(width: 8mm, height: 8mm){\\dot(tone: rust, x: 1mm)}", "does not belong here"},
        {"\\dot(size: 0mm)", "leave this object no box"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char source[1024];
        snprintf(source, sizeof(source), INPUT_HEAD "\\paginate(t){A %s B.}\n", refused[i].use);
        char name[32];
        snprintf(name, sizeof(name), "input-refused-%zu", i);
        CHECK(compile_as(source, name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].message))
            fprintf(stderr, "%s: %s", name, (const char *)message.data);
        CHECK(find_in(message.data, message.length, refused[i].message));
        /* Located at the use's line, never at the file's start. */
        CHECK(find_in(message.data, message.length, ".litryn:5:"));
        bytes_free(&message);
    }
#undef INPUT_HEAD
    puts("PASS an artwork's use in text giving inputs: drawn and sized as they make it, in every "
         "text, byte-equal to its declared twin; refusals located");
    return true;
}

/* Each glyph drawn and each scope opened, in order, by what it draws and where: a glyph's
 * `href` and matrix, a scope's matrix, not what a record numbers or names. */
static bool drawn_places(const bytes *svg, char *out, size_t capacity)
{
    size_t used = 0;
    const unsigned char *at = svg->data, *end = svg->data + svg->length;
    for (;;)
    {
        const unsigned char *glyph = find_in(at, (size_t)(end - at), "<use href=\"#");
        const unsigned char *scope = find_in(at, (size_t)(end - at), "<g data-scope=");
        const unsigned char *next = !glyph ? scope : !scope ? glyph : glyph < scope ? glyph : scope;
        if (!next)
        {
            out[used] = 0;
            return used != 0;
        }
        const unsigned char *close = memchr(next, '>', (size_t)(end - next));
        const unsigned char *matrix =
            close ? find_in(next, (size_t)(close - next), "matrix(") : NULL;
        const unsigned char *stop = matrix ? memchr(matrix, ')', (size_t)(close - matrix)) : NULL;
        if (!stop)
        {
            return false;
        }
        size_t href = 0;
        if (next == glyph)
        {
            const unsigned char *quote = memchr(glyph + 12, '"', (size_t)(close - glyph - 12));
            href = quote ? (size_t)(quote - glyph - 12) : 0;
        }
        const size_t length = href + (size_t)(stop - matrix) + 2;
        if (used + length + 1 >= capacity)
        {
            return false;
        }
        memcpy(out + used, glyph == next ? glyph + 12 : (const unsigned char *)"", href);
        used += href;
        out[used++] = ' ';
        memcpy(out + used, matrix, (size_t)(stop - matrix));
        used += (size_t)(stop - matrix);
        out[used++] = '\n';
        at = close;
    }
}

/* Choices of values and required lengths and lists (LANGUAGE §3 "Inputs"): `\choice([2mm,
 * 4mm])`, a colour's and a string's, are inputs of the first value's type holding one of them, the
 * first the default; `depth: length` and `beat: list` are required. Drawn byte-equal to artworks
 * declared with those values; a value no choice holds, a repeated or mixed value and a required
 * input not given are refused where written. */
static bool valued_choices(void)
{
#define VALUED_HEAD "\\let(rust: (r: 180, g: 80, b: 40), deep: (r: 20, g: 30, b: 90))\n"
#define VALUED_ART(name, size, tone, label, depth, beat) \
    "\\artwork(" name "){\\rectangle(width: " size ", height: " depth ", fill: " tone ", " \
    "stroke: (paint: " tone ", width: 1pt, dash: " beat ")) \\frame(x: 0mm, y: 10mm, width: " \
    "30mm, height: 6mm){" label "}}\n"
    static const char used[] = VALUED_HEAD VALUED_ART(
        "mark, inputs: (size: \\choice([2mm, 4mm]), tone: \\choice([(r: 180, g: 80, b: 40), "
        "\\tint(deep, amount: 100%)]), legend: "
        "\\choice([\"Port\", \"Starboard\"]), depth: length, beat: list)",
        "size", "tone", "\\legend", "depth",
        "beat") "\\page(p, width: 4in, height: 3in){\\mark(x: 1in, y: 1in, depth: 3mm, beat: []) "
                "\\mark(x: 2in, y: 1in, size: 4mm, tone: deep, legend: \"Starboard\", depth: 5mm, "
                "beat: [2pt, 1pt])}\n";
    static const char declared[] = VALUED_HEAD VALUED_ART("m0", "2mm", "rust", "Port", "3mm", "[]")
        VALUED_ART("m1", "4mm", "deep", "Starboard", "5mm",
                   "[2pt, 1pt]") "\\page(p, width: 4in, height: 3in){\\m0(x: 1in, y: 1in) "
                                 "\\m1(x: 2in, y: 1in)}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "valued-choices-used", ".pdf", "", &a));
    CHECK(output_of(declared, "valued-choices-declared", ".pdf", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
#define VALUED_USE(inputs, use) \
    VALUED_HEAD "\\artwork(mark, inputs: (" inputs ")){\\rectangle(width: size, height: 2mm, " \
                "fill: tone)}\n\\page(p, width: 4in, height: 3in){\\mark" use "}\n"

    static const struct
    {
        const char *name, *source, *line;
    } refused[] = {
        {"valued-length", VALUED_USE("size: \\choice([2mm, 4mm]), tone: rust", "(size: 3mm)"),
         ".litryn:3:"},
        {"valued-colour", VALUED_USE("size: 2mm, tone: \\choice([rust, deep])", "(tone: black)"),
         ".litryn:3:"},
        {"valued-repeated", VALUED_USE("size: \\choice([2mm, 2mm]), tone: rust", ""), ".litryn:2:"},
        {"valued-mixed", VALUED_USE("size: \\choice([2mm, rust]), tone: rust", ""), ".litryn:2:"},
        {"valued-required", VALUED_USE("size: length, tone: rust", ""), ".litryn:3:"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].line))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
        }
        CHECK(find_in(message.data, message.length, refused[i].line));
        CHECK(find_in(message.data, message.length,
                      i < 4 ? "an artwork input has a default value of its kind"
                            : "with no default, which each use"));
        bytes_free(&message);
    }
#undef VALUED_USE
#undef VALUED_ART
#undef VALUED_HEAD
    puts("PASS choices of lengths, colours and strings and required lengths and lists: drawn "
         "byte-equal to their declared twins; values no choice holds refused where written");
    return true;
}

/* The spine's words without a binding (LANGUAGE "Inside and outside"): every page is read as a
 * right page of a left-bound document, so each document below is, byte for byte, the one naming the
 * edge; with the binding a first page is the same page, and the page after it is not. */
static bool spine_words(void)
{
#define SPINE_TEXT \
    "The tide reached the outer wall at six, and the harbour lights came on one by one along " \
    "the quay while the boats turned on their moorings. "
#define SPINE_PAGE(head, options) \
    "\\document(" head "width: 4in, height: 3in, margin: 0.25in)\n\\page(p){\\frame(f, area: " \
    "margins){" SPINE_TEXT SPINE_TEXT SPINE_TEXT "}\\rectangle(x: 1.6in, y: 0.5in, width: 0.6in, " \
    "height: 0.8in, fill: black, " options ")}\n"
#define SPINE_OBJECT(options) \
    "\\document(width: 4in, height: 3in, margin: 0.75in)\n\\paginate(a){" SPINE_TEXT \
    "\n\n\\group(anchor: above, align: center, width: 0.6in, height: 0.6in, " options \
    "){\\rectangle(width: 0.6in, height: 0.6in, fill: black)}\n\n" SPINE_TEXT SPINE_TEXT "}\n"
#define SPINE_MARGIN(head, value) \
    "\\document(" head "width: 4in, height: 3in, margin: (" value \
    "))\n\\paginate(a){" SPINE_TEXT SPINE_TEXT SPINE_TEXT SPINE_TEXT SPINE_TEXT SPINE_TEXT \
        SPINE_TEXT SPINE_TEXT SPINE_TEXT "}\n"

#define SPINE_ALIGN(at) \
    "\\document(align: " at ", width: 4in, height: 3in, margin: 0.25in)\n" \
    "\\paginate(a){First.\n\n" SPINE_TEXT SPINE_TEXT SPINE_TEXT SPINE_TEXT SPINE_TEXT \
    "\n\nLast.}\n"
#define SPINE_BLOCKS(at) \
    "\\paginate(a){\\block(align: " at "){A short paragraph.}\n\n" \
    "\\group(anchor: above, align: " at "){\\rectangle(width: 8pt, height: 8pt, fill: black)}\n\n" \
    "\\figure(align: " at "){\\rectangle(width: 12pt, height: 12pt, fill: black)}\n\n" \
    "\\table(width: 2in, align: " at "){\\row{a | b}}\n\n" \
    "\\equation(e, align: " at "){a+b}\n\nAfter.}\n"

#define SPINE_FRAME(side, at) \
    "\\document(binding: left, first-page: " side ", align: " at ")\n" \
    "\\page(p){\\frame(f, area: margins){On one page.\n\n\\block(align: " at "){A block.}}}\n"

#define SPINE_PAGES(binding, first, second) \
    "\\document(binding: " binding ", align: " first ")\n" \
    "\\paginate(a){First page.\n\n\\block(break-before: page, align: " second "){Second page.}}\n"
#define SPINE_HANG(first, second) \
    "\\document(binding:left,font-size:12pt,leading:16pt,align:" first \
    ",protrusion:true,protrusion-amounts:[(characters:\".\",right:100%)])\n" \
    "\\paginate(a,width:121pt,height:3in,margin:36pt){Ends here.\n\n" \
    "\\block(break-before:page,align:" second "){Ends here.}}\n"
#define SPINE_FIGURES(at) \
    "\\group(anchor: above, align: " at "){\\rectangle(width: 8pt, height: 8pt, fill: black)}\n\n" \
    "\\figure(align: " at \
    "){\\rectangle(width: 12pt, height: 12pt, fill: black)\\caption{The quay.}}\n\n" \
    "\\group(width:0.3in,height:0.3in,anchor:bottom,align:" at ",wrap:bounds)" \
    "{\\rectangle(width:0.3in,height:0.3in,fill:black)}\n\nDock."
#define SPINE_PICTURES(first, second) \
    "\\document(binding:left)\n\\paginate(a){Start.\n\n" SPINE_FIGURES( \
        first) "\n\n\\block(break-before:page){Here.}\n\n" SPINE_FIGURES(second) "}\n"
#define SPINE_TABLE(at) \
    "\\table(width:2in,align:" at ",stroke:(paint:black,width:1pt),x:3pt){" \
    "\\row(fill:(r:250,g:248,b:240)){\\cell(rotation:270deg){Basin} | Near}" \
    "\\row{\\cell(rotation:90deg){Pier} | \\link(\"https://example.org/a\"){Far}}" \
    "\\caption{The port.}}"
#define SPINE_TABLES(first, second) \
    "\\document(binding:left)\n\\paginate(a){Start.\n\n" SPINE_TABLE( \
        first) "\n\n\\block(break-before:page){Here.}\n\n" SPINE_TABLE(second) "}\n"
#define SPINE_EQUATIONS(first, second) \
    "\\document(binding: left)\n" \
    "\\paginate(a){\\equation(one, align: " first "){a+b}\n\n" \
    "\\block(break-before: page){Next.}\n\n\\equation(two, align: " second "){c+d}}\n"
#define SPINE_THREADS(first, second) \
    "\\document(binding: left)\n" \
    "\\story(t, through: [a,b]){\\block(align: " first "){First.}\n\n" \
    "\\block(align: " second ", break-before: frame){Second.}}\n" \
    "\\page(p){\\frame(a, area: margins)}\n\\page(q){\\frame(b, area: margins)}\n"

    static const struct
    {
        const char *name, *spoken, *edge;
        bool same;
    } pairs[] = {
        {"text-in", SPINE_ALIGN("inside"), SPINE_ALIGN("start"), true},
        {"text-out", SPINE_ALIGN("outside"), SPINE_ALIGN("end"), true},
        {"text-opposite", SPINE_ALIGN("outside"), SPINE_ALIGN("start"), false},
        {"blocks-in", SPINE_BLOCKS("inside"), SPINE_BLOCKS("start"), true},
        {"blocks-out", SPINE_BLOCKS("outside"), SPINE_BLOCKS("end"), true},
        {"blocks-opposite", SPINE_BLOCKS("outside"), SPINE_BLOCKS("start"), false},
        {"frame-out", SPINE_FRAME("left", "outside"), SPINE_FRAME("left", "start"), true},
        {"frame-in", SPINE_FRAME("left", "inside"), SPINE_FRAME("left", "end"), true},
        {"frame-turned", SPINE_FRAME("right", "outside"), SPINE_FRAME("right", "end"), true},
        {"frame-opposite", SPINE_FRAME("left", "outside"), SPINE_FRAME("left", "end"), false},
        {"pages-out", SPINE_PAGES("left", "outside", "outside"),
         SPINE_PAGES("left", "end", "start"), true},
        {"pages-in", SPINE_PAGES("left", "inside", "inside"), SPINE_PAGES("left", "start", "end"),
         true},
        {"pages-right", SPINE_PAGES("right, first-page: left", "outside", "outside"),
         SPINE_PAGES("right, first-page: left", "start", "end"), true},
        {"pages-opposite", SPINE_PAGES("left", "outside", "outside"),
         SPINE_PAGES("left", "end", "end"), false},
        {"equations-out", SPINE_EQUATIONS("outside", "outside"), SPINE_EQUATIONS("end", "start"),
         true},
        {"equations-in", SPINE_EQUATIONS("inside", "inside"), SPINE_EQUATIONS("start", "end"),
         true},
        {"equations-opposite", SPINE_EQUATIONS("inside", "inside"), SPINE_EQUATIONS("end", "start"),
         false},
        {"hanging-out", SPINE_HANG("outside", "outside"), SPINE_HANG("end", "start"), true},
        {"hanging-in", SPINE_HANG("inside", "inside"), SPINE_HANG("start", "end"), true},
        {"hanging-opposite", SPINE_HANG("outside", "outside"), SPINE_HANG("end", "end"), false},
        {"tables-out", SPINE_TABLES("outside", "outside"), SPINE_TABLES("end", "start"), true},
        {"tables-in", SPINE_TABLES("inside", "inside"), SPINE_TABLES("start", "end"), true},
        {"tables-opposite", SPINE_TABLES("inside", "inside"), SPINE_TABLES("end", "start"), false},
        {"pictures-out", SPINE_PICTURES("outside", "outside"), SPINE_PICTURES("end", "start"),
         true},
        {"pictures-in", SPINE_PICTURES("inside", "inside"), SPINE_PICTURES("start", "end"), true},
        {"pictures-opposite", SPINE_PICTURES("inside", "inside"), SPINE_PICTURES("end", "start"),
         false},
        {"thread", SPINE_THREADS("inside", "inside"), SPINE_THREADS("start", "end"), true},
        {"side-in", SPINE_PAGE("", "wrap: bounds, wrap-side: inside"),
         SPINE_PAGE("", "wrap: bounds, wrap-side: left"), true},
        {"side-out", SPINE_PAGE("", "wrap: bounds, wrap-side: outside"),
         SPINE_PAGE("", "wrap: bounds, wrap-side: right"), true},
        {"side-bound", SPINE_PAGE("", "wrap: bounds, wrap-side: inside"),
         SPINE_PAGE("binding: left, ", "wrap: bounds, wrap-side: inside"), true},
        {"side-turned", SPINE_PAGE("", "wrap: bounds, wrap-side: inside"),
         SPINE_PAGE("binding: left, first-page: left, ", "wrap: bounds, wrap-side: inside"), false},
        {"outline-out",
         SPINE_PAGE("", "wrap: outline, wrap-side: outside, wrap-gap: (inside: 4pt)"),
         SPINE_PAGE("", "wrap: outline, wrap-side: right, wrap-gap: (left: 4pt)"), true},
        {"gap", SPINE_PAGE("", "wrap: bounds, wrap-side: both, wrap-gap: (inside: 12pt)"),
         SPINE_PAGE("", "wrap: bounds, wrap-side: both, wrap-gap: (left: 12pt)"), true},
        {"anchored", SPINE_OBJECT("wrap: bounds, wrap-side: outside, wrap-gap: (outside: 9pt)"),
         SPINE_OBJECT("wrap: bounds, wrap-side: right, wrap-gap: (right: 9pt)"), true},
        {"margin", SPINE_MARGIN("", "inside: 1in, outside: 0.5in"),
         SPINE_MARGIN("", "left: 1in, right: 0.5in"), true},
        {"margin-bound", SPINE_MARGIN("", "inside: 1in, outside: 0.5in"),
         SPINE_MARGIN("binding: left, ", "inside: 1in, outside: 0.5in"), false},
    };

    bool good = true;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    {
        bytes a = {0}, b = {0};
        char name[64];
        snprintf(name, sizeof(name), "spine-%s-spoken", pairs[i].name);
        CHECK(output_of(pairs[i].spoken, name, ".pdf", "", &a));
        snprintf(name, sizeof(name), "spine-%s-edge", pairs[i].name);
        CHECK(output_of(pairs[i].edge, name, ".pdf", "", &b));
        const bool same = a.length == b.length && !memcmp(a.data, b.data, a.length);
        if (same != pairs[i].same)
            fprintf(stderr, "spine words, %s: %s\n", pairs[i].name, same ? "alike" : "different");
        good = good && same == pairs[i].same;
        bytes_free(&a);
        bytes_free(&b);
    }
    /* The right page has room for only one more line. Kept together,
     * these words need two at the left edge and move to the left page.
     * Its inside edge allows a hanging period, fitting them back on the
     * right. Stop after four with one located warning and a stable PDF. */
    {
        static const char cycle[] =
            "\\document(binding:left,font-size:12pt,leading:16pt,space-after:0pt,protrusion:true,"
            "protrusion-amounts:[(characters:\".\",right:100%)])\n\\story(f,through:[a,b]){First."
            "\n\n\\block(keep-together:true,align:inside){Ends "
            "here.}}\n\\page(p){\\frame(a,x:1in,y:1in,width:49pt,height:34pt)}\n\\page(q){\\frame("
            "b,x:1in,y:1in,width:49pt,height:1in)}\n";
        bytes first = {0}, second = {0}, message = {0};
        CHECK(output_of(cycle, "spine-cycle", ".pdf", "", &first));
        CHECK(output_of(cycle, "spine-cycle-repeat", ".pdf", "", &second));
        CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
        char path[1024];
        snprintf(path, sizeof(path), "%s/spine-cycle.err", work);
        CHECK(read_file(path, &message));
        CHECK(count(&message, ":4:41: warning: this paragraph changed page sides") == 1);
        CHECK(count(&message, "fourth composition") == 1);
        bytes_free(&message);
        bytes_free(&first);
        bytes_free(&second);
    }
    /* The period can hang at the right. The second frame fits these
     * words together only if that edge is aligned. One paragraph crosses
     * both frames, so the first line cannot decide for the second. */
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        static const char *const modes[] = {"start", "end", "outside", "inside"};
        word_box heads[4], tails[4];
        for (size_t i = 0; i < 4; ++i)
        {
            char source[512], name[64];
            snprintf(source, sizeof(source),
                     "\\document(binding:left,font-size:12pt,leading:16pt,align:%s,protrusion:true,"
                     "protrusion-amounts:[(characters:\".\",right:100%%)])\n"
                     "\\story(f,through:[a,b]){Ends here.\\newline()Ends here.}\n"
                     "\\page(p){\\frame(a,x:1in,y:1in,width:2in,height:0.3in)}\n"
                     "\\page(q){\\frame(b,x:1in,y:1in,width:49pt,height:1in)}\n",
                     modes[i]);
            snprintf(name, sizeof(name), "spine-optical-%s", modes[i]);
            bytes pdf = {0}, boxes = {0};
            CHECK(output_of(source, name, ".pdf", "", &pdf));
            bytes_free(&pdf);
            CHECK(pdftotext_read("-bbox -f 1 -l 1", name, &boxes) &&
                  word_at(&boxes, "Ends", &heads[i]));
            bytes_free(&boxes);
            CHECK(pdftotext_read("-bbox -f 2 -l 2", name, &boxes) &&
                  word_at(&boxes, "here.", &tails[i]));
            bytes_free(&boxes);
        }
        CHECK(heads[1].left - heads[0].left > 70 && tails[0].top - tails[1].top > 10);
        CHECK(close_to(heads[2].left, heads[1].left, 0.001) &&
              close_to(heads[3].left, heads[0].left, 0.001));
        CHECK(close_to(tails[2].top, tails[0].top, 0.001) &&
              close_to(tails[3].top, tails[1].top, 0.001));
    }
    /* The header is copied from page one and the footer from page two.
     * Each must move the same two inches as its own part of the table. */
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        static const char repeated[] =
            "\\document(binding:left,width:5in,height:3in,margin:0.5in,font-size:12pt,leading:14pt)"
            "\n"
            "\\paginate(a){\\table(align:outside,width:2in,header-rows:1,footer-rows:1){"
            "\\row{Harbour | Mast}\\row{North | One}\\row{South | Two}\\row{East | Three}"
            "\\row{West | Four}\\row{Up | Five}\\row{Down | Six}\\row{Above | Seven}"
            "\\row{Across | Eight}\\row{Below | Nine}\\row{Next | Ten}\\row{Pier | Finish}}}\n";
        bytes pdf = {0};
        CHECK(output_of(repeated, "spine-repeat", ".pdf", "", &pdf));
        bytes_free(&pdf);
        for (size_t page = 0; page < 2; ++page)
        {
            bytes boxes = {0};
            CHECK(pdftotext_read(page ? "-bbox -f 2 -l 2" : "-bbox -f 1 -l 1", "spine-repeat",
                                 &boxes));
            word_box head, foot, row;
            CHECK(word_at(&boxes, "Harbour", &head) && word_at(&boxes, "Pier", &foot) &&
                  word_at(&boxes, page ? "Next" : "North", &row));
            CHECK(close_to(head.left, row.left, 0.001) && close_to(foot.left, row.left, 0.001));
            CHECK(close_to(row.left, page ? 40 : 184, 0.001));
            bytes_free(&boxes);
        }
    }
    /* The two links in one paragraph fall into frames on opposite pages. Their
     * click targets use the same origins as their ink. Compare each to that line
     * at the explicit edge, without relying on a particular font's advances. */
#define SPINE_ACROSS(at) \
    "\\document(binding:left,font-size:12pt,leading:16pt,align:" at ")\n" \
    "\\story(t,through:[a,b]){\\link(\"https://example.org/a\"){Head}\\newline()" \
    "\\link(\"https://example.org/b\"){Tail}}\n" \
    "\\page(p){\\frame(a,x:1in,y:1in,width:3in,height:0.3in)}\n" \
    "\\page(q){\\frame(b,x:1in,y:1in,width:3in,height:1in)}\n"
    const char *const positions[] = {SPINE_ACROSS("start"), SPINE_ACROSS("end"),
                                     SPINE_ACROSS("outside"), SPINE_ACROSS("inside")};
    annotation marks[4][3];
    for (size_t i = 0; i < 4; ++i)
    {
        bytes pdf = {0};
        char name[64];
        snprintf(name, sizeof(name), "spine-lines-%zu", i);
        CHECK(output_of(positions[i], name, ".pdf", "", &pdf));
        CHECK(annotations_of(&pdf, marks[i], 3) == 2);
        bytes_free(&pdf);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(marks[1][i].rect[0] > marks[0][i].rect[0] + 100);
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(close_to(marks[2][i].rect[k], marks[1 - i][i].rect[k], 0.001));
            CHECK(close_to(marks[3][i].rect[k], marks[i][i].rect[k], 0.001));
        }
    }
#undef SPINE_ACROSS
#undef SPINE_FIGURES
#undef SPINE_PICTURES
#undef SPINE_HANG
#undef SPINE_TABLE
#undef SPINE_TABLES
#undef SPINE_EQUATIONS
#undef SPINE_THREADS
#undef SPINE_PAGES
#undef SPINE_FRAME
#undef SPINE_BLOCKS
#undef SPINE_ALIGN
#undef SPINE_MARGIN
#undef SPINE_OBJECT
#undef SPINE_PAGE
#undef SPINE_TEXT
    CHECK(good);
    puts("PASS inside and outside follow each line across bound pages and use right-page edges "
         "without a binding");
    return true;
}

/* A choice input read where no stroke reads it (LANGUAGE §12 "Inputs", `side: \choice([left,
 * right])`): as a drawn shape's, an image's, a group's or a nested use's `wrap-side:`, each use's
 * word deciding which side of the shape text keeps, and a choice of built-in colours read as a
 * fill. Drawn and wrapped byte-equal to artworks declared with those words; a use's word no wrap
 * side is and a word the choice lacks are refused at the use, a value of another kind where a word
 * is read at the input's name. */
static bool side_choices(void)
{
#define SIDE_TEXT \
    "The tide reached the outer wall at six, and the harbour lights came on one by one along " \
    "the quay while the boats turned on their moorings. "
#define SIDE_ART(name, side, tone) \
    "\\artwork(" name "){\\rectangle(width: 0.8in, height: 0.6in, fill: " tone ", stroke: " \
    "(paint: black, width: 1pt), wrap: bounds, wrap-side: " side ") \\group(x: 0.9in, wrap: " \
    "bounds, wrap-side: " side "){\\ellipse(width: 0.2in, height: 0.2in, fill: " tone ")}}\n"
#define SIDE_PAGE(a, b) \
    "\\page(p, width: 4in, height: 4in){\\frame(f, x: 0.25in, y: 0.25in, width: 3.5in, height: " \
    "3.5in){" SIDE_TEXT SIDE_TEXT SIDE_TEXT SIDE_TEXT "} " a " " b "}\n"
    static const char used[] =
        SIDE_ART("mark, inputs: (side: \\choice([left, right, both]), tone: \\choice([black, "
                 "white]))",
                 "side", "tone") SIDE_PAGE("\\mark(x: 1.2in, y: 0.6in)",
                                           "\\mark(x: 1.6in, y: 2.2in, side: right, tone: white)");
    static const char declared[] = SIDE_ART("m0", "left", "black") SIDE_ART("m1", "right", "white")
        SIDE_PAGE("\\m0(x: 1.2in, y: 0.6in)", "\\m1(x: 1.6in, y: 2.2in)");
    bytes a = {0}, b = {0}, c = {0};
    CHECK(output_of(used, "side-choices-used", ".pdf", "", &a));
    CHECK(output_of(declared, "side-choices-declared", ".pdf", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    /* The side decides: both uses on their default side draw other text. */
    static const char both_left[] = SIDE_ART("m0", "left", "black") SIDE_ART("m1", "left", "white")
        SIDE_PAGE("\\m0(x: 1.2in, y: 0.6in)", "\\m1(x: 1.6in, y: 2.2in)");
    CHECK(output_of(both_left, "side-choices-left", ".pdf", "", &c));
    CHECK(c.length != b.length || memcmp(c.data, b.data, c.length));
    bytes_free(&a);
    bytes_free(&b);
    bytes_free(&c);
    /* A use inside the artwork reads the input among its own options. */
    static const char nested[] =
        "\\artwork(dot){\\ellipse(width: 0.8in, height: 0.8in, fill: black)}\n"
        "\\artwork(mark, inputs: (side: \\choice([left, right]))){\\dot(wrap: bounds, wrap-side: "
        "side)}\n" SIDE_PAGE("\\mark(x: 1.2in, y: 0.6in, side: right)", "");
    static const char nested_declared[] =
        "\\artwork(dot){\\ellipse(width: 0.8in, height: 0.8in, fill: black)}\n"
        "\\artwork(m1){\\dot(wrap: bounds, wrap-side: right)}\n" SIDE_PAGE(
            "\\m1(x: 1.2in, y: 0.6in)", "");
    CHECK(output_of(nested, "side-choices-nested", ".pdf", "", &a));
    CHECK(output_of(nested_declared, "side-choices-nested-declared", ".pdf", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
#define SIDE_USE(choice, art, use) \
    "\\artwork(mark, inputs: (side: " choice ")){" art "}\n\\page(p, width: 4in, height: " \
    "3in){\\mark" use "}\n"
#define SIDE_SHAPE "\\rectangle(width: 1in, height: 1in, wrap: bounds, wrap-side: side)"

    static const struct
    {
        const char *name, *source, *line, *message;
    } refused[] = {
        {"side-choice-word", SIDE_USE("\\choice([left, round])", SIDE_SHAPE, "(side: round)"),
         ".litryn:2:", "its wrap-side both, largest, left"},
        {"side-choice-given", SIDE_USE("\\choice([left, right])", SIDE_SHAPE, "(side: both)"),
         ".litryn:2:", "one of a choice's"},
        {"side-choice-kind", SIDE_USE("2mm", SIDE_SHAPE, ""),
         ".litryn:1:", "its wrap-side both, largest, left"},
        {"side-choice-cap",
         SIDE_USE("\\choice([left, right])",
                  "\\line(x: 0in, y: 0in, to: (x: 1in, y: 0in), stroke: (width: 1pt, cap: side))",
                  ""),
         ".litryn:1:", "cap: butt, round or square"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].line) ||
            !find_in(message.data, message.length, refused[i].message))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
            return false;
        }
        bytes_free(&message);
    }
#undef SIDE_SHAPE
#undef SIDE_USE
#undef SIDE_PAGE
#undef SIDE_ART
#undef SIDE_TEXT
    puts("PASS a choice as a wrap's side and a choice of built-in colours: wrapped and drawn "
         "byte-equal to their declared twins; words no side takes refused where written");
    return true;
}

/* Angle and percentage inputs (LANGUAGE §12 "Inputs"): a group's rotation, skew and opacity in
 * an artwork read its inputs, in each use's own instance. A use is drawn, wraps text and sizes
 * itself in text exactly as the same artwork declared with what its inputs give: on a page, as a
 * decoration, in a line of text, with a text frame inside the turned group, inside a fitted, an
 * arranged and an outline-clipped group, fitted itself, and computed from the input; a choice of
 * angles and required ones too. A value of another kind or out of range is refused where it is
 * written: at the use that gives it, else at the input's name. */
static bool group_state_inputs(void)
{
#define TURN_TEXT \
    "The tide reached the outer wall at six, and the harbour lights came on one by one along " \
    "the quay while the boats turned on their moorings. "
#define TURN_ART(head, turn, fade, lean) \
    "\\artwork(" head "){\\group(x: 0.3in, y: 0.2in, rotation: " turn ", opacity: " fade \
    ", skew: " lean ", origin: (x: 0.4in, y: 0.35in), wrap: bounds){\\rectangle(width: 0.8in, " \
    "height: 0.7in, fill: (r: 200, g: 60, b: 40)) \\frame(x: 0.1in, y: 0.1in, width: 0.6in, " \
    "height: 0.45in){Tag}}}\n"
#define TURN_INPUTS "flag, inputs: (turn: 0deg, fade: 100%, lean: 0deg)"
#define TURN_PAGE(use) \
    "\\page(p, width: 4in, height: 4in){\\frame(f, x: 0.25in, y: 0.25in, width: 3.5in, height: " \
    "3.5in){" TURN_TEXT TURN_TEXT TURN_TEXT TURN_TEXT "} " use "}\n"

    static const struct
    {
        const char *name, *used, *declared;
    } twins[] = {
        {"turn-page",
         TURN_ART(TURN_INPUTS, "turn", "fade", "lean")
             TURN_PAGE("\\flag(x: 1.2in, y: 0.8in, turn: 35deg, fade: 60%)"),
         TURN_ART("flag", "35deg", "60%", "0deg") TURN_PAGE("\\flag(x: 1.2in, y: 0.8in)")},
        {"turn-skew",
         TURN_ART(TURN_INPUTS, "turn", "fade", "lean")
             TURN_PAGE("\\flag(x: 1.2in, y: 0.8in, lean: -20deg)"),
         TURN_ART("flag", "0deg", "100%", "-20deg") TURN_PAGE("\\flag(x: 1.2in, y: 0.8in)")},
        {"turn-default",
         TURN_ART(TURN_INPUTS, "turn", "fade", "lean") TURN_PAGE("\\flag(x: 1.2in, y: 0.8in)"),
         TURN_ART("flag", "0deg", "100%", "0deg") TURN_PAGE("\\flag(x: 1.2in, y: 0.8in)")},
        {"turn-decoration",
         TURN_ART(TURN_INPUTS, "turn", "fade", "lean") "\\paginate(t, width: 4in, height: 3in, "
                                                       "margin: 0.5in, decorations: "
                                                       "[\\flag(turn: 50deg)]){" TURN_TEXT "}\n",
         TURN_ART("flag", "50deg", "100%", "0deg") "\\paginate(t, width: 4in, height: 3in, "
                                                   "margin: 0.5in, decorations: [flag]){" TURN_TEXT
                                                   "}\n"},
        {"turn-in-text",
         TURN_ART(TURN_INPUTS, "turn", "fade", "lean") "\\paginate(t, width: 4in, height: 3in, "
                                                       "margin: 0.5in){One \\flag(turn: 35deg, "
                                                       "fade: 60%) two.}\n",
         TURN_ART("flag", "35deg", "60%", "0deg") "\\paginate(t, width: 4in, height: 3in, margin: "
                                                  "0.5in){One \\flag two.}\n"},
        {"turn-choice",
         TURN_ART("flag, inputs: (turn: \\choice([0deg, 90deg]), fade: percentage, lean: angle)",
                  "turn", "fade", "lean") TURN_PAGE("\\flag(x: 1.2in, y: 0.8in, turn: 90deg, "
                                                    "fade: 40%, lean: 10deg)"),
         TURN_ART("flag", "90deg", "40%", "10deg") TURN_PAGE("\\flag(x: 1.2in, y: 0.8in)")},
    };

    for (size_t i = 0; i < sizeof(twins) / sizeof(twins[0]); ++i)
    {
        char used[64], declared[64];
        snprintf(used, sizeof(used), "%s-used", twins[i].name);
        snprintf(declared, sizeof(declared), "%s-declared", twins[i].name);
        bytes a = {0}, b = {0};
        CHECK(output_of(twins[i].used, used, ".pdf", "", &a));
        CHECK(output_of(twins[i].declared, declared, ".pdf", "", &b));
        if (a.length != b.length || memcmp(a.data, b.data, a.length))
        {
            fprintf(stderr, "%s: the use differs from its declared twin\n", twins[i].name);
            return false;
        }
        bytes_free(&a);
        bytes_free(&b);
    }
    /* A negative control: the turn decides how the page's text wraps and what is drawn. */
    {
        bytes a = {0}, b = {0};
        CHECK(output_of(twins[0].used, "turn-control-a", ".pdf", "", &a));
        CHECK(output_of(twins[2].used, "turn-control-b", ".pdf", "", &b));
        CHECK(a.length != b.length || memcmp(a.data, b.data, a.length));
        bytes_free(&a);
        bytes_free(&b);
    }
#define TURN_SHAPE "\\rectangle(width: 1in, height: 1in, fill: black)"
#define TURN_USE(inputs, art, use) \
    "\\artwork(a, inputs: (" inputs ")){" art "}\n\\page(p, width: 4in, height: 3in){" use "}\n"

    /* Groups that measure or clip what they hold read each instance's turn: the artwork's body
     * is `before` the turn `after`, its use `use`, and its twin writes `written` for the turn. */
    static const struct
    {
        const char *name, *before, *after, *use, *written;
    } held[] = {
        {"turn-fitted", "\\group(width: 2in, height: 2in, fit: contain){\\group(rotation: ",
         "){" TURN_SHAPE "}}", "\\a(turn: 30deg)", "30deg"},
        {"turn-arranged", "\\group(arrange: row){\\group(rotation: ",
         "){" TURN_SHAPE "} " TURN_SHAPE "}", "\\a(turn: 30deg)", "30deg"},
        {"turn-outline", "\\group(clip: outline){\\group(rotation: ", "){" TURN_SHAPE "}}",
         "\\a(turn: 30deg)", "30deg"},
        {"turn-page-fit", "\\group(rotation: ", "){" TURN_SHAPE "}",
         "\\group(width: 2in, height: 2in, fit: contain){\\a(turn: 10deg)}", "10deg"},
        {"turn-expression", "\\group(rotation: ", " * 2){" TURN_SHAPE "}", "\\a(turn: 15deg)",
         "15deg"},
    };

    for (size_t i = 0; i < sizeof(held) / sizeof(held[0]); ++i)
    {
        char used[1024], declared[1024];
        const char *call = strstr(held[i].use, "\\a(");
        CHECK(call);
        CHECK(snprintf(used, sizeof(used),
                       "\\artwork(a, inputs: (turn: 0deg)){%sturn%s}\n\\page(p, width: 4in, "
                       "height: 3in){%s}\n",
                       held[i].before, held[i].after, held[i].use) > 0);
        CHECK(snprintf(declared, sizeof(declared),
                       "\\artwork(a){%s%s%s}\n\\page(p, width: 4in, height: 3in){%.*s\\a%s}\n",
                       held[i].before, held[i].written, held[i].after, (int)(call - held[i].use),
                       held[i].use, strchr(call, ')') + 1) > 0);
        bytes a = {0}, b = {0};
        CHECK(output_of(used, "turn-held-used", ".pdf", "", &a));
        CHECK(output_of(declared, "turn-held-declared", ".pdf", "", &b));
        if (a.length != b.length || memcmp(a.data, b.data, a.length))
        {
            fprintf(stderr, "%s: the use differs from its declared twin\n", held[i].name);
            return false;
        }
        bytes_free(&a);
        bytes_free(&b);
    }

    static const struct
    {
        const char *name, *source, *line, *message;
    } refused[] = {
        {"turn-length", TURN_USE("turn: 2mm", "\\group(rotation: turn){" TURN_SHAPE "}", "\\a"),
         ".litryn:1:51:", "this option does not take this value"},
        {"turn-percentage-skew",
         TURN_USE("fade: 50%", "\\group(skew: fade){" TURN_SHAPE "}", "\\a"),
         ".litryn:1:47:", "this value holds em or %"},
        {"turn-given-length",
         TURN_USE("turn: 0deg", "\\group(rotation: turn){" TURN_SHAPE "}", "\\a(turn: 2mm)"),
         ".litryn:2:44:", "a use gives each input a value of its kind"},
        {"turn-given-range",
         TURN_USE("turn: 0deg", "\\group(rotation: turn){" TURN_SHAPE "}", "\\a(turn: 400deg)"),
         ".litryn:2:44:", "this option does not take this value"},
        {"turn-given-opacity",
         TURN_USE("fade: 50%", "\\group(opacity: fade){" TURN_SHAPE "}", "\\a(fade: 150%)"),
         ".litryn:2:44:", "this option does not take this value"},
        {"turn-required", TURN_USE("turn: angle", "\\group(rotation: turn){" TURN_SHAPE "}", "\\a"),
         ".litryn:2:", "an input with no default"},
        {"turn-not-chosen",
         TURN_USE("turn: \\choice([0deg, 90deg])", "\\group(rotation: turn){" TURN_SHAPE "}",
                  "\\a(turn: 45deg)"),
         ".litryn:2:44:", "one of a choice's"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].line) ||
            !find_in(message.data, message.length, refused[i].message))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
            return false;
        }
        bytes_free(&message);
    }
#undef TURN_USE
#undef TURN_SHAPE
#undef TURN_PAGE
#undef TURN_INPUTS
#undef TURN_ART
#undef TURN_TEXT
    puts("PASS angle and percentage inputs: a group's rotation, skew and opacity per use, drawn, "
         "wrapped and sized in text byte-equal to declared twins; turns read once for every use "
         "and values of another kind refused where written");
    return true;
}

/* An artwork with a text frame used in text (LANGUAGE §3): its frame's text is that use's
 * repeated text, set where layout places the use, on the page it lands on. Drawn exactly as the
 * same artwork placed on the page where the use stood, beside a text-less twin holding its line:
 * every glyph and scope in the same place. Its page fields read its page (a later page, a repeated
 * header row's copy), and such a use in repeated text is refused where written. */
static bool artwork_text_in_text(void)
{
#define CARD_HEAD \
    "\\artwork(card){\\rectangle(width: 20mm, height: 6mm, fill: (r: 230, g: 230, b: 230)) " \
    "\\frame(x: 1mm, y: 0mm, width: 18mm, height: 6mm){Lab \\page-number}}\n" \
    "\\artwork(blank){\\rectangle(width: 20mm, height: 6mm, fill: (r: 230, g: 230, b: 230))}\n"
#define CARD_PAGE \
    "\\page(p, width: 4in, height: 3in){\\frame(f, x: 0.5in, y: 0.5in, width: 3in, height: 2in)"
    static const char used[] =
        CARD_HEAD CARD_PAGE "}\n\\story(s, through: [f]){One words \\card two.}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "card-used", ".svg", "", &a));
    double at[2];
    CHECK(object_painted_at(&a, at));
    char placed[1024];
    snprintf(placed, sizeof(placed),
             CARD_HEAD CARD_PAGE " \\card(x: %.9fin, y: %.9fin)}\n"
                                 "\\story(s, through: [f]){One words \\blank two.}\n",
             at[0], at[1]);
    CHECK(output_of(placed, "card-placed", ".svg", "", &b));
    static char x[16384], y[16384];
    CHECK(drawn_places(&a, x, sizeof(x)) && drawn_places(&b, y, sizeof(y)));
    if (strcmp(x, y))
    {
        fprintf(stderr, "in text:\n%s\non the page:\n%s", x, y);
    }
    CHECK(!strcmp(x, y));
    bytes_free(&a);
    bytes_free(&b);

    /* Wherever the use stands, its frame's text is set in the scope its shapes are painted in,
     * exactly: nudged, in a turned cell, as a margin note, in a note and in a heading. */
    static const char *const hosts[] = {
        "One \\card(x: 2mm, y: 1mm) two.",
        "\\table(column-widths: [1fr, 1fr]){\\row{\\cell(rotation: 90deg){Turn \\card} | Side}}",
        "Words \\group(width: 20mm, height: 6mm, anchor: outside){\\card} here.",
        "Words.\\footnote{Note \\card here.}",
        "\\heading(level: 1){Head \\card}",
    };
    for (size_t i = 0; i < sizeof(hosts) / sizeof(*hosts); ++i)
    {
        char source[1024], name[32];
        snprintf(source, sizeof(source),
                 CARD_HEAD "\\paginate(t, width: 5in, height: 3in, margin: %s){%s}\n",
                 i == 2 ? "1.2in" : "0.5in", hosts[i]);
        snprintf(name, sizeof(name), "card-host-%zu", i);
        CHECK(output_of(source, name, ".svg", "", &a));
        /* The same matrix twice and no third, the second scope holding glyphs (its text); the
         * first, the card's shapes, names its object in text. */
        const unsigned char *end = a.data + a.length;
        double first[6], second[6], third[6];
        const unsigned char *shapes = scope_matrix(a.data, end, first);
        CHECK(shapes != NULL);
        const unsigned char *text = scope_matrix(shapes + 1, end, second);
        CHECK(text != NULL && !memcmp(first, second, sizeof(first)));
        CHECK(!scope_matrix(text + 1, end, third));
        const unsigned char *close = find_in(text, a.length - (size_t)(text - a.data), "</g>");
        CHECK(close && find_in(text, (size_t)(close - text), "<use href=\"#g"));
        bytes_free(&a);
    }

    /* Its page fields read the page its use lands on: each copy of a repeated header row, and
     * the third page after the table. */
    static const char later[] =
        CARD_HEAD "\\paginate(t, width: 4in, height: 2.5in, margin: 0.5in){"
                  "\\table(header-rows: 1, column-widths: [1fr, 1fr]){\\row{Mark \\card | Side}\n"
                  "\\row{A | B}\n\\row{A | B}\n\\row{A | B}\n\\row{A | B}\n\\row{A | B}\n"
                  "\\row{A | B}\n\\row{A | B}\n\\row{A | B}\n\\row{A | B}}\n\n"
                  "Last \\card here.}\n";
    CHECK(output_of(later, "card-later", ".pdf", "", &a));
    bytes_free(&a);
    if (tool_available("pdftotext", "pdftotext -v"))
    {
        bytes text = {0};
        CHECK(pdftotext_read("-f 1 -l 1 -raw", "card-later", &text));
        CHECK(count(&text, "Lab 1") == 1 && count(&text, "Lab 2") == 0);
        bytes_free(&text);
        CHECK(pdftotext_read("-f 2 -l 2 -raw", "card-later", &text));
        CHECK(count(&text, "Lab 2") == 1 && count(&text, "Lab 1") == 0);
        bytes_free(&text);
        /* The header row's third copy and the paragraph after the table. */
        CHECK(pdftotext_read("-f 3 -l 3 -raw", "card-later", &text));
        CHECK(count(&text, "Lab 3") == 2 && count(&text, "Lab 2") == 0);
        bytes_free(&text);
    }

    /* In repeated text its text would repeat: refused at the use. */
    static const char *const repeated[] = {
        CARD_HEAD "\\artwork(holder){\\frame(x: 0mm, y: 0mm, width: 30mm, height: 10mm){A "
                  "\\card}}\n\\page(p, width: 4in, height: 3in){\\holder}\n",
        CARD_HEAD "\\artwork(holder){\\frame(x: 0mm, y: 0mm, width: 30mm, height: 10mm){"
                  "\\body}}\n\\page(p, width: 4in, height: 3in){\\holder{A \\card}}\n",
    };
    for (size_t i = 0; i < sizeof(repeated) / sizeof(*repeated); ++i)
    {
        char name[32], err[1024];
        snprintf(name, sizeof(name), "card-repeated-%zu", i);
        CHECK(compile_as(repeated[i], name, ".pdf", "") != 0);
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        CHECK(find_in(message.data, message.length, "where its text would repeat"));
        CHECK(find_in(message.data, message.length, i ? ".litryn:4:" : ".litryn:3:"));
        bytes_free(&message);
    }

    /* A copy's text cannot change its use's size (an artwork's frame does not grow), and holds
     * no note; the one thing in it reaching the text around its use is an object's wrap, which
     * reaches every frame on its page. Its use's places settle, so the guard behind them (3273,
     * LANGUAGE "Problems and their stand-ins") is reached by neither: both compile, no problem. */
    static const char *const settling[] = {
        "\\artwork(badge){\\frame(x: 0pt, y: 0pt, width: 40pt, height: 60pt){"
        "\\rectangle(x: -200pt, y: 0pt, width: 400pt, height: 4pt, fill: black, anchor: top, "
        "wrap: bounds, wrap-gap: 2pt)\n\nA \\page-number}}\n",
        CARD_HEAD,
    };
    for (size_t i = 0; i < sizeof(settling) / sizeof(*settling); ++i)
    {
        char source[1024], name[32], err[1024];
        snprintf(source, sizeof(source),
                 "%s\\paginate(t, width: 5in, height: 3in, margin: 0.5in){Before \\%s after, "
                 "and words enough to fill a line or two of the column here and there.\n\n"
                 "\\heading(level: 1){Then \\%s}\n\nMore words \\%s here.}\n",
                 settling[i], i ? "card" : "badge", i ? "card" : "badge", i ? "card" : "badge");
        snprintf(name, sizeof(name), "card-settles-%zu", i);
        CHECK(compile_as(source, name, ".pdf", "") == 0);
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        CHECK(!find_in(message.data, message.length, "no place holds"));
        bytes_free(&message);
    }
#undef CARD_PAGE
#undef CARD_HEAD
    puts("PASS an artwork with a text frame in text: its text set where its use stands, as "
         "placed there on its page; page fields read that page; refused in repeated text; its "
         "places settle with a wrap in its text");
    return true;
}

/* Objects in repeated text (LANGUAGE §3, §5): a drawn shape, an artwork's use with and without
 * inputs and a `returns: visual` call stand in an artwork frame's own text, in a use's body on a
 * page and in a decoration's body over a paginate's pages, each drawn as an artwork holding what
 * it draws: byte-equal to that document with each written as such an artwork's bare use. An image
 * and a group stand in a use's body too; a `\body` in a use's or a decoration's body is no
 * frame's and is unknown there, located. */
static bool objects_in_repeated_text(void)
{
#define REPEATED_HEAD \
    "\\let(rust: (r: 180, g: 80, b: 40))\n" \
    "\\command(badge, inputs: (w: 3mm), returns: visual){\n" \
    "  return doc.rectangle{width = w, height = 3 * mm, fill = 'rust'}\n" \
    "}\n" \
    "\\artwork(dot, inputs: (tone: (r: 0, g: 0, b: 0), size: 3mm)){\\rectangle(width: size, " \
    "height: 3mm, fill: tone)}\n" \
    "\\artwork(plain){\\ellipse(width: 2mm, height: 2mm, fill: rust)}\n"
#define REPEATED_TAIL(frame, deco, body) \
    "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 3in, height: 0.5in){Tag " frame \
    ": \\body}}\n" \
    "\\paginate(t, width: 4in, height: 3in, margin: 0.75in, decorations: [\\tag{Deco " deco \
    " \\group(width: 3mm, height: 3mm){\\plain} end}]){One.\n\nTwo.\n\nThree.\n\nFour.\n\n" \
    "Five.\n\nSix.}\n" \
    "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: 0.5in){Alpha " body \
    " \\image(\"resources/star.png\", height: 9pt) end}}\n"
    static const char used[] = REPEATED_HEAD REPEATED_TAIL(
        "\\rectangle(width: 2mm, height: 4mm, fill: rust) \\plain \\dot(tone: rust) \\badge(w: "
        "2mm)",
        "\\rectangle(width: 3mm, height: 2mm, fill: rust) \\plain \\dot(size: 5mm) \\badge(w: 4mm)",
        "\\rectangle(width: 2mm, height: 4mm, fill: rust) \\plain \\dot(tone: rust, size: 4mm) "
        "\\badge(w: 5mm)");
    static const char declared[] = REPEATED_HEAD
        "\\artwork(a1){\\rectangle(width: 2mm, height: 4mm, fill: rust)}\n"
        "\\artwork(a2){\\rectangle(width: 3mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a3){\\rectangle(width: 2mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a4){\\rectangle(width: 3mm, height: 2mm, fill: rust)}\n"
        "\\artwork(a5){\\rectangle(width: 4mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a6){\\rectangle(width: 5mm, height: 3mm, fill: rust)}\n"
        "\\artwork(a7){\\rectangle(width: 5mm, height: 3mm, fill: (r: 0, g: 0, b: 0))}\n"
        "\\artwork(a8){\\rectangle(width: 4mm, height: 3mm, fill: rust)}\n" REPEATED_TAIL(
            "\\a1 \\plain \\a2 \\a3", "\\a4 \\plain \\a7 \\a8", "\\a1 \\plain \\a5 \\a6");
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "repeated-used", ".pdf", "--evaluate", &a));
    CHECK(output_of(declared, "repeated-declared", ".pdf", "--evaluate", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    /* The paginate's two pages, each with its decoration, and the designed page. */
    CHECK(count_in(a.data, a.length, "/Type /Page ") == 3);
    bytes_free(&a);
    bytes_free(&b);

    static const char *const unknown[] = {
        "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 3in, height: 0.5in){\\body}}\n"
        "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: 0.5in){A \\body}}\n",
        "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 3in, height: 0.5in){\\body}}\n"
        "\\page(p, width: 4in, height: 3in, decorations: [\\tag{A \\body}]){}\n",
    };
    for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); ++i)
    {
        char name[32];
        snprintf(name, sizeof(name), "repeated-body-%zu", i);
        CHECK(compile_as(unknown[i], name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        CHECK(find_in(message.data, message.length, "no command has this name"));
        CHECK(find_in(message.data, message.length, "(\\body)"));
        CHECK(find_in(message.data, message.length, ".litryn:2:"));
        bytes_free(&message);
    }
    /* In a `(first:, rest:)` record of decorations too: the first page's and the rest's. */
    static const char split_used[] =
        REPEATED_HEAD "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 3in, height: 0.5in){Tag: "
                      "\\body}}\n"
                      "\\paginate(t, width: 4in, height: 3in, margin: 0.75in, decorations: (first: "
                      "[\\tag{First \\rectangle(width: 2mm, height: 4mm, fill: rust)}], rest: "
                      "[\\tag{Rest \\dot(tone: rust)}])){One.\n\nTwo.\n\nThree.\n\nFour.\n\n"
                      "Five.\n\nSix.}\n";
    static const char split_declared[] =
        REPEATED_HEAD "\\artwork(a1){\\rectangle(width: 2mm, height: 4mm, fill: rust)}\n"
                      "\\artwork(a2){\\rectangle(width: 3mm, height: 3mm, fill: rust)}\n"
                      "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 3in, height: 0.5in){Tag: "
                      "\\body}}\n"
                      "\\paginate(t, width: 4in, height: 3in, margin: 0.75in, decorations: (first: "
                      "[\\tag{First \\a1}], rest: [\\tag{Rest \\a2}])){One.\n\nTwo.\n\nThree.\n\n"
                      "Four.\n\nFive.\n\nSix.}\n";
    CHECK(output_of(split_used, "repeated-split-used", ".pdf", "--evaluate", &a));
    CHECK(output_of(split_declared, "repeated-split-declared", ".pdf", "--evaluate", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
#undef REPEATED_TAIL
#undef REPEATED_HEAD
    puts("PASS objects in repeated text: shapes, uses and visual calls in an artwork frame's "
         "text, a use's body and a decoration's, byte-equal to their declared twins");
    return true;
}

/* An artwork frame's paint from its inputs (LANGUAGE §12 "Inputs"): a frame's `fill:`, its
 * stroke's paint and one edge's may each be a colour input, which each use and each decoration as
 * a call gives: byte-equal to artworks declared with what the inputs give; a value of another kind
 * refuses at the use. */
static bool frame_paint_inputs(void)
{
#define FRAME_PAINTS \
    "\\let(rust: (r: 180, g: 80, b: 40), sand: (r: 230, g: 220, b: 190), " \
    "navy: (r: 30, g: 60, b: 90))\n"
#define FRAME_OF(name, fill, edge) \
    "\\artwork(" name "){\\frame(t, x: 0in, y: 0in, width: 2in, height: 0.5in, fill: " fill \
    ", stroke: (paint: " edge ", width: 1pt)){Tag \\body}}\n"
    static const char used[] = FRAME_PAINTS FRAME_OF(
        "tag, inputs: (tone: sand, edge: color)", "tone",
        "edge") "\\paginate(r, width: 4in, height: 3in, decorations: [\\tag(edge: "
                "navy){Deco}]){Text.}\n"
                "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: 0.5in, edge: rust){One} "
                "\\tag(x: 0.5in, y: 1.5in, tone: rust, edge: navy){Two}}\n";
    static const char declared[] =
        FRAME_PAINTS FRAME_OF("t1", "sand", "navy") FRAME_OF("t2", "sand", "rust") FRAME_OF(
            "t3", "rust",
            "navy") "\\paginate(r, width: 4in, height: 3in, decorations: [\\t1{Deco}]){Text.}\n"
                    "\\page(p, width: 4in, height: 3in){\\t2(x: 0.5in, y: 0.5in){One} "
                    "\\t3(x: 0.5in, y: 1.5in){Two}}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "frame-paint-used", ".pdf", "", &a));
    CHECK(output_of(declared, "frame-paint-declared", ".pdf", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
    static const char refused[] =
        FRAME_PAINTS FRAME_OF("tag, inputs: (tone: sand, edge: color)", "tone",
                              "edge") "\\page(p, width: 4in, height: 3in){\\tag(x: 0.5in, y: "
                                      "0.5in, tone: 2mm, edge: navy){One}}\n";
    CHECK(compile_as(refused, "frame-paint-refused", ".pdf", "") != 0);
    char err[1024];
    snprintf(err, sizeof(err), "%s/frame-paint-refused.err", work);
    bytes message = {0};
    CHECK(read_file(err, &message));
    CHECK(find_in(message.data, message.length, ".litryn:3:"));
    CHECK(find_in(message.data, message.length, "a use gives each input a value of its kind"));
    bytes_free(&message);
    /* One edge's paint takes an input as any paint does: a frame's and a rectangle's, byte-equal
     * to the colour written there. */
    static const char *const edged[] = {
        FRAME_PAINTS "\\artwork(tag, inputs: (edge: color)){\\frame(t, x: 0in, y: 0in, width: 2in, "
                     "height: 0.5in, stroke: (top: edge)){Tag}}\n"
                     "\\page(p, width: 4in, height: 3in){\\tag(edge: rust)}\n",
        FRAME_PAINTS
        "\\artwork(tag, inputs: (edge: color)){\\rectangle(x: 0in, y: 0in, width: 2in, "
        "height: 0.5in, stroke: (top: edge))}\n"
        "\\page(p, width: 4in, height: 3in){\\tag(edge: rust)}\n",
    };
    static const char *const edged_declared[] = {
        FRAME_PAINTS "\\artwork(tag){\\frame(t, x: 0in, y: 0in, width: 2in, height: 0.5in, "
                     "stroke: (top: rust)){Tag}}\n"
                     "\\page(p, width: 4in, height: 3in){\\tag}\n",
        FRAME_PAINTS "\\artwork(tag){\\rectangle(x: 0in, y: 0in, width: 2in, height: 0.5in, "
                     "stroke: (top: rust))}\n"
                     "\\page(p, width: 4in, height: 3in){\\tag}\n",
    };
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(output_of(edged[i], "frame-paint-edge", ".pdf", "", &a));
        CHECK(output_of(edged_declared[i], "frame-paint-edge-declared", ".pdf", "", &b));
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        bytes_free(&a);
        bytes_free(&b);
    }
#undef FRAME_OF
#undef FRAME_PAINTS
    puts("PASS an artwork frame's fill and stroke paint from its inputs, per use and decoration, "
         "byte-equal to declared twins");
    return true;
}

/* String inputs (LANGUAGE §12 "Inputs"): an artwork's frame shows the string each use,
 * decoration as a call or Lua-placed use gives its input where its text writes the input's name,
 * else the default; byte-equal to artworks declared with that text. A required one not given and
 * a value of another kind refuse at the use, a string where no string is read at its name, as a
 * `\let` string's name there is. */
static bool string_inputs(void)
{
#define STRING_HEAD "\\let(edition: \"Third edition\")\n"
#define STRING_FRAME(name, text) \
    "\\artwork(" name "){\\frame(x: 0in, y: 0in, width: 3in, height: 0.5in){" text "}}\n"
    static const char used[] = STRING_HEAD STRING_FRAME(
        "tag, inputs: (legend: \"Methods\", note: string)",
        "\\legend: \\emph{\\note}") "\\command(placed, returns: visual){ "
                                    "doc.place{'tag', x = 36 * pt, y = 144 "
                                    "* pt, note = 'edition', legend = doc.text('Logged')} }\n"
                                    "\\paginate(r, width: 4in, height: "
                                    "3in, decorations: [\\tag(note: "
                                    "\"deco\")]){Text.}\n"
                                    "\\page(one, width: 4in, height: "
                                    "3in){\\tag(x: 0.5in, y: 0.5in, note: "
                                    "\"first\") \\tag(x: 0.5in, y: 1.5in, "
                                    "legend: \"Results\", note: edition) "
                                    "\\placed}\n";
    static const char declared[] = STRING_HEAD STRING_FRAME(
        "t0", "Methods: \\emph{deco}") STRING_FRAME("t1", "Methods: \\emph{first}")
        STRING_FRAME("t2", "Results: \\emph{Third edition}") STRING_FRAME(
            "t3", "Logged: \\emph{Third edition}") "\\paginate(r, width: 4in, height: 3in, "
                                                   "decorations: [t0]){Text.}\n"
                                                   "\\page(one, width: 4in, height: 3in){\\t1(x: "
                                                   "0.5in, y: 0.5in) \\t2(x: 0.5in, "
                                                   "y: 1.5in) \\t3(x: 0.5in, y: 2in)}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "string-inputs-used", ".pdf", "--evaluate", &a));
    CHECK(output_of(declared, "string-inputs-declared", ".pdf", "--evaluate", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    CHECK(find_in(a.data, a.length, "/Count 2"));
    bytes_free(&a);
    bytes_free(&b);

    static const struct
    {
        const char *name, *source, *line, *message;
    } refused[] = {
        {"string-input-required",
         STRING_HEAD STRING_FRAME("tag, inputs: (note: string)", "\\note") "\\page(p, width: 4in, "
                                                                           "height: 3in){\\tag}\n",
         ".litryn:3:", "an input with no default"},
        {"string-input-kind",
         STRING_HEAD STRING_FRAME("tag, inputs: (note: \"a\")",
                                  "\\note") "\\page(p, width: 4in, "
                                            "height: 3in){\\tag(note: "
                                            "2mm)}\n",
         ".litryn:3:", "a use gives each input a value of its kind"},
        {"string-input-colour",
         STRING_HEAD STRING_FRAME("tag, inputs: (note: \"a\")",
                                  "\\note") "\\page(p, width: 4in, "
                                            "height: 3in){\\tag(note: "
                                            "black)}\n",
         ".litryn:3:", "a use gives each input a value of its kind"},
        {"string-input-fill",
         STRING_HEAD "\\artwork(tag, inputs: (note: \"a\")){\\rectangle(width: 1in, height: 1in, "
                     "fill: note)}\n\\page(p, width: 4in, height: 3in){\\tag}\n",
         ".litryn:2:", "this name is not a shared value"},
        {"string-input-body",
         STRING_HEAD STRING_FRAME("tag, inputs: (note: \"a\")",
                                  "\\body") "\\page(p, width: 4in, "
                                            "height: 3in){\\tag{\\note}"
                                            "}\n",
         ".litryn:3:",
         "no command has this name: declare it with \\command, or \\use the library that does "
         "(\\note)"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].line) ||
            !find_in(message.data, message.length, refused[i].message))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
            return false;
        }
        bytes_free(&message);
    }
#undef STRING_FRAME
#undef STRING_HEAD
    puts("PASS string inputs shown in an artwork frame's text per use, decoration and Lua use, "
         "byte-equal to declared twins");
    return true;
}

/* Choice inputs (LANGUAGE §12 "Inputs"): `\choice([butt, round])` is one of its words, the first
 * the default, read wherever such a word is, a drawn shape's or a frame's stroke cap, join, align,
 * start or end among them; each use, decoration as a call and Lua-placed use gives one,
 * byte-equal to artworks declared with those words. A word no choice holds is refused at the use,
 * a repeated entry and an empty choice at the choice, a word beside a value at the `\\choice`, and
 * a word where its reader takes no such word as that word written there is. */
static bool choice_inputs(void)
{
#define CHOICE_ART(name, cap, head, join) \
    "\\artwork(" name "){\\line(x: 0in, y: 0in, to: (x: 2in, y: 0in), stroke: (width: 4pt, " \
    "cap: " cap ", end: " head ")) \\frame(x: 0in, y: 0.2in, width: 2in, height: 0.5in, " \
    "stroke: (paint: black, width: 3pt, join: " join ")){Tag}}\n"
    static const char used[] =
        CHOICE_ART("rule, inputs: (ends: \\choice([butt, round, square]), head: \\choice([none, "
                   "arrow, bar]), corner: \\choice([miter, round, bevel]))",
                   "ends", "head",
                   "corner") "\\command(placed, returns: visual){ doc.place{'rule', x = 36 * pt, "
                             "y = 144 * pt, ends = 'square', head = 'bar'} }\n"
                             "\\paginate(r, width: 4in, height: 3in, decorations: [\\rule(corner: "
                             "bevel)]){Text.}\n"
                             "\\page(one, width: 4in, height: 3in){\\rule(x: 0.5in, y: 0.5in) "
                             "\\rule(x: 0.5in, y: 1.2in, ends: round, head: arrow, corner: round) "
                             "\\placed}\n";
    static const char declared[] = CHOICE_ART("r0", "butt", "none", "bevel")
        CHOICE_ART("r1", "butt", "none", "miter") CHOICE_ART("r2", "round", "arrow", "round")
            CHOICE_ART("r3", "square", "bar",
                       "miter") "\\paginate(r, width: 4in, height: 3in, decorations: [r0]){Text.}\n"
                                "\\page(one, width: 4in, height: 3in){\\r1(x: 0.5in, y: 0.5in) "
                                "\\r2(x: 0.5in, y: "
                                "1.2in) \\r3(x: 0.5in, y: 2in)}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "choice-inputs-used", ".pdf", "--evaluate", &a));
    CHECK(output_of(declared, "choice-inputs-declared", ".pdf", "--evaluate", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
#define CHOICE_LINE(choice) \
    "\\artwork(rule, inputs: (ends: " choice ")){\\line(x: 0in, y: 0in, to: (x: 2in, y: 0in), " \
    "stroke: (width: 4pt, cap: ends))}\n"

    static const struct
    {
        const char *name, *source, *line, *message;
    } refused[] = {
        {"choice-input-given",
         CHOICE_LINE("\\choice([butt, round])") "\\page(p, width: 4in, height: 3in){\\rule(ends: "
                                                "square)}\n",
         ".litryn:2:", "one of a choice's"},
        {"choice-input-part",
         CHOICE_LINE("\\choice([butt, miter])") "\\page(p, width: 4in, "
                                                "height: 3in){\\rule(ends: miter)}\n",
         ".litryn:2:", "cap: butt, round or square"},
        {"choice-input-repeated",
         CHOICE_LINE("\\choice([butt, butt])") "\\page(p, width: 4in, "
                                               "height: 3in){\\rule}\n",
         ".litryn:1:", "a choice of different values or of different words"},
        {"choice-input-word",
         CHOICE_LINE("\\choice([butt, 2pt])") "\\page(p, width: 4in, height: "
                                              "3in){\\rule}\n",
         ".litryn:1:", "lists either words or values"},
        {"choice-input-empty",
         CHOICE_LINE("\\choice([])") "\\page(p, width: 4in, height: "
                                     "3in){\\rule}\n",
         ".litryn:1:", "a choice of different values or of different words"},
        {"choice-input-fill",
         "\\artwork(rule, inputs: (ends: \\choice([butt]))){\\rectangle(width: 1in, height: 1in, "
         "fill: ends)}\n\\page(p, width: 4in, height: 3in){\\rule}\n",
         ".litryn:1:", "this name is not a shared value"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].line) ||
            !find_in(message.data, message.length, refused[i].message))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
            return false;
        }
        bytes_free(&message);
    }
#undef CHOICE_LINE
#undef CHOICE_ART
    puts("PASS choice inputs as a stroke's cap, join and end per use, decoration and Lua use, "
         "byte-equal to declared twins");
    return true;
}

/* List inputs (LANGUAGE §12 "Inputs"): a list input stands for a list wherever one is read in its
 * artwork, a drawn shape's, an edge's and a frame's stroke dash among them, and each use,
 * decoration as a call and Lua-placed use gives one, written out or a `\let` list's name;
 * byte-equal to artworks declared with those dashes. A use giving no list is refused at its value,
 * and a list no dash is, or a value of another kind where a list is read, as the value written
 * there is: at the value a use gave, else at the input's name. */
static bool list_inputs(void)
{
#define LIST_HEAD "\\let(beat: [1pt, 1pt])\n"
#define LIST_ART(name, dash) \
    "\\artwork(" name "){\\line(x: 0in, y: 0in, to: (x: 2in, y: 0in), stroke: (width: 1pt, " \
    "dash: " dash ")) \\frame(x: 0in, y: 0.2in, width: 2in, height: 0.5in, stroke: (paint: " \
    "black, dash: " dash ")){Tag} \\rectangle(x: 0in, y: 0.8in, width: 1in, height: 0.3in, " \
    "stroke: (top: (paint: black, dash: " dash ")))}\n"
    static const char used[] =
        LIST_HEAD LIST_ART("rule, inputs: (pattern: [3pt, 2pt])",
                           "pattern") "\\command(placed, returns: visual){ doc.place{'rule', x = "
                                      "36 * pt, y = 144 * pt, pattern = 'beat'} }\n"
                                      "\\paginate(r, width: 4in, height: 3in, decorations: "
                                      "[\\rule(pattern: [])]){Text.}\n"
                                      "\\page(one, width: 4in, height: 3in){\\rule(x: 0.5in, y: "
                                      "0.5in) \\rule(x: 0.5in, y: 1.2in, pattern: [5pt, 1pt, 1pt, "
                                      "1pt]) \\placed}\n";
    static const char declared[] = LIST_HEAD LIST_ART("r0", "[]") LIST_ART("r1", "[3pt, 2pt]")
        LIST_ART("r2", "[5pt, 1pt, 1pt, 1pt]") LIST_ART(
            "r3", "beat") "\\paginate(r, width: 4in, height: 3in, decorations: [r0]){Text.}\n"
                          "\\page(one, width: 4in, height: 3in){\\r1(x: 0.5in, y: 0.5in) \\r2(x: "
                          "0.5in, y: "
                          "1.2in) \\r3(x: 0.5in, y: 2in)}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(used, "list-inputs-used", ".pdf", "--evaluate", &a));
    CHECK(output_of(declared, "list-inputs-declared", ".pdf", "--evaluate", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);

    static const struct
    {
        const char *name, *source, *line, *message;
    } refused[] = {
        {"list-input-kind",
         LIST_HEAD LIST_ART("rule, inputs: (pattern: [3pt, 2pt])",
                            "pattern") "\\page(p, width: 4in, height: 3in){\\rule(pattern: 3pt)}\n",
         ".litryn:3:", "a use gives each input a value of its kind"},
        {"list-input-given",
         LIST_HEAD LIST_ART("rule, inputs: (pattern: [3pt, 2pt])",
                            "pattern") "\\page(p, width: 4in, height: 3in){\\rule(pattern: [1pt, "
                                       "-2pt])}\n",
         ".litryn:3:", "dash: 3pt or [3pt, 2pt]"},
        {"list-input-default",
         LIST_HEAD LIST_ART("rule, inputs: (pattern: [3pt, -2pt])",
                            "pattern") "\\page(p, width: 4in, height: 3in){\\rule}\n",
         ".litryn:2:", "dash: 3pt or [3pt, 2pt]"},
        {"list-input-width",
         LIST_HEAD "\\artwork(rule, inputs: (pattern: [3pt])){\\rectangle(width: pattern, height: "
                   "1in)}\n\\page(p, width: 4in, height: 3in){\\rule}\n",
         ".litryn:2:", "does not take this value"},
        {"list-input-colour",
         LIST_HEAD "\\artwork(rule, inputs: (tone: black)){\\line(x: 0in, y: 0in, to: (x: 1in, y: "
                   "0in), stroke: (width: 1pt, dash: tone))}\n\\page(p, width: 4in, height: "
                   "3in){\\rule}\n",
         /* A colour's name where a dash goes is one dash written alone, as in `[tone]`. */
         ".litryn:2:", "this name is not a shared value"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(compile_as(refused[i].source, refused[i].name, ".pdf", "") != 0);
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, refused[i].name);
        bytes message = {0};
        CHECK(read_file(err, &message));
        if (!find_in(message.data, message.length, refused[i].line) ||
            !find_in(message.data, message.length, refused[i].message))
        {
            fprintf(stderr, "%s: %.*s\n", refused[i].name, (int)message.length,
                    (const char *)message.data);
            return false;
        }
        bytes_free(&message);
    }
#undef LIST_ART
#undef LIST_HEAD
    puts("PASS list inputs as a drawn shape's, an edge's and a frame's stroke dash per use, "
         "decoration and Lua use, byte-equal to declared twins");
    return true;
}

/* The left edge, in inches, of the one picture `source` paints. */
static bool picture_at(const char *source, const char *name, double *x)
{
    bytes svg = {0};
    CHECK(output_of(source, name, ".svg", "--format svg", &svg));
    const unsigned char *painted = find_in(svg.data, svg.length, "<image ");
    CHECK(painted && sscanf((const char *)painted, "<image x=\"%lf\"", x) == 1);
    bytes_free(&svg);
    return true;
}

/* An object off its line stands across its column by its own `align` alone (LANGUAGE "Anchored
 * objects"), whatever the text around it is aligned by: within that text's indents and insets,
 * beside its marker and in its cell, and from the right in text set right to left. */
static bool objects_align_alone(void)
{
#define ALIGN_PAGE(options) \
    "\\document(margin:0.5in" options ")\n\\paginate(t,width:6in,height:4in){"
#define ALIGN_PICTURE \
    "width:1in,height:1in,fit:stretch,alt:\"A\"){\\image(\"resources/gradient.png\")}"

    static const struct
    {
        const char *name, *open, *close;
        double x[3]; /* Of a picture an inch wide, by its align: start, center and end. */
        bool every;  /* Each object, not the captioned figure alone. */
    } around[] = {
        {"text", ALIGN_PAGE(""), "", {0.5, 2.5, 4.5}, false},
        {"document", ALIGN_PAGE(",align:center"), "", {0.5, 2.5, 4.5}, false},
        {"center", ALIGN_PAGE("") "\\block(align:center){", "}", {0.5, 2.5, 4.5}, true},
        {"end", ALIGN_PAGE("") "\\block(align:end,protrusion:true){", "}", {0.5, 2.5, 4.5}, false},
        {"outside", ALIGN_PAGE("") "\\block(align:outside){", "}", {0.5, 2.5, 4.5}, false},
        {"justified", ALIGN_PAGE("") "\\block(align:full-justify){", "}", {0.5, 2.5, 4.5}, false},
        {"indents",
         ALIGN_PAGE("") "\\block(align:end,start-indent:1in,end-indent:0.5in){",
         "}",
         {1.5, 2.75, 4.0},
         false},
        {"inset", ALIGN_PAGE("") "\\block(align:center,inset:0.5in){", "}", {1.0, 2.5, 4.0}, false},
        {"item",
         ALIGN_PAGE("") "\\block(align:center){\\list{\\item{Words.\n\n",
         "}}}",
         {0.75, 2.625, 4.5},
         false},
        {"cell",
         ALIGN_PAGE("") "\\table(width:4in,cell-inset:0.1in){\\row{\\cell(align:end){",
         "} | b}}",
         {1.1, 1.5, 1.9},
         false},
        {"rtl", ALIGN_PAGE("") "\\block(direction:rtl){", "}", {4.5, 2.5, 0.5}, true},
        {"rtl-end",
         ALIGN_PAGE("") "\\block(direction:rtl,align:end,protrusion:true){",
         "}",
         {4.5, 2.5, 0.5},
         false},
    };

    static const char *const aligns[] = {"start", "center", "end"};
    static const char *const objects[][2] = {
        {"\\figure(align:", "){\\group(" ALIGN_PICTURE "\\caption{Cap}}"},
        {"\\group(anchor:above,align:", "," ALIGN_PICTURE "\n\nAfter."},
        {"\\group(anchor:top,align:", "," ALIGN_PICTURE "\n\nAfter."},
        {"\\group(anchor:above,wrap:jump,align:", "," ALIGN_PICTURE "\n\nAfter."},
    };

    bool good = true;
    for (size_t i = 0; i < sizeof(around) / sizeof(*around); ++i)
    {
        for (size_t o = 0; o < (around[i].every ? sizeof(objects) / sizeof(*objects) : 1); ++o)
        {
            for (size_t k = 0; k < 3; ++k)
            {
                char source[1024], name[64];
                snprintf(source, sizeof(source), "%s%s%s%s%s}\n", around[i].open, objects[o][0],
                         aligns[k], objects[o][1], around[i].close);
                snprintf(name, sizeof(name), "align-%s-%zu-%s", around[i].name, o, aligns[k]);
                double x = 0;
                CHECK(picture_at(source, name, &x));
                if (x < around[i].x[k] - 0.001 || x > around[i].x[k] + 0.001)
                {
                    fprintf(stderr, "%s: picture at %f, wanted %f\n", name, x, around[i].x[k]);
                    good = false;
                }
            }
        }
    }
#undef ALIGN_PICTURE
#undef ALIGN_PAGE
    CHECK(good);
    puts(
        "PASS a picture stands across its column by its own align alone: in text aligned otherwise "
        "or set right to left, within indents and insets, in an item and in a cell");
    return true;
}

/* Spanning objects (LANGUAGE §5): `span: all` or a number of columns sets a figure, with its
 * caption, or an anchored group across its frame's columns, and `align` places it within their
 * width; one in its line or in a margin spans nothing, and a span is all or 2 or more. */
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
        double x = 0;
        CHECK(picture_at(rows[i].source, rows[i].name, &x));
        if (x < rows[i].x - 0.001 || x > rows[i].x + 0.001)
            fprintf(stderr, "%s: picture at %f, wanted %f\n", rows[i].name, x, rows[i].x);
        CHECK(x > rows[i].x - 0.001 && x < rows[i].x + 0.001);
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
        SPAN_PAGE "\\figure(span:4294967295){" SPAN_PICTURE "}\n\nAfter.}\n",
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

/* A group's wrap around a frame of its own: in the band, words right of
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

/* Text on both sides: the words meeting a band keep out of [left, right] and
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

/* Where lines actually fall: no word enters a wrap's box, its gap included (points). */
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

/* `wrap: outline`, `wrap-side: left`: every word meeting the ellipse's height (centre cx, cy,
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

/* Text wrap (LANGUAGE §5): a rectangle, ellipse or image on a page wraps the story in a frame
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
        /* The same box drawn in a moved group, as a line from its start to its end (its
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
        /* Under a clipping group, its box within the clip's (LANGUAGE §12): a 3in bar from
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
         * room; clipped to the box, 2.5in to 3.5in, the text keeps to its wider side, left. */
        {"wrap-clip-fit",
         WRAP_PAGE("\\group(x:2.5in,y:1in,width:1in,height:1in,fit:cover,clip:bounds){"
                   "\\rectangle(x:0in,y:0in,width:6in,height:1in,fill:(r:200,g:180,b:150),"
                   "wrap:bounds,wrap-side:largest)}",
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
        /* A group's wrap: around what its children show, the union of their boxes, within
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
        /* A use of an artwork: around what its artwork shows there, its inputs applied. A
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
        /* Inside an artwork: its rectangle where a use places it, a group's union in it,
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
    /* wrap-side: both, written or not: the text runs on from the left stretch into the right one;
     * its box from 1in to 2in down, 2in to 3in across, so the words meeting that band keep out of
     * 144..216pt and stand on both sides of it. */
    for (size_t written = 0; written < 2; ++written)
    {
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(written ? WRAP_PAGE("\\rectangle(x:2in,y:1in,width:1in,height:1in,"
                                            "fill:(r:200,g:180,b:150),wrap:bounds,wrap-side:both)",
                                            "")
                                : WRAP_PAGE("\\rectangle(x:2in,y:1in,width:1in,height:1in,"
                                            "fill:(r:200,g:180,b:150),wrap:bounds)",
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
    /* Footnotes beside a wrap: the text keeps to the interval as in wrap-bounds, and the note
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
    /* Objects at a column's top or bottom beside a wrap: a line an object moves meets no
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
    /* `wrap: outline`: an ellipse 2.5in to 4.5in across, 1in to 2.5in down, its text kept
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
    /* A group's wrap holds its frame's box and never reaches the frame's own text (LANGUAGE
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
                 "g:180,b:150),wrap:bounds,wrap-side:left)\n}\n",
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
    /* A use's own text takes no wrap from the use itself (LANGUAGE §12): its words stand in its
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
    /* A decoration on a paginate's later pages: its generated second page wraps around the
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
                          wrapped ? ",wrap:bounds,wrap-side:left" : "");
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
    /* A spread's own child across the spine (a spread's children are its artwork's) wraps
     * both its pages (LANGUAGE §12): the bar from 4in to 6in of the spread keeps the first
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
     * holding both never reaches its own frame (LANGUAGE §12). The frame 0.5in to 3.5in across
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
    /* A header and a footer stand where their page puts them, beside no wrap: their words, and the
     * text's below and above them, are as with no wrap at all, on a page and on a text's pages. */
    for (size_t row = 0; row < 4; ++row)
    {
        static const char *const margins[] = {"header:{Running head \\page-number}",
                                              "footer:{A foot \\page-number}"};
        bytes words[2] = {{0}, {0}};
        for (size_t wraps = 0; wraps < 2; ++wraps)
        {
            char source[1024];
            const char *const wrap = wraps ? ",wrap:bounds" : "";
            snprintf(source, sizeof(source),
                     "\\artwork(bars){\\rectangle(x:1.5in,y:0in,width:2in,height:0.4in,fill:(r:200,"
                     "g:180,b:150)%s)\n\\rectangle(x:1.5in,y:3.6in,width:2in,height:0.4in,fill:("
                     "r:200,g:180,b:150)%s)}\n%s(p,width:5in,height:4in,margin:0.5in,decorations:["
                     "bars],%s){%s}\n",
                     wrap, wrap, row < 2 ? "\\page" : "\\paginate", margins[row % 2],
                     row < 2 ? "\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in){Words.}"
                             : "Words.");
            char name[32];
            snprintf(name, sizeof(name), "wrap-margins-%zu-%zu", row, wraps);
            bytes pdf = {0};
            CHECK(output_of(source, name, ".pdf", "", &pdf));
            CHECK(pdftotext_read("-bbox", name, &words[wraps]));
            bytes_free(&pdf);
        }
        const unsigned char *x = find_in(words[0].data, words[0].length, "<word ");
        const unsigned char *y = find_in(words[1].data, words[1].length, "<word ");
        CHECK(x && y);
        const size_t length = words[0].length - (size_t)(x - words[0].data);
        CHECK(length == words[1].length - (size_t)(y - words[1].data) && !memcmp(x, y, length));
        CHECK(find_in(x, length, row % 2 ? "foot" : "head") && find_in(x, length, "Words."));
        bytes_free(&words[0]);
        bytes_free(&words[1]);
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
        /* An object in its line stands among its words, and a figure's caption and a table's
         * rows are text in its column: refused at the wrap, a group in its line, a figure in a
         * margin and a table. */
        "\\artwork(tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}\n"
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n}\n"
        "\\story(s,through:[a]){A \\group(width:1in,height:1in,wrap:bounds){"
        "\\tag} B.}\n",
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
        /* An object at a column's top moving lines into a wrap (3160), no keep moving a line. */
        "\\document(orphans:0,widows:0)\n" EDGE_STORY(
            "\\rectangle(x:2.5in,y:1.3in,width:2in,height:0.6in,wrap:bounds)", "", "top"),
        /* One at its foot moving the line after it up past an object that stands above that line.
         */
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n}\n"
        "\\story(s,through:[a]){\\rectangle(width:1in,height:1in,anchor:bottom)\n\n"
        "\\rectangle(width:1in,height:0.3in,anchor:above,wrap:jump)\n\nLast words.}\n",
        /* A wrap reaching into the footnotes at its column's foot: at the note's text. */
        "\\page(p,width:5in,height:4in){\n\\frame(a,x:0.5in,y:0.5in,width:4in,height:3in)\n"
        "\\rectangle(x:2.5in,y:3in,width:2in,height:0.4in,wrap:bounds)\n}\n"
        "\\story(s,through:[a]){Text\\footnote{A note.}.}\n",
    };
    static const char *const says[] = {"takes no geometry of its own",
                                       "wrap: outline follows",
                                       "wrap: outline follows",
                                       "go with wrap",
                                       "does not take this value",
                                       "wraps no text",
                                       "wraps no text",
                                       "wraps no text",
                                       "go with wrap",
                                       "a page tree body holds",
                                       "largest, left, right",
                                       "a list beside a wrap is not implemented",
                                       "moves that column's lines",
                                       "into or past a wrap",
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

/* Shaped frames (LANGUAGE §5): every word set inside an ellipse frame and a triangle, with its
 * inset; the frame's paint follows the shape, in an artwork as each use's inputs make it; what a
 * shaped frame does not take is refused with its sentence. */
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
    /* In a moved group: laid out in its frame's coordinates, its words inside the ellipse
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
    /* In an artwork: its use's instance laid out in the artwork's coordinates, its words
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
    /* Turned, scaled and nested: its draws and its outline's paint are the same frame's on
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
    /* A use's input in its artwork frame's shape, byte-equal to that shape written out. */
    {
        bytes a = {0}, b = {0};
        CHECK(output_of("\\artwork(seal,inputs:(w:2in)){\\frame(t,x:0in,y:0in,shape:\\ellipse("
                        "width:w,height:3in)){" SHAPED_TEXT "}}\n\\page(p,width:6in,height:5in){"
                        "\\seal(x:0in,y:0in,w:4in)}\n",
                        "shaped-input", ".pdf", "", &a));
        CHECK(output_of("\\artwork(seal){\\frame(t,x:0in,y:0in,shape:\\ellipse(width:4in,"
                        "height:3in)){" SHAPED_TEXT "}}\n\\page(p,width:6in,height:5in){"
                        "\\seal(x:0in,y:0in)}\n",
                        "shaped-written", ".pdf", "", &b));
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        bytes_free(&a);
        bytes_free(&b);
    }
    static const char *const refused[] = {
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,width:2in,shape:\\ellipse("
        "width:4in,height:3in)){Text.}\n}\n",
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,corner:2mm,shape:\\ellipse("
        "width:4in,height:3in)){Text.}\n}\n",
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:3in){Text.}\n}\n",
        "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:\\ellipse(width:4in,"
        "height:3in)){Text\\footnote{A note.}.}\n}\n",
    };
    static const char *const says[] = {"a shaped frame takes", "a shaped frame takes",
                                       "a shaped frame takes", "in a shaped frame"};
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

/* A frame's vertical-align (LANGUAGE §5): its composed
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

/* An artwork frame's vertical-align (LANGUAGE §5): its text, composed for each page, stands as it
 * does in a frame placed where the line then falls, so a footer's `area:` band holds its line at
 * the top and a header's at the bottom, a third of the margin from the text. */
static bool artwork_alignment(void)
{
#define BAND(head, foot, text) \
    "\\style(b,leading:12pt)\n\\artwork(band){\\frame(" head "){Head\\tab Page \\page-number}" \
    "\\frame(" foot "){Foot}}\n\\document(style:b,width:4in,height:4in,margin:(top:1in," \
    "bottom:0.75in,left:0.5in,right:0.5in),decorations:[band])\n\\paginate(a){" text "}\n"
#define TWO "One.\n\n\\break(page)\n\nTwo."
#define AT(y, height) "x:0.5in,y:" y ",width:3in,height:" height
    /* The bands are those boxes of the page, on each of its pages. */
    bytes area = {0}, placed = {0};
    CHECK(output_of(BAND("area:header,vertical-align:bottom", "area:footer", TWO),
                    "artwork-aligned-area", ".pdf", "", &area));
    CHECK(output_of(BAND(AT("0in", "2in/3,vertical-align:bottom"), AT("3.5in", "0.5in"), TWO),
                    "artwork-aligned-placed", ".pdf", "", &placed));
    const bool same = area.length == placed.length && !memcmp(area.data, placed.data, area.length);
    bytes_free(&area);
    bytes_free(&placed);
    CHECK(same);

    enum
    {
        GLYPHS = 64
    };

    static const char *const aligned[] = {
        BAND("area:header,vertical-align:top", "area:footer", "One."),
        BAND("area:header,vertical-align:center", "area:footer", "One."),
        BAND("area:header,vertical-align:bottom", "area:footer", "One.")};
    double xs[3][GLYPHS], ys[3][GLYPHS];
    size_t counts[3];
    for (size_t k = 0; k < 3; ++k)
    {
        char name[32];
        bytes svg = {0};
        snprintf(name, sizeof(name), "artwork-aligned-%zu", k);
        CHECK(output_of(aligned[k], name, ".svg", "", &svg));
        CHECK(use_places(&svg, xs[k], ys[k], GLYPHS, &counts[k]));
        bytes_free(&svg);
        CHECK(counts[k] == counts[0] && counts[k] > 12);
    }
    /* The header's glyphs alone move: to the foot of its band, 2/3in down, and half as far. */
    size_t moved = 0;
    for (size_t i = 0; i < counts[0]; ++i)
    {
        CHECK(xs[1][i] == xs[0][i] && xs[2][i] == xs[0][i]);
        if (ys[0][i] > 0.5)
        {
            CHECK(ys[1][i] == ys[0][i] && ys[2][i] == ys[0][i]);
            CHECK(ys[0][i] < 1.5 || (ys[0][i] > 3.6 && ys[0][i] < 3.7)); /* The footer's line. */
            continue;
        }
        ++moved;
        const double by = ys[2][i] - ys[0][i], half = ys[1][i] - ys[0][i];
        CHECK(ys[2][i] > 0.6 && ys[2][i] < 2.0 / 3 && by > 0.4 && by - 2 * half < 1e-6 &&
              2 * half - by < 1e-6);
    }
    CHECK(moved > 6 && moved < counts[0]);
#undef BAND
#undef TWO
#undef AT
    puts("PASS artwork frames: vertical-align and the header and footer bands place their lines");
    return true;
}

/* A line at a column's top drops its extra leading, so its box begins above the column (LANGUAGE
 * "Frame alignment"), where neither a shape nor an outline reaches it: a heading there stands, and
 * all after it, as in a plain frame, in a shape that is the frame's own rectangle and beside an
 * outline that lies below the text. Under an ellipse's narrow top it goes down to where it has
 * room, every word inside. */
static bool shaped_column_tops(void)
{
#define TOP_TEXT \
    "\\heading{The old harbour}\n\nLorem ipsum dolor sit amet, consectetur adipiscing elit, sed " \
    "do eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam."
    /* The heading's own leading: its default, and one many steps down a shape above the body's. */
    static const char *const headings[] = {"",
                                           "\\style(for:\\heading,font-size:16pt,leading:44pt)\n"};
    static const char *const frames[] = {
        "\\frame(a,x:1in,y:1in,width:4in,height:3in){" TOP_TEXT "}",
        "\\frame(a,x:1in,y:1in,shape:\\rectangle(width:4in,height:3in)){" TOP_TEXT "}",
        "\\frame(a,x:1in,y:1in,width:4in,height:3in){" TOP_TEXT "}\n"
        "\\ellipse(x:4.5in,y:3.5in,width:0.25in,height:0.25in,fill:black,wrap:outline)"};

    enum
    {
        GLYPHS = 512
    };

    static double x[GLYPHS], y[GLYPHS], plain_x[GLYPHS], plain_y[GLYPHS];
    for (size_t h = 0; h < 2; ++h)
    {
        char source[1024], name[32];
        size_t plain = 0;
        for (size_t f = 0; f < 3; ++f)
        {
            CHECK(snprintf(source, sizeof(source), "%s\\page(p,width:6in,height:5in){\n%s\n}\n",
                           headings[h], frames[f]) > 0);
            snprintf(name, sizeof(name), "column-top-%zu-%zu", h, f);
            bytes svg = {0};
            CHECK(output_of(source, name, ".svg", "", &svg));
            size_t count = 0;
            CHECK(use_places(&svg, x, y, GLYPHS, &count) && count > 100);
            bytes_free(&svg);
            if (!f)
            {
                plain = count;
                memcpy(plain_x, x, sizeof(x));
                memcpy(plain_y, y, sizeof(y));
            }
            CHECK(count == plain && !memcmp(x, plain_x, count * sizeof(double)) &&
                  !memcmp(y, plain_y, count * sizeof(double)));
        }
        CHECK(snprintf(source, sizeof(source),
                       "%s\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,shape:\\ellipse("
                       "width:4in,height:3in)){" TOP_TEXT "}\n}\n",
                       headings[h]) > 0);
        snprintf(name, sizeof(name), "column-top-ellipse-%zu", h);
        bytes pdf = {0}, boxes = {0};
        CHECK(output_of(source, name, ".pdf", "", &pdf));
        CHECK(pdftotext_read("-bbox", name, &boxes));
        /* Centre (3in, 2.5in), half-axes 2in and 1.5in, in points. */
        inside_ellipse e = {216, 180, 144, 108, 1, 0, 0};
        CHECK(each_word(&boxes, within_ellipse, &e));
        CHECK(e.words >= 27 && !e.outside);
        bytes_free(&pdf);
        bytes_free(&boxes);
    }
#undef TOP_TEXT
    puts("PASS column tops: a heading's extra leading above a shaped frame's column, or one beside "
         "an outline, meets nothing, and an ellipse's narrow top sends it down to its room");
    return true;
}

/* A frame's first-baseline (LANGUAGE §5): each column's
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

/* Text on a path in the outputs: around an ellipse, for each effect,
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

/* Text on a path in a group: laid out in its frame's coordinates,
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
    "\\story(s" y ",through:[" frame "]){\\block(align:" alignment "){" words "}}\n"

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

/* Each glyph's six-number matrix, in paint order, from the SVG's `<use … transform="matrix(…)"`. */
static size_t glyph_matrices(const unsigned char *data, size_t length, double (*m)[6],
                             size_t capacity)
{
    size_t n = 0;
    const unsigned char *at = data;
    for (;;)
    {
        const size_t left = length - (size_t)(at - data);
        const unsigned char *hit = find_in(at, left, "<use href=");
        if (!hit || n == capacity)
        {
            return n;
        }
        const unsigned char *matrix =
            find_in(hit, length - (size_t)(hit - data), "transform=\"matrix(");
        if (!matrix || sscanf((const char *)matrix + 18, "%lf %lf %lf %lf %lf %lf", &m[n][0],
                              &m[n][1], &m[n][2], &m[n][3], &m[n][4], &m[n][5]) != 6)
        {
            return 0;
        }
        ++n;
        at = hit + 6;
    }
}

/* A shown font as a reader takes it (OUTPUT "PDF fonts"): its resource number, its program's
 * units per em (a TrueType program's head; a CFF one's 1000) and its descendant's /W widths. */
enum
{
    SHOWN_FONTS = 64,
    SHOWN_CODES = 2048
};

typedef struct shown_font
{
    unsigned long resource;
    double upem, width[SHOWN_CODES];
} shown_font;

static bool shown_object(const bytes *pdf, unsigned long id, const char *key, unsigned long *out)
{
    const unsigned char *object;
    size_t length;
    CHECK(pdf_object(pdf, id, &object, &length));
    const unsigned char *at = find_in(object, length, key);
    CHECK(at);
    *out = strtoul((const char *)at + strlen(key), NULL, 10);
    return true;
}

static bool shown_font_read(const bytes *pdf, unsigned long resource, unsigned long id,
                            shown_font *f)
{
    f->resource = resource;
    for (size_t k = 0; k < SHOWN_CODES; ++k)
    {
        f->width[k] = -1;
    }
    unsigned long descendant = 0, descriptor = 0, program = 0;
    CHECK(shown_object(pdf, id, "/DescendantFonts [", &descendant));
    const unsigned char *object;
    size_t length;
    CHECK(pdf_object(pdf, descendant, &object, &length));
    /* /W [c [w1 w2 …] …]: consecutive codes from c. */
    const unsigned char *w = find_in(object, length, "/W [");
    CHECK(w);
    const char *at = (const char *)w + 4;
    while (*at != ']')
    {
        char *end = NULL;
        unsigned long code = strtoul(at, &end, 10);
        CHECK(end != at && end[0] == ' ' && end[1] == '[');
        at = end + 2;
        while (*at != ']')
        {
            const double width = strtod(at, &end);
            CHECK(end != at && code < SHOWN_CODES);
            f->width[code++] = width;
            at = end + (*end == ' ');
        }
        ++at;
    }
    CHECK(shown_object(pdf, descendant, "/FontDescriptor ", &descriptor));
    const bool cff = find_in(object, length, "/CIDFontType0 ") != NULL;
    CHECK(shown_object(pdf, descriptor, cff ? "/FontFile3 " : "/FontFile2 ", &program));
    f->upem = 1000;
    if (!cff)
    {
        const unsigned char *dictionary, *data;
        size_t dictionary_length, data_length;
        CHECK(pdf_object(pdf, program, &dictionary, &dictionary_length));
        CHECK(pdf_stream_after(pdf, dictionary, &data, &data_length));
        CHECK(data_length >= 12);
        const size_t tables = (size_t)data[4] << 8 | data[5];
        CHECK(data_length >= 12 + 16 * tables);
        f->upem = 0;
        for (size_t k = 0; k < tables; ++k)
        {
            const unsigned char *entry = data + 12 + 16 * k;
            const size_t offset = (size_t)entry[8] << 24 | (size_t)entry[9] << 16 |
                                  (size_t)entry[10] << 8 | entry[11];
            if (!memcmp(entry, "head", 4))
            {
                CHECK(offset + 20 <= data_length);
                f->upem = (double)((unsigned)data[offset + 18] << 8 | data[offset + 19]);
            }
        }
        CHECK(f->upem > 0);
    }
    return true;
}

/* Each glyph's matrix as a reader shows it, from design units to the page, in the stream's
 * order: the text matrix and its operators (Tf, Tz, Tm, Ts, TJ) interpreted with the shown fonts'
 * widths (ISO 32000-1 9.4.4), in the form the SVG writes, matrix(s·h·a, s·h·b, s·c, s·d, x, y). */
static size_t pdf_glyph_matrices(const bytes *pdf, const unsigned char *data, size_t length,
                                 double (*m)[6], size_t capacity)
{
    static shown_font fonts[SHOWN_FONTS];
    size_t font_count = 0;
    const unsigned char *resources = find_in(pdf->data, pdf->length, "/Font << ");
    if (resources)
    {
        const char *at = (const char *)resources + strlen("/Font << ");
        while (*at == '/' && font_count < SHOWN_FONTS)
        {
            char *end = NULL;
            const unsigned long resource = strtoul(at + 2, &end, 10);
            const unsigned long id = strtoul(end + 1, &end, 10);
            if (!shown_font_read(pdf, resource, id, &fonts[font_count++]))
            {
                return 0;
            }
            at = end + strlen(" 0 R ");
        }
    }
    const shown_font *font = NULL;
    unsigned long named = ULONG_MAX; /* The last name: a font resource's, for Tf. */
    double size = 0, scale = 100, rise = 0, x = 0, tm[6] = {1, 0, 0, 1, 0, 0}, operand[6];
    size_t operands = 0, n = 0;
    bool array = false;
    const char *at = (const char *)data, *end = (const char *)data + length;
    while (at < end)
    {
        if (*at == ' ' || *at == '\n')
        {
            ++at;
        }
        else if (*at == '(')
        {
            for (int depth = 0; at < end; ++at)
            {
                at += *at == '\\';
                depth += *at == '(' ? 1 : *at == ')' ? -1 : 0;
                if (!depth)
                {
                    break;
                }
            }
            ++at;
        }
        else if (*at == '<' && at + 1 < end && at[1] != '<' && !array)
        {
            while (at < end && *at != '>')
            {
                ++at;
            }
            ++at;
        }
        else if (*at == '<' && at + 1 < end && at[1] != '<')
        {
            /* Two-byte codes: each a glyph at the pen, which its width then moves. */
            for (++at; at + 4 <= end && *at != '>'; at += 4)
            {
                const unsigned code =
                    (unsigned)strtoul((char[5]){at[0], at[1], at[2], at[3], 0}, NULL, 16);
                if (!font || code >= SHOWN_CODES || font->width[code] < 0 || n == capacity)
                {
                    return n == capacity ? n : 0;
                }
                const double s = size / font->upem, h = scale / 100;
                m[n][0] = s * h * tm[0];
                m[n][1] = s * h * tm[1];
                m[n][2] = s * tm[2];
                m[n][3] = s * tm[3];
                m[n][4] = tm[4] + x * tm[0] + rise * tm[2];
                m[n][5] = tm[5] + x * tm[1] + rise * tm[3];
                ++n;
                x += font->width[code] / 1000 * size * h;
            }
            ++at;
        }
        else if (*at == '[' || *at == ']')
        {
            array = *at == '[';
            ++at;
        }
        else if ((*at >= '0' && *at <= '9') || *at == '-' || *at == '.')
        {
            char *after = NULL;
            const double value = strtod(at, &after);
            if (array)
            {
                x -= value / 1000 * size * scale / 100;
            }
            else if (operands < 6)
            {
                operand[operands++] = value;
            }
            at = after;
        }
        else
        {
            const char *word = at;
            while (at < end && *at != ' ' && *at != '\n')
            {
                ++at;
            }
            const size_t word_length = (size_t)(at - word);
            if (*word == '/')
            {
                named = word[1] == 'F' && word[2] >= '0' && word[2] <= '9'
                            ? strtoul(word + 2, NULL, 10)
                            : ULONG_MAX;
                continue;
            }
            if (word_length == 2 && !memcmp(word, "Tf", 2) && operands)
            {
                size = operand[operands - 1];
                font = NULL;
                for (size_t k = 0; k < font_count; ++k)
                {
                    font = fonts[k].resource == named ? &fonts[k] : font;
                }
            }
            else if (word_length == 2 && !memcmp(word, "Tz", 2) && operands)
            {
                scale = operand[operands - 1];
            }
            else if (word_length == 2 && !memcmp(word, "Ts", 2) && operands)
            {
                rise = operand[operands - 1];
            }
            else if (word_length == 2 && !memcmp(word, "Tm", 2) && operands == 6)
            {
                memcpy(tm, operand, sizeof(tm));
                x = 0;
                rise = 0;
            }
            else if (word_length == 2 && !memcmp(word, "BT", 2))
            {
                memcpy(tm, (double[6]){1, 0, 0, 1, 0, 0}, sizeof(tm));
                x = 0;
            }
            else if (word_length == 1 && *word == 'Q')
            {
                scale = 100; /* What the page set: the writer's text is inside q … Q. */
                rise = 0;
            }
            operands = 0;
        }
    }
    return n;
}

/* The character transforms (LANGUAGE §6) paint the same in the PDF and the SVG preview: a
 * slant shears a glyph about its baseline by tan(slant), a vertical scale stretches it up, a
 * horizontal scale narrows its outline and its advance alike, and a baseline shift raises it; only
 * the horizontal scale moves the glyphs after it. */
/* Variable fonts (LANGUAGE §6, "Fonts"): one declaration provides every weight (and width) its
 * axes cover; each instance draws its own outlines and advances, the PDF's glyph matrices as a
 * reader shows them equal the SVG's (to a millionth of an inch), and output is byte-reproducible.
 * Weights and widths outside the axes refuse precisely. */
static bool variable_font_evidence(void)
{
#define VARIABLE_PAGE \
    "\\page(p,width:4in,height:2in){\\frame(f,x:0.25in,y:0.25in,width:3.5in,height:1.5in)}\n"
#define SERIF_FACE "\\font(\"S\",file:\"resources/SourceSerifVariable-Roman.ttf\")\n"
    static const char weights[] = SERIF_FACE
        "\\style(b,font-family:\"S\")\n\\document(style:b)\n"
        "\\story(s,through:[f]){\\format(font-weight:250){OO}\\format(font-weight:850){OO}"
        "OO\\format(font-weight:400){OO}}\n" VARIABLE_PAGE;
    double m[2][8][6];
    bytes svg = {0}, pdf = {0}, again = {0};
    CHECK(output_of(weights, "variable", ".svg", "", &svg));
    CHECK(glyph_matrices(svg.data, svg.length, m[0], 8) == 8);
    /* Three instances, three outlines of O: 250, 850 and 400 (written or not, the same face). */
    CHECK(count(&svg, "<path id=\"g") == 3);
    CHECK(output_of(weights, "variable", ".pdf", "", &pdf));
    CHECK(output_of(weights, "variable", ".pdf", "", &again));
    CHECK(pdf.length == again.length && !memcmp(pdf.data, again.data, pdf.length));
    const unsigned char *stream;
    size_t stream_length;
    CHECK(pdf_page_stream(&pdf, 0, &stream, &stream_length));
    CHECK(pdf_glyph_matrices(&pdf, stream, stream_length, m[1], 8) == 8);
    for (size_t g = 0; g < 8; ++g)
    {
        for (size_t k = 0; k < 6; ++k)
        {
            CHECK(magnitude(m[0][g][k] - m[1][g][k]) < 1e-6);
        }
    }
    /* Each weight's advance is its own: heavier is wider, and the regular O's advance is the same
     * whether 400 is written or not. */
    const double light = m[0][1][4] - m[0][0][4], heavy = m[0][3][4] - m[0][2][4],
                 regular = m[0][5][4] - m[0][4][4], written = m[0][7][4] - m[0][6][4];
    CHECK(light > 0 && light < regular && regular < heavy && magnitude(written - regular) < 1e-9);
    bytes_free(&svg);
    bytes_free(&pdf);
    bytes_free(&again);

    /* Roboto's width axis (75% to 100%), from HarfBuzz's pinned fixtures: narrower advances. */
    char extra[1200];
    CHECK(snprintf(extra, sizeof(extra),
                   "--library-root '%s/dependencies/harfbuzz/test/subset/data/fonts'", root) > 0);
    static const char widths[] =
        "\\font(\"R\",file:\"Roboto-Variable.ttf\")\n\\style(b,font-family:\"R\")\n"
        "\\document(style:b)\n\\story(s,through:[f]){HH\\format(font-width:75%){HH}"
        "\\format(font-width:87.5%,font-weight:300){HH}}\n" VARIABLE_PAGE;
    CHECK(output_of(widths, "variable-width", ".svg", extra, &svg));
    CHECK(glyph_matrices(svg.data, svg.length, m[0], 8) == 6);
    CHECK(count(&svg, "<path id=\"g") == 3);
    const double normal = m[0][1][4] - m[0][0][4], condensed = m[0][3][4] - m[0][2][4],
                 between = m[0][5][4] - m[0][4][4];
    CHECK(condensed > 0 && condensed < between && between < normal);
    bytes_free(&svg);

    /* A CFF2 variable face (Adobe's prototype, wght 200 to 900): each weight its own outline, the
     * PDF's glyph matrices equal to the SVG's. */
    static const char cff2[] =
        "\\font(\"A\",file:\"AdobeVFPrototype.otf\")\n\\style(b,font-family:\"A\")\n"
        "\\document(style:b)\n\\story(s,through:[f]){\\format(font-weight:250){OO}"
        "\\format(font-weight:850){OO}OO}\n" VARIABLE_PAGE;
    CHECK(output_of(cff2, "variable-cff2", ".svg", extra, &svg));
    CHECK(glyph_matrices(svg.data, svg.length, m[0], 8) == 6);
    CHECK(count(&svg, "<path id=\"g") == 3);
    bytes_free(&svg);
    CHECK(output_of(cff2, "variable-cff2", ".pdf", extra, &pdf));
    CHECK(pdf_page_stream(&pdf, 0, &stream, &stream_length));
    CHECK(pdf_glyph_matrices(&pdf, stream, stream_length, m[1], 8) == 6);
    for (size_t g = 0; g < 6; ++g)
    {
        for (size_t k = 0; k < 6; ++k)
        {
            CHECK(magnitude(m[0][g][k] - m[1][g][k]) < 1e-6);
        }
    }
    bytes_free(&pdf);

    /* A weight no face covers is a problem at the text that asks for it; a declared weight outside
     * the axis and a colour font refuse at their \font, said precisely. */
    CHECK(compile_as(SERIF_FACE
                     "\\style(b,font-family:\"S\",font-weight:950)\n\\document(style:b)\n"
                     "\\story(s,through:[f]){x}\n" VARIABLE_PAGE,
                     "variable-missing", ".pdf", "") == 3);
    CHECK(compile_as(
              "\\font(\"S\",file:\"resources/SourceSerifVariable-Roman.ttf\",font-weight:150)\n"
              "\\style(b,font-family:\"S\")\n\\document(style:b)\n"
              "\\story(s,through:[f]){x}\n" VARIABLE_PAGE,
              "variable-axis", ".pdf", "") == 5);
    char path[1024];
    bytes err = {0};
    CHECK(snprintf(path, sizeof(path), "%s/variable-axis.err", work) > 0 && read_file(path, &err));
    CHECK(count(&err, "variable font's axis does not reach") == 1 && count(&err, ":1:") == 1);
    bytes_free(&err);
    /* A \font declares a weight from 100 to 900 (LANGUAGE "Fonts"), refused at the value. */
    static const char *const off_range[] = {"950", "99", "1000", "400.5"};
    for (size_t i = 0; i < 4; ++i)
    {
        char source[1024];
        CHECK(snprintf(
                  source, sizeof(source),
                  "\\font(\"S\",file:\"resources/SourceSerifVariable-Roman.ttf\",font-weight:%s)\n"
                  "\\style(b,font-family:\"S\")\n\\document(style:b)\n"
                  "\\story(s,through:[f]){x}\n" VARIABLE_PAGE,
                  off_range[i]) > 0);
        CHECK(compile_as(source, "variable-weight", ".pdf", "") != 0);
        CHECK(snprintf(path, sizeof(path), "%s/variable-weight.err", work) > 0 &&
              read_file(path, &err));
        CHECK(count(&err, "font-weight: is a whole number from 100 to 900") == 1 &&
              count(&err, ":1:70:") == 1);
        bytes_free(&err);
    }
    CHECK(
        compile_as("\\font(\"C\",file:\"BungeeColor-Regular.ttf\")\n\\style(b,font-family:\"C\")\n"
                   "\\document(style:b)\n\\story(s,through:[f]){x}\n" VARIABLE_PAGE,
                   "variable-colour", ".pdf", extra) == 3);
    CHECK(snprintf(path, sizeof(path), "%s/variable-colour.err", work) > 0 &&
          read_file(path, &err));
    CHECK(count(&err, "colour or bitmap glyphs") == 1);
    bytes_free(&err);
    /* A face declaring a weight exactly wins over a variable face's range: the static Source Serif
     * 4 at 600 draws that weight, the variable face every other. */
    double exact[2][4][6];
    for (size_t i = 0; i < 2; ++i)
    {
        char source[1024];
        CHECK(snprintf(source, sizeof(source),
                       "%s%s\\style(b,font-family:\"S\")\n\\document(style:b)\n"
                       "\\story(s,through:[f]){\\format(font-weight:600){OO}"
                       "\\format(font-weight:610){OO}}\n" VARIABLE_PAGE,
                       SERIF_FACE,
                       i ? "\\font(\"S\",file:\"mixed-publication/fonts/SourceSerif4-Regular.ttf\","
                           "font-weight:600)\n"
                         : "") > 0);
        CHECK(output_of(source, "variable-exact", ".svg", "", &svg));
        CHECK(glyph_matrices(svg.data, svg.length, exact[i], 4) == 4);
        bytes_free(&svg);
    }
    /* To the rounding of a run's start in its line. */
    CHECK(magnitude((exact[0][1][4] - exact[0][0][4]) - (exact[1][1][4] - exact[1][0][4])) > 1e-5);
    CHECK(magnitude((exact[0][3][4] - exact[0][2][4]) - (exact[1][3][4] - exact[1][2][4])) < 1e-6);
#undef SERIF_FACE
#undef VARIABLE_PAGE
    puts("PASS variable fonts: each instance's outlines and advances, PDF equal to SVG, "
         "reproducible; widths narrower; CFF2 instances; out of range, axis, \\font weight and "
         "colour refused");
    return true;
}

/* \emph's default style is `italic: toggle` (LANGUAGE §6): under a `for:` style's italic, a
 * named style's and a \format's it is upright, over upright text italic, and nested it flips back.
 * Each drawn glyph's face, in order: Tinos regular 1, bold 2, italic 3, bold italic 4. */
static bool emphasis_toggle_evidence(void)
{
    static const char source[] =
        "\\style(it, italic: true)\n\\style(for: \\heading, italic: true)\n"
        "\\paginate(text){\n\\heading(level: 1){A \\emph{B}}\n\n"
        "\\block(it){C \\emph{D \\emph{E}}}\n\nF \\emph{G} \\format(italic: true){H "
        "\\emph{I}}\n}\n";
    bytes svg = {0};
    CHECK(output_of(source, "emphasis", ".svg", "", &svg));
    char faces[32];
    size_t n = 0;
    for (const unsigned char *at = svg.data;
         (at = find_in(at, svg.length - (size_t)(at - svg.data), "data-draw=\"3 ")) != NULL &&
         n + 1 < sizeof(faces);
         ++at)
    {
        /* The third field, after the line's. */
        const unsigned char *field = at + strlen("data-draw=\"3 ");
        while (*field != ' ')
            ++field;
        faces[n++] = (char)field[1];
    }
    faces[n] = 0;
    bytes_free(&svg);
    /* A_B | C_D_E | F_G_H_I, spaces taking their text's face. */
    if (strcmp(faces, "442331131131331"))
    {
        fprintf(stderr, "emphasis faces %s\n", faces);
        return false;
    }
    puts(
        "PASS emphasis: \\emph upright under for:, named and \\format italic, italic over upright, "
        "nested flipping back");
    return true;
}

static bool transform_evidence(void)
{
#define TRANSFORM_PAGE \
    "\\page(p,width:3in,height:2in){\\frame(f,x:0.25in,y:0.25in,width:2.5in,height:1in)}\n"
    static const char plain[] = "\\story(s,through:[f]){ABCDDEF}\n" TRANSFORM_PAGE;
    static const char transformed[] =
        "\\story(s,through:[f]){A\\format(slant:12deg){B}\\format(vertical-scale:150%){C}"
        "\\format(horizontal-scale:50%){DD}E\\format(baseline-shift:3pt){F}}\n" TRANSFORM_PAGE;
    double m[3][8][6];
    for (size_t i = 0; i < 2; ++i)
    {
        bytes svg = {0};
        CHECK(output_of(i ? transformed : plain, "transforms", ".svg", "", &svg));
        CHECK(glyph_matrices(svg.data, svg.length, m[i], 8) == 7);
        bytes_free(&svg);
    }
    bytes pdf = {0};
    CHECK(output_of(transformed, "transforms", ".pdf", "", &pdf));
    const unsigned char *stream;
    size_t stream_length;
    CHECK(pdf_page_stream(&pdf, 0, &stream, &stream_length));
    CHECK(pdf_glyph_matrices(&pdf, stream, stream_length, m[2], 8) == 7);
    bytes_free(&pdf);
    for (size_t g = 0; g < 7; ++g)
    {
        for (size_t k = 0; k < 6; ++k)
        {
            if (magnitude(m[1][g][k] - m[2][g][k]) > 1e-6)
            {
                fprintf(stderr, "transform glyph %zu: SVG %.9f, PDF %.9f\n", g, m[1][g][k],
                        m[2][g][k]);
                return false;
            }
        }
    }
    const double scale = m[0][0][0];
    CHECK(scale > 0 && m[0][0][3] == -scale);
    /* A, B and C stand where they would plain, and so does the first D (to the rounding of a
     * run's start: the transforms split shaping runs). */
    for (size_t g = 0; g < 4; ++g)
    {
        CHECK(magnitude(m[1][g][4] - m[0][g][4]) < 1e-8 && m[1][g][5] == m[0][g][5]);
    }
    /* B leans forward by tan(12deg); C is half as tall again; the Ds are half as wide. */
    CHECK(magnitude(m[1][1][2] / scale - 0.2125565617) < 1e-4 && m[1][1][0] == scale &&
          m[1][1][3] == -scale);
    CHECK(magnitude(m[1][2][3] / scale + 1.5) < 1e-4 && m[1][2][0] == scale && m[1][2][2] == 0);
    CHECK(magnitude(m[1][3][0] / scale - 0.5) < 1e-4 && m[1][4][0] == m[1][3][0]);
    /* The scaled D's advance is half the plain one's, to its design units' rounding. */
    const double was = m[0][4][4] - m[0][3][4], now = m[1][4][4] - m[1][3][4];
    CHECK(magnitude(2 * now - was) < 1e-4);
    /* E follows two half-width Ds; F is 3pt (1/24in) above the line's baseline. */
    CHECK(magnitude((m[0][5][4] - m[1][5][4]) - was) < 2e-4);
    CHECK(m[1][5][5] == m[0][5][5] && magnitude(m[0][6][5] - m[1][6][5] - 1.0 / 24) < 1e-6);
    /* On a path, a slant leans each turned glyph along its own block axis: its turn times the
     * lean, so the second column gains tan(slant) times the first, and nothing moves. */
#define PATH_TEXT \
    "\\page(p,width:6in,height:5in){\n\\frame(a,x:1in,y:1in,along:\\ellipse(width:4in," \
    "height:3in)){%sRound the harbour the tide comes in%s}\n}\n"
    static double turned[2][64][6];
    size_t counts[2];
    for (size_t i = 0; i < 2; ++i)
    {
        char source[512];
        CHECK(snprintf(source, sizeof(source), PATH_TEXT, i ? "\\format(slant:12deg){" : "",
                       i ? "}" : "") > 0);
        bytes svg = {0};
        CHECK(output_of(source, "transforms-path", ".svg", "", &svg));
        counts[i] = glyph_matrices(svg.data, svg.length, turned[i], 64);
        bytes_free(&svg);
        if (i)
        {
            bytes path_pdf = {0};
            CHECK(output_of(source, "transforms-path", ".pdf", "", &path_pdf));
            CHECK(pdf_page_stream(&path_pdf, 0, &stream, &stream_length));
            static double painted[64][6];
            CHECK(pdf_glyph_matrices(&path_pdf, stream, stream_length, painted, 64) == counts[1]);
            for (size_t g = 0; g < counts[1]; ++g)
            {
                for (size_t k = 0; k < 6; ++k)
                {
                    CHECK(magnitude(painted[g][k] - turned[1][g][k]) < 1e-6);
                }
            }
            bytes_free(&path_pdf);
        }
    }
#undef PATH_TEXT
    CHECK(counts[0] > 20 && counts[0] == counts[1]);
    const double tangent = 0.2125565617;
    size_t rotated = 0;
    for (size_t g = 0; g < counts[0]; ++g)
    {
        const double *upright = turned[0][g], *leaned = turned[1][g];
        rotated += magnitude(upright[1]) > 1e-9;
        CHECK(magnitude(leaned[0] - upright[0]) < 1e-9 && magnitude(leaned[1] - upright[1]) < 1e-9);
        CHECK(magnitude(leaned[4] - upright[4]) < 1e-6 && magnitude(leaned[5] - upright[5]) < 1e-6);
        CHECK(magnitude(leaned[2] - (upright[2] + tangent * upright[0])) < 1e-8 &&
              magnitude(leaned[3] - (upright[3] + tangent * upright[1])) < 1e-8);
    }
    CHECK(rotated > 10);
    puts("PASS character transforms: PDF equals the preview, sheared, stretched, narrowed and "
         "raised glyphs, only a horizontal scale moves what follows");
#undef TRANSFORM_PAGE
    return true;
}

/* Fixed letter spacing (LANGUAGE §6): each glyph moves by the spacing of the letters before it,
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
        "\\style(tabbed,tab-stops:[1in,(at:2in,align:end)])\n"
        "\\story(s,through:[f]){\\block(tabbed){\\format(tracking:0.2em){Name}\\tab "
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
