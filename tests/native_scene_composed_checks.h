/* Composed paint: blends, overprint, strokes and gradients, bent rules and boxes, the pages of a
 * document. */
#ifndef LITRYN_NATIVE_SCENE_COMPOSED_CHECKS_H
#define LITRYN_NATIVE_SCENE_COMPOSED_CHECKS_H

/* The first `needle` in `bytes` (which may hold NULs), or NULL. */
static const char *scene_find(const litryn_vector *bytes, const char *needle)
{
    const size_t length = strlen(needle);
    for (size_t i = 0; i + length <= bytes->length; ++i)
    {
        if (!memcmp((const char *)bytes->data + i, needle, length))
        {
            return (const char *)bytes->data + i;
        }
    }
    return NULL;
}

/* A graph allocator that overwrites what it frees, so nothing can go on reading it unnoticed. */
static void *scribble_allocate(void *user, size_t size, size_t alignment)
{
    (void)user;
    void *memory = NULL;
    return litryn_allocate(litryn_allocator_system(), size, alignment, &memory) == LITRYN_OK
               ? memory
               : NULL;
}

static void scribble_release(void *user, void *memory, size_t size, size_t alignment)
{
    (void)user;
    if (memory)
    {
        memset(memory, 0xcd, size);
        litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
    }
}

/* Paint needs no graph once the scene exists: clips and painted shapes are the scene's own. */
static bool composed_paint_outlives_graph(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD "\\let(lens:\\ellipse(width:2in,height:2in))\n"
                                               "\\story(s,through:[f]){Words behind a lens.}\n"
                                               "\\page(p,width:6in,height:9in){\n"
                                               "  \\group(clip:lens,opacity:50%){\n"
                                               "    \\frame(f,x:0in,y:0in,width:2in,height:2in)\n"
                                               "    \\lens(x:1in,y:1in,fill:(r:1,g:2,b:3))\n"
                                               "  }\n"
                                               "}\n";
    composed c = {0};
    const litryn_allocator scribbling = {NULL, scribble_allocate, scribble_release};
    CHECK(composed_create(&c, source, fonts, scribbling));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector before[2], after[2];
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &before[0], &work) ==
          LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &before[1], &work) ==
          LITRYN_OK);
    litryn_publishing_report_destroy(&c.graph);
    c.graph.result = NULL;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &after[0], &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &after[1], &work) == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(before[i].length == after[i].length &&
              !memcmp(before[i].data, after[i].data, before[i].length));
        litryn_vector_destroy(&before[i]);
        litryn_vector_destroy(&after[i]);
    }
    composed_destroy(&c);
    puts("PASS a scene's paint holds its own geometry: bytes equal after the graph is gone");
    return true;
}

/* A group's blend (LANGUAGE §5) composites it last: SVG says mix-blend-mode, PDF a transparency
 * group drawn through a graphics state with /BM, on a page that is an RGB transparency group with
 * the white paper SVG paints. SVG isolates a clipped group, so PDF makes the nearest clipped scope
 * a transparency group too, unless an opacity, mask or blend between them already is one; normal
 * blends nothing. */
static bool composed_blend(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\let(lens:\\ellipse(width:2in,height:2in))\n"
        "\\story(s,through:[f]){Blended words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
        "  \\group(blend:multiply){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
        "  \\group(blend:normal){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
        "  \\group(clip:lens){\\group(blend:screen){\\lens(x:0in,y:0in,fill:black)}}\n"
        "  \\group(clip:lens,opacity:50%){\\group(blend:darken){\\lens(x:0in,y:0in,fill:black)}}\n"
        "  \\group(clip:lens){\\group(x:1in){\\group(blend:color-dodge){\n"
        "    \\lens(x:0in,y:0in,fill:black)}}}\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&svg, " style=\"mix-blend-mode:") == 4 &&
          scene_occurrences(&svg, "mix-blend-mode:multiply\"") == 1 &&
          scene_occurrences(&svg, "mix-blend-mode:color-dodge\"") == 1 &&
          !scene_occurrences(&svg, "mix-blend-mode:normal"));
    /* Four blends; the first clipped group isolates, the third too through a translation; the
     * opacity's group already is one. */
    CHECK(scene_occurrences(&pdf, "/BM /") == 4 && scene_occurrences(&pdf, "/BM /Multiply") == 1 &&
          scene_occurrences(&pdf, "/BM /ColorDodge") == 1 &&
          scene_occurrences(&pdf, "/BM /Darken") == 1);
    CHECK(scene_occurrences(&pdf, "<< /Type /ExtGState /ca ") == 7);
    CHECK(scene_occurrences(&pdf, " /Group << /S /Transparency /CS /DeviceRGB >>") == 1 &&
          scene_occurrences(&pdf, "1 1 1 rg 0 0 6") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* With no blend nothing changes: no page group, no paper. */
    static const char plain[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(clip:bounds,width:1in,height:1in){\n"
                      "    \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)}\n"
                      "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, plain, fonts, litryn_allocator_system()));
    CHECK(scene_pdf(litryn_native_publication_scene(c.publication), litryn_allocator_system(),
                    svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(!scene_occurrences(&pdf, "/Transparency /CS /DeviceRGB >> /Resources 3") &&
          !scene_occurrences(&pdf, " /Group << /S /Transparency /CS /DeviceRGB >>") &&
          !scene_occurrences(&pdf, "<< /Type /ExtGState /ca ") &&
          !scene_occurrences(&pdf, "1 1 1 rg 0 0 "));
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a group's blend: mix-blend-mode in SVG, /BM in PDF on an RGB page with paper, "
         "a clipped group isolating as SVG's does");
    return true;
}

/* Text `overprint` (LANGUAGE §5): `fill` puts any colour's glyphs under /ov, a nested colour
 * keeping it; `none` knocks out even the built-in black, which uncoloured text then names
 * (#000000, K100); `both` overprints; text lines knock out whatever their text does. Unset, the
 * built-in black overprints as before. The standalone SVG marks an explicit overprint alone. */
static bool composed_text_overprint(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\style(over,color:(c:0%,m:100%,y:0%,k:0%),overprint:fill)\n"
                      "\\style(knock,overprint:none)\n"
                      "\\story(s,through:[f]){Black\n\n\\block(over){Mag "
                      "\\format(color:(c:100%,m:0%,y:0%,k:0%)){Cy}}\n\n"
                      "\\block(knock){Kn \\format(overprint:both){Bo}}\n\n"
                      "\\format(underline:true,overprint:fill){Un}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:1in,y:1in,width:4in,height:4in)\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Lines `Black`, `Mag Cy`, `Kn Bo` and `Un`: each but the third shows in an overprinting
     * state from its start, the third from `Bo`; `Kn `'s glyphs name K100 and knock out. */
    CHECK(scene_occurrences(&pdf, "q\n/ov gs\nBT\n") == 4 &&
          scene_occurrences(&pdf, "q\n/ov gs\nBT\n0 1 0 0 k\n") == 1 &&
          scene_occurrences(&pdf, "]TJ\n1 0 0 0 k\n[") == 1 &&
          scene_occurrences(&pdf, "q\nBT\n0 0 0 1 k\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\nBT\n0 0 0 1 k\n") == 2);
    /* The underline knocks out: drawn after the line's state closes. */
    CHECK(scene_occurrences(&pdf, "ET\nQ\nEMC\n/Artifact BMC\nq\n0 0 0 1 k\n") == 1);
    /* Marked: `Mag Cy` and `Bo` and `Un`; K100 by name and knocked out: `Kn ` and the underline. */
    CHECK(scene_occurrences(&svg, " data-overprint=\"1\"") == 10 &&
          scene_occurrences(&svg, "fill=\"#000000\" data-ink=\"cmyk 0 0 0 1 black\"/>") == 4);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS text overprint: fill and both overprint any colour, none knocks out the built-in "
         "black, text lines knock out");
    return true;
}

/* What follows the `n`th `key` in `bytes` up to `stop`, as written: geometry to compare. */
static bool scene_text_after(const litryn_vector *bytes, const char *key, size_t n,
                             const char *stop, char *out, size_t size)
{
    const char *at = bytes->data, *end = at + bytes->length;
    const size_t k = strlen(key), m = strlen(stop);
    for (size_t seen = 0; at + k <= end; ++at)
    {
        if (memcmp(at, key, k) || seen++ != n)
        {
            continue;
        }
        for (const char *close = at + k; close + m <= end; ++close)
        {
            if (!memcmp(close, stop, m))
            {
                const size_t length = (size_t)(close - (at + k));
                if (length >= size)
                {
                    return false;
                }
                memcpy(out, at + k, length);
                out[length] = 0;
                return true;
            }
        }
        return false;
    }
    return false;
}

/* The numbers of an SVG path's data, `d`, in order, at most `capacity`; false past it. */
static bool scene_path_numbers(const char *d, double *out, size_t capacity, size_t *count)
{
    *count = 0;
    for (const char *at = d; *at;)
    {
        if (strchr("MLQCZ ", *at))
        {
            ++at;
            continue;
        }
        char *end = NULL;
        const double v = strtod(at, &end);
        if (end == at || *count == capacity)
        {
            return false;
        }
        out[(*count)++] = v;
        at = end;
    }
    return true;
}

/* An underline or overline cut round the letters shows no dot (OUTPUT "Strike rules"): what a gap
 * leaves is 0.15 em long with its pen, between two of them and at the line's own ends, also where
 * the line goes on in another face or colour on the way. A short line no letter meets stays. */
static bool composed_line_dots(litryn_font_opentype *fonts)
{
    static const struct
    {
        const char *text;
        double pen;   /* In points, as every length here. */
        size_t parts; /* Drawn: one to a part, and another where its face or colour changes. */
    } cases[] = {
        {"\\format(underline:(width:1.2pt)){Jolly, jumping, jagged}", 0, 5},
        {"\\format(text-stroke:(width:0.6pt),underline:true){Jolly, jumping, jagged}", 0.6, 5},
        {"\\format(underline:true){Jolly, jumping, jagged}", 0, 7},
        /* The line goes on in another face or colour, between the letters or under one. */
        {"\\format(underline:(width:0.2pt)){aq\\strong{pa}}", 0, 2},
        {"\\format(underline:(width:0.2pt)){aq\\format(color:(r:180,g:80,b:40)){pa}}", 0, 2},
        {"\\format(underline:(width:1.2pt)){aypp\\strong{y}ya}", 0, 3},
        {"\\format(underline:(width:1.2pt)){ayp\\format(color:(r:180,g:80,b:40)){py}ya}", 0, 3},
        {"\\format(underline:(width:1.2pt)){a ga ga\\strong{a ga}}", 0, 5},
        /* At the line's own start and end. */
        {"\\format(underline:(width:1.2pt)){pa}", 0, 1},
        {"\\format(underline:(width:1.2pt)){aj}", 0, 1},
        {"\\format(underline:(width:1.2pt)){(p)}", 0, 0},
        {"a\\format(underline:(width:1.2pt)){j}a", 0, 0},
        {"\\format(underline:(width:1.2pt)){\\strong{(}p\\format(color:(r:180,g:80,b:40)){)}}", 0,
         0},
        {"a\\format(underline:(width:1.2pt)){\xe2\x80\x8a}a", 0, 1},
        {"\\format(overline:(width:1.2pt,offset:-0.6em)){Filly hill bill}", 0, 4},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        char source[1024];
        CHECK((size_t)snprintf(source, sizeof(source),
                               COMPOSED_HEAD "\\story(s,through:[f]){%s}\n"
                                             "\\page(p,width:6in,height:9in){\n"
                                             "  \\frame(f,x:1in,y:1in,width:4in,height:4in)\n"
                                             "}\n",
                               cases[k].text) < sizeof(source));
        composed c = {0};
        CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
        litryn_vector svg;
        litryn_text_svg_work work;
        CHECK(scene_svg(litryn_native_publication_scene(c.publication), litryn_allocator_system(),
                        svg_limits(), &svg, &work) == LITRYN_OK);
        CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
        size_t parts = 0;
        double left = 0, right = 0; /* Of what has been read without a gap, in points. */
        for (const char *at = svg.data; (at = strstr(at, "data-rule=\"1 0 ")) != NULL; ++at)
        {
            long long box[4];
            CHECK(sscanf(at, "data-rule=\"1 0 %*d %lld %lld %lld %lld\"", &box[0], &box[1], &box[2],
                         &box[3]) == 4);
            const double from = (double)box[0] / 4294967296.0 * 72,
                         to = (double)box[2] / 4294967296.0 * 72;
            CHECK(from >= right - 1e-6 && to > from);
            if (!parts || from > right + 1e-6)
            {
                CHECK(!parts || right - left + cases[k].pen >= 0.15 * 12 - 1e-6);
                left = from;
            }
            right = to;
            ++parts;
        }
        CHECK(parts < 2 || right - left + cases[k].pen >= 0.15 * 12 - 1e-6);
        CHECK(parts == cases[k].parts);
        litryn_vector_destroy(&svg);
        composed_destroy(&c);
    }
    return true;
}

/* `text-stroke` (LANGUAGE §5): each stroked glyph's outline stroked over its fill, in PDF by
 * render mode 2 and in SVG after its use, in page coordinates, so the pen is the page-space width
 * whatever the glyph's horizontal scale: the oracle beside each SVG stroke is the glyph's own
 * outline (its definition) through its use's matrix, point for point. A paint left out is the
 * text's colour, a part merges with the stroke it overrides, `none` removes it, a space strokes
 * nothing; `overprint: stroke` overprints the stroke alone (the fill then knocks out, K100 by
 * name). */
static bool composed_text_stroke(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\let(rust:(r:180,g:80,b:40))\n"
                      "\\style(edge,text-stroke:(paint:rust,width:1pt,join:round))\n"
                      "\\story(s,through:[f]){Ab \\format(edge){Cd \\format(text-stroke:none){E} "
                      "\\format(color:(c:0%,m:100%,y:0%,k:0%),text-stroke:(width:2pt)){F}} "
                      "\\format(text-stroke:black,overprint:stroke){G} "
                      "\\format(text-stroke:(width:0.5pt)){H}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:1in,y:1in,width:4in,height:4in)\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* C and d in rust, F in rust 2pt wide (its join merged), G in black, H in the text's black:
     * a stroking text object each. */
    CHECK(scene_occurrences(&pdf, "\n2 Tr\n") == 4 &&
          scene_occurrences(&pdf, ".013888889 w 1 j 4 M\n2 Tr\n") == 1 &&
          scene_occurrences(&pdf, ".027777778 w 1 j 4 M\n2 Tr\n") == 1 &&
          scene_occurrences(&pdf, ".013888889 w 0 j 4 M\n2 Tr\n") == 1 &&
          scene_occurrences(&pdf, ".006944444 w 0 j 4 M\n2 Tr\n") == 1 &&
          scene_occurrences(&pdf, "\n.705882353 .31372549 .156862745 RG\n") == 2 &&
          scene_occurrences(&pdf, "\n0 0 0 1 K\n") == 2);
    /* G's stroke overprints, its fill (no colour, overprint: stroke) knocks out in K100 by name;
     * H's stroke knocks out, its fill in the built-in black overprints. */
    CHECK(scene_occurrences(&pdf, "q\n/ovs gs\nBT\n0 0 0 1 k\n0 0 0 1 K\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ovf gs\nBT\n0 0 0 1 K\n") == 1);
    /* Page coordinates: the first stroked glyph stands inside the frame, in inches. */
    char text[64];
    CHECK(scene_text_after(&pdf, "2 Tr\n/F0 .166666667 Tf\n1 0 0 -1 ", 0, " ", text, sizeof(text)));
    const double first = strtod(text, NULL);
    CHECK(first > 1 && first < 5);
    CHECK(scene_occurrences(&svg, "<path data-text-stroke=\"\" d=\"") == 5 &&
          scene_occurrences(&svg, "stroke=\"#b45028\" stroke-width=\"0.013888889\" "
                                  "stroke-linejoin=\"round\" pointer-events") == 2 &&
          scene_occurrences(&svg, "stroke=\"#000000\" stroke-width=\"0.013888889\" "
                                  "data-ink=\"cmyk 0 0 0 1 black\" data-overprint=\"1\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);

    /* Under a horizontal scale (glyph scaling in a justified line) the outline is the glyph's
     * through its matrix and the pen the same page-space width. */
    static const char scaled[] = COMPOSED_HEAD
        "\\style(tight,align:justify,word-spacing:(min:100%,max:100%),"
        "glyph-scaling:(min:98%,max:102%),text-stroke:(width:0.5pt))\n"
        "\\story(s,through:[f]){\\block(tight){Wide words make a line whose glyphs stretch "
        "to its measure; wide words make a line whose glyphs stretch again. End}}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:1in,y:1in,width:2.2in,height:4in)\n"
        "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, scaled, fonts, litryn_allocator_system()));
    CHECK(scene_svg(litryn_native_publication_scene(c.publication), litryn_allocator_system(),
                    svg_limits(), &svg, &work) == LITRYN_OK);
    const char *at = svg.data, *end = at + svg.length;
    size_t checked = 0, uneven = 0;
    static double outline[4096], stroke[4096];
    for (;;)
    {
        const char *use = NULL;
        for (const char *k = at; k + 10 <= end; ++k)
        {
            if (!memcmp(k, "<use href=", 10))
            {
                use = k;
                break;
            }
        }
        if (!use)
        {
            break;
        }
        const char *close = memchr(use, '>', (size_t)(end - use));
        CHECK(close);
        at = close + 1;
        if ((size_t)(end - at) < 30 || memcmp(at, "<path data-text-stroke=\"\" d=\"", 29))
        {
            continue; /* A space: nothing stroked. */
        }
        /* Its glyph's definition and matrix. */
        char id[64] = "<path id=\"";
        const char *name = use + 12; /* After `<use href="#`. */
        const char *quote = memchr(name, '"', (size_t)(close - name));
        CHECK(quote && (size_t)(quote - name) < 40);
        memcpy(id + 10, name, (size_t)(quote - name));
        memcpy(id + 10 + (quote - name), "\" d=\"", 6);
        const char *def = strstr(svg.data, id);
        CHECK(def);
        const char *matrix = strstr(use, "transform=\"matrix(");
        CHECK(matrix && matrix < close);
        double m[6];
        CHECK(sscanf(matrix + 18, "%lf %lf %lf %lf %lf %lf", &m[0], &m[1], &m[2], &m[3], &m[4],
                     &m[5]) == 6);
        static char data[65536];
        size_t n_outline = 0, n_stroke = 0;
        {
            const char *from = def + strlen(id);
            const char *to = strchr(from, '"');
            CHECK(to && (size_t)(to - from) < sizeof(data));
            memcpy(data, from, (size_t)(to - from));
            data[to - from] = 0;
            CHECK(scene_path_numbers(data, outline, 4096, &n_outline));
        }
        {
            const char *from = at + 29;
            const char *to = memchr(from, '"', (size_t)(end - from));
            CHECK(to && (size_t)(to - from) < sizeof(data));
            memcpy(data, from, (size_t)(to - from));
            data[to - from] = 0;
            CHECK(scene_path_numbers(data, stroke, 4096, &n_stroke));
            CHECK(!memcmp(to, "\" fill=\"none\" stroke=\"#000000\" stroke-width=\"0.006944444\"",
                          57));
        }
        CHECK(n_outline == n_stroke && n_outline % 2 == 0 && n_outline);
        for (size_t i = 0; i < n_outline; i += 2)
        {
            const double x = m[0] * outline[i] + m[2] * outline[i + 1] + m[4];
            const double y = m[1] * outline[i] + m[3] * outline[i + 1] + m[5];
            /* Each written number is within half a nanounit: the matrix's error times the
             * outline's coordinates, the outline's times the scale, and the stroke's own. */
            const double bound = 1e-9 * (2 + fabs(outline[i]) + fabs(outline[i + 1]));
            CHECK(fabs(x - stroke[i]) < bound && fabs(y - stroke[i + 1]) < bound);
        }
        uneven += fabs(fabs(m[0]) - fabs(m[3])) > 1e-9;
        ++checked;
    }
    CHECK(checked > 40 && uneven > 0);
    litryn_vector_destroy(&svg);
    composed_destroy(&c);
    puts("PASS text-stroke: page-space pens over the fill, merged parts, none, overprint: stroke, "
         "and each outline the glyph's through its matrix under a horizontal scale");
    return true;
}

/* Gradient text (LANGUAGE §12 "a gradient spans its object's bounding box"; the text's object is
 * the frame it stands in): a line's glyphs clip (render mode 7) a shading that spans its frame's
 * box exactly as that frame's own gradient fill does, upright and in a rotated group; a space
 * paints nothing. SVG writes the glyph's place unfilled, then its outline filled
 * with its page's definition; the editor's run names a table of each frame's shade. */
static bool composed_text_gradient(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)],angle:60deg))\n"
        "\\style(glow,color:dusk)\n"
        "\\story(s,through:[f,g]){\\format(glow){Sunset over the harbour, slow and long, the "
        "water turning from rust to violet while the last boats come in. Sunset over the "
        "harbour, slow and long, the water turning from rust to violet while the last boats "
        "come in. Sunset over the harbour, slow and long.} Plain words end it.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:1in,y:1in,width:2in,height:0.75in,fill:dusk)\n"
        "  \\group(x:1in,y:4in,rotation:20deg){\\frame(g,x:0in,y:0in,width:2.5in,height:2in,"
        "fill:dusk)}\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf, runs;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    litryn_text_svg_limits editor = svg_limits();
    editor.glyph_runs = true;
    CHECK(scene_svg(scene, litryn_allocator_system(), editor, &runs, &work) == LITRYN_OK);
    /* Two frame fills and two text shades: each text shade's span is its frame's fill's. */
    char coords[4][160];
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(scene_text_after(&pdf, "/Coords [", k, "]", coords[k], sizeof(coords[k])));
    }
    CHECK(!scene_text_after(&pdf, "/Coords [", 4, "]", coords[0], sizeof(coords[0])));
    for (size_t k = 0; k < 4; ++k)
    {
        size_t equal = 0;
        for (size_t j = 0; j < 4; ++j)
        {
            equal += !strcmp(coords[k], coords[j]);
        }
        CHECK(equal == 2);
    }
    CHECK(strcmp(coords[0], coords[1]) || strcmp(coords[0], coords[2]));
    /* A clipping text object a line in each frame, shaded once it ends; the plain words fill. */
    CHECK(scene_occurrences(&pdf, "q\nBT\n7 Tr\n") == 8 &&
          scene_occurrences(&pdf, "ET\n/tg0 sh\nQ\n") == 3 &&
          scene_occurrences(&pdf, "ET\n/tg1 sh\nQ\n") == 5 &&
          scene_occurrences(&pdf, "/Shading << ") == 1 && scene_occurrences(&pdf, "/tg2") == 0);
    CHECK(scene_occurrences(&pdf, "q\n/ov gs\nBT\n") == 2);
    const size_t shaded = scene_occurrences(&svg, "<path data-text-gradient=\"\" d=\"");
    /* SVG: as many outlines, each after its unfilled use, filled with a gradient defined before
     * its first use on the page (the frames' fills name theirs too). */
    CHECK(shaded > 100 &&
          scene_occurrences(&svg, " fill=\"none\"/><path data-text-gradient") +
                  scene_occurrences(&svg, " fill=\"none\"/><defs><linearGradient") ==
              shaded &&
          scene_occurrences(&svg, " fill=\"none\"/><defs><linearGradient") == 2 &&
          scene_occurrences(&svg, "\" fill=\"url(#litryn-gradient-0_") == shaded + 2);
    /* The editor's runs: one table per frame's run, field 22 naming its one shade. */
    CHECK(scene_occurrences(&runs, " data-gradients=\"0 ") == 2 &&
          scene_occurrences(&runs, " #ff963c 1.000000000 #9646e6\" data-glyphs=\"") == 2 &&
          scene_occurrences(&runs, "data-text-gradient") == 0);
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS gradient text: each glyph clips its frame's span of the gradient, upright and "
         "rotated, in PDF, SVG and the editor's runs");
    return true;
}

/* A gradient stroke (LANGUAGE §5) paints as a gradient fill of the box its line paints would:
 * the oracle beside each stroke is that box filled. A level butt-capped line spans its ends and
 * half its width either side; a centred outline its bounds grown by half its width; an arrowhead
 * takes its line's geometry; inside an opacity group the stroke's form draws in the group's
 * space as the fill's shading does. PDF strokes through a shading pattern in a form of its own,
 * SVG through the same definition a fill takes. */
static bool composed_gradient_stroke(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],angle:30deg))\n"
        "\\page(p,width:4in,height:6in){\n"
        "  \\line(x:0.5in,y:1.75in,to:(x:3in,y:0in),stroke:(paint:sky,width:1in))\n"
        "  \\rectangle(x:0.5in,y:1.25in,width:3in,height:1in,fill:sky)\n"
        "  \\rectangle(x:0.5in,y:3in,width:1in,height:1in,stroke:(paint:sky,width:0.2in))\n"
        "  \\rectangle(x:0.4in,y:2.9in,width:1.2in,height:1.2in,fill:sky)\n"
        "  \\group(x:2in,y:3in,opacity:50%){\n"
        "    \\line(x:0in,y:0.25in,to:(x:1.5in,y:0in),stroke:(paint:sky,width:0.5in,end:arrow))\n"
        "    \\rectangle(x:0in,y:0in,width:1.5in,height:0.5in,fill:sky)\n"
        "  }\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Three strokes, each its own form; the arrowhead a filled shading like the fills. */
    CHECK(scene_occurrences(&pdf, "/Pattern CS /p SCN\n") == 3 &&
          scene_occurrences(&pdf, "/PatternType 2 /Shading << /ShadingType 2 ") == 3 &&
          scene_occurrences(&pdf, " Do\nQ\nEMC\n") >= 3 && scene_occurrences(&pdf, " sh\n") == 4);
    /* The resources name each fill's shading in record order; the forms' patterns are in
     * record order too: the line, the outline, the grouped line. Each stroke's geometry is its
     * oracle's. */
    char shading[4][256], pattern[3][256];
    const unsigned char *shadings =
        pdf_streams_find(pdf.data, (const unsigned char *)pdf.data + pdf.length, "/Shading << /sh");
    CHECK(shadings);
    const litryn_vector resources = {.data = (void *)shadings,
                                     .length = pdf.length -
                                               (size_t)(shadings - (const unsigned char *)pdf.data),
                                     .element_size = 1};
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(scene_text_after(&resources, "/Coords [", k, "]", shading[k], sizeof(shading[k])));
    }
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(scene_text_after(&pdf,
                               "/PatternType 2 /Shading << /ShadingType 2 /ColorSpace "
                               "/DeviceRGB /Coords [",
                               k, "]", pattern[k], sizeof(pattern[k])));
    }
    CHECK(!strcmp(pattern[0], shading[0]) && !strcmp(pattern[1], shading[1]) &&
          !strcmp(pattern[2], shading[3]) && !strcmp(shading[2], shading[3]));
    /* SVG: seven definitions in paint order (the line, its oracle, the outline, its oracle, the
     * grouped line, its arrowhead, their oracle), each stroke's its oracle's. */
    char defs[7][256];
    for (size_t k = 0; k < 7; ++k)
    {
        CHECK(scene_text_after(&svg, "gradientUnits=\"userSpaceOnUse\"", k, ">", defs[k],
                               sizeof(defs[k])));
    }
    CHECK(!strcmp(defs[0], defs[1]) && !strcmp(defs[2], defs[3]) && !strcmp(defs[4], defs[5]) &&
          !strcmp(defs[4], defs[6]) && strcmp(defs[0], defs[2]));
    CHECK(scene_occurrences(&svg, "stroke=\"url(#litryn-gradient-") == 3 &&
          scene_occurrences(&svg, "fill=\"url(#litryn-gradient-") == 4);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A frame's stroke and a frame's and a paginate's column rules, between columns holding
     * text, take one too: each its form. */
    static const char boxes[] = COMPOSED_HEAD
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)]))\n"
        "\\paginate(t,width:4in,height:4in,margin:0.5in,columns:2,column-rule:(paint:sky,"
        "width:2pt)){Words words words words words words words words words words words words words "
        "words words words words words words words words words words words words words words.\n\n"
        "\\block(break-before:column){More.}}\n"
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2in,height:1in,columns:2,"
        "stroke:(paint:sky,width:4pt),column-rule:sky){Words words words words words words words "
        "words words words words words words words words words words.\n\n"
        "\\block(break-before:column){More.}}}\n";
    composed d = {0};
    CHECK(composed_create(&d, boxes, fonts, litryn_allocator_system()));
    CHECK(scene_pdf(litryn_native_publication_scene(d.publication), litryn_allocator_system(),
                    svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/Pattern CS /p SCN\n") == 3);
    litryn_vector_destroy(&pdf);
    composed_destroy(&d);
    puts("PASS gradient strokes: lines, outlines and arrowheads paint as fills of their painted "
         "boxes, in PDF and SVG, inside groups too; frames and column rules take them");
    return true;
}

/* The scene's PDF (and SVG when `svg` is given) of `source`, composed with `fonts`. */
static bool gradient_lines_output(const char *source, litryn_font_opentype *fonts,
                                  litryn_vector *pdf, litryn_vector *svg)
{
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), pdf, &work) == LITRYN_OK);
    CHECK(!svg ||
          scene_svg(scene, litryn_allocator_system(), svg_limits(), svg, &work) == LITRYN_OK);
    composed_destroy(&c);
    return true;
}

/* Every line takes a gradient (LANGUAGE §5), spanning its object's box. A box's four alike
 * gradient edges are its whole stroke byte for byte, and one edge's shade spans what the whole
 * stroke's would; a `\let` line's gradient is its paint. Gradient text's underline in its colour,
 * and a strike in a gradient of its own, clip the shade of the frame the text stands in, the
 * frame's own fill's span; a table's row and column rules span the table. */
static bool composed_gradient_lines(litryn_font_opentype *fonts)
{
#define SKY "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],angle:30deg))\n"
#define EDGE "(paint:sky,width:6pt,position:inside)"
    litryn_vector whole, edged, one, named;
    CHECK(gradient_lines_output(COMPOSED_HEAD SKY "\\page(p,width:4in,height:4in){\\rectangle("
                                                  "x:1in,y:1in,width:2in,height:1in,stroke:" EDGE
                                                  ")}\n",
                                fonts, &whole, NULL));
    CHECK(gradient_lines_output(COMPOSED_HEAD SKY
                                "\\page(p,width:4in,height:4in){\\rectangle("
                                "x:1in,y:1in,width:2in,height:1in,stroke:(top:" EDGE ",right:" EDGE
                                ",bottom:" EDGE ",left:" EDGE "))}\n",
                                fonts, &edged, NULL));
    CHECK(whole.length == edged.length && !memcmp(whole.data, edged.data, whole.length));
    CHECK(gradient_lines_output(COMPOSED_HEAD SKY
                                "\\page(p,width:4in,height:4in){\\rectangle("
                                "x:1in,y:1in,width:2in,height:1in,stroke:(left:" EDGE
                                ",bottom:black))}\n",
                                fonts, &one, NULL));
    CHECK(gradient_lines_output(COMPOSED_HEAD SKY "\\let(rim:" EDGE ")\n"
                                                  "\\page(p,width:4in,height:4in){\\rectangle("
                                                  "x:1in,y:1in,width:2in,height:1in,stroke:rim)}\n",
                                fonts, &named, NULL));
    CHECK(named.length == whole.length && !memcmp(named.data, whole.data, whole.length));
    char span[2][256];
    CHECK(scene_text_after(&whole, "/Coords [", 0, "]", span[0], sizeof(span[0])) &&
          scene_text_after(&one, "/Coords [", 0, "]", span[1], sizeof(span[1])) &&
          !strcmp(span[0], span[1]) &&
          !scene_text_after(&one, "/Coords [", 1, "]", span[1], sizeof(span[1])));
    litryn_vector_destroy(&whole);
    litryn_vector_destroy(&edged);
    litryn_vector_destroy(&one);
    litryn_vector_destroy(&named);
#undef EDGE
    /* Gradient text's underline and a strike in a gradient of its own, beside its frame's own fill
     * in the text's gradient. */
    litryn_vector pdf, svg;
    CHECK(gradient_lines_output(
        COMPOSED_HEAD SKY
        "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)],angle:60deg))\n"
        "\\story(s,through:[f]){\\format(color:dusk,underline:true){Sunset over the harbour}"
        "\\newline()\\format(strike:(paint:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],"
        "angle:60deg),width:1pt)){slow and long}}\n"
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2in,height:1in,"
        "fill:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)],angle:60deg))}\n",
        fonts, &pdf, &svg));
    char coords[4][256];
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(scene_text_after(&pdf, "/Coords [", k, "]", coords[k], sizeof(coords[k])));
    }
    CHECK(!scene_text_after(&pdf, "/Coords [", 3, "]", coords[3], sizeof(coords[3])));
    /* The frame's fill, the text's shade and the strike's, each at one angle: one span. */
    CHECK(!strcmp(coords[0], coords[1]) && !strcmp(coords[0], coords[2]));
    CHECK(scene_occurrences(&pdf, "re W n /tg0 sh Q\n") == 1 &&
          scene_occurrences(&pdf, "re W n /tg1 sh Q\n") >= 1 &&
          scene_occurrences(&pdf, "/tg2") == 0);
    CHECK(scene_occurrences(&svg, "<path data-rule=\"1 ") == 2 &&
          scene_occurrences(&svg, "pointer-events=\"none\" fill=\"url(#litryn-gradient-0_") == 2);
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A table's rules, each a form of its own, all spanning the table part's box. */
    CHECK(gradient_lines_output(
        COMPOSED_HEAD SKY
        "\\story(s,through:[f]){\\table(stroke:none,row-rule:(paint:sky,width:1pt),"
        "column-rule:(paint:sky,width:1pt)){\\row{A | B | C}"
        "\\row{D | E | F}\\row{G | H | I}}}\n"
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2in,"
        "height:2in)}\n",
        fonts, &pdf, NULL));
    const size_t rules = scene_occurrences(&pdf, "/Pattern CS /p SCN\n");
    CHECK(rules >= 3);
    char first[256], other[256];
    CHECK(scene_text_after(&pdf, "/Coords [", 0, "]", first, sizeof(first)));
    for (size_t k = 1; k < rules; ++k)
    {
        CHECK(scene_text_after(&pdf, "/Coords [", k, "]", other, sizeof(other)) &&
              !strcmp(first, other));
    }
    litryn_vector_destroy(&pdf);
#undef SKY
    puts("PASS gradient lines: edges as their whole stroke, named lines, text lines in the text's "
         "frame's span, table rules across the table, in PDF and SVG");
    return true;
}

/* A gradient of twelve stops (LANGUAGE §5) fills a shape, strokes another, colours text and
 * paints an underline: every stop in each SVG gradient and each PDF shading's function, a segment
 * between each two. */
static bool composed_many_stops(litryn_font_opentype *fonts)
{
#define BAND \
    "(r:255,g:0,b:0),(r:235,g:20,b:10),(r:215,g:40,b:20),(r:195,g:60,b:30),(r:175,g:80,b:40)," \
    "(r:155,g:100,b:50),(r:135,g:120,b:60),(r:115,g:140,b:70),(r:95,g:160,b:80)," \
    "(r:75,g:180,b:90),(r:55,g:200,b:100),(r:35,g:220,b:110)"
    litryn_vector pdf, svg;
    CHECK(gradient_lines_output(
        COMPOSED_HEAD
        "\\let(band:\\linear-gradient([" BAND "]))\n"
        "\\story(s,through:[f]){Calm \\format(underline:(paint:band,width:2pt)){harbour} "
        "\\format(color:band){water}}\n"
        "\\page(p,width:4in,height:4in){\\rectangle(x:0.5in,y:0.5in,width:1in,height:1in,"
        "fill:band)\\ellipse(x:2in,y:0.5in,width:1in,height:1in,stroke:(paint:band,width:4pt))"
        "\\frame(f,x:0.5in,y:2in,width:3in,height:1in)}\n",
        fonts, &pdf, &svg));
    /* Three shades, each of its twelve stops from #ff0000 to #23dc6e: the fill's, the stroke's and
     * the text's, spanning its frame, which the underline shares; each PDF function stitches
     * eleven segments. */
    CHECK(scene_occurrences(&svg, "<stop offset=") == 3 * 12 &&
          scene_occurrences(&svg, "stop-color=\"#23dc6e\"") == 3 &&
          scene_occurrences(&svg, "stop-color=\"#ff0000\"") == 3 &&
          scene_occurrences(&svg, "<path data-rule=\"") >= 1 &&
          scene_occurrences(&svg, "<path data-text-gradient=\"\"") >= 5);
    CHECK(scene_occurrences(&pdf, "/FunctionType 3") == 3 &&
          scene_occurrences(&pdf, "/FunctionType 2") == 3 * 11);
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
#undef BAND
    puts("PASS many stops: a gradient of twelve on a shape's fill and stroke, text and its "
         "underline, in PDF and SVG");
    return true;
}

/* The numbers of the first bent rule outline in `svg` from `from` (`<path data-rule=… d="M x y L
 * …Z"` with more than four points), as x, y pairs in `out`; its count, zero if none. */
static size_t bent_svg_outline(const litryn_vector *svg, size_t *from, double *out, size_t room)
{
    const char *text = svg->data;
    static const char head[] = "<path data-rule=\"";
    for (size_t i = *from; i + sizeof(head) < svg->length; ++i)
    {
        if (memcmp(text + i, head, sizeof(head) - 1))
        {
            continue;
        }
        const char *d = strstr(text + i, "\" d=\"M ");
        CHECK(d);
        d += 7;
        size_t n = 0;
        while (*d != 'Z' && n < room)
        {
            char *end = NULL;
            out[n++] = strtod(d, &end);
            CHECK(end && end != d);
            d = end;
            while (*d == ' ' || *d == 'L')
            {
                ++d;
            }
        }
        *from = (size_t)(d - text);
        if (n > 8)
        {
            return n / 2;
        }
    }
    return 0;
}

/* The numbers of the first bent rule outline in `pdf` from `from` (`x y m x y l … h`, more than
 * four points), as x, y pairs in `out`; its count, zero if none. */
static size_t bent_pdf_outline(const litryn_vector *pdf, size_t *from, double *out, size_t room)
{
    const char *text = pdf->data;
    for (size_t i = *from; i + 3 < pdf->length; ++i)
    {
        if (memcmp(text + i, " m ", 3))
        {
            continue;
        }
        size_t start = i;
        for (int k = 0; k < 2 && start; ++k)
        {
            do
            {
                --start;
            } while (start && text[start - 1] != ' ' && text[start - 1] != '\n');
        }
        const char *at = text + start;
        size_t n = 0;
        while (n < room)
        {
            char *end = NULL;
            const double x = strtod(at, &end);
            if (!end || end == at)
            {
                break;
            }
            out[n++] = x;
            at = end;
            while (*at == ' ' || *at == 'm' || *at == 'l')
            {
                ++at;
            }
        }
        *from = (size_t)(at - text);
        if (n > 8 && *at == 'h')
        {
            return n / 2;
        }
    }
    return 0;
}

/* The next record's outline in `svg` from `from` (`<path data-graphic="…" d="M …">`), its
 * points as x, y pairs in `out` (a curve's control points among them), its four extent numbers
 * (left, top, right, bottom, Q31.32) in `box` and whether it closes; its count, zero if none. */
static size_t graphic_svg_outline(const litryn_vector *svg, size_t *from, double *out, size_t room,
                                  int64_t box[4], bool *closed)
{
    const char *text = svg->data;
    static const char head[] = "<path data-graphic=\"";
    for (size_t i = *from; i + sizeof(head) < svg->length; ++i)
    {
        if (memcmp(text + i, head, sizeof(head) - 1))
        {
            continue;
        }
        const char *at = text + i + sizeof(head) - 1;
        for (size_t k = 0; k < 7; ++k)
        {
            char *end = NULL;
            const long long v = strtoll(at, &end, 10);
            CHECK(end && end != at);
            if (k >= 3)
            {
                box[k - 3] = (int64_t)v;
            }
            at = end;
        }
        const char *d = strstr(at, "d=\"M ");
        CHECK(d);
        d += 5;
        size_t n = 0;
        while (*d != '"' && *d != 'Z' && n < room)
        {
            char *end = NULL;
            out[n++] = strtod(d, &end);
            CHECK(end && end != d);
            d = end;
            while (*d == ' ' || *d == 'L' || *d == 'C' || *d == 'Q')
            {
                ++d;
            }
        }
        *closed = *d == 'Z';
        *from = (size_t)(d - text);
        return n / 2;
    }
    return 0;
}

/* Paragraph boxes on text bent onto a path (LANGUAGE §5, §6): a ribbon, the box of the line unbent
 * bent onto the path as its letters are. Oracles: on a level path it is the very box an ordinary
 * frame paints for the same text, as wide and as deep; on a circle every point stands on one of two
 * circles about its centre, that depth apart, and SVG and PDF write the same outline; four alike
 * edges are the whole stroke byte for byte and one edge lies on one circle; every effect draws one;
 * a box broken across a thread's two path frames is open where it breaks; a hard shadow copies it
 * moved by its offset. */
static bool composed_bent_boxes(litryn_font_opentype *fonts)
{
#define BOXED(extra) "\\style(boxed, fill: (r:200,g:200,b:200), inset: 3pt" extra ")\n"
    double a[2048], b[2048];
    int64_t box[4], upright[4];
    bool closed = false;
    litryn_vector pdf, svg;
    /* The cut where a straight segment crosses a vertex: on a level path of two chords the map is
     * the identity, so a diagonal from (0, 0) to (3in, 5in) is cut at (1in, floor(5in 1in / 3in)),
     * against the integer product ratio. */
    {
        const int64_t inch = INT64_C(1) << 32;
        const litryn_path_chord chords[2] = {{0, 0, inch, 0, 0, inch},
                                             {inch, 0, 4 * inch, 0, inch, 3 * inch}};
        const litryn_publishing_path path = {
            .end = 4 * inch, .length = 4 * inch, .effect = LITRYN_PUBLISHING_PATH_RAINBOW};
        const litryn_path_segment line[2] = {
            {.verb = LITRYN_PATH_MOVE},
            {.verb = LITRYN_PATH_LINE, .x = {3 * inch}, .y = {5 * inch}}};
        litryn_vector out;
        CHECK(litryn_vector_init(&out, litryn_allocator_system(), sizeof(litryn_path_segment),
                                 _Alignof(litryn_path_segment)) == LITRYN_OK);
        CHECK(litryn_glyph_geometry_path_outline(&path, chords, 2, 0, 0, line, 2, &out) ==
                  LITRYN_OK &&
              out.length == 3);
        litryn_u64 q = 0, rest = 0;
        CHECK(litryn_integer_product_ratio((litryn_u64)(5 * inch), (litryn_u64)inch,
                                           (litryn_u64)(3 * inch), &q, &rest) == LITRYN_OK);
        const litryn_path_segment *cut = out.data;
        CHECK(cut[0].x[0] == 0 && cut[0].y[0] == 0 && cut[1].verb == LITRYN_PATH_LINE &&
              cut[1].x[0] == inch && cut[1].y[0] == (int64_t)q && cut[2].x[0] == 3 * inch &&
              cut[2].y[0] == 5 * inch);
        /* The first move is appended before the next point's y - anchor overflows.
         * Failure rolls back just that append, preserving the earlier outline. */
        const litryn_path_segment extreme[] = {{.verb = LITRYN_PATH_MOVE},
                                               {.verb = LITRYN_PATH_QUAD, .y = {1, INT64_MAX}}};
        CHECK(litryn_glyph_geometry_path_outline(&path, chords, 2, 0, -1, extreme, 2, &out) ==
                  LITRYN_ERROR_LIMIT &&
              out.length == 3);
        cut = out.data;
        CHECK(cut[1].x[0] == inch && cut[1].y[0] == (int64_t)q && cut[2].y[0] == 5 * inch);
        litryn_vector_destroy(&out);
    }
    /* Level: the ordinary frame's box, its extent, and the path's, a rectangle as wide and deep. */
    CHECK(gradient_lines_output(
        COMPOSED_HEAD BOXED(
            ", box-width: text") "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,width:2.5in,"
                                 "height:1in){\\block(boxed){Level words}}}\n",
        fonts, &pdf, &svg));
    size_t from = 0;
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1);
    {
        const char *g = scene_find(&svg, "data-graphic=\"");
        CHECK(g);
        g += 14;
        for (size_t k = 0; k < 7; ++k)
        {
            char *end = NULL;
            const long long v = strtoll(g, &end, 10);
            CHECK(end != g);
            if (k >= 3)
            {
                upright[k - 3] = (int64_t)v;
            }
            g = end;
        }
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    CHECK(gradient_lines_output(
        COMPOSED_HEAD BOXED(
            ", box-width: text") "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:"
                                 "\\path{\\move(x:0in,y:0in) \\to(x:2.5in,y:0in)}){\\block(boxed){"
                                 "Level words}}}\n",
        fonts, &pdf, &svg));
    from = 0;
    CHECK(graphic_svg_outline(&svg, &from, a, 2048, box, &closed) == 4 && closed);
    CHECK(box[2] - box[0] == upright[2] - upright[0] && box[3] - box[1] == upright[3] - upright[1]);
    CHECK(box[1] < (INT64_C(1) << 32) && box[3] > (INT64_C(1) << 32));
    for (size_t i = 0; i < 4; ++i)
    {
        const size_t next = (i + 1) % 4;
        CHECK(a[2 * i] == a[2 * next] || a[2 * i + 1] == a[2 * next + 1]);
    }
    const double depth = (double)(box[3] - box[1]) / 4294967296.0;
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A circle: across the path's whole reach, one ring of two circles about (2in, 2in). */
    static const char circle[] = COMPOSED_HEAD BOXED(
        "") "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,"
            "height:2in)){\\block(boxed){Level words}}}\n";
    CHECK(gradient_lines_output(circle, fonts, &pdf, &svg));
    from = 0;
    const size_t n = graphic_svg_outline(&svg, &from, a, 2048, box, &closed);
    CHECK(n > 32 && closed);
    double low = INFINITY, high = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double r = hypot(a[2 * i] - 2.0, a[2 * i + 1] - 2.0);
        low = r < low ? r : low;
        high = r > high ? r : high;
    }
    CHECK(fabs(high - low - depth) < 1e-3);
    for (size_t i = 0; i < n; ++i)
    {
        const double r = hypot(a[2 * i] - 2.0, a[2 * i + 1] - 2.0);
        CHECK(fabs(r - low) < 1e-3 || fabs(r - high) < 1e-3);
    }
    size_t bt = 0;
    CHECK(bent_pdf_outline(&pdf, &bt, b, 2048) == n);
    for (size_t i = 0; i < 2 * n; ++i)
    {
        CHECK(fabs(a[i] - b[i]) < 1e-8);
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* Four alike edges are the whole stroke; one top edge, open, lies on one circle. */
    {
        litryn_vector whole, edged;
#define LINE "(paint:(r:0,g:0,b:120),width:1pt)"
        CHECK(gradient_lines_output(
            COMPOSED_HEAD BOXED(
                ", stroke: " LINE) "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:"
                                   "\\ellipse(width:2in,height:2in)){\\block(boxed){Words}}}\n",
            fonts, &whole, NULL));
        CHECK(gradient_lines_output(
            COMPOSED_HEAD BOXED(", stroke: (top:" LINE ",right:" LINE ",bottom:" LINE ",left:" LINE
                                ")") "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:"
                                     "\\ellipse(width:2in,height:2in)){\\block(boxed){Words}}}\n",
            fonts, &edged, NULL));
        CHECK(whole.length == edged.length && !memcmp(whole.data, edged.data, whole.length));
        litryn_vector_destroy(&whole);
        litryn_vector_destroy(&edged);
        CHECK(gradient_lines_output(
            COMPOSED_HEAD BOXED(", stroke: (top:" LINE
                                ")") "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:"
                                     "\\ellipse(width:2in,height:2in)){\\block(boxed){Words}}}\n",
            fonts, &pdf, &svg));
        from = 0;
        CHECK(graphic_svg_outline(&svg, &from, a, 2048, box, &closed) > 32 && closed);
        const size_t m = graphic_svg_outline(&svg, &from, a, 2048, box, &closed);
        CHECK(m > 16 && !closed);
        double lo = INFINITY, hi = 0;
        for (size_t i = 0; i < m; ++i)
        {
            const double r = hypot(a[2 * i] - 2.0, a[2 * i + 1] - 2.0);
            lo = r < lo ? r : lo;
            hi = r > hi ? r : hi;
        }
        CHECK(hi - lo < 1e-3);
        litryn_vector_destroy(&pdf);
        litryn_vector_destroy(&svg);
#undef LINE
    }
    /* Each effect: a rounded box filled and stroked in gradients, one closed fill and stroke. */
    static const char *const effects[] = {"rainbow", "skew", "ribbon", "stair", "gravity"};
    for (size_t e = 0; e < sizeof(effects) / sizeof(*effects); ++e)
    {
        char source[1024];
        CHECK(snprintf(source, sizeof(source),
                       COMPOSED_HEAD
                       "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]))\n"
                       "\\style(boxed, fill: dusk, stroke: (paint: dusk, width: 2pt), corner: 4pt,"
                       " inset: 3pt, box-width: text)\n"
                       "\\page(p,width:6in,height:4in){\\frame(f,x:1in,y:1in,along:\\path{"
                       "\\move(x:0in,y:1in) \\to(x:4in,y:1in,via:(x:2in,y:0in))},path-effect:%s){"
                       "\\block(boxed){Boxed along}}}\n",
                       effects[e]) > 0);
        CHECK(gradient_lines_output(source, fonts, &pdf, &svg));
        from = 0;
        CHECK(graphic_svg_outline(&svg, &from, a, 2048, box, &closed) > 8 && closed);
        CHECK(graphic_svg_outline(&svg, &from, a, 2048, box, &closed) > 8 && closed);
        CHECK(scene_occurrences(&svg, "<linearGradient") >= 2);
        litryn_vector_destroy(&pdf);
        litryn_vector_destroy(&svg);
    }
    /* A thread of two path frames: the box stroked by one line is open where it breaks, its first
     * part's stroke and its second's each an open run, the second part filled. */
    CHECK(gradient_lines_output(
        COMPOSED_HEAD BOXED(
            ", stroke: (paint:(r:0,g:0,b:120),width:1pt)") "\\page(p,width:6in,height:4in){\\frame("
                                                           "f,x:1in,y:1in,along:\\path{\\move(x:"
                                                           "0in,y:0in) "
                                                           "\\to(x:1.5in,y:0.5in)}) "
                                                           "\\frame(g,x:1in,y:2.5in,along:\\path{"
                                                           "\\move(x:0in,y:0in) "
                                                           "\\to(x:3in,y:0in)})}\n\\story(s,"
                                                           "through:[f,g]){\\block(boxed){Words "
                                                           "along the one "
                                                           "path and on along the next}}\n",
        fonts, &pdf, &svg));
    {
        from = 0;
        size_t open = 0, shut = 0, parts = 0;
        while (graphic_svg_outline(&svg, &from, a, 2048, box, &closed))
        {
            ++parts;
            open += !closed;
            shut += closed;
        }
        CHECK(parts == 4 && open == 2 && shut == 2);
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A hard shadow copies the ribbon: the same outline in the shadow's colour, in the scope its
     * offset moves (1in across), beneath it. */
    CHECK(gradient_lines_output(
        COMPOSED_HEAD BOXED(
            "") "\\page(p,width:4in,height:4in){\\group(shadow:(paint:(r:200,g:0,b:0),offset:(x:"
                "1in,"
                "y:0in),blur:0mm)){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,height:2in)){"
                "\\block(boxed){Words}}}}\n",
        fonts, &pdf, &svg));
    {
        from = 0;
        size_t ribbons = 0, first = 0;
        for (size_t m; (m = graphic_svg_outline(&svg, &from, ribbons ? b : a, 2048, box, &closed));)
        {
            if (m <= 32 || box[2] - box[0] < (INT64_C(1) << 32))
            {
                continue; /* A letter's copy. */
            }
            CHECK(closed && (!ribbons || (m == first && !memcmp(a, b, 2 * m * sizeof(double)))));
            first = m;
            ++ribbons;
        }
        CHECK(ribbons == 2);
        CHECK(scene_find(&svg, "transform=\"matrix(1.000000000 0.000000000 0.000000000 "
                               "1.000000000 1.000000000 0.000000000)\""));
        CHECK(scene_find(&svg, "data-graphic=\"1 2 2 ") &&
              strstr(scene_find(&svg, "data-graphic=\"1 2 2 "), " 200 0 0\""));
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A blurred shadow's image covers the ribbon, which reaches outside the frame's box, blurred:
     * the ribbon's bounds widened by at least the blur. */
    CHECK(gradient_lines_output(
        COMPOSED_HEAD BOXED(
            "") "\\page(p,width:4in,height:4in){\\group(shadow:(paint:(r:200,g:0,b:0),offset:(x:"
                "0in,"
                "y:0in),blur:0.05in)){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,height:2in)){"
                "\\block(boxed){Words}}}}\n",
        fonts, &pdf, &svg));
    {
        from = 0;
        CHECK(graphic_svg_outline(&svg, &from, a, 2048, box, &closed) > 32);
        const char *image = scene_find(&svg, "<image x=\"");
        CHECK(image);
        double place[4];
        image += 10;
        for (size_t k = 0; k < 4; ++k)
        {
            char *end = NULL;
            place[k] = strtod(image, &end);
            CHECK(end != image);
            image = strchr(end, '"') + 1;
            image = k < 3 ? strchr(image, '"') + 1 : image;
        }
        const double ribbon[4] = {(double)box[0] / 4294967296.0, (double)box[1] / 4294967296.0,
                                  (double)box[2] / 4294967296.0, (double)box[3] / 4294967296.0};
        CHECK(place[0] <= ribbon[0] - 0.05 && place[1] <= ribbon[1] - 0.05 &&
              place[0] + place[2] >= ribbon[2] + 0.05 && place[1] + place[3] >= ribbon[3] + 0.05);
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A box running from a path frame into an ordinary frame: bent in the one, a rectangle in
     * the other. */
    CHECK(gradient_lines_output(
        COMPOSED_HEAD BOXED(
            "") "\\page(p,width:5in,height:4in){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,"
                "height:2in)) "
                "\\frame(g,x:1in,y:3.2in,width:3in,height:0.6in)}\n\\story(s,through:[f,g])"
                "{\\block(boxed){Round the basin\n\nand into the box}}\n",
        fonts, &pdf, &svg));
    {
        from = 0;
        size_t bent = 0;
        for (size_t m; (m = graphic_svg_outline(&svg, &from, a, 2048, box, &closed));)
        {
            bent += m > 32;
        }
        CHECK(bent == 1 && scene_occurrences(&svg, " 200 200 200\"") == 2);
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
#undef BOXED
    return true;
}

/* Rules on text bent onto a path (LANGUAGE §5): an
 * underline on a circle's path is one outline, each cluster's part of its line-space box standing
 * as the cluster's glyphs do, neighbours meeting at the mean of their shared edge's two images.
 * Oracle: its points lie on two circles about the path's centre, the rule's width apart (its ends,
 * exact images, on them; the means just inside, by at most a chord's sagitta), and SVG and PDF
 * write the same outline. Every path effect draws one; a turned table cell's rules keep their
 * boxes. */
static bool composed_bent_rules(litryn_font_opentype *fonts)
{
    static const char circle[] = COMPOSED_HEAD
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,"
        "height:2in)){\\format(underline:(width:2pt)){Round the basin the ferry}}}\n";
    litryn_vector pdf, svg;
    CHECK(gradient_lines_output(circle, fonts, &pdf, &svg));
    double a[512], b[512];
    size_t at = 0, bt = 0;
    const size_t n = bent_svg_outline(&svg, &at, a, 512);
    CHECK(n > 8 && bent_pdf_outline(&pdf, &bt, b, 512) == n);
    for (size_t i = 0; i < 2 * n; ++i)
    {
        CHECK(fabs(a[i] - b[i]) < 1e-8);
    }
    /* The top edge's points, then the bottom edge's back, about the circle's centre (2in, 2in):
     * at each end the two edges the rule's width apart on one normal (each end one piece's exact
     * image); every point near its edge's circle (an end corner stands off its cluster's tangent
     * point, a mean just inside a chord); the top edge turning one way round the centre and the
     * bottom edge back, step by step, so the pieces neither gap nor overlap. */
    CHECK(n % 2 == 0);
    const size_t half = n / 2;
    for (size_t end = 0; end < 2; ++end)
    {
        const double *t = a + (end ? 2 * half - 2 : 0), *u = a + (end ? 2 * half : 2 * n - 2);
        CHECK(fabs(hypot(t[0] - u[0], t[1] - u[1]) - 2.0 / 72.0) < 1e-6);
    }
    for (size_t e = 0; e < 2; ++e)
    {
        const double *p = a + 2 * e * half;
        const double radius = hypot(p[0] - 2.0, p[1] - 2.0);
        double was = atan2(p[1] - 2.0, p[0] - 2.0);
        for (size_t i = 1; i < half; ++i)
        {
            const double r = hypot(p[2 * i] - 2.0, p[2 * i + 1] - 2.0),
                         turn = atan2(p[2 * i + 1] - 2.0, p[2 * i] - 2.0);
            CHECK(fabs(r - radius) < 0.004);
            CHECK(e ? turn < was : turn > was);
            CHECK(hypot(p[2 * i] - p[2 * i - 2], p[2 * i + 1] - p[2 * i - 1]) < 0.2);
            was = turn;
        }
    }
    CHECK(!bent_svg_outline(&svg, &at, a, 512));
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* Each effect, a strike, an overline dashed and a gradient underline: each drawn. */
    static const char *const effects[] = {"rainbow", "skew", "ribbon", "stair", "gravity"};
    for (size_t e = 0; e < sizeof(effects) / sizeof(*effects); ++e)
    {
        char source[1024];
        CHECK(snprintf(source, sizeof(source),
                       COMPOSED_HEAD
                       "\\let(dusk:\\linear-gradient([(r:255,g:150,b:60),(r:150,g:70,b:230)]))\n"
                       "\\page(p,width:6in,height:4in){\\frame(f,x:1in,y:1in,along:\\path{"
                       "\\move(x:0in,y:1in) \\to(x:4in,y:1in,via:(x:2in,y:0in))},path-effect:%s){"
                       "\\strike{Struck} \\format(overline:(dash:[2pt,1pt])){over} "
                       "\\format(underline:(paint:dusk)){under}}}\n",
                       effects[e]) > 0);
        CHECK(gradient_lines_output(source, fonts, &pdf, &svg));
        size_t from = 0, count = 0;
        while (bent_svg_outline(&svg, &from, a, 512))
        {
            ++count;
        }
        /* A strike and an underline, each one outline over its word's clusters, and the
         * overline's dashes, each turned with its cluster. */
        CHECK(count == 2 && scene_occurrences(&svg, "<path data-rule=") >= 6);
        CHECK(scene_occurrences(&pdf, " W n /tg0 sh Q\n") >= 1);
        litryn_vector_destroy(&pdf);
        litryn_vector_destroy(&svg);
    }
    /* A link on the circle: one quad a cluster (nine for "the basin"), each standing on the
     * circle as its letter does (its corners about 72pt from the centre, 144pt 144pt, within a
     * line's depth), Rect their bounds. */
    static const char linked[] = COMPOSED_HEAD
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,"
        "height:2in)){Round \\link(\"https://example.org\"){the basin} the ferry}}\n";
    CHECK(gradient_lines_output(linked, fonts, &pdf, &svg));
    CHECK(scene_occurrences(&pdf, "/QuadPoints [") == 1);
    const char *rect = scene_find(&pdf, "/Rect [");
    const char *quads = scene_find(&pdf, "/QuadPoints [");
    CHECK(rect && quads && quads > rect);
    double bound[4];
    rect += 7;
    for (size_t i = 0; i < 4; ++i)
    {
        char *end = NULL;
        bound[i] = strtod(rect, &end);
        CHECK(end != rect);
        rect = end;
    }
    quads += 13;
    double seen[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    size_t numbers = 0;
    for (;;)
    {
        char *end = NULL;
        const double x = strtod(quads, &end);
        if (end == quads)
        {
            break;
        }
        const double y = strtod(end, &end);
        quads = end;
        numbers += 2;
        const double r = hypot(x - 144.0, y - 144.0);
        CHECK(r > 72.0 - 20.0 && r < 72.0 + 20.0);
        seen[0] = x < seen[0] ? x : seen[0];
        seen[1] = y < seen[1] ? y : seen[1];
        seen[2] = x > seen[2] ? x : seen[2];
        seen[3] = y > seen[3] ? y : seen[3];
    }
    CHECK(numbers == 9 * 8);
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(fabs(seen[i] - bound[i]) < 1e-6);
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A strike and an underline on the same letters, an overline over an underlined word: one
     * outline each run, its kind's own (four). */
    static const char stacked[] = COMPOSED_HEAD
        "\\page(p,width:4in,height:4in){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,"
        "height:2in)){Round \\strike{\\underline{the basin}} \\format(overline:true){the "
        "\\underline{ferry}}}}\n";
    CHECK(gradient_lines_output(stacked, fonts, &pdf, &svg));
    {
        size_t from = 0, count = 0;
        while (bent_svg_outline(&svg, &from, a, 512))
        {
            ++count;
        }
        CHECK(count == 4 && scene_occurrences(&svg, "<path data-rule=") == 4);
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    /* A hard shadow's copy (litryn_text_svg_rule_outline): the same outline in the shadow's
     * colour, moved by its offset as a whole. */
    static const char shadowed[] = COMPOSED_HEAD
        "\\page(p,width:4in,height:4in){\\group(shadow:(paint:(r:200,g:0,b:0),offset:(x:1in,"
        "y:0in),blur:0mm)){\\frame(f,x:1in,y:1in,along:\\ellipse(width:2in,height:2in)){Round "
        "\\underline{the basin}}}}\n";
    CHECK(gradient_lines_output(shadowed, fonts, &pdf, &svg));
    {
        static const char red[] = ".784313725 0 0 rg\n";
        CHECK(scene_find(&pdf, red));
        /* The rule's outline (its SVG's point count), and in PDF every outline of lines alone
         * with that many points: the rule's and its copy's, the same text. */
        size_t from = 0;
        const size_t points = bent_svg_outline(&svg, &from, a, 512);
        CHECK(points > 8);
        const char *text = pdf.data, *found[3] = {NULL, NULL, NULL};
        size_t lengths[3] = {0, 0, 0}, count = 0;
        for (size_t i = 0; i + 3 < pdf.length && count < 3; ++i)
        {
            if (memcmp(text + i, " m ", 3))
            {
                continue;
            }
            size_t start = i, spaces = 0;
            while (start && spaces < 2 && text[start - 1] != '\n')
            {
                spaces += text[--start] == ' ';
            }
            start += text[start] == ' ';
            size_t end = i + 3, lines = 0;
            while (end < pdf.length && strchr("0123456789.- l", text[end]))
            {
                lines += text[end] == 'l';
                ++end;
            }
            if (end < pdf.length && text[end] == 'h' && lines + 1 == points)
            {
                found[count] = text + start;
                lengths[count++] = end - start;
            }
            i = end;
        }
        CHECK(count == 2 && lengths[0] == lengths[1] && !memcmp(found[0], found[1], lengths[0]));
    }
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    puts("PASS bent rules: an underline on a circle is one outline about its centre, PDF and SVG "
         "alike; every path effect draws strikes, dashed overlines and gradient underlines; a link "
         "on the circle is one quad a letter; rules of two kinds on one word one outline each; a "
         "hard "
         "shadow copies the outline");
    return true;
}

/* Text lines as lines (LANGUAGE §5): a dashed strike is one rule per dash, each 4pt long and
 * 2pt apart from the run's left edge, the last cut at its end, all 1pt thick in rust; an overline
 * drawn 10pt above the baseline; the same in the PDF, one rectangle each. */
static bool composed_text_lines(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Some "
                      "\\format(strike:(paint:(r:180,g:70,b:40),width:1pt,dash:[4pt,2pt])){struck "
                      "words} and \\format(overline:(paint:(r:0,g:0,b:255),offset:-10pt)){over}.}\n"
                      "\\page(p,width:6in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:5in,"
                      "height:1in)}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    composed_destroy(&c);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const int64_t pt = (INT64_C(1) << 32) / 72;
    size_t dashes = 0, overlines = 0;
    int64_t last_end = 0, first_start = 0, run_end = 0;
    for (const char *at = strstr(out[0].data, "data-rule=\""); at;
         at = strstr(at + 1, "data-rule=\""))
    {
        unsigned long long line, face;
        long long start, top, end, bottom;
        CHECK(sscanf(at + 11, "1 %llu %llu %lld %lld %lld %lld", &line, &face, &start, &top, &end,
                     &bottom) == 6);
        (void)line;
        (void)face;
        const char *fill = strstr(at, "fill=\"");
        CHECK(fill);
        if (!strncmp(fill + 6, "#b44628", 7))
        {
            CHECK(bottom - top == 4294967296LL / 72 || bottom - top == 4294967296LL / 72 + 1);
            if (dashes)
            {
                /* A gap of 2pt after the dash before it, which was 4pt long. */
                CHECK(llabs((long long)(start - last_end) - 2 * pt) <= 2);
            }
            else
            {
                first_start = start;
            }
            CHECK(end - start <= 4 * pt + 2);
            last_end = end;
            run_end = end > run_end ? end : run_end;
            ++dashes;
        }
        else if (!strncmp(fill + 6, "#0000ff", 7))
        {
            ++overlines;
        }
    }
    CHECK(dashes > 3 && run_end > first_start + 3 * (6 * pt));
    CHECK(overlines == 1);
    CHECK(scene_occurrences(&out[1], "re f\n") >= dashes + overlines);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    puts("PASS text lines as lines: a dashed strike one rule per dash, an overline, each in its "
         "paint");
    return true;
}

/* A frame's own box inside an artwork paints among the artwork's leaves, before its text: each
 * use's is listed on its page's section with the paint position of the text row that shows it
 * (`data-frame-paints`), so Layers' Hide takes one use's box with that use's text and leaves the
 * other use's, and the artwork's own graphic, alone. A `\body` frame of a use without a body
 * shows nothing, and its empty text row takes its box all the same. */
static bool composed_artwork_frame_paints(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\artwork(card){\\rectangle(x:0in,y:0in,width:0.2in,height:0.2in,"
                      "fill:(r:200,g:0,b:0))\\frame(t,x:0in,y:0.5in,width:1.5in,height:1in,"
                      "fill:(r:0,g:0,b:90)){Card words}\\frame(b,x:0in,y:1.6in,width:1.5in,"
                      "height:0.5in,fill:(r:0,g:90,b:0)){\\body}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\card(x:0.5in,y:0.5in)\n"
                      "  \\card(x:3in,y:4in){Held}\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_publishing_view model;
    CHECK(litryn_publishing_get(c.graph.result, &model) == LITRYN_OK);
    /* The text rows: each use's `t` and `b` (the first's `b` empty: that use has no body). */
    unsigned items[4];
    size_t item_count = 0;
    for (size_t page = 0; page < model.page_count; ++page)
    {
        const litryn_publishing_page_view position = litryn_publishing_page_at(model.order, page);
        for (size_t k = 0; k < position.layer_count; ++k)
        {
            const litryn_publishing_layer row = litryn_publishing_layer_at(&model, page, k);
            if (row.kind == LITRYN_PUBLISHING_LAYER_ITEM)
            {
                CHECK(item_count < 4);
                items[item_count++] = row.paint;
            }
        }
    }
    CHECK(item_count == 4);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(scene_svg(litryn_native_publication_scene(c.publication), litryn_allocator_system(),
                    svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    /* Each use paints the rectangle, `t`'s box and `b`'s box, sources 1 to 3 and 4 to 6, each box
     * taken by its text row. */
    char pairs[96];
    snprintf(pairs, sizeof(pairs), " data-frame-paints=\"%u:2 %u:3 %u:5 %u:6\"", items[0], items[1],
             items[2], items[3]);
    CHECK(scene_occurrences(&svg, pairs) == 1 && scene_occurrences(&svg, "data-frame-paints") == 1);
    static const char *const boxes[] = {"1 2 ",    "#00005a", "1 5 ",    "#00005a", "1 6 ",
                                        "#005a00", "1 3 ",    "#005a00", "1 1 ",    "#c80000"};
    for (size_t k = 0; k < sizeof(boxes) / sizeof(*boxes); k += 2)
    {
        char graphic[32];
        snprintf(graphic, sizeof(graphic), "data-graphic=\"%s", boxes[k]);
        const char *at = strstr(svg.data, graphic);
        const char *end = at ? strchr(at, '>') : NULL;
        const char *fill = at ? strstr(at, boxes[k + 1]) : NULL;
        CHECK(end && fill && fill < end);
    }
    litryn_vector_destroy(&svg);
    composed_destroy(&c);
    puts("PASS a frame's box in an artwork is listed with the text row of its use");
    return true;
}

/* Column rules (LANGUAGE §5): in each band of columns, in each gutter between two columns that
 * hold its lines, a line down the gutter's middle from the band's top to its last line's foot,
 * dashed as written; none across a span band, none beside an empty column. */
static bool composed_column_rules(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\paginate(p,width:5in,height:3in,margin:0.5in,columns:2,gutter:0.4in,"
        "column-rule:(paint:(r:180,g:70,b:40),width:0.5pt)){Words}\n"
        "\\page(q,width:5in,height:3in){\\frame(f,x:0.5in,y:0.5in,width:4in,height:2in,"
        "columns:3,gutter:0.3in,inset:0.1in,column-rule:(paint:(r:0,g:0,b:255),dash:[3pt,2pt])){"
        "\\block(span:all){Head}\n\nOne.\n\n\\block(break-before:column){Two.\\newline()Two.}\n\n"
        "\\block(break-before:column){Three.}\n\n\\block(span:all){Middle}\n\nAlone.}}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    composed_destroy(&c);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    /* The paginate's one column holds its text: no rule. The frame's first band rules both its
     * gutters, dashed; its last, one column, none. */
    CHECK(scene_occurrences(&out[1], ".705882353 .274509804 .156862745 RG") == 0 &&
          scene_occurrences(&out[0], "stroke=\"#b44628\"") == 0);
    CHECK(scene_occurrences(&out[0], "stroke=\"#0000ff\"") == 2 &&
          scene_occurrences(&out[0], "stroke-dasharray=\"0.041666667 0.027777778\"") == 2);
    /* The gutters' middles: 0.6in plus one and two columns of 3.2in / 3 and half and one and a
     * half gutters; both from the band's top, below the heading, to its foot, the second column's
     * second line's, above the middle heading. */
    const double want[2] = {0.6 + 3.2 / 3 + 0.15, 0.6 + 6.4 / 3 + 0.45};
    const char *at = out[0].data;
    double top = 0, foot = 0;
    for (int k = 0; k < 2; ++k)
    {
        at = strstr(at, "stroke=\"#0000ff\"");
        CHECK(at);
        const char *d = at;
        while (d > (const char *)out[0].data && strncmp(d, " d=\"M ", 6))
        {
            --d;
        }
        double x0, y0, x1, y1;
        CHECK(sscanf(d + 6, "%lf %lf L %lf %lf", &x0, &y0, &x1, &y1) == 4);
        CHECK(fabs(x0 - want[k]) < 1e-6 && fabs(x1 - want[k]) < 1e-6);
        CHECK(k == 0 || (y0 == top && y1 == foot));
        top = y0;
        foot = y1;
        ++at;
    }
    CHECK(top > 0.6 + 0.2 && foot > top + 0.3 && foot < 1.3);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    puts("PASS column rules: in each band of columns, beside columns holding its lines, from its "
         "top to its last line's foot, dashed; none across a span band or beside an empty column");
    return true;
}

/* The pages of a publication's document, made anew or from those of another. */
static litryn_result body_make(const composed *c, litryn_allocator a, const litryn_page_body *last,
                               bool verify, litryn_page_body_work *work, litryn_page_body **out)
{
    litryn_page_body_request request = {.scratch = a,
                                        .store = a,
                                        .scene = litryn_native_publication_scene(c->publication),
                                        .limits = svg_limits(),
                                        .last = last,
                                        .verify = verify};
    request.limits.glyph_runs = true;
    return litryn_page_body_make(&request, work, out);
}

/* What page `page` paints: the outlines' definitions are the first segment, the pictures' come
 * next, then each page's section and paint. */
static const litryn_section_segment *body_paint(const litryn_page_body *b, size_t page)
{
    return ((litryn_section_segment *const *)b->segments.data)[2 * page + 2 + b->pictures.length];
}

static bool body_is(const litryn_page_body *b, const litryn_vector *bytes)
{
    litryn_vector whole;
    CHECK(page_body_bytes(b, litryn_allocator_system(), &whole) == LITRYN_OK);
    CHECK(whole.length == bytes->length && !memcmp(whole.data, bytes->data, bytes->length));
    litryn_vector_destroy(&whole);
    return true;
}

/* Made from the last body, a page of the same paint is that one's very segment, and another is
 * painted as it would be alone, every number of its clips and masks counted from its own first. A
 * body whose glyphs are in another form gives nothing, nor does one of glyphs of the same numbers
 * in fonts of other files, which are called by those files' numbers. */
static bool composed_page_bodies(litryn_font_opentype *fonts)
{
#define KEYED_DOCUMENT(clip_width) \
    COMPOSED_HEAD \
    "\\let(cut:\\subtract{\n" \
    "  \\rectangle(width:2in,height:2in)\n" \
    "  \\ellipse(x:1in,y:1in,width:2in,height:2in)\n" \
    "})\n" \
    "\\artwork(art){\\rectangle(x:0in,y:0in,width:1in,height:1in," \
    "fill:(r:0,g:0,b:0))}\n" \
    "\\story(s,through:[f]){One.}\n" \
    "\\story(t,through:[e]){Two.}\n" \
    "\\page(p,width:6in,height:9in){\n" \
    "  \\group(clip:cut,mask:art){\\frame(f,x:0in,y:0in,width:2in,height:2in)}\n" \
    "}\n" \
    "\\page(q,width:6in,height:9in){\n" \
    "  \\group(mask:art,clip:\\ellipse(width:" clip_width ",height:2in)){" \
    "\\frame(e,x:0in,y:0in,width:2in,height:2in)}\n" \
    "}\n"
    static const char *const sources[3] = {KEYED_DOCUMENT("2in"), KEYED_DOCUMENT("2in"),
                                           KEYED_DOCUMENT("3in")};
#undef KEYED_DOCUMENT
    const litryn_allocator system = litryn_allocator_system();
    litryn_record_ids ids = {0};
    composed c[3] = {{.ids = &ids}, {.ids = &ids}, {.ids = &ids}};
    litryn_page_body *made[3] = {NULL};
    litryn_vector whole[3];
    litryn_page_body_work work;
    for (size_t k = 0; k < 3; ++k)
    {
        CHECK(composed_create(&c[k], sources[k], fonts, system));
        CHECK(body_make(&c[k], system, NULL, true, &work, &made[k]) == LITRYN_OK &&
              work.painted == 2 && !work.copied_lines && work.drawn_lines == 2);
        CHECK(page_body_bytes(made[k], system, &whole[k]) == LITRYN_OK);
        CHECK(!made[k]->blank && made[k]->states.length == 2);
    }
    CHECK(body_is(made[1], &whole[0]) && (whole[2].length != whole[0].length ||
                                          memcmp(whole[2].data, whole[0].data, whole[0].length)));
    CHECK(scene_occurrences(&whole[2], "litryn-mask-0_1\"") == 1 &&
          scene_occurrences(&whole[2], "litryn-mask-1_1\"") == 1 &&
          scene_occurrences(&whole[2], "id=\"litryn-clip-1_1\"") == 1 &&
          !scene_occurrences(&whole[2], "litryn-mask-1_2"));
    for (size_t k = 1; k < 3; ++k)
    {
        litryn_page_body *beside = NULL;
        CHECK(body_make(&c[k], system, made[0], false, &work, &beside) == LITRYN_OK &&
              work.painted == 2 && body_is(beside, &whole[k]));
        CHECK(body_paint(beside, 0) == body_paint(made[0], 0) &&
              (body_paint(beside, 1) == body_paint(made[0], 1)) == (k == 1) &&
              beside->definitions == made[0]->definitions);
        litryn_page_body_drop(beside);
    }
    /* Tinos numbers its glyphs alike in every style. */
    const litryn_font_resources *held = litryn_font_opentype_resources(fonts);
    litryn_font_resource files[4];
    for (size_t i = 0; i < 4; ++i)
    {
        CHECK(litryn_font_resources_get(held, litryn_font_resources_namespace(held), (i ^ 1u) + 1,
                                        &files[i]) == LITRYN_OK);
    }
    test_allocator_state memory = {0};
    litryn_font_opentype *others = NULL;
    composed other = {.ids = &ids};
    CHECK(litryn_font_opentype_create(test_allocator_make(&memory), 2, "Tinos", 5, files,
                                      (litryn_font_resource_limits){4, 4000000, 8000000},
                                      &others) == LITRYN_OK &&
          composed_create(&other, sources[0], others, system));
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_page_body_request request = {
            .scratch = system,
            .store = system,
            .scene = litryn_native_publication_scene(k ? other.publication : c[0].publication),
            .limits = svg_limits()};
        request.limits.glyph_runs = k == 1;
        litryn_vector alone;
        litryn_text_svg_work svg;
        CHECK(scene_svg(request.scene, system, request.limits, &alone, &svg) == LITRYN_OK);
        CHECK(alone.length != whole[0].length || memcmp(alone.data, whole[0].data, alone.length));
        request.last = made[0];
        litryn_page_body *beside = NULL;
        CHECK(litryn_page_body_make(&request, &work, &beside) == LITRYN_OK && work.painted == 2 &&
              !work.copied_lines && body_is(beside, &alone));
        CHECK(beside->glyphs.length == made[0]->glyphs.length &&
              !memcmp(beside->glyphs.data, made[0]->glyphs.data,
                      beside->glyphs.length * beside->glyphs.element_size) == (k == 0));
        litryn_page_body_drop(beside);
        litryn_vector_destroy(&alone);
    }
    composed_destroy(&other);
    litryn_font_opentype_destroy(others);
    CHECK(!memory.live_count);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_page_body_drop(made[k]);
        litryn_vector_destroy(&whole[k]);
        composed_destroy(&c[k]);
    }
    puts("PASS page bodies: a page painted as before that one's, clips and masks numbered on each "
         "page; nothing from glyphs in another form or in fonts of other files");
    return true;
}

#if LITRYN_NATIVE_RASTER
/* A body made from the last one is the one made from nothing, whatever an edit changed of its
 * pages: their places in a spread, the pictures they place, how many there are, whether there is
 * any text; and a page that shows what one of the last did has that one's very paint. */
static bool composed_bodies_follow(litryn_font_opentype *fonts)
{
#define FOLLOWED(name, what) "\\page(" name ",width:6in,height:9in){" what "}\n"
#define FRAMED "\\frame(f,x:0in,y:0in,width:2in,height:2in)"
#define BOXED "\\rectangle(x:1in,y:4in,width:1in,height:1in,fill:black)"
#define PICTURED "\\image(\"images/one.png\",x:1in,y:1in,width:2in)"
#define WORDS_IN "\\story(s,through:[f]){One.}\n"
    static const char *const sources[] = {
        COMPOSED_HEAD WORDS_IN FOLLOWED("p", FRAMED) FOLLOWED("q", BOXED),
        COMPOSED_HEAD WORDS_IN "\\spread{" FOLLOWED("p", FRAMED) FOLLOWED("q", BOXED) "}\n",
        COMPOSED_HEAD WORDS_IN FOLLOWED("p", FRAMED) FOLLOWED("q", BOXED PICTURED),
        COMPOSED_HEAD WORDS_IN FOLLOWED("p", FRAMED PICTURED) FOLLOWED("q", BOXED PICTURED),
        COMPOSED_HEAD WORDS_IN FOLLOWED("p", FRAMED PICTURED) FOLLOWED("r", PICTURED)
            FOLLOWED("q", BOXED PICTURED),
        COMPOSED_HEAD FOLLOWED("q", BOXED PICTURED),
        COMPOSED_HEAD FOLLOWED("q", BOXED),
        COMPOSED_HEAD WORDS_IN FOLLOWED("q", BOXED) FOLLOWED("p", FRAMED),
        COMPOSED_HEAD,
    };
#undef WORDS_IN
#undef PICTURED
#undef BOXED
#undef FRAMED
#undef FOLLOWED

    enum
    {
        COUNT = sizeof(sources) / sizeof(*sources)
    };

    /* From each to the next, and back: the pages whose paint stays. An object's paint says which
     * of the document's it is, so one more on an earlier page changes it. */
    static const size_t stay[2][COUNT - 1] = {{2, 1, 0, 1, 0, 0, 1, 0}, {2, 1, 0, 1, 0, 0, 1, 0}};
    const litryn_allocator system = litryn_allocator_system();
    litryn_record_ids ids = {0};
    composed c[COUNT];
    litryn_page_body *made[COUNT] = {NULL};
    litryn_vector whole[COUNT];
    litryn_page_body_work work;
    for (size_t k = 0; k < COUNT; ++k)
    {
        c[k] = (composed){.ids = &ids, .pictured = true};
        CHECK(composed_create(&c[k], sources[k], fonts, system));
        CHECK(body_make(&c[k], system, NULL, true, &work, &made[k]) == LITRYN_OK);
        CHECK(page_body_bytes(made[k], system, &whole[k]) == LITRYN_OK);
        CHECK(made[k]->states.length == work.painted &&
              scene_occurrences(&whole[k], "<section data-page=") == work.painted);
    }
    CHECK(scene_occurrences(&whole[1], " data-spread=\"") == 2 &&
          scene_occurrences(&whole[2], "<symbol id=") == 1 &&
          scene_occurrences(&whole[3], "<symbol id=") == 1 &&
          !scene_occurrences(&whole[6], "<symbol id=") &&
          !scene_occurrences(&whole[6], "<path id="));
    bool right = true;
    for (size_t back = 0; back < 2; ++back)
    {
        for (size_t k = 0; k + 1 < COUNT; ++k)
        {
            const size_t now = back ? k : k + 1;
            litryn_page_body *beside = NULL;
            CHECK(body_make(&c[now], system, made[back ? k + 1 : k], false, &work, &beside) ==
                      LITRYN_OK &&
                  body_is(beside, &whole[now]));
            const litryn_page_body *last = made[back ? k + 1 : k];
            size_t kept = 0;
            for (size_t page = 0; page < beside->states.length; ++page)
            {
                for (size_t was = 0; was < last->states.length; ++was)
                {
                    kept += body_paint(beside, page) == body_paint(last, was);
                }
            }
            if (kept != stay[back][k])
            {
                fprintf(stderr, "source %zu %s: %zu pages' paint stays, not %zu\n", now,
                        back ? "after the next" : "after the last", kept, stay[back][k]);
                right = false;
            }
            litryn_page_body_drop(beside);
        }
    }
    CHECK(right);
    for (size_t k = 0; k < COUNT; ++k)
    {
        litryn_page_body_drop(made[k]);
        litryn_vector_destroy(&whole[k]);
        composed_destroy(&c[k]);
    }
    puts("PASS page bodies: the same from the last one as from nothing, across spreads, pictures, "
         "pages put in and taken out, and documents without text or pages");
    return true;
}
#endif

/* A page's paint says nothing of the pages before it: an underline names its line's place on its
 * page and a frame's box is numbered from the page's first, so one line and one box more on the
 * first page leave the second as it was painted. */
static bool composed_pages_apart(litryn_font_opentype *fonts)
{
#define APART_DOCUMENT(words, fill) \
    COMPOSED_HEAD \
    "\\story(s,through:[f]){" words "}\n" \
    "\\story(t,through:[e]){Two \\underline{lined} words.}\n" \
    "\\page(p,width:6in,height:9in){" \
    "\\frame(f,x:0in,y:0in,width:2in,height:2in" fill ")}\n" \
    "\\page(q,width:6in,height:9in){" \
    "\\frame(e,x:0in,y:0in,width:2in,height:2in,fill:(r:200,g:0,b:0))}\n"
    static const char *const sources[2] = {
        APART_DOCUMENT("One.", ""), APART_DOCUMENT("One.\\newline()More.", ",fill:(r:0,g:0,b:90)")};
#undef APART_DOCUMENT
    const litryn_allocator system = litryn_allocator_system();
    litryn_record_ids ids = {0};
    composed c[2] = {{.ids = &ids}, {.ids = &ids}};
    litryn_page_body *made[2] = {NULL};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_page_body_work work;
        litryn_vector bytes;
        CHECK(composed_create(&c[k], sources[k], fonts, system));
        CHECK(body_make(&c[k], system, made[0], false, &work, &made[k]) == LITRYN_OK &&
              page_body_bytes(made[k], system, &bytes) == LITRYN_OK);
        CHECK(scene_occurrences(&bytes, "<path data-rule=\"1 0 ") == 1 &&
              scene_occurrences(&bytes, "<path data-graphic=\"1 0 ") == k + 1);
        litryn_vector_destroy(&bytes);
    }
    CHECK(body_paint(made[1], 0) != body_paint(made[0], 0) &&
          body_paint(made[1], 1) == body_paint(made[0], 1));
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_page_body_drop(made[k]);
        composed_destroy(&c[k]);
    }
    puts("PASS pages apart: a line and a box more on one page leave the next page's paint");
    return true;
}

/* A scene reads its texts' lines by the run, never a line of them: one with three times the lines
 * on its page takes as many visits, with a header beside its text or none. The bounds its two
 * indexes are charged with, by the record, are apart. */
static bool composed_scene_visits(litryn_font_opentype *fonts)
{
    static const char words[] = "Words enough for one of the lines of this text. ";
    for (size_t headed = 0; headed < 2; ++headed)
    {
        size_t visits[2] = {0};
        size_t lines[2] = {0};
        for (size_t k = 0; k < 2; ++k)
        {
            char text[4096];
            size_t n = (size_t)snprintf(text, sizeof(text),
                                        COMPOSED_HEAD "\\paginate(p,width:6in,height:9in,margin:1in"
                                                      "%s){",
                                        headed ? ",header:{A header}" : "");
            for (size_t i = 0; i < (k ? 40 : 10); ++i)
            {
                n += (size_t)snprintf(text + n, sizeof(text) - n, "%s", words);
            }
            n += (size_t)snprintf(text + n, sizeof(text) - n, "}\n");
            CHECK(n < sizeof(text));
            composed c = {.queries = LITRYN_PUBLICATION_QUERIES_ELSEWHERE};
            CHECK(composed_create(&c, text, fonts, litryn_allocator_system()));
            litryn_native_scene_view v;
            litryn_inspection_view shown;
            litryn_inspection_work work;
            CHECK(litryn_native_scene_get(litryn_native_publication_scene(c.publication), &v) ==
                      LITRYN_OK &&
                  litryn_native_inspection_get(v.inspection, &shown, &work) == LITRYN_OK);
            CHECK(shown.pages == 1 && v.story_count == 1 + headed && v.run_count == 1 + headed);
            visits[k] = v.visits - litryn_native_edit_construction(v.interaction) - work.visits;
            lines[k] = v.line_count - headed;
            composed_destroy(&c);
        }
        CHECK(lines[0] > 4 && lines[1] > 3 * lines[0]);
        if (visits[0] != visits[1])
        {
            fprintf(stderr, "%zu and %zu lines: %zu and %zu visits\n", lines[0], lines[1],
                    visits[0], visits[1]);
        }
        CHECK(visits[0] == visits[1]);
    }
    puts("PASS scene visits: as many for three times the lines on a page");
    return true;
}

/* The editor's paint of one page, and the texts its lines are given. */
typedef struct painted_lines
{
    litryn_vector paint;
    litryn_text_svg_painted_line lines[64];
    size_t count;
    /* The lines' texts of another paint, that of line `wrong`, if any, another's: its bytes, or
     * else its head. */
    const struct painted_lines *from;
    size_t wrong;
    bool head;
} painted_lines;

static litryn_result lines_page(void *user, const litryn_text_svg_painted_page *page)
{
    painted_lines *p = user;
    if (page->page || page->line_count > sizeof(p->lines) / sizeof(*p->lines))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(p->lines, page->lines, page->line_count * sizeof(*p->lines));
    p->count = page->line_count;
    return litryn_vector_append(&p->paint, page->paint, page->paint_length);
}

static bool lines_text(void *user, litryn_u64 name, litryn_text_svg_line_text *out)
{
    const painted_lines *p = user;
    for (size_t k = 0; k < p->from->count; ++k)
    {
        const litryn_text_svg_painted_line *line = &p->from->lines[k];
        if (line->name == name)
        {
            const litryn_text_svg_painted_line *text =
                k == p->wrong && !p->head ? &p->from->lines[!k] : line;
            *out = (litryn_text_svg_line_text){.bytes = (const unsigned char *)p->from->paint.data +
                                                        text->start,
                                               .length = text->end - text->start,
                                               .head = line->head};
            out->head.x += k == p->wrong && p->head;
            return true;
        }
    }
    return false;
}

static bool lines_same(const painted_lines *a, const painted_lines *b)
{
    bool same = a->count == b->count;
    for (size_t k = 0; same && k < a->count; ++k)
    {
        const litryn_text_svg_painted_line *x = &a->lines[k];
        const litryn_text_svg_painted_line *y = &b->lines[k];
        same = x->name == y->name && x->start == y->start && x->end == y->end &&
               x->head.x == y->head.x && x->head.y == y->head.y && x->head.right == y->head.right &&
               x->head.bottom == y->head.bottom && x->head.cluster == y->head.cluster &&
               x->head.logical == y->head.logical && x->head.draws == y->head.draws &&
               x->head.shaded == y->head.shaded;
    }
    return same;
}

static litryn_result lines_paint(const litryn_native_scene *scene, litryn_allocator a, bool verify,
                                 painted_lines *p, size_t *copied)
{
    litryn_text_svg_limits limits = svg_limits();
    limits.glyph_runs = true;
    litryn_text_svg_paging paging = {.page = lines_page,
                                     .line = p->from ? lines_text : NULL,
                                     .user = p,
                                     .verify_copies = verify};
    litryn_text_svg_work work;
    const size_t page = 0;
    litryn_result r = litryn_vector_init(&p->paint, a, 1, 1);
    r = r == LITRYN_OK ? litryn_native_scene_svg_pages(scene, a, limits, &page, 1, &work, &paging)
                       : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&p->paint);
    }
    *copied = paging.copied_lines;
    return r;
}

/* A line's glyph run text does not depend on where the line stands, so the text its records were
 * given before is written as it is: the same bytes as formatting them, which verify does all the
 * same, refusing another line's text or head. One run holds both frames' lines, each line's header
 * relative to its own frame's run. */
static bool composed_line_copies(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){One two three four five six seven eight nine ten "
                      "eleven twelve thirteen.}\n"
                      "\\story(t,through:[g]){Alpha beta gamma delta epsilon zeta eta theta "
                      "iota kappa lambda mu.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:0in,width:1.5in,height:3in)\n"
                      "  \\frame(g,x:3in,y:0in,width:1.5in,height:3in)\n"
                      "}\n";
    litryn_record_ids ids = {0};
    composed c = {.ids = &ids};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK && view.line_count >= 4 &&
          view.line_count <= 64 && view.story_count == 2);
    const litryn_allocator system = litryn_allocator_system();
    size_t copied = 0;
    painted_lines cold = {.wrong = SIZE_MAX};
    CHECK(lines_paint(scene, system, false, &cold, &copied) == LITRYN_OK && !copied &&
          cold.count == view.line_count);
    CHECK(scene_occurrences(&cold.paint, "<g data-lines=\"") == 1);
    for (size_t l = 0; l < cold.count; ++l)
    {
        CHECK(cold.lines[l].name && cold.lines[l].end > cold.lines[l].start &&
              cold.lines[l].head.draws > 0 && !cold.lines[l].head.shaded);
    }
    /* Both frames' first lines are line 0 of their runs, so the run restarts its bases. */
    CHECK(scene_occurrences(&cold.paint, ";0,") >= 1);
    for (int verify = 0; verify < 2; ++verify)
    {
        painted_lines p = {.from = &cold, .wrong = SIZE_MAX};
        CHECK(lines_paint(scene, system, verify, &p, &copied) == LITRYN_OK &&
              copied == (verify ? 0 : cold.count) && lines_same(&p, &cold));
        CHECK(p.paint.length == cold.paint.length &&
              !memcmp(p.paint.data, cold.paint.data, cold.paint.length));
        litryn_vector_destroy(&p.paint);
    }
    for (int head = 0; head < 2; ++head)
    {
        painted_lines p = {.from = &cold, .wrong = 1, .head = head};
        CHECK(lines_paint(scene, system, true, &p, &copied) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* Every allocation failure refuses and leaves nothing behind. */
    for (size_t attempt = 1;; ++attempt)
    {
        test_allocator_state memory = {0};
        memory.fail_on_attempt = attempt;
        painted_lines p = {.from = &cold, .wrong = SIZE_MAX};
        const litryn_result r =
            lines_paint(scene, test_allocator_make(&memory), false, &p, &copied);
        if (r == LITRYN_OK)
        {
            CHECK(p.paint.length == cold.paint.length &&
                  !memcmp(p.paint.data, cold.paint.data, cold.paint.length));
            litryn_vector_destroy(&p.paint);
            CHECK(memory.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && memory.live_count == 0 && attempt < 4096);
    }
    litryn_vector_destroy(&cold.paint);
    composed_destroy(&c);
    puts("PASS line copies: the same paint as formatting, refused when wrong under verify, one run "
         "across frames");
    return true;
}

/* A standalone page after an earlier page with rules keeps its own. */
static bool composed_standalone_rules(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\story(s,through:[f]){\\strike{First page}}\n"
        "\\story(t,through:[g]){\\strike{Second page}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n"
        "\\page(q,width:6in,height:9in){\\frame(g,x:1in,y:1in,width:4in,height:1in)}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    for (size_t page = 0; page < 2; ++page)
    {
        litryn_vector svg;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), page, svg_limits(),
                                           &svg, &work) == LITRYN_OK);
        CHECK(work.rules == 1 && scene_occurrences(&svg, "<path data-rule=") == 1);
        litryn_vector_destroy(&svg);
    }
    composed_destroy(&c);
    puts("PASS a standalone page paints its own rules, whatever came before it");
    return true;
}

/* Brackets repeat with a flow body: past the paint record limit a publication refuses whole,
 * and just under it paints. Each effect group is an OPEN and a CLOSE on every occurrence. */
static litryn_result composed_flow_records(litryn_font_opentype *fonts, unsigned groups)
{
    char source[65536];
    /* The groups repeat on every page as a decoration does. */
    size_t used = (size_t)snprintf(source, sizeof(source),
                                   COMPOSED_HEAD "\\style(next,break-before:page)\n"
                                                 "\\artwork(band){\n");
    for (unsigned i = 0; i < groups; ++i)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, "%s",
                                 "\\group(x:1in,y:0in){}\n");
    }
    /* Thirty-two pages: each paragraph after the first starts one. */
    used += (size_t)snprintf(source + used, sizeof(source) - used,
                             "}\n"
                             "\\paginate(f,decorations:[band]){x");
    for (unsigned i = 1; i < 32; ++i)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, "\n\n\\block(next){x}");
    }
    snprintf(source + used, sizeof(source) - used, "}\n");
    composed c = {0};
    const unsigned counts[] = {32};
    const litryn_publishing_occurrences sized = {.counts = counts, .count = 1};
    if (!create(&c.f, source, 0) ||
        litryn_publishing_build_libraries(litryn_allocator_system(), c.f.source, source_id,
                                          c.f.authored, &sized, NULL, &c.graph) != LITRYN_OK ||
        !c.graph.result)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_publication_request q = {.document = document_request(&c.f),
                                           .syntax = c.f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 113,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = c.graph.result;
    litryn_native_publication_report report;
    const litryn_result r =
        litryn_native_publication_create(litryn_allocator_system(), &q, &c.publication, &report);
    composed_destroy(&c);
    return r;
}

static bool composed_records_have_no_ceiling(litryn_font_opentype *fonts)
{
    /* 32 occurrences of 2 records per group: 300 groups are 19,200 records, past the former
     * 16,384 (DEVELOPMENT "No artificial limits"). */
    CHECK(composed_flow_records(fonts, 255) == LITRYN_OK);
    CHECK(composed_flow_records(fonts, 300) == LITRYN_OK);
    puts("PASS paint records: a publication of any number of records composes");
    return true;
}

/* The storage budget sees every form a PDF holds, not only the stream being written: the reported
 * peak covers what was really live, and is enough, and one byte less is not. */
/* Every allocation a tagged PDF makes fails cleanly and leaves its outputs as they were. */
static bool composed_tagged_failures(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\artwork(mark){\\rectangle(x:0in,y:0in,width:1in,"
                      "height:1in,fill:(r:1,g:2,b:3))}\n"
                      "\\story(s,through:[f]){\\heading(level: 1){A heading}\n\n"
                      "Words\\footnote{A note.} with \\link(\"https://example.org/a b\"){a "
                      "link that goes on long enough to wrap around the end of this narrow frame} "
                      "and \\link(mark-figure){one \\format(language: de){inside}}, then "
                      "\\ref(mark-figure).\n"
                      "\n"
                      "\\list(kind: numbered){\\item{One.\n"
                      "\\list{\\item{Nested.}}}\\item{Two.}}\n"
                      "\n"
                      "\\figure(mark-figure){\\group(width:1in,height:1in,alt:\"A "
                      "square\"){\\mark}\\caption{Its caption.}}}\n"
                      "\\page(p,width:6in,height:9in){\\group(opacity:50%){"
                      "\\frame(f,x:1in,y:1in,width:2in,height:7in)}}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    test_allocator_state memory = {0};
    litryn_vector held;
    litryn_text_svg_work done;
    CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, svg_limits(), &held, &done) ==
          LITRYN_OK);
    const size_t sites = memory.attempts;
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_vector sentinel = held;
        litryn_text_svg_work observed = {.glyphs = 937};
        CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, svg_limits(), &sentinel,
                              &observed) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(sentinel.data == held.data && observed.glyphs == 937 && memory.live_count == live &&
              !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    litryn_vector_destroy(&held);
    /* The budget it reports is exact, with all of the structure in it. */
    counting_allocator counted = {0};
    const litryn_allocator counting = {&counted, counting_allocate, counting_release};
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf_whole(scene, counting, NULL, svg_limits(), &pdf, &work) == LITRYN_OK);
    litryn_vector objects;
    CHECK(pdf_streams_expand(pdf.data, pdf.length, &objects));
    CHECK(scene_occurrences(&objects, "/S /Link") >= 3 &&
          scene_occurrences(&objects, "/S /Figure") == 1);
    /* A bookmark, a footnote's Note and a Span are in it too. */
    CHECK(scene_occurrences(&objects, "/Type /Outlines ") == 1 &&
          scene_occurrences(&objects, "/S /Note ") == 1 &&
          scene_occurrences(&objects, "/S /Span ") == 1);
    litryn_vector_destroy(&objects);
    CHECK(counted.peak <= work.peak_bytes);
    litryn_text_svg_limits exact = svg_limits();
    exact.storage_bytes = work.peak_bytes - 1;
    litryn_vector again;
    litryn_text_svg_work observed;
    CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, exact, &again, &observed) ==
          LITRYN_ERROR_LIMIT);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a tagged PDF fails cleanly at every allocation and within its budget");
    return true;
}

static bool composed_form_budget(litryn_font_opentype *fonts)
{
    char source[65536];
    size_t used = (size_t)snprintf(source, sizeof(source), COMPOSED_HEAD);
    used += (size_t)snprintf(source + used, sizeof(source) - used,
                             "\\let(lens:\\ellipse(width:2in,height:2in))\n"
                             "\\page(p,width:6in,height:9in){\n");
    for (unsigned i = 0; i < 20; ++i)
    {
        used +=
            (size_t)snprintf(source + used, sizeof(source) - used, "%s", "  \\group(opacity:50%){");
        for (unsigned k = 0; k < 20; ++k)
        {
            used += (size_t)snprintf(source + used, sizeof(source) - used,
                                     "\\lens(x:%uin,y:%uin,fill:(r:1,g:2,b:3))", i % 5, k % 7);
        }
        used += (size_t)snprintf(source + used, sizeof(source) - used, "}\n");
    }
    CHECK(used + 4 < sizeof(source));
    strcpy(source + used, "}\n");
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    counting_allocator counted = {0};
    const litryn_allocator counting = {&counted, counting_allocate, counting_release};
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf_whole(scene, counting, NULL, svg_limits(), &pdf, &work) == LITRYN_OK);
    litryn_vector objects;
    CHECK(pdf_streams_expand(pdf.data, pdf.length, &objects));
    CHECK(scene_occurrences(&objects, "/S /Transparency") == 20);
    litryn_vector_destroy(&objects);
    if (counted.peak > work.peak_bytes)
    {
        fprintf(stderr, "held %zu bytes, reported %zu\n", counted.peak, work.peak_bytes);
        return false;
    }
    litryn_text_svg_limits exact = svg_limits();
    exact.storage_bytes = work.peak_bytes;
    litryn_vector again;
    litryn_text_svg_work observed;
    CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, exact, &again, &observed) ==
          LITRYN_OK);
    CHECK(again.length == pdf.length && !memcmp(again.data, pdf.data, pdf.length));
    litryn_vector_destroy(&again);
    exact.storage_bytes = work.peak_bytes - 1;
    CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, exact, &again, &observed) ==
          LITRYN_ERROR_LIMIT);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a PDF's transparency forms count against its storage budget");
    return true;
}

/* One tall page of short lines. The writer has room for a page of line and rule units and
 * the glyphs of one line, including its runs and overlap checks. */
static bool composed_line_order_budget(litryn_font_opentype *fonts)
{
    static const char line[] = "A page of short lines needs room to order one line.";
    static const char head[] = COMPOSED_HEAD "\\story(s,through:[f]){";
    static const char tail[] =
        "}\n\\page(p,width:8in,height:80in){\\frame(f,x:1in,y:1in,width:6in,height:78in)}\n";

    enum
    {
        LINES = 180
    };

    char source[sizeof(head) + LINES * (sizeof(line) + 1) + sizeof(tail)];
    memcpy(source, head, sizeof(head) - 1);
    size_t at = sizeof(head) - 1;
    for (size_t i = 0; i < LINES; ++i)
    {
        if (i)
        {
            source[at++] = '\n';
            source[at++] = '\n';
        }
        memcpy(source + at, line, sizeof(line) - 1);
        at += sizeof(line) - 1;
    }
    memcpy(source + at, tail, sizeof(tail));
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK && view.line_count == LINES);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    CHECK(work.glyphs == LINES * (sizeof(line) - 1));
    CHECK(work.peak_bytes <= 2 * 1024 * 1024);
    /* Each glyph writes its code. The TJ delimiters belong to the sequence of codes. */
    printf("PDF of %zu glyphs on one page of short lines takes %zu bytes and %zu appends\n",
           work.glyphs, work.peak_bytes, work.appends);
    CHECK(work.appends >= work.glyphs && work.appends < 3 * work.glyphs);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    return true;
}

/* A letter has one outline however its text came to the font: by its own name, in place of a
 * family there is not, or as the nearest to a weight the family has not. */
static bool composed_outline_once(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){a\\format(font-family:\"Nowhere\"){a}"
                      "\\format(font-weight:300){a}}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:1in,y:1in,width:2in,height:1in)\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    for (unsigned runs = 0; runs < 2; ++runs)
    {
        litryn_text_svg_limits limits = svg_limits();
        limits.glyph_runs = runs;
        litryn_vector svg;
        litryn_text_svg_work work;
        CHECK(scene_svg(scene, litryn_allocator_system(), limits, &svg, &work) == LITRYN_OK);
        CHECK(work.glyphs == 3 && work.outlines == 1 && scene_occurrences(&svg, "<path id=") == 1);
        litryn_vector_destroy(&svg);
    }
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(work.glyphs == 3 && work.outlines == 1);
    litryn_vector_destroy(&pdf);
    litryn_vector faces = {0};
    CHECK(litryn_native_scene_face_uses(scene, litryn_allocator_system(), &faces) == LITRYN_OK);
    CHECK(faces.length == 1 && *(const litryn_u64 *)faces.data == 1);
    litryn_vector_destroy(&faces);
    composed_destroy(&c);
    puts("PASS outlines: a letter's once, and its font's name once, whether the font was named, "
         "stands in or is the nearest");
    return true;
}

/* Only a page whose paint and reading orders differ needs the extents of its lines. */
static bool composed_reading_bounds(litryn_font_opentype *fonts)
{
    for (unsigned reverse = 0; reverse < 2; ++reverse)
    {
        char source[512];
        const int n =
            snprintf(source, sizeof(source),
                     "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
                     "\\document(style:basic,reading-order:[%s])\n"
                     "\\story(a,through:[top]){First.}\n\\story(b,through:[bottom]){Last.}\n"
                     "\\page(p,width:6in,height:9in){"
                     "\\frame(top,x:1in,y:1in,width:4in,height:1in)"
                     "\\frame(bottom,x:1in,y:4in,width:4in,height:1in)}\n",
                     reverse ? "b,a" : "a,b");
        CHECK(n > 0 && (size_t)n < sizeof(source));
        composed c = {0};
        CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
        const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, svg_limits(), &pdf, &work) ==
              LITRYN_OK);
        CHECK(work.glyphs && work.pdf_page_order_draws == (reverse ? work.glyphs : 0));
        /* Each of these letters and stops has one glyph. Its width uses the same cluster read. */
        CHECK(work.pdf_font_clusters == work.glyphs);
        litryn_vector_destroy(&pdf);
        composed_destroy(&c);
    }
    return true;
}

/* A PDF holds pages: a scene with none, plain or X-4, is refused, never written as anything
 * else. */
static bool composed_pdf_needs_pages(litryn_font_opentype *fonts)
{
    composed c = {0};
    CHECK(composed_create(&c, COMPOSED_HEAD, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    test_allocator_state memory = {0};
    litryn_vector kept = {.length = 937};
    litryn_text_svg_work work = {.glyphs = 937};
    CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, svg_limits(), &kept, &work) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), &(const int64_t){0}, svg_limits(),
                          &kept, &work) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(kept.length == 937 && !kept.data && work.glyphs == 937 && !memory.live_count);
    composed_destroy(&c);
    puts("PASS a scene with no pages is no PDF");
    return true;
}

/* A storage bound below the writer's peak refuses as a limit, the smallest included: the
 * scene's scratch tables (a story's display, links and destinations, each sized to at least one
 * entry) are held within the bound before anything is written. Every bound to 4 KiB is tried, and
 * past it every 509th. */
static bool composed_storage_sweep(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD "\\paginate(t,width:3in,height:2in){Plain words.}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, svg_limits(), &pdf, &work) ==
          LITRYN_OK);
    for (size_t storage = 1; storage < work.peak_bytes; storage += storage < 4096 ? 1 : 509)
    {
        litryn_text_svg_limits tight = svg_limits();
        tight.storage_bytes = storage;
        litryn_vector sentinel = pdf;
        CHECK(scene_pdf_whole(scene, litryn_allocator_system(), NULL, tight, &sentinel, &work) ==
                  LITRYN_ERROR_LIMIT &&
              sentinel.data == pdf.data);
    }
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS every storage bound below a PDF's peak refuses as a limit");
    return true;
}

/* A structure element names the page of its first content as /Pg, and that page's content by bare
 * MCIDs; its content on a later page is a marked-content reference naming that page (ISO 32000-1
 * 14.7.4.2). A paragraph across a page break holds both. */
static bool composed_marked_pages(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[a,b]){One paragraph long enough that it runs across "
                      "the break between its first page and the next one, word after word.}\n"
                      "\\page(p,width:3in,height:2in){\\frame(a,x:0.5in,y:0.5in,width:2in,"
                      "height:0.4in)}\n"
                      "\\page(q,width:3in,height:2in){\\frame(b,x:0.5in,y:0.5in,width:2in,"
                      "height:1in)}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    const unsigned char *data = pdf.data, *end = data + pdf.length;
    const unsigned char *element = pdf_streams_find(data, end, "<< /Type /StructElem /S /P ");
    CHECK(element);
    const unsigned char *close = pdf_streams_find(element, end, "\nendobj\n");
    const unsigned char *pg = pdf_streams_find(element, close, "/Pg ");
    const unsigned char *kids = pdf_streams_find(element, close, "/K [ 0 1 ");
    const unsigned char *later = pdf_streams_find(element, close, "<< /Type /MCR /Pg ");
    CHECK(close && pg && kids && later && pg < kids && kids < later);
    CHECK(strtoul((const char *)pg + 4, NULL, 10) != strtoul((const char *)later + 18, NULL, 10));
    CHECK(scene_occurrences(&pdf, "/Type /MCR ") < scene_occurrences(&pdf, "/MCID "));
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    puts("PASS a structure element names its first page once and that page's content by MCID");
    return true;
}

/* The bytes of row `row` of an uncompressed PDF's cross-reference stream (OUTPUT "PDF file
 * structure"), and the row's width; NULL when there is none. */
static unsigned char *xref_row(litryn_vector *pdf, size_t row, size_t *columns)
{
    const unsigned char *data = pdf->data, *end = data + pdf->length;
    const unsigned char *self = NULL;
    for (const unsigned char *at = data; (at = pdf_streams_find(at, end, "startxref\n")); ++at)
    {
        self = data + strtoul((const char *)at + 10, NULL, 10);
    }
    const unsigned char *w = self ? pdf_streams_find(self, end, "/W [1 ") : NULL;
    const unsigned char *rows = self ? pdf_streams_find(self, end, ">>\nstream\n") : NULL;
    if (!w || !rows)
    {
        return NULL;
    }
    *columns = 3 + strtoul((const char *)w + 6, NULL, 10);
    return (unsigned char *)rows + 10 + row * *columns;
}

/* The PDF file structure (OUTPUT "PDF file structure"): a document of some hundred objects that
 * are not streams packs them 128 to an object stream, the last one partly full, and indexes every
 * object in one cross-reference stream, compressed or not, by an independent reader
 * (pdf_streams_structure). An offset, a generation or a member's index changed is refused there.
 * Every allocation failing in turn, compressed and not, and output and storage short of what the
 * file takes, refuse with nothing changed. */
static bool composed_object_streams(litryn_font_opentype *fonts)
{
    litryn_vector source;
    CHECK(litryn_vector_init(&source, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    static const char head[] = COMPOSED_HEAD "\\paginate(t,width:4in,height:4in,margin:0.5in){\n";
    CHECK(litryn_vector_append(&source, head, sizeof(head) - 1) == LITRYN_OK);
    for (size_t n = 1; n <= 120; ++n)
    {
        char section[160];
        const int length = snprintf(
            section, sizeof(section),
            "\\heading{Section %zu}\n\nParagraph %zu, with \\emph{a word} and more.\n\n", n, n);
        CHECK(length > 0 && litryn_vector_append(&source, section, (size_t)length) == LITRYN_OK);
    }
    CHECK(litryn_vector_append(&source, "}\n", 3) == LITRYN_OK);
    composed c = {0};
    CHECK(composed_create(&c, source.data, fonts, litryn_allocator_system()));
    litryn_vector_destroy(&source);
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    for (unsigned plain = 0; plain < 2; ++plain)
    {
        litryn_text_svg_limits limits = svg_limits();
        limits.uncompressed = plain;
        test_allocator_state memory = {0};
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, limits, &pdf, &work) ==
              LITRYN_OK);
        const size_t sites = memory.attempts, live = memory.live_count;
        pdf_streams_file file;
        CHECK(pdf_streams_structure(pdf.data, pdf.length, &file));
        CHECK(file.packed > 2 * 128 && file.packed % 128 &&
              file.streams == (file.packed + 127) / 128 &&
              file.in_place + file.packed + 1 == file.size);
        if (plain)
        {
            /* Row 1 is the catalog's, in an object stream; the last row the cross-reference
             * stream's own, in place. */
            size_t columns = 0;
            unsigned char *row = xref_row(&pdf, file.size - 1, &columns);
            unsigned char *catalog = xref_row(&pdf, 1, &columns);
            CHECK(row && catalog && row[0] == 1 && catalog[0] == 2);
            const unsigned char *changes[3] = {row + columns - 3, row + columns - 1,
                                               catalog + columns - 1};
            for (size_t k = 0; k < 3; ++k)
            {
                unsigned char *byte = (unsigned char *)changes[k];
                *byte ^= 1;
                pdf_streams_file broken;
                CHECK(!pdf_streams_structure(pdf.data, pdf.length, &broken));
                *byte ^= 1;
            }
            CHECK(pdf_streams_structure(pdf.data, pdf.length, &file));
        }
        for (size_t i = 1; i <= sites; ++i)
        {
            memory.fail_on_attempt = memory.attempts + i;
            litryn_vector sentinel = pdf;
            litryn_text_svg_work observed = {.glyphs = 937};
            CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, limits, &sentinel,
                                  &observed) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(sentinel.data == pdf.data && observed.glyphs == 937 &&
                  memory.live_count == live && !memory.metadata_error);
            memory.fail_on_attempt = 0;
        }
        /* Output cut halfway, at the cross-reference stream, inside it and at its last byte. */
        const unsigned char *marker = NULL;
        for (const unsigned char *at = pdf.data;
             (at = pdf_streams_find(at, (unsigned char *)pdf.data + pdf.length, "startxref\n"));
             ++at)
        {
            marker = at;
        }
        CHECK(marker);
        const size_t xref = strtoul((const char *)marker + 10, NULL, 10);
        const size_t cuts[] = {pdf.length / 2, xref, xref + 40, pdf.length - 1};
        for (size_t k = 0; k < sizeof(cuts) / sizeof(*cuts); ++k)
        {
            litryn_text_svg_limits tight = limits;
            tight.output_bytes = cuts[k];
            litryn_vector sentinel = pdf;
            litryn_text_svg_work observed = {.glyphs = 937};
            CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, tight, &sentinel,
                                  &observed) == LITRYN_ERROR_LIMIT);
            CHECK(sentinel.data == pdf.data && observed.glyphs == 937 && memory.live_count == live);
        }
        litryn_text_svg_limits tight = limits;
        tight.storage_bytes = work.peak_bytes - 1;
        litryn_vector sentinel = pdf;
        CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, tight, &sentinel, &work) ==
              LITRYN_ERROR_LIMIT);
        CHECK(sentinel.data == pdf.data && memory.live_count == live);
        litryn_vector_destroy(&pdf);
        CHECK(!memory.live_count);
    }
    composed_destroy(&c);
    puts("PASS a PDF's objects that are not streams are packed 128 to an object stream and "
         "indexed by one cross-reference stream, compressed or not, every allocation failing");
    return true;
}

#endif
