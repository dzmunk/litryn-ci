/* Proof output: images, PDF, SVG, PNG and TIFF paint, shapes, edges, colours, print profiles. */
#ifndef LITRYN_NATIVE_SCENE_PROOF_CHECKS_H
#define LITRYN_NATIVE_SCENE_PROOF_CHECKS_H

static bool native_image_resources(litryn_font_opentype *fonts, const char *proof_path)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  "
        "\\group(x:2in,y:2in,width:2in,height:2in,clip:bounds){\\image(\"images/"
        "one.png\",x:-1in,y:-0.5in,width:4in)}\n"
        "  \\frame(text,x:1in,y:2in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "  "
        "\\group(x:1in,y:2in,width:4in,height:2in,clip:bounds){\\image(\"images/"
        "one.png\",x:-2in,y:-2in,width:8in)}\n"
        "}\n"
        "\\story(story,through:[text]){\\block(composer:line){Current native text}}\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(image_graph(&f, "images/one.png", test_png_bytes, sizeof(test_png_bytes), &graph));
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 91,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !publication && report.native.phase == LITRYN_NATIVE_INSPECTION);
#if !LITRYN_NATIVE_RASTER
    (void)proof_path;
    (void)test_png_bytes;
    (void)test_png_digest;
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS explicit unavailable PNG provider refusal with source retained");
    return true;
#else
    test_allocator_state image_memory = {0};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(
              test_allocator_make(&image_memory), test_png_bytes, sizeof(test_png_bytes),
              (litryn_raster_limits){
                  .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8},
              test_png_digest, &image, NULL) == LITRYN_OK);
    litryn_raster_image *resources[] = {image, image};
    q.resources = resources;
    q.resource_count = 2;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          !publication);
    q.resource_count = 1;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *original = litryn_native_publication_scene(publication);
    const litryn_native_presentation *child;
    CHECK(litryn_native_scene_child(original, 0, &child) == LITRYN_OK);
    const litryn_native_scene_text children[] = {
        {.native = child, .stand = *litryn_native_scene_stand(original, 0)}};
    test_allocator_state memory = {0};
    litryn_native_scene *scene = NULL;
    CHECK(litryn_native_scene_create(test_allocator_make(&memory), f.source, f.authored,
                                     graph.result, 91, children, 1, resources, 1, scene_limits(),
                                     NULL, &scene) == LITRYN_OK);
    const size_t attempts = memory.attempts;
    const size_t live = memory.live_count;
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_native_scene *sentinel = scene;
        CHECK(litryn_native_scene_create(
                  test_allocator_make(&memory), f.source, f.authored, graph.result, 91, children, 1,
                  resources, 1, scene_limits(), NULL, &sentinel) == LITRYN_ERROR_OUT_OF_MEMORY &&
              sentinel == scene);
        CHECK(memory.live_count == live && !memory.metadata_error && image_memory.live_count == 3);
        memory.fail_on_attempt = 0;
    }
    litryn_native_scene_view view;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK);
    litryn_native_edit_view edits;
    litryn_native_edit_view child_edits;
    CHECK(litryn_native_edit_get(view.interaction, &edits) == LITRYN_OK);
    CHECK(litryn_native_edit_get(child->interaction.geometry, &child_edits) == LITRYN_OK);
    CHECK(edits.targets == child_edits.targets && edits.count == child_edits.count &&
          edits.targets > 0);
    litryn_raster_image_destroy(image); /* Both scene owners retain the exact byte resource. */
    CHECK(image_memory.live_count == 3);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_text_svg_work work;
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_pdf_checks(scene, proof_path, "images", 1, 1, 0));
    CHECK(work.graphics == 2 && scene_occurrences(&svg, "data-image=") == 2);
    CHECK(scene_occurrences(
              &svg,
              "href=\"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAGCAYAAAD+Bd/"
              "7AAAA0UlEQVR4AQHGADn/AAAAWv8eAFr/PABa/1oAWv94AFr/lgBa/7QAWv/SAFr/AAAoWv8eKFr/PCha/"
              "1ooWv94KFr/liha/7QoWv/SKFr/AABQWv8eUFr/PFBa/1pQWv94UFr/llBa/7RQWv/SUFr/AAB4Wv8eeFr/"
              "PHha/1p4Wv94eFr/lnha/7R4Wv/SeFr/AACgWv8eoFr/PKBa/1qgWv94oFr/lqBa/7SgWv/SoFr/"
              "AADIWv8eyFr/PMha/1rIWv94yFr/lsha/7TIWv/SyFr/cwJnIS4P5xQAAAAASUVORK5CYII=\"") == 1);
    /* Each image is whole in its own coordinates; what shows is its group's box. */
    CHECK(scene_occurrences(&svg, "clip-path=\"url(#litryn-clip-") == 2);
    CHECK(scene_occurrences(&svg, "viewBox=\"-1.000000000 -0.500000000 4.000000000 3.000000000\" "
                                  "overflow=\"hidden\"") == 1);
    CHECK(scene_occurrences(&svg, "<use x=\"-2.000000000\" y=\"-2.000000000\" "
                                  "width=\"8.000000000\" height=\"6.000000000\" href=\"#") == 1);
    CHECK(scene_occurrences(
              &svg,
              "data-image=\"1 0 27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019 "
              "-4294967296 -2147483648 12884901888 10737418240 -4294967296 -2147483648 "
              "12884901888 10737418240 -4294967296 -2147483648 12884901888 10737418240\"") == 1);
    size_t first_image = SIZE_MAX, first_text = SIZE_MAX, second_image = SIZE_MAX;
    for (size_t at = 0; at + 12 <= svg.length; ++at)
    {
        const char *p = (const char *)svg.data + at;
        if (!memcmp(p, "data-image=", 11))
        {
            if (first_image == SIZE_MAX)
                first_image = at;
            else
                second_image = at;
        }
        if (!memcmp(p, "<use href=", 10) && first_text == SIZE_MAX)
            first_text = at;
    }
    CHECK(first_image < first_text && first_text < second_image && second_image < svg.length);
    const size_t original_length = svg.length;
    const litryn_text_svg_work original_work = work;
    litryn_text_svg_limits tight = svg_limits();
    tight.output_bytes = 64;
    CHECK(scene_svg(scene, litryn_allocator_system(), tight, &svg, &work) == LITRYN_ERROR_LIMIT);
    CHECK(svg.length == original_length && !memcmp(&work, &original_work, sizeof(work)));
    litryn_vector_destroy(&svg);
    litryn_native_scene_destroy(scene);
    CHECK(!memory.live_count && !memory.metadata_error && image_memory.live_count == 3);
    litryn_native_publication_destroy(publication);
    CHECK(!image_memory.live_count && !image_memory.metadata_error);
    puts("PASS native PNG identity resolution, exact mixed paint, no image caret, detached "
         "lifetime and allocation failures");
    return true;
#endif
}

#if LITRYN_NATIVE_RASTER
/* EXIF's orientations in output (PUBLISHING "Immutable image paint"): the 8x8 grey JPEG of
 * native_jpeg_paint with an Exif APP1 stating orientation o, placed 2in wide at (1in, 1in). PDF
 * composes the orientation with the placing matrix and SVG draws the stored picture under its
 * matrix with image-orientation:none; each takes the stored picture's corners where EXIF shows
 * them (an oracle written from EXIF's table, not the writers' tables). Orientation 1 writes as
 * an image with no orientation always has. A grey ICC profile in APP2 is carried as /ICCBased. */
static bool native_jpeg_orientation(litryn_font_opentype *fonts, const unsigned char *grey,
                                    size_t grey_size)
{
    /* Displayed (X, Y), Y down, of stored (s, t), t down, both in the unit square. */
    static const signed char shown[9][6] = {{0},
                                            {1, 0, 0, 0, 1, 0},
                                            {-1, 0, 1, 0, 1, 0},
                                            {-1, 0, 1, 0, -1, 1},
                                            {1, 0, 0, 0, -1, 1},
                                            {0, 1, 0, 1, 0, 0},
                                            {0, -1, 1, 1, 0, 0},
                                            {0, -1, 1, -1, 0, 1},
                                            {0, 1, 0, -1, 0, 1}};
    unsigned char profile[160] = {0, 0, 0, 160};
    memcpy(profile + 8, "\x02\x10\0\0mntrGRAYXYZ ", 16);
    memcpy(profile + 36, "acsp", 4);
    for (unsigned o = 1; o <= 8; ++o)
    {
        /* SOI and APP0, the Exif APP1 (big-endian TIFF, one IFD0 entry), the profile at 8,
         * then the rest. */
        unsigned char file[1024];
        size_t n = 20;
        memcpy(file, grey, n);
        static const unsigned char exif[] = {
            0xFF, 0xE1, 0,    34,   'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8,
            0,    1,    0x01, 0x12, 0,   3,   0,   0,   0, 1, 0,   0,   0, 0,  0, 0, 0, 0};
        memcpy(file + n, exif, sizeof(exif));
        file[n + 29] = (unsigned char)o;
        n += sizeof(exif);
        if (o == 8)
        {
            static const unsigned char app2[] = {0xFF, 0xE2, 0,   2 + 14 + 160, 'I', 'C', 'C', '_',
                                                 'P',  'R',  'O', 'F',          'I', 'L', 'E', 0,
                                                 1,    1};
            memcpy(file + n, app2, sizeof(app2));
            memcpy(file + n + sizeof(app2), profile, sizeof(profile));
            n += sizeof(app2) + sizeof(profile);
        }
        memcpy(file + n, grey + 20, grey_size - 20);
        n += grey_size - 20;
        const char *source =
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\image(\"images/turned.jpg\",x:1in,y:1in,width:2in)\n"
            "  \\frame(f,x:1in,y:4in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Turned}}\n";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
        CHECK(litryn_library_bank_supply_asset(bank, "images/turned.jpg", file, n) == LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_library_bank_destroy(bank);
        const litryn_raster_limits limits = {
            .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), file, n, limits, NULL, &image,
                                         NULL) == LITRYN_OK);
        CHECK(litryn_raster_image_view(image).image_colour.orientation == o);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .hyphenation = TEST_HYPHENATION,
            .publication = 113,
            .projection = {4000000, 200000, 2000000, 1000, 64000000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024,
            .resources = &image,
            .resource_count = 1};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        litryn_raster_image_destroy(image);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
        /* The image's matrix: the last cm before its Do. */
        const char *draw = NULL;
        for (size_t at = 0; at + 6 <= pdf.length && !draw; ++at)
        {
            draw = !memcmp((const char *)pdf.data + at, "cm /im", 6) ? (const char *)pdf.data + at
                                                                     : NULL;
        }
        CHECK(draw);
        const char *start = draw;
        while (start > (const char *)pdf.data && start[-1] != '\n' && start[-1] != 'q')
        {
            --start;
        }
        double m[6];
        CHECK(sscanf(start, " %lf %lf %lf %lf %lf %lf", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) ==
              6);
        /* Image space (u, v), v up, holds stored (u, 1 - v); the page is in inches, y down. */
        for (unsigned corner = 0; corner < 4; ++corner)
        {
            const double s = corner & 1, t = corner >> 1;
            const signed char *e = shown[o];
            const double x = e[0] * s + e[1] * t + e[2], y = e[3] * s + e[4] * t + e[5];
            const double u = s, v = 1 - t;
            const double px = m[0] * u + m[2] * v + m[4], py = m[1] * u + m[3] * v + m[5];
            CHECK(px > 1 + 2 * x - 1e-6 && px < 1 + 2 * x + 1e-6 && py > 1 + 2 * y - 1e-6 &&
                  py < 1 + 2 * y + 1e-6);
        }
        CHECK(!scene_occurrences(&pdf, " -0 ") && !scene_occurrences(&pdf, "\n-0 "));
        size_t carried = 0;
        for (size_t at = 0; at + 7 + sizeof(profile) <= pdf.length; ++at)
        {
            carried +=
                !memcmp((const char *)pdf.data + at, "stream\n", 7) &&
                !memcmp((const char *)pdf.data + at + 7, profile, sizeof(profile)) &&
                !memcmp((const char *)pdf.data + at + 7 + sizeof(profile), "\nendstream", 10);
        }
        CHECK(scene_occurrences(&pdf, "/ColorSpace [/ICCBased ") == (o == 8 ? 1u : 0u) &&
              scene_occurrences(&pdf, "<< /N 1 /Length ") == (o == 8 ? 1u : 0u) &&
              carried == (o == 8 ? 1u : 0u));
        litryn_vector_destroy(&pdf);
        litryn_vector svg;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                           &work) == LITRYN_OK);
        CHECK(litryn_vector_append(&svg, "", 1) == LITRYN_OK);
        const char *tag = strstr(svg.data, "href=\"data:image/jpeg");
        CHECK(tag);
        while (tag > (const char *)svg.data && strncmp(tag, "<image", 6))
        {
            --tag;
        }
        CHECK(strstr(tag, "style=\"image-orientation:none\"") &&
              strstr(tag, "style=\"image-orientation:none\"") < strchr(tag, '>'));
        const char *matrix = strstr(tag, "transform=\"matrix(");
        if (o == 1)
        {
            CHECK(!matrix || matrix > strchr(tag, '>'));
        }
        else
        {
            double box[2];
            const char *at = strstr(tag, "width=\"");
            CHECK(at && sscanf(at, "width=\"%lf\" height=\"%lf\"", &box[0], &box[1]) == 2 &&
                  matrix &&
                  sscanf(matrix, "transform=\"matrix(%lf %lf %lf %lf %lf %lf)", &m[0], &m[1], &m[2],
                         &m[3], &m[4], &m[5]) == 6);
            /* The SVG's user units are the page's: the same corners where the PDF's are, in
             * whatever unit width 2in became (its displayed width is box's across). */
            const double unit = (o >= 5 ? box[1] : box[0]) / 2;
            for (unsigned corner = 0; corner < 4; ++corner)
            {
                const double s = corner & 1, t = corner >> 1;
                const signed char *e = shown[o];
                const double x = e[0] * s + e[1] * t + e[2], y = e[3] * s + e[4] * t + e[5];
                const double ls = s * box[0], lt = t * box[1];
                const double px = m[0] * ls + m[2] * lt + m[4], py = m[1] * ls + m[3] * lt + m[5];
                CHECK(px > unit * (1 + 2 * x) - 1e-3 && px < unit * (1 + 2 * x) + 1e-3 &&
                      py > unit * (1 + 2 * y) - 1e-3 && py < unit * (1 + 2 * y) + 1e-3);
            }
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts("PASS JPEG orientation: EXIF's eight in PDF and SVG, the stored corners where EXIF shows "
         "them, image-orientation:none; a grey profile as /ICCBased");
    return true;
}
#endif

/* JPEG images paint as their files: PDF embeds each image's exact bytes with DCTDecode, in
 * DeviceGray or DeviceCMYK inverted by its Decode array (Adobe's convention), with no soft mask;
 * SVG embeds them as image/jpeg. Original 8x8 fixtures: a progressive grey and an Adobe CMYK. The
 * grey file ends in bytes after its EOI (a camera's trailer), which are the file's, not the
 * image's: output embeds the bytes through EOI. */
static bool native_jpeg_paint(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const unsigned char grey[] = {
        255, 216, 255, 224, 0,   16,  74,  70,  73,  70,  0,   1,   1,   0,   0,   1,   0,   1,
        0,   0,   255, 219, 0,   67,  0,   16,  11,  12,  14,  12,  10,  16,  14,  13,  14,  18,
        17,  16,  19,  24,  40,  26,  24,  22,  22,  24,  49,  35,  37,  29,  40,  58,  51,  61,
        60,  57,  51,  56,  55,  64,  72,  92,  78,  64,  68,  87,  69,  55,  56,  80,  109, 81,
        87,  95,  98,  103, 104, 103, 62,  77,  113, 121, 112, 100, 120, 92,  101, 103, 99,  255,
        194, 0,   11,  8,   0,   8,   0,   8,   1,   1,   17,  0,   255, 196, 0,   20,  0,   1,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   255, 218,
        0,   8,   1,   1,   0,   0,   0,   1,   63,  255, 196, 0,   21,  16,  1,   1,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   0,   255, 218, 0,   8,
        1,   1,   0,   1,   5,   2,   48,  191, 255, 196, 0,   20,  16,  1,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   255, 218, 0,   8,   1,   1,
        0,   6,   63,  2,   127, 255, 196, 0,   21,  16,  1,   1,   0,   0,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   97,  255, 218, 0,   8,   1,   1,   0,   1,
        63,  33,  131, 255, 218, 0,   8,   1,   1,   0,   0,   0,   16,  255, 0,   255, 196, 0,
        21,  16,  1,   1,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
        0,   49,  255, 218, 0,   8,   1,   1,   0,   1,   63,  16,  139, 255, 217};
    static const unsigned char cmyk[] = {
        255, 216, 255, 238, 0,   14,  65,  100, 111, 98,  101, 0,   100, 0,   0,   0,   0,   0,
        255, 219, 0,   67,  0,   16,  11,  12,  14,  12,  10,  16,  14,  13,  14,  18,  17,  16,
        19,  24,  40,  26,  24,  22,  22,  24,  49,  35,  37,  29,  40,  58,  51,  61,  60,  57,
        51,  56,  55,  64,  72,  92,  78,  64,  68,  87,  69,  55,  56,  80,  109, 81,  87,  95,
        98,  103, 104, 103, 62,  77,  113, 121, 112, 100, 120, 92,  101, 103, 99,  255, 192, 0,
        20,  8,   0,   8,   0,   8,   4,   67,  17,  0,   77,  17,  0,   89,  17,  0,   75,  17,
        0,   255, 196, 0,   31,  0,   0,   1,   5,   1,   1,   1,   1,   1,   1,   0,   0,   0,
        0,   0,   0,   0,   0,   1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  255, 196,
        0,   181, 16,  0,   2,   1,   3,   3,   2,   4,   3,   5,   5,   4,   4,   0,   0,   1,
        125, 1,   2,   3,   0,   4,   17,  5,   18,  33,  49,  65,  6,   19,  81,  97,  7,   34,
        113, 20,  50,  129, 145, 161, 8,   35,  66,  177, 193, 21,  82,  209, 240, 36,  51,  98,
        114, 130, 9,   10,  22,  23,  24,  25,  26,  37,  38,  39,  40,  41,  42,  52,  53,  54,
        55,  56,  57,  58,  67,  68,  69,  70,  71,  72,  73,  74,  83,  84,  85,  86,  87,  88,
        89,  90,  99,  100, 101, 102, 103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122,
        131, 132, 133, 134, 135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162,
        163, 164, 165, 166, 167, 168, 169, 170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194,
        195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212, 213, 214, 215, 216, 217, 218, 225,
        226, 227, 228, 229, 230, 231, 232, 233, 234, 241, 242, 243, 244, 245, 246, 247, 248, 249,
        250, 255, 218, 0,   14,  4,   67,  0,   77,  0,   89,  0,   75,  0,   0,   63,  0,   175,
        224, 175, 249, 103, 85,  255, 0,   225, 14,  255, 0,   166, 127, 165, 21,  232, 21,  255,
        217};
    unsigned char grey_file[sizeof(grey) + 8];
    memcpy(grey_file, grey, sizeof(grey));
    memcpy(grey_file + sizeof(grey), "trailer!", 8);
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in){\n"
        "  \\group(shadow:(paint:(r:200,g:30,b:30),blur:0mm,opacity:100%)){"
        "\\image(\"images/grey.jpg\",x:1in,y:1in,width:2in)}\n"
        "  \\image(\"images/cmyk.jpeg\",x:3in,y:1in,width:2in)\n"
        "  \\frame(f,x:1in,y:4in,width:4in,height:2in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){JPEG paint}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "images/grey.jpg", grey_file, sizeof(grey_file)) ==
              LITRYN_OK &&
          litryn_library_bank_supply_asset(bank, "images/cmyk.jpeg", cmyk, sizeof(cmyk)) ==
              LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *images[2] = {NULL, NULL};
    CHECK(litryn_raster_image_create(litryn_allocator_system(), grey_file, sizeof(grey_file),
                                     limits, NULL, &images[0], NULL) == LITRYN_OK &&
          litryn_raster_image_create(litryn_allocator_system(), cmyk, sizeof(cmyk), limits, NULL,
                                     &images[1], NULL) == LITRYN_OK);
    const litryn_raster_view gv = litryn_raster_image_view(images[0]);
    const litryn_raster_view cv = litryn_raster_image_view(images[1]);
    CHECK(gv.encoded_bytes == sizeof(grey_file) && gv.image_bytes == sizeof(grey) &&
          cv.encoded_bytes == sizeof(cmyk) && cv.image_bytes == sizeof(cmyk));
    CHECK(gv.format == LITRYN_RASTER_JPEG && gv.components == 1 && !gv.inverted &&
          cv.components == 4 && cv.inverted && cv.colour == LITRYN_JPEG_CMYK);
    /* In digest order, as every owner hands resources on. */
    if (memcmp(gv.digest, cv.digest, 32) > 0)
    {
        litryn_raster_image *t = images[0];
        images[0] = images[1];
        images[1] = t;
    }
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 113,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024,
                                           .resources = images,
                                           .resource_count = 2};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_raster_image_destroy(images[0]);
    litryn_raster_image_destroy(images[1]);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == 2 && !scene_occurrences(&pdf, "/SMask "));
    /* The grey JPEG's hard shadow: a rectangle of what shows of it, in the shadow's paint. */
    CHECK(scene_occurrences(&pdf, ".784313725 .117647059 .117647059 rg\n") == 1);
    CHECK(scene_occurrences(&pdf, "/Filter /DCTDecode ") == 2);
    CHECK(scene_occurrences(&pdf, " /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter "
                                  "/DCTDecode") == 1);
    CHECK(scene_occurrences(&pdf, " /ColorSpace /DeviceCMYK /Decode [1 0 1 0 1 0 1 0] "
                                  "/BitsPerComponent 8 /Filter /DCTDecode") == 1);
    /* Each image's exact bytes, as one stream; the grey file's trailer is not embedded. */
    const unsigned char *files[2] = {grey, cmyk};
    const size_t sizes[2] = {sizeof(grey), sizeof(cmyk)};
    for (size_t k = 0; k < 2; ++k)
    {
        size_t found = 0;
        for (size_t i = 0; i + sizes[k] <= pdf.length; ++i)
        {
            found += !memcmp((const unsigned char *)pdf.data + i, files[k], sizes[k]) &&
                     !memcmp((const unsigned char *)pdf.data + i - 7, "stream\n", 7) &&
                     !memcmp((const unsigned char *)pdf.data + i + sizes[k], "\nendstream", 10);
        }
        CHECK(found == 1);
    }
    CHECK(!scene_occurrences(&pdf, "trailer!"));
    litryn_vector_destroy(&pdf);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&svg, "href=\"data:image/jpeg;base64,/9j/") == 2 &&
          !scene_occurrences(&svg, "data:image/png"));
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS JPEG paint: exact bytes in PDF by DCTDecode, grey and inverted CMYK, image/jpeg "
         "in SVG");
    return native_jpeg_orientation(fonts, grey, sizeof(grey));
#endif
}

/* Placed PDF pages: a page of a two-page PDF becomes a form XObject, its box and rotation the
 * form's box and matrix, its content stream's exact bytes and filter the form's, and every object
 * its resources reach copied and renumbered, a reference to a free object written null. SVG, which
 * renders no PDF, draws the page's box with the file's name, the page and the notice. */
static bool native_pdf_paint(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char *const objects[] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 /MediaBox [0 0 144 72] >>",
        "<< /Type /Page /Parent 2 0 R /Contents 5 0 R /Resources << /Font << /F 6 0 R >> "
        "/XObject << /X 7 0 R >> /Gone 40 0 R >> >>",
        "<< /Type /Page /Parent 2 0 R /Rotate 90 /CropBox [10 0 154 72] /MediaBox [0 0 216 72] "
        "/Contents 5 0 R /Resources 8 0 R /Group << /S /Transparency /CS /DeviceRGB >> >>",
        "<< /Length 23 >>\nstream\n0 0 1 rg 0 0 50 50 re f\nendstream",
        "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] "
        "/CharProcs << >> /Encoding << /Differences [] >> /FirstChar 0 /LastChar 0 /Widths [0] "
        ">>",
        "<< /Type /XObject /Subtype /Form /BBox [0 0 1 1] /Length 4 >>\nstream\nn n \nendstream",
        "<< /XObject << /X 7 0 R >> >>"};
    char file[4096];
    size_t offsets[9] = {0};
    int n = snprintf(file, sizeof(file), "%%PDF-1.4\n");
    for (size_t k = 0; k < 8; ++k)
    {
        offsets[k + 1] = (size_t)n;
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1,
                      objects[k]);
    }
    const int xref = n;
    n += snprintf(file + n, sizeof(file) - (size_t)n, "xref\n0 9\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 8; ++k)
    {
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%010zu 00000 n \n", offsets[k]);
    }
    n += snprintf(file + n, sizeof(file) - (size_t)n,
                  "trailer\n<< /Size 9 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", xref);
    CHECK(n > 0 && (size_t)n < sizeof(file));
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in){\n"
        "  \\image(\"art/leaflet.pdf\",x:1in,y:1in)\n"
        "  \\image(\"art/leaflet.pdf\",x:1in,y:3in,pdf-page:2,width:2in)\n"
        "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Placed pages}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "art/leaflet.pdf", file, (size_t)n) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)file,
                                     (size_t)n, limits, NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 114,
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
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Two forms: page 1 upright from its inherited media box, page 2 turned a quarter clockwise
     * from its crop box, with its transparency group. Each copies what its resources reach. */
    CHECK(scene_occurrences(&pdf, "/Subtype /Form /BBox [0 0 144 72] /Matrix [1 0 0 1 0 0] "
                                  "/Resources << /Font << /F ") == 1);
    CHECK(scene_occurrences(&pdf, "/Subtype /Form /BBox [10 0 154 72] /Matrix [0 -1 1 0 0 154] "
                                  "/Resources ") == 1);
    CHECK(scene_occurrences(&pdf, "/Group << /S /Transparency /CS /DeviceRGB >> /Length ") == 1);
    CHECK(scene_occurrences(&pdf, "/Gone null >>") == 1);
    CHECK(scene_occurrences(&pdf, "stream\n0 0 1 rg 0 0 50 50 re f\nendstream") == 2);
    CHECK(scene_occurrences(&pdf, "/Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] ") == 1);
    CHECK(scene_occurrences(&pdf, "/Subtype /Form /BBox [0 0 1 1] /Length 4 >>\nstream\nn n "
                                  "\nendstream") == 2);
    /* Neither the page dictionaries nor the page tree are copied. */
    CHECK(!scene_occurrences(&pdf, "/Rotate 90") && !scene_occurrences(&pdf, "/CropBox [10 0") &&
          !scene_occurrences(&pdf, "/Kids [3 0 R 4 0 R]"));
    /* Each form scaled from its box in points to the placed size, drawn from a page's first
     * graphics state whatever the page around it has set (its CMYK black). */
    CHECK(scene_occurrences(&pdf, "cm 0 g 0 G 1 w 0 J 0 j 10 M [] 0 d /im") == 2);
    litryn_vector_destroy(&pdf);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&svg, "href=\"data:image/svg+xml;base64,") == 2 &&
          !scene_occurrences(&svg, "%PDF"));
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS placed PDF paint: pages as form XObjects with box, rotation, group and their "
         "objects copied and renumbered; SVG draws each page's box");
    return true;
#endif
}

/* A placed SVG paints as native records, alike in PDF and SVG: its window's clip and viewport map
 * as scopes, its shapes as filled and stroked paths of the image's source, an even-odd fill and
 * clip, a miter limit, a gradient with its own geometry and a translucent group. */
static bool native_svg_paint(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><defs><linearGradient id=\"g\"><stop stop-color=\"#102030\"/><stop offset=\"1\" "
        "stop-color=\"#f0e0d0\"/></linearGradient><clipPath id=\"c\" clip-rule=\"evenodd\"><path "
        "d=\"M0 0h200v100H0z M50 25h100v50H50z\"/></clipPath></defs><rect width=\"200\" "
        "height=\"100\" fill=\"url(#g)\"/><g opacity=\"0.5\" clip-path=\"url(#c)\"><path d=\"M10 "
        "10h80v80h-80z M30 30h40v40h-40z\" fill=\"#c03\" fill-rule=\"evenodd\"/></g><path d=\"M110 "
        "90l40-80l40 80\" fill=\"none\" stroke=\"#036\" stroke-width=\"6\" "
        "stroke-miterlimit=\"8\"/></svg>";
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:0in){\n"
        "  \\image(\"art/mark.svg\",x:1in,y:1in)\n"
        "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Placed drawing}}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "art/mark.svg", drawing, sizeof(drawing) - 1) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     sizeof(drawing) - 1, limits, NULL, &image, NULL) == LITRYN_OK);
    CHECK(litryn_raster_image_view(image).format == LITRYN_RASTER_SVG &&
          litryn_raster_image_view(image).drawing->item_count == 5);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 115,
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
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(!scene_occurrences(&pdf, "/Subtype /Image") && !scene_occurrences(&pdf, "<svg"));
    CHECK(scene_occurrences(&pdf, "/ShadingType 2 ") == 1);
    CHECK(scene_occurrences(&pdf, "f*\n") == 1 && scene_occurrences(&pdf, "W* n\n") >= 1);
    CHECK(scene_occurrences(&pdf, " j 8 M S") == 1);
    litryn_vector_destroy(&pdf);
    litryn_vector svg;
    CHECK(litryn_vector_init(&svg, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&svg, "data-image=") == 1 &&
          scene_occurrences(&svg, "data-graphic=") == 3);
    CHECK(scene_occurrences(&svg, " fill-rule=\"evenodd\"") == 1 &&
          scene_occurrences(&svg, " stroke-miterlimit=\"8.000000000\"") == 1 &&
          scene_occurrences(&svg, "\" clip-rule=\"evenodd\"/></clipPath>") == 1 &&
          scene_occurrences(&svg, " opacity=\"0.500000000\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS placed SVG paint: native records in PDF and SVG alike, its window and viewport as "
         "scopes, even-odd fills and clips, a miter limit, a gradient and a translucent group");
    return true;
#endif
}

/* A placed SVG painted many times: an artwork's, used three times on two pages, then a figure's
 * picture, each painting with its own window (one image painted more often than images exist). */
static bool native_svg_repeated(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" viewBox=\"0 0 200 "
        "100\"><path d=\"M110 90l40-80l40 80\" fill=\"none\" stroke=\"#036\" stroke-width=\"6\" "
        "stroke-miterlimit=\"8\"/></svg>";
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\artwork(mark){\\image(\"art/mark.svg\",x:0in,y:0in,width:0.5in)}\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\mark(x:0.25in,y:0.25in)\n"
        "  \\mark(x:2in,y:0.25in)\n"
        "  \\frame(f,x:0.5in,y:1in,width:3in,height:1.8in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\page(q,width:4in,height:3in,bleed:0in){\\mark(x:1in,y:1in)}\n"
        "\\story(s,through:[f]){Before.\n\n"
        "\\figure(m){\n"
        "\\group(width:1in,height:0.5in,fit:contain,alt:\"A mark\"){\\image(\"art/mark.svg\")}\n"
        "\\caption{A mark.}\n"
        "}\n\nAfter.}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "art/mark.svg", drawing, sizeof(drawing) - 1) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_library_bank_destroy(bank);
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     sizeof(drawing) - 1, limits, NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 115,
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
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Three uses of the artwork and the figure, each in its window. */
    CHECK(scene_occurrences(&pdf, "/Type /Page ") == 2 && scene_occurrences(&pdf, " j 8 M S") == 4);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS placed SVG painted many times: an artwork's three uses on two pages and a figure's, "
         "each in its own window");
    return true;
#endif
}

static bool native_proof_alpha(litryn_font_opentype *fonts, const char *proof_path)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    (void)proof_path;
    return true;
#else
    const unsigned char *png = alpha_png;
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt, align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:6in,height:8in,bleed:1in/8){\n"
        "  "
        "\\rectangle(x:1in,y:1in,width:4in,height:4in,fill:(r:255,g:128,b:0))"
        "\n"
        "  "
        "\\rectangle(x:1in,y:6in,width:1in/48,height:1in/"
        "48,fill:(r:0,g:0,b:0))\n"
        "  "
        "\\rectangle(x:0.5in,y:6in,width:1in/48,height:1in/"
        "48,fill:(r:255,g:255,b:255))\n"
        "  \\image(\"images/alpha.png\",x:1in,y:1in,width:4in)\n"
        "  "
        "\\image(\"images/alpha.png\",x:1in,y:6in,width:1in/48)\n"
        "  "
        "\\image(\"images/alpha.png\",x:0.5in,y:6in,width:1in/48)\n"
        "  \\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Alpha proof}}\n"
        "\n"
        "\n"
        "\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(image_graph(&f, "images/alpha.png", png, sizeof(alpha_png), &graph));
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(
              litryn_allocator_system(), png, sizeof(alpha_png),
              (litryn_raster_limits){
                  .encoded_bytes = 4096, .pixels = 4, .memory_bytes = 1048576, .dimension = 2},
              NULL, &image, NULL) == LITRYN_OK);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 109,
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
    CHECK(scene_pdf_checks(litryn_native_publication_scene(publication), proof_path, "alpha", 1, 1,
                           1));
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
#endif
}

/* Drawn shapes (LANGUAGE §3, §5): an ellipse filled and stroked, a rectangle filled and
 * stroked, a rectangle stroked alone, a thin line, paths with curves and open outlines, and a
 * boolean outline with a hole. A
 * stroke is one more record of its shape's source after its fill; the tuples and their order are
 * literal, and the PDF is checked against them by tests/native_proof.py. */
static bool native_proof_shapes(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\ellipse(x:0.5in,y:0.5in,width:1.5in,height:1in,fill:(r:180,g:80,b:40),"
        "stroke:(paint:(r:0,g:0,b:0),width:2pt))\n"
        "  \\rectangle(x:2.25in,y:0.5in,width:1in,height:1in,fill:(r:220,g:235,b:250),"
        "stroke:(r:30,g:60,b:90))\n"
        "  \\rectangle(x:0.5in,y:1.75in,width:1in,height:0.5in,stroke:(r:30,g:60,b:90))\n"
        "  \\line(x:0.5in,y:2.5in,to:(x:3in,y:-0.25in),stroke:(paint:(r:180,g:80,b:40),"
        "width:0.5pt))\n"
        /* A closed outline with a curve and an open one, filled and stroked; an open curve
         * stroked, reaching above its origin. */
        "  \\path(x:0.5in,y:0.125in,fill:(r:30,g:60,b:90),stroke:(paint:(r:180,g:80,b:40),"
        "width:1pt)){\\to(x:0.5in,y:0in)\\to(x:0.5in,y:0.25in,via:(x:0.75in,y:0.125in))"
        "\\close\\move(x:1in,y:0in)\\to(x:1.25in,y:0.25in)}\n"
        "  \\path(x:2.5in,y:0.25in,stroke:(r:0,g:0,b:0)){\\move(x:0in,y:-0.125in)"
        "\\to(x:0.5in,y:0in,via:(x:0.25in,y:0.125in))}\n"
        "  \\rectangle(x:3in,y:2.5in,width:0.25in,height:0.25in,fill:none,stroke:none)\n"
        "  \\frame(f,x:2in,y:1.75in,width:1.5in,height:0.5in,inset:0in,gutter:0in,columns:1)\n"
        /* A boolean outline drawn: a square with a square hole cut by \\subtract, joined with a
         * bar along its top by \\union, filled and stroked at its x and y. */
        "  \\union(x:3.25in,y:0.625in,fill:(r:90,g:60,b:120),stroke:(r:0,g:0,b:0)){\\subtract{"
        "\\rectangle(width:0.5in,height:0.5in)"
        "\\rectangle(x:0.125in,y:0.125in,width:0.25in,height:0.25in)}"
        "\\rectangle(x:0.25in,width:0.5in,height:0.0625in)}\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Shapes drawn.}}\n";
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
                                           .publication = 112,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    /* Eleven records: the unpainted rectangle paints none. */
    CHECK(work.graphics == 11 && scene_occurrences(&svg, "data-graphic=") == 11);
    static const char *const records[] = {
        ("data-graphic=\"1 0 2 2147483648 2147483648 8589934592 6442450944 0 180 80 40\" "
         "d=\"M 2.000000000 1.000000000 C "),
        ("data-graphic=\"1 0 3 2147483648 2147483648 8589934592 6442450944 119304647 0 0 0\" "
         "d=\"M 2.000000000 1.000000000 C "),
        ("data-graphic=\"1 1 0 9663676416 2147483648 13958643712 6442450944 0 220 235 250\" "
         "d=\"M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.500000000 L "
         "2.250000000 1.500000000 Z\" fill=\"#dcebfa\""),
        ("data-graphic=\"1 1 3 9663676416 2147483648 13958643712 6442450944 59652324 30 60 90\" "
         "d=\"M 2.250000000 0.500000000 L 3.250000000 0.500000000 L 3.250000000 1.500000000 L "
         "2.250000000 1.500000000 Z\" fill=\"none\" stroke=\"#1e3c5a\" "
         "stroke-width=\"0.013888889\""),
        ("data-graphic=\"1 2 3 2147483648 7516192768 6442450944 9663676416 59652324 30 60 90\" "
         "d=\"M 0.500000000 1.750000000 L 1.500000000 1.750000000 L 1.500000000 2.250000000 L "
         "0.500000000 2.250000000 Z\" fill=\"none\" stroke=\"#1e3c5a\""),
        ("data-graphic=\"1 3 1 2147483648 10737418240 15032385536 9663676416 29826162 180 80 40\" "
         "d=\"M 0.500000000 2.500000000 L 3.500000000 2.250000000\" fill=\"none\" "
         "stroke=\"#b45028\" stroke-width=\"0.006944444\""),
        /* A path translated by its origin, its extent the origin plus its points' furthest
         * corner; the curve through (0.75in, 0.125in) is the quadratic whose control point is
         * (1in, 0.125in). Its stroke strokes the same outlines, the second left open. */
        ("data-graphic=\"1 4 2 2147483648 536870912 7516192768 1610612736 0 30 60 90\" "
         "d=\"M 0.500000000 0.125000000 L 1.000000000 0.125000000 Q 1.500000000 0.250000000 "
         "1.000000000 0.375000000 Z M 1.500000000 0.125000000 L 1.750000000 0.375000000\" "
         "fill=\"#1e3c5a\""),
        ("data-graphic=\"1 4 3 2147483648 536870912 7516192768 1610612736 59652324 180 80 40\" "
         "d=\"M 0.500000000 0.125000000 L 1.000000000 0.125000000 Q 1.500000000 0.250000000 "
         "1.000000000 0.375000000 Z M 1.500000000 0.125000000 L 1.750000000 0.375000000\" "
         "fill=\"none\" stroke=\"#b45028\" stroke-width=\"0.013888889\""),
        /* An open curve above its origin: its lowest point 25/192in below it, where its
         * derivative is zero (559240533.33 units, rounded up), not its control point's 0.3125in. */
        ("data-graphic=\"1 5 3 10737418240 1073741824 12884901888 1632982358 59652324 0 0 0\" "
         "d=\"M 2.500000000 0.125000000 Q 2.750000000 0.562500000 3.000000000 0.250000000\" "
         "fill=\"none\" stroke=\"#000000\" stroke-width=\"0.013888889\""),
        /* The boolean's rings at its x and y: the outline with the bar joined, clockwise, then
         * the hole the other way round, so the non-zero fill leaves it empty; its stroke strokes
         * both. */
        ("data-graphic=\"1 7 2 13958643712 2684354560 17179869184 4831838208 0 90 60 120\" "
         "d=\"M 3.250000000 0.625000000 L 4.000000000 0.625000000 L 4.000000000 0.687500000 L "
         "3.750000000 0.687500000 L 3.750000000 1.125000000 L 3.250000000 1.125000000 Z M "
         "3.375000000 0.750000000 L 3.375000000 1.000000000 L 3.625000000 1.000000000 L "
         "3.625000000 0.750000000 Z\" fill=\"#5a3c78\""),
        ("data-graphic=\"1 7 3 13958643712 2684354560 17179869184 4831838208 59652324 0 0 0\" "
         "d=\"M 3.250000000 0.625000000 L 4.000000000 0.625000000 L 4.000000000 0.687500000 L "
         "3.750000000 0.687500000 L 3.750000000 1.125000000 L 3.250000000 1.125000000 Z M "
         "3.375000000 0.750000000 L 3.375000000 1.000000000 L 3.625000000 1.000000000 L "
         "3.625000000 0.750000000 Z\" fill=\"none\" stroke=\"#000000\" "
         "stroke-width=\"0.013888889\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        /* In paint order, a shape's stroke right after its fill. */
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    CHECK(scene_occurrences(&svg, "fill=\"#b45028\"") == 1 &&
          scene_occurrences(&svg, "stroke=\"#000000\" stroke-width=\"0.027777778\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Each stroke strokes its own path: three closed outlines, two paths and the boolean,
     * mitred to SVG's limit, and the line. */
    CHECK(scene_occurrences(&pdf, " w 0 J 0 j 4 M S\n") == 6 &&
          scene_occurrences(&pdf, " w 0 J 0 j S\n") == 1 && scene_occurrences(&pdf, "re f\n") == 1);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "shapes", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS drawn shapes: an ellipse's cubics, paths open and closed, a boolean with a hole, "
         "strokes after fills, a thin line, no paint");
    return true;
}

/* Lines (LANGUAGE §5): dashes, caps, joins, alignment and arrowheads, and a named line. An
 * aligned stroke is drawn twice as wide in a clip, after a fill inside and before it outside; a
 * head is one more filled record of its stroke's source. tests/native_proof.py predicts the PDF
 * from these records. */
static bool native_proof_lines(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\let(hairline:(paint:(r:30,g:60,b:90),width:0.25pt))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\line(x:0.5in,y:0.5in,to:(x:1.5in,y:0in),stroke:(width:2pt,dash:[6pt,3pt],cap:round,"
        "end:arrow))\n"
        "  \\line(x:0.5in,y:0.75in,to:(x:1.5in,y:0.25in),stroke:(paint:(r:180,g:80,b:40),"
        "dash:[2pt],start:circle,end:triangle))\n"
        "  \\line(x:0.5in,y:1.25in,to:(x:0in,y:0.5in),stroke:(cap:square,start:bar))\n"
        "  \\line(x:0.75in,y:1.25in,to:(x:1in,y:0in),stroke:hairline)\n"
        "  \\rectangle(x:2.25in,y:0.5in,width:1in,height:0.75in,fill:(r:220,g:235,b:250),"
        "stroke:(paint:(r:30,g:60,b:90),width:4pt,join:round,position:inside,"
        "dash:[3pt,1pt,1pt,1pt]))\n"
        "  \\ellipse(x:2.25in,y:1.5in,width:1in,height:0.5in,fill:(r:180,g:80,b:40),"
        "stroke:(paint:(r:0,g:0,b:0),width:3pt,position:outside))\n"
        "  \\rectangle(x:0.5in,y:2in,width:0.75in,height:0.5in,stroke:(paint:(r:30,g:60,b:90),"
        "width:2pt,position:outside,join:bevel))\n"
        "  \\path(x:1.5in,y:2in,fill:(r:30,g:60,b:90),stroke:(paint:(r:0,g:0,b:0),width:2pt,"
        "position:outside)){\\to(x:0.5in,y:0in)\\to(x:0.25in,y:0.5in)\\close}\n"
        "  \\path(x:2.5in,y:2.75in,stroke:(paint:(r:180,g:80,b:40),start:arrow,end:arrow,"
        "join:bevel)){\\to(x:0.5in,y:0in)\\to(x:0.75in,y:-0.25in,via:(x:0.75in,y:0in))}\n"
        "  \\frame(f,x:0.5in,y:2.6in,width:1.9in,height:0.4in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        /* Text lines: an underline drawn as a line, two points wide and three below the
         * baseline in rust, and the face's own; and the face's own stroked by its text's pen. */
        "\\story(s,through:[f]){\\block(composer:line){Lines "
        "\\format(underline:(paint:(r:180,g:80,b:40),width:2pt,offset:3pt)){under} "
        "\\underline{plain} \\format(underline:true,text-stroke:(paint:(r:30,g:60,b:90),"
        "width:0.5pt,join:round)){in}.}}\n";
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
                                           .publication = 113,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    /* Eighteen records: nine strokes, three fills and six heads (kind 4). */
    CHECK(work.graphics == 18 && scene_occurrences(&svg, "data-graphic=") == 18);
    static const char *const records[] = {
        /* A round-capped dashed line, then its barbed head: the notch at the end (2in, 0.5in),
         * the tip three widths beyond, the back corners one behind and two to each side. */
        ("data-graphic=\"1 0 1 2147483648 2147483648 8589934592 2147483648 119304647 0 0 0\" "
         "d=\"M 0.500000000 0.500000000 L 2.000000000 0.500000000\" fill=\"none\" "
         "stroke=\"#000000\" stroke-width=\"0.027777778\" stroke-linecap=\"round\" "
         "stroke-dasharray=\"0.083333333 0.041666667\" data-ink=\"cmyk 0 0 0 1 black\" "
         "pointer-events=\"none\"/>"),
        ("data-graphic=\"1 0 4 8470629945 1908874354 8947848533 2386092942 0 0 0 0\" "
         "d=\"M 2.083333333 0.500000000 L 1.972222222 0.555555556 L 2.000000000 0.500000000 L "
         "1.972222222 0.444444444 Z\" fill=\"#000000\""),
        /* An odd dash pattern written twice; a circle at the start, a triangle at the end. */
        "stroke-dasharray=\"0.027777778 0.027777778\"",
        "data-graphic=\"1 1 4 2028179000 3101920824 2266788296 3340530120 0 180 80 40\"",
        "data-graphic=\"1 1 4 8570321029 4177285917 8825297351 4412648675 0 180 80 40\"",
        "stroke-linecap=\"square\"",
        /* The named hairline, 0.25pt in its paint. */
        ("data-graphic=\"1 3 1 3221225472 5368709120 7516192768 5368709120 14913081 30 60 90\""),
        /* Inside: the fill, the clip, then the stroke twice as wide. */
        "data-graphic=\"1 4 0 ",
        ("<clipPath id=\"litryn-clip-0_1\"><path d=\"M 2.250000000 0.500000000 L 3.250000000 "
         "0.500000000 L 3.250000000 1.250000000 L 2.250000000 1.250000000 Z\"/></clipPath>"),
        ("stroke-width=\"0.111111111\" stroke-linejoin=\"round\" "
         "stroke-dasharray=\"0.041666667 0.013888889 0.013888889 0.013888889\" "
         "clip-path=\"url(#litryn-clip-0_1)\""),
        /* Outside: the clip and the stroke, then the fill over it. */
        "<clipPath id=\"litryn-clip-0_2\"><path d=\"M 2.083333333 1.333333333 L ",
        "clip-rule=\"evenodd\"/></clipPath><path data-graphic=\"1 5 3 ", "data-graphic=\"1 5 2 ",
        "stroke-linejoin=\"bevel\" clip-path=\"url(#litryn-clip-0_3)\"", "data-graphic=\"1 7 3 ",
        "data-graphic=\"1 7 2 ",
        /* An open path's two heads after its stroke. */
        "data-graphic=\"1 8 3 ", "data-graphic=\"1 8 4 10558461268 ",
        "data-graphic=\"1 8 4 13864325106 ",
        /* The underline drawn as a line: exactly its 2pt width (119304647 units) about a centre
         * 3pt below the baseline, in its paint; the face's own after it, in the text's black, its
         * top at the face's underline position (post underlinePosition is the line's top), cut
         * round the p's descender (skip ink): two parts, each its own element. */
        ("data-rule=\"1 0 1 3916780886 11946983816 5546617516 12066288463\" d=\"M 0.911946615 "
         "2.781623932 L 1.291422526 2.781623932 L 1.291422526 2.809401709 L 0.911946615 "
         "2.809401709 Z\" pointer-events=\"none\" fill=\"#b45028\"/>"),
        ("data-rule=\"1 0 1 5725574487 11905623319 5743749803 11940575853\" d=\"M 1.333089193 "
         "2.771993940 L 1.337320964 2.771993940 L 1.337320964 2.780131961 L 1.333089193 "
         "2.780131961 Z\" pointer-events=\"none\"/>"),
        ("data-rule=\"1 0 1 5871326552 11905623319 7156880728 11940575853\" d=\"M 1.367024740 "
         "2.771993940 L 1.666341146 2.771993940 L 1.666341146 2.780131961 L 1.367024740 "
         "2.780131961 Z\" pointer-events=\"none\"/>"),
        ("Z\" pointer-events=\"none\" stroke=\"#1e3c5a\" stroke-width=\"0.006944444\" "
         "stroke-linejoin=\"round\"/>")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Dashes at phase 0, caps and joins as PDF numbers them, one non-zero clip inside and three
     * even-odd clips outside. */
    CHECK(scene_occurrences(&pdf, " w 1 J 0 j [.083333333 .041666667] 0 d S\n") == 1 &&
          scene_occurrences(&pdf, " w 0 J 0 j [.027777778 .027777778] 0 d S\n") == 1 &&
          scene_occurrences(&pdf, " w 2 J 0 j S\n") == 1 &&
          scene_occurrences(&pdf, ".111111111 w 0 J 1 j 4 M [") == 1 &&
          scene_occurrences(&pdf, " h W n\n") == 1 && scene_occurrences(&pdf, " h W* n\n") == 3 &&
          scene_occurrences(&pdf, " w 0 J 2 j 4 M S\n") == 2);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "lines", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS lines: dashes, caps, joins, inside and outside strokes, arrowheads, a named line, "
         "an underline drawn as a line and one its text's pen strokes");
    return true;
}

/* Whether `out` writes `arrays` dash arrays, each `open` to the next `close`, and every one holds
 * `numbers` numbers. */
static bool dash_arrays(const litryn_vector *out, const char *open, char close, size_t arrays,
                        size_t numbers)
{
    const char *text = out->data;
    const size_t length = strlen(open);
    size_t found = 0;
    for (size_t k = 0; k + length <= out->length; ++k)
    {
        if (memcmp(text + k, open, length))
        {
            continue;
        }
        size_t n = 0;
        for (size_t i = k + length; i < out->length && text[i] != close; ++i)
        {
            n += text[i] != ' ' && (i == k + length || text[i - 1] == ' ');
        }
        if (n != numbers)
        {
            return false;
        }
        ++found;
    }
    return found == arrays;
}

/* Any number of dash lengths (LANGUAGE §5): a rectangle's stroke and a paragraph box's of
 * thirteen, an odd pattern written twice, twenty-six, in the SVG and the PDF alike; and an
 * underline drawn as a line of thirteen, each dash a rule of its own, on and off alternately from
 * the run's start. The PDF stands checked against what the scene paints (tests/native_proof.py).
 */
static bool native_proof_dashes(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\let(long:[1pt,2pt,3pt,4pt,5pt,6pt,7pt,8pt,9pt,10pt,11pt,12pt,13pt])\n"
        "\\style(boxed,stroke:(paint:(r:30,g:60,b:90),width:1pt,dash:long),inset:2pt)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.5in,y:0.5in,width:2in,height:1in,stroke:(paint:(r:30,g:60,b:90),"
        "width:2pt,dash:long))\n"
        "  \\frame(f,x:0.5in,y:2in,width:3in,height:0.75in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){A "
        "\\format(underline:(paint:(r:180,g:80,b:40),width:1pt,dash:long)){harbour wall seen "
        "from the water}.}\n\\block(boxed){Boxed}}\n";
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
                                           .publication = 117,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    CHECK(dash_arrays(&svg, "stroke-dasharray=\"", '"', 2, 26));
    /* The underline's dashes: 1pt on, 2pt off, 3pt on… each a rust rule; the first six reach
     * 78pt along the run. */
    CHECK(scene_occurrences(&svg, "fill=\"#b45028\"/>") >= 6);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(dash_arrays(&pdf, " 4 M [", ']', 2, 26));
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "dashes", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS dashes: thirteen lengths on a shape's stroke, a paragraph box and an underline, in "
         "SVG and PDF");
    return true;
}

/* Corners and a frame's own paint (LANGUAGE §5): rounded rectangles filled and stroked
 * (centred, inside and outside), one rounded by a record whose too-large corner is limited to half
 * the shorter side, a frame's fill and stroke behind its text, and a rounded clip.
 * tests/native_proof.py predicts the PDF from these records and rebuilds every rounded outline
 * from its box and radii. */
static bool native_proof_boxes(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1.5in,height:1in,corner:0.25in,"
        "fill:(r:230,g:200,b:150),stroke:(paint:(r:180,g:80,b:40),width:2pt))\n"
        "  \\rectangle(x:2in,y:0.25in,width:1.5in,height:1in,corner:(top-left:0.5in,"
        "bottom-right:9in),fill:(r:220,g:235,b:250),stroke:(paint:(r:30,g:60,b:90),width:4pt,"
        "position:inside))\n"
        "  \\rectangle(x:0.25in,y:1.5in,width:0.75in,height:0.5in,corner:4pt,"
        "stroke:(paint:(r:180,g:80,b:40),width:2pt,position:outside))\n"
        "  \\frame(f,x:1.25in,y:1.5in,width:2.5in,height:1in,inset:6pt,fill:(r:240,g:235,b:220),"
        "stroke:(paint:(r:30,g:60,b:90),width:1.5pt),corner:8pt){Boxed text in a rounded "
        "frame.}\n"
        "  \\group(x:0.25in,y:2.2in,clip:\\rectangle(width:0.75in,height:0.6in,corner:0.2in)){\n"
        "    \\rectangle(x:0in,y:0in,width:2in,height:2in,fill:(r:30,g:60,b:90))\n"
        "  }\n"
        "}\n";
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
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg;
    litryn_text_svg_work work;
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &svg,
                                       &work) == LITRYN_OK);
    /* Eight records: two shapes' fills and strokes, the unfilled one's stroke, the frame's fill
     * and stroke, and the clipped rectangle. */
    CHECK(work.graphics == 8 && scene_occurrences(&svg, "data-graphic=") == 8);
    static const char *const records[] = {
        /* A centred stroke over its fill, both the same rounded outline. */
        ("data-graphic=\"1 0 2 1073741824 1073741824 7516192768 5368709120 0 230 200 150\" "
         "d=\"M 0.500000000 0.250000000 L 1.500000000 0.250000000 C "),
        "data-graphic=\"1 0 3 1073741824 1073741824 7516192768 5368709120 119304647 180 80 40\"",
        /* Inside: the fill, its clip, the stroke twice as wide; the bottom-right corner limited to
         * half the shorter side, 0.5in, so the right and bottom edges are its arc and the top-left
         * one's. */
        ("data-graphic=\"1 1 2 8589934592 1073741824 15032385536 5368709120 0 220 235 250\" "
         "d=\"M 2.500000000 0.250000000 L 3.500000000 0.250000000 L 3.500000000 0.750000000 C "),
        "<clipPath id=\"litryn-clip-0_1\"><path d=\"M 2.500000000 0.250000000 L 3.500000000 ",
        "stroke-width=\"0.111111111\" clip-path=\"url(#litryn-clip-0_1)\"",
        /* Outside, unfilled: its even-odd clip, then the stroke. */
        "clip-rule=\"evenodd\"/></clipPath><path data-graphic=\"1 2 3 ",
        /* The frame's own paint, a source of its own after the page's shapes: fill, then stroke,
         * then its text. */
        ("data-graphic=\"1 4 2 5368709120 6442450944 16106127360 10737418240 0 240 235 220\" "
         "d=\"M 1.361111111 1.500000000 L 3.638888889 1.500000000 C "),
        "data-graphic=\"1 4 3 5368709120 6442450944 16106127360 10737418240 89478485 30 60 90\"",
        /* The clip of a group: its rounded outline in the group's coordinates. */
        "<clipPath id=\"litryn-clip-0_3\"><path d=\"M 0.200000000 0.000000000 L 0.550000000 ",
        "data-graphic=\"1 3 0 "};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        if (at == SIZE_MAX || (i && at <= previous))
        {
            fprintf(stderr, "boxes record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        }
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    /* The frame's text paints after its stroke. */
    const char *bytes = svg.data;
    const char *stroke = strstr(bytes, "data-graphic=\"1 4 3 ");
    const char *glyphs = strstr(bytes, "data-draw=\"");
    CHECK(stroke && glyphs && glyphs > stroke);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Every rounded outline is cubics, never `re`; one inside clip, two even-odd outside (the
     * stroke's room), and the group's rounded clip, non-zero. */
    CHECK(scene_occurrences(&pdf, " re f\n") == 1 && scene_occurrences(&pdf, " h W n\n") == 2 &&
          scene_occurrences(&pdf, " h W* n\n") == 1);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "boxes", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS boxes: rounded rectangles filled and stroked, a frame's own fill and stroke behind "
         "its text, a rounded clip");
    return true;
}

/* A box's stroke by edge (LANGUAGE §5, §12): runs of neighbouring edges that paint alike drawn
 * as one open outline each along the edges' own lines (moved half a width when aligned), a run
 * wrapping past the left edge to the top, a dashed edge on its own, four alike painted exactly as
 * the box stroked by that line, and a frame ruled above and below its text. tests/native_proof.py
 * rebuilds every edge's run from its box and lines. */
static bool native_proof_edges(litryn_font_opentype *fonts, const char *proof_path)
{
#define EDGE_RUST "(paint:(r:180,g:80,b:40),width:4pt,position:inside)"
#define EDGE_ROUND "(paint:(r:180,g:80,b:40),width:2pt,position:outside,join:round)"
#define EDGE_FOUR "(paint:(r:30,g:60,b:90),width:1.5pt,position:inside)"
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1.5in,height:1in,fill:(r:230,g:200,b:150),"
        "stroke:(top:(paint:(r:30,g:60,b:90),width:2pt),bottom:(paint:(r:30,g:60,b:90),"
        "width:0.5pt)))\n"
        "  \\rectangle(x:2in,y:0.25in,width:1.5in,height:1in,stroke:(top:" EDGE_RUST
        ",right:" EDGE_RUST ",bottom:" EDGE_RUST ",left:(paint:(r:30,g:60,b:90),dash:[3pt,2pt])))\n"
        "  \\rectangle(x:0.25in,y:1.5in,width:0.75in,height:0.5in,fill:(r:220,g:235,b:250),"
        "stroke:(left:" EDGE_ROUND ",top:" EDGE_ROUND
        ",right:(paint:(r:30,g:60,b:90),cap:square)))\n"
        "  \\rectangle(x:1.25in,y:1.5in,width:0.5in,height:0.5in,stroke:(top:" EDGE_FOUR
        ",right:" EDGE_FOUR ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))\n"
        "  \\frame(f,x:2in,y:1.5in,width:1.75in,height:1in,inset:6pt,stroke:(top:"
        "(paint:(r:30,g:60,b:90),width:1.5pt),bottom:(paint:(r:30,g:60,b:90),width:1.5pt))){"
        "A pull quote, ruled above and below.}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Eleven records: the first box's fill and two rules; the second's run of three edges and its
     * dashed left; the third's fill, its right, then the run from its left round to its top; the
     * fourth's stroke as one line, with its clip; the frame's two rules. */
    CHECK(scene_occurrences(&svg, "data-graphic=") == 11);
    static const char *const records[] = {
        "data-graphic=\"1 0 0 1073741824 1073741824 7516192768 5368709120 0 230 200 150\"",
        /* The top, centred on the box's edge; then the bottom. */
        ("data-graphic=\"1 0 3 1073741824 1073741824 7516192768 5368709120 119304647 30 60 90\" "
         "d=\"M 0.250000000 0.250000000 L 1.750000000 0.250000000\""),
        ("data-graphic=\"1 0 3 1073741824 1073741824 7516192768 5368709120 29826162 30 60 90\" "
         "d=\"M 1.750000000 1.250000000 L 0.250000000 1.250000000\""),
        /* Inside, 4pt: each line 2pt into the box, meeting at the right's corners. */
        ("data-graphic=\"1 1 3 8589934592 1073741824 15032385536 5368709120 238609294 180 80 40\" "
         "d=\"M 2.000000000 0.277777778 L 3.472222222 0.277777778 L 3.472222222 1.222222222 L "
         "2.000000000 1.222222222\" fill=\"none\" stroke=\"#b45028\" stroke-width=\"0.055555556\" "
         "pointer-events"),
        ("d=\"M 2.000000000 1.250000000 L 2.000000000 0.250000000\" fill=\"none\" "
         "stroke=\"#1e3c5a\" stroke-width=\"0.013888889\" stroke-dasharray=\"0.041666667 "
         "0.027777778\""),
        "data-graphic=\"1 2 0 ",
        ("d=\"M 1.000000000 1.500000000 L 1.000000000 2.000000000\" fill=\"none\" "
         "stroke=\"#1e3c5a\" stroke-width=\"0.013888889\" stroke-linecap=\"square\""),
        /* Outside, 2pt, round joins: from the left's bottom up to its corner, along the top. */
        ("d=\"M 0.236111111 2.000000000 L 0.236111111 1.486111111 L 1.000000000 1.486111111\" "
         "fill=\"none\" stroke=\"#b45028\" stroke-width=\"0.027777778\" "
         "stroke-linejoin=\"round\""),
        /* Four alike: the box's own stroke, twice as wide and clipped inside. */
        "<clipPath id=\"litryn-clip-0_1\"><path d=\"M 1.250000000 1.500000000 L 1.750000000 ",
        "stroke-width=\"0.041666667\" clip-path=\"url(#litryn-clip-0_1)\"",
        "d=\"M 2.000000000 1.500000000 L 3.750000000 1.500000000\"",
        "d=\"M 3.750000000 2.500000000 L 2.000000000 2.500000000\""};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        if (at == SIZE_MAX || (i && at <= previous))
        {
            fprintf(stderr, "edges record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        }
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    /* The frame's rules paint before its text. */
    const char *bytes = svg.data;
    const char *rule = strstr(bytes, "d=\"M 3.750000000 2.500000000");
    const char *glyphs = strstr(bytes, "data-draw=\"");
    CHECK(rule && glyphs && glyphs > rule);
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "edges", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* Four edges alike paint exactly what the box stroked by that line paints. */
    static const char *const pair[] = {
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,fill:(r:1,g:2,b:3),stroke:(top:" EDGE_FOUR ",right:" EDGE_FOUR
        ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))}\n",
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,fill:(r:1,g:2,b:3),stroke:" EDGE_FOUR ")}\n"};
    litryn_vector painted[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(edges_page_svg(fonts, pair[i], &painted[i], &publication, &graph, &f));
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    CHECK(painted[0].length == painted[1].length &&
          !memcmp(painted[0].data, painted[1].data, painted[0].length) &&
          scene_occurrences(&painted[0], "data-graphic=") == 2);
    litryn_vector_destroy(&painted[0]);
    litryn_vector_destroy(&painted[1]);
#undef EDGE_RUST
#undef EDGE_ROUND
#undef EDGE_FOUR
    puts("PASS edges: runs of alike edges along their own lines, a wrapping run, a dashed edge, "
         "four alike as one stroke, a frame ruled above and below");
    return true;
}

/* Edges on rounded boxes (LANGUAGE §5, §12): an edge's line runs along each rounded corner's
 * arc, about the corner's centre, its radius less the line's shift into the box; a run turns whole
 * arcs and ends at an arc's middle, on the corner's diagonal, where a run of another edge starts;
 * a line shifted past its corner's radius meets the diagonal instead. Four alike are the rounded
 * box's own stroke. tests/native_proof.py rebuilds every run from its box, radii and lines. */
static bool native_proof_rounded_edges(litryn_font_opentype *fonts, const char *proof_path)
{
#define EDGE_RUST "(paint:(r:180,g:80,b:40),width:4pt,position:inside)"
#define EDGE_ROUND "(paint:(r:180,g:80,b:40),width:2pt,position:outside,join:round)"
#define EDGE_FOUR "(paint:(r:30,g:60,b:90),width:1.5pt,position:inside)"
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1.5in,height:1in,corner:18pt,"
        "fill:(r:230,g:200,b:150),stroke:(top:(paint:(r:30,g:60,b:90),width:2pt),"
        "bottom:(paint:(r:30,g:60,b:90),width:0.5pt)))\n"
        "  \\rectangle(x:2in,y:0.25in,width:1.5in,height:1in,corner:(top-left:12pt,"
        "bottom-right:18pt,bottom-left:6pt),stroke:(top:" EDGE_RUST ",right:" EDGE_RUST
        ",bottom:" EDGE_RUST ",left:(paint:(r:30,g:60,b:90),dash:[3pt,2pt])))\n"
        "  \\rectangle(x:0.25in,y:1.5in,width:0.75in,height:0.5in,corner:3pt,"
        "fill:(r:220,g:235,b:250),stroke:(left:" EDGE_ROUND ",top:" EDGE_ROUND
        ",right:(paint:(r:30,g:60,b:90),width:8pt,position:inside,cap:square)))\n"
        "  \\rectangle(x:1.25in,y:1.5in,width:0.5in,height:0.5in,corner:6pt,stroke:(top:" EDGE_FOUR
        ",right:" EDGE_FOUR ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))\n"
        "  \\frame(f,x:2in,y:1.5in,width:1.75in,height:1in,inset:6pt,corner:9pt,stroke:(top:"
        "(paint:(r:30,g:60,b:90),width:1.5pt),bottom:(paint:(r:30,g:60,b:90),width:1.5pt))){"
        "A pull quote, ruled above and below.}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Eleven records, as on square boxes: the first box's fill and two rules; the second's run of
     * three edges and its dashed left; the third's fill, its right, then the run from its left
     * round to its top; the fourth's stroke as one rounded line; the frame's two rules. */
    CHECK(scene_occurrences(&svg, "data-graphic=") == 11);
    static const char *const records[] = {
        /* The top, centred: from the top-left arc's middle, its second half, along, and the
         * top-right arc's first half; 18pt is a quarter inch. */
        "d=\"M 0.323223304 0.323223304 C ",
        /* Inside, 4pt, 2pt in: the top-left arc's second half on a 10pt radius; the top-right
         * corner square; the bottom-right arc whole on 16pt; the bottom-left's first half on 4pt.
         */
        "stroke=\"#b45028\" stroke-width=\"0.055555556\"",
        /* The dashed left, centred: the bottom-left arc's second half on 6pt, up, the top-left's
         * first half on 12pt. */
        "stroke-dasharray=\"0.041666667 0.027777778\"",
        /* Inside, 8pt on a 3pt corner: its line meets the diagonals, 4pt in, square caps. */
        ("d=\"M 0.944444444 1.555555556 L 0.944444444 1.944444444\" fill=\"none\" "
         "stroke=\"#1e3c5a\" stroke-width=\"0.111111111\" stroke-linecap=\"square\""),
        /* The rounded box's own stroke, twice as wide and clipped inside. */
        "stroke-width=\"0.041666667\" clip-path=\"url(#litryn-clip-0_"};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const char *found = strstr((const char *)svg.data + (i ? previous : 0), records[i]);
        if (!found)
        {
            fprintf(stderr, "rounded edges record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        }
        CHECK(found);
        previous = (size_t)(found - (const char *)svg.data);
    }
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "rounded-edges", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* Four edges alike on a rounded box paint exactly what the box stroked by that line paints. */
    static const char *const pair[] = {
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,corner:(top-left:6pt,bottom-right:30pt),fill:(r:1,g:2,b:3),stroke:("
        "top:" EDGE_FOUR ",right:" EDGE_FOUR ",bottom:" EDGE_FOUR ",left:" EDGE_FOUR "))}\n",
        "\\page(p,width:2in,height:2in,bleed:0in){\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in,corner:(top-left:6pt,bottom-right:30pt),fill:(r:1,g:2,b:3),stroke:" EDGE_FOUR
        ")}\n"};
    litryn_vector painted[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(edges_page_svg(fonts, pair[i], &painted[i], &publication, &graph, &f));
        litryn_native_publication_destroy(publication);
        litryn_publishing_destroy(graph);
        destroy(&f);
    }
    CHECK(painted[0].length == painted[1].length &&
          !memcmp(painted[0].data, painted[1].data, painted[0].length) &&
          scene_occurrences(&painted[0], "data-graphic=") == 2);
    litryn_vector_destroy(&painted[0]);
    litryn_vector_destroy(&painted[1]);
#undef EDGE_RUST
#undef EDGE_ROUND
#undef EDGE_FOUR
    puts("PASS rounded edges: edges along their corners' arcs, runs meeting at an arc's middle, a "
         "line past its radius at the diagonal, four alike as the rounded box's stroke");
    return true;
}

/* A paragraph box stroked by edge beside rounded corners (LANGUAGE §6), broken between two
 * frames: its first part's top edge turns its rounded corners to their middles, its second part's
 * bottom edge likewise; neither draws the edge where it breaks, and its corners there are square.
 * Lines are exactly 18pt. */
static bool native_rounded_paragraph_edges(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\style(boxed,stroke:(top:(paint:(r:180,g:80,b:40),width:2pt),bottom:(paint:(r:180,g:80,"
        "b:40),width:2pt)),corner:0.125in,inset:0pt)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.25in,y:0.25in,width:1.75in,height:0.5in,inset:0in)\n"
        "  \\frame(b,x:2.25in,y:0.25in,width:1.5in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\block(boxed){One\n\nTwo\n\nThree}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    static const char *const records[] = {
        /* Frame a: the top edge from the top-left arc's middle round to the top-right's. */
        "d=\"M 0.286611652 0.286611652 C 0.309232203 0.263991101 0.340482203 0.250000000 ",
        /* Frame b, one line deep: the bottom edge from the bottom-right arc's middle. */
        "d=\"M 3.713388348 0.463388348 C "};
    const bool counted = scene_occurrences(&svg, "data-graphic=") == 2;
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const char *found = strstr((const char *)svg.data + previous, records[i]);
        if (!found || !counted)
        {
            fprintf(stderr, "rounded paragraph edges %zu: %s\n%.*s\n", i, records[i],
                    (int)svg.length, (const char *)svg.data);
        }
        CHECK(found && counted);
        previous = (size_t)(found - (const char *)svg.data);
    }
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    puts("PASS rounded paragraph edges: a box broken between frames, each part's edge round its "
         "closed corners");
    return true;
}

/* A frame's own paint in an artwork (LANGUAGE §5): painted where the frame stands among the
 * artwork's leaves, in the box each use resolves (an input's width, a decoration's `area:`), its
 * text after the artwork's leaves; a `\body` frame of a use without a body paints its box. */
static bool native_artwork_boxes(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style: basic)\n"
        "\\artwork(tag, inputs: (w: 1in)){\n"
        "  \\rectangle(x:0in,y:0in,width:0.25in,height:0.25in,fill:(r:200,g:0,b:0))\n"
        "  \\frame(x:0.25in,y:0.25in,width:w,height:0.5in,fill:(r:0,g:200,b:0),corner:4pt){"
        "\\body}\n"
        "  \\rectangle(x:0in,y:0.5in,width:0.25in,height:0.25in,fill:(r:0,g:0,b:200))\n"
        "}\n"
        "\\artwork(band){\\frame(area: margins, stroke:(paint:(r:9,g:9,b:9),width:2pt)){Folio}}\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\tag(x:0.5in,y:0.25in){First}\n"
        "  \\tag(x:2in,y:1.5in,w:1.5in)\n"
        "}\n"
        "\\paginate(report,width:4in,height:3in,margin:0.5in,decorations:[band]){Body text.}\n";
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
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Page 1: each use in its own translation; the frame's fill (green) between the leaves, in
     * the artwork's coordinates, 1in wide by default and 1.5in in the instance of the use giving
     * `w` (its own rows, numbered after the artwork's); the first use's text after its leaves;
     * the second has no body and no text, yet its box paints.
     * Page 2: the decoration's frame on the paginate's margins, its stroke before its text and
     * numbered from the page's first. */
    static const char *const pages[2][10] = {
        {"<g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 0.000000000 1.000000000 "
         "0.500000000 0.250000000)\">",
         "data-graphic=\"1 4 0 0 0 1073741824 1073741824 0 200 0 0\"",
         "data-graphic=\"1 5 2 1073741824 1073741824 5368709120 3221225472 0 0 200 0\" d=\"M ",
         "data-graphic=\"1 6 0 0 2147483648 1073741824 3221225472 0 0 0 200\"", "data-draw=\"",
         "</g><g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 0.000000000 "
         "1.000000000 2.000000000 1.500000000)\">",
         "data-graphic=\"1 7 0 ",
         "data-graphic=\"1 8 2 1073741824 1073741824 7516192768 3221225472 0 0 200 0\"",
         "data-graphic=\"1 9 0 ", "</g>"},
        {"data-graphic=\"1 4 3 2147483648 2147483648 15032385536 10737418240 119304647 9 9 9\"",
         "data-draw=\""}};
    for (size_t page = 0; page < 2; ++page)
    {
        litryn_vector svg;
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), page, svg_limits(),
                                           &svg, &work) == LITRYN_OK);
        CHECK(work.graphics == (page ? 1u : 6u));
        const char *bytes = svg.data;
        size_t from = 0;
        for (size_t i = 0; i < 10 && pages[page][i]; ++i)
        {
            const size_t length = strlen(pages[page][i]);
            size_t at = from;
            while (at + length <= svg.length && memcmp(bytes + at, pages[page][i], length))
            {
                ++at;
            }
            if (at + length > svg.length)
            {
                fprintf(stderr, "artwork boxes page %zu record %zu: %s\n%.*s\n", page, i,
                        pages[page][i], (int)svg.length, bytes);
            }
            CHECK(at + length <= svg.length);
            from = at + length;
        }
        /* The second use draws no text. */
        CHECK(page || scene_occurrences(&svg, "data-draw=") == 5);
        litryn_vector_destroy(&svg);
    }
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("PASS artwork boxes: a frame's own paint among an artwork's leaves, in each use's box");
    return true;
}

/* Concatenated data-draw tuples in paint order; equal sequences mean equal glyphs. */
static bool scene_draws(const litryn_vector *svg, litryn_vector *out)
{
    static const char marker[] = "data-draw=\"";
    const char *bytes = svg->data;
    for (size_t i = 0; i + sizeof(marker) - 1 <= svg->length; ++i)
    {
        if (memcmp(bytes + i, marker, sizeof(marker) - 1))
            continue;
        size_t end = i + sizeof(marker) - 1;
        while (end < svg->length && bytes[end] != '"')
            ++end;
        CHECK(end < svg->length);
        CHECK(litryn_vector_append(out, bytes + i, end - i + 1) == LITRYN_OK);
        i = end;
    }
    return out->length != 0;
}

/* A strike that wraps across two lines paints one stroke per line. Glyph draws
 * equal the unstruck text, and PDF fills follow the SVG strokes. */
static bool native_proof_strike(litryn_font_opentype *fonts, const char *proof_path)
{
    litryn_vector draws[2] = {{0}, {0}};
    litryn_vector svgs[2] = {{0}, {0}};
    for (size_t i = 0; i < 2; ++i)
        CHECK(litryn_vector_init(&draws[i], litryn_allocator_system(), 1, 1) == LITRYN_OK);
    size_t fills[2] = {0, 0};
    for (size_t struck = 0; struck < 2; ++struck)
    {
        char source[1024];
        const int n = snprintf(
            source, sizeof(source),
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:4in,height:3in,bleed:0in){\n"
            "  "
            "\\frame(f,x:0.5in,y:0.5in,width:1.5in,height:2in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Keep %sstruck words across the "
            "line%s end.}}\n"
            "\n",
            struck ? "\\strike{" : "", struck ? "}" : "");
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .hyphenation = TEST_HYPHENATION,
            .publication = 111,
            .projection = {4000000, 200000, 2000000, 1000, 64000000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_text_svg_work work;
        CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(),
                                           &svgs[struck], &work) == LITRYN_OK);
        CHECK(work.rules == (struck ? 2u : 0u) &&
              scene_occurrences(&svgs[struck], "<path data-rule=\"1 ") == work.rules);
        CHECK(scene_draws(&svgs[struck], &draws[struck]));
        litryn_vector pdf;
        CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
        fills[struck] = scene_occurrences(&pdf, "re f\n");
        CHECK(work.rules == fills[struck]);
        litryn_vector_destroy(&pdf);
        if (struck)
            CHECK(scene_pdf_checks(scene, proof_path, "strike", 1, 0, 0));
        litryn_native_publication_destroy(publication);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    CHECK(fills[0] == 0 && fills[1] == 2);
    CHECK(draws[0].length == draws[1].length &&
          !memcmp(draws[0].data, draws[1].data, draws[0].length));
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&draws[i]);
        litryn_vector_destroy(&svgs[i]);
    }
    puts("PASS strike: wrapped stroke per line, unchanged glyph draws, SVG/PDF parity");
    return true;
}

/* The page box by edge (LANGUAGE §7): bleed per edge, the document's slug beyond it (the
 * media reaching the farther of the two on each edge) and the paper's colour, which only the
 * editor's fragment paints (§5). */
static bool native_page_box(litryn_font_opentype *fonts)
{
    const char *source =
        "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\let(cream: (r: 250, g: 244, b: 230))\n"
        "\\document(style: basic, paper-color: cream, slug: (top: 1in/4, bottom: 1in/16))\n"
        "\\page(p,width:6in,height:8in,bleed:(top:1in/8,right:1in/4,bottom:1in/8,left:0in)){\n"
        "  \\rectangle(area: bleed, fill: paper)\n"
        "  \\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(s,through:[f]){\\block(composer:line){Box}}\n"
        "\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.paper_set &&
          view.paper_rgb == 0xfaf4e6u);
    /* The rectangle is the bleed box, exactly: x = -left, width = trim + left + right. */
    CHECK(view.graphic_count == 1 && view.graphics[0].lengths[0].absolute.numerator == 0 &&
          view.graphics[0].lengths[1].absolute.numerator == 1 &&
          view.graphics[0].lengths[1].absolute.negative &&
          view.graphics[0].lengths[1].absolute.denominator == 8 &&
          view.graphics[0].lengths[2].absolute.numerator == 25 &&
          view.graphics[0].lengths[2].absolute.denominator == 4 &&
          view.graphics[0].lengths[3].absolute.numerator == 33 &&
          view.graphics[0].lengths[3].absolute.denominator == 4 && view.graphics[0].rgb[0] == 250 &&
          view.graphics[0].rgb[2] == 230);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 110,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector svg, page = {0}, pdf = {0};
    litryn_text_svg_work work = {0};
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
    /* The preview's paper, and the paint `paper` previewed in its colour. */
    CHECK(scene_occurrences(&svg, "<rect class=\"paper\"") == 1);
    CHECK(scene_occurrences(&svg, "fill=\"#faf4e6\" pointer-events") == 1);
    CHECK(scene_occurrences(&svg, "fill=\"white\"") == 0);
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    /* Media and crop: the farther of bleed and slug by edge; bleed alone; trim. y up. */
    CHECK(scene_occurrences(&pdf, "/MediaBox [0 -9 450 594 ] /CropBox "
                                  "[0 -9 450 594 ] /BleedBox "
                                  "[0 -9 450 585 ] /TrimBox [0 "
                                  "0 432 576 ]") == 1);
    /* Output never paints the paper: no page backdrop in its colour. */
    CHECK(scene_occurrences(&pdf, ".980392157 .956862745 .901960784 rg") == 0);
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &page,
                                       &work) == LITRYN_OK);
    CHECK(scene_occurrences(&page,
                            "viewBox=\"0.000000000 -0.250000000 6.250000000 8.375000000\"") == 1);
    CHECK(scene_occurrences(&page, "#faf4e6\" pointer-events") == 0);
    litryn_vector_destroy(&page);
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("native page box: bleed and slug by edge, the paper previewed and never output");
    return true;
}

/* A source's PDF as a compilation makes it: sized when a frame grows or a paginate continues,
 * then composed on its resolved graph; *frame is that graph's frame `id`, *sized whether it was. */
static bool grown_pdf(litryn_font_opentype *fonts, const char *source, const char *id,
                      litryn_vector *pdf, litryn_publishing_frame *frame, bool *sized)
{
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report minimum = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &minimum) == LITRYN_OK &&
          minimum.outcome == LITRYN_PUBLISHING_READY);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 124,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = minimum.result;
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(minimum.result, &view) == LITRYN_OK);
    litryn_publishing *graph = minimum.result;
    litryn_native_flow_report flow = {.failed = SIZE_MAX};
    *sized = view.grown_count || view.sequence_count;
    if (*sized)
    {
        CHECK(litryn_native_publication_flow(litryn_allocator_system(), &q, &flow) == LITRYN_OK &&
              flow.outcome == LITRYN_NATIVE_FLOW_READY && flow.grown_count == view.grown_count);
        const litryn_publishing_occurrences at = {.counts = flow.counts,
                                                  .count = flow.count,
                                                  .after = flow.after,
                                                  .after_count = flow.after_count,
                                                  .marks = flow.marks.marks,
                                                  .mark_count = flow.marks.count,
                                                  .grown = flow.grown,
                                                  .grown_count = flow.grown_count};
        litryn_publishing_report resolved = {0};
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, &at, NULL, &resolved) == LITRYN_OK &&
              resolved.outcome == LITRYN_PUBLISHING_READY);
        graph = resolved.result;
        q.document.document.publishing = graph;
    }
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    CHECK(litryn_publishing_get(graph, &view) == LITRYN_OK);
    if (*sized)
    {
        CHECK(litryn_native_publication_flow_check(publication, &view, &flow) == LITRYN_OK);
        /* Lines broken at a frame's own width don't tell that width again. */
        bool broken = false;
        for (size_t i = 0; i < view.source_frame_count; ++i)
        {
            const litryn_publishing_frame *at =
                litryn_publishing_frame_at(view.order, i).definition;
            const litryn_native_presentation *shown = NULL;
            CHECK(litryn_native_scene_child(litryn_native_publication_scene(publication), at->story,
                                            &shown) == LITRYN_OK);
            broken |= at->fit.wide && shown->layout.broken;
        }
        CHECK(broken || litryn_native_publication_flow_exact(publication, &view, &flow));
    }
    bool found = false;
    for (size_t i = 0; i < view.frame_count; ++i)
    {
        const litryn_publishing_frame_view position = litryn_publishing_frame_at(view.order, i);
        if (!strcmp(position.id, id))
        {
            *frame = *position.definition;
            found = true;
        }
    }
    CHECK(found);
    litryn_text_svg_work work = {0};
    *pdf = (litryn_vector){0};
    CHECK(scene_pdf(litryn_native_publication_scene(publication), litryn_allocator_system(),
                    svg_limits(), pdf, &work) == LITRYN_OK);
    litryn_native_publication_destroy(publication);
    if (graph != minimum.result)
    {
        litryn_publishing_destroy(graph);
    }
    litryn_publishing_report_destroy(&minimum);
    litryn_native_flow_report_release(&flow);
    destroy(&f);
    return true;
}

/* Sizing builds one capacity graph a pass: a flow's first capacity is known from the counts, with
 * no graph built to count its pages, and the pages are those a capacity measured on a built graph
 * gives. */
static bool native_flow_sizing_graphs(litryn_font_opentype *fonts)
{
    static char source[32768];
    size_t used =
        (size_t)snprintf(source, sizeof(source),
                         "\\style(b,font-family:\"Tinos\",font-size:10pt)\n"
                         "\\document(style:b)\n\\paginate(lead){\\heading(intro){Intro}}\n");
    for (size_t k = 0; k < 40; ++k)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used,
                                 "\\paginate(p%zu){See \\ref(intro, show: page).}\n", k);
        CHECK(used < sizeof(source));
    }
    /* The last flow runs on: its pages grow past its first capacity. */
    used += (size_t)snprintf(source + used, sizeof(source) - used, "\\paginate(long){");
    for (size_t k = 0; k < 1500; ++k)
    {
        used += (size_t)snprintf(source + used, sizeof(source) - used, "Words.\n\n");
        CHECK(used < sizeof(source));
    }
    CHECK(snprintf(source + used, sizeof(source) - used, "}\n") == 2);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report minimum = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &minimum) == LITRYN_OK &&
          minimum.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_view view;
    CHECK(litryn_publishing_get(minimum.result, &view) == LITRYN_OK && view.sequence_count == 42);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 125,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = minimum.result;
    litryn_native_flow_report flow = {.failed = SIZE_MAX};
    CHECK(litryn_native_publication_flow(litryn_allocator_system(), &q, &flow) == LITRYN_OK &&
          flow.outcome == LITRYN_NATIVE_FLOW_READY && flow.count == 42);
    CHECK(flow.passes > 42 && flow.graphs == flow.passes);
    for (size_t t = 0; t + 1 < flow.count; ++t)
    {
        CHECK(flow.counts[t] == 1);
    }
    CHECK(flow.counts[41] > litryn_publishing_flow_capacity(1, 0));
    /* The graph at those counts holds them, and the capacity it measures is the one the counts
     * gave. */
    const litryn_publishing_occurrences at = {.counts = flow.counts, .count = flow.count};
    litryn_publishing_report resolved = {0};
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, &at, NULL, &resolved) == LITRYN_OK &&
          resolved.outcome == LITRYN_PUBLISHING_READY);
    CHECK(litryn_publishing_get(resolved.result, &view) == LITRYN_OK);
    for (size_t t = 0; t < view.sequence_count; ++t)
    {
        CHECK(litryn_publishing_sequence_capacity(&view, t) ==
              litryn_publishing_flow_capacity(flow.counts[t], 0));
    }
    CHECK(litryn_publishing_flow_capacity(7, LITRYN_PUBLISHING_PAGE_NUMBERS - 3) == 10 &&
          litryn_publishing_flow_capacity(7, LITRYN_PUBLISHING_PAGE_NUMBERS) == 7 &&
          litryn_publishing_flow_capacity(80, 0) == 100);
    litryn_publishing_report_destroy(&resolved);
    litryn_publishing_report_destroy(&minimum);
    litryn_native_flow_report_release(&flow);
    destroy(&f);
    puts("flow sizing: one capacity graph a pass, the first capacity known from the counts");
    return true;
}

static litryn_quantity_length grown_sum(litryn_quantity_length a, litryn_quantity_length b,
                                        bool *ok)
{
    litryn_quantity out = {0};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_INVALID_VALUE;
    *ok = litryn_quantity_binary((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED;
    return out.as.length;
}

/* An exact length as source writes it: `Nin / D`. */
static void grown_length(char *out, size_t size, litryn_quantity_length length)
{
    snprintf(out, size, "%s%lluin / %llu", length.absolute.negative ? "-" : "",
             (unsigned long long)length.absolute.numerator,
             (unsigned long long)length.absolute.denominator);
}

/* A top object written last moves above the text. Once it moves, the final
 * gap is the object's, whether the text before it had less, as much or
 * more space after it. The same object written first needs no such move. */
static bool grown_top_objects(litryn_font_opentype *fonts)
{
    static const char shape[] =
        "\\rectangle(width: 0.5in, height: 0.2in, fill: black, anchor: top)";
    static const unsigned spaces[] = {0, 3, 6, 24};
    for (unsigned up = 0; up < 2; ++up)
    {
        litryn_vector last = {0};
        litryn_quantity_length expected = {0};
        for (size_t i = 0; i <= sizeof(spaces) / sizeof(*spaces); ++i)
        {
            char source[1024], body[128];
            CHECK(snprintf(body, sizeof(body), "\\block(space-after:%upt){Before.}",
                           i ? spaces[i - 1] : 0) > 0);
            CHECK(snprintf(source, sizeof(source),
                           "\\document(font-family:\"Tinos\",font-size:10pt,leading:12pt,"
                           "space-after:6pt)\n\\page(p,size:a5){\\frame(a,x:0.5in,y:3in,"
                           "width:4in,fill:white,grow:%s){%s\n\n%s}}",
                           up ? "up" : "down", i ? body : shape, i ? shape : body) > 0);
            bool sized = false;
            litryn_publishing_frame frame;
            litryn_vector pdf = {0};
            CHECK(grown_pdf(fonts, source, "a", &pdf, &frame, &sized) && sized);
            const litryn_quantity_length height = frame.lengths[LITRYN_PUBLISHING_HEIGHT];
            if (!i)
            {
                expected = height;
            }
            else
            {
                CHECK(litryn_quantity_length_same(height, expected));
            }
            /* PDF paint order follows source order. Compare the same order with
             * and without space after the text that moves to the end. */
            if (i == 1)
            {
                last = pdf;
                continue;
            }
            if (i)
            {
                CHECK(pdf.length == last.length && !memcmp(pdf.data, last.data, pdf.length));
            }
            litryn_vector_destroy(&pdf);
        }
        litryn_vector_destroy(&last);
    }
    return true;
}

/* Auto-size (`grow`, LANGUAGE §5): an omitted height fits
 * its frame to its text. The oracle: the derived height (and with `grow: up` the derived top)
 * written as the frame's own `height:` (and `y:`) composes the same PDF, byte for byte, and a
 * hundredth of an inch more does not; `up` keeps its bottom edge where `y` puts it. */
static bool native_grown_frames(litryn_font_opentype *fonts)
{
    CHECK(grown_top_objects(fonts));
#define GROWN_TEXT \
    "The harbour office posts the week's tides on its door every Monday, and the boats that " \
    "leave before dawn read them by lamplight."
#define GROWN_TABLE "\\table(cell-inset:(top:2pt,right:4pt,bottom:24pt,left:4pt)){"
    /* Where the frame stands: on a page, in a turned group, in a spread, on a page written in a
     * paginate's text. */
    static const char *const places[][2] = {
        {"\\page(p,width:6in,height:8in){\n", "\n}\n"},
        {"\\page(p,width:6in,height:8in){\\group(x:1in,y:1in,rotation:90deg){", "}}\n"},
        {"\\spread{\\page(p,width:6in,height:8in){", "}\n\\page(q,width:6in,height:8in)}\n"},
        {"\\paginate(t,width:6in,height:8in){Before.\n\n\\page(p,width:6in,height:8in){",
         "}\n\nAfter.}\n"},
    };

    static const struct
    {
        const char *options, *text;
        size_t place;
        int bottom; /* grow: up's y in hundredths of an inch, or 0 */
    } cases[] = {
        /* Down from y, with insets in millimetres, a fill, a second paragraph. */
        {"x:18mm,y:20mm,width:60mm,inset:3mm,fill:(r:200,g:220,b:240)",
         "{" GROWN_TEXT "\n\nA second paragraph.}", 0, 0},
        /* Up from y as its bottom edge. */
        {"x:1in,y:5.9in,width:60mm,inset:2mm,grow:up,stroke:(r:0,g:0,b:0)", "{" GROWN_TEXT "}", 0,
         590},
        /* The frame grows past the top of the sheet. No line is overset. */
        {"x:1in,y:0.1in,width:2in,grow:up", "{One.\\newline()Two.}", 0, 10},
        /* Aligned to the bottom, its first baseline at its capitals: no room to move. */
        {"x:1in,y:1in,width:2in,inset:0.1in,vertical-align:bottom,first-baseline:cap-height",
         "{" GROWN_TEXT "}", 0, 0},
        /* A footnote: its area and gap at the foot of the grown text. */
        {"x:1in,y:1in,width:3in,inset:0.125in",
         "{Tides\\footnote{Read at the bar.} " GROWN_TEXT "}", 0, 0},
        /* Up from y on the baseline grid: its lines on the grid from its derived top. */
        {"x:1in,y:7in,width:2in,inset:0.1in,grow:up",
         "{\\block(g){" GROWN_TEXT "}\n\n\\block(g){On the grid.}}", 0, 700},
        /* In a turned group, in a spread, on a page in a paginate's text; up in a group. */
        {"x:0in,y:0in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)", "{" GROWN_TEXT "}", 1, 0},
        {"x:0in,y:3in,width:2in,inset:0.1in,grow:up", "{" GROWN_TEXT "}", 1, 300},
        {"x:1in,y:1in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)", "{" GROWN_TEXT "}", 2, 0},
        {"x:1in,y:1in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)", "{" GROWN_TEXT "}", 3, 0},
        /* Down to a table's last row's foot, its cells' lower inset or its least height below its
         * lines: with a footnote in a cell, aligned to the bottom, and up from y. */
        {"x:1in,y:1in,width:2in,inset:0.1in,fill:(r:200,g:220,b:240)",
         "{" GROWN_TEXT "\n\n" GROWN_TABLE "\\row{a | b}\n\\row{c | d}}}", 0, 0},
        {"x:1in,y:1in,width:3in,inset:0.125in",
         "{" GROWN_TABLE "\\row{Tides\\footnote{Read at the bar.} | b}}}", 0, 0},
        {"x:1in,y:1in,width:2in,vertical-align:bottom", "{\\table{\\row(min-height:40pt){a | b}}}",
         0, 0},
        {"x:1in,y:7in,width:2in,inset:0.1in,grow:up", "{" GROWN_TABLE "\\row{a | b}}}", 0, 700},
        /* Down to the foot of a drop cap that reaches past its paragraph's last line. */
        {"x:1in,y:1in,width:2in,fill:(r:200,g:220,b:240)", "{One.\n\n\\block(drop-cap:3){A}}", 0,
         0},
        {"x:1in,y:7in,width:2in,inset:0.1in,vertical-align:bottom,grow:up",
         "{\\block(drop-cap:3){A}}", 0, 700},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        const char *grid = strstr(cases[k].text, "\\block(g)") ? ",baseline-grid:12pt" : "";
        /* The document holding `\frame(a,OPTIONS)TEXT` where its case places it. */
#define GROWN_SOURCE(out, ...) \
    do \
    { \
        char frame[1024], body[1536]; \
        CHECK(snprintf(frame, sizeof(frame), __VA_ARGS__) > 0); \
        CHECK(snprintf(body, sizeof(body), "%s%s%s", places[cases[k].place][0], frame, \
                       places[cases[k].place][1]) > 0); \
        CHECK(snprintf(out, sizeof(out), \
                       "\\style(b,font-family:\"Tinos\",font-size:10pt,leading:13pt)\n" \
                       "\\style(g,baseline-grid-align:true)\n\\document(style:b%s)\n%s", \
                       grid, body) > 0); \
    } while (0)
        char grown[2048], written[2048];
        GROWN_SOURCE(grown, "\\frame(a,%s)%s", cases[k].options, cases[k].text);
        litryn_vector a, b;
        litryn_publishing_frame fa, fb;
        bool sized = false;
        if (!grown_pdf(fonts, grown, "a", &a, &fa, &sized))
        {
            fprintf(stderr, "grown case %zu:\n%s\n", k, grown);
        }
        CHECK(sized && fa.fit.grow && fa.fit.grow_measured && fa.fit.grown == 0);
        /* The same frame with its derived box written: no growing, and no sizing but a
         * paginate's. */
        char height[128], top[128], options[1024];
        grown_length(height, sizeof(height), fa.lengths[LITRYN_PUBLISHING_HEIGHT]);
        grown_length(top, sizeof(top), fa.lengths[LITRYN_PUBLISHING_Y]);
        const bool up = fa.fit.grow == LITRYN_PUBLISHING_GROW_UP;
        CHECK(up == (cases[k].bottom != 0));
        CHECK(snprintf(options, sizeof(options), "%s", cases[k].options) > 0);
        char *grow = strstr(options, ",grow:up");
        if (grow)
        {
            memmove(grow, grow + strlen(",grow:up"), strlen(grow + strlen(",grow:up")) + 1);
        }
        char *y = strstr(options, "y:");
        CHECK(y);
        char *after = strchr(y, ',');
        CHECK(after);
        if (up)
        {
            /* y is the derived top, then the rest of the options. */
            GROWN_SOURCE(written, "\\frame(a,%.*sy:%s,height:%s%s)%s", (int)(y - options), options,
                         top, height, after, cases[k].text);
        }
        else
        {
            GROWN_SOURCE(written, "\\frame(a,%s,height:%s)%s", options, height, cases[k].text);
        }
        CHECK(grown_pdf(fonts, written, "a", &b, &fb, &sized) && (!sized || cases[k].place == 3) &&
              !fb.fit.grow);
        if (a.length != b.length || memcmp(a.data, b.data, a.length))
        {
            fprintf(stderr, "grown case %zu differs from its written height:\n%s\n", k, written);
        }
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        litryn_vector_destroy(&b);
        if (!up)
        {
            /* The negative control: a taller box is another PDF. */
            GROWN_SOURCE(written, "\\frame(a,%s,height:%s + 0.01in)%s", options, height,
                         cases[k].text);
            CHECK(grown_pdf(fonts, written, "a", &b, &fb, &sized) &&
                  (!sized || cases[k].place == 3));
            CHECK(a.length != b.length || memcmp(a.data, b.data, a.length));
            litryn_vector_destroy(&b);
        }
        else
        {
            /* Its bottom edge stays where y puts it: the derived top and height add up to it. */
            bool ok = false;
            const litryn_quantity_length bottom = grown_sum(
                fa.lengths[LITRYN_PUBLISHING_Y], fa.lengths[LITRYN_PUBLISHING_HEIGHT], &ok);
            CHECK(ok && !bottom.absolute.negative &&
                  bottom.absolute.numerator * 100 ==
                      (uint64_t)cases[k].bottom * bottom.absolute.denominator);
        }
        litryn_vector_destroy(&a);
#undef GROWN_SOURCE
    }
#undef GROWN_TABLE
#undef GROWN_TEXT
    puts("native grown frames: an omitted height fits the text, down and up, aligned, with a "
         "footnote, up on the baseline grid, in a turned group, a spread and a page in a "
         "paginate's text, to a table's last row's foot and a short paragraph's drop cap's; the "
         "derived box written as source composes byte-identical PDF");
    return true;
}

/* A frame without `width:` is as wide as its text's widest line (LANGUAGE "Auto-size frames"). The
 * oracle: that width written as source, with the text set at its start, composes byte-identical
 * PDF, while a width a little less is another. */
static bool native_wide_frames(litryn_font_opentype *fonts)
{
#define WIDE_TEXT "This label runs on until the room there is for it ends, then goes on below."
#define WIDE_PAGE "\\page(p,width:4in,height:6in){"
    /* `@` stands for the width's option, `#` for the text's alignment. */
    static const char *const cases[] = {
        WIDE_PAGE "\\frame(a,x:1in,y:1in@,inset:3mm,stroke:black){Read}}",
        /* Broken where the page ends; its forced line ends stay. */
        WIDE_PAGE "\\frame(a,x:1in,y:1in@,fill:(r:200,g:220,b:240)){" WIDE_TEXT "\\newline Two.}}",
        /* No line justifies, whatever is written. */
        WIDE_PAGE "\\frame(a,x:1in,y:1in@,stroke:black){\\block(align:#){" WIDE_TEXT "}}}",
        WIDE_PAGE
        "\\frame(a,x:1in,y:1in@,stroke:black){\\block(align:center){One.\n\nA longer one.}}}",
        /* Broken where its group ends, the inner group's way to it counted. */
        WIDE_PAGE "\\group(x:1in,y:1in,width:2in,height:3in){\\group(x:0.5in){"
                  "\\frame(a,x:0.25in@,stroke:black){" WIDE_TEXT "}}}}",
        /* Its height written, or growing up. */
        WIDE_PAGE "\\frame(a,x:1in,y:1in@,height:3in,vertical-align:bottom,stroke:black){" WIDE_TEXT
                  "}}",
        WIDE_PAGE "\\frame(a,x:1in,y:5in@,grow:up,inset:0.1in,stroke:black){" WIDE_TEXT "}}",
        /* Past the page's edge it has the page's whole width. */
        WIDE_PAGE "\\frame(a,x:5in,y:1in@,stroke:black){Read}}",
        /* A table takes the room there is. */
        WIDE_PAGE "\\frame(a,x:1in,y:1in@,stroke:black){\\table{\\row{a | b}}}}",
        /* On a page in a paginate's text. */
        "\\paginate(q,width:4in,height:4in){One.\n\n\\page(p){\\frame(a,x:1in,y:1in@,stroke:black)"
        "{" WIDE_TEXT "}}\n\nTwo.}",
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
    {
        char source[2048];
        char width[160] = "";
        litryn_vector pdfs[3];
        for (size_t pass = 0; pass < 3; ++pass)
        {
            size_t n = (size_t)snprintf(source, sizeof(source), "%s",
                                        "\\style(b,font-family:\"Tinos\",font-size:10pt,"
                                        "leading:13pt)\n\\document(style:b)\n");
            for (const char *at = cases[k]; *at; ++at)
            {
                const char *put = *at == '@'   ? width
                                  : *at == '#' ? pass ? "start" : "justify"
                                               : NULL;
                const int wrote = put ? snprintf(source + n, sizeof(source) - n, "%s", put)
                                      : snprintf(source + n, sizeof(source) - n, "%c", *at);
                CHECK(wrote >= 0 && (size_t)wrote < sizeof(source) - n);
                n += (size_t)wrote;
            }
            litryn_publishing_frame frame;
            bool sized = false;
            if (!grown_pdf(fonts, source, "a", &pdfs[pass], &frame, &sized))
            {
                fprintf(stderr, "wide case %zu:\n%s\n", k, source);
                return false;
            }
            CHECK(pass ? !frame.fit.wide : sized && frame.fit.wide && frame.fit.width_measured);
            if (!pass)
            {
                char value[128];
                grown_length(value, sizeof(value), frame.lengths[LITRYN_PUBLISHING_WIDTH]);
                CHECK(snprintf(width, sizeof(width), ",width:%s", value) > 0);
            }
            else if (pass == 1)
            {
                CHECK(snprintf(width + strlen(width), sizeof(width) - strlen(width), " - 0.01in") >
                      0);
            }
        }
        const bool same =
            pdfs[0].length == pdfs[1].length && !memcmp(pdfs[0].data, pdfs[1].data, pdfs[0].length);
        if (!same)
        {
            fprintf(stderr, "wide case %zu differs from its written width:\n%s\n", k, source);
        }
        CHECK(same);
        CHECK(pdfs[1].length != pdfs[2].length ||
              memcmp(pdfs[1].data, pdfs[2].data, pdfs[1].length));
        for (size_t pass = 0; pass < 3; ++pass)
        {
            litryn_vector_destroy(&pdfs[pass]);
        }
    }
#undef WIDE_PAGE
#undef WIDE_TEXT
    puts("native wide frames: an omitted width is the widest line's, in the room its page or group "
         "leaves, never justified, its height written, fitted or growing up, with a table and in a "
         "paginate's page; the width written as source composes byte-identical PDF");
    return true;
}

/* An artwork painting on several document layers paints each layer's top-level children in that
 * layer (LANGUAGE §7): a decoration's background part under the page's own content, its notes
 * part over it; a spread's own children after each page's content of their layer. */
static bool native_layer_parts(litryn_font_opentype *fonts)
{
    const char *source =
        "\\document(layers:[background,text,notes],default-layer:text,bleed:1in/8)\n"
        "\\artwork(mix){\\group(layer:background){\\rectangle(x:0in,y:0in,width:1in,height:1in,"
        "fill:(r:17,g:0,b:0))}\n"
        "\\group(layer:notes){\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:68,g:0,b:0))}}"
        "\n"
        "\\spread{\n"
        "\\page(l,width:4in,height:4in,decorations:[mix]){\\rectangle(x:1in,y:1in,width:1in,"
        "height:1in,fill:(r:51,g:0,b:0))}\n"
        "\\page(r,width:4in,height:4in)\n"
        "\\group(layer:background){\\rectangle(x:0in,y:2in,width:8in,height:1in,"
        "fill:(r:34,g:0,b:0))}\n"
        "\\group(layer:notes){\\rectangle(x:0in,y:3in,width:8in,height:1in,"
        "fill:(r:85,g:0,b:0))}\n"
        "}\n";
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, NULL, &graph) == LITRYN_OK &&
          graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 111,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector page = {0};
    litryn_text_svg_work work = {0};
    /* Bottom to top: the decoration's background, the spread's background, the page's own, the
     * decoration's notes, the spread's notes. */
    CHECK(litryn_native_scene_svg_page(scene, litryn_allocator_system(), 0, svg_limits(), &page,
                                       &work) == LITRYN_OK);
    CHECK(litryn_vector_append(&page, "", 1) == LITRYN_OK);
    const char *text = page.data;
    const char *order[] = {"#110000", "#220000", "#330000", "#440000", "#550000"};
    const char *before = text;
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); ++k)
    {
        const char *at = strstr(text, order[k]);
        CHECK(at && at >= before && strstr(at + 1, order[k]) == NULL);
        before = at;
    }
    /* The editor's fragment shows the spread's pages side by side; output writes each alone. */
    litryn_vector fragment = {0};
    CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &fragment, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&fragment,
                            "data-spread=\"first\" style=\"--spread-left:0.000000000px;--spread-"
                            "half:384.000000000px;--spread-rise:0.000000000px;--spread-tail:0."
                            "000000000px\"") == 1);
    CHECK(scene_occurrences(&fragment, "data-spread=\"last\" style=\"--spread-left:384.000000000px;"
                                       "--spread-half:384.000000000px;--spread-rise:-384."
                                       "000000000px;--spread-tail:0.000000000px\"") == 1);
    CHECK(scene_occurrences(&page, "data-spread") == 0);
    litryn_vector_destroy(&fragment);
    /* Bleed only on the spread's outer edges: none at the spine, left page right, right page
     * left (LANGUAGE §7). */
    litryn_vector pdf = {0};
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/BleedBox [-9 -9 288 "
                                  "297 ]") == 1);
    CHECK(scene_occurrences(&pdf, "/BleedBox [0 -9 297 "
                                  "297 ]") == 1);
    litryn_vector_destroy(&pdf);
    litryn_vector_destroy(&page);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    puts("native spread paint: an artwork on several layers paints each part in its layer, and "
         "a spread bleeds only on its outer edges");
    return true;
}

static bool native_proof_bleed(litryn_font_opentype *fonts)
{
    const char *values[] = {"1in/8", "2147483648in"};
    for (size_t i = 0; i < 2; ++i)
    {
        char source[1024];
        const int n = snprintf(
            source, sizeof(source),
            "\\style(basic, font-family:\"Tinos\",font-size:12pt,align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:%s){\n"
            "  \\frame(f,x:1in,y:1in,width:4in,height:5in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Bleed}}\n"
            "\n",
            values[i]);
        CHECK(n > 0 && (size_t)n < sizeof(source));
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, NULL, &graph) == LITRYN_OK &&
              graph.result);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .hyphenation = TEST_HYPHENATION,
            .publication = 109,
            .projection = {4000000, 200000, 2000000, 1000, 64000000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector svg, pdf = {0};
        litryn_text_svg_work work = {0};
        CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
        const litryn_result result =
            scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work);
        if (i)
        {
            CHECK(result == LITRYN_ERROR_LIMIT && !pdf.data);
        }
        else
        {
            CHECK(result == LITRYN_OK);
            CHECK(scene_occurrences(&pdf, "/MediaBox [-9 -9 441 585 ]") == 1);
            CHECK(scene_occurrences(&pdf, "/TrimBox [0 0 432 576 ]") == 1);
            litryn_vector_destroy(&pdf);
        }
        litryn_vector_destroy(&svg);
        litryn_native_publication_destroy(publication);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    puts(
        "native proof bleed: exact boxes; PDF-only range refusal preserves ordinary SVG admission");
    return true;
}

/* Paragraph boxes (LANGUAGE §6): a rule above a paragraph is its box's top edge, the box
 * reaching from its column's top (its top inset above the line) to its line's bottom; a rounded,
 * filled callout stroked inside by one line breaks across two frames, each part open where it
 * breaks (square corners there and no edge, the stroke an open outline clipped to its part); a
 * box one inch wide from its column's left edge. Lines are exactly 18pt, so every box follows from
 * the source's numbers, which tests/native_proof.py rebuilds. Boxes paint after the frame's own
 * paint and before its text. */
/* Print colour (LANGUAGE §5): CMYK, a spot ink and a tint of it, Lab, grey, registration and
 * the built-in black, overprinting where asked and in text in the built-in black. Each record
 * previews in sRGB and says its ink; the PDF paints the ink. tests/native_proof.py derives every
 * PDF colour operator from the SVG's data-ink and checks each preview by its own conversion. */
static bool native_proof_colours(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\let(brand:(spot:\"Harbour Blue\",fallback:(c:100%,m:45%,y:0%,k:10%)),"
        "sea:(c:80%,m:10%,y:0%,k:20%),clay:(l:60,a:30,b:-40))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1in,height:0.75in,fill:sea,"
        "stroke:(paint:brand,width:2pt),overprint:stroke)\n"
        "  \\rectangle(x:1.5in,y:0.25in,width:1in,height:0.75in,fill:\\tint(brand,amount:40%),"
        "overprint:fill)\n"
        "  \\ellipse(x:2.75in,y:0.25in,width:1in,height:0.75in,fill:clay,stroke:(gray:30%))\n"
        "  \\line(x:0.25in,y:1.25in,to:(x:3.5in,y:0in),stroke:registration)\n"
        "  \\line(x:0.25in,y:1.375in,to:(x:3.5in,y:0in),stroke:(paint:black,width:2pt),"
        "overprint:stroke)\n"
        "  \\frame(a,x:0.25in,y:1.5in,width:3.5in,height:1.25in){Black \\color(brand){spot} "
        "\\color(black){named} \\color((r:0,g:0,b:0)){rgb} \\color((gray:50%)){grey} "
        "\\underline{under}}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    static const char *const inks[] = {
        "fill=\"#29b8cc\" data-ink=\"cmyk 0.8 0.1 0 0.2\"",
        "data-ink=\"spot 0 1\" data-overprint=\"1\"",
        "fill=\"#93c9f5\" data-ink=\"spot 0 0.4\" data-overprint=\"1\"",
        "data-ink=\"lab 60 30 -40\"",
        "stroke=\"#b3b3b3\" stroke-width=\"0.013888889\" data-ink=\"gray 0.3\"",
        "stroke=\"#000000\" stroke-width=\"0.013888889\" data-ink=\"registration 1\"",
        ("stroke=\"#000000\" stroke-width=\"0.027777778\" data-ink=\"cmyk 0 0 0 1 black\" "
         "data-overprint=\"1\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(inks) / sizeof(inks[0]); ++i)
    {
        const char *at = strstr((const char *)svg.data, inks[i]);
        if (!at || (size_t)(at - (const char *)svg.data) < previous)
            fprintf(stderr, "colour record %zu: %s\n%.*s\n", i, inks[i], (int)svg.length,
                    (const char *)svg.data);
        CHECK(at && (size_t)(at - (const char *)svg.data) >= previous);
        previous = (size_t)(at - (const char *)svg.data);
    }
    /* Text: the spot ink, the built-in black by name, sRGB black (no ink) and grey. */
    CHECK(scene_occurrences(&svg, "fill=\"#000000\" data-ink=\"cmyk 0 0 0 1 black\"/>") == 5 &&
          scene_occurrences(&svg, "data-ink=\"spot 0 1\"/>") == 4 &&
          scene_occurrences(&svg, "fill=\"#808080\" data-ink=\"gray 0.5\"/>") == 4);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "/ExtGState << /ov << /Type /ExtGState /OP true /op true "
                                  "/OPM 1 >> >> ") == 1 &&
          scene_occurrences(&pdf, "/sp0 [/Separation /Harbour#20Blue /DeviceCMYK << "
                                  "/FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 "
                                  "[1 .45 0 .1 ] /N 1 >>] ") == 1 &&
          scene_occurrences(&pdf, "\n.8 .1 0 .2 k\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\n/sp0 CS 1 SCN\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\n/sp0 cs .4 scn\n") == 1 &&
          scene_occurrences(&pdf, "\n/lab cs 60 30 -40 scn\n") == 1 &&
          scene_occurrences(&pdf, "\n.7 G\n") == 1 &&
          scene_occurrences(&pdf, "\n/all CS 1 SCN\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\n0 0 0 1 K\n") == 1 &&
          scene_occurrences(&pdf, " cm\n0 0 0 1 k\n") == 1);
    /* Text in the built-in black, by default or by name, overprints; in sRGB black it does not.
     */
    CHECK(scene_occurrences(&pdf, "q\n/ov gs\nBT\n") == 3 &&
          scene_occurrences(&pdf, "q\n/ov gs\nBT\n0 0 0 1 k\n") == 1 &&
          scene_occurrences(&pdf, "q\nBT\n/sp0 cs 1 scn\n") == 1 &&
          scene_occurrences(&pdf, "q\nBT\n0 0 0 rg\n") == 1 &&
          scene_occurrences(&pdf, "]TJ\n.5 g\n") == 1);
    litryn_vector_destroy(&pdf);
    CHECK(scene_pdf_checks(scene, proof_path, "colours", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS print colour: CMYK, spot and tint, Lab, grey, registration, black, overprint\n");
    return true;
}

/* A CMYK profile (LANGUAGE §5): the PDF embeds its bytes unchanged as an ICC stream of four
 * components, its last object, named by the catalog's output intent; the SVG previews as ever. */
static bool native_print_profile(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style:basic,cmyk-profile:\"press.icc\")\n"
        "\\let(brand:(spot:\"Rust\",fallback:(c:0%,m:60%,y:80%,k:20%)))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0.25in,y:0.25in,width:1in,height:1in,fill:(c:80%,m:10%,y:0%,k:20%),"
        "stroke:brand)\n"
        "  \\frame(a,x:0.25in,y:1.5in,width:3.5in,height:1in){Black}\n"
        "}\n";
    unsigned char profile[160] = {0, 0, 0, 160};
    memcpy(profile + 16, "CMYK", 4);
    memcpy(profile + 36, "acsp", 4);
    for (size_t i = 128; i < sizeof(profile); ++i)
    {
        profile[i] = (unsigned char)i;
    }
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "press.icc", profile, sizeof(profile)) ==
          LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result);
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 117,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    /* The scene holds its own copy: the bank may go. */
    litryn_library_bank_destroy(bank);
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
    const char *bytes = pdf.data;
    const char *embedded = NULL;
    for (size_t i = 0; i + sizeof(profile) <= pdf.length && !embedded; ++i)
    {
        embedded = !memcmp(bytes + i, profile, sizeof(profile)) ? bytes + i : NULL;
    }
    char intent[160];
    /* Searched byte by byte: font programs before it hold zero bytes. */
    static const char head[] = "<< /N 4 /Alternate /DeviceCMYK /Length ";
    const char *stream = NULL;
    for (size_t i = 0; i + sizeof(head) - 1 <= pdf.length && !stream; ++i)
    {
        stream = !memcmp(bytes + i, head, sizeof(head) - 1) ? bytes + i : NULL;
    }
    unsigned object = 0, length = 0;
    CHECK(stream && embedded && embedded > stream &&
          sscanf(stream - 16, "%*[^\n]\n%u 0 obj", &object) == 1 &&
          sscanf(stream, "<< /N 4 /Alternate /DeviceCMYK /Length %u 0 R", &length) == 1 &&
          length == object + 1);
    /* The profile characterises DeviceCMYK as the output intent, so CMYK paint, the page's black
     * and spot fallbacks stay DeviceCMYK, where overprint mode 1 applies. */
    snprintf(intent, sizeof(intent),
             "/OutputIntents [<< /Type /OutputIntent /S /GTS_PDFX /OutputConditionIdentifier "
             "(Custom) /DestOutputProfile %u 0 R >>] ",
             object);
    CHECK(scene_occurrences(&pdf, intent) == 1 && !scene_occurrences(&pdf, "/ICCBased"));
    CHECK(scene_occurrences(&pdf, "/sp0 [/Separation /Rust /DeviceCMYK << /FunctionType 2 "
                                  "/Domain [0 1] /C0 [0 0 0 0] /C1 [0 .6 .8 .2 ] /N 1 >>] ") == 1 &&
          scene_occurrences(&pdf, " cm\n0 0 0 1 k\n") == 1 &&
          scene_occurrences(&pdf, "\n.8 .1 0 .2 k\n") == 1 &&
          scene_occurrences(&pdf, "\n/sp0 CS 1 SCN\n") == 1);
    /* The profile and its length are the last objects the plan numbers: after them come only
     * the object streams, which the expanded file holds no more, and the cross-reference stream,
     * the last of all. */
    const unsigned char *xref = pdf_streams_find(
        pdf.data, (const unsigned char *)pdf.data + pdf.length, "<< /Type /XRef /Size ");
    CHECK(xref);
    const unsigned long size = strtoul((const char *)xref + 21, NULL, 10);
    CHECK(size > object + 2);
    for (unsigned long id = object + 2; id < size; ++id)
    {
        char number[40];
        snprintf(number, sizeof(number), "\n%lu 0 obj\n", id);
        CHECK(scene_occurrences(&pdf, number) == (id == size - 1));
    }
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    printf("PASS CMYK profile: embedded as the output intent, CMYK paint in DeviceCMYK\n");
    return true;
}

/* The PDF of `source` with "press.icc", a small stand-in CMYK profile, supplied to its bank, and
 * `drawing` as "art/mark.svg" when not NULL; `pdf` the caller's to destroy. */
static bool profiled_pdf(litryn_font_opentype *fonts, const char *source, const char *drawing,
                         litryn_vector *pdf)
{
    unsigned char profile[160] = {0, 0, 0, 160};
    memcpy(profile + 16, "CMYK", 4);
    memcpy(profile + 36, "acsp", 4);
    fixture f;
    CHECK(create(&f, source, 0));
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "press.icc", profile, sizeof(profile)) ==
          LITRYN_OK);
    CHECK(!drawing || litryn_library_bank_supply_asset(bank, "art/mark.svg", drawing,
                                                       strlen(drawing)) == LITRYN_OK);
    litryn_publishing_report graph;
    CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                            f.authored, NULL, bank, &graph) == LITRYN_OK &&
          graph.result);
    litryn_raster_image *image = NULL;
#if LITRYN_NATIVE_RASTER
    const litryn_raster_limits limits = {
        .encoded_bytes = 4096, .pixels = 64, .memory_bytes = 1048576, .dimension = 8};
    CHECK(!drawing ||
          litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)drawing,
                                     strlen(drawing), limits, NULL, &image, NULL) == LITRYN_OK);
#endif
    litryn_native_publication_request q = {.document = document_request(&f),
                                           .syntax = f.syntax,
                                           .fonts = fonts,
                                           .hyphenation = TEST_HYPHENATION,
                                           .publication = 117,
                                           .projection = {4000000, 200000, 2000000, 1000, 64000000},
                                           .capture = litryn_native_capture_default_limits(),
                                           .scene = scene_limits(),
                                           .storage_bytes = 256 * 1024 * 1024,
                                           .resources = image ? &image : NULL,
                                           .resource_count = image != NULL};
    q.document.document.publishing = graph.result;
    litryn_native_publication *publication = NULL;
    litryn_native_publication_report report;
    CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication, &report) ==
          LITRYN_OK);
    litryn_library_bank_destroy(bank);
#if LITRYN_NATIVE_RASTER
    litryn_raster_image_destroy(image);
#endif
    litryn_text_svg_work work;
    CHECK(scene_pdf(litryn_native_publication_scene(publication), litryn_allocator_system(),
                    svg_limits(), pdf, &work) == LITRYN_OK);
    litryn_native_publication_destroy(publication);
    litryn_publishing_report_destroy(&graph);
    destroy(&f);
    return true;
}

/* The blend space (OUTPUT, Print colour): with a CMYK profile a page that blends is a
 * transparency group in DeviceCMYK, its paper no ink, and so is every isolated group the PDF
 * makes for a clip, an opacity or a blend, so K100 text there separates to the black plate
 * alone (the text takes the page's K100 and overprints); without one the same page blends in
 * DeviceRGB, as SVG does (composed_blend). */
static bool native_print_blend_space(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style:basic,cmyk-profile:\"press.icc\")\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\group(blend:multiply){\\rectangle(x:0.25in,y:0.25in,width:1in,height:1in,"
        "fill:(c:0%,m:0%,y:100%,k:0%))}\n"
        "  \\group(opacity:50%){\\rectangle(x:2in,y:0.25in,width:1in,height:1in,"
        "fill:(c:100%,m:0%,y:0%,k:0%))}\n"
        "  \\frame(a,x:0.25in,y:1.5in,width:3.5in,height:1in){Black}\n"
        "}\n";
    litryn_vector pdf;
    CHECK(profiled_pdf(fonts, source, NULL, &pdf));
    CHECK(scene_occurrences(&pdf, " /Group << /S /Transparency /CS /DeviceCMYK >>") == 1 &&
          scene_occurrences(&pdf, "/Group << /S /Transparency /I true /CS /DeviceCMYK >> ") == 2 &&
          !scene_occurrences(&pdf, "/DeviceRGB") && !scene_occurrences(&pdf, "1 1 1 rg") &&
          scene_occurrences(&pdf, "\n0 0 0 0 k 0 0 4 3 re f\n0 0 0 1 k\n") == 1 &&
          scene_occurrences(&pdf, "q\n/ov gs\nBT\n/F0 ") == 1);
    litryn_vector_destroy(&pdf);
    printf("PASS blend space: a CMYK profile's page and isolated groups blend in DeviceCMYK\n");
    return true;
}

/* PDF output's PNG samples, read back by core's inflater and PNG's predictors
 * (test_pdf_samples.h), equal the provider's decode of every PNG form fixture and example seed, two
 * uses writing one image XObject: an opaque, non-interlaced file's own IDAT stream (no soft mask,
 * a palette /Indexed), the others' decoded samples compressed, a soft mask only where some
 * pixel is not opaque. */
static bool native_png_pdf_samples(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    size_t direct = 0, masked = 0;
    for (size_t k = 0; k < sizeof(png_seeds) / sizeof(png_seeds[0]); ++k)
    {
        const png_seed *seed = &png_seeds[k];
        const char *source =
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\image(\"images/seed.png\",x:1in,y:1in,width:2in)\n"
            "  \\image(\"images/seed.png\",x:3in,y:4in,width:1in)\n"
            "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Samples}}\n";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
        CHECK(litryn_library_bank_supply_asset(bank, "images/seed.png", seed->bytes, seed->size) ==
              LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_library_bank_destroy(bank);
        const litryn_raster_limits limits = {.encoded_bytes = SIZE_MAX,
                                             .pixels = SIZE_MAX,
                                             .memory_bytes = SIZE_MAX,
                                             .dimension = UINT32_MAX};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), seed->bytes, seed->size, limits,
                                         NULL, &image, NULL) == LITRYN_OK);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .hyphenation = TEST_HYPHENATION,
            .publication = 113,
            .projection = {4000000, 200000, 2000000, 1000, 64000000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024,
            .resources = &image,
            .resource_count = 1};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
        const unsigned char *bytes = pdf.data;
        const unsigned char *dictionary = NULL;
        for (size_t at = 0; at + 16 <= pdf.length && !dictionary; ++at)
        {
            dictionary = !memcmp(bytes + at, "/Subtype /Image ", 16) ? bytes + at : NULL;
        }
        CHECK(dictionary);
        unsigned char *shown = NULL;
        uint32_t width = 0, height = 0;
        CHECK(pdf_samples_rgba(bytes, pdf.length, dictionary, &shown, &width, &height));
        const unsigned char *rgba = NULL;
        CHECK(litryn_raster_image_pixels(image, &rgba) == LITRYN_OK);
        const litryn_raster_view view = litryn_raster_image_view(image);
        CHECK(width == view.width && height == view.height);
        bool opaque = true;
        for (size_t i = 3; i < view.bytes; i += 4)
        {
            opaque = opaque && rgba[i] == 255;
        }
        if (memcmp(shown, rgba, view.bytes))
        {
            fprintf(stderr, "%s: PDF samples differ from the decode\n", seed->name);
            CHECK(false);
        }
        litryn_raster_image_pixels_release(image, false);
        free(shown);
        litryn_png_look look;
        CHECK(litryn_png_look_read(seed->bytes, seed->size, &look) == LITRYN_OK);
        direct += look.direct;
        masked += !opaque;
        /* One image however often placed; its soft mask only where a pixel is not opaque. */
        CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == (opaque ? 1u : 2u) &&
              scene_occurrences(&pdf, "/SMask ") == (opaque ? 0u : 1u) &&
              scene_occurrences(&pdf, " Do\n") == 2);
        CHECK(scene_occurrences(&pdf, "[/Indexed /DeviceRGB ") ==
              (look.direct && look.colour_type == 3 ? 1u : 0u));
        if (look.direct)
        {
            /* The file's own zlib stream: its first IDAT's bytes begin the image's stream. */
            const size_t first = look.data;
            const uint32_t idat = (uint32_t)seed->bytes[first] << 24 |
                                  (uint32_t)seed->bytes[first + 1] << 16 |
                                  (uint32_t)seed->bytes[first + 2] << 8 | seed->bytes[first + 3];
            const unsigned char *stream = NULL;
            for (const unsigned char *p = dictionary; p + 10 <= bytes + pdf.length && !stream; ++p)
            {
                stream = !memcmp(p, ">>\nstream\n", 10) ? p + 10 : NULL;
            }
            CHECK(stream && !memcmp(stream, seed->bytes + first + 8, idat < 16 ? idat : 16));
        }
        litryn_vector_destroy(&pdf);
        litryn_raster_image_destroy(image);
        litryn_native_publication_destroy(publication);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    CHECK(direct >= 8 && masked >= 8);
    printf("PASS PNG samples in PDF: %zu seeds read back equal to their decode, %zu passed "
           "through, %zu with a soft mask\n",
           sizeof(png_seeds) / sizeof(png_seeds[0]), direct, masked);
    return true;
#endif
}

/* A TIFF in PDF and SVG (PUBLISHING "Immutable image paint"): every fixture the TIFF profile
 * admits, placed twice, is one image whose samples, read back by core's inflater and PNG's
 * predictors, are the core decoder's at their own depth, in DeviceGray, DeviceRGB or DeviceCMYK
 * (or its profile's /ICCBased), its soft mask the alpha where a pixel is not opaque; the preview's
 * SVG embeds the owner's PNG, turned by its orientation, never the TIFF. */
typedef struct tiff_samples
{
    const litryn_tiff_header *h;
    unsigned char *colour, *alpha;
} tiff_samples;

static litryn_result tiff_samples_row(void *user, uint32_t y, const unsigned char *samples)
{
    tiff_samples *t = user;
    const size_t size = t->h->depth / 8, shown = t->h->colours + t->h->alpha;
    for (size_t x = 0; x < t->h->width; ++x)
    {
        const size_t at = (size_t)y * t->h->width + x;
        memcpy(t->colour + at * t->h->colours * size, samples + x * shown * size,
               t->h->colours * size);
        if (t->h->alpha)
        {
            memcpy(t->alpha + at * size, samples + (x * shown + t->h->colours) * size, size);
        }
    }
    return LITRYN_OK;
}

static bool native_tiff_output(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    size_t written = 0, masked = 0;
    for (size_t k = 0; k < sizeof(tiff_fixtures) / sizeof(tiff_fixtures[0]); ++k)
    {
        const tiff_fixture *seed = &tiff_fixtures[k];
        litryn_tiff_header h;
        if (litryn_tiff_header_read(seed->bytes, seed->size, &h) != LITRYN_OK)
        {
            continue;
        }
        const char *source =
            "\\style(basic, font-family:\"Tinos\",font-size:12pt, "
            "align:start)\n"
            "\\document(style: basic)\n"
            "\\page(p,width:6in,height:8in,bleed:0in){\n"
            "  \\image(\"images/seed.tif\",x:1in,y:1in,width:2in)\n"
            "  \\image(\"images/seed.tif\",x:3in,y:4in,width:1in)\n"
            "  \\frame(f,x:1in,y:6in,width:4in,height:1in,inset:0in,gutter:0in,columns:1)\n"
            "}\n"
            "\\story(s,through:[f]){\\block(composer:line){Samples}}\n";
        fixture f;
        CHECK(create(&f, source, 0));
        litryn_library_bank *bank = NULL;
        CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
        CHECK(litryn_library_bank_supply_asset(bank, "images/seed.tif", seed->bytes, seed->size) ==
              LITRYN_OK);
        litryn_publishing_report graph;
        CHECK(litryn_publishing_build_libraries(litryn_allocator_system(), f.source, source_id,
                                                f.authored, NULL, bank, &graph) == LITRYN_OK &&
              graph.result && graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_library_bank_destroy(bank);
        const litryn_raster_limits limits = {.encoded_bytes = SIZE_MAX,
                                             .pixels = SIZE_MAX,
                                             .memory_bytes = SIZE_MAX,
                                             .dimension = UINT32_MAX};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), seed->bytes, seed->size, limits,
                                         NULL, &image, NULL) == LITRYN_OK);
        const litryn_raster_view view = litryn_raster_image_view(image);
        litryn_native_publication_request q = {
            .document = document_request(&f),
            .syntax = f.syntax,
            .fonts = fonts,
            .hyphenation = TEST_HYPHENATION,
            .publication = 113,
            .projection = {4000000, 200000, 2000000, 1000, 64000000},
            .capture = litryn_native_capture_default_limits(),
            .scene = scene_limits(),
            .storage_bytes = 256 * 1024 * 1024,
            .resources = &image,
            .resource_count = 1};
        q.document.document.publishing = graph.result;
        litryn_native_publication *publication = NULL;
        litryn_native_publication_report report;
        CHECK(litryn_native_publication_create(litryn_allocator_system(), &q, &publication,
                                               &report) == LITRYN_OK);
        const litryn_native_scene *scene = litryn_native_publication_scene(publication);
        litryn_vector pdf;
        litryn_text_svg_work work;
        CHECK(scene_pdf(scene, litryn_allocator_system(), svg_limits(), &pdf, &work) == LITRYN_OK);
        const unsigned char *bytes = pdf.data;
        const unsigned char *dictionary =
            pdf_samples_find(bytes, bytes + pdf.length, "/Subtype /Image ");
        CHECK(dictionary);
        /* The core decoder's samples: colours, and alpha apart. */
        const size_t size = h.depth / 8, pixels = (size_t)h.width * h.height;
        tiff_samples t = {&h, malloc(pixels * h.colours * size), malloc(pixels * size)};
        size_t peak = 0;
        CHECK(t.colour && t.alpha &&
              litryn_tiff_decode(litryn_allocator_system(), seed->bytes, seed->size, &h, SIZE_MAX,
                                 tiff_samples_row, &t, &peak, NULL) == LITRYN_OK);
        unsigned char *rows = NULL;
        size_t row_bytes = 0;
        const unsigned char *end = NULL;
        CHECK(pdf_samples_rows(bytes, pdf.length, dictionary, &rows, &row_bytes, &end));
        CHECK(row_bytes == (size_t)h.width * h.colours * size &&
              !memcmp(rows, t.colour, pixels * h.colours * size));
        free(rows);
        static const char *const spaces[] = {"", "/ColorSpace /DeviceGray ", "",
                                             "/ColorSpace /DeviceRGB ", "/ColorSpace /DeviceCMYK "};
        char depth[40];
        snprintf(depth, sizeof(depth), "/BitsPerComponent %u ", h.depth);
        CHECK(pdf_samples_find(dictionary, end, depth) &&
              (view.image_colour.space == LITRYN_IMAGE_ICC
                   ? pdf_samples_find(dictionary, end, "/ColorSpace [/ICCBased ") != NULL
                   : pdf_samples_find(dictionary, end, spaces[h.colours]) != NULL));
        /* One image however often placed; its soft mask only where a pixel is not opaque. */
        CHECK(scene_occurrences(&pdf, "/Subtype /Image ") == (view.opaque ? 1u : 2u) &&
              scene_occurrences(&pdf, "/SMask ") == (view.opaque ? 0u : 1u) &&
              scene_occurrences(&pdf, " Do\n") == 2);
        if (!view.opaque)
        {
            const unsigned char *mask =
                pdf_samples_find(end, bytes + pdf.length, "/Subtype /Image ");
            CHECK(mask && pdf_samples_rows(bytes, pdf.length, mask, &rows, &row_bytes, &end));
            CHECK(row_bytes == (size_t)h.width * size && !memcmp(rows, t.alpha, pixels * size));
            free(rows);
            ++masked;
        }
        free(t.colour);
        free(t.alpha);
        /* The preview's SVG: the owner's PNG, by its digest once, never the TIFF's bytes. */
        litryn_vector svg;
        CHECK(scene_svg(scene, litryn_allocator_system(), svg_limits(), &svg, &work) == LITRYN_OK);
        /* The whole preview in base64, as the SVG carries it. */
        static const char alphabet[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const size_t prefix = sizeof("data:image/png;base64,") - 1;
        char *href = malloc(prefix + (view.preview_bytes + 2) / 3 * 4 + 1);
        CHECK(href);
        memcpy(href, "data:image/png;base64,", prefix);
        char *at = href + prefix;
        for (size_t i = 0; i < view.preview_bytes; i += 3)
        {
            const size_t left = view.preview_bytes - i;
            const unsigned v = (unsigned)view.preview[i] << 16 |
                               (left > 1 ? (unsigned)view.preview[i + 1] << 8 : 0) |
                               (left > 2 ? view.preview[i + 2] : 0);
            for (size_t c = 0; c < 4; ++c)
            {
                *at++ = c <= left ? alphabet[(v >> (18 - 6 * c)) & 63] : '=';
            }
        }
        *at = 0;
        CHECK(scene_occurrences(&svg, href) == 1 && scene_occurrences(&svg, "image/tiff") == 0 &&
              scene_occurrences(&svg, "image-orientation:none") == 1);
        free(href);
        litryn_vector_destroy(&svg);
        ++written;
        litryn_vector_destroy(&pdf);
        litryn_raster_image_destroy(image);
        litryn_native_publication_destroy(publication);
        litryn_publishing_report_destroy(&graph);
        destroy(&f);
    }
    CHECK(written >= 16 && masked >= 4);
    printf("PASS TIFF in PDF and SVG: %zu files' samples read back equal to their decode at their "
           "own depth, %zu with a soft mask, each previewed as its PNG\n",
           written, masked);
    return true;
#endif
}

/* A placed SVG's black (PUBLISHING "Immutable image paint"): with a CMYK profile, a fill or
 * stroke in exactly #000, an unset fill among them, prints as the page's K100; a near black, a
 * named black of another spelling's value and a gradient through black stay as they were. */
static bool native_svg_black(litryn_font_opentype *fonts)
{
#if !LITRYN_NATIVE_RASTER
    (void)fonts;
    return true;
#else
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1in\" height=\"1in\" viewBox=\"0 0 100 "
        "100\"><rect width=\"10\" height=\"10\"/><rect x=\"20\" width=\"10\" height=\"10\" "
        "fill=\"black\"/><path d=\"M0 50h100\" stroke=\"#000\" stroke-width=\"2\"/>"
        "<rect x=\"40\" width=\"10\" height=\"10\" fill=\"#010000\"/></svg>";
    for (unsigned profiled = 0; profiled < 2; ++profiled)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\style(basic,font-family:\"Tinos\",font-size:12pt,"
                 "align:start)\n"
                 "\\document(style:basic%s)\n"
                 "\\page(p,width:4in,height:3in,bleed:0in){\\image(\"art/mark.svg\",x:1in,"
                 "y:1in)\\frame(a,x:0.25in,y:2.2in,width:3in,height:0.5in){Black}}\n",
                 profiled ? ",cmyk-profile:\"press.icc\"" : "");
        litryn_vector pdf;
        CHECK(profiled_pdf(fonts, source, drawing, &pdf));
        /* Three black fills (the line's unset fill is SVG's black too) and one black stroke;
         * the near black is RGB in both. */
        const size_t fills = scene_occurrences(&pdf, "q\n0 0 0 1 k\n");
        const size_t strokes = scene_occurrences(&pdf, "q\n0 0 0 1 K\n");
        const size_t rgb = scene_occurrences(&pdf, "q\n0 0 0 rg\n");
        const size_t rgb_strokes = scene_occurrences(&pdf, "q\n0 0 0 RG\n");
        CHECK(fills == (profiled ? 3u : 0u) && strokes == (profiled ? 1u : 0u) &&
              rgb == (profiled ? 0u : 3u) && rgb_strokes == (profiled ? 0u : 1u) &&
              scene_occurrences(&pdf, "q\n.003921569 0 0 rg\n") == 1);
        litryn_vector_destroy(&pdf);
    }
    printf("PASS placed SVG black: exactly #000 prints as K100 with a CMYK profile\n");
    return true;
#endif
}

/* Gradients in print colour (LANGUAGE §5): each shading is in its stops' one space, its
 * functions' ends that space's components exactly: CMYK, a spot's tints, Lab and grey. */
static bool native_print_gradients(litryn_font_opentype *fonts)
{
    static const char source[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\let(brand:(spot:\"Rust\",fallback:(c:0%,m:60%,y:80%,k:20%)))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\rectangle(x:0in,y:0in,width:1in,height:1in,fill:\\linear-gradient([(c:80%,m:10%,"
        "y:0%,k:20%),white]))\n"
        "  \\rectangle(x:1in,y:0in,width:1in,height:1in,fill:\\linear-gradient([brand,"
        "\\tint(brand,amount:40%),paper]))\n"
        "  \\rectangle(x:2in,y:0in,width:1in,height:1in,fill:\\radial-gradient([(l:60,a:30,"
        "b:-40),black]))\n"
        "  \\rectangle(x:0in,y:1in,width:1in,height:1in,fill:\\linear-gradient([(gray:40%),"
        "(gray:10%)]))\n"
        "  \\frame(a,x:0.25in,y:2in,width:3.5in,height:0.75in){Black}\n"
        "}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    CHECK(scene_occurrences(&svg, "stop-color=\"#29b8cc\" data-ink=\"cmyk 0.8 0.1 0 0.2\"/>") ==
              1 &&
          scene_occurrences(&svg, "data-ink=\"spot 0 0.4\"/>") == 1 &&
          scene_occurrences(&svg, "stop-color=\"#ffffff\" data-ink=\"spot 0 0\"/>") == 1 &&
          scene_occurrences(&svg, "data-ink=\"lab 0 0 0\"/>") == 1 &&
          scene_occurrences(&svg, "data-ink=\"gray 0.1\"/>") == 1);
    litryn_vector_destroy(&svg);
    litryn_vector pdf;
    litryn_text_svg_work work;
    CHECK(scene_pdf(litryn_native_publication_scene(publication), litryn_allocator_system(),
                    svg_limits(), &pdf, &work) == LITRYN_OK);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 2 /ColorSpace /DeviceCMYK /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [.8 .1 0 .2 ] /C1 [0 0 0 0 ] /N 1 >>") == 1);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 2 /ColorSpace [/Separation /Rust /DeviceCMYK "
                                  "<< /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 "
                                  "[0 .6 .8 .2 ] /N 1 >>] /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [1 ] /C1 [.4 ] /N 1 >> ") == 1 &&
          scene_occurrences(&pdf, "/C0 [.4 ] /C1 [0 ] /N 1 >> ") == 1);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 3 /ColorSpace [/Lab << /WhitePoint [.9642 1 "
                                  ".8249] /Range [-128 127 -128 127] >>] /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [60 30 -40 ] /C1 [0 0 0 ] /N 1 >>") == 1);
    CHECK(scene_occurrences(&pdf, "<< /ShadingType 2 /ColorSpace /DeviceGray /Coords [") == 1 &&
          scene_occurrences(&pdf, "/C0 [.6 ] /C1 [.9 ] /N 1 >>") == 1);
    litryn_vector_destroy(&pdf);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    printf("PASS print colour gradients: CMYK, a spot's tints, Lab and grey shadings\n");
    return true;
}

static bool native_proof_paragraphs(litryn_font_opentype *fonts, const char *proof_path)
{
    static const char source[] =
        "\\let(sand:(r:222,g:203,b:164),rust:(r:180,g:80,b:40),ink:(r:30,g:60,b:90))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start,orphans:0,widows:0)\n"
        "\\document(style:basic)\n"
        "\\style(ruled,stroke:(top:(paint:rust,width:2pt)),inset:(top:0.125in))\n"
        "\\style(callout,fill:sand,stroke:(paint:ink,width:1pt,position:inside),corner:0.125in,"
        "inset:0.125in)\n"
        "\\style(side,fill:rust,box-width:1in,inset:0pt)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.25in,y:0.25in,width:1.75in,height:1in,inset:0in)\n"
        "  \\frame(b,x:2.25in,y:0.25in,width:1.5in,height:1in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a,b]){\\block(ruled){Ruled}\n"
        "\n"
        "\\block(callout){One\n"
        "\n"
        "Two\\newline()Three}\n"
        "\n"
        "\\block(side){Side}}\n";
    fixture f;
    litryn_vector svg;
    litryn_native_publication *publication = NULL;
    litryn_publishing *graph = NULL;
    CHECK(edges_page_svg(fonts, source, &svg, &publication, &graph, &f));
    const litryn_native_scene *scene = litryn_native_publication_scene(publication);
    /* Six records: the rule; the callout's first part, fill and stroke; its second; the side. */
    if (scene_occurrences(&svg, "data-graphic=") != 6)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 6);
    static const char *const records[] = {
        /* The rule: the box's top edge, 2pt, centred on it. */
        ("\" d=\"M 0.250000000 0.250000000 L 2.000000000 0.250000000\" fill=\"none\" "
         "stroke=\"#b45028\" stroke-width=\"0.027777778\""),
        /* The callout in frame a, open at its bottom: rounded above, square below. */
        "\" d=\"M 0.375000000 0.625000000 L 1.875000000 0.625000000 C ",
        "\" d=\"M 0.250000000 1.250000000 L 0.250000000 0.750000000 C ",
        /* In frame b, open at its top. */
        "\" d=\"M 2.250000000 0.250000000 L 3.750000000 0.250000000 L 3.750000000 0.500000000 C ",
        "\" d=\"M 3.750000000 0.250000000 L 3.750000000 0.500000000 C ",
        /* The side box: one inch from its column's left edge, its line's height. */
        ("\" d=\"M 2.250000000 0.625000000 L 3.250000000 0.625000000 L 3.250000000 0.875000000 "
         "L 2.250000000 0.875000000 Z\" fill=\"#b45028\"")};
    size_t previous = 0;
    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); ++i)
    {
        const size_t length = strlen(records[i]);
        size_t at = SIZE_MAX;
        for (size_t k = 0; k + length <= svg.length; ++k)
        {
            if (!memcmp((const char *)svg.data + k, records[i], length))
            {
                CHECK(at == SIZE_MAX);
                at = k;
            }
        }
        if (at == SIZE_MAX || (i && at <= previous))
            fprintf(stderr, "paragraph box record %zu: %s\n%.*s\n", i, records[i], (int)svg.length,
                    (const char *)svg.data);
        CHECK(at != SIZE_MAX && (!i || at > previous));
        previous = at;
    }
    /* Each part's stroke is clipped to that part, inside. */
    CHECK(scene_occurrences(&svg, "<clipPath ") == 2 && scene_occurrences(&svg, "clip-path=") == 2);
    /* Frame a's boxes paint before its text, frame b's after frame a's text. */
    const char *bytes = svg.data;
    const char *first_box = strstr(bytes, "data-graphic=");
    const char *glyphs = strstr(bytes, "data-draw=\"");
    const char *second = strstr(bytes, "\" d=\"M 2.250000000 0.250000000");
    CHECK(first_box && glyphs && second && first_box < glyphs && glyphs < second);
    litryn_vector_destroy(&svg);
    CHECK(scene_pdf_checks(scene, proof_path, "paragraphs", 1, 0, 0));
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* A box in a table's cell (LANGUAGE "Where blocks stand"): across the cell's content, inside
     * its insets, its own top inset below the cell's above its line; the row stands down to the
     * box's bottom inset and the cell's below it. */
    static const char celled[] =
        "\\let(sand:(r:222,g:203,b:164))\n"
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:start)\n"
        "\\document(style:basic)\n"
        "\\style(tint,fill:sand,inset:0.125in)\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\n"
        "  \\frame(a,x:0.25in,y:0.25in,width:2in,height:2in,inset:0in)\n"
        "}\n"
        "\\story(s,through:[a]){\\table(stroke:none,column-widths:[1in,1in],cell-inset:0.0625in){\n"
        "\\row{\\cell{\\block(tint){Boxed}} | B}\n"
        "}\n"
        "\n"
        "After}\n";
    CHECK(edges_page_svg(fonts, celled, &svg, &publication, &graph, &f));
    if (scene_occurrences(&svg, "data-graphic=") != 1 ||
        scene_occurrences(&svg, "\" d=\"M 0.312500000 0.312500000 L 1.187500000 0.312500000 L "
                                "1.187500000 0.812500000 L 0.312500000 0.812500000 Z\" "
                                "fill=\"#decba4\"") != 1)
        fprintf(stderr, "%.*s\n", (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 &&
          scene_occurrences(&svg, "\" d=\"M 0.312500000 0.312500000 L 1.187500000 0.312500000 L "
                                  "1.187500000 0.812500000 L 0.312500000 0.812500000 Z\" "
                                  "fill=\"#decba4\"") == 1);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);

    /* `box-width: text`: as far as the run's lines reach, widened by its left and right insets;
     * the lines of a centred paragraph sit in the middle, and so does its box. */
    static const char snug[] =
        "\\style(basic,font-family:\"Tinos\",font-size:12pt,leading:18pt,space-before:0pt,"
        "space-after:0pt,align:center)\n"
        "\\document(style:basic)\n"
        "\\style(snug,fill:black,box-width:text,inset:(top:0pt,right:3pt,bottom:0pt,left:2pt))\n"
        "\\page(p,width:4in,height:3in,bleed:0in){\\frame(a,x:0.5in,y:0.5in,width:3in,height:1in)}"
        "\n"
        "\\story(s,through:[a]){\\block(snug){Snug\\newline()Wider line}}\n";
    CHECK(edges_page_svg(fonts, snug, &svg, &publication, &graph, &f));
    scene = litryn_native_publication_scene(publication);
    const litryn_native_presentation *child = NULL;
    CHECK(litryn_native_scene_child(scene, 0, &child) == LITRYN_OK && child);
    litryn_text_display_view lines;
    CHECK(litryn_text_display_get(litryn_render_frame_display(child->frame), &lines) == LITRYN_OK &&
          lines.line_count == 2);
    litryn_layout_unit left = INT64_MAX, right = INT64_MIN;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(&lines, i);
        left = l.inline_origin < left ? l.inline_origin : left;
        right = l.inline_origin + l.logical_inline_advance > right
                    ? l.inline_origin + l.logical_inline_advance
                    : right;
    }
    /* 2pt and 3pt, each rounded once to the nearest unit as a length is. */
    const litryn_layout_unit two = (2 * LITRYN_LAYOUT_ONE_INCH + 36) / 72;
    const litryn_layout_unit three = (3 * LITRYN_LAYOUT_ONE_INCH + 36) / 72;
    char box[160];
    snprintf(box, sizeof(box), "%lld %lld %lld %lld", (long long)(left - two),
             (long long)(LITRYN_LAYOUT_ONE_INCH / 2), (long long)(right + three),
             (long long)(LITRYN_LAYOUT_ONE_INCH / 2 + LITRYN_LAYOUT_ONE_INCH / 2));
    if (!scene_occurrences(&svg, box))
        fprintf(stderr, "text-wide box %s:\n%.*s\n", box, (int)svg.length, (const char *)svg.data);
    CHECK(scene_occurrences(&svg, "data-graphic=") == 1 && scene_occurrences(&svg, box) == 1);
    CHECK(left > LITRYN_LAYOUT_ONE_INCH / 2 && right < LITRYN_LAYOUT_ONE_INCH * 7 / 2);
    litryn_vector_destroy(&svg);
    litryn_native_publication_destroy(publication);
    litryn_publishing_destroy(graph);
    destroy(&f);
    return true;
}

#endif
