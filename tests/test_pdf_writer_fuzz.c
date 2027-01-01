/* The PDF writer under structured inputs (OUTPUT "PDF file structure"): each input is a small
 * header choosing how the PDF is written, then a document's source, which the compile route
 * composes (litryn_publication_compile, as `litryn compile` does, in Tinos and with the
 * examples' resources a bank supplies) and the writer writes through its own interface
 * (litryn_native_scene_pdf_begin).
 *
 *   byte 0     bit 0 PDF/X-4, bit 1 uncompressed; bits 2 and 3 a bound: 0 none, 1 output bytes,
 *              2 storage, 3 one allocation failing
 *   bytes 1-2  the bound's share, big-endian, in 65536ths: output and storage that share of what
 *              the PDF takes (always short of it), the failing allocation that share of those the
 *              write makes
 *   the rest   the source
 *
 * Whatever does not compose is not written, and a scene with no pages is refused, as X-4 refuses
 * what it cannot take. A written PDF is held to: its file structure read on
 * its own (pdf_streams_structure: the cross-reference stream's every row, each object stream's
 * membership, generation 0); every page read by core's PDF reader (pdf.h, which reads object and
 * cross-reference streams as any producer's); the same bytes written again; and the same objects
 * as the PDF written with the other compression (pdf_streams_same). A bound makes the write
 * refuse, as a limit or as an allocation failure, leaving the output as it was and nothing
 * allocated.
 *
 * Each source also composes twice: as `litryn compile` does, its later passes taking the plans of
 * the earlier ones (litryn_story_store) and nothing made that only queries read
 * (LITRYN_PUBLICATION_QUERIES_NONE), and with every pass composed cold and its own indexes. The two
 * end alike and write the same bytes in every form of output. The replay below adds one source
 * under every failing allocation of those plans.
 *
 * Each composed scene with pages is also written as reflowable HTML and EPUB (OUTPUT "HTML and
 * EPUB", html_checks), and the HTML as one ZIP archive: the same bytes twice, and refused, holding
 * and leaving nothing, under a storage limit and one failing allocation at the header's share.
 *
 * Built with libFuzzer (LITRYN_PDF_WRITER_LIBFUZZER) it is the fuzz target; otherwise main replays
 * each file it is given as a seed under every header below, deterministically, for ctest. */
#include "library.h"
#include "litryn/authored.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "native_publication.h"
#include "native_scene.h"
#include "native_scene_html.h"
#include "native_scene_pdf_whole.h"
#include "pdf.h"
#include "pdf_streams.h"
#include "platform.h"
#include "preview_policy.h"
#include "publication_compile.h"
#include "raster_image.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A fixed X-4 time, 1 December 2025: equal inputs write equal bytes. */
#define FUZZ_TIME INT64_C(1764547200)

static litryn_font_opentype *fonts;
static litryn_library_bank *bank;
static litryn_raster_image *pictures[64];
static size_t images;

static bool read_whole(const char *path, unsigned char **out, size_t *length)
{
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        return false;
    }
    size_t capacity = 4096, used = 0;
    unsigned char *bytes = malloc(capacity);
    for (size_t n = 0; bytes && (n = fread(bytes + used, 1, capacity - used, f)) != 0;)
    {
        used += n;
        if (used == capacity)
        {
            unsigned char *grown = realloc(bytes, capacity *= 2);
            if (!grown)
            {
                free(bytes);
                bytes = NULL;
            }
            bytes = grown;
        }
    }
    const bool ok = bytes && !ferror(f);
    fclose(f);
    if (!ok)
    {
        free(bytes);
        return false;
    }
    *out = bytes;
    *length = used;
    return true;
}

/* Tinos, and every image and ICC profile of examples/resources as "resources/NAME": each file's
 * bytes in the bank, each picture decoded as `litryn compile` decodes it. */
static void setup(void)
{
    if (fonts)
    {
        return;
    }
    static const char *const faces[] = {"Regular", "Bold", "Italic", "BoldItalic"};
    char paths[4][1024];
    const char *named[4];
    for (size_t i = 0; i < 4; ++i)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/dependencies/fonts/tinos/Tinos-%s.ttf",
                 LITRYN_TEST_ROOT, faces[i]);
        named[i] = paths[i];
    }
    size_t failed = SIZE_MAX;
    CHECK(litryn_publication_fonts(litryn_allocator_system(), "Tinos", named, &failed, &fonts) ==
          LITRYN_OK);
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    litryn_vector entries = {0};
    CHECK(litryn_platform_list_directory(litryn_allocator_system(),
                                         LITRYN_TEST_ROOT "/examples/resources",
                                         &entries) == LITRYN_OK &&
          entries.length);
    for (size_t at = 0; at < entries.length; at += strlen((const char *)entries.data + at) + 1)
    {
        const char *const file = (const char *)entries.data + at;
        const char *const dot = strrchr(file, '.');
        static const char *const kinds[] = {".pdf", ".svg", ".png", ".jpg", ".tif", ".icc"};
        size_t kind = 0;
        while (dot && kind < sizeof(kinds) / sizeof(*kinds) && strcmp(dot, kinds[kind]))
        {
            ++kind;
        }
        if (!dot || kind == sizeof(kinds) / sizeof(*kinds))
        {
            continue;
        }
        char path[1024], name[512];
        snprintf(path, sizeof(path), "%s/examples/resources/%s", LITRYN_TEST_ROOT, file);
        snprintf(name, sizeof(name), "resources/%s", file);
        unsigned char *bytes = NULL;
        size_t length = 0;
        CHECK(read_whole(path, &bytes, &length));
        CHECK(litryn_library_bank_supply_asset(bank, name, bytes, length) == LITRYN_OK);
        if (strcmp(dot, ".icc") && images < sizeof(pictures) / sizeof(*pictures))
        {
            litryn_raster_refusal why = {.jpeg = LITRYN_JPEG_ADMITTED,
                                         .pdf = LITRYN_PDF_ADMITTED,
                                         .svg = LITRYN_SVG_ADMITTED,
                                         .png = LITRYN_PNG_ADMITTED,
                                         .tiff = LITRYN_TIFF_ADMITTED,
                                         .colour = LITRYN_IMAGE_COLOUR_ADMITTED};
            CHECK(litryn_raster_image_create(litryn_allocator_system(), bytes, length,
                                             litryn_publication_resource_limits(), NULL,
                                             &pictures[images], &why) == LITRYN_OK);
            size_t rows = 0;
            const uint32_t *outline = litryn_publication_outline(pictures[images], &rows);
            CHECK(!outline ||
                  litryn_library_bank_supply_outline(bank, name, outline, rows) == LITRYN_OK);
            ++images;
        }
        free(bytes);
    }
    litryn_vector_destroy(&entries);
}

typedef struct composed
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_publication_compiled compiled;
    litryn_publication_compile_report report;
    size_t pages; /* As preflight counts them. */
} composed;

static void composed_release(composed *c)
{
    litryn_publication_compiled_destroy(&c->compiled);
    litryn_publication_compile_report_release(&c->report);
    litryn_authored_result_destroy(c->authored);
    litryn_syntax_tree_destroy(c->syntax);
    litryn_token_stream_destroy(c->tokens);
    litryn_source_destroy(c->source);
}

/* The source composed as `litryn compile` composes it, its passes' plans in `plans`, or with NULL
 * every pass cold, its queries answered as `queries` says; false when it does not compose. */
static bool compose(const unsigned char *text, size_t length, litryn_story_store *plans,
                    litryn_publication_queries queries, composed *c)
{
    const litryn_allocator a = litryn_allocator_system();
    *c = (composed){0};
    if (litryn_source_create(a, (const char *)text, length, &c->source) != LITRYN_OK ||
        litryn_token_stream_create(a, &c->tokens) != LITRYN_OK ||
        litryn_syntax_tree_create(a, &c->syntax) != LITRYN_OK ||
        litryn_token_stream_lex(c->tokens, c->source, litryn_source_revision(c->source)) !=
            LITRYN_OK ||
        litryn_syntax_tree_parse(c->syntax, c->source, c->tokens,
                                 litryn_source_revision(c->source)) != LITRYN_OK ||
        litryn_authored_lower_full(a, c->source, c->syntax, (litryn_source_id){11103},
                                   &c->authored) != LITRYN_OK)
    {
        return false;
    }
    litryn_document_request policy = litryn_preview_policy(c->source, c->authored);
    policy.baseline.font_family = LITRYN_PUBLICATION_BASELINE_FAMILY;
    policy.baseline.font_family_length = strlen(LITRYN_PUBLICATION_BASELINE_FAMILY);
    const litryn_publication_compile_request q = {.document = policy,
                                                  .syntax = c->syntax,
                                                  .publication = 1,
                                                  .fonts = fonts,
                                                  .projection =
                                                      litryn_publication_projection_limits(),
                                                  .storage_bytes = LITRYN_PUBLICATION_STORAGE_BYTES,
                                                  .stories = plans,
                                                  .libraries = bank,
                                                  .resources = pictures,
                                                  .resource_count = images,
                                                  .queries = queries};
    if (litryn_publication_compile(a, &q, &c->compiled, &c->report) != LITRYN_OK ||
        !c->compiled.publication)
    {
        return false;
    }
    litryn_native_preflight checked;
    CHECK(litryn_native_scene_preflight(litryn_native_publication_scene(c->compiled.publication),
                                        c->source, c->authored, c->compiled.graph,
                                        &checked) == LITRYN_OK);
    c->pages = checked.pages;
    litryn_native_preflight_release(&checked);
    return true;
}

static litryn_text_svg_limits output_limits(bool uncompressed)
{
    return (litryn_text_svg_limits){.outlines = SIZE_MAX,
                                    .segments = LITRYN_TEXT_SVG_SEGMENTS_UNBOUNDED,
                                    .output_bytes = SIZE_MAX,
                                    .font_bytes = SIZE_MAX,
                                    .faces = SIZE_MAX,
                                    .storage_bytes = SIZE_MAX,
                                    .provider_work = INT64_MAX,
                                    .uncompressed = uncompressed};
}

static litryn_result write_pdf(const litryn_native_scene *scene, litryn_allocator a, bool x4,
                               litryn_text_svg_limits limits, litryn_vector *out,
                               litryn_text_svg_work *work)
{
    return scene_pdf_whole(scene, a, x4 ? &(const int64_t){FUZZ_TIME} : NULL, limits, out, work);
}

/* A written PDF's pages read in core's reader, its structure whole: each admitted, or refused
 * only for what a placed page would not show (annotations, optional content) or what the reader
 * does not place (a font left unembedded), never as malformed or past its bounds; and the page
 * after the last is no page. Each read parses the file again, so a long document reads its first
 * pages, its last and about 32 between. */
static void pages_read(const litryn_vector *pdf, size_t pages)
{
    const size_t step = pages > 64 ? pages / 32 : 1;
    for (size_t p = 1; p <= pages + 1;
         p = p < 16 || p >= pages ? p + 1 : (pages - p > step ? p + step : pages))
    {
        litryn_pdf_page page;
        litryn_pdf_refusal why = LITRYN_PDF_ADMITTED;
        const litryn_result r =
            litryn_pdf_page_read(litryn_allocator_system(), pdf->data, pdf->length, p,
                                 LITRYN_PDF_CROP, SIZE_MAX / 2, false, &page, &why);
        if (p > pages)
        {
            CHECK(r != LITRYN_OK && why == LITRYN_PDF_PAGE);
            return;
        }
        CHECK(r == LITRYN_OK || why == LITRYN_PDF_ANNOTATIONS ||
              why == LITRYN_PDF_OPTIONAL_CONTENT || why == LITRYN_PDF_FONT);
    }
}

/* One header's write of a composed scene (the header's bytes as the file's comment describes),
 * and its checks. Returns whether a PDF was written. */
static bool write_checks(const litryn_native_scene *scene, size_t pages,
                         const unsigned char header[3])
{
    const bool x4 = header[0] & 1, uncompressed = header[0] & 2;
    const unsigned bound = (header[0] >> 2) & 3;
    const uint64_t share = (uint64_t)header[1] << 8 | header[2];
    test_allocator_state *memory = calloc(1, sizeof(*memory));
    CHECK(memory);
    const litryn_allocator a = test_allocator_make(memory);
    litryn_vector pdf;
    litryn_text_svg_work work;
    const litryn_result r = write_pdf(scene, a, x4, output_limits(uncompressed), &pdf, &work);
    /* A scene with no pages is no PDF, and X-4 refuses what it cannot take (OUTPUT "PDF/X-4"):
     * each INVALID_ARGUMENT. */
    CHECK(pages ? r == LITRYN_OK || (x4 && r == LITRYN_ERROR_INVALID_ARGUMENT)
                : r == LITRYN_ERROR_INVALID_ARGUMENT);
    if (r != LITRYN_OK)
    {
        CHECK(!memory->live_count);
        free(memory);
        return false;
    }
    const size_t sites = memory->attempts, live = memory->live_count;
    pdf_streams_file file;
    CHECK(pdf_streams_structure(pdf.data, pdf.length, &file) && file.packed && file.streams);
    pages_read(&pdf, pages);
    litryn_vector again, other;
    litryn_text_svg_work ignored;
    CHECK(write_pdf(scene, litryn_allocator_system(), x4, output_limits(uncompressed), &again,
                    &ignored) == LITRYN_OK);
    CHECK(again.length == pdf.length && !memcmp(again.data, pdf.data, pdf.length));
    litryn_vector_destroy(&again);
    CHECK(write_pdf(scene, litryn_allocator_system(), x4, output_limits(!uncompressed), &other,
                    &ignored) == LITRYN_OK);
    CHECK(uncompressed ? pdf_streams_same(&other, &pdf) : pdf_streams_same(&pdf, &other));
    litryn_vector_destroy(&other);
    if (bound)
    {
        litryn_text_svg_limits limits = output_limits(uncompressed);
        if (bound == 1)
        {
            limits.output_bytes = (size_t)(pdf.length * share >> 16);
        }
        else if (bound == 2)
        {
            limits.storage_bytes = (size_t)(work.peak_bytes * share >> 16);
        }
        else
        {
            memory->fail_on_attempt = memory->attempts + 1 + (size_t)(sites * share >> 16);
        }
        litryn_vector kept = pdf;
        litryn_text_svg_work observed = {.glyphs = 937};
        const litryn_result refused = write_pdf(scene, a, x4, limits, &kept, &observed);
        CHECK(refused == (bound == 3 ? LITRYN_ERROR_OUT_OF_MEMORY : LITRYN_ERROR_LIMIT));
        CHECK(kept.data == pdf.data && kept.length == pdf.length && observed.glyphs == 937 &&
              memory->live_count == live && !memory->metadata_error);
        memory->fail_on_attempt = 0;
    }
    litryn_vector_destroy(&pdf);
    CHECK(!memory->live_count);
    free(memory);
    return true;
}

/* A composed scene's reflowable output, its pages added at most `step` at a time; nothing in `out`
 * after a failure. */
static litryn_result scene_html(const composed *c, litryn_allocator a, size_t limit, size_t step,
                                litryn_native_html *out)
{
    *out = (litryn_native_html){0};
    const litryn_native_scene *scene = litryn_native_publication_scene(c->compiled.publication);
    litryn_native_html_writer *html = NULL;
    litryn_result r =
        litryn_native_html_begin(scene, c->compiled.graph, c->authored, a, "seed", limit, &html);
    for (size_t at = 0; r == LITRYN_OK && at < c->pages;)
    {
        const size_t count = c->pages - at < step ? c->pages - at : step;
        r = litryn_native_html_add(html, scene, count);
        at += count;
    }
    r = r == LITRYN_OK ? litryn_native_html_end(html, out) : r;
    litryn_native_html_destroy(html);
    return r;
}

/* The same files, path for path and byte for byte. */
static bool same_html(const litryn_native_html *x, const litryn_native_html *y)
{
    CHECK(x->files.length == y->files.length && x->bytes == y->bytes);
    const litryn_native_html_file *a = x->files.data, *b = y->files.data;
    for (size_t i = 0; i < x->files.length; ++i)
    {
        CHECK(!strcmp(a[i].path, b[i].path) && a[i].bytes.length == b[i].bytes.length &&
              !memcmp(a[i].bytes.data, b[i].bytes.data, a[i].bytes.length));
    }
    return true;
}

/* The reflowable output of a composed scene (OUTPUT "HTML and EPUB"): the same HTML, EPUB and
 * HTML archive twice, its pages at once and a few at a time; under a storage limit short of it,
 * LIMIT; under one allocation failing at `share` (65536ths) of those it makes, OUT_OF_MEMORY; each
 * refusal holding nothing and leaving nothing allocated. A scene with no pages, which no output
 * takes, is not written. */
static bool html_checks(const composed *c, uint64_t share)
{
    if (!c->pages)
    {
        return true;
    }
    test_allocator_state *memory = calloc(1, sizeof(*memory));
    CHECK(memory);
    const litryn_allocator a = test_allocator_make(memory);
    litryn_native_html html, again;
    CHECK(scene_html(c, a, SIZE_MAX, SIZE_MAX, &html) == LITRYN_OK);
    const size_t sites = memory->attempts;
    CHECK(html.files.length >= 2 && html.bytes);
    CHECK(scene_html(c, litryn_allocator_system(), SIZE_MAX, 1 + (size_t)(c->pages * share >> 17),
                     &again) == LITRYN_OK);
    CHECK(same_html(&html, &again));
    litryn_vector epub, other;
    CHECK(litryn_vector_init(&epub, a, 1, 1) == LITRYN_OK &&
          litryn_vector_init(&other, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_native_html_epub(&html, FUZZ_TIME, SIZE_MAX, &epub) == LITRYN_OK &&
          litryn_native_html_epub(&again, FUZZ_TIME, SIZE_MAX, &other) == LITRYN_OK);
    CHECK(epub.length == other.length && !memcmp(epub.data, other.data, epub.length));
    /* An EPUB past its limit is refused, its output as it was. */
    const size_t was = other.length;
    CHECK(litryn_native_html_epub(&again, FUZZ_TIME, was - 1, &other) == LITRYN_ERROR_LIMIT &&
          other.length == was);
    /* The HTML as one stored ZIP archive: the document first, as index.html, then the same bytes
     * again, and refused past its limit. */
    litryn_vector zip, zip_again;
    CHECK(litryn_vector_init(&zip, a, 1, 1) == LITRYN_OK &&
          litryn_vector_init(&zip_again, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    CHECK(litryn_native_html_zip(&html, SIZE_MAX, &zip) == LITRYN_OK &&
          litryn_native_html_zip(&again, SIZE_MAX, &zip_again) == LITRYN_OK);
    const unsigned char *local = zip.data;
    CHECK(zip.length > 40 && !memcmp(local, "PK\3\4", 4) && local[26] == 10 && !local[27] &&
          !memcmp(local + 30, "index.html", 10));
    CHECK(zip.length == zip_again.length && !memcmp(zip.data, zip_again.data, zip.length));
    const size_t zipped = zip_again.length;
    CHECK(litryn_native_html_zip(&again, zipped - 1, &zip_again) == LITRYN_ERROR_LIMIT &&
          zip_again.length == zipped);
    litryn_vector_destroy(&zip_again);
    litryn_vector_destroy(&zip);
    litryn_vector_destroy(&other);
    litryn_vector_destroy(&epub);
    litryn_native_html_release(&again);
    const size_t live = memory->live_count;
    litryn_native_html refused = {.bytes = 937};
    CHECK(scene_html(c, a, (size_t)(html.bytes * share >> 16), SIZE_MAX, &refused) ==
          LITRYN_ERROR_LIMIT);
    CHECK(!refused.files.data && !refused.bytes && memory->live_count == live);
    memory->fail_on_attempt = memory->attempts + 1 + (size_t)(sites * share >> 16);
    refused.bytes = 937;
    CHECK(scene_html(c, a, SIZE_MAX, SIZE_MAX, &refused) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(!refused.files.data && !refused.bytes && memory->live_count == live &&
          !memory->metadata_error);
    memory->fail_on_attempt = 0;
    litryn_native_html_release(&html);
    CHECK(!memory->live_count);
    free(memory);
    return true;
}

/* What only queries read of a composed scene, by how much of it was made: its inspection's regions
 * with their contributors, components and edit targets, the outlines measured for the regions, and
 * the cells of its editing index. */
enum
{
    QUERIED = 6
};

static bool queried(const composed *c, size_t made[QUERIED])
{
    const litryn_native_scene *scene = litryn_native_publication_scene(c->compiled.publication);
    litryn_native_scene_view view;
    litryn_inspection_view shown;
    litryn_inspection_work work;
    CHECK(litryn_native_scene_get(scene, &view) == LITRYN_OK &&
          litryn_native_inspection_get(view.inspection, &shown, &work) == LITRYN_OK);
    litryn_native_edit_view index = {0};
    CHECK(!view.interaction || litryn_native_edit_get(view.interaction, &index) == LITRYN_OK);
    const size_t all[QUERIED] = {shown.region_count,
                                 shown.contributor_count,
                                 shown.component_count,
                                 shown.edit_target_count,
                                 c->report.produced.total.bounds.calls,
                                 index.count};
    memcpy(made, all, sizeof(all));
    if (!view.interaction)
    {
        litryn_native_scene_ref ref;
        CHECK(litryn_native_scene_stop(scene, view.identity, 0, &ref) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              litryn_native_scene_target(scene, view.identity, 0, &ref) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              litryn_native_scene_component(scene, view.identity, 0, &ref) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return true;
}

/* The forms `litryn compile` writes; the pages' SVG come last, one form a page. */
enum
{
    FORM_PDF,
    FORM_X4,
    FORM_FACTS,
    FORM_HTML,
    FORM_EPUB,
    FORM_SVG
};

static litryn_result write_form(const composed *c, size_t form, litryn_vector *out)
{
    const litryn_allocator a = litryn_allocator_system();
    const litryn_native_scene *scene = litryn_native_publication_scene(c->compiled.publication);
    litryn_text_svg_work work;
    if (form == FORM_PDF || form == FORM_X4)
    {
        return write_pdf(scene, a, form == FORM_X4, output_limits(true), out, &work);
    }
    if (form == FORM_FACTS)
    {
        return litryn_native_scene_facts(scene, c->source, c->authored, c->compiled.graph, a,
                                         SIZE_MAX, out);
    }
    if (form >= FORM_SVG)
    {
        return litryn_native_scene_svg_page(scene, a, form - FORM_SVG, output_limits(false), out,
                                            &work);
    }
    litryn_native_html html;
    litryn_result r = scene_html(c, a, SIZE_MAX, SIZE_MAX, &html);
    if (r == LITRYN_OK)
    {
        CHECK(litryn_vector_init(out, a, 1, 1) == LITRYN_OK);
        r = form == FORM_HTML ? litryn_native_html_zip(&html, SIZE_MAX, out)
                              : litryn_native_html_epub(&html, FUZZ_TIME, SIZE_MAX, out);
        litryn_native_html_release(&html);
    }
    return r;
}

/* Two composed scenes with pages, written in every form, the pages of a long one's SVG 16 spread
 * over it: the same bytes, or refused alike. */
static bool forms_same(const composed *x, const composed *y)
{
    const size_t step = x->pages > 16 ? x->pages / 16 : 1;
    for (size_t form = 0; form < FORM_SVG + x->pages; form += form < FORM_SVG ? 1 : step)
    {
        litryn_vector a = {0}, b = {0};
        const litryn_result r = write_form(x, form, &a);
        CHECK(write_form(y, form, &b) == r && (r == LITRYN_OK || form == FORM_X4));
        CHECK(a.length == b.length && (!a.length || !memcmp(a.data, b.data, a.length)));
        litryn_vector_destroy(&a);
        litryn_vector_destroy(&b);
    }
    return true;
}

/* The source composed as `litryn compile` does, as *c, and again cold and with its own indexes: one
 * outcome, one set of warnings and one output in every form, so none reads what only queries do,
 * which the first has none of. Adds the plans the passes took to *taken and what the second made
 * for queries to asked[]. */
static bool compose_checks(const unsigned char *text, size_t length, composed *c, size_t *taken,
                           size_t asked[QUERIED])
{
    litryn_story_store *plans = NULL;
    CHECK(litryn_story_store_create(litryn_allocator_system(), 0, &plans) == LITRYN_OK);
    const bool composes = compose(text, length, plans, LITRYN_PUBLICATION_QUERIES_NONE, c);
    litryn_story_store_destroy(plans);
    composed cold;
    CHECK(compose(text, length, NULL, LITRYN_PUBLICATION_QUERIES_HERE, &cold) == composes);
    CHECK(cold.report.stage == c->report.stage && cold.report.graph == c->report.graph &&
          cold.report.hint == c->report.hint && cold.report.origin.start == c->report.origin.start);
    CHECK(!cold.report.produced.total.layout.reuse_hits);
    *taken += c->report.produced.total.layout.reuse_hits;
    if (composes)
    {
        litryn_publishing_view with, without;
        CHECK(litryn_publishing_get(c->compiled.graph, &with) == LITRYN_OK &&
              litryn_publishing_get(cold.compiled.graph, &without) == LITRYN_OK);
        CHECK(c->pages == cold.pages && with.warning_count == without.warning_count);
        size_t none[QUERIED], all[QUERIED];
        CHECK(queried(c, none) && queried(&cold, all));
        for (size_t i = 0; i < QUERIED; ++i)
        {
            CHECK(!none[i]);
            asked[i] += all[i];
        }
        CHECK(!c->pages || forms_same(c, &cold));
    }
    composed_release(&cold);
    return composes;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    setup();
    composed c;
    size_t taken = 0, asked[QUERIED] = {0};
    if (size >= 3 && compose_checks(data + 3, size - 3, &c, &taken, asked))
    {
        write_checks(litryn_native_publication_scene(c.compiled.publication), c.pages, data);
        html_checks(&c, (uint64_t)data[1] << 8 | data[2]);
    }
    if (size >= 3)
    {
        composed_release(&c);
    }
    return 0;
}

#ifndef LITRYN_PDF_WRITER_LIBFUZZER
/* Two texts over several pages, composed with each allocation of the plans' own failing in turn:
 * it composes or it does not, and nothing of the plans stays allocated. At the sanitizer size
 * every seventh fails. */
static void plans_allocations(void)
{
    char text[8192] = "\\paginate(a, width: 160pt, height: 120pt, margin: 12pt){";
    for (size_t k = 0; k < 2; ++k)
    {
        for (size_t i = 0; i < 12; ++i)
        {
            strcat(text, "A paragraph of some words that is set over more than one line here.\n\n");
        }
        strcat(text, k ? "}" : "}\n\\paginate(b, width: 160pt, height: 120pt, margin: 12pt){");
    }
    size_t attempts = 0, failed = 0, refused = 0;
    const size_t step = test_size_reduced() ? 7 : 1;
    for (size_t fail = 0; !fail || fail <= attempts; fail += step)
    {
        test_allocator_state *memory = calloc(1, sizeof(*memory));
        CHECK(memory);
        memory->fail_on_attempt = fail;
        litryn_story_store *plans = NULL;
        (void)litryn_story_store_create(test_allocator_make(memory), 0, &plans);
        composed c;
        const bool composes = compose((const unsigned char *)text, strlen(text), plans,
                                      LITRYN_PUBLICATION_QUERIES_NONE, &c);
        if (!fail)
        {
            CHECK(composes && c.pages > 2 && c.report.produced.total.layout.reuse_hits);
            attempts = memory->attempts;
        }
        failed += fail != 0;
        refused += !composes;
        composed_release(&c);
        litryn_story_store_destroy(plans);
        CHECK(!memory->live_count && !memory->metadata_error);
        free(memory);
    }
    CHECK(refused);
    printf("compile plans: %zu allocations made, %zu failed in turn, %zu refused\n", attempts,
           failed, refused);
}

/* Each seed, composed once, under every header: ordinary and X-4, compressed and not, unbounded
 * and under each bound at a quarter and at three quarters (at a quarter only at the sanitizer
 * size, test_size_reduced, which reaches the same lines). With --corpus DIRECTORY first, each
 * seed's inputs are written there instead (NAME-HEADER, the header's bytes in hex), the fuzz
 * target's starting corpus. A seed that does not compose here (a font or library this test does
 * not supply) is skipped and named. */
int main(int argc, char **argv)
{
    const char *corpus = argc > 2 && !strcmp(argv[1], "--corpus") ? argv[2] : NULL;
    const bool reduced = test_size_reduced() && !corpus;
    setup();
    size_t seeds = 0, writes = 0, x4 = 0, skipped = 0, taken = 0, htmls = 0, asked[QUERIED] = {0};
    plans_allocations();
    for (int i = corpus ? 3 : 1; i < argc; ++i)
    {
        unsigned char *text = NULL;
        size_t length = 0;
        CHECK(read_whole(argv[i], &text, &length));
        composed c;
        const bool composes = compose_checks(text, length, &c, &taken, asked);
        skipped += !composes;
        seeds += composes;
        for (unsigned quarter = 1; composes && !corpus && quarter < (reduced ? 2u : 4u);
             quarter += 2)
        {
            CHECK(html_checks(&c, quarter * 0x4000u));
            htmls += c.pages != 0;
        }
        for (unsigned header = 0; composes && header < 16; ++header)
        {
            for (unsigned quarter = 1; quarter < (header >> 2 && !reduced ? 4u : 2u); quarter += 2)
            {
                const unsigned char head[3] = {(unsigned char)header,
                                               (unsigned char)(quarter * 0x40), 0};
                if (!corpus)
                {
                    const bool wrote = write_checks(
                        litryn_native_publication_scene(c.compiled.publication), c.pages, head);
                    writes += wrote;
                    x4 += wrote && (header & 1);
                    continue;
                }
                const char *const base = strrchr(argv[i], '/');
                char path[1024];
                snprintf(path, sizeof(path), "%s/%s-%02x%02x00", corpus, base ? base + 1 : argv[i],
                         head[0], head[1]);
                FILE *f = fopen(path, "wb");
                CHECK(f && fwrite(head, 1, 3, f) == 3 && fwrite(text, 1, length, f) == length &&
                      !fclose(f));
            }
        }
        if (!composes)
        {
            printf("SKIP %s: does not compose with this test's fonts and resources\n", argv[i]);
        }
        composed_release(&c);
        free(text);
    }
    printf("PASS the PDF writer: %zu seeds composed (%zu skipped), %zu PDFs written (%zu of them "
           "PDF/X-4) and held to their structure, pages, determinism, compression and bounds; "
           "%zu plans taken from an earlier pass, and the same output in every form with none and "
           "with indexes for queries; %zu HTML and EPUB writes held to determinism and bounds\n",
           seeds, skipped, writes, x4, taken, htmls);
    CHECK(corpus || taken);
    for (size_t i = 0; i < QUERIED; ++i)
    {
        CHECK(corpus || asked[i]);
    }
    for (size_t i = 0; i < images; ++i)
    {
        litryn_raster_image_destroy(pictures[i]);
    }
    litryn_library_bank_destroy(bank);
    litryn_font_opentype_destroy(fonts);
    return seeds && (corpus || x4) ? EXIT_SUCCESS : EXIT_FAILURE;
}
#endif
