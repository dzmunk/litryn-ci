/* Shadows and effects: their sources, alpha, text, ink, device pixels, places, masks and quota. */
#ifndef LITRYN_NATIVE_SCENE_EFFECT_CHECKS_H
#define LITRYN_NATIVE_SCENE_EFFECT_CHECKS_H

/* The same, refused only by memory (the kept effects' allocator failing). */
static bool composed_try(composed *c, const char *source, litryn_font_opentype *fonts)
{
    return composed_build(c, source, fonts, litryn_allocator_system(), false);
}

/* Base64 decoding of `n` characters, into `out` (its bytes returned). */
static size_t shade_base64(const char *in, size_t n, unsigned char *out)
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t used = 0;
    unsigned bits = 0, held = 0;
    for (size_t i = 0; i < n && in[i] != '='; ++i)
    {
        const char *at = strchr(table, in[i]);
        CHECK(at && *at);
        held = held << 6 | (unsigned)(at - table);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out[used++] = (unsigned char)(held >> bits);
            held &= (1u << bits) - 1;
        }
    }
    return used;
}

static uint32_t shade_be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* An effect's PNG's alpha, row by row, into `alpha`; its size in w, h. Read by PNG's rules here:
 * IHDR (8 bits, indexed), PLTE, tRNS, the IDATs' one stream inflated by core's inflater, each
 * row's filter undone, each index's alpha its tRNS entry. */
static void shade_png_alpha(const unsigned char *png, size_t n, unsigned char *alpha, uint32_t *w,
                            uint32_t *h)
{
    CHECK(n > 33 && !memcmp(png + 12, "IHDR", 4) && png[24] == 8 && png[25] == 3);
    *w = shade_be32(png + 16);
    *h = shade_be32(png + 20);
    unsigned char *z = malloc(n);
    CHECK(z);
    const unsigned char *trns = NULL;
    size_t z_length = 0, entries = 0;
    for (size_t at = 8; at + 12 <= n; at += 12 + shade_be32(png + at))
    {
        const size_t length = shade_be32(png + at);
        CHECK(at + 12 + length <= n);
        if (!memcmp(png + at + 4, "tRNS", 4))
        {
            trns = png + at + 8;
            entries = length;
        }
        else if (!memcmp(png + at + 4, "IDAT", 4))
        {
            memcpy(z + z_length, png + at + 8, length);
            z_length += length;
        }
    }
    const size_t line = (size_t)*w + 1;
    unsigned char *raw = malloc(line * *h);
    size_t written = 0;
    CHECK(trns && raw && litryn_pdf_inflate(z, z_length, raw, line * *h, &written) == LITRYN_OK &&
          written == line * *h);
    for (size_t y = 0; y < *h; ++y)
    {
        unsigned char *row = raw + y * line + 1;
        const unsigned char *above = y ? row - line : NULL;
        const unsigned type = row[-1];
        CHECK(type <= 4);
        for (size_t x = 0; x < *w; ++x)
        {
            const int a = x ? row[x - 1] : 0, b = above ? above[x] : 0;
            const int c = above && x ? above[x - 1] : 0;
            const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
            const int predicted = type == 0              ? 0
                                  : type == 1            ? a
                                  : type == 2            ? b
                                  : type == 3            ? (a + b) / 2
                                  : pa <= pb && pa <= pc ? a
                                  : pb <= pc             ? b
                                                         : c;
            row[x] = (unsigned char)(row[x] + predicted);
            CHECK(row[x] < entries);
            alpha[y * *w + x] = trns[row[x]];
        }
    }
    free(raw);
    free(z);
}

/* Shadows and glows (LANGUAGE §5): an outer scope with the group's opacity, the effects' images,
 * then its own scope; the PDF's soft masks equal the preview's PNG alpha byte for byte, smoothed;
 * a document without one is unchanged. */
static bool composed_shadow(litryn_font_opentype *fonts)
{
    static const char source[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Shadowed.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,y:1in,rotation:20deg,opacity:80%,blend:multiply,"
                      "shadow:(offset:(x:2mm,y:3mm),blur:2mm),glow:(paint:(r:255,g:200,b:0))){\n"
                      "    \\rectangle(x:0in,y:0in,width:2in,height:1in,fill:(r:30,g:80,b:200))\n"
                      "    \\group(opacity:50%){\\ellipse(x:1.5in,y:0.5in,width:1in,height:1in,"
                      "fill:black)}}\n"
                      "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    const litryn_native_scene *scene = litryn_native_publication_scene(c.publication);
    litryn_vector svg, pdf;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Two images, in the outer scope (opacity and blend) before the rotated inner one. */
    CHECK(scene_occurrences(&svg, "<svg data-image=") == 2 &&
          scene_occurrences(&svg, "data:image/png;base64,") == 2);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    const char *text = svg.data;
    const char *outer = strstr(text, "<g data-scope=\"1\" opacity=\"0.800000000\" "
                                     "style=\"mix-blend-mode:multiply\"><svg data-image=");
    const char *first = strstr(text, "<svg data-image=");
    CHECK(outer && first && outer < first);
    const char *second = strstr(first + 1, "<svg data-image=");
    CHECK(second && strstr(second, "</svg><g data-scope=\"1\" transform=\"matrix(") ==
                        strstr(second, "</svg>"));
    /* Each image's soft mask in the PDF, smoothed, equals its PNG's alpha. */
    CHECK(scene_occurrences(&pdf, "/Interpolate true") == 2);
    const char *png_at = text;
    const char *pdf_at = pdf.data;
    const char *pdf_end = (const char *)pdf.data + pdf.length;
    for (int image = 0; image < 2; ++image)
    {
        png_at = strstr(png_at, "data:image/png;base64,") + 22;
        const size_t n = strcspn(png_at, "\"");
        unsigned char *png = malloc(n);
        CHECK(png);
        const size_t bytes = shade_base64(png_at, n, png);
        uint32_t w, h;
        unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
        CHECK(alpha);
        shade_png_alpha(png, bytes, alpha, &w, &h);
        static const char mask[] = "/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter "
                                   "/FlateDecode /DecodeParms << /Predictor 15 /Colors 1 ";
        const char *found = NULL;
        for (const char *p = pdf_at; p + sizeof(mask) < pdf_end; ++p)
        {
            if (!memcmp(p, mask, sizeof(mask) - 1))
            {
                found = p;
                break;
            }
        }
        CHECK(found && !memcmp(strstr(found, ">> /Interpolate "), ">> /Interpolate true", 20));
        /* Its width and height before it; its samples read back (test_pdf_samples.h). */
        const char *head = found;
        while (memcmp(head, "/Width ", 7))
        {
            --head;
        }
        unsigned char *shown = NULL;
        uint32_t width = 0, height = 0;
        CHECK(pdf_samples_rgba(pdf.data, pdf.length, (const unsigned char *)head, &shown, &width,
                               &height) &&
              width == w && height == h);
        for (size_t k = 0; k < (size_t)w * h; ++k)
        {
            CHECK(shown[k * 4] == alpha[k]);
        }
        free(shown);
        /* Its image before it: the paint alone, one pixel of it (never decoded pixels), not
         * smoothed, the mask the PNG's own stream; read whole on the mask's grid, the PNG's
         * pixels. */
        const char *drawn = head - 17; /* Before the mask's own "/Subtype /Image ". */
        while (memcmp(drawn, "/Subtype /Image /Width ", 23))
        {
            --drawn;
        }
        static const char pixel[] = "/Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceRGB "
                                    "/BitsPerComponent 8 /SMask ";
        CHECK(!memcmp(drawn, pixel, sizeof(pixel) - 1));
        const unsigned char *paint = png + 41; /* PLTE's first entry. */
        CHECK(pdf_samples_rgba(pdf.data, pdf.length, (const unsigned char *)drawn, &shown, &width,
                               &height) &&
              width == w && height == h);
        for (size_t k = 0; k < (size_t)w * h; ++k)
        {
            CHECK(!memcmp(shown + k * 4, paint, 3) && shown[k * 4 + 3] == alpha[k]);
        }
        free(shown);
        bool soft = false;
        for (size_t k = 0; k < (size_t)w * h; ++k)
        {
            soft = soft || (alpha[k] && alpha[k] < 191);
        }
        CHECK(soft);
        pdf_at = found + sizeof(mask);
        free(alpha);
        free(png);
    }
    /* The PDF with every allocation failing in turn: refused, nothing left allocated. */
    test_allocator_state memory = {0};
    litryn_vector whole;
    CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, svg_limits(), &whole, &work) ==
          LITRYN_OK);
    const size_t sites = memory.attempts, live = memory.live_count;
    for (size_t i = 1; i <= sites; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_vector sentinel = whole;
        CHECK(scene_pdf_whole(scene, test_allocator_make(&memory), NULL, svg_limits(), &sentinel,
                              &work) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(sentinel.data == whole.data && memory.live_count == live && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    CHECK(sites > 4);
    litryn_vector_destroy(&whole);
    CHECK(!memory.live_count);
    litryn_vector facts;
    CHECK(litryn_native_scene_facts(scene, c.f.source, c.f.authored, c.graph.result,
                                    litryn_allocator_system(), 64000000, &facts) == LITRYN_OK);
    CHECK(scene_occurrences(&facts, "<effect>") == 2);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* Without one: no image, no smoothing, no effect in the facts. */
    static const char plain[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,opacity:80%){\\rectangle(x:0in,y:0in,width:1in,height:1in,"
                      "fill:black)}\n"
                      "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, plain, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(!scene_occurrences(&pdf, "/Interpolate true") && !scene_occurrences(&pdf, "/Image"));
    CHECK(litryn_native_scene_facts(scene, c.f.source, c.f.authored, c.graph.result,
                                    litryn_allocator_system(), 64000000, &facts) == LITRYN_OK);
    CHECK(!scene_occurrences(&facts, "<effect>"));
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A feather: a mask of its own holding its soft image, named by a scope in the parent's
     * coordinates around the group's own; in PDF an alpha soft mask over that smoothed image. */
    static const char feathered[] = COMPOSED_HEAD
        "\\story(s,through:[f]){Words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
        "  \\group(x:1in,rotation:10deg,feather:3mm){\\rectangle(x:0in,y:0in,width:1in,"
        "height:1in,fill:black)}\n"
        "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, feathered, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    const char *mask = strstr(svg.data, "<mask id=");
    CHECK(mask && scene_occurrences(&svg, "<mask id=") == 1 &&
          strstr(mask, "<svg data-image=") < strstr(mask, "</mask>") &&
          strstr(mask, "</mask><g data-scope=\"1\" mask=\"url(#") == strstr(mask, "</mask>"));
    CHECK(scene_occurrences(&pdf, "/S /Alpha") == 1 &&
          scene_occurrences(&pdf, "/Interpolate true") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A hard shadow (blur 0) is vector: a scope moved by its offset at its opacity, holding the
     * content again in its paint, a blend inside dropped and the clip kept, before a blurred glow's
     * image and the group's own scope; no pixels of its own, nothing selectable as the object. */
    static const char hard[] = COMPOSED_HEAD
        "\\story(s,through:[f]){Words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
        "  \\group(x:1in,y:1in,shadow:(paint:(r:200,g:30,b:30),offset:(x:2mm,y:3mm),"
        "blur:0mm,opacity:50%),glow:(blur:2mm),feather:1mm){"
        "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:30,g:80,b:200))"
        "\\group(blend:screen,clip:\\ellipse(width:1in,height:1in)){"
        "\\rectangle(x:0.5in,y:0in,width:1in,height:1in,fill:black)}"
        "\\line(x:0in,y:1.5in,to:(x:1in,y:0in),stroke:(paint:black,width:2pt,end:arrow))"
        "\\ellipse(x:0in,y:2in,width:1in,height:0.5in,stroke:(paint:black,width:2pt,"
        "dash:[2pt,1pt]))}\n"
        "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, hard, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&svg, "<svg data-image=") == 2); /* The glow's and the feather's. */
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    text = svg.data;
    const char *moved = strstr(text, "<g data-scope=\"1\" transform=\"matrix(1.000000000 "
                                     "0.000000000 0.000000000 1.000000000 0.078740157 "
                                     "0.118110236)\" opacity=\"0.500000000\">");
    const char *glow_image = strstr(text, "<svg data-image=");
    CHECK(moved && glow_image && moved < glow_image);
    /* Two copies in the shade's paint, then the content itself; one blend, the content's. */
    /* The fills, then the line, its arrowhead and the dashed outline, as strokes and a fill. */
    CHECK(scene_occurrences(&svg, " 200 30 30\"") == 5 &&
          scene_occurrences(&svg, "stroke-dasharray") == 2 &&
          scene_occurrences(&svg, " 30 80 200\"") == 1);
    CHECK(scene_occurrences(&svg, "mix-blend-mode:screen") == 1 &&
          strstr(text, "mix-blend-mode:screen") > glow_image);
    CHECK(scene_occurrences(&svg, "clip-path=") == 2);
    CHECK(scene_occurrences(&pdf, "/Interpolate true") == 2 &&
          scene_occurrences(&pdf, "/ca .5") >= 1);
    CHECK(litryn_native_scene_facts(scene, c.f.source, c.f.authored, c.graph.result,
                                    litryn_allocator_system(), 64000000, &facts) == LITRYN_OK);
    CHECK(scene_occurrences(&facts, "<effect>") == 2);
    litryn_vector_destroy(&facts);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A hard shadow takes any ink: CMYK here, which the PDF paints and SVG previews. */
    static const char inked[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,y:1in,shadow:(paint:(c:0%,m:0%,y:0%,k:50%),blur:0mm)){"
                      "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:30,g:80,b:200))}\n"
                      "}\n";
    c = (composed){0};
    CHECK(composed_create(&c, inked, fonts, litryn_allocator_system()));
    scene = litryn_native_publication_scene(c.publication);
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "0 0 0 .5 k\n") == 1 &&
          scene_occurrences(&svg, " 128 128 128\"") == 1 &&
          !scene_occurrences(&svg, "<svg data-image="));
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* A stroke in the raster: a square stroked outside with mitred corners covers what a fill of
     * its outer square covers, so the two shadows' pixels are the same bytes (two dots fix the
     * grid, beyond the stroke's reach). */
    char *pngs[2] = {NULL, NULL};
    for (int k = 0; k < 2; ++k)
    {
#define STROKE_DOC(content) \
    COMPOSED_HEAD "\\story(s,through:[f]){Words.}\n\\page(p,width:6in,height:9in){\n" \
                  "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n" \
                  "  \\group(x:2in,y:2in,shadow:(blur:2mm)){" content \
                  "\\rectangle(x:-1.5in,y:-1.5in,width:0.0625in,height:0.0625in,fill:black)" \
                  "\\rectangle(x:2.5in,y:2.5in,width:0.0625in,height:0.0625in,fill:black)}\n}\n"
        static const char stroked[] =
            STROKE_DOC("\\rectangle(x:0.25in,y:0.25in,width:0.5in,height:0.5in,fill:black,"
                       "stroke:(paint:black,width:0.25in,position:outside))");
        static const char filled[] =
            STROKE_DOC("\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:black)");
#undef STROKE_DOC
        const char *doc = k ? filled : stroked;
        c = (composed){0};
        CHECK(composed_create(&c, doc, fonts, litryn_allocator_system()));
        scene = litryn_native_publication_scene(c.publication);
        CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
        CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
        const char *png = strstr(svg.data, "data:image/png;base64,");
        CHECK(png);
        pngs[k] = malloc(strcspn(png, "\"") + 1);
        CHECK(pngs[k]);
        memcpy(pngs[k], png, strcspn(png, "\""));
        pngs[k][strcspn(png, "\"")] = 0;
        litryn_vector_destroy(&svg);
        composed_destroy(&c);
    }
    CHECK(!strcmp(pngs[0], pngs[1]));
    free(pngs[0]);
    free(pngs[1]);
    puts("PASS shadows and glows: outer scope, images, then the group; PDF soft masks equal the "
         "preview's PNG alpha, smoothed; a hard shadow as vector; a stroke's pixels; nothing "
         "without one");
    return true;
}

/* A PNG that can be transparent in a shadow's content covers by its alpha: unblurred (a tenth of a
 * millimetre is a box of one pixel) and opaque, each quadrant of the 2 by 2 fixture shows its
 * corner's alpha, 255, 128, 64 and 0, in the effect's PNG, whose PDF soft mask is the same bytes.
 */
/* The sum of the alpha of the first effect PNG in a scene's SVG: the first a page holds, a file's
 * standing before the pages, which only refer to it. */
static litryn_u64 shade_ink(const char *svg)
{
    const char *at = strstr(svg, "<svg data-image=");
    at = at ? strstr(at, "data:image/png;base64,") : NULL;
    if (!at)
    {
        return 0;
    }
    at += 22;
    const size_t n = strcspn(at, "\"");
    unsigned char *png = malloc(n);
    const size_t bytes = shade_base64(at, n, png);
    uint32_t w, h;
    unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
    shade_png_alpha(png, bytes, alpha, &w, &h);
    litryn_u64 sum = 0;
    for (size_t k = 0; k < (size_t)w * h; ++k)
    {
        sum += alpha[k];
    }
    free(alpha);
    free(png);
    return sum;
}

static bool composed_shadow_alpha(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in){\n"
        "  \\group(x:1in,y:1in,shadow:(offset:(x:0in,y:0in),blur:0.1mm,opacity:100%)){"
        "\\image(\"images/alpha.png\",x:0in,y:0in,width:2in)}\n"
        "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){Alpha shadow}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(image_graph(&f, "images/alpha.png", alpha_png, sizeof(alpha_png), &graph));
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(
              litryn_allocator_system(), alpha_png, sizeof(alpha_png),
              (litryn_raster_limits){
                  .encoded_bytes = 4096, .pixels = 4, .memory_bytes = 1048576, .dimension = 2},
              NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 110,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024,
                                           .resources = &image,
                                           .resource_count = 1};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(image);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    /* The page's, after the image's own file, which it only refers to. */
    const char *at = strstr(svg.data, "<svg data-image=");
    CHECK(at);
    at = strstr(at, "data:image/png;base64,");
    CHECK(at);
    at += 22;
    const size_t n = strcspn(at, "\"");
    unsigned char *bytes = malloc(n);
    CHECK(bytes);
    const size_t length = shade_base64(at, n, bytes);
    const uint32_t w = shade_be32(bytes + 16), h = shade_be32(bytes + 20);
    unsigned char *alpha = malloc((size_t)w * h);
    CHECK(alpha);
    uint32_t w2, h2;
    shade_png_alpha(bytes, length, alpha, &w2, &h2);
    /* Its pixels are 1/300 inch, the image 600 of them square, the grid's margin around it: find
     * the image's corner as the first opaque pixel, then read each quadrant's middle. */
    size_t first = 0;
    while (first < (size_t)w * h && alpha[first] != 255)
    {
        ++first;
    }
    CHECK(first < (size_t)w * h);
    const size_t x0 = first % w, y0 = first / w;
    CHECK(x0 + 600 <= w && y0 + 600 <= h);
    CHECK(alpha[(y0 + 150) * w + x0 + 150] == 255 && alpha[(y0 + 150) * w + x0 + 450] == 128 &&
          alpha[(y0 + 450) * w + x0 + 150] == 64 && alpha[(y0 + 450) * w + x0 + 450] == 0);
    free(alpha);
    free(bytes);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    /* The same PNG set in a frame's text as an object: a blurred shadow covers it by its alpha; a
     * hard one copies it as its rectangle in the shadow's paint through an alpha mask of the PNG
     * itself, so no pixels are made and the PNG is placed twice, once inside the mask. */
    for (int hard = 0; hard < 2; ++hard)
    {
        char text[640];
        snprintf(text, sizeof(text),
                 "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
                 "align:start)\n\\document(style: basic)\n"
                 "\\story(s,through:[f]){Alpha \\group(width:0.5in,height:0.5in,fit:stretch){"
                 "\\image(\"images/alpha.png\")} shadow}\n"
                 "\\page(p,width:6in,height:8in){\\group(x:1in,y:1in,shadow:(blur:%s)){"
                 "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n",
                 hard ? "0mm" : "0.5mm");
        CHECK(create(&f, text, 0));
        CHECK(image_graph(&f, "images/alpha.png", alpha_png, sizeof(alpha_png), &graph));
        CHECK(litryn_raster_image_create(
                  litryn_allocator_system(), alpha_png, sizeof(alpha_png),
                  (litryn_raster_limits){
                      .encoded_bytes = 4096, .pixels = 4, .memory_bytes = 1048576, .dimension = 2},
                  NULL, &image, NULL) == LITRYN_OK);
        q.document = document_request(&f);
        q.syntax = f.syntax;
        q.resources = &image;
        q.document.document.publishing = graph.result;
        publication = NULL;
        const litryn_result made =
            litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report);
        litryn_raster_image_destroy(image);
        if (hard)
        {
            CHECK(made == LITRYN_OK);
            CHECK(scene_svg(litryn_native_publication_scene(publication), litryn_allocator_system(),
                            svg_limits(), &svg, &work) == LITRYN_OK);
            CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
            const char *mask = strstr(svg.data, "mask-type=\"alpha\"");
            CHECK(mask && strstr(mask, "href=\"#litryn-image-") < strstr(mask, "</mask>") &&
                  scene_occurrences(&svg, "href=\"#litryn-image-") == 2 &&
                  scene_occurrences(&svg, "data:image/png") == 1);
            litryn_vector_destroy(&svg);
            litryn_native_publication_destroy(publication);
        }
        else
        {
            CHECK(made == LITRYN_OK);
            CHECK(scene_svg(litryn_native_publication_scene(publication), litryn_allocator_system(),
                            svg_limits(), &svg, &work) == LITRYN_OK);
            CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
            CHECK(shade_ink(svg.data) > 255 * 1000);
            litryn_vector_destroy(&svg);
            litryn_native_publication_destroy(publication);
        }
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS shadow from a PNG's alpha: each quadrant its corner's alpha, exactly; the PNG in "
         "text covered by it, and copied by a hard shadow through a mask of itself");
    return true;
#endif
}

static bool shade_outputs_equal(litryn_vector a[3], litryn_vector b[3])
{
    bool same = true;
    for (size_t k = 0; k < 3; ++k)
    {
        same = same && a[k].length == b[k].length && !memcmp(a[k].data, b[k].data, a[k].length);
        litryn_vector_destroy(&a[k]);
        litryn_vector_destroy(&b[k]);
    }
    return same;
}

/* Refused while paint builds the scene, located: the publication fails at `at` with `hint`. */
static bool composed_refused(const char *source, litryn_font_opentype *fonts,
                             litryn_publishing_hint hint, const char *at)
{
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 114,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !publication);
    if (report.native.hint != hint || !report.native.has_origin)
    {
        fprintf(stderr, "refused with hint %d at %zu+%zu\n", (int)report.native.hint,
                report.native.origin.start, report.native.origin.length);
    }
    CHECK(report.native.hint == hint && report.native.has_origin &&
          !strncmp(source + report.native.origin.start, at, strlen(at)));
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* Text in a shaded group: a frame's lines, where the writers paint them
 * inside the group's inner scope, give the shadow and glow their glyphs' outlines and rules; an
 * accent above the frame is inside the pixels (paint bounds the ink); warm equals cold; a hard
 * shade copies the outlines; an object in the text is covered too; a frame's stroke through a map
 * that scales its pen unevenly is drawn; a nested effect in that object and pixels past the limit
 * once text is set are refused at the option. */
static bool composed_shadow_text(litryn_font_opentype *fonts)
{
#define TEXT_SHADED(options) \
    COMPOSED_HEAD "\\style(big, font-size:36pt, leading:20pt)\n" \
                  "\\story(s,through:[f]){\\block(big){\\underline{\u00c5g} words}}\n" \
                  "\\page(p,width:6in,height:9in){\n" \
                  "  \\group(x:1in,y:1in,rotation:10deg,opacity:80%," options "){\n" \
                  "    \\frame(f,x:0in,y:0in,width:4in,height:1in)}\n" \
                  "}\n"
    static const char source[] =
        TEXT_SHADED("shadow:(offset:(x:2mm,y:3mm),blur:2mm),glow:(paint:(r:255,g:200,b:0))");
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *svg = out[0].data;
    CHECK(scene_occurrences(&out[0], "data:image/png;base64,") == 2 &&
          scene_occurrences(&out[1], "/Interpolate true") == 2);
    /* The glow's pixels pinned: HarfBuzz's outlines read alike on every host (native and Wasm);
     * the underline is cut round the g's descender (skip ink). */
    {
        const char *tuple = strstr(strstr(svg, "<svg data-image=\"") + 1, "<svg data-image=\"");
        CHECK(tuple);
        tuple += strlen("<svg data-image=\"");
        const char *digest = strchr(strchr(tuple, ' ') + 1, ' ') + 1;
        static const char pinned[] =
            "73181dc7d6f6f99038c92a29a06fed09e24098018cd856819d22f6a7d66a59fc";
        if (strncmp(digest, pinned, 64))
        {
            fprintf(stderr, "text glow digest %.64s\n", digest);
            CHECK(!strncmp(digest, pinned, 64));
        }
    }
    /* The glyphs inside the inner scope, after both images. */
    const char *second = strstr(strstr(svg, "<svg data-image=") + 1, "<svg data-image=");
    const char *inner = second ? strstr(second, "<g data-scope=\"1\" transform=\"matrix(") : NULL;
    const char *glyph = strstr(svg, "<use href=");
    CHECK(inner && glyph && inner < glyph && strstr(glyph, "</g>"));
    /* Each image's pixels: ink inside, none on the grid's edge (the blur's room holds it all),
     * the shadow's alpha the PDF's soft mask's. */
    const char *at = svg;
    for (int image = 0; image < 2; ++image)
    {
        at = strstr(at, "data:image/png;base64,") + 22;
        const size_t n = strcspn(at, "\"");
        unsigned char *png = malloc(n);
        CHECK(png);
        const size_t bytes = shade_base64(at, n, png);
        uint32_t w, h;
        unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
        CHECK(alpha);
        shade_png_alpha(png, bytes, alpha, &w, &h);
        size_t inked = 0, edge = 0;
        for (uint32_t y = 0; y < h; ++y)
        {
            for (uint32_t x = 0; x < w; ++x)
            {
                inked += alpha[(size_t)y * w + x] != 0;
                edge += (x == 0 || y == 0 || x + 1 == w || y + 1 == h) && alpha[(size_t)y * w + x];
            }
        }
        CHECK(inked > 1000 && !edge);
        free(alpha);
        free(png);
    }
    /* Hard: each glyph's outline and the rule again, filled in the shade's paint before the
     * inner scope, with no pixels; the text itself is written once. */
    {
        static const char hard[] =
            TEXT_SHADED("shadow:(paint:(c:0%,m:0%,y:0%,k:100%),offset:(x:2mm,y:3mm),blur:0mm),"
                        "glow:(paint:(r:255,g:200,b:0),blur:0mm)");
        composed h = {0};
        CHECK(composed_create(&h, hard, fonts, litryn_allocator_system()));
        litryn_vector copied[3];
        shade_outputs(&h, copied);
        CHECK(litryn_vector_append(&copied[0], "", 1) == LITRYN_OK);
        const char *vector = copied[0].data;
        /* Seven inked glyphs (the space has no outline) and the underline, twice. */
        CHECK(!scene_occurrences(&copied[0], "data:image/png;base64,") &&
              scene_occurrences(&copied[0], "<path data-graphic=") == 16 &&
              scene_occurrences(&copied[0], " 255 200 0\" d=\"M ") == 8 &&
              scene_occurrences(&copied[0], " 0 0 0\" d=\"M ") == 8 &&
              scene_occurrences(&copied[1], "0 0 0 1 k") ==
                  8 + scene_occurrences(&out[1], "0 0 0 1 k") &&
              scene_occurrences(&copied[1], "Tj") == scene_occurrences(&out[1], "Tj"));
        /* The shadow's copy moved by its offset beneath the glow's, both before the glyphs. */
        const char *glow = strstr(vector, " 255 200 0\" d=\"M ");
        const char *moved = strstr(vector, "<g data-scope=\"1\" transform=\"matrix(1.000000000 "
                                           "0.000000000 0.000000000 1.000000000 0.078740157 "
                                           "0.118110236)\" opacity=\"0.750000000\">");
        const char *letters = strstr(vector, "<use href=");
        CHECK(glow && moved && letters && moved < glow && glow < letters &&
              !strstr(letters, "<path data-graphic="));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&copied[k]);
        }
        composed_destroy(&h);
    }
    /* Kept: a warm build takes both and writes the same bytes. */
    litryn_effect_cache *cache = NULL;
    CHECK(litryn_effect_cache_create(litryn_allocator_system(), SIZE_MAX, &cache) == LITRYN_OK);
    composed warm = {.effects = {.cache = cache}};
    CHECK(composed_create(&warm, source, fonts, litryn_allocator_system()));
    composed_destroy(&warm);
    warm = (composed){.effects = {.cache = cache, .verify = true}};
    CHECK(composed_create(&warm, source, fonts, litryn_allocator_system()));
    size_t hits, misses, entries;
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 2 && misses == 2 && entries == 2);
    litryn_vector again[3];
    shade_outputs(&warm, again);
    CHECK(litryn_vector_append(&again[0], "", 1) == LITRYN_OK);
    CHECK(shade_outputs_equal(out, again));
    composed_destroy(&warm);
    litryn_effect_cache_destroy(cache);
    composed_destroy(&c);
    /* A feather over text alone, and a frame with no text: a mask, and an empty scope. */
    static const char feathered[] = TEXT_SHADED("feather:2mm");
    CHECK(composed_create(&c, feathered, fonts, litryn_allocator_system()));
    composed_destroy(&c);
    static const char empty[] = COMPOSED_HEAD "\\story(s,through:[f]){}\n"
                                              "\\page(p,width:6in,height:9in){\\group(glow:black){"
                                              "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n";
    CHECK(composed_create(&c, empty, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(!scene_occurrences(&out[0], "data:image/png;base64,"));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* An object in the text, painted inside the group before its effects: they cover it as they
     * cover the letters (more ink than with the same object painting nothing), its records after
     * the effect's image and before the letters of its line; a hard shadow copies it in its paint.
     */
#define OBJECTED(dot, options) \
    COMPOSED_HEAD "\\artwork(dot){" dot "}\n" \
                  "\\story(s,through:[f]){Words \\group(width:0.2in,height:0.2in){\\dot} " \
                  "after.}\n" \
                  "\\page(p,width:6in,height:9in){\\group(" options "){" \
                  "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n"
#define RED_DOT "\\rectangle(x:0in,y:0in,width:0.2in,height:0.2in,fill:(r:200,g:40,b:40))"
#define NO_DOT "\\rectangle(x:0in,y:0in,width:0.2in,height:0.2in,stroke:none)"
    {
        litryn_vector with[3], without[3];
        CHECK(composed_create(&c, OBJECTED(RED_DOT, "glow:(paint:black,blur:1mm)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&c, with);
        composed_destroy(&c);
        CHECK(composed_create(&c, OBJECTED(NO_DOT, "glow:(paint:black,blur:1mm)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&c, without);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&with[0], "", 1) == LITRYN_OK &&
              litryn_vector_append(&without[0], "", 1) == LITRYN_OK);
        const char *page = with[0].data;
        const char *image = strstr(page, "<svg data-image=");
        const char *dot = strstr(page, " 200 40 40\" d=\"M ");
        CHECK(image && dot && image < dot && dot < strstr(page, "<use href="));
        CHECK(shade_ink(page) > shade_ink(without[0].data) + 255 * 200);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&with[k]);
            litryn_vector_destroy(&without[k]);
        }
        CHECK(composed_create(&c, OBJECTED(RED_DOT, "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, with);
        composed_destroy(&c);
        CHECK(composed_create(&c, OBJECTED(NO_DOT, "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, without);
        composed_destroy(&c);
        CHECK(scene_occurrences(&with[0], " 0 0 255\" d=\"M ") ==
                  scene_occurrences(&without[0], " 0 0 255\" d=\"M ") + 1 &&
              scene_occurrences(&with[0], " 200 40 40\" d=\"M ") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&with[k]);
            litryn_vector_destroy(&without[k]);
        }
    }
    /* An object with an effect of its own: the glow covers the object's shadow too. */
    {
        litryn_vector with[3], without[3];
        CHECK(composed_create(
            &c, OBJECTED("\\group(shadow:black){" RED_DOT "}", "glow:(paint:black,blur:1mm)"),
            fonts, litryn_allocator_system()));
        shade_outputs(&c, with);
        composed_destroy(&c);
        CHECK(composed_create(&c, OBJECTED(RED_DOT, "glow:(paint:black,blur:1mm)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&c, without);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&with[0], "", 1) == LITRYN_OK &&
              litryn_vector_append(&without[0], "", 1) == LITRYN_OK);
        CHECK(shade_ink(with[0].data) > shade_ink(without[0].data) + 255 * 50 &&
              scene_occurrences(&with[0], "data:image/png;base64,") == 2);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&with[k]);
            litryn_vector_destroy(&without[k]);
        }
    }
#undef NO_DOT
#undef RED_DOT
#undef OBJECTED
    /* A frame's stroke through a map that scales its pen unevenly: the raster maps the pen, and
     * the shadow holds more ink than the same frame unstroked. */
    {
        composed k = {0};
        litryn_vector stroked[3], bare[3];
#define SQUASHED(stroke) \
    COMPOSED_HEAD "\\story(s,through:[f]){Words}\n" \
                  "\\page(p,width:6in,height:9in){\\group(scale:(x:200%,y:50%),shadow:black){" \
                  "\\frame(f,x:0in,y:0in,width:2in,height:1in" stroke ")}}\n"
        CHECK(composed_create(&k, SQUASHED(",stroke:(paint:black,width:4pt)"), fonts,
                              litryn_allocator_system()));
        shade_outputs(&k, stroked);
        composed_destroy(&k);
        CHECK(composed_create(&k, SQUASHED(""), fonts, litryn_allocator_system()));
        shade_outputs(&k, bare);
        composed_destroy(&k);
#undef SQUASHED
        CHECK(scene_occurrences(&stroked[0], "data:image/png;base64,") == 1 &&
              scene_occurrences(&bare[0], "data:image/png;base64,") == 1);
        CHECK(stroked[0].length != bare[0].length ||
              memcmp(stroked[0].data, bare[0].data, bare[0].length));
        for (size_t k2 = 0; k2 < 3; ++k2)
        {
            litryn_vector_destroy(&stroked[k2]);
            litryn_vector_destroy(&bare[k2]);
        }
    }
    CHECK(composed_refused(
        COMPOSED_HEAD "\\story(s,through:[f,g]){Farther apart than pixels go}\n"
                      "\\page(p,width:30in,height:30in){\\group(glow:(paint:black,blur:0.1mm)){"
                      "\\frame(f,x:0in,y:0in,width:0.8in,height:0.25in)"
                      "\\frame(g,x:225in,y:25in,width:3in,height:1in)}}\n",
        fonts, LITRYN_PUBLISHING_HINT_EFFECT_SIZE, "glow:"));
    puts("PASS text in a shaded group: glyphs and rules where the writers paint them, the ink "
         "bounded, a hard copy of the outlines, warm equals cold, an object in the text covered "
         "and copied, a stroke through a skewing map drawn, its own effects and pixels refused at "
         "the "
         "option");
    return true;
#undef TEXT_SHADED
}

/* The n-th effect image's data-image tuple fields (left, top, right, bottom in page units, Q31.32)
 * and its PNG's alpha, from a scene's SVG. */
static unsigned char *shade_nth(const char *svg, int n, int64_t box[4], char digest[65],
                                uint32_t *w, uint32_t *h)
{
    const char *at = svg;
    for (int k = 0; k <= n; ++k)
    {
        at = strstr(at, "<svg data-image=\"");
        if (!at)
        {
            return NULL;
        }
        at += 17;
    }
    long long v[4];
    if (sscanf(at, "%*u %*u %64s %lld %lld %lld %lld", digest, &v[0], &v[1], &v[2], &v[3]) != 5)
    {
        return NULL;
    }
    for (int k = 0; k < 4; ++k)
    {
        box[k] = v[k];
    }
    const char *png64 = strstr(at, "data:image/png;base64,") + 22;
    const size_t n64 = strcspn(png64, "\"");
    unsigned char *png = malloc(n64);
    const size_t bytes = shade_base64(png64, n64, png);
    unsigned char *alpha = malloc((size_t)shade_be32(png + 16) * shade_be32(png + 20));
    shade_png_alpha(png, bytes, alpha, w, h);
    free(png);
    return alpha;
}

/* The centre of the n-th effect image's ink on the page, in inches. */
static bool shade_centre(const char *svg, int n, double *cx, double *cy)
{
    int64_t box[4];
    char digest[65];
    uint32_t w, h;
    unsigned char *alpha = shade_nth(svg, n, box, digest, &w, &h);
    if (!alpha)
    {
        return false;
    }
    double sx = 0, sy = 0, sum = 0;
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            const double a = alpha[(size_t)y * w + x];
            sx += a * (x + 0.5);
            sy += a * (y + 0.5);
            sum += a;
        }
    }
    free(alpha);
    const double unit = 4294967296.0;
    *cx = ((double)box[0] + (double)(box[2] - box[0]) * (sx / sum) / w) / unit;
    *cy = ((double)box[1] + (double)(box[3] - box[1]) * (sy / sum) / h) / unit;
    return sum > 0;
}

/* The digest and box of the n-th effect image of a composed source (with one SVG file supplied
 * when `drawing` is set), and that image's ink; false when the source does not compose. */
static bool shade_source_image(const char *source, const char *drawing, litryn_font_opentype *fonts,
                               int n, char digest[65], int64_t box[4], litryn_u64 *ink,
                               size_t *pngs, size_t *masks)
{
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(!drawing || litryn_library_bank_supply_asset(bank, "art/d.svg", drawing,
                                                       strlen(drawing)) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    litryn_raster_image *image = NULL;
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    CHECK(!drawing ||
          litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     strlen(drawing), limits, NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 116,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024,
                                           .resources = drawing ? &image : NULL,
                                           .resource_count = drawing ? 1 : 0};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    const litryn_result made =
        litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report);
    litryn_raster_image_destroy(image);
    CHECK(made == LITRYN_OK);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(scene_svg(litryn_native_publication_scene(publication), litryn_allocator_system(),
                    svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
    *pngs = scene_occurrences(&svg, "data:image/png;base64,");
    *masks = scene_occurrences(&svg, "mask-type=\"alpha\"");
    uint32_t w = 0, h = 0;
    unsigned char *alpha = shade_nth(svg.data, n, box, digest, &w, &h);
    *ink = 0;
    for (size_t k = 0; alpha && k < (size_t)w * h; ++k)
    {
        *ink += alpha[k];
    }
    free(alpha);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return alpha != NULL || n < 0;
}

/* Effects from every source a group paints: a use of an artwork, the group's own mask, a
 * masked group in it and a placed SVG each give the very pixels the same coverage drawn directly
 * gives; a group's own glow inside a shadow adds its pixels to the shadow's coverage and its
 * feather takes away; under a hard shadow the glow's pixels are copied through a mask of them; a
 * text-stroke widens the glow of its letters and is copied by a hard shadow as a stroke. */
static bool composed_shadow_sources(litryn_font_opentype *fonts)
{
#define SOURCE_HEAD \
    COMPOSED_HEAD "\\artwork(a){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n" \
                  "\\artwork(m){\\ellipse(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n"
#define SHADE "shadow:(offset:(x:0in,y:0in),blur:0.5mm,opacity:100%)"
#define RECT "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)"
#define OVAL "\\ellipse(x:0in,y:0in,width:1in,height:0.5in,fill:black)"
#define ON_PAGE(body) "\\page(p,width:6in,height:6in){\\group(x:1in,y:1in," body "}\n"
    static const char *const same[][2] = {
        {SOURCE_HEAD ON_PAGE(SHADE "){\\a}"), SOURCE_HEAD ON_PAGE(SHADE "){" RECT "}")},
        {SOURCE_HEAD ON_PAGE(SHADE ",mask:m){" RECT "}"), SOURCE_HEAD ON_PAGE(SHADE "){" OVAL "}")},
        {SOURCE_HEAD ON_PAGE(SHADE "){\\group(mask:m){" RECT "}}"),
         SOURCE_HEAD ON_PAGE(SHADE "){" OVAL "}")},
        {SOURCE_HEAD ON_PAGE(SHADE "){\\image(\"art/d.svg\",x:0in,y:0in)}"),
         SOURCE_HEAD ON_PAGE(SHADE "){" RECT "}")}};
    static const char drawing[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\" "
                                  "height=\"0.5in\" viewBox=\"0 0 96 48\"><rect width=\"96\" "
                                  "height=\"48\"/></svg>";
    for (size_t k = 0; k < sizeof(same) / sizeof(same[0]); ++k)
    {
        char d[2][65];
        int64_t box[2][4];
        litryn_u64 ink[2];
        size_t pngs[2], masks[2];
        for (size_t j = 0; j < 2; ++j)
        {
            CHECK(shade_source_image(same[k][j], j == 0 && k == 3 ? drawing : NULL, fonts, 0, d[j],
                                     box[j], &ink[j], &pngs[j], &masks[j]));
        }
        if (strcmp(d[0], d[1]) || memcmp(box[0], box[1], sizeof(box[0])))
        {
            fprintf(stderr, "source %zu: %s against %s, ink %llu against %llu\n", k, d[0], d[1],
                    (unsigned long long)ink[0], (unsigned long long)ink[1]);
        }
        CHECK(!strcmp(d[0], d[1]) && !memcmp(box[0], box[1], sizeof(box[0])) && ink[0] > 0);
    }
    /* A glow of its own inside the shadow: the shadow covers the glow's pixels too, the glow's
     * image second; a feather of its own takes away from it. */
    char d[65];
    int64_t box[4];
    litryn_u64 plain, glowing, feathered, inner;
    size_t pngs, masks;
    CHECK(shade_source_image(SOURCE_HEAD ON_PAGE(SHADE "){" RECT "}"), NULL, fonts, 0, d, box,
                             &plain, &pngs, &masks));
    CHECK(shade_source_image(
              SOURCE_HEAD ON_PAGE(SHADE "){\\group(glow:(paint:black,blur:2mm)){" RECT "}}"), NULL,
              fonts, 0, d, box, &glowing, &pngs, &masks) &&
          pngs == 2 && !masks);
    CHECK(shade_source_image(
              SOURCE_HEAD ON_PAGE(SHADE "){\\group(glow:(paint:black,blur:2mm)){" RECT "}}"), NULL,
              fonts, 1, d, box, &inner, &pngs, &masks) &&
          inner > 0);
    CHECK(shade_source_image(SOURCE_HEAD ON_PAGE(SHADE "){\\group(feather:2mm){" RECT "}}"), NULL,
                             fonts, 0, d, box, &feathered, &pngs, &masks) &&
          pngs == 2 && masks == 1);
    CHECK(glowing > plain + 255 * 1000 && feathered < plain);
    /* Under a hard shadow: no pixels of its own, the glow's copied through a mask of them. */
    CHECK(shade_source_image(SOURCE_HEAD ON_PAGE("shadow:(blur:0mm)){\\group(glow:(paint:black,"
                                                 "blur:2mm)){" RECT "}}"),
                             NULL, fonts, -1, d, box, &glowing, &pngs, &masks) &&
          pngs == 2 && masks == 1);
    /* A text-stroke: the glow of stroked letters holds more ink, and a hard shadow strokes their
     * outlines again in its paint. */
#define STROKED(stroke, shade) \
    COMPOSED_HEAD "\\story(s,through:[f]){\\format(" stroke "){Stroked words}}\n" \
                  "\\page(p,width:6in,height:6in){\\group(x:1in,y:1in," shade "){" \
                  "\\frame(f,x:0in,y:0in,width:4in,height:1in)}}\n"
    litryn_u64 stroked, bare;
    CHECK(shade_source_image(STROKED("text-stroke:(paint:black,width:2pt)", SHADE), NULL, fonts, 0,
                             d, box, &stroked, &pngs, &masks));
    CHECK(shade_source_image(STROKED("color:black", SHADE), NULL, fonts, 0, d, box, &bare, &pngs,
                             &masks));
    CHECK(stroked > bare + 255 * 1000);
    {
        composed c = {0};
        litryn_vector with[3], without[3], lined[3];
        CHECK(composed_create(&c,
                              STROKED("text-stroke:(paint:black,width:2pt,join:round)",
                                      "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, with);
        composed_destroy(&c);
        CHECK(composed_create(&c, STROKED("color:black", "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, without);
        composed_destroy(&c);
        CHECK(composed_create(&c,
                              STROKED("underline:(skip:false),text-stroke:(paint:black,width:2pt,"
                                      "join:round)",
                                      "shadow:(paint:(r:0,g:0,b:255),blur:0mm)"),
                              fonts, litryn_allocator_system()));
        shade_outputs(&c, lined);
        composed_destroy(&c);
        /* Twelve inked letters, each copied filled and stroked by the same pen in the paint, and
         * their line with them. */
        static const char pen[] =
            "stroke=\"#0000ff\" stroke-width=\"0.027777778\" stroke-linejoin=\"round\"";
        CHECK(scene_occurrences(&with[0], pen) == 12 && !scene_occurrences(&without[0], pen) &&
              scene_occurrences(&lined[0], pen) == 13 &&
              !scene_occurrences(&with[0], "data:image/png"));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&with[k]);
            litryn_vector_destroy(&without[k]);
            litryn_vector_destroy(&lined[k]);
        }
    }
#undef STROKED
#undef ON_PAGE
#undef OVAL
#undef RECT
#undef SHADE
#undef SOURCE_HEAD
    puts("PASS effects from every source: a use, a mask, a masked group and a placed SVG as their "
         "coverage drawn directly; a glow inside a shadow covered, a feather taking away, copied "
         "through a mask by a hard shadow; stroked text glowing wider and copied stroked");
    return true;
}

/* No count of pixels (DEVELOPMENT "No artificial limits"): a 7-inch square shadow at the finest
 * step (about 2,140 pixels a side, 4.6 million in all) composes, its PNG that size; the same under
 * a scene quota too small for its pixels (its alpha plane alone, a byte a pixel, past it) is the
 * document's memory, LITRYN_ERROR_LIMIT with no problem located at the effect, and leaves nothing
 * allocated. */
static bool composed_effect_quota(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\page(p,width:8in,height:8in){\\group(x:0.5in,y:0.5in,shadow:(offset:(x:0in,"
        "y:0in),blur:0.3mm)){\\rectangle(x:0in,y:0in,width:7in,height:7in,"
        "fill:black)}}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[1];
    litryn_text_svg_limits big = svg_limits();
    big.output_bytes = 128000000;
    big.storage_bytes = 256000000;
    litryn_text_svg_work work;
    CHECK(scene_svg(litryn_native_publication_scene(c.publication), litryn_allocator_system(), big,
                    &out[0], &work) == LITRYN_OK);
    const size_t svg_peak = work.peak_bytes;
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *png = strstr(out[0].data, "data:image/png;base64,");
    CHECK(png);
    png += strlen("data:image/png;base64,");
    /* IHDR's width and height, bytes 16 to 23 of the PNG: base64 characters 20 to 32 hold them. */
    unsigned char head[24];
    size_t got = 0;
    for (size_t i = 0; i < 32; i += 4)
    {
        uint32_t v = 0;
        for (size_t k = 0; k < 4; ++k)
        {
            const char ch = png[i + k];
            const uint32_t d = ch >= 'A' && ch <= 'Z'   ? (uint32_t)(ch - 'A')
                               : ch >= 'a' && ch <= 'z' ? (uint32_t)(ch - 'a' + 26)
                               : ch >= '0' && ch <= '9' ? (uint32_t)(ch - '0' + 52)
                               : ch == '+'              ? 62u
                                                        : 63u;
            v = v << 6 | d;
        }
        head[got++] = (unsigned char)(v >> 16);
        head[got++] = (unsigned char)(v >> 8);
        head[got++] = (unsigned char)v;
    }
    const uint32_t width =
        (uint32_t)head[16] << 24 | (uint32_t)head[17] << 16 | (uint32_t)head[18] << 8 | head[19];
    const uint32_t height =
        (uint32_t)head[20] << 24 | (uint32_t)head[21] << 16 | (uint32_t)head[22] << 8 | head[23];
    litryn_vector_destroy(&out[0]);
    if ((litryn_u64)width * height <= UINT64_C(4000000) || width < 2100)
    {
        fprintf(stderr, "effect quota: %u x %u pixels\n", width, height);
    }
    CHECK((litryn_u64)width * height > UINT64_C(4000000) && width >= 2100 && width == height);
    /* PDF output holds no pixels: the image is the paint's one pixel and its soft mask the PNG's
     * own stream, so the writer needs SVG's peak and, beside it, only its records of the file, few
     * for one page, and the compressor its longest generated stream takes (deflate.h): measured as
     * the longest unfiltered stream of the same PDF written uncompressed, the page's contents, a
     * few hundred bytes. */
    litryn_text_svg_limits plain = big;
    plain.uncompressed = true;
    litryn_vector expanded;
    CHECK(scene_pdf_whole(litryn_native_publication_scene(c.publication), litryn_allocator_system(),
                          NULL, plain, &expanded, &work) == LITRYN_OK);
    size_t longest = 0, streams = 0;
    const unsigned char *end = (const unsigned char *)expanded.data + expanded.length;
    for (const unsigned char *at = expanded.data;
         (at = pdf_streams_find(at, end, ">>\nstream\n")) != NULL;)
    {
        const unsigned char *object = at;
        while (memcmp(object, " obj\n", 5))
        {
            --object;
        }
        const unsigned char *body = at + 10;
        const unsigned char *close = pdf_streams_find(body, end, "\nendstream\n");
        CHECK(close);
        if (!pdf_streams_find(object, at, "/Filter "))
        {
            longest = (size_t)(close - body) > longest ? (size_t)(close - body) : longest;
            ++streams;
        }
        at = close;
    }
    litryn_vector_destroy(&expanded);
    CHECK(streams >= 2 && longest > 3 && longest < 4096);
    const size_t compressor = litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, longest);
    litryn_text_svg_limits tight = big;
    /* Besides, a PDF holds its objects' places and lists, however few pages it has. */
    const size_t lists = 16384;
    tight.storage_bytes = svg_peak + compressor + lists;
    counting_allocator counted = {0};
    const litryn_allocator counting = {&counted, counting_allocate, counting_release};
    litryn_vector pdf;
    const litryn_result fits = scene_pdf_whole(litryn_native_publication_scene(c.publication),
                                               counting, NULL, tight, &pdf, &work);
    if (fits != LITRYN_OK)
    {
        CHECK(scene_pdf_whole(litryn_native_publication_scene(c.publication),
                              litryn_allocator_system(), NULL, big, &pdf, &work) == LITRYN_OK);
        fprintf(stderr, "effect quota: PDF takes %zu bytes, SVG %zu, the compressor %zu\n",
                work.peak_bytes, svg_peak, compressor);
    }
    CHECK(fits == LITRYN_OK);
    if (counted.peak > tight.storage_bytes || counted.peak - compressor > svg_peak + lists)
    {
        fprintf(stderr, "effect quota: PDF held %zu bytes, SVG %zu, the compressor %zu\n",
                counted.peak, svg_peak, compressor);
    }
    CHECK(work.peak_bytes <= tight.storage_bytes && counted.peak <= tight.storage_bytes &&
          counted.peak - compressor <= svg_peak + lists);
    /* A byte less refuses it: the quota is exactly what it needs. */
    const size_t needed = work.peak_bytes;
    tight.storage_bytes = needed;
    litryn_vector exact;
    CHECK(scene_pdf_whole(litryn_native_publication_scene(c.publication), litryn_allocator_system(),
                          NULL, tight, &exact, &work) == LITRYN_OK);
    litryn_vector_destroy(&exact);
    tight.storage_bytes = needed - 1;
    litryn_vector refused = {0};
    CHECK(scene_pdf_whole(litryn_native_publication_scene(c.publication), counting, NULL, tight,
                          &refused, &work) == LITRYN_ERROR_LIMIT);
    CHECK(scene_occurrences(&pdf, "/SMask ") == 1 &&
          scene_occurrences(&pdf, "/Width 1 /Height 1 ") == 1);
    litryn_vector_destroy(&pdf);
    composed_destroy(&c);
    /* The document's quota: the scene's storage cannot hold the pixels. */
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 115,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.scene.storage_bytes = 4000000;
    q.document.document.publishing = graph.result;
    test_allocator_state memory = {0};
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    const litryn_result status =
        litryn_native_publication_create(test_allocator_make(&memory), &q, &publication, &report);
    if (status != LITRYN_ERROR_LIMIT || report.native.hint)
    {
        fprintf(stderr, "effect quota: status %d hint %d\n", (int)status, (int)report.native.hint);
    }
    CHECK(status == LITRYN_ERROR_LIMIT && !publication && !report.native.hint &&
          !memory.live_count && !memory.metadata_error);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS no count of effect pixels: a 7-inch shadow at the finest step composes, its PDF "
         "written under SVG's peak and the compressor of its page's contents; under too small a "
         "scene quota it is the document's memory, unlocated, leaving nothing");
    return true;
}

/* A page holds as many masks as it paints: seventy masked groups under a hard shadow, each mask
 * copied with the shadow, make 140 masks on one page, each written once in SVG and in PDF and each
 * masked scope naming its own. */
static bool composed_many_masks(litryn_font_opentype *fonts)
{
    static const char head[] = COMPOSED_HEAD
        "\\artwork(m){\\ellipse(x:0in,y:0in,width:0.08in,height:0.08in,fill:black)}\n"
        "\\page(p,width:4in,height:4in){\\group(shadow:(paint:(r:0,g:0,b:255),blur:0mm)){\n";
    static const char each[] = "\\group(x:%.1fin,y:%.1fin,mask:m){\\rectangle(x:0in,y:0in,"
                               "width:0.08in,height:0.08in,fill:black)}\n";
    char source[16384];
    size_t used = (size_t)snprintf(source, sizeof(source), "%s", head);
    for (unsigned k = 0; k < 70; ++k)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, each, 0.2 * (k % 10),
                                 0.2 * (k / 10));
        CHECK(used < sizeof(source));
    }
    used += (size_t)snprintf(source + used, sizeof(source) - used, "}}\n");
    CHECK(used < sizeof(source));
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    composed_destroy(&c);
    char needle[64];
    bool every = true;
    for (unsigned k = 1; k <= 140; ++k)
    {
        snprintf(needle, sizeof(needle), "<mask id=\"litryn-mask-0_%u\"", k);
        every = every && scene_occurrences(&out[0], needle) == 1;
        snprintf(needle, sizeof(needle), "mask=\"url(#litryn-mask-0_%u)\"", k);
        every = every && scene_occurrences(&out[0], needle) == 1;
    }
    const size_t svg_masks = scene_occurrences(&out[0], "<mask ");
    const size_t pdf_masks = scene_occurrences(&out[1], "/S /Alpha /G");
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    if (!every || svg_masks != 140 || pdf_masks != 140)
    {
        fprintf(stderr, "masks: every %d, SVG %zu, PDF %zu\n", every, svg_masks, pdf_masks);
    }
    CHECK(every && svg_masks == 140 && pdf_masks == 140);
    puts("PASS a page holds as many masks as it paints: 140 on one page in SVG and PDF");
    return true;
}

/* Effects drawn per occurrence in page space: under a turned parent the
 * shadow's ink centres where the turned shape's centre stands on the page, its image through a
 * scope back to the parent's coordinates; an artwork's use at a translation gives the very pixels a
 * page's own group gives there, a turned use others; a hard shadow's offset stays in page space; a
 * mask's body, an object set in text, a use too large and a stroke's pen made uneven by its use are
 * refused at the option. */
static bool composed_shadow_device(litryn_font_opentype *fonts)
{
    static const char source[] = COMPOSED_HEAD
        "\\artwork(a){\\group(shadow:(offset:(x:0in,y:0in),blur:0.5mm,opacity:100%)){"
        "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}}\n"
        "\\page(p,width:8in,height:8in){\n"
        "  \\group(x:1in,y:1in,rotation:30deg){\\group(shadow:(offset:(x:0in,y:0in),blur:0.5mm,"
        "opacity:100%)){\\rectangle(x:0.5in,y:0in,width:1in,height:0.5in,fill:black)}}\n"
        "  \\group(x:4in,y:1in,shadow:(offset:(x:0in,y:0in),blur:0.5mm,opacity:100%)){"
        "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:black)}\n"
        "  \\a(x:4in,y:3in)\n"
        "  \\group(x:4in,y:5in,rotation:-20deg,scale:150%){\\a(x:0in,y:0in)}\n"
        "  \\group(x:1in,y:5in,scale:200%){\\group(shadow:(paint:black,offset:(x:2mm,y:0mm),"
        "blur:0mm)){\\rectangle(x:0in,y:0in,width:0.5in,height:0.5in,fill:black)}}\n"
        "}\n";
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *svg = out[0].data;
    /* Four rasters, each a pixel of paint under its smoothed soft mask; the artwork's use at a
     * translation has the very pixels of the page's own group, so PDF writes that image once. */
    CHECK(scene_occurrences(&out[0], "data:image/png;base64,") == 4 &&
          scene_occurrences(&out[1], "/Interpolate true") == 3);
    int64_t box[4];
    char digest[4][65];
    uint32_t w, h;
    /* The turned one: the centre of its ink is the rectangle's, (1, 1) + R(30)(1, 0.25) inches. */
    unsigned char *alpha = shade_nth(svg, 0, box, digest[0], &w, &h);
    CHECK(alpha);
    double sx = 0, sy = 0, sum = 0;
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            const double a = alpha[(size_t)y * w + x];
            sx += a * (x + 0.5);
            sy += a * (y + 0.5);
            sum += a;
        }
    }
    free(alpha);
    const double unit = 4294967296.0;
    const double cx = ((double)box[0] + (double)(box[2] - box[0]) * (sx / sum) / w) / unit;
    const double cy = ((double)box[1] + (double)(box[3] - box[1]) * (sy / sum) / h) / unit;
    const double c30 = cos(30 * 3.14159265358979323846 / 180),
                 s30 = sin(30 * 3.14159265358979323846 / 180);
    /* rotation: 30deg maps (x, y) to (cos x + sin y, -sin x + cos y), y down. */
    const double want_x = 1 + c30 * 1 + s30 * 0.25, want_y = 1 - s30 * 1 + c30 * 0.25;
    if (fabs(cx - want_x) > 0.003 || fabs(cy - want_y) > 0.003)
    {
        fprintf(stderr, "turned shadow centre %f %f, want %f %f\n", cx, cy, want_x, want_y);
        CHECK(false);
    }
    /* Its image in page space inside a scope back to the turned parent's coordinates. */
    const char *first = strstr(svg, "<svg data-image=");
    const char *scope = first;
    while (scope > svg && strncmp(scope, "<g data-scope=\"1\" transform=\"matrix(", 36))
    {
        --scope;
    }
    CHECK(scope > svg && !strncmp(scope, "<g data-scope=\"1\" transform=\"matrix(0.866", 40) &&
          strstr(scope, ">") + 1 == first);
    /* The page's own group, then the use at a translation: the very same pixels. */
    for (int k = 1; k < 4; ++k)
    {
        free(shade_nth(svg, k, box, digest[k], &w, &h));
    }
    CHECK(!strcmp(digest[1], digest[2]) && strcmp(digest[2], digest[3]) &&
          strcmp(digest[0], digest[1]));
    /* The hard shadow under a 200% scale moves 1 mm in its parent's coordinates: 2 mm on the page.
     */
    CHECK(strstr(svg, "<g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 "
                      "0.000000000 1.000000000 0.039370079 0.000000000)\""));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* A mask's body paints in the coordinates of the scope it masks: its shadow, under a parent
     * turned 30 degrees, centres where the turned shape's centre stands, its image inside the
     * mask's definition. */
    {
        static const char masked[] = COMPOSED_HEAD
            "\\artwork(m){\\group(shadow:(paint:black,offset:(x:0in,y:0in),"
            "blur:0.5mm,opacity:100%)){\\rectangle(x:0in,y:0in,width:1in,"
            "height:0.5in,fill:white)}}\n"
            "\\page(p,width:8in,height:8in){\\group(x:1in,y:1in,rotation:30deg,mask:m){"
            "\\rectangle(x:0in,y:0in,width:2in,height:1in,fill:black)}}\n";
        CHECK(composed_create(&c, masked, fonts, litryn_allocator_system()));
        shade_outputs(&c, out);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        double mx, my;
        CHECK(shade_centre(out[0].data, 0, &mx, &my));
        const double want_mx = 1 + c30 * 0.5 + s30 * 0.25, want_my = 1 - s30 * 0.5 + c30 * 0.25;
        if (fabs(mx - want_mx) > 0.003 || fabs(my - want_my) > 0.003)
        {
            fprintf(stderr, "masked shadow centre %f %f, want %f %f\n", mx, my, want_mx, want_my);
            CHECK(false);
        }
        const char *mask = strstr(out[0].data, "<mask id=");
        const char *image = strstr(out[0].data, "<svg data-image=");
        CHECK(mask && image && mask < image && strstr(mask, "</mask>") > image &&
              scene_occurrences(&out[1], "/S /Alpha") == 1);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k]);
        }
    }
    /* An artwork set in text: its shadow is drawn where the object stands on the page, through
     * the scopes its line paints in, which the stream has closed when the object paints. Under a
     * parent turned 30 degrees its ink centres where the unturned one's turns to. */
    {
#define SET_IN_TEXT(parent) \
    COMPOSED_HEAD "\\artwork(dot){\\group(shadow:(paint:black,offset:(x:0in,y:0in),blur:0.5mm," \
                  "opacity:100%)){\\rectangle(x:0in,y:0in,width:0.5in,height:0.5in," \
                  "fill:black)}}\n" \
                  "\\story(s,through:[f]){Words \\group(width:0.5in,height:0.5in){\\dot} " \
                  "after.}\n" \
                  "\\page(p,width:8in,height:8in){\\group(x:1in,y:1in" parent "){" \
                  "\\frame(f,x:0in,y:0in,width:4in,height:2in)}}\n"
        double ux, uy, tx, ty;
        CHECK(composed_create(&c, SET_IN_TEXT(""), fonts, litryn_allocator_system()));
        shade_outputs(&c, out);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        CHECK(shade_centre(out[0].data, 0, &ux, &uy));
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k]);
        }
        CHECK(
            composed_create(&c, SET_IN_TEXT(",rotation:30deg"), fonts, litryn_allocator_system()));
        shade_outputs(&c, out);
        composed_destroy(&c);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        CHECK(shade_centre(out[0].data, 0, &tx, &ty));
        const double want_tx = 1 + c30 * (ux - 1) + s30 * (uy - 1),
                     want_ty = 1 - s30 * (ux - 1) + c30 * (uy - 1);
        if (fabs(tx - want_tx) > 0.003 || fabs(ty - want_ty) > 0.003)
        {
            fprintf(stderr, "set in text shadow centre %f %f, want %f %f\n", tx, ty, want_tx,
                    want_ty);
            CHECK(false);
        }
        CHECK(ux > 1.2 && uy > 1);
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&out[k]);
        }
#undef SET_IN_TEXT
    }
    /* Refused where paint sees it, at the option. */
    CHECK(composed_refused(COMPOSED_HEAD
                           "\\artwork(a){\\group(glow:(paint:black,blur:0.1mm)){\\rectangle(x:0in,"
                           "y:0in,width:3in,height:0.01in,fill:black)}}\n"
                           "\\page(p,width:6in,height:9in){\\a(x:0in,y:0in)"
                           "\\group(scale:10000%){\\a(x:0in,y:0in)}}\n",
                           fonts, LITRYN_PUBLISHING_HINT_EFFECT_SIZE, "glow:"));
    /* A use under a parent that scales it unevenly: its stroke's pen is the raster's to map, and
     * the shadow stands around the stretched square, centred on it. */
    {
        composed st = {0};
        litryn_vector so[3];
        CHECK(composed_create(&st,
                              COMPOSED_HEAD
                              "\\artwork(a){\\group(shadow:(paint:black,offset:(x:0in,y:0in))){"
                              "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:(paint:black,"
                              "width:6pt))}}\n"
                              "\\page(p,width:6in,height:9in){\\group(x:1in,y:1in,scale:(x:200%,"
                              "y:100%)){\\a(x:0in,y:0in)}}\n",
                              fonts, litryn_allocator_system()));
        shade_outputs(&st, so);
        composed_destroy(&st);
        CHECK(litryn_vector_append(&so[0], "", 1) == LITRYN_OK);
        CHECK(scene_occurrences(&so[0], "data:image/png;base64,") == 1);
        double stretched_x = 0, stretched_y = 0;
        CHECK(shade_centre(so[0].data, 0, &stretched_x, &stretched_y));
        if (fabs(stretched_x - 2) > 0.003 || fabs(stretched_y - 1.5) > 0.003)
        {
            fprintf(stderr, "stretched stroke's shadow centre %f %f, want 2 1.5\n", stretched_x,
                    stretched_y);
            CHECK(false);
        }
        for (size_t k = 0; k < 3; ++k)
        {
            litryn_vector_destroy(&so[k]);
        }
    }
    puts("PASS effects in page space: a turned parent's shadow centred on its shape, a use at a "
         "translation the page's own pixels, a hard offset in page space, a mask's body and an "
         "artwork set in text each where it stands, a stroke stretched unevenly centred on its "
         "shape, refusals at the option");
    return true;
}

/* Blurred shades in CMYK, Lab and spot inks: each image becomes an alpha
 * mask over a rectangle of the ink, so the PDF fills the ink (CMYK `k`, the spot's Separation)
 * through a soft mask of the effect's pixels and SVG shows the ink's preview through the same
 * alpha; those pixels are exactly the RGB effect of the preview colour's. In page space the mask
 * and its rectangle stand inside the scope back to the parent's coordinates. */
static bool composed_shadow_ink(litryn_font_opentype *fonts)
{
#define INKED(shadow, glow, parent) \
    COMPOSED_HEAD "\\page(p,width:6in,height:4in){\\group(" parent "){\\group(x:1in,y:1in," \
                  "shadow:(paint:" shadow ",blur:1mm,opacity:60%),glow:(paint:" glow \
                  ",blur:2mm)){\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:white)}}}\n"
    static const char source[] = INKED("(c:10%,m:20%,y:30%,k:40%)",
                                       "(spot:\"Gold\",fallback:(c:0%,m:20%,y:90%,k:0%))", "x:0in");
    composed c = {0};
    CHECK(composed_create(&c, source, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const char *svg = out[0].data;
    CHECK(scene_occurrences(&out[0], "<mask id=") == 2 &&
          scene_occurrences(&out[0], "data:image/png;base64,") == 2);
    /* Each: a mask holding the image, then a scope through it holding one rectangle of the ink's
     * preview. */
    unsigned preview[2][3];
    char digest[2][65];
    const char *at = svg;
    for (int k = 0; k < 2; ++k)
    {
        at = strstr(at, "<mask id=");
        CHECK(at);
        const char *image = strstr(at, "<svg data-image=\"");
        const char *closed = strstr(at, "</mask><g data-scope=\"1\" mask=\"url(#");
        CHECK(image && closed && image < closed);
        CHECK(sscanf(image + 17, "%*u %*u %64s", digest[k]) == 1);
        const char *rect = strstr(closed, "<path data-graphic=\"");
        CHECK(rect && rect < strstr(closed, "</g>"));
        const char *end = strchr(rect + 20, '"');
        const char *last = end;
        for (int n = 0; n < 3; ++n)
        {
            do
            {
                --last;
            } while (*last != ' ');
        }
        CHECK(sscanf(last, " %u %u %u", &preview[k][0], &preview[k][1], &preview[k][2]) == 3);
        at = closed + 1;
    }
    /* The PDF fills the inks through the masks. */
    CHECK(scene_occurrences(&out[1], ".1 .2 .3 .4 k\n") == 1 &&
          scene_occurrences(&out[1], "/sp0 cs 1 scn\n") == 1 &&
          scene_occurrences(&out[1], "/S /Alpha") >= 2 &&
          scene_occurrences(&out[1], "/Separation /Gold") == 1);
    /* Each ink's rectangle in a transparency group of no colour space of its own, so the ink is
     * not converted to RGB (a DeviceRGB group would make process black rich, a spot process). */
    CHECK(scene_occurrences(&out[1], "/Group << /S /Transparency /I true >>") == 2);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* The same pixels as the preview colours' own effects. */
    char rgb[2][40];
    for (int k = 0; k < 2; ++k)
    {
        snprintf(rgb[k], sizeof(rgb[k]), "(r:%u,g:%u,b:%u)", preview[k][0], preview[k][1],
                 preview[k][2]);
    }
    char plain[1024];
    snprintf(plain, sizeof(plain),
             COMPOSED_HEAD "\\page(p,width:6in,height:4in){\\group(x:0in){\\group(x:1in,y:1in,"
                           "shadow:(paint:%s,blur:1mm,opacity:60%%),glow:(paint:%s,blur:2mm)){"
                           "\\rectangle(x:0in,y:0in,width:1in,height:0.5in,fill:white)}}}\n",
             rgb[0], rgb[1]);
    CHECK(composed_create(&c, plain, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    CHECK(strstr(out[0].data, digest[0]) && strstr(out[0].data, digest[1]) &&
          !scene_occurrences(&out[0], "<mask id="));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* In page space, under a turned parent: the mask and its rectangle inside the scope back. */
    static const char turned[] =
        INKED("(l:40,a:20,b:-30)", "(c:100%,m:0%,y:0%,k:0%)", "rotation:15deg");
    CHECK(composed_create(&c, turned, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    CHECK(scene_occurrences(&out[0], "<mask id=") == 2 &&
          scene_occurrences(&out[0], "transform=\"matrix(0.965925826 0.258819045 -0.258819045 "
                                     "0.965925826 ") == 2);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    /* Gradients: a CMYK linear one and an RGB radial one, each filling the effect's pixels' box
     * through the mask of its pixels (an axial and a radial shading in the PDF, an SVG gradient
     * spanning the rectangle), the pixels those of the first stop's colour. */
    static const char graded[] =
        INKED("\\linear-gradient([(c:100%,m:0%,y:0%,k:0%),(c:0%,m:100%,y:0%,k:0%)],angle:90deg)",
              "\\radial-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)])", "x:0in");
    CHECK(composed_create(&c, graded, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    char graded_digest[2][65];
    {
        const char *g = out[0].data;
        for (int k = 0; k < 2; ++k)
        {
            g = strstr(g, "<mask id=");
            CHECK(g);
            const char *image = strstr(g, "<svg data-image=\"");
            CHECK(image && sscanf(image + 17, "%*u %*u %64s", graded_digest[k]) == 1);
            g = image;
        }
    }
    CHECK(scene_occurrences(&out[0], "<mask id=") == 2 &&
          scene_occurrences(&out[0], "<linearGradient") == 1 &&
          scene_occurrences(&out[0], "<radialGradient") == 1);
    CHECK(scene_occurrences(&out[1], "/ShadingType 2") == 1 &&
          scene_occurrences(&out[1], "/ShadingType 3") == 1 &&
          scene_occurrences(&out[1], "/S /Alpha") >= 2 &&
          scene_occurrences(&out[1], "/Group << /S /Transparency /I true >>") == 2);
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    static const char first_stops[] = INKED("(c:100%,m:0%,y:0%,k:0%)", "(r:255,g:0,b:0)", "x:0in");
    CHECK(composed_create(&c, first_stops, fonts, litryn_allocator_system()));
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    CHECK(strstr(out[0].data, graded_digest[0]) && strstr(out[0].data, graded_digest[1]));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    puts("PASS blurred inks: the PDF fills CMYK, Lab and spot inks and gradients through an alpha "
         "mask of the effect, SVG their previews through it, the preview colours' own pixels");
    return true;
#undef INKED
}

/* The centroid of an effect image's alpha in page inches. */
static void shade_centroid(const unsigned char *alpha, uint32_t w, uint32_t h, const int64_t box[4],
                           double out[2])
{
    double sx = 0, sy = 0, sum = 0;
    for (uint32_t y = 0; y < h; ++y)
    {
        for (uint32_t x = 0; x < w; ++x)
        {
            const double a = alpha[(size_t)y * w + x];
            sx += a * (x + 0.5);
            sy += a * (y + 0.5);
            sum += a;
        }
    }
    const double unit = 4294967296.0;
    out[0] = ((double)box[0] + (double)(box[2] - box[0]) * (sx / sum) / w) / unit;
    out[1] = ((double)box[1] + (double)(box[3] - box[1]) * (sy / sum) / h) / unit;
}

/* Places paint draws per occurrence: a frame's glowing text under a turned
 * parent stands where the same text glows unturned, turned (centroids within a hundredth of an
 * inch); a feather under a turned parent is a mask holding its image in a scope back; a fitted
 * parent's group; a decoration's glow on a paginate's page, the same pixels on each. */
static bool composed_shadow_places(litryn_font_opentype *fonts)
{
#define PLACED(parent) \
    COMPOSED_HEAD "\\style(big, font-size:24pt, leading:28pt)\n" \
                  "\\story(s,through:[f]){\\block(big){HIH}}\n" \
                  "\\page(p,width:6in,height:6in){\n" \
                  "  \\group(x:2in,y:2in" parent "){\\group(glow:(paint:black,blur:1mm," \
                  "opacity:100%)){\\frame(f,x:0in,y:0in,width:2in,height:0.5in)}}\n" \
                  "  \\group(x:1in,y:4in,rotation:20deg){\\group(feather:2mm){" \
                  "\\ellipse(x:0in,y:0in,width:1in,height:0.5in,fill:black)}}\n" \
                  "  \\group(x:3in,y:4in,width:1in,height:1in,fit:contain){\\group(shadow:black){" \
                  "\\rectangle(x:0in,y:0in,width:3in,height:1in,fill:black)}}\n" \
                  "}\n"
    static const char flat[] = PLACED(""), turned[] = PLACED(",rotation:25deg");
    double centre[2][2];
    for (int k = 0; k < 2; ++k)
    {
        composed c = {0};
        CHECK(composed_create(&c, k ? turned : flat, fonts, litryn_allocator_system()));
        litryn_vector out[3];
        shade_outputs(&c, out);
        CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
        const char *svg = out[0].data;
        int64_t box[4];
        char digest[65];
        uint32_t w, h;
        unsigned char *alpha = shade_nth(svg, 0, box, digest, &w, &h);
        CHECK(alpha);
        shade_centroid(alpha, w, h, box, centre[k]);
        free(alpha);
        /* The feather's mask holds its image in a scope back to the turned parent. */
        const char *mask = strstr(svg, "<mask id=");
        CHECK(mask &&
              strstr(mask, "<g data-scope=\"1\" transform=\"matrix(0.939") <
                  strstr(mask, "<svg data-image=") &&
              strstr(mask, "<svg data-image=") < strstr(mask, "</mask>"));
        /* Glow, feather, the fitted group's shadow. */
        CHECK(scene_occurrences(&out[0], "data:image/png;base64,") == 3);
        for (size_t n = 0; n < 3; ++n)
        {
            litryn_vector_destroy(&out[n]);
        }
        composed_destroy(&c);
    }
    /* Unturned, the glow is in its parent's coordinates (the page moved by (2, 2)), centred at v;
     * turned 25 degrees, in page space at (2, 2) + R v. */
    const double t = 25 * 3.14159265358979323846 / 180;
    const double vx = centre[0][0], vy = centre[0][1];
    const double want[2] = {2 + cos(t) * vx + sin(t) * vy, 2 - sin(t) * vx + cos(t) * vy};
    if (fabs(centre[1][0] - want[0]) > 0.01 || fabs(centre[1][1] - want[1]) > 0.01)
    {
        fprintf(stderr, "turned text glow centre %f %f, want %f %f\n", centre[1][0], centre[1][1],
                want[0], want[1]);
        CHECK(false);
    }
    /* A decoration on every page of a paginate: one glow per page, the same pixels. */
    char decorated[4096];
    int n = snprintf(decorated, sizeof(decorated), "%s",
                     COMPOSED_HEAD "\\artwork(mark){\\group(glow:(paint:black,blur:1mm)){"
                                   "\\rectangle(x:0.2in,y:0.2in,width:0.3in,height:0.3in,"
                                   "fill:black)}}\n"
                                   "\\paginate(t,width:4in,height:3in,margin:0.75in,"
                                   "decorations:[mark]){");
    for (int k = 0; k < 120; ++k)
    {
        n += snprintf(decorated + n, sizeof(decorated) - (size_t)n, "words ");
    }
    snprintf(decorated + n, sizeof(decorated) - (size_t)n, "end.}\n");
    composed c = {0};
    CHECK(composed_create(&c, decorated, fonts, litryn_allocator_system()));
    litryn_vector out[3];
    shade_outputs(&c, out);
    CHECK(litryn_vector_append(&out[0], "", 1) == LITRYN_OK);
    const size_t pages = scene_occurrences(&out[1], "/Type /Page /Parent");
    /* This harness sets the paginate's first page (continuations need the flow's passes); the CLI
     * sets all four of it, a glow on each (STATUS). */
    CHECK(pages >= 1 && scene_occurrences(&out[0], "data:image/png;base64,") == pages);
    int64_t box[4];
    char d0[65], d1[65];
    uint32_t w, h;
    free(shade_nth(out[0].data, 0, box, d0, &w, &h));
    if (pages > 1)
    {
        free(shade_nth(out[0].data, 1, box, d1, &w, &h));
        CHECK(!strcmp(d0, d1));
    }
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&out[k]);
    }
    composed_destroy(&c);
    puts("PASS effects per occurrence: text glowing under a turned parent where its unturned glow "
         "turns to, a feather's mask in page space, a fitted parent, a decoration's glow");
    return true;
#undef PLACED
}

/* Kept shadows and glows: a warm build takes every effect from the cache and writes exactly the
 * bytes of a cold build (no cache); verify rasterizes them again and agrees; text changed
 * elsewhere rasterizes nothing; an effect changed is computed again, and what no build uses goes.
 * Every allocation failing in turn while it fills leaves no allocation and no entry behind. */
static bool composed_shadow_cache(litryn_font_opentype *fonts)
{
#define SHADED(words) \
    COMPOSED_HEAD "\\story(s,through:[f]){" words "}\n" \
                  "\\page(p,width:6in,height:9in){\n" \
                  "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n" \
                  "  \\group(x:1in,y:1in,rotation:20deg,shadow:(blur:2mm),glow:white){\n" \
                  "    \\rectangle(x:0in,y:0in,width:2in,height:1in,fill:black)}\n" \
                  "  \\group(shadow:black){\\ellipse(x:3in,y:3in,width:1in,height:1in," \
                  "fill:black)}\n" \
                  "}\n"
    static const char first[] = SHADED("Shadowed words."),
                      typed[] = SHADED("Shadowed words, typed.");
    litryn_effect_cache *cache = NULL;
    CHECK(litryn_effect_cache_create(litryn_allocator_system(), SIZE_MAX, &cache) == LITRYN_OK);
    size_t hits, misses, entries;
    composed cold = {0}, warm = {.effects = {.cache = cache}};
    CHECK(composed_create(&cold, first, fonts, litryn_allocator_system()));
    CHECK(composed_create(&warm, first, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(!hits && misses == 3 && entries == 3);
    composed_destroy(&warm);
    warm = (composed){.effects = {.cache = cache}};
    CHECK(composed_create(&warm, first, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 3 && misses == 3 && entries == 3);
    litryn_vector a[3], b[3];
    shade_outputs(&cold, a);
    shade_outputs(&warm, b);
    CHECK(shade_outputs_equal(a, b));
    /* Verify: each kept effect rasterized cold too, equal. */
    composed verified = {.effects = {.cache = cache, .verify = true}};
    CHECK(composed_create(&verified, first, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 6 && misses == 3);
    composed_destroy(&verified);
    /* The cache gone, the scenes keep the pixels they share. */
    composed_destroy(&cold);
    /* Typing elsewhere rasterizes nothing. */
    composed again = {.effects = {.cache = cache}};
    CHECK(composed_create(&again, typed, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 9 && misses == 3 && entries == 3);
    composed_destroy(&again);
    /* A changed effect is computed again; the one no build uses is dropped. */
    static const char moved[] =
        COMPOSED_HEAD "\\story(s,through:[f]){Shadowed words.}\n"
                      "\\page(p,width:6in,height:9in){\n"
                      "  \\frame(f,x:0in,y:7in,width:4in,height:1in)\n"
                      "  \\group(x:1in,y:1in,rotation:20deg,shadow:(blur:3mm),glow:white){\n"
                      "    \\rectangle(x:0in,y:0in,width:2in,height:1in,fill:black)}\n"
                      "}\n";
    again = (composed){.effects = {.cache = cache}};
    CHECK(composed_create(&again, moved, fonts, litryn_allocator_system()));
    litryn_effect_cache_counts(cache, &hits, &misses, &entries);
    CHECK(hits == 10 && misses == 4 && entries == 2);
    litryn_effect_cache_destroy(cache);
    litryn_vector c3[3];
    shade_outputs(&warm, c3); /* Its pixels outlive the cache. */
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&c3[k]);
    }
    composed_destroy(&warm);
    composed_destroy(&again);
    /* Allocation failures in the cache's own memory while it fills. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        cache = NULL;
        if (litryn_effect_cache_create(test_allocator_make(&failing), SIZE_MAX, &cache) !=
            LITRYN_OK)
        {
            CHECK(!cache && !failing.live_count);
            continue;
        }
        composed attempt = {.effects = {.cache = cache}};
        const bool made = composed_try(&attempt, first, fonts);
        litryn_effect_cache_counts(cache, &hits, &misses, &entries);
        if (made)
        {
            composed_destroy(&attempt);
        }
        litryn_effect_cache_destroy(cache);
        cache = NULL;
        CHECK(!failing.live_count && !failing.metadata_error);
        if (made && entries == 3)
        {
            break;
        }
    }
#undef SHADED
    puts("PASS kept shadows and glows: warm equals cold byte for byte, verify agrees, typing "
         "elsewhere rasterizes nothing, a changed effect is computed again, failures leave "
         "nothing");
    return true;
}

#endif
