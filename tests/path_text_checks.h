#ifndef LITRYN_PATH_TEXT_CHECKS_H
#define LITRYN_PATH_TEXT_CHECKS_H

/* Text on a path, read in PDF output. Included by test_pdf_reading.h after what it reads the
 * output with. */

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

#endif
