/* The visual composition model of PUBLISHING: admission and located refusals, placement, matrices,
 * local overrides and the checked tree actions. Every expectation here is worked out by hand from
 * the contract, never captured from the implementation. Paint streams and output files are the
 * subject of test_composition_output.c. */
#include "command_names.h"
#include "graph_problems.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "page_geometry.h"
#include "path_segments.h"
#include "png_fixture.h"
#include "publishing.h"
#include "test.h"
#include "value_matrix.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A graphic's rare parts, read through its view (litryn_publishing_graphic_parts). */
#define GRAPHIC_PARTS(view, g) litryn_publishing_graphic_parts(&(view), (g))

#define ID ((litryn_source_id){91})
#define INCH INT64_C(4294967296)
#define PAGE "\\page(p,width:8in,height:9in)"
#define COLOR "fill:(r:1,g:2,b:3)"
#define RECT "\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ")"
#define TEXT_FRAME(id) "\\frame(" id ",x:1in,y:1in,width:2in,height:2in)"

typedef struct doc
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_publishing_report report;
    litryn_publishing_view view;
    litryn_u64 revision;
} doc;

static void doc_close(doc *d)
{
    litryn_publishing_report_destroy(&d->report);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    litryn_source_destroy(d->source);
    *d = (doc){0};
}

/* A PDF of one or two pages, each page dictionary given whole, with `trailer` added. */
static void supply_pdf(litryn_library_bank *bank, const char *path, const char *first,
                       const char *second, const char *trailer)
{
    char objects[6][256];
    snprintf(objects[0], sizeof(objects[0]), "<< /Type /Catalog /Pages 2 0 R >>");
    snprintf(objects[1], sizeof(objects[1]), "<< /Type /Pages /Kids [3 0 R%s] /Count %d >>",
             second ? " 4 0 R" : "", second ? 2 : 1);
    snprintf(objects[2], sizeof(objects[2]), "%s", first);
    snprintf(objects[3], sizeof(objects[3]), "%s", second ? second : "null");
    snprintf(objects[4], sizeof(objects[4]), "<< /Type /OCG /Name (L) >>");
    snprintf(objects[5], sizeof(objects[5]),
             "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    static char file[4096];
    size_t offsets[7] = {0};
    int n = snprintf(file, sizeof(file), "%%PDF-1.4\n");
    for (size_t k = 0; k < 6; ++k)
    {
        offsets[k + 1] = (size_t)n;
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%zu 0 obj\n%s\nendobj\n", k + 1,
                      objects[k]);
    }
    const int xref = n;
    n += snprintf(file + n, sizeof(file) - (size_t)n, "xref\n0 7\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 6; ++k)
    {
        n += snprintf(file + n, sizeof(file) - (size_t)n, "%010zu 00000 n \n", offsets[k]);
    }
    n += snprintf(file + n, sizeof(file) - (size_t)n,
                  "trailer\n<< /Size 7 /Root 1 0 R %s >>\nstartxref\n%d\n%%%%EOF\n", trailer, xref);
    CHECK(n > 0 && (size_t)n < sizeof(file));
    CHECK(litryn_library_bank_supply_asset(bank, path, file, (size_t)n) == LITRYN_OK);
}

#define PDF_PAGE(rest) "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 144 72] " rest " >>"

/* An Exif APP1 (big-endian TIFF): an orientation when not zero, X and Y resolution as whole
 * rationals and a ResolutionUnit; its length. */
static size_t exif_resolution(unsigned char *p, unsigned orientation, uint32_t x, uint32_t y,
                              unsigned unit)
{
    unsigned char *t = p + 10;
    memcpy(p, "\xFF\xE1\0\0Exif\0\0MM\0\x2a\0\0\0\x08", 18);
    const unsigned count = 3u + (orientation != 0);
    size_t n = 8;
    t[n++] = 0;
    t[n++] = (unsigned char)count;
    const size_t data = 8 + 2 + 12 * (size_t)count + 4;

    const struct
    {
        unsigned tag, type;
        uint32_t value;
    } entries[4] = {{0x0112, 3, orientation},
                    {0x011A, 5, (uint32_t)data},
                    {0x011B, 5, (uint32_t)data + 8},
                    {0x0128, 3, unit}};

    for (size_t k = orientation ? 0 : 1; k < 4; ++k)
    {
        const unsigned char entry[12] = {
            (unsigned char)(entries[k].tag >> 8),
            (unsigned char)entries[k].tag,
            0,
            (unsigned char)entries[k].type,
            0,
            0,
            0,
            1,
            entries[k].type == 3 ? (unsigned char)(entries[k].value >> 8)
                                 : (unsigned char)(entries[k].value >> 24),
            entries[k].type == 3 ? (unsigned char)entries[k].value
                                 : (unsigned char)(entries[k].value >> 16),
            entries[k].type == 3 ? 0 : (unsigned char)(entries[k].value >> 8),
            entries[k].type == 3 ? 0 : (unsigned char)entries[k].value};
        memcpy(t + n, entry, 12);
        n += 12;
    }
    memset(t + n, 0, 4);
    n += 4;
    const uint32_t rationals[4] = {x, 1, y, 1};
    for (size_t k = 0; k < 4; ++k)
    {
        t[n++] = (unsigned char)(rationals[k] >> 24);
        t[n++] = (unsigned char)(rationals[k] >> 16);
        t[n++] = (unsigned char)(rationals[k] >> 8);
        t[n++] = (unsigned char)rationals[k];
    }
    const size_t length = 10 + n;
    p[2] = (unsigned char)((length - 2) >> 8);
    p[3] = (unsigned char)(length - 2);
    return length;
}

/* An XMP APP1 holding `text`; its length. */
static size_t xmp_segment(unsigned char *p, const char *text)
{
    static const char name[] = "http://ns.adobe.com/xap/1.0/";
    const size_t length = 4 + sizeof(name) + strlen(text);
    p[0] = 0xFF;
    p[1] = 0xE1;
    p[2] = (unsigned char)((length - 2) >> 8);
    p[3] = (unsigned char)(length - 2);
    memcpy(p + 4, name, sizeof(name));
    memcpy(p + 4 + sizeof(name), text, strlen(text));
    return length;
}

static void supply_pictures(litryn_library_bank *bank)
{
    unsigned char bytes[PNG_FIXTURE_BYTES];
    size_t length = png_fixture(1000, 500, 0, 0, 2, bytes);
    CHECK(litryn_library_bank_supply_asset(bank, "r.png", bytes, length) == LITRYN_OK);
    length = png_fixture(8, 6, 0, 0, 2, bytes);
    CHECK(litryn_library_bank_supply_asset(bank, "s.png", bytes, length) == LITRYN_OK);
    /* An RGB PNG (colour type 2): opaque, as a shadow reads it; with a tRNS chunk, not. */
    length = png_fixture(8, 6, 0, 0, 2, bytes);
    bytes[8 + 8 + 9] = 2;
    CHECK(litryn_library_bank_supply_asset(bank, "op.png", bytes, length) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "t.png", "x", 1) == LITRYN_OK); /* No PNG. */
    /* JPEG headers (SOI, an optional segment, an 8 by 6 frame, a scan's header): one read, one
     * arithmetic-coded, one with an ICC profile cut short, one EXIF-rotated, and a JPEG named .png.
     */
    static const unsigned char frame[] = {0xFF, 0xC0, 0,    11, 8, 0, 6, 0, 8, 1,  1, 0x11,
                                          0,    0xFF, 0xDA, 0,  8, 1, 1, 0, 0, 63, 0};
    static const unsigned char icc[] = {0xFF, 0xE2, 0,   16,  'I', 'C', 'C', '_', 'P',
                                        'R',  'O',  'F', 'I', 'L', 'E', 0,   1,   1};
    static const unsigned char exif[] = {0xFF, 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0,    'M', 'M',
                                         0,    42,   0, 0,  0,   8,   0,   1,   1, 0x12, 0,   3,
                                         0,    0,    0, 1,  0,   6,   0,   0,   0, 0,    0,   0};

    const struct
    {
        const char *path;
        const unsigned char *segment;
        size_t length;
        bool arithmetic;
    } jpegs[] = {{"j.jpg", NULL, 0, false},
                 {"k.jpeg", NULL, 0, true},
                 {"l.jpg", icc, sizeof(icc), false},
                 {"m.jpg", exif, sizeof(exif), false},
                 {"n.png", NULL, 0, false}};

    /* Resolution (PUBLISHING "Immutable image paint"): a JFIF density with a unit wins over
     * EXIF; with none, EXIF's in inches or centimetres; with neither, XMP's attributes or
     * elements; EXIF's axes swap with a quarter turn. */
    unsigned char jfif_inch[18] = {0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F',
                                   0,    1,    1, 1,  0,   100, 0,   100};
    unsigned char jfif_none[18] = {0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1};
    unsigned char exif300[96], exif_96_48[96], exif_cm[96], exif_turned[96];
    const size_t exif300_length = exif_resolution(exif300, 0, 300, 300, 2);
    const size_t exif_96_48_length = exif_resolution(exif_96_48, 0, 96, 48, 2);
    const size_t exif_cm_length = exif_resolution(exif_cm, 0, 50, 50, 3);
    const size_t exif_turned_length = exif_resolution(exif_turned, 6, 96, 48, 2);
    unsigned char xmp_attributes[200], xmp_elements[260];
    const size_t xmp_attributes_length = xmp_segment(
        xmp_attributes, "<x:xmpmeta><rdf:Description tiff:XResolution=\"300/1\" "
                        "tiff:YResolution=\"300/1\" tiff:ResolutionUnit=\"2\"/></x:xmpmeta>");
    const size_t xmp_elements_length = xmp_segment(
        xmp_elements, "<x:xmpmeta><rdf:Description><tiff:XResolution>24/1</tiff:XResolution>"
                      "<tiff:YResolution>12/1</tiff:YResolution><tiff:ResolutionUnit>2"
                      "</tiff:ResolutionUnit></rdf:Description></x:xmpmeta>");

    const struct
    {
        const char *path;
        const unsigned char *first, *second;
        size_t first_length, second_length;
    } resolved[] = {
        {"r1.jpg", jfif_inch, exif300, 18, exif300_length},
        {"r2.jpg", jfif_none, exif_96_48, 18, exif_96_48_length},
        {"r3.jpg", exif_cm, NULL, exif_cm_length, 0},
        {"r4.jpg", xmp_attributes, NULL, xmp_attributes_length, 0},
        {"r5.jpg", jfif_none, xmp_elements, 18, xmp_elements_length},
        {"r6.jpg", exif_turned, NULL, exif_turned_length, 0},
    };

    for (size_t i = 0; i < sizeof(resolved) / sizeof(resolved[0]); ++i)
    {
        unsigned char jpeg[512] = {0xFF, 0xD8};
        size_t n = 2;
        memcpy(jpeg + n, resolved[i].first, resolved[i].first_length);
        n += resolved[i].first_length;
        if (resolved[i].second)
        {
            memcpy(jpeg + n, resolved[i].second, resolved[i].second_length);
            n += resolved[i].second_length;
        }
        memcpy(jpeg + n, frame, sizeof(frame));
        n += sizeof(frame);
        CHECK(litryn_library_bank_supply_asset(bank, resolved[i].path, jpeg, n) == LITRYN_OK);
    }
    for (size_t i = 0; i < sizeof(jpegs) / sizeof(jpegs[0]); ++i)
    {
        unsigned char jpeg[128] = {0xFF, 0xD8};
        size_t n = 2;
        if (jpegs[i].segment)
        {
            memcpy(jpeg + n, jpegs[i].segment, jpegs[i].length);
            n += jpegs[i].length;
        }
        memcpy(jpeg + n, frame, sizeof(frame));
        if (jpegs[i].arithmetic)
        {
            jpeg[n + 1] = 0xC9;
        }
        n += sizeof(frame);
        CHECK(litryn_library_bank_supply_asset(bank, jpegs[i].path, jpeg, n) == LITRYN_OK);
    }
    /* PDFs: two pages (2in by 1in; then a 3in by 1in media box cropped to 1.5in by 1in), and
     * pages refused for their encryption, annotations, optional content, an unembedded font,
     * a rotation, and bytes that are no PDF behind its header; and a PDF named .png. */
    supply_pdf(bank, "p.pdf", PDF_PAGE(""),
               "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 216 72] /CropBox [0 0 108 72] >>", "");
    supply_pdf(bank, "q.pdf", PDF_PAGE(""), NULL, "/Encrypt << /Filter /Standard >>");
    supply_pdf(bank, "a.pdf", PDF_PAGE("/Annots [5 0 R]"), NULL, "");
    supply_pdf(bank, "o.pdf", PDF_PAGE("/Resources << /Properties << /L 5 0 R >> >>"), NULL, "");
    supply_pdf(bank, "f.pdf", PDF_PAGE("/Resources << /Font << /F 6 0 R >> >>"), NULL, "");
    supply_pdf(bank, "u.pdf", PDF_PAGE("/Rotate 45"), NULL, "");
    supply_pdf(bank, "v.png", PDF_PAGE(""), NULL, "");
    CHECK(litryn_library_bank_supply_asset(bank, "x.pdf", "%PDF-1.4\nnothing", 17) == LITRYN_OK);

    /* SVGs: one 2in by 1in, and one refused for each reason it can be. */
    static const struct
    {
        const char *path, *body, *size;
    } svgs[] = {{"d.svg", "<rect width=\"1\" height=\"1\"/>", "width=\"2in\" height=\"1in\""},
                {"m.svg", "<g", "width=\"1\" height=\"1\""},
                {"sc.svg", "<script/>", "width=\"1\" height=\"1\""},
                {"re.svg", "<rect fill=\"url(a.svg#b)\" width=\"1\" height=\"1\"/>",
                 "width=\"1\" height=\"1\""},
                {"em.svg", "<image/>", "width=\"1\" height=\"1\""},
                {"ef.svg", "<filter/>", "width=\"1\" height=\"1\""},
                {"st.svg", "<style/>", "width=\"1\" height=\"1\""},
                {"an.svg", "<set/>", "width=\"1\" height=\"1\""},
                {"tx.svg", "<text>a</text>", "width=\"1\" height=\"1\""},
                {"tf.svg", "<text font-family=\"'Tinos', serif\" y=\"9\">a</text>",
                 "width=\"1\" height=\"1\""},
                {"tb.svg",
                 "<g font-family=\"Other,tinos\"><text font-weight=\"bold\">a</text>"
                 "<text fill=\"none\" font-family=\"Absent\">b</text></g>",
                 "width=\"1\" height=\"1\""},
                {"tg.svg", "<text font-family=\"serif\">a</text>", "width=\"1\" height=\"1\""},
                {"un.svg", "<rect width=\"1\" height=\"1\" mix-blend-mode=\"multiply\"/>",
                 "width=\"1\" height=\"1\""},
                {"sz.svg", "", ""},
                {"bd.svg", "<path d=\"M0 0L9e9 0\"/>", "width=\"1\" height=\"1\""}};

    for (size_t i = 0; i < sizeof(svgs) / sizeof(svgs[0]); ++i)
    {
        char file[512];
        const int n =
            snprintf(file, sizeof(file), "<svg xmlns=\"http://www.w3.org/2000/svg\" %s>%s</svg>",
                     svgs[i].size, svgs[i].body);
        CHECK(litryn_library_bank_supply_asset(bank, svgs[i].path, file, (size_t)n) == LITRYN_OK);
    }
    CHECK(litryn_library_bank_supply_asset(bank, "nots.svg", "%PDF-1.4", 8) == LITRYN_OK);
    /* Faces the graph locates but never opens. */
    CHECK(litryn_library_bank_supply_asset(bank, "f.ttf", "face", 4) == LITRYN_OK);
    CHECK(litryn_library_bank_supply_asset(bank, "g.ttf", "bold", 4) == LITRYN_OK);
    /* A library of outlines, its names `house.o` and `house.ring` in a document using it. */
    static const char house[] =
        "\\let(o:\\ellipse(width:1in,height:1in),\n"
        "  ring:\\subtract{\\rectangle(width:2in,height:2in)\\rectangle(x:0.5in,y:0.5in,width:1in,"
        "height:1in)})\n";
    CHECK(litryn_library_bank_supply(bank, "house-outlines.litryn", house, sizeof(house) - 1) ==
          LITRYN_OK);
}

static bool doc_build(doc *d, const litryn_publishing_occurrences *counts)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_publishing_report_destroy(&d->report);
    litryn_authored_result_destroy(d->authored);
    d->report = (litryn_publishing_report){0};
    d->authored = NULL;
    d->revision = litryn_source_revision(d->source);
    CHECK(litryn_token_stream_lex(d->tokens, d->source, d->revision) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, d->revision) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, d->source, d->syntax, ID, &d->authored) == LITRYN_OK);
    /* The project holds the files these images name: r.png is 1000 by 500 pixels and s.png 8 by
     * 6, both at 72 ppi, so 1000/72 by 500/72 and 1/9 by 1/12 inches. */
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(a, &bank) == LITRYN_OK);
    supply_pictures(bank);
    const litryn_result built =
        litryn_publishing_build_libraries(a, d->source, ID, d->authored, counts, bank, &d->report);
    litryn_library_bank_destroy(bank);
    CHECK(built == LITRYN_OK);
    if (d->report.result)
    {
        CHECK(litryn_publishing_get(d->report.result, &d->view) == LITRYN_OK);
    }
    return true;
}

static bool doc_open_resolved(doc *d, const char *text, const litryn_publishing_occurrences *counts)
{
    litryn_allocator a = litryn_allocator_system();
    *d = (doc){0};
    CHECK(litryn_source_create(a, text, strlen(text), &d->source) == LITRYN_OK);
    CHECK(litryn_token_stream_create(a, &d->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &d->syntax) == LITRYN_OK);
    return doc_build(d, counts);
}

static bool doc_open(doc *d, const char *text)
{
    return doc_open_resolved(d, text, NULL);
}

static char *doc_text(const doc *d)
{
    const size_t length = litryn_source_length(d->source);
    char *text = malloc(length + 1);
    if (text && litryn_source_copy(d->source, d->revision, 0, length, text) != LITRYN_OK)
    {
        free(text);
        return NULL;
    }
    if (text)
    {
        text[length] = 0;
    }
    return text;
}

static bool ready_doc(doc *d, const char *text)
{
    CHECK(doc_open(d, text));
    if (d->report.outcome != LITRYN_PUBLISHING_READY)
    {
        fprintf(stderr, "refused (%d, hint %d) at %zu: %s\n", (int)d->report.outcome,
                (int)d->report.hint, d->report.origin.start, text);
        return false;
    }
    return true;
}

/* A refused graph: the outcome, its hint if any, and a location inside the named bytes. */
static bool graph_refuses(const char *text, litryn_publishing_outcome outcome,
                          litryn_publishing_hint hint, const char *located)
{
    doc d;
    CHECK(doc_open(&d, text));
    graph_first_problem(&d.report);
    const litryn_publishing_report r = d.report;
    bool same = r.outcome == outcome && r.hint == hint && !r.result;
    if (same && located)
    {
        const char *at = strstr(text, located);
        same = at && (size_t)(at - text) <= r.origin.start + r.origin.length &&
               r.origin.start <= (size_t)(at - text) + strlen(located);
    }
    if (!same)
    {
        fprintf(stderr, "outcome %d hint %d at %zu+%zu, expected %d hint %d at [%s] for:\n%s\n",
                (int)r.outcome, (int)r.hint, r.origin.start, r.origin.length, (int)outcome,
                (int)hint, located ? located : "", text);
    }
    if (hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        same = same && litryn_publishing_hint_message(hint);
    }
    doc_close(&d);
    return same;
}

static litryn_quantity_length length_of(litryn_u64 n, litryn_u64 d, bool negative)
{
    return (litryn_quantity_length){.absolute = {n, d, negative}, .em = {0, 1, false}};
}

/* A request and the names it holds, as these tests write them; q points into it, so a tree stays
 * where it was initialized. */
typedef struct tree
{
    char ids[8][64], target[64], before[64], name[64];
    const char *id_list[8];
    litryn_publishing_tree_request q;
} tree;

static void tree_init(tree *t, litryn_publishing_tree_action_kind kind, const char *a,
                      const char *b)
{
    *t = (tree){0};
    t->q.action = kind;
    for (size_t i = 0; i < 8; ++i)
    {
        t->id_list[i] = t->ids[i];
    }
    t->q.ids = t->id_list;
    t->q.target = t->target;
    t->q.before = t->before;
    t->q.name = t->name;
    t->q.dx = t->q.dy = t->q.width = t->q.height = length_of(0, 1, false);
    t->q.ratio[0] = t->q.ratio[1] = (litryn_quantity_rational){1, 1, false};
    if (a)
    {
        strcpy(t->ids[t->q.count++], a);
    }
    if (b)
    {
        strcpy(t->ids[t->q.count++], b);
    }
}

/* A group, image or drawn shape without a name is node N of its revision, `#N`. In a request here
 * `group:K`, `image:K` and `shape:K` stand for the K-th group, image or drawn shape of the source,
 * in source order, and become its `#N` once the graph of that source is built. */
static void node_key(const doc *d, char key[64])
{
    const bool group = !strncmp(key, "group:", 6), image = !strncmp(key, "image:", 6),
               shape = !strncmp(key, "shape:", 6);
    if (!group && !image && !shape)
    {
        return;
    }
    const litryn_publishing_node_kind kind = group   ? LITRYN_PUBLISHING_NODE_GROUP
                                             : image ? LITRYN_PUBLISHING_NODE_IMAGE
                                                     : LITRYN_PUBLISHING_NODE_GRAPHIC;
    size_t k = (size_t)strtoul(key + 6, NULL, 10);
    for (size_t i = 0; i < d->view.node_count; ++i)
    {
        if (d->view.nodes[i].kind == kind && !k--)
        {
            snprintf(key, 64, "#%zu", i);
            return;
        }
    }
}

static void tree_keys(const doc *d, const litryn_publishing_tree_request *q, tree *out)
{
    tree_init(out, q->action, NULL, NULL);
    const litryn_publishing_tree_request keyed = out->q;
    out->q = *q;
    out->q.ids = keyed.ids;
    out->q.target = keyed.target;
    out->q.before = keyed.before;
    for (size_t i = 0; i < q->count && i < 8; ++i)
    {
        snprintf(out->ids[i], sizeof(out->ids[i]), "%s", q->ids[i]);
        node_key(d, out->ids[i]);
    }
    snprintf(out->target, sizeof(out->target), "%s", q->target ? q->target : "");
    snprintf(out->before, sizeof(out->before), "%s", q->before ? q->before : "");
    node_key(d, out->target);
    node_key(d, out->before);
}

/* The plan, applied through the Source; undone by its own inverse edits; replanned under every
 * allocation failure. Bytes are compared in full, each way. */
static bool plan_is(const char *original, const litryn_publishing_tree_request *asked,
                    const char *expected, const litryn_publishing_occurrences *counts)
{
    doc d;
    CHECK(doc_open_resolved(&d, original, counts));
    if (d.report.outcome != LITRYN_PUBLISHING_READY)
    {
        fprintf(stderr, "not ready (%d): %s\n", (int)d.report.outcome, original);
    }
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    tree keyed;
    tree_keys(&d, asked, &keyed);
    keyed.q.authored = d.authored;
    const litryn_publishing_tree_request *q = &keyed.q;
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    const litryn_result r = litryn_publishing_tree_action(
        litryn_allocator_system(), d.report.result, d.source, ID, d.revision, q, &plan, &refusal);
    if (r != LITRYN_OK)
    {
        fprintf(stderr, "action %d: result %d refusal %d for:\n%s\n", (int)q->action, (int)r,
                (int)refusal, original);
        doc_close(&d);
        return false;
    }
    CHECK(refusal == LITRYN_PUBLISHING_TREE_ACCEPTED);
    /* Every allocation of the plan may fail; a failure leaves out and the Source alone. */
    test_allocator_state memory = {0};
    litryn_publishing_arrange_plan counted = {0};
    CHECK(litryn_publishing_tree_action(test_allocator_make(&memory), d.report.result, d.source, ID,
                                        d.revision, q, &counted, &refusal) == LITRYN_OK);
    const size_t attempts = memory.attempts;
    litryn_publishing_arrange_plan_destroy(&counted);
    CHECK(!memory.live_count);
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_publishing_arrange_plan failed = {0};
        const litryn_u64 before = litryn_source_revision(d.source);
        CHECK(litryn_publishing_tree_action(test_allocator_make(&memory), d.report.result, d.source,
                                            ID, d.revision, q, &failed,
                                            &refusal) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!failed.edits.data && !failed.bytes.data && !memory.live_count &&
              !memory.metadata_error && litryn_source_revision(d.source) == before);
        memory.fail_on_attempt = 0;
    }
    const litryn_source_edit *edits = plan.edits.data;
    const size_t count = plan.edits.length;
    /* The inverse, stated from the original bytes before they change. */
    litryn_source_edit *undo = calloc(count + 1, sizeof(*undo));
    CHECK(undo);
    long long moved = 0;
    for (size_t i = 0; i < count; ++i)
    {
        undo[i] = (litryn_source_edit){.start = (size_t)((long long)edits[i].start + moved),
                                       .delete_length = edits[i].insert_length,
                                       .insert = original + edits[i].start,
                                       .insert_length = edits[i].delete_length};
        moved += (long long)edits[i].insert_length - (long long)edits[i].delete_length;
    }
    const litryn_result applied = litryn_source_apply(d.source, d.revision, edits, count);
    CHECK(applied == LITRYN_OK);
    d.revision = litryn_source_revision(d.source);
    char *after = doc_text(&d);
    CHECK(after);
    bool same = !strcmp(after, expected);
    if (!same)
    {
        fprintf(stderr, "action %d gave:\n%s\nexpected:\n%s\n", (int)q->action, after, expected);
    }
    free(after);
    /* What it wrote is a document. */
    CHECK(doc_build(&d, counts));
    if (d.report.outcome != LITRYN_PUBLISHING_READY)
    {
        fprintf(stderr, "action %d wrote a refused document (%d, hint %d):\n%s\n", (int)q->action,
                (int)d.report.outcome, (int)d.report.hint, expected);
        same = false;
    }
    CHECK(litryn_source_apply(d.source, d.revision, undo, count) == LITRYN_OK);
    d.revision = litryn_source_revision(d.source);
    char *restored = doc_text(&d);
    CHECK(restored);
    same = same && !strcmp(restored, original);
    free(restored);
    free(undo);
    litryn_publishing_arrange_plan_destroy(&plan);
    doc_close(&d);
    return same;
}

/* A refusal: the reason, no plan, and unchanged bytes. */
static bool plan_refuses(const char *original, const litryn_publishing_tree_request *asked,
                         litryn_publishing_tree_refusal expected,
                         const litryn_publishing_occurrences *counts)
{
    doc d;
    CHECK(doc_open_resolved(&d, original, counts));
    CHECK(d.report.outcome == LITRYN_PUBLISHING_READY);
    tree keyed;
    tree_keys(&d, asked, &keyed);
    keyed.q.authored = d.authored;
    const litryn_publishing_tree_request *q = &keyed.q;
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    const litryn_result r = litryn_publishing_tree_action(
        litryn_allocator_system(), d.report.result, d.source, ID, d.revision, q, &plan, &refusal);
    if (r != LITRYN_ERROR_INVALID_ARGUMENT || refusal != expected)
    {
        fprintf(stderr, "action %d: result %d refusal %d, expected %d, for:\n%s\n", (int)q->action,
                (int)r, (int)refusal, (int)expected, original);
        litryn_publishing_arrange_plan_destroy(&plan);
        doc_close(&d);
        return false;
    }
    CHECK(!plan.edits.data && !plan.bytes.data);
    char *text = doc_text(&d);
    CHECK(text && !strcmp(text, original));
    free(text);
    doc_close(&d);
    return true;
}

/* The absolute length of the first of the dash `handle` names in `stops`; zero for none. */
static litryn_quantity_rational first_dash(const litryn_stop_table *stops, size_t handle)
{
    const litryn_quantity_length *dash = NULL;
    size_t n = 0;
    return litryn_stop_table_dash(stops, handle, &dash, &n) && n ? dash[0].absolute
                                                                 : (litryn_quantity_rational){0};
}

static bool admission_hints(void)
{
#define BODY(content) PAGE "{" content "}\n"
    /* An artwork holds no text. */
    CHECK(graph_refuses("\\story(s,through:[f]){x}\n"
                        "\\artwork(a){" TEXT_FRAME("f") "}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_ARTWORK_TEXT,
                        "\\frame"));
    /* Output participation is by layer (`\document(non-printing:)`): `output:` is no field of a
     * frame, group, graphic or image, in a page or an artwork. */
    CHECK(graph_refuses("\\story(s,through:[f]){x}\n" BODY(
                            "\\frame(f,x:1in,y:1in,width:2in,height:2in,output:none)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "output:none"));
    CHECK(graph_refuses(
        "\\story(s,through:[f]){x}\n" BODY("\\group(output:none){" TEXT_FRAME("f") "}"),
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "output:none"));
    CHECK(graph_refuses(BODY("\\group(output:proof){" RECT "}"), LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "output:proof"));
    CHECK(graph_refuses(BODY("\\rectangle(x:0in,y:0in,width:1in,"
                             "height:1in," COLOR ",output:none)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "output:none"));
    CHECK(graph_refuses("\\artwork(a){\\rectangle(x:0in,y:0in,width:1in,"
                        "height:1in," COLOR ",output:none)}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "output:none"));
    CHECK(graph_refuses("\\artwork(a){\\image(\"r.png\",x:0in,y:0in,width:1in,"
                        "output:proof)}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "output:proof"));
    CHECK(graph_refuses("\\artwork(a){\\group(output:none){" RECT "}}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "output:none"));
    /* An image takes its natural size, or one length: both are a group's box, refused at the
     * second. Fitting, alignment and clipping are fields an image does not have. */
    {
        doc natural;
        CHECK(ready_doc(&natural, BODY("\\image(\"r.png\",x:0in,y:0in)")));
        doc_close(&natural);
    }
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,height:1in)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PICTURE_SCALE,
                        "height:1in"));
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,height:2in,y:0in,width:1in)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PICTURE_SCALE,
                        "width:1in"));
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,fit:cover)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "fit:cover"));
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,y:0in,height:1in,fit:contain)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "fit:contain"));
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,"
                             "align:(x:0%,y:0%))"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "align:"));
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,clip:box)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "clip:box"));
    /* A file whose PNG header does not read is refused at the image naming it. */
    CHECK(graph_refuses(BODY("\\image(\"t.png\",x:0in,y:0in)"), LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_IMAGE_HEADER, "\\image(\"t.png\""));
    /* A JPEG reads as a PNG does; one coded otherwise or with a colour profile that does not
     * read is refused there with its own hint, and one whose name says PNG does not read. One
     * turned by EXIF (orientation 6) is shown turned: its natural size is 6 by 8 pixels. */
    {
        doc natural;
        CHECK(ready_doc(&natural, BODY("\\image(\"j.jpg\",x:0in,y:0in)")));
        doc_close(&natural);
    }
    CHECK(graph_refuses(BODY("\\image(\"k.jpeg\",x:0in,y:0in)"), LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_IMAGE_CODING, "\\image(\"k.jpeg\""));
    CHECK(graph_refuses(BODY("\\image(\"l.jpg\",x:0in,y:0in)"), LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_IMAGE_PROFILE, "\\image(\"l.jpg\""));
    {
        doc turned;
        CHECK(ready_doc(&turned, BODY("\\image(\"m.jpg\",x:0in,y:0in)")));
        const litryn_publishing_resource *row = &turned.view.resources[0];
        CHECK(turned.view.resource_count == 1 && row->pixels[0] == 6 && row->pixels[1] == 8 &&
              row->natural[0].absolute.numerator == 1 &&
              row->natural[0].absolute.denominator == 12 &&
              row->natural[1].absolute.numerator == 1 && row->natural[1].absolute.denominator == 9);
        doc_close(&turned);
    }
    {
        /* 8 by 6 pixels: at JFIF's 100 (not EXIF's 300); EXIF's 96 by 48; 50 per cm (127 per
         * inch); XMP's 300; XMP's 24 by 12 in elements; EXIF's 96 by 48 turned a quarter, its
         * shown 6 by 8 pixels at 48 by 96. */
        static const litryn_u64 sizes[6][4] = {{2, 25, 3, 50}, {1, 12, 1, 8}, {8, 127, 6, 127},
                                               {2, 75, 1, 50}, {1, 3, 1, 2},  {1, 8, 1, 12}};
        for (size_t i = 0; i < 6; ++i)
        {
            char body[128];
            snprintf(body, sizeof(body), BODY("\\image(\"r%zu.jpg\",x:0in,y:0in)"), i + 1);
            doc resolved_doc;
            CHECK(ready_doc(&resolved_doc, body));
            const litryn_publishing_resource *row = &resolved_doc.view.resources[0];
            CHECK(row->natural[0].absolute.numerator == sizes[i][0] &&
                  row->natural[0].absolute.denominator == sizes[i][1] &&
                  row->natural[1].absolute.numerator == sizes[i][2] &&
                  row->natural[1].absolute.denominator == sizes[i][3]);
            doc_close(&resolved_doc);
        }
        /* Neither: 72 per inch, 1/9 by 1/12. */
        doc natural;
        CHECK(ready_doc(&natural, BODY("\\image(\"j.jpg\",x:0in,y:0in)")));
        CHECK(natural.view.resources[0].natural[0].absolute.numerator == 1 &&
              natural.view.resources[0].natural[0].absolute.denominator == 9 &&
              natural.view.resources[0].natural[1].absolute.denominator == 12);
        doc_close(&natural);
    }
    CHECK(graph_refuses(BODY("\\image(\"n.png\",x:0in,y:0in)"), LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_IMAGE_HEADER, "\\image(\"n.png\""));
    /* A PDF's page at its box's size in points: one row for each page and box its images show. */
    {
        doc placed;
        CHECK(ready_doc(&placed, BODY("\\image(\"p.pdf\",x:0in,y:0in)"
                                      "\\image(\"p.pdf\",x:0in,y:2in,pdf-page:2)"
                                      "\\image(\"p.pdf\",x:0in,y:4in,pdf-page:2,pdf-box:media)"
                                      "\\image(\"p.pdf\",x:0in,y:6in,pdf-page:1,pdf-box:crop)")));
        static const litryn_u64 sizes[4][2] = {{2, 1}, {3, 2}, {3, 1}, {2, 1}};
        static const litryn_u64 halves[4] = {1, 2, 1, 1};
        CHECK(placed.view.image_count == 4 && placed.view.resource_count == 3);
        for (size_t i = 0; i < 4; ++i)
        {
            const litryn_publishing_image *image = &placed.view.images[i];
            const litryn_publishing_resource *row = &placed.view.resources[image->resource];
            CHECK(row->pdf_page == (i == 1 || i == 2 ? 2u : 1u) && !row->pixels[0]);
            CHECK(row->natural[0].absolute.numerator == sizes[i][0] &&
                  row->natural[0].absolute.denominator == halves[i] &&
                  row->natural[1].absolute.numerator == 1 &&
                  row->natural[1].absolute.denominator == 1);
        }
        CHECK(placed.view.images[3].resource == placed.view.images[0].resource);
        doc_close(&placed);
    }

    /* An SVG at its natural size: its width and height, exactly. */
    {
        doc placed;
        CHECK(ready_doc(&placed, BODY("\\image(\"d.svg\",x:0in,y:0in)")));
        const litryn_publishing_resource *row =
            &placed.view.resources[placed.view.images[0].resource];
        CHECK(!row->pdf_page && row->natural[0].absolute.numerator == 2 &&
              row->natural[0].absolute.denominator == 1 &&
              row->natural[1].absolute.numerator == 1 && row->natural[1].absolute.denominator == 1);
        doc_close(&placed);
    }

    static const struct
    {
        const char *source, *located;
        litryn_publishing_hint hint;
    } svg_refused[] = {
        {BODY("\\image(\"m.svg\",x:0in,y:0in)"), "\\image(\"m.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_STRUCTURE},
        {BODY("\\image(\"sc.svg\",x:0in,y:0in)"), "\\image(\"sc.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_SCRIPT},
        {BODY("\\image(\"re.svg\",x:0in,y:0in)"), "\\image(\"re.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_REFERENCE},
        {BODY("\\image(\"em.svg\",x:0in,y:0in)"), "\\image(\"em.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_EMBED},
        {BODY("\\image(\"ef.svg\",x:0in,y:0in)"), "\\image(\"ef.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_EFFECT},
        {BODY("\\image(\"st.svg\",x:0in,y:0in)"), "\\image(\"st.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_STYLE},
        {BODY("\\image(\"an.svg\",x:0in,y:0in)"), "\\image(\"an.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_ANIMATION},
        {BODY("\\image(\"tx.svg\",x:0in,y:0in)"), "\\image(\"tx.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_TEXT},
        {BODY("\\image(\"un.svg\",x:0in,y:0in)"), "\\image(\"un.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_UNSUPPORTED},
        {BODY("\\image(\"sz.svg\",x:0in,y:0in)"), "\\image(\"sz.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_SIZE},
        {BODY("\\image(\"bd.svg\",x:0in,y:0in)"), "\\image(\"bd.svg\"",
         LITRYN_PUBLISHING_HINT_SVG_BOUND},
        {BODY("\\image(\"nots.svg\",x:0in,y:0in)"), "\\image(\"nots.svg\"",
         LITRYN_PUBLISHING_HINT_IMAGE_HEADER},
        {BODY("\\image(\"d.svg\",x:0in,y:0in,pdf-page:1)"), "pdf-page:1",
         LITRYN_PUBLISHING_HINT_PDF_OPTION},
    };

    for (size_t i = 0; i < sizeof(svg_refused) / sizeof(svg_refused[0]); ++i)
    {
        CHECK(graph_refuses(svg_refused[i].source, LITRYN_PUBLISHING_UNSUPPORTED,
                            svg_refused[i].hint, svg_refused[i].located));
    }
    /* Text in a placed SVG is set in a declared face (LANGUAGE §12 "Fonts"): the first family of
     * its list the document declares, ASCII case-insensitively, the face of the run's weight and
     * style; an undeclared family, a generic one, a missing face, and no fallback to a later
     * family once one is declared, refuse at the image. A run drawn with no fill needs none. */
    {
#define TINOS "\\font(\"Tinos\",file:\"f.ttf\")\n"
#define TINOS_BOLD "\\font(\"Tinos\",file:\"g.ttf\",font-weight:700)\n"
#define OTHER "\\font(\"Other\",file:\"f.ttf\")\n"
        doc set;
        CHECK(ready_doc(&set, TINOS BODY("\\image(\"tf.svg\",x:0in,y:0in)")));
        doc_close(&set);
        CHECK(ready_doc(&set, TINOS TINOS_BOLD BODY("\\image(\"tb.svg\",x:0in,y:0in)")));
        doc_close(&set);
        static const char *const unset[] = {
            BODY("\\image(\"tf.svg\",x:0in,y:0in)"),
            TINOS BODY("\\image(\"tb.svg\",x:0in,y:0in)"),
            OTHER TINOS TINOS_BOLD BODY("\\image(\"tb.svg\",x:0in,y:0in)"),
            "\\font(\"serif\",file:\"f.ttf\")\n" BODY("\\image(\"tg.svg\",x:0in,y:0in)"),
        };
        for (size_t i = 0; i < sizeof(unset) / sizeof(unset[0]); ++i)
        {
            CHECK(graph_refuses(unset[i], LITRYN_PUBLISHING_UNSUPPORTED,
                                LITRYN_PUBLISHING_HINT_SVG_TEXT, "\\image(\""));
        }
#undef OTHER
#undef TINOS_BOLD
#undef TINOS
        /* The rule itself, on rows. */
        litryn_publishing_font fonts[3] = {
            {.family = "House Serif", .family_length = 11},
            {.family = "House Serif", .family_length = 11, .weight = 700, .italic = 1},
            {.family = "Notes", .family_length = 5}};

        static const struct
        {
            const char *families;
            unsigned weight;
            bool italic;
            size_t face;
        } faces[] = {
            {"house serif", 400, false, 0},
            {"  House   Serif  ", 400, false, 0},
            {"\"House Serif\"", 700, true, 1},
            {"'House  Serif'", 400, false, SIZE_MAX},
            {"sans-serif, Notes", 400, false, 2},
            {"'serif', Notes", 400, false, 2},
            {"Absent, notes, House Serif", 400, false, 2},
            {"House Serif, Notes", 700, false, SIZE_MAX},
            {"House Serif", 500, false, SIZE_MAX},
            {"\"House Serif\" x, Notes", 400, false, 2},
            {"'House Serif' extra, Notes", 400, false, 2},
            {"", 400, false, SIZE_MAX},
            {",,Notes", 400, false, 2},
        };

        for (size_t i = 0; i < sizeof(faces) / sizeof(faces[0]); ++i)
        {
            size_t face = 0;
            litryn_publishing_svg_face(fonts, 3, faces[i].families, strlen(faces[i].families),
                                       faces[i].weight, faces[i].italic, &face);
            CHECK(face == faces[i].face);
        }
        /* A family of any length, here 300 bytes, named quoted or by its words. */
        static char family[301], quoted[303], spaced[700];
        size_t length = 0, spaced_length = 0;
        for (unsigned k = 0; k < 30; ++k)
        {
            length += (size_t)snprintf(family + length, sizeof(family) - length, "%sWord %03u",
                                       k ? " " : "", k);
        }
        memset(family + length, 'z', 300 - length);
        length = 300;
        family[length] = 0;
        spaced[spaced_length++] = ' ';
        for (size_t k = 0; k < length; ++k)
        {
            if (family[k] == ' ')
            {
                memcpy(spaced + spaced_length, " \t ", 3);
                spaced_length += 3;
                continue;
            }
            const char c = family[k];
            spaced[spaced_length++] = k % 2 && c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
        }
        memcpy(spaced + spaced_length, "  , Notes", 10);
        snprintf(quoted, sizeof(quoted), "'%s'", family);
        fonts[2] = (litryn_publishing_font){.family = family, .family_length = length};
        size_t face = 0;
        litryn_publishing_svg_face(fonts, 3, quoted, strlen(quoted), 400, false, &face);
        CHECK(face == 2);
        face = 0;
        litryn_publishing_svg_face(fonts, 3, spaced, strlen(spaced), 400, false, &face);
        CHECK(face == 2);
        quoted[150] = 'x';
        litryn_publishing_svg_face(fonts, 3, quoted, strlen(quoted), 400, false, &face);
        CHECK(face == SIZE_MAX);
    }

    /* Each refusal at the image naming the page, with its own hint. */
    static const struct
    {
        const char *source, *located;
        litryn_publishing_hint hint;
    } refused[] = {
        {BODY("\\image(\"q.pdf\",x:0in,y:0in)"), "\\image(\"q.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_ENCRYPTED},
        {BODY("\\image(\"a.pdf\",x:0in,y:0in)"), "\\image(\"a.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_ANNOTATIONS},
        {BODY("\\image(\"o.pdf\",x:0in,y:0in)"), "\\image(\"o.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_OPTIONAL_CONTENT},
        {BODY("\\image(\"f.pdf\",x:0in,y:0in)"), "\\image(\"f.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_FONT},
        {BODY("\\image(\"u.pdf\",x:0in,y:0in)"), "\\image(\"u.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_UNSUPPORTED},
        {BODY("\\image(\"x.pdf\",x:0in,y:0in)"), "\\image(\"x.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_STRUCTURE},
        {BODY("\\image(\"p.pdf\",x:0in,y:0in,pdf-page:3)"), "\\image(\"p.pdf\"",
         LITRYN_PUBLISHING_HINT_PDF_PAGE},
        {BODY("\\image(\"v.png\",x:0in,y:0in)"), "\\image(\"v.png\"",
         LITRYN_PUBLISHING_HINT_IMAGE_HEADER},
        {BODY("\\image(\"p.pdf\",x:0in,y:0in,pdf-page:0)"), "pdf-page:0",
         LITRYN_PUBLISHING_HINT_PDF_OPTION},
        {BODY("\\image(\"p.pdf\",x:0in,y:0in,pdf-page:1.5)"), "pdf-page:1.5",
         LITRYN_PUBLISHING_HINT_PDF_OPTION},
        {BODY("\\image(\"p.pdf\",x:0in,y:0in,pdf-box:page)"), "pdf-box:page",
         LITRYN_PUBLISHING_HINT_PDF_OPTION},
        {BODY("\\image(\"r.png\",x:0in,y:0in,pdf-box:trim)"), "pdf-box:trim",
         LITRYN_PUBLISHING_HINT_PDF_OPTION},
        {BODY("\\image(\"j.jpg\",x:0in,y:0in,pdf-page:2)"), "pdf-page:2",
         LITRYN_PUBLISHING_HINT_PDF_OPTION},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(graph_refuses(refused[i].source, LITRYN_PUBLISHING_UNSUPPORTED, refused[i].hint,
                            refused[i].located));
    }
    /* A declared outline is drawn by writing its name as a command (LANGUAGE §3), with
     * `\\path`'s options, an `id:` and no body, kind, size or colour (each an unknown option at its
     * bytes). With no paint it draws the 1pt black outline (LANGUAGE §5). */
#define SHAPE_R "\\let(o:\\ellipse(width:1in,height:1in))\n"
    CHECK(graph_refuses(SHAPE_R BODY("\\o(kind:rectangle,x:0in,y:0in," COLOR ")"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "kind:rectangle"));
    CHECK(graph_refuses(SHAPE_R BODY("\\o(x:0in,y:0in,width:1in," COLOR ")"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "y:0in,width:1in,fill"));
    CHECK(graph_refuses(SHAPE_R BODY("\\o(id:\"g\",x:0in,y:0in," COLOR ")"),
                        LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM, "\"g\""));
    CHECK(graph_refuses(SHAPE_R BODY("\\o(x:0in,y:0in,color:(r:1,g:2,b:3))"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "color:"));
    CHECK(graph_refuses(SHAPE_R BODY("\\o(x:0in," COLOR "){\\rectangle(width:1in,height:1in)}"),
                        LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM, NULL));
    {
        doc unpainted;
        CHECK(ready_doc(&unpainted, SHAPE_R BODY("\\o(x:0in,y:0in)")));
        CHECK(unpainted.view.graphic_count == 1 &&
              unpainted.view.graphics[0].paints == LITRYN_PUBLISHING_STROKED);
        doc_close(&unpainted);
        /* Drawn with no options at all, at its own origin. */
        CHECK(ready_doc(&unpainted, SHAPE_R BODY("\\o")));
        CHECK(unpainted.view.graphic_count == 1 &&
              unpainted.view.graphics[0].paints == LITRYN_PUBLISHING_STROKED);
        doc_close(&unpainted);
    }
    {
        /* Options end a call's name (LANGUAGE §12 "Tokens"): a drawn outline, a leaf, a path
         * segment and a declaration need nothing more before the next command, and `()` ends a
         * bare one. */
        doc ended;
        CHECK(ready_doc(&ended, "\\let(w:1in)\n" SHAPE_R BODY("\\o(x:0in,y:0in," COLOR ")" RECT
                                                              "\\path(" COLOR
                                                              "){\\move(x:0in,y:0in)\\to(x:w,y:0in)"
                                                              "\\to(x:0in,y:w)\\close()}")));
        CHECK(ended.view.graphic_count == 3);
        doc_close(&ended);
    }
    /* `\\shape` and `\\graphic` are no commands: unknown at the root, and in a page tree a name
     * no artwork declares. */
    CHECK(graph_refuses("\\shape(id:o,kind:ellipse,x:0in,y:0in,width:1in,height:1in)\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_ROOT_CALL,
                        "\\shape"));
    CHECK(graph_refuses(SHAPE_R BODY("\\graphic(shape:o,x:0in,y:0in," COLOR ")"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_TREE_CHILD,
                        "\\graphic"));
    /* A geometry value describes an outline: a box needs its size, a boolean two outlines of
     * its own, a value a geometry call (a declared outline is named bare, never called, outside
     * a boolean), and a record is no geometry. */
    const char *const shape_forms[] = {
        "\\let(o:\\rectangle(x:0in,y:0in,width:1in))\n",
        "\\let(o:\\ellipse(x:0in,y:0in,height:1in))\n",
        "\\let(o:\\union{\\rectangle(width:1in,height:1in)})\n",
        "\\let(o:\\subtract)\n",
        "\\let(o:\\intersect{text})\n",
        SHAPE_R BODY("\\group(clip:\\o(x:1in)){" RECT "}"),
        BODY("\\group(clip:(kind:rectangle,x:0in,y:0in,width:1in,height:1in)){" RECT "}"),
        BODY("\\group(clip:1in){" RECT "}"),
        BODY("\\union(" COLOR "){\\rectangle(width:1in,height:1in)}"),
    };
    for (size_t i = 0; i < sizeof(shape_forms) / sizeof(shape_forms[0]); ++i)
    {
        CHECK(graph_refuses(shape_forms[i], LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_SHAPE_FORM, NULL));
    }
    /* A declared outline written as a call where a value is expected is no geometry call: it
     * calls a value command, and none declares it. */
    CHECK(graph_refuses(SHAPE_R "\\let(p:\\o(x:1in))\n", LITRYN_PUBLISHING_REFERENCE,
                        LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN, "\\o(x:1in)"));

    /* What a drawn shape has and an outline has not, its paint and layer, refuses at its bytes,
     * in a `\\let`, a clip and a boolean's body alike. */
    static const struct
    {
        const char *source, *at;
    } painted[] = {
        {"\\let(o:\\ellipse(width:1in,height:1in," COLOR "))\n", COLOR},
        {"\\let(o:\\path(stroke:(r:1,g:2,b:3)){\\to(x:1in,y:0in)})\n", "stroke:"},
        {"\\let(o:\\union(layer:art){\\rectangle(width:1in,height:1in)"
         "\\rectangle(width:1in,height:1in)})\n",
         "layer:art"},
        {"\\let(o:\\rectangle(area:page))\n", "area:page"},
        {SHAPE_R "\\let(p:\\union{\\o(x:1in," COLOR ")\\rectangle(width:1in,height:1in)})\n",
         COLOR},
        {BODY("\\group(clip:\\ellipse(width:1in,height:1in," COLOR ")){" RECT "}"), COLOR},
        {BODY("\\subtract(" COLOR "){\\rectangle(width:2in,height:2in)"
              "\\ellipse(width:1in,height:1in,stroke:(r:1,g:2,b:3))}"),
         "stroke:"},
    };

    for (size_t i = 0; i < sizeof(painted) / sizeof(painted[0]); ++i)
    {
        CHECK(graph_refuses(painted[i].source, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_GEOMETRY_PAINT, painted[i].at));
    }
    /* `fill-rule` is no option: the fill rule is non-zero, holes come from `\\subtract`. */
    CHECK(graph_refuses("\\let(o:\\path(fill-rule:evenodd){\\to(x:1in,y:0in)})\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "fill-rule"));
    CHECK(graph_refuses(BODY("\\path(fill-rule:evenodd," COLOR "){\\to(x:1in,y:0in)}"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "fill-rule"));
    /* An outline's name is no built-in command's, and no number. */
    CHECK(graph_refuses("\\let(heading:\\ellipse(width:1in,height:1in))\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_ARTWORK_NAME,
                        "heading"));
    CHECK(graph_refuses(SHAPE_R BODY("\\rectangle(x:0in,y:0in,width:o,height:1in," COLOR ")"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_KIND,
                        "width:o"));
    /* A path value's segments are checked as a drawn path's, located at the segment. */
    CHECK(graph_refuses("\\let(o:\\path{\\move(x:1in,y:1in)})\n", LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_PATH_FORM, "\\move"));
    CHECK(graph_refuses("\\let(o:\\path)\n", LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_PATH_FORM, "\\path"));
    /* Its x and y offset every point exactly, inside plus or minus 4096in. */
    CHECK(graph_refuses("\\let(o:\\path(x:4000in){\\to(x:100in,y:0in)})\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT,
                        "x:100in"));
    CHECK(graph_refuses(
        SHAPE_R "\\let(p:\\union{\\o(x:4096in)\\rectangle(width:1in,height:1in)})\n" BODY("\\p"),
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT, "\\o(x:4096in)"));
    /* A boolean past its bounds: seventeen operands, and depth nine. */
    char many[2048] = "\\let(o:\\union{";
    for (size_t i = 0; i < 17; ++i)
    {
        strcat(many, "\\rectangle(width:1in,height:1in)");
    }
    strcat(many, "})\n");
    CHECK(graph_refuses(many, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT,
                        NULL));
    char deep[4096] = "";
    size_t used = 0;
#define OPERAND "\\rectangle(width:1in,height:1in)"
    used += (size_t)snprintf(deep + used, sizeof(deep) - used, "\\let(o:\\union{");
    for (size_t i = 0; i < 8; ++i)
    {
        used += (size_t)snprintf(deep + used, sizeof(deep) - used, OPERAND "\\union{");
    }
    used += (size_t)snprintf(deep + used, sizeof(deep) - used, OPERAND OPERAND);
    for (size_t i = 0; i < 9; ++i)
    {
        used += (size_t)snprintf(deep + used, sizeof(deep) - used, "}");
    }
    used += (size_t)snprintf(deep + used, sizeof(deep) - used, ")\n");
    CHECK(graph_refuses(deep, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT,
                        NULL));
    /* Six hundred shapes, past the former 256: no count ceiling (DEVELOPMENT "No artificial
     * limits"). */
    char *shapes = malloc(65536);
    CHECK(shapes);
    size_t written = 0;
    for (size_t i = 0; i < 600; ++i)
    {
        written += (size_t)snprintf(shapes + written, 65536 - written,
                                    "\\let(s%zu:\\ellipse(width:1in,height:1in))\n", i);
    }
    doc many_shapes;
    CHECK(ready_doc(&many_shapes, shapes));
    doc_close(&many_shapes);
    free(shapes);
    /* A use names a declared artwork, which takes no built-in command's name. */
    CHECK(graph_refuses("\\page(p,width:2in,height:2in){\\nosuch(x:1in)}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_TREE_CHILD,
                        "\\nosuch"));
    CHECK(graph_refuses("\\artwork(frame){" RECT "}\n", LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_ARTWORK_NAME, "frame"));
    CHECK(graph_refuses("\\artwork(union){" RECT "}\n", LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_ARTWORK_NAME, "union"));
    /* A point is a record of `x` and `y`: a call is none, whatever it gives. */
    CHECK(graph_refuses("\\page(p,width:2in,height:2in){\\group(rotation:9deg,"
                        "origin:\\frame(x:1in,y:1in)){" RECT "}}\n",
                        LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_VALUE_KIND,
                        "\\frame(x"));
    /* A list is bulleted or numbered: a style for another kind of list is for none. */
    CHECK(graph_refuses("\\style(for:\\list(kind:hue),font-size:9pt)\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_KIND, "hue"));
    /* One reserved list: every built-in command's name, `\\tab` and the paints among them. */
    for (size_t i = 0; litryn_command_at(i); ++i)
    {
        const char *name = litryn_command_at(i)->name;
        char source[256], at[64];
        snprintf(source, sizeof(source), "\\artwork(%s){" RECT "}\n", name);
        snprintf(at, sizeof(at), "(%s)", name);
        CHECK(graph_refuses(source, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_ARTWORK_NAME, at));
        snprintf(source, sizeof(source), "\\let(%s: \\ellipse(width: 1in, height: 1in))\n", name);
        snprintf(at, sizeof(at), "(%s:", name);
        CHECK(graph_refuses(source, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_ARTWORK_NAME, at));
    }
    /* `shape` and `graphic` are ordinary names now. */
    {
        doc named;
        CHECK(ready_doc(&named, "\\artwork(graphic){" RECT "}\n"
                                "\\let(shape:\\ellipse(width:1in,height:1in))\n" BODY(
                                    "\\graphic(x:1in)\\shape(" COLOR ")")));
        doc_close(&named);
    }
    puts("PASS every composition hint: refused, located and worded");
    return true;
}

/* A \\block is all of a text where the text shows nothing beside it: no call of a built-in command,
 * one that has no place there among them, which stands as its bytes. */
static bool text_wrapper_alone(void)
{
    for (size_t i = 0; litryn_command_at(i); ++i)
    {
        char source[160];
        snprintf(source, sizeof(source),
                 "\\style(base,font-size:12pt)\n"
                 "\\story(e,through:[]){\\block(base){E}\n\\%s}\n",
                 litryn_command_at(i)->name);
        doc d;
        CHECK(doc_open(&d, source) && d.report.result && d.view.story_count == 1 &&
              !litryn_authored_handle_is_valid(d.view.stories[0].text_wrapper));
        doc_close(&d);
    }
    puts("PASS a text's \\block is its wrapper only where nothing the text shows stands beside it");
    return true;
}

static bool admission_graph(void)
{
    /* Cycles. */
    CHECK(graph_refuses("\\let(o:\\union{\\o \\o})\n", LITRYN_PUBLISHING_CYCLE,
                        LITRYN_PUBLISHING_HINT_SHAPE_CYCLE, "\\union"));
    CHECK(graph_refuses("\\let(a:\\union{\\b " OPERAND "},\n"
                        "b:\\union{\\a " OPERAND "})\n",
                        LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_SHAPE_CYCLE, "\\union"));
    CHECK(graph_refuses("\\artwork(a){\\group(mask:a){" RECT "}}\n", LITRYN_PUBLISHING_CYCLE,
                        LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE, "\\artwork"));
    CHECK(graph_refuses("\\artwork(a){\\group(mask:b){" RECT "}}\n"
                        "\\artwork(b){\\group(mask:a){" RECT "}}\n",
                        LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE,
                        "\\artwork"));
    /* Missing references, located at the reference. */
    CHECK(graph_refuses("\\let(o:\\union{\\gone " OPERAND "})\n", LITRYN_PUBLISHING_REFERENCE,
                        LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, "\\gone"));
    CHECK(graph_refuses("\\let(w:1in,o:\\union{\\w " OPERAND "})\n", LITRYN_PUBLISHING_REFERENCE,
                        LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, "\\w"));
    CHECK(graph_refuses(BODY("\\group(clip:gone){" RECT "}"), LITRYN_PUBLISHING_REFERENCE,
                        LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, "gone"));
    /* `outline` is the children's combined outline (clip_outline below), not a name. */
    CHECK(graph_refuses("\\let(w:1in)\n" BODY("\\group(clip:w){" RECT "}"),
                        LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, "w)"));
    CHECK(graph_refuses(BODY("\\group(mask:gone){" RECT "}"), LITRYN_PUBLISHING_REFERENCE,
                        LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN, "gone"));
    CHECK(graph_refuses(BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,clip:gone)"),
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION,
                        "clip:gone"));
    /* Duplicate names. */
    CHECK(graph_refuses(SHAPE_R "\\let(o:\\rectangle(width:1in,height:1in))\n",
                        LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_DECLARATION_NAME,
                        "o:\\rectangle"));
    /* An artwork and an outline are both written as commands: one name, one declaration. */
    CHECK(graph_refuses(SHAPE_R "\\artwork(o){" RECT "}\n", LITRYN_PUBLISHING_DUPLICATE,
                        LITRYN_PUBLISHING_HINT_DECLARATION_NAME, "\\artwork(o)"));
    CHECK(graph_refuses("\\artwork(a){" RECT "}\n\\artwork(a){\\ellipse(x:0in,y:0in,width:1in,"
                        "height:1in," COLOR ")}\n",
                        LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_DECLARATION_NAME,
                        "\\artwork(a){\\ellipse"));

    /* An object's name is one of the document's elements', on a page or in an artwork, whichever of
     * the two stands first; each artwork's names are its own. */
    static const struct
    {
        const char *source, *located;
    } names[] = {
        {BODY(RECT "\\group(a){" RECT "}\\ellipse(a,width:1in,height:1in)"), "a,width"},
        {BODY("\\frame(a,x:0in,y:0in,width:1in,height:1in)\\image(\"r.png\",id:a)"), "a)"},
        {"\\page(a,width:1in,height:1in){\\path(a){\\to(x:1in,y:0in)}}\n", "a){\\to"},
        {"\\artwork(t){\\group(a,x:1in){" RECT "}\\rectangle(a,width:1in,height:1in)}\n",
         "a,width"},
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
    {
        CHECK(graph_refuses(names[i].source, LITRYN_PUBLISHING_DUPLICATE,
                            LITRYN_PUBLISHING_HINT_ELEMENT_ID, names[i].located));
    }
    {
        doc named;
        CHECK(ready_doc(&named,
                        SHAPE_R "\\artwork(t){\\group(a){\\ellipse(b,width:1in,height:1in)}}\n"
                                "\\artwork(u){\\ellipse(a,width:1in,height:1in)}\n" PAGE
                                "{\\group(a){\\t(id:b)\\u(x:1in)\\o(id:c)}}\n"));
        static const char *const wanted[] = {"a", "b", "a", "a", "b", "", "c"};
        size_t at = 0;
        for (size_t i = 0; i < named.view.node_count; ++i)
        {
            const litryn_publishing_node *n = named.view.nodes + i;
            if (((const litryn_publishing_owner *)named.view.owners)[n->owner].instance)
            {
                continue;
            }
            CHECK(at < sizeof(wanted) / sizeof(wanted[0]) && !strcmp(n->id, wanted[at]) &&
                  !n->id[0] == !n->id_origin.length);
            ++at;
        }
        CHECK(at == sizeof(wanted) / sizeof(wanted[0]));
        doc_close(&named);
    }

    /* Each range, at both ends. A Ratio keeps its stated bounds, a Scalar its own. */
    static const struct
    {
        const char *field;
        bool ready;
    } group_fields[] = {
        {"rotation:360deg", true},
        {"rotation:-360deg", true},
        {"rotation:0deg", true},
        {"rotation:-360deg", true},
        {"rotation:361deg", false},
        {"rotation:-360.5deg", false},
        {"rotation:10%", false},
        {"rotation:1in", false},
        {"skew:20deg", true},
        {"skew:-89.5deg", true},
        {"skew:(x:10deg,y:-5deg)", true},
        {"skew:20", false},
        {"skew:(x:10,y:-5)", false},
        {"skew:(x:10deg,y:-5)", false},
        {"skew:10%", false},
        {"scale:1%", true},
        {"scale:10000%", true},
        {"scale:0.5%", false},
        {"scale:0%", false},
        {"scale:-50%", true},
        {"scale:10001%", false},
        {"scale:(x:50%,y:200%)", true},
        {"scale:(x:50%)", false},
        {"scale:(x:50%,y:20000%)", false},
        {"opacity:0%", true},
        {"opacity:100%", true},
        {"opacity:101%", false},
        {"opacity:-1%", false},
        {"opacity:1in", false},
        {"x:-1in,y:1in", true},
        {"y:-1in", true},
        {"x:10%", false},
        {"x:1em", false},
        {"matrix:[1,0,0,1,1in,-1in]", true},
        {"matrix:[1,0,0,1,1in]", false},
        {"matrix:[1,0,0,1,1in,-1in,0]", false},
        {"origin:(x:1in,y:1in)", true},
        {"origin:(y:10%)", false},
        {"clip:\\rectangle(x:0in,y:0in,width:1in,height:1in)", true},
        {"clip:\\ellipse(width:1in,height:1in)", true},
        {"clip:\\path{\\to(x:1in,y:0in)\\to(x:0in,y:1in)}", true},
        {"clip:\\subtract{\\rectangle(width:2in,height:2in)\\ellipse(width:1in,height:1in)}", true},
        {"clip:\\rectangle(x:0in,y:0in,width:0in,height:1in)", false},
        {"clip:\\rectangle(x:0in,y:0in,width:1%,height:1in)", false},
        {"clip:\\rectangle(width:1in,height:1in,fill:(r:1,g:2,b:3))", false},
        /* An inline record is no geometry (LANGUAGE §1 P8). */
        {"clip:(kind:rectangle,x:0in,y:0in,width:1in,height:1in)", false},
        {"clip:box", false},
        /* Output participation is a document layer's (non-printing:), no field of a group. */
        {"output:none", false},
        {"output:proof", false},
        {"output:final", false},
    };

    for (size_t i = 0; i < sizeof(group_fields) / sizeof(group_fields[0]); ++i)
    {
        char source[512];
        snprintf(source, sizeof(source), BODY("\\group(%s){" RECT "}"), group_fields[i].field);
        doc d;
        CHECK(doc_open(&d, source));
        graph_first_problem(&d.report); /* A field in error is left out, a problem listed. */
        const bool ready = d.report.outcome == LITRYN_PUBLISHING_READY;
        if (ready != group_fields[i].ready)
        {
            fprintf(stderr, "group field %s: outcome %d\n", group_fields[i].field,
                    (int)d.report.outcome);
            doc_close(&d);
            return false;
        }
        doc_close(&d);
    }

    static const struct
    {
        const char *field;
        bool ready;
    } image_fields[] = {
        {"width:1in", true},
        {"height:1in", true},
        {"width:1in,height:1in", false},
        {"width:1in,fit:contain", false},
        {"width:1in,align:(x:50%)", false},
        /* Photo adjustments capture a new image (LANGUAGE §10): `adjust:` is no field. */
        {"width:1in,adjust:(brightness:100%,contrast:400%)", false},
        {"width:1in,adjust:(brightness:-100%,contrast:0%)", false},
        {"width:1in,adjust:(brightness:101%)", false},
        {"width:1in,adjust:(brightness:-101%)", false},
        {"width:1in,adjust:(contrast:401%)", false},
        {"width:1in,adjust:(contrast:-1%)", false},
        {"width:1in,adjust:(gamma:100%)", false},
        {"width:1in,clip:box", false},
        {"width:1in,clip:(kind:ellipse,x:0in,y:0in,width:1in,height:1in)", false},
        {"width:1%", false},
        {"width:0in", false},
        {"width:-1in", false},
        {"height:1em", false},
    };

    for (size_t i = 0; i < sizeof(image_fields) / sizeof(image_fields[0]); ++i)
    {
        char source[512];
        snprintf(source, sizeof(source), BODY("\\image(\"r.png\",x:-1in,y:-1in,%s)"),
                 image_fields[i].field);
        doc d;
        CHECK(doc_open(&d, source));
        graph_first_problem(&d.report);
        const bool ready = d.report.outcome == LITRYN_PUBLISHING_READY;
        if (ready != image_fields[i].ready)
        {
            fprintf(stderr, "image field %s: outcome %d\n", image_fields[i].field,
                    (int)d.report.outcome);
            doc_close(&d);
            return false;
        }
        doc_close(&d);
    }

    /* A leaf places and paints: its transform, mask and opacity are a group's, so on a leaf they
     * are fields it does not have. */
    static const struct
    {
        const char *source;
        const char *field;
    } leaf_effects[] = {
        {BODY("\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ",opacity:50%)"),
         "opacity:50%"},
        {BODY("\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ",rotation:30deg)"),
         "rotation:30deg"},
        {BODY("\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ",matrix:[1,0,0,1,0in,0in])"),
         "matrix:"},
        {"\\artwork(art){" RECT "}\n\\story(s,through:[f]){x}\n" BODY(
             "\\frame(f,x:1in,y:1in,width:2in,height:2in,mask:art)"),
         "mask:art"},
        {BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,scale:50%)"), "scale:50%"},
        {BODY("\\image(\"r.png\",x:0in,y:0in,width:1in,origin:(x:0in,y:0in))"), "origin:"},
    };

    for (size_t i = 0; i < sizeof(leaf_effects) / sizeof(leaf_effects[0]); ++i)
    {
        CHECK(graph_refuses(leaf_effects[i].source, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, leaf_effects[i].field));
    }
    /* Negative coordinates: every object, a frame too, may start off the page. */
    doc d;
    CHECK(ready_doc(&d, BODY("\\rectangle(x:-1in,y:-2in,width:1in,height:1in," COLOR ")")));
    doc_close(&d);
    CHECK(ready_doc(
        &d, "\\story(s,through:[f]){x}\n" BODY("\\frame(f,x:-1in,y:-0.5in,width:2in,height:1in)")));
    CHECK(d.view.frame_count == 1 &&
          litryn_publishing_frame_at(d.view.order, 0)
              .definition->lengths[LITRYN_PUBLISHING_X]
              .absolute.negative &&
          litryn_publishing_frame_at(d.view.order, 0)
              .definition->lengths[LITRYN_PUBLISHING_Y]
              .absolute.negative);
    doc_close(&d);
    /* An unused shape or artwork is valid, and paints nothing, places nothing. */
    CHECK(ready_doc(&d, SHAPE_R "\\artwork(a){" RECT "}\n"));
    CHECK(!d.view.page_count && d.view.shape_count == 1 && d.view.owner_count == 1 &&
          !d.view.layer_count && d.view.graphics[0].page == SIZE_MAX);
    doc_close(&d);
    /* Depth counts tree levels, leaves included: fifteen groups and a leaf are sixteen. */
    char nested[2048] = PAGE "{";
    for (size_t i = 0; i < 15; ++i)
    {
        strcat(nested, "\\group{");
    }
    strcat(nested, RECT);
    for (size_t i = 0; i < 15; ++i)
    {
        strcat(nested, "}");
    }
    strcat(nested, "}\n");
    CHECK(ready_doc(&d, nested));
    doc_close(&d);
    char past[2048] = PAGE "{";
    for (size_t i = 0; i < 16; ++i)
    {
        strcat(past, "\\group{");
    }
    strcat(past, RECT);
    for (size_t i = 0; i < 16; ++i)
    {
        strcat(past, "}");
    }
    strcat(past, "}\n");
    /* Located at the sixteenth group, the one holding the leaf. */
    CHECK(graph_refuses(past, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_GROUP_DEPTH,
                        "\\group{\\rectangle"));
    /* Allocation failure in building all of it leaves nothing. */
    static const char whole_model[] =
        "\\document(layers:[art,notes],default-layer:art,"
        "non-printing:[notes])\n" SHAPE_R "\\let(cut:\\subtract{\\o "
        "\\rectangle(width:0.5in,height:0.5in)})\n"
        "\\artwork(art){\\image(\"r.png\",x:0in,y:0in,width:1in)}\n"
        "\\artwork(band){" RECT "}\n"
        "\\paginate(f,decorations:[band]){x\n\n\\page(w){" RECT
        "}\n}\n" BODY("\\group(x:1in,y:1in,rotation:-30deg,scale:50%,clip:cut,mask:art,"
                      "opacity:50%){\\cut(" COLOR ")\\union(x:1in,stroke:(r:1,g:2,b:3)){\\o "
                      "\\cut(y:1in)}"
                      "\\group(width:1in,height:1in,fit:contain,clip:bounds){"
                      "\\image(\"r.png\",x:0in,y:0in)}}"
                      "\\group(layer:notes){" RECT "}");
    CHECK(ready_doc(&d, whole_model));
    test_allocator_state memory = {0};
    litryn_publishing_report counted = {0};
    litryn_library_bank *bank = NULL;
    CHECK(litryn_library_bank_create(litryn_allocator_system(), &bank) == LITRYN_OK);
    supply_pictures(bank);
    CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), d.source, ID, d.authored,
                                            NULL, bank, &counted) == LITRYN_OK &&
          counted.result);
    litryn_publishing_report_destroy(&counted);
    const size_t attempts = memory.attempts;
    CHECK(!memory.live_count);
    for (size_t i = 1; i <= attempts; ++i)
    {
        memory.fail_on_attempt = memory.attempts + i;
        litryn_publishing_report sentinel = {.outcome = LITRYN_PUBLISHING_CYCLE};
        CHECK(litryn_publishing_build_libraries(test_allocator_make(&memory), d.source, ID,
                                                d.authored, NULL, bank,
                                                &sentinel) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(!sentinel.result && sentinel.outcome == LITRYN_PUBLISHING_CYCLE &&
              !memory.live_count && !memory.metadata_error);
        memory.fail_on_attempt = 0;
    }
    litryn_library_bank_destroy(bank);
    doc_close(&d);
    puts("PASS graph admission: cycles, references, duplicates, every range and form, OOM");
    return true;
}

static const litryn_publishing_node *node_named(const doc *d, const char *id)
{
    for (size_t i = 0; i < d->view.node_count; ++i)
    {
        if (!strcmp(d->view.nodes[i].id, id))
        {
            return &d->view.nodes[i];
        }
    }
    return NULL;
}

/* The k-th group, image or drawn shape, in source order. */
static const litryn_publishing_node *kind_at(const doc *d, litryn_publishing_node_kind kind,
                                             size_t k)
{
    for (size_t i = 0; i < d->view.node_count; ++i)
    {
        if (d->view.nodes[i].kind == kind && !k--)
        {
            return &d->view.nodes[i];
        }
    }
    return NULL;
}

static const litryn_publishing_node *group_at(const doc *d, size_t k)
{
    return kind_at(d, LITRYN_PUBLISHING_NODE_GROUP, k);
}

static const litryn_publishing_node *leaf_at(const doc *d, size_t k)
{
    return kind_at(d, LITRYN_PUBLISHING_NODE_GRAPHIC, k);
}

static const litryn_publishing_effect *group_effect_at(const doc *d, size_t k)
{
    return litryn_publishing_node_effect(&d->view, group_at(d, k));
}

static const litryn_publishing_effect *leaf_effect_at(const doc *d, size_t k)
{
    return litryn_publishing_node_effect(&d->view, leaf_at(d, k));
}

static bool map_is(const litryn_affine *m, int64_t a, int64_t b, int64_t c, int64_t d, int64_t e,
                   int64_t f)
{
    if (m->a != a || m->b != b || m->c != c || m->d != d || m->e != e || m->f != f)
    {
        fprintf(stderr,
                "map %lld %lld %lld %lld %lld %lld, expected %lld %lld %lld %lld %lld %lld\n",
                (long long)m->a, (long long)m->b, (long long)m->c, (long long)m->d, (long long)m->e,
                (long long)m->f, (long long)a, (long long)b, (long long)c, (long long)d,
                (long long)e, (long long)f);
        return false;
    }
    return true;
}

/* parent = T(x, y) * T(origin) * R(rotation) * S(scale) * T(-origin) * local. The source turns
 * counter-clockwise; on a page whose y grows downward the row keeps the clockwise turn, so a
 * source `rotation: -t` gives x' = cos x - sin y and y' = sin x + cos y with t its angle. */
static bool matrices(void)
{
    doc d;
    /* Groups 0 to 10, in source order: a shift; a quarter turn about (1/2, 1/2), then a shift,
     * so (0,0) goes to (1,0)+(1,2); half, back and full turns; an outer shift, then a doubling
     * about (1,1), together a plain doubling, inside which a half inch shift is a whole inch on
     * the page; and three neutral levels that change nothing, in any position. */
    CHECK(
        ready_doc(&d, BODY("\\group(x:1in,y:2in){" RECT "}"
                           "\\group(x:1in,y:2in,rotation:-90deg,origin:(x:0.5in,y:0.5in)){" RECT "}"
                           "\\group(rotation:-180deg){" RECT "}"
                           "\\group(rotation:90deg){" RECT "}"
                           "\\group(rotation:-360deg,scale:(x:50%,y:200%)){" RECT "}"
                           "\\group(x:1in,y:1in){\\group(scale:200%,origin:(x:1in,y:1in)){"
                           "\\group(x:0.5in,y:0in){" RECT "}}}"
                           "\\group{\\group(x:3in){\\group{" RECT "}}}")));
    const int64_t I = INCH;
    CHECK(map_is(&group_at(&d, 0)->world, I, 0, 0, I, I, 2 * I));
    CHECK(map_is(&leaf_at(&d, 0)->world, I, 0, 0, I, I, 2 * I));
    /* R(90) maps (x, y) to (-y, x). T(.5,.5) R T(-.5,-.5) takes (0,0) to (.5,.5)+(.5,-.5) = (1,0).
     */
    CHECK(map_is(&group_at(&d, 1)->world, 0, I, -I, 0, 2 * I, 2 * I));
    CHECK(map_is(&group_at(&d, 2)->world, -I, 0, 0, -I, 0, 0));
    CHECK(map_is(&group_at(&d, 3)->world, 0, -I, I, 0, 0, 0));
    CHECK(map_is(&group_at(&d, 4)->world, I / 2, 0, 0, 2 * I, 0, 0));
    CHECK(map_is(&group_at(&d, 5)->world, I, 0, 0, I, I, I));
    CHECK(map_is(&group_effect_at(&d, 6)->matrix, 2 * I, 0, 0, 2 * I, -I, -I));
    CHECK(map_is(&group_at(&d, 6)->world, 2 * I, 0, 0, 2 * I, 0, 0));
    CHECK(map_is(&group_effect_at(&d, 7)->matrix, I, 0, 0, I, I / 2, 0));
    CHECK(map_is(&group_at(&d, 7)->world, 2 * I, 0, 0, 2 * I, I, 0));
    CHECK(map_is(&leaf_at(&d, 5)->world, 2 * I, 0, 0, 2 * I, I, 0));
    CHECK(map_is(&group_at(&d, 8)->world, I, 0, 0, I, 0, 0));
    CHECK(litryn_publishing_effect_is_neutral(group_effect_at(&d, 8)));
    CHECK(litryn_publishing_effect_is_translation(group_effect_at(&d, 9)));
    CHECK(!litryn_publishing_effect_is_neutral(group_effect_at(&d, 9)));
    CHECK(map_is(&leaf_at(&d, 6)->world, I, 0, 0, I, 3 * I, 0));
    CHECK(!litryn_publishing_effect_is_translation(group_effect_at(&d, 1)));
    doc_close(&d);
    /* Thirty degrees: the sine is one half, and the cosine sqrt(3)/2 rounded to Q31.32. Clockwise
     * on the page is a negative source turn; a plain number is degrees too. */
    CHECK(ready_doc(&d, BODY("\\group(rotation:-30deg){" RECT "}")));
    const litryn_affine *m = &group_at(&d, 0)->world;
    const int64_t cosine = INT64_C(3719550787);
    CHECK(map_is(m, cosine, I / 2, -I / 2, cosine, 0, 0));
    doc_close(&d);
    /* Counter-clockwise on the y-down page: (1, 0) goes to (cos, -sin), up the page. */
    CHECK(ready_doc(&d, BODY("\\group(rotation:30deg){" RECT "}")));
    CHECK(map_is(&group_at(&d, 0)->world, cosine, -I / 2, I / 2, cosine, 0, 0));
    doc_close(&d);
    /* Opacity reaches its fixed form exactly; 100% is exactly one. */
    CHECK(ready_doc(&d, BODY("\\group(opacity:25%){" RECT "}"
                             "\\group(opacity:100%){" RECT "}")));
    CHECK(group_effect_at(&d, 0)->opacity_fixed == I / 4);
    CHECK(group_effect_at(&d, 1)->opacity_fixed == I);
    doc_close(&d);
    puts("PASS nested transforms: world and local matrices against hand values");
    return true;
}

/* Where an image lands on its page: its own rectangle through its world, within `tolerance`
 * Q31.32 units: a fit scales the one rounding of the image's own exact size. */
static bool lands(const doc *d, size_t k, int64_t x0, int64_t y0, int64_t x1, int64_t y1,
                  int64_t tolerance)
{
    const litryn_publishing_node *n = kind_at(d, LITRYN_PUBLISHING_NODE_IMAGE, k);
    const litryn_publishing_image *image = &d->view.images[n->object];
    litryn_publishing_image_box own;
    CHECK(litryn_publishing_image_materialize(image, &d->view.resources[image->resource], &own) ==
          LITRYN_OK);
    int64_t c[4];
    CHECK(litryn_affine_apply(&n->world, own.image[0], own.image[1], &c[0], &c[1]) == LITRYN_OK);
    CHECK(litryn_affine_apply(&n->world, own.image[2], own.image[3], &c[2], &c[3]) == LITRYN_OK);
    const int64_t want[4] = {x0, y0, x1, y1};
    for (size_t i = 0; i < 4; ++i)
    {
        if (c[i] - want[i] > tolerance || want[i] - c[i] > tolerance)
        {
            fprintf(stderr, "image %zu corner %zu at %lld, expected %lld\n", k, i, (long long)c[i],
                    (long long)want[i]);
            return false;
        }
    }
    return true;
}

/* The fitting example of PUBLISHING "Images: file, natural size, fitting and cropping", spelled in
 * source and placed from a real graph: a 1000 by 500 pixel image fitted by its group into 300 by
 * 300. */
static bool placement_from_source(void)
{
    doc d;
    /* Images 0 to 5: contained, covered, in a corner, far, cropped and round. */
#define FITTED(fit) "\\group(width:300in,height:300in," fit "){\\image(\"r.png\",x:0in,y:0in)}"
    CHECK(ready_doc(
        &d, BODY(FITTED("fit:contain") FITTED("fit:cover") FITTED(
                "fit:contain,content-align:top-left") FITTED("fit:cover,content-align:bottom-right")
                 /* A crop: the 8 by 6 image 4in wide at (1in, 1.5in), seen through 2in square. */
                 "\\group(x:2in,y:2in,width:2in,height:2in,clip:bounds){"
                 "\\image(\"s.png\",x:-1in,y:-0.5in,width:4in)}"
                 "\\group(clip:\\ellipse(width:1in,height:1in)){"
                 "\\image(\"s.png\",x:0in,y:0in,height:1in)}")));
#undef FITTED
    const int64_t I = INCH;
    /* Contained, the width is 300 and the height 150; a fit never clips. 1000/72in rounds once
     * to Q31.32, which a scale of 21.6 or 43.2 carries: at most 22 units, 5 nanoinches. */
    CHECK(lands(&d, 0, 0, 75 * I, 300 * I, 225 * I, 24));
    CHECK(lands(&d, 1, -150 * I, 0, 450 * I, 300 * I, 46));
    CHECK(lands(&d, 2, 0, 0, 300 * I, 150 * I, 24));
    CHECK(lands(&d, 3, -300 * I, 0, 300 * I, 300 * I, 46));
    CHECK(lands(&d, 4, I, 3 * I / 2, 5 * I, 9 * I / 2, 2));
    /* Height 1in: 4/3in wide in the image's 8 by 6 aspect. */
    litryn_layout_unit wide;
    CHECK(litryn_layout_scale_ratio(I, 4, 3, &wide) == LITRYN_OK);
    CHECK(lands(&d, 5, 0, 0, wide, I, 2));
    doc_close(&d);
    puts("PASS placement from source: contain and cover of 1000x500 in 300x300, align and crop");
    return true;
}

static bool translate_actions(void)
{
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "group:0", NULL);
    t.q.dx = length_of(1, 2, false);
    t.q.dy = length_of(1, 4, true);
    /* A neutral group moves each leaf exactly once, through nested neutral levels. */
    CHECK(plan_is(
        PAGE "{\n  \\group{\n    " RECT "\n    \\group{\n      " RECT "\n    }\n  }\n}\n", &t.q,
        PAGE "{\n  \\group{\n    "
             "\\rectangle(x:1.5in,y:0.75in,width:1in,height:1in," COLOR ")\n    \\group{\n      "
             "\\rectangle(x:1.5in,y:0.75in,width:1in,height:1in," COLOR ")\n    }\n  }\n}\n",
        NULL));
    /* An effectful group writes only its x and y, and its children stay in its coordinates. */
    CHECK(plan_is(PAGE "{\n  \\group(opacity:50%){\n    " RECT "\n  }\n}\n", &t.q,
                  PAGE "{\n  \\group(x:36pt,y:-18pt,opacity:50%){\n    " RECT "\n  }\n}\n", NULL));
    t.q.compact = true;
    CHECK(plan_is(PAGE "{\n  \\group(opacity:50%){\n    " RECT "\n  }\n}\n", &t.q,
                  PAGE "{\n  \\group(x:36pt,y:-18pt,opacity:50%){\n    " RECT "\n  }\n}\n", NULL));
    t.q.compact = false;
    /* An x and y already written are added to, each in place and in its own unit. */
    CHECK(plan_is(PAGE "{\\group(x:1in,y:1in,rotation:-90deg){" RECT "}}\n", &t.q,
                  PAGE "{\\group(x:1.5in,y:0.75in,rotation:-90deg){" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group(x:10mm,y:1in,rotation:-90deg){" RECT "}}\n", &t.q,
                  PAGE "{\\group(x:22.7mm,y:0.75in,rotation:-90deg){" RECT "}}\n", NULL));
    /* Only one written: it is added to, and the other gains its place, in one edit with it
     * when it is first in the list: `x` before `y` either way. */
    CHECK(plan_is(PAGE "{\\group(y:1in,rotation:-90deg){" RECT "}}\n", &t.q,
                  PAGE "{\\group(x:0.5in,y:0.75in,rotation:-90deg){" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group(x:1in,rotation:-90deg){" RECT "}}\n", &t.q,
                  PAGE "{\\group(x:1.5in,y:-0.25in,rotation:-90deg){" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group(rotation:-90deg,x:1in){" RECT "}}\n", &t.q,
                  PAGE "{\\group(rotation:-90deg,x:1.5in,y:-0.25in){" RECT "}}\n", NULL));
    /* Inside a neutral group the descent stops at the first effect: nothing moves twice. */
    CHECK(plan_is(PAGE "{\\group{" RECT "\\group(scale:50%){" RECT "}}}\n", &t.q,
                  PAGE "{\\group{\\rectangle(x:1.5in,y:0.75in,width:1in,"
                       "height:1in," COLOR ")\\group(x:36pt,y:-18pt,"
                       "scale:50%){" RECT "}}}\n",
                  NULL));
    /* A turned group moves in its parent's coordinates by its own x and y; its leaf's x and y,
     * inside the rotation, would move it along the turned axes. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "group:0", NULL);
    t.q.dx = length_of(1, 2, false);
    t.q.dy = length_of(1, 4, true);
    CHECK(plan_is(PAGE "{\\group(rotation:-30deg){" RECT "}}\n", &t.q,
                  PAGE "{\\group(x:36pt,y:-18pt,rotation:-30deg){" RECT "}}\n", NULL));
    /* A use without a name is addressed by its node, and moves by its own x and y. */
    {
#define ART "\\artwork(art){" RECT "}\n"
        tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "#1", NULL);
        t.q.dx = length_of(1, 2, false);
        t.q.dy = length_of(0, 1, false);
        CHECK(plan_is(ART PAGE "{\\art(x:1in,y:1in)}\n", &t.q, ART PAGE "{\\art(x:1.5in,y:1in)}\n",
                      NULL));
        CHECK(plan_is(ART PAGE "{\\art(x:1in)}\n", &t.q, ART PAGE "{\\art(x:1.5in)}\n", NULL));
        CHECK(plan_is(ART PAGE "{\\art}\n", &t.q, ART PAGE "{\\art(x: 36pt)}\n", NULL));
        CHECK(plan_is(ART PAGE "{\\art{Text}}\n", &t.q, ART PAGE "{\\art(x: 36pt){Text}}\n", NULL));
        /* It has no name to change. */
        tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "#1", NULL);
        snprintf(t.name, sizeof(t.name), "named");
        CHECK(
            plan_refuses(ART PAGE "{\\art(x:1in)}\n", &t.q, LITRYN_PUBLISHING_TREE_DERIVED, NULL));
#undef ART
    }
    /* An image moves behind its group's window: x and y only, never its size or the box. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "image:0", NULL);
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(1, 2, false);
    CHECK(plan_is(BODY("\\group(x:1.5in,y:1.5in,width:1in,height:1in,clip:bounds){"
                       "\\image(\"r.png\",x:-0.5in,y:-0.5in,width:2in)}"),
                  &t.q,
                  BODY("\\group(x:1.5in,y:1.5in,width:1in,height:1in,clip:bounds){"
                       "\\image(\"r.png\",x:0.5in,y:0in,width:2in)}"),
                  NULL));
    /* With no place written it takes one after its file's name. */
    CHECK(plan_is(BODY("\\image(\"r.png\",width:2in)"), &t.q,
                  BODY("\\image(\"r.png\",x:1in,y:0.5in,width:2in)"), NULL));
    /* A group with a named clip moves as one, by its own x and y: the shape, in its
     * coordinates, goes with it unedited. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "group:0", NULL);
    t.q.dx = length_of(1, 1, false);
    CHECK(plan_is(SHAPE_R BODY("\\group{" RECT "\\group(clip:o){"
                               "\\image(\"r.png\",x:1in,y:1in,"
                               "width:2in)}}"),
                  &t.q,
                  SHAPE_R BODY("\\group{\\rectangle(x:2in,y:1in,"
                               "width:1in,height:1in," COLOR ")\\group(x:72pt,"
                               "clip:o){\\image(\"r.png\",x:1in,y:1in,width:2in)}}"),
                  NULL));
    /* A drawn outline with no written x gains one: the omitted default is zero. One with no
     * options at all, a declared outline's or a boolean's, gains a list of its own. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", NULL);
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(2, 1, false);
    CHECK(plan_is(SHAPE_R BODY("\\o(" COLOR ")"), &t.q,
                  SHAPE_R BODY("\\o(x:72pt,y:144pt," COLOR ")"), NULL));
    CHECK(plan_is(SHAPE_R BODY("\\o"), &t.q, SHAPE_R BODY("\\o(x: 72pt, y: 144pt)"), NULL));
    CHECK(plan_is(SHAPE_R BODY("\\union{\\o \\o(x:1in)}"), &t.q,
                  SHAPE_R BODY("\\union(x: 72pt, y: 144pt){\\o \\o(x:1in)}"), NULL));
    /* Comments in values refuse; one invalid member refuses the whole selection. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", NULL);
    t.q.dx = length_of(1, 1, false);
    CHECK(plan_refuses(BODY("\\rectangle(x:1in\n-- c\n+ 0in,y:1in,width:1in,"
                            "height:1in," COLOR ")"),
                       &t.q, LITRYN_PUBLISHING_TREE_COMMENT, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", "f");
    t.q.dx = length_of(2, 1, true);
    CHECK(plan_refuses("\\story(s,through:[f]){x}\n" BODY(RECT TEXT_FRAME("f")), &t.q,
                       LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    puts("PASS translate: neutral leaves once, effects by x and y, clips with images, refusals");
    return true;
}

/* A gesture's lengths go to whole steps of the unit of each call it moves, one unit's together so
 * that they keep their distance; a copy is written where it is dragged; a crop's window and its
 * image keep to the steps of their units; and an object carried onto its page goes at least as far
 * as asked. */
static bool gesture_lengths(void)
{
#define AT(x) "\\rectangle(x:" x ",y:1in,width:1in,height:1in," COLOR ")"
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", "shape:1");
    t.q.dx = length_of(49, 500, false);
    t.q.given = LITRYN_FORM_DRAGGED;
    CHECK(plan_is(BODY(AT("1in") AT("1.255in")), &t.q, BODY(AT("1.1in") AT("1.355in")), NULL));
    CHECK(plan_is(BODY(AT("1in") AT("10mm")), &t.q, BODY(AT("1.1in") AT("12.5mm")), NULL));
    /* An axis it does not move is not written, whatever stands there. */
    CHECK(plan_is(BODY(AT("1in / 7") AT("2in")), &t.q, BODY(AT("0.24in") AT("2.1in")), NULL));
    t.q.dy = t.q.dx;
    t.q.dx = length_of(0, 1, false);
    CHECK(plan_is(BODY(AT("1in / 7") AT("10mm")), &t.q,
                  BODY("\\rectangle(x:1in / 7,y:1.1in,width:1in,height:1in," COLOR
                       ")\\rectangle(x:10mm,y:1.1in,width:1in,height:1in," COLOR ")"),
                  NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", "shape:1");
    t.q.dx = length_of(1, 64, false);
    t.q.given = LITRYN_FORM_NUDGED;
    CHECK(plan_is(BODY(AT("1.255in") AT("2in")), &t.q, BODY(AT("1.275in") AT("2.02in")), NULL));
    CHECK(plan_is(BODY(AT("90pt") AT("90.5pt")), &t.q, BODY(AT("91pt") AT("91.5pt")), NULL));

    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", NULL);
    t.q.dx = length_of(1, 3, false);
    t.q.given = LITRYN_FORM_REACHED;
    CHECK(plan_is(BODY(AT("-1in")), &t.q, BODY(AT("-0.66in")), NULL));
    CHECK(plan_is(BODY(AT("-10mm")), &t.q, BODY(AT("-1.5mm")), NULL));
    t.q.dx = length_of(1, 3, true);
    CHECK(plan_is(BODY(AT("7in")), &t.q, BODY(AT("6.66in")), NULL));

    tree_init(&t, LITRYN_PUBLISHING_TREE_COPY, "shape:0", NULL);
    t.q.dx = length_of(49, 500, false);
    t.q.given = LITRYN_FORM_DRAGGED;
    CHECK(plan_is(PAGE "{\n  " AT("1in") "\n}\n", &t.q,
                  PAGE "{\n  " AT("1in") "\n  " AT("1.1in") "\n}\n", NULL));
#undef AT
    /* The crop handles drawn in by 0.098in and 0.049in. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_CROP, "image:0", NULL);
    t.q.dx = length_of(549, 500, false);
    t.q.dy = length_of(1049, 1000, false);
    t.q.width = length_of(1951, 500, false);
    t.q.height = length_of(2951, 1000, false);
    t.q.placed[0] = t.q.placed[1] = length_of(1, 1, false);
    t.q.placed[2] = length_of(4, 1, false);
    t.q.given = LITRYN_FORM_DRAGGED;
    CHECK(plan_is(BODY("\\image(\"s.png\",x:1in,y:1in,width:4in)"), &t.q,
                  BODY("\\group(x: 1.1in, y: 1.05in, width: 3.9in, height: 2.95in, clip: bounds){"
                       "\\image(\"s.png\",x:-0.1in,y:-0.05in,width:4in)}"),
                  NULL));
    /* No other request takes one. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "group:0", NULL);
    t.q.given = LITRYN_FORM_DRAGGED;
    CHECK(plan_refuses(BODY("\\group{" RECT "}"), &t.q, LITRYN_PUBLISHING_TREE_ACCEPTED, NULL));
    puts("PASS gesture lengths: together, copied, cropped, carried onto the page");
    return true;
}

static bool ungroup_actions(void)
{
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "group:0", NULL);
    /* Neutral: the children replace it at its indentation, otherwise unchanged. */
    CHECK(plan_is(PAGE "{\n  \\group{\n    " RECT "\n    " RECT "\n  }\n}\n", &t.q,
                  PAGE "{\n  " RECT "\n  " RECT "\n}\n", NULL));
    /* Translate only: the translation distributes to the children, exactly: a third of an inch
     * and one, no short decimal of an inch, are points. */
    CHECK(plan_is(PAGE "{\n  \\group(x:1in/3,y:-1in){\n    " RECT "\n  }\n}\n", &t.q,
                  PAGE "{\n  \\rectangle(x:96pt,y:0in,width:1in,height:1in," COLOR ")\n}\n", NULL));
    /* Through a neutral child to its leaf, and onto an effectful child's own x and y. */
    CHECK(plan_is(PAGE "{\n  \\group(x:1in,y:0in){\n    "
                       "\\group{" RECT "}\n    \\group(rotation:-90deg){" RECT "}\n  }\n}\n",
                  &t.q,
                  PAGE "{\n  \\group{\\rectangle(x:2in,y:1in,width:1in,"
                       "height:1in," COLOR ")}\n  \\group(x:72pt,"
                       "rotation:-90deg){" RECT "}\n}\n",
                  NULL));
    /* A frame may not be carried below zero: nothing moves. */
    CHECK(plan_refuses(
        "\\story(s,through:[f]){x}\n" BODY("\\group(x:-2in,y:0in){" TEXT_FRAME("f") "}"), &t.q,
        LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    /* Its meaning has no flat form. */
    const char *const effects[] = {"rotation:10deg", "scale:50%",
                                   "clip:\\rectangle(x:0in,y:0in,width:1in,height:1in)", "mask:art",
                                   "opacity:50%"};
    for (size_t i = 0; i < sizeof(effects) / sizeof(effects[0]); ++i)
    {
        char source[512];
        snprintf(source, sizeof(source), "\\artwork(art){" RECT "}\n" BODY("\\group(%s){" RECT "}"),
                 effects[i]);
        CHECK(plan_refuses(source, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    }
    /* A comment in the group's own header refuses rather than vanish. */
    CHECK(plan_refuses(PAGE "{\n  \\group(x:0in\n-- c\n){\n    " RECT "\n  }\n}\n", &t.q,
                       LITRYN_PUBLISHING_TREE_COMMENT, NULL));
    puts("PASS ungroup: neutral unchanged, translation distributed, effects refused");
    return true;
}

/* The lines a group holds go two spaces deeper with it and come back with Ungroup: those of a
 * declaration written over several, a comment's and a nested group's too, each keeping its place
 * among them. A line that starts inside a string's or a literal group's data stays as it is, and
 * so do the bytes of a line with other things before them. */
static bool grouped_lines_move(void)
{
#define WRAPPED \
    "\\rectangle(\n    x: 1in, y: 1in,\n      width: 1in, height: 1in, " \
    "fill: (r: 200, g: 30, b: 40)\n  )"
#define DEEPER \
    "\\rectangle(\n      x: 1in, y: 1in,\n        width: 1in, height: 1in, " \
    "fill: (r: 200, g: 30, b: 40)\n    )"
#define TOLD "\\image(\"r.png\", x: 3in, y: 1in, width: 1in, alt: [[Two\n    lines]])"
#define OWN(indent) \
    "\\frame(x: 1in, y: 3in, width: 2in, height: 1in){\n" indent "  Its own text.\n\n" indent \
    "  \\verbatim{one\n    two}\n" indent "}"
    static const char flat[] = PAGE "{\n  " WRAPPED "\n  -- Between.\n  " TOLD "\n\n  \\group{\n"
                                    "    " RECT "\n  }\n  " OWN("  ") "\n  " RECT "\n}\n";
    static const char grouped[] =
        PAGE "{\n  \\group{\n    " DEEPER "\n    -- Between.\n    " TOLD "\n\n    \\group{\n"
             "      " RECT "\n    }\n    " OWN("    ") "\n  }\n  " RECT "\n}\n";
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_GROUP, "#0", "#1");
    strcpy(t.ids[2], "#2");
    strcpy(t.ids[3], "#4");
    t.q.count = 4;
    CHECK(plan_is(flat, &t.q, grouped, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "#0", NULL);
    CHECK(plan_is(grouped, &t.q, flat, NULL));
    /* Tabs, and children not indented past their group: they stand where it stood. */
    CHECK(plan_is(PAGE "{\n\t\\group{\n\t\t" RECT "\n\t\t" RECT "\n\t}\n}\n", &t.q,
                  PAGE "{\n\t" RECT "\n\t" RECT "\n}\n", NULL));
    CHECK(plan_is(PAGE "{\n    \\group{\n\t" RECT "\n\t" RECT "\n    }\n}\n", &t.q,
                  PAGE "{\n    " RECT "\n    " RECT "\n}\n", NULL));
    /* The first beside the group's brace, and a group in the middle of a line. */
    CHECK(plan_is(PAGE "{\n  \\group{" RECT "\n    " RECT "\n  }\n}\n", &t.q,
                  PAGE "{\n  " RECT "\n  " RECT "\n}\n", NULL));
    CHECK(plan_is(PAGE "{\\group{\n    " RECT "\n    " RECT "\n  }}\n", &t.q,
                  PAGE "{" RECT "\n    " RECT "}\n", NULL));
    /* A group written round one object for its opacity, say, is written so too. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSFORM, "#0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = (litryn_quantity_rational){1, 2, false};
    CHECK(plan_is(PAGE "{\n  " WRAPPED "\n}\n", &t.q,
                  PAGE "{\n  \\group(opacity: 50%){\n    " DEEPER "\n  }\n}\n", NULL));
#undef WRAPPED
#undef DEEPER
#undef TOLD
#undef OWN
    puts("PASS a group's lines move in and out with it, data keeps its bytes");
    return true;
}

static bool reparent_actions(void)
{
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:1", NULL);
    strcpy(t.target, "group:0");
    /* Into a space shifted by (1, 2): b's x and y lose exactly that. */
    CHECK(plan_is(PAGE "{\n  \\group(x:1in,y:2in){\n    " RECT "\n  }\n  " RECT "\n}\n", &t.q,
                  PAGE "{\n  \\group(x:1in,y:2in){\n    " RECT
                       "\n    \\rectangle(x:0in,y:-1in,width:1in,height:1in," COLOR ")\n  }\n}\n",
                  NULL));
    /* Out of it: a gains exactly that. Comments in the moved bytes stay. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:0", NULL);
    CHECK(plan_is(PAGE "{\n  \\group(x:1in,y:2in){\n    " RECT "\n    " RECT "\n  }\n}\n", &t.q,
                  PAGE "{\n  \\group(x:1in,y:2in){\n    " RECT
                       "\n  }\n  \\rectangle(x:2in,y:3in,width:1in,height:1in," COLOR ")\n}\n",
                  NULL));
    /* Between two shifted spaces: the difference, and only it. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:0", NULL);
    strcpy(t.target, "group:1");
    CHECK(plan_is(PAGE "{\n  \\group(x:1in,y:2in){\n    " RECT
                       "\n  }\n  \\group(x:0.5in,y:2in){\n    " RECT "\n  }\n}\n",
                  &t.q,
                  PAGE "{\n  \\group(x:1in,y:2in){\n  }\n  "
                       "\\group(x:0.5in,y:2in){\n    " RECT
                       "\n    \\rectangle(x:1.5in,y:1in,width:1in,height:1in," COLOR ")\n  }\n}\n",
                  NULL));
    /* Equal spaces rewrite nothing. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:1", NULL);
    strcpy(t.target, "group:0");
    CHECK(plan_is(PAGE "{\n  \\group{\n    " RECT "\n  }\n  " RECT "\n}\n", &t.q,
                  PAGE "{\n  \\group{\n    " RECT "\n    " RECT "\n  }\n}\n", NULL));
    /* A group with a named clip moves as one: the shape stays in its coordinates. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "group:1", NULL);
    strcpy(t.target, "group:0");
    CHECK(plan_is(SHAPE_R BODY("\\group(x:1in,y:0in){" RECT "}"
                               "\\group(clip:o){"
                               "\\image(\"r.png\",x:1in,"
                               "y:1in,width:2in)}"),
                  &t.q,
                  SHAPE_R BODY("\\group(x:1in,y:0in){" RECT
                               "\\group(x:-72pt,clip:o){\\image(\"r.png\","
                               "x:1in,y:1in,width:2in)}}"),
                  NULL));
    puts("PASS reparent: exact translation across spaces, atomic");
    return true;
}

static litryn_quantity_rational ratio_of(litryn_u64 n, litryn_u64 d)
{
    return (litryn_quantity_rational){n, d, false};
}

/* A name exceeding the spelling's inline storage, after a subject, as one
 * allocation-atomic insertion. Only the name changes on a subsequent choice. */
static bool object_style_actions(void)
{
#define LONG_STYLE \
    "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz" \
    "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz"
#define STYLES "\\style(" LONG_STYLE ",wrap:bounds)\n\\style(around,wrap:bounds)\n"
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "image:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_STYLE;
    t.q.name = LONG_STYLE;
    CHECK(plan_is(STYLES BODY("\\image(\"r.png\", x:1in,y:1in,width:2in)"), &t.q,
                  STYLES BODY("\\image(\"r.png\", style: " LONG_STYLE ", x:1in,y:1in,width:2in)"),
                  NULL));
    t.q.name = "around";
    CHECK(plan_is(STYLES BODY("\\image(\"r.png\", style : " LONG_STYLE "  , width:2in)"), &t.q,
                  STYLES BODY("\\image(\"r.png\", style : around  , width:2in)"), NULL));
    t.q.name = "unknown";
    CHECK(plan_refuses(STYLES BODY("\\image(\"r.png\", width:2in)"), &t.q,
                       LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    t.q.name = "";
    t.q.clear = true;
    CHECK(plan_is(STYLES BODY("\\image(\"r.png\", width:2in, style:around)"), &t.q,
                  STYLES BODY("\\image(\"r.png\", width:2in)"), NULL));
#undef STYLES
#undef LONG_STYLE
    return true;
}

static bool image_alt_actions(void)
{
#define IMAGE_ALT(opts) BODY("\\image(\"r.png\"," opts " x:1in,y:1in,width:2in)")
    CHECK(graph_refuses(IMAGE_ALT(" alt: \"A\\u{0}B\","), LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_IMAGE_ALT, "\"A\\u{0}B\""));
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "image:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ALT;
    t.q.name = "A \"pier\"";
    CHECK(plan_is(IMAGE_ALT(""), &t.q, IMAGE_ALT(" alt: \"A \\\"pier\\\"\","), NULL));
    t.q.name = "";
    CHECK(plan_is(IMAGE_ALT(" alt : \"A pier\" ,"), &t.q, IMAGE_ALT(" alt : \"\" ,"), NULL));
    t.q.clear = true;
    CHECK(plan_is(IMAGE_ALT(" alt: \"\","), &t.q, IMAGE_ALT(""), NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ALT;
    t.q.name = "A pier";
    CHECK(plan_refuses(SHAPE_R BODY("\\group{" RECT "}"), &t.q, LITRYN_PUBLISHING_TREE_DERIVED,
                       NULL));
#undef IMAGE_ALT
    return true;
}

static bool frame_wrap_actions(void)
{
#define WRAP_FRAME(opts) BODY("\\frame(f," opts " x:1in,y:1in,width:2in,height:2in){Some text}")
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "f", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_WRAP_IGNORE;
    CHECK(plan_is(WRAP_FRAME(""), &t.q, WRAP_FRAME(" wrap-ignore: true,"), NULL));
    CHECK(plan_is(WRAP_FRAME(" wrap-ignore : false ,"), &t.q, WRAP_FRAME(" wrap-ignore : true ,"),
                  NULL));
    t.q.clear = true;
    CHECK(plan_is(WRAP_FRAME(" wrap-ignore: true,"), &t.q, WRAP_FRAME(""), NULL));
#undef WRAP_FRAME
    return true;
}

static bool set_actions(void)
{
    static const char plain[] = "\\artwork(art){" RECT "}\n" SHAPE_R BODY("\\group{" RECT "}");
/* Into a group with no options, a set field is a list of its own. */
#define PLAIN_WITH(field) "\\artwork(art){" RECT "}\n" SHAPE_R BODY("\\group(" field "){" RECT "}")
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_POSITION;
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(5, 2, true);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("x: 72pt, y: -180pt"), NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ORIGIN;
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("origin: (x: 72pt, y: -180pt)"), NULL));
    /* A turn is the source's: counter-clockwise degrees, kept clockwise in the row. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROTATION;
    t.q.ratio[0] = (litryn_quantity_rational){45, 2, true};
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("rotation: -22.5deg"), NULL));
    /* Into a list that has options, a set field goes first. */
    CHECK(plan_is(BODY("\\group(opacity:50%){" RECT "}"), &t.q,
                  BODY("\\group(rotation:-22.5deg,opacity:50%){" RECT "}"), NULL));
    t.q.compact = true;
    CHECK(plan_is(BODY("\\group(opacity:50%){" RECT "}"), &t.q,
                  BODY("\\group(rotation:-22.5deg,opacity:50%){" RECT "}"), NULL));
    t.q.compact = false;
    t.q.ratio[0] = ratio_of(1, 3);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("rotation: 1deg / 3"), NULL));
    /* Skew reads and writes both angles. With no y shear, write x alone. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SKEW;
    t.q.ratio[1] = ratio_of(0, 1);
    t.q.ratio[0] = (litryn_quantity_rational){15, 1, true};
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("skew: -15deg"), NULL));
    CHECK(plan_is(PLAIN_WITH("skew:(x:1deg,y:2deg)"), &t.q, PLAIN_WITH("skew:-15deg"), NULL));
    t.q.ratio[1] = ratio_of(1, 3);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("skew: (x: -15deg, y: 1deg / 3)"), NULL));
    t.q.ratio[1] = (litryn_quantity_rational){90, 1, true};
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.ratio[1] = (litryn_quantity_rational){1, 0, false};
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.ratio[1] = ratio_of(0, 1);
    t.q.ratio[0] = (litryn_quantity_rational){90, 1, false};
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.clear = true;
    CHECK(plan_is(PLAIN_WITH("skew:20deg"), &t.q, plain, NULL));
    t.q.clear = false;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROTATION;
    t.q.ratio[0] = ratio_of(1, 3);
    {
        doc turned;
        CHECK(ready_doc(&turned, PLAIN_WITH("rotation: 1deg / 3")));
        const litryn_publishing_effect *e = group_effect_at(&turned, 0);
        CHECK(e->has_rotate && e->rotate.numerator == 1 && e->rotate.denominator == 3 &&
              e->rotate.negative);
        doc_close(&turned);
    }
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SCALE;
    t.q.ratio[0] = t.q.ratio[1] = ratio_of(3, 2);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("scale: 150%"), NULL));
    t.q.ratio[1] = ratio_of(1, 2);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("scale: (x: 150%, y: 50%)"), NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = ratio_of(1, 8);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("opacity: 12.5%"), NULL));
    t.q.ratio[0] = ratio_of(1, 3);
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("opacity: 100% / 3"), NULL));
    /* That spelling means one third on the way back, not a hundredth of it. */
    doc reread;
    CHECK(ready_doc(&reread, PLAIN_WITH("opacity: 100% / 3")));
    const litryn_publishing_effect *reread_effect = group_effect_at(&reread, 0);
    CHECK(reread_effect->opacity.numerator == 1 && reread_effect->opacity.denominator == 3);
    doc_close(&reread);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CLIP;
    strcpy(t.name, "o");
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("clip: o"), NULL));
    strcpy(t.name, "outline");
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("clip: outline"), NULL));
    t.name[0] = 0;
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(0, 1, false);
    t.q.width = length_of(2, 1, false);
    t.q.height = length_of(3, 1, false);
    CHECK(plan_is(plain, &t.q,
                  PLAIN_WITH("clip: \\rectangle(x: 72pt, y: 0pt, width: 144pt, height: 216pt)"),
                  NULL));
    t.q.compact = true;
    CHECK(plan_is(plain, &t.q,
                  PLAIN_WITH("clip:\\rectangle(x:72pt,y:0pt,width:144pt,height:216pt)"), NULL));
    t.q.compact = false;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_MASK;
    strcpy(t.name, "art");
    CHECK(plan_is(plain, &t.q, PLAIN_WITH("mask: art"), NULL));
    t.name[0] = 0;
    /* Replacing leaves the rest of the list exact, whatever it looks like. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = ratio_of(1, 4);
    CHECK(plan_is(BODY("\\group(opacity:50%  ,rotation:1deg){" RECT "}"), &t.q,
                  BODY("\\group(opacity:25%  ,rotation:1deg){" RECT "}"), NULL));

    /* Clearing each field removes its binding and its separator; nothing else. */
    static const struct
    {
        litryn_publishing_tree_field field;
        const char *binding;
    } every[] = {
        {LITRYN_PUBLISHING_TREE_FIELD_POSITION, "x:1in,y:1in"},
        {LITRYN_PUBLISHING_TREE_FIELD_ROTATION, "rotation:10deg"},
        {LITRYN_PUBLISHING_TREE_FIELD_SCALE, "scale:50%"},
        {LITRYN_PUBLISHING_TREE_FIELD_ORIGIN, "origin:(x:1in,y:1in)"},
        {LITRYN_PUBLISHING_TREE_FIELD_CLIP, "clip:o"},
        {LITRYN_PUBLISHING_TREE_FIELD_MASK, "mask:art"},
        {LITRYN_PUBLISHING_TREE_FIELD_OPACITY, "opacity:50%"},
    };

    for (size_t i = 0; i < sizeof(every) / sizeof(every[0]); ++i)
    {
        char with[512], without[512];
        snprintf(with, sizeof(with),
                 "\\artwork(art){" RECT "}\n" SHAPE_R BODY("\\group(%s,rotation:7deg){" RECT "}"),
                 every[i].field == LITRYN_PUBLISHING_TREE_FIELD_ROTATION ? "scale:9%"
                                                                         : every[i].binding);
        snprintf(without, sizeof(without),
                 "\\artwork(art){" RECT "}\n" SHAPE_R BODY("\\group(rotation:7deg){" RECT "}"));
        tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
        t.q.field = every[i].field;
        t.q.clear = true;
        if (every[i].field == LITRYN_PUBLISHING_TREE_FIELD_ROTATION)
        {
            /* The list's other binding is the one going, so its own removal is shown separately. */
            snprintf(without, sizeof(without),
                     "\\artwork(art){" RECT "}\n" SHAPE_R BODY("\\group(scale:9%%){" RECT "}"));
        }
        CHECK(plan_is(with, &t.q, without, NULL));
    }
    /* Clearing what is absent is the empty plan. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.clear = true;
    CHECK(plan_is(plain, &t.q, plain, NULL));
    /* `x` and `y` first in the list, as Move writes them, go together with one separator. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_POSITION;
    t.q.clear = true;
    CHECK(plan_is(BODY("\\group(x: 0.5in, y: -0.25in){" RECT "}"), &t.q, BODY("\\group{" RECT "}"),
                  NULL));
    CHECK(plan_is(BODY("\\group(x:1in,y:1in){" RECT "}"), &t.q, BODY("\\group{" RECT "}"), NULL));
    /* Refusals, each with its reason. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROTATION;
    t.q.ratio[0] = ratio_of(361, 1);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.ratio[0] = ratio_of(1, 0);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SCALE;
    t.q.ratio[0] = ratio_of(1, 1000);
    t.q.ratio[1] = ratio_of(1, 1);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.ratio[0] = ratio_of(1, 1);
    t.q.ratio[1] = ratio_of(101, 1);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = ratio_of(3, 2);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_POSITION;
    t.q.dx = length_of(1, 0, false);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CLIP;
    strcpy(t.name, "gone");
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    t.name[0] = 0;
    t.q.width = length_of(0, 1, false);
    t.q.height = length_of(1, 1, false);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_MASK;
    strcpy(t.name, "gone");
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    /* A comment in the value being replaced or removed. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = ratio_of(1, 2);
    CHECK(plan_refuses(BODY("\\group(opacity:25%\n-- c\n* 2){" RECT "}"), &t.q,
                       LITRYN_PUBLISHING_TREE_COMMENT, NULL));
    t.q.clear = true;
    CHECK(plan_refuses(BODY("\\group(opacity:25%\n-- c\n* 2){" RECT "}"), &t.q,
                       LITRYN_PUBLISHING_TREE_COMMENT, NULL));
    /* No plan writes a document the graph would refuse. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_MASK;
    strcpy(t.name, "art");
    CHECK(plan_refuses("\\artwork(art){\\group{" RECT "}}\n", &t.q, LITRYN_PUBLISHING_TREE_CYCLE,
                       NULL));
    strcpy(t.name, "other");
    CHECK(plan_refuses("\\artwork(art){\\group{" RECT "}}\n"
                       "\\artwork(other){\\group(mask:art){" RECT "}}\n",
                       &t.q, LITRYN_PUBLISHING_TREE_CYCLE, NULL));
    puts("PASS set: every field set, replaced and cleared, compact spelling, every refusal");
    return true;
}

static bool materialize_actions(void)
{
    static const char head[] = "\\let(ring: ";
    static const char source[] = "\\let(ring: \\subtract{\n"
                                 "  \\rectangle(width: 3in, height: 3in)\n"
                                 "  \\rectangle(x: 1in, y: 1in, width: 1in, height: 1in)\n"
                                 "})\n";
    doc before;
    CHECK(ready_doc(&before, source));
    CHECK(before.view.shape_count == 3);
    const litryn_publishing_shape *ring = &before.view.shapes[0];
    CHECK(!strcmp(ring->id, "ring") && ring->kind == LITRYN_PUBLISHING_SHAPE_COMBINE);
    /* A square with a square hole: two rings, each move, three lines and a close. */
    CHECK(ring->segment_count == 10);
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "ring", NULL);
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    CHECK(litryn_publishing_tree_action(litryn_allocator_system(), before.report.result,
                                        before.source, ID, before.revision, &t.q, &plan,
                                        &refusal) == LITRYN_OK);
    CHECK(plan.edits.length == 1);
    const litryn_source_edit *edit = plan.edits.data;
    /* The value's expression becomes a path, its name and the rest of the list unchanged. */
    char written[2048];
    CHECK(edit->insert_length + sizeof(head) + 3 < sizeof(written));
    memcpy(written, head, sizeof(head) - 1);
    memcpy(written + sizeof(head) - 1, edit->insert, edit->insert_length);
    strcpy(written + sizeof(head) - 1 + edit->insert_length, ")\n");
    CHECK(!strncmp(edit->insert, "\\path{\\move(x: 0in, y: 0in) \\to(x: 3in, y: 0in) ", 48));
    CHECK(edit->start == sizeof(head) - 1 && edit->delete_length == strlen(source) - 13);
    litryn_publishing_arrange_plan_destroy(&plan);
    /* Its rings re-parse to exactly the same segments: it is the same geometry, spelled out. */
    doc after;
    CHECK(ready_doc(&after, written));
    CHECK(after.view.shape_count == 1 && after.view.shapes[0].kind == LITRYN_PUBLISHING_SHAPE_PATH);
    CHECK(after.view.shapes[0].segment_count == ring->segment_count);
    const litryn_path_segment *x = before.view.path_segments + ring->segments;
    const litryn_path_segment *y = after.view.path_segments + after.view.shapes[0].segments;
    for (size_t i = 0; i < ring->segment_count; ++i)
    {
        CHECK(x[i].verb == y[i].verb);
        if (x[i].verb != LITRYN_PATH_CLOSE)
        {
            CHECK(x[i].x[0] == y[i].x[0] && x[i].y[0] == y[i].y[0]);
        }
    }
    doc_close(&after);
    doc_close(&before);
    /* A fraction of a grid step spelled in decimal survives exactly: 1/65536in steps. The
     * compact spelling, and a boolean's own x and y, carried into its points. */
    static const char fine[] = "\\let(cut:\\intersect(x:1in,y:-1in){\n"
                               "  \\rectangle(width:0.5in,height:0.5in)\n"
                               "  \\ellipse(x:0.125in,y:0.125in,width:1in,height:1in)\n"
                               "})\n";
    CHECK(ready_doc(&before, fine));
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "cut", NULL);
    t.q.compact = true;
    plan = (litryn_publishing_arrange_plan){0};
    CHECK(litryn_publishing_tree_action(litryn_allocator_system(), before.report.result,
                                        before.source, ID, before.revision, &t.q, &plan,
                                        &refusal) == LITRYN_OK);
    static char long_text[1 << 20];
    edit = plan.edits.data;
    CHECK(edit->insert_length + 16 < sizeof(long_text));
    memcpy(long_text, "\\let(cut:", 9);
    memcpy(long_text + 9, edit->insert, edit->insert_length);
    strcpy(long_text + 9 + edit->insert_length, ")\n");
    /* The insertion is its length, not a string. */
    CHECK(edit->insert_length > 14 && !memcmp(edit->insert, "\\path{\\move(x:", 14) &&
          !memchr(edit->insert, ' ', edit->insert_length));
    litryn_publishing_arrange_plan_destroy(&plan);
    CHECK(ready_doc(&after, long_text));
    ring = &before.view.shapes[0];
    CHECK(after.view.shapes[0].segment_count == ring->segment_count);
    x = before.view.path_segments + ring->segments;
    y = after.view.path_segments + after.view.shapes[0].segments;
    for (size_t i = 0; i < ring->segment_count; ++i)
    {
        CHECK(x[i].verb == y[i].verb && x[i].x[0] == y[i].x[0] && x[i].y[0] == y[i].y[0]);
    }
    doc_close(&after);
    doc_close(&before);
    /* An empty result has no path to write: a path draws something. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "gap", NULL);
    CHECK(plan_refuses("\\let(gap:\\intersect{" OPERAND
                       "\\rectangle(x:2in,y:2in,width:1in,height:1in)})\n",
                       &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    /* Only a boolean has rings to write; a missing name is unknown; a comment refuses. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "o", NULL);
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_NOT_SHARED, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "gone", NULL);
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "gap", NULL);
    CHECK(plan_refuses("\\let(gap:\\union{\n-- c\n" OPERAND OPERAND "})\n", &t.q,
                       LITRYN_PUBLISHING_TREE_COMMENT, NULL));
    puts("PASS convert to path: output re-parses to identical rings");
    return true;
}

static bool rename_actions(void)
{
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "o", NULL);
    strcpy(t.name, "lens");
    /* An outline: its `\\let` name, where it joins a boolean, a group clip, where it is drawn,
     * with options or none, and not a geometry call or a look-alike. */
    CHECK(plan_is(SHAPE_R "\\let(pair:\\union{\\o " OPERAND
                          "})\n" BODY("\\group(clip:o){\\o(" COLOR ")}"
                                      "\\group(clip:o){"
                                      "\\image(\"r.png\",x:0in,y:0in,width:1in)}"
                                      "\\group(clip:\\ellipse(width:1in,height:1in)){\\o}"
                                      "\\union(" COLOR "){\\o \\o(x:1in)}"
                                      "\\image(\"r.png\",x:0in,y:0in,width:1in)"),
                  &t.q,
                  "\\let(lens:\\ellipse(width:1in,height:1in))\n"
                  "\\let(pair:\\union{\\lens " OPERAND
                  "})\n" BODY("\\group(clip:lens){\\lens(" COLOR ")}"
                              "\\group(clip:lens){"
                              "\\image(\"r.png\",x:0in,y:0in,width:1in)}"
                              "\\group(clip:\\ellipse(width:1in,height:1in)){\\lens}"
                              "\\union(" COLOR "){\\lens \\lens(x:1in)}"
                              "\\image(\"r.png\",x:0in,y:0in,width:1in)"),
                  NULL));
    /* A library's outline is the library's to rename, and a document's outline of the same last
     * name is renamed alone, the library's qualified uses untouched. */
#define HOUSE "\\use(house,file:\"house-outlines.litryn\")\n"
    CHECK(plan_is(
        HOUSE SHAPE_R BODY("\\o(" COLOR ")\\house.o(" COLOR ")\\group(clip:house.o){\\o}"), &t.q,
        HOUSE "\\let(lens:\\ellipse(width:1in,height:1in))\n" BODY(
            "\\lens(" COLOR ")\\house.o(" COLOR ")\\group(clip:house.o){\\lens}"),
        NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "house.o", NULL);
    strcpy(t.name, "lens");
    CHECK(plan_refuses(HOUSE BODY("\\house.o(" COLOR ")"), &t.q, LITRYN_PUBLISHING_TREE_DERIVED,
                       NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_MATERIALIZE, "house.ring", NULL);
    CHECK(plan_refuses(HOUSE BODY("\\house.ring(" COLOR ")"), &t.q, LITRYN_PUBLISHING_TREE_DERIVED,
                       NULL));
#undef HOUSE
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "o", NULL);
    strcpy(t.name, "lens");
    /* A frame's shape, on a page and in an artwork painting on every page (once). */
    CHECK(plan_is(SHAPE_R "\\artwork(band){\\frame(n,x:1in,y:1in,shape:o){x}}\n"
                          "\\paginate(f,decorations:[band]){x}\n",
                  &t.q,
                  "\\let(lens:\\ellipse(width:1in,height:1in))\n"
                  "\\artwork(band){\\frame(n,x:1in,y:1in,shape:lens){x}}\n"
                  "\\paginate(f,decorations:[band]){x}\n",
                  NULL));
    CHECK(plan_is(SHAPE_R BODY("\\frame(f,x:1in,y:1in,shape:o)") "\\story(s,through:[f]){x}\n",
                  &t.q,
                  "\\let(lens:\\ellipse(width:1in,height:1in))\n" BODY(
                      "\\frame(f,x:1in,y:1in,shape:lens)") "\\story(s,through:[f]){x}\n",
                  NULL));
    /* A decoration's outline, painted on every page, is edited once. */
    CHECK(plan_is(SHAPE_R "\\artwork(band){\\o(" COLOR ")\\union{\\o " OPERAND "}}\n"
                          "\\paginate(f,decorations:[band]){x}\n",
                  &t.q,
                  "\\let(lens:\\ellipse(width:1in,height:1in))\n"
                  "\\artwork(band){\\lens(" COLOR ")\\union{\\lens " OPERAND "}}\n"
                  "\\paginate(f,decorations:[band]){x}\n",
                  NULL));
    /* An artwork: its id and every mask. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "art", NULL);
    strcpy(t.name, "fade");
    CHECK(plan_is(
        "\\artwork(art){" RECT "}\n"
        "\\artwork(more){\\group(mask:art){" RECT "}}\n" BODY("\\group(mask:art){" RECT "}"),
        &t.q,
        "\\artwork(fade){" RECT "}\n"
        "\\artwork(more){\\group(mask:fade){" RECT "}}\n" BODY("\\group(mask:fade){" RECT "}"),
        NULL));
    /* Its uses, as a name or a call, and decorations, each written once though a paginate's
     * decoration paints on every page. */
    CHECK(plan_is("\\artwork(art){" RECT
                  "}\n" BODY("\\art\\art(x:1in)") "\\paginate(f,decorations:[art]){x}\n",
                  &t.q,
                  "\\artwork(fade){" RECT
                  "}\n" BODY("\\fade\\fade(x:1in)") "\\paginate(f,decorations:[fade]){x}\n",
                  NULL));
    /* Used by a figure's picture in story Content, which this graph does not index, however
     * spaced. */
    CHECK(plan_refuses("\\artwork(art){" RECT "}\n"
                       "\\story(s,through:[]){\\figure{\\group("
                       "width:1in,height:1in,alt:\"A\"){\\art}}}\n",
                       &t.q, LITRYN_PUBLISHING_TREE_REFERENCED, NULL));
    CHECK(plan_refuses("\\artwork(art){" RECT "}\n"
                       "\\story(s,through:[]){\\figure{\\group(\n"
                       "  width:1in,height:1in){\n  \\art\n}}}\n",
                       &t.q, LITRYN_PUBLISHING_TREE_REFERENCED, NULL));
    /* A figure using another artwork does not stop it. */
    CHECK(plan_is("\\artwork(art){" RECT "}\n\\artwork(art2){" RECT "}\n"
                  "\\story(s,through:[]){\\figure{\\group(width:1in,height:1in){"
                  "\\art2}}}\n",
                  &t.q,
                  "\\artwork(fade){" RECT "}\n\\artwork(art2){" RECT "}\n"
                  "\\story(s,through:[]){\\figure{\\group(width:1in,height:1in){"
                  "\\art2}}}\n",
                  NULL));
    /* Taken names, names of words and missing ones. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "o", NULL);
    strcpy(t.name, "pair");
    CHECK(plan_refuses(SHAPE_R "\\let(pair:\\ellipse(width:1in,height:1in))\n", &t.q,
                       LITRYN_PUBLISHING_TREE_NAME_TAKEN, NULL));
    /* Declarations share one namespace: any value, an artwork; no outline is named like a word of
     * an option reading an outline's name (`clip: bounds`), or like a command. */
    CHECK(plan_refuses(SHAPE_R "\\let(pair:1in)\n", &t.q, LITRYN_PUBLISHING_TREE_NAME_TAKEN, NULL));
    CHECK(plan_refuses(SHAPE_R "\\artwork(pair){" RECT "}\n", &t.q,
                       LITRYN_PUBLISHING_TREE_NAME_TAKEN, NULL));
    strcpy(t.name, "bounds");
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_NAME_INVALID, NULL));
    strcpy(t.name, "frame");
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_NAME_INVALID, NULL));
    strcpy(t.name, "union");
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_NAME_INVALID, NULL));
    strcpy(t.name, "not valid");
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_NAME_INVALID, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "gone", NULL);
    strcpy(t.name, "lens");
    CHECK(plan_refuses(SHAPE_R, &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    puts("PASS rename: shapes and artworks with every reference; a figure's artwork refuses");
    return true;
}

/* A group, an image and a drawn shape without a name: each is `#N`, node N of this revision, and
 * every tree action reaches it so. Node 0 is the group, 1 and 2 its
 * rectangles, 3 the image beside it. Rename has no name to change. */
static bool unnamed_actions(void)
{
#define LEAF(x) "\\rectangle(x:" x ",y:1in,width:1in,height:1in," COLOR ")"
#define PICTURE "\\image(\"r.png\",x:3in,y:1in,width:1in)"
#define UNNAMED(group, inside, after) \
    PAGE "{\n  \\group" group "{\n    " inside "\n  }\n  " after "\n}\n"
    static const char tree_text[] = UNNAMED("", LEAF("1in") "\n    " LEAF("2in"), PICTURE);
    doc d;
    CHECK(ready_doc(&d, tree_text));
    CHECK(d.view.node_count == 4 && !d.view.nodes[0].id[0] && !d.view.nodes[1].id[0] &&
          !d.view.nodes[3].id[0] && d.view.nodes[0].kind == LITRYN_PUBLISHING_NODE_GROUP &&
          d.view.nodes[3].kind == LITRYN_PUBLISHING_NODE_IMAGE && d.view.graphic_count == 2);
    /* What Layers reads an image's file from: its declaration, from the command's name. */
    CHECK(!strncmp(tree_text + d.view.nodes[3].declaration.start, "\\image(\"r.png\"", 14));
    doc_close(&d);
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_FRONT, "#1", NULL);
    CHECK(plan_is(tree_text, &t.q, UNNAMED("", LEAF("2in") "\n    " LEAF("1in"), PICTURE), NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "#2", NULL);
    CHECK(plan_is(tree_text, &t.q, UNNAMED("", LEAF("1in"), PICTURE), NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "#3", NULL);
    t.q.dx = length_of(1, 2, false);
    CHECK(plan_is(
        tree_text, &t.q,
        UNNAMED("", LEAF("1in") "\n    " LEAF("2in"), "\\image(\"r.png\",x:3.5in,y:1in,width:1in)"),
        NULL));
    /* Into the group, at its front, and the group's own fields. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "#3", NULL);
    strcpy(t.target, "#0");
    CHECK(plan_is(tree_text, &t.q,
                  PAGE "{\n  \\group{\n    " LEAF("1in") "\n    " LEAF("2in") "\n    " PICTURE
                                                                              "\n  }\n}\n",
                  NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "#0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = ratio_of(1, 2);
    CHECK(plan_is(tree_text, &t.q,
                  UNNAMED("(opacity: 50%)", LEAF("1in") "\n    " LEAF("2in"), PICTURE), NULL));
    t.q.clear = true;
    CHECK(plan_is(UNNAMED("(opacity: 50%)", LEAF("1in") "\n    " LEAF("2in"), PICTURE), &t.q,
                  tree_text, NULL));
    /* Group writes a group with no name; Ungroup takes one by its node. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_GROUP, "#1", "#2");
    CHECK(plan_is(
        tree_text, &t.q,
        UNNAMED("", "\\group{\n      " LEAF("1in") "\n      " LEAF("2in") "\n    }", PICTURE),
        NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "#1", NULL);
    CHECK(plan_is(
        UNNAMED("", "\\group{\n      " LEAF("1in") "\n      " LEAF("2in") "\n    }", PICTURE), &t.q,
        tree_text, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "#0", NULL);
    CHECK(plan_is(tree_text, &t.q,
                  PAGE "{\n  " LEAF("1in") "\n  " LEAF("2in") "\n  " PICTURE "\n}\n", NULL));
    /* A box on a group with no options is one list; its position, the same. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "#0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_BOX;
    t.q.width = length_of(2, 1, false);
    t.q.height = length_of(1, 1, false);
    CHECK(plan_is(
        tree_text, &t.q,
        UNNAMED("(width: 144pt, height: 72pt)", LEAF("1in") "\n    " LEAF("2in"), PICTURE), NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "#0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_POSITION;
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(1, 2, false);
    CHECK(plan_is(tree_text, &t.q,
                  UNNAMED("(x: 72pt, y: 36pt)", LEAF("1in") "\n    " LEAF("2in"), PICTURE), NULL));
    t.q.clear = true;
    CHECK(plan_is(UNNAMED("(x: 1in, y: 0.5in)", LEAF("1in") "\n    " LEAF("2in"), PICTURE), &t.q,
                  tree_text, NULL));
    /* One node by `#N` twice is one node. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_GROUP, "#1", "#1");
    CHECK(plan_refuses(tree_text, &t.q, LITRYN_PUBLISHING_TREE_DUPLICATE, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "#9", NULL);
    CHECK(plan_refuses(tree_text, &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    for (size_t i = 0; i < 4; ++i)
    {
        char subject[4] = {'#', (char)('0' + i), 0, 0};
        tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, subject, NULL);
        strcpy(t.name, "named");
        CHECK(plan_refuses(tree_text, &t.q, LITRYN_PUBLISHING_TREE_DERIVED, NULL));
    }
#undef UNNAMED
#undef PICTURE
#undef LEAF
    puts("PASS unnamed objects: every tree action by node; Rename has no name to change");
    return true;
}

/* Indentation of any width (DEVELOPMENT "No artificial limits"), here 100 spaces, is kept whole:
 * a new group opens and closes at it, its children two spaces deeper, a node moved before a
 * sibling takes it, one moved into an empty body stands at it and two spaces more, and Ungroup
 * restores the text. */
static bool wide_indent_actions(void)
{
#define LEAF(x) "\\rectangle(x:" x ",y:1in,width:1in,height:1in," COLOR ")"
#define PICTURE "\\image(\"r.png\",x:3in,y:1in,width:1in)"
#define I10 "          "
#define I100 I10 I10 I10 I10 I10 I10 I10 I10 I10 I10
    static const char wide[] =
        PAGE "{\n" I100 LEAF("1in") "\n" I100 LEAF("2in") "\n" I100 PICTURE "\n}\n";
    static const char grouped[] =
        PAGE "{\n" I100 "\\group{\n" I100
             "  " LEAF("1in") "\n" I100 "  " LEAF("2in") "\n" I100 "}\n" I100 PICTURE "\n}\n";
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_GROUP, "#0", "#1");
    CHECK(plan_is(wide, &t.q, grouped, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "#0", NULL);
    CHECK(plan_is(grouped, &t.q, wide, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_BACK, "#2", NULL);
    CHECK(plan_is(wide, &t.q,
                  PAGE "{\n" I100 PICTURE "\n" I100 LEAF("1in") "\n" I100 LEAF("2in") "\n}\n",
                  NULL));
    /* Into an empty group of its own, written at the wide indent. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "#2", NULL);
    strcpy(t.target, "#0");
    CHECK(plan_is(
        PAGE "{\n" I100 "\\group{}\n" I100 LEAF("1in") "\n" I100 LEAF("2in") "\n}\n", &t.q,
        PAGE "{\n" I100 "\\group{\n" I100 "  " LEAF("2in") "\n" I100 "}\n" I100 LEAF("1in") "\n}\n",
        NULL));
#undef I100
#undef I10
#undef PICTURE
#undef LEAF
    puts("PASS a 100-space indentation is kept whole by Group, Ungroup and moves");
    return true;
}

/* A leaf places and paints: setting its transform, mask or opacity refuses, since those are a
 * group's. Its clip and output stay its own, through the same planner as a group's. */
static bool leaf_set_actions(void)
{
    static const char source[] =
        "\\artwork(art){" RECT "}\n" SHAPE_R "\\story(s,through:[f]){Text.}\n" PAGE "{\n" RECT
        "\n" TEXT_FRAME("f") "\n}\n";
    static const litryn_publishing_tree_field group_only[] = {
        LITRYN_PUBLISHING_TREE_FIELD_POSITION, LITRYN_PUBLISHING_TREE_FIELD_ROTATION,
        LITRYN_PUBLISHING_TREE_FIELD_SCALE,    LITRYN_PUBLISHING_TREE_FIELD_ORIGIN,
        LITRYN_PUBLISHING_TREE_FIELD_MASK,     LITRYN_PUBLISHING_TREE_FIELD_OPACITY,
        LITRYN_PUBLISHING_TREE_FIELD_MATRIX};
    tree t;
    for (size_t leaf = 0; leaf < 2; ++leaf)
    {
        for (size_t i = 0; i < sizeof(group_only) / sizeof(group_only[0]); ++i)
        {
            for (int clear = 0; clear < 2; ++clear)
            {
                tree_init(&t, LITRYN_PUBLISHING_TREE_SET, leaf ? "f" : "shape:1", NULL);
                t.q.field = group_only[i];
                t.q.clear = clear;
                t.q.ratio[0] = ratio_of(1, 2);
                strcpy(t.name, "art");
                CHECK(plan_refuses(source, &t.q, LITRYN_PUBLISHING_TREE_NOT_GROUP, NULL));
            }
        }
    }
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "shape:1", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CLIP;
    strcpy(t.name, "o");
    /* A clip is a group's: a graphic has none to set. */
    CHECK(plan_refuses(source, &t.q, LITRYN_PUBLISHING_TREE_NOT_GROUP, NULL));
    return true;
}

/* One object, one transaction. The new group wraps just the selected declaration. A
 * single-child group's current transform belongs to that selection, including its pivot. */
static bool object_transform_actions(void)
{
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSFORM, "shape:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROTATION;
    t.q.ratio[0] = (litryn_quantity_rational){45, 2, true};
    /* The turned object's centre, in its own call's unit; in points in a group whose call writes
     * no length. */
#define TURN "rotation: -22.5deg, origin: (x: 1.5in, y: 1.5in)"
#define COMPACT_TURN "rotation:-22.5deg,origin:(x:108pt,y:108pt)"
    CHECK(plan_is(PAGE "{" RECT "}\n", &t.q, PAGE "{\\group(" TURN "){" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group(opacity:50%){" RECT "}}\n", &t.q,
                  PAGE "{\\group(" COMPACT_TURN ",opacity:50%){" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group{" RECT RECT "}}\n", &t.q,
                  PAGE "{\\group{\\group(" TURN "){" RECT "}" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group(rotation:15deg){" RECT "}}\n", &t.q,
                  PAGE "{\\group(rotation:-22.5deg){" RECT "}}\n", NULL));
    CHECK(plan_is(PAGE "{\\group(origin:(x:1in,y:2in)){" RECT "}}\n", &t.q,
                  PAGE "{\\group(rotation:-22.5deg,origin:(x:1in,y:2in)){" RECT "}}\n", NULL));
    CHECK(plan_refuses(PAGE "{\\group(matrix:[1,0,0,1,1in,1in]){" RECT "}}\n", &t.q,
                       LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SCALE;
    t.q.ratio[0] = (litryn_quantity_rational){1, 1, true};
    t.q.ratio[1] = (litryn_quantity_rational){1, 1, false};
    CHECK(plan_is(PAGE "{\\group(" TURN "){" RECT "}}\n", &t.q,
                  PAGE "{\\group(scale: (x: -100%, y: 100%), " TURN "){" RECT "}}\n", NULL));
    t.q.ratio[1].numerator = 0;
    CHECK(plan_refuses(PAGE "{" RECT "}\n", &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CLIP;
    CHECK(plan_refuses(PAGE "{" RECT "}\n", &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_OPACITY;
    t.q.ratio[0] = (litryn_quantity_rational){1, 2, false};
    CHECK(plan_is(PAGE "{\r\n  " RECT "\r\n}\r\n", &t.q,
                  PAGE "{\r\n  \\group(opacity: 50%){\r\n    " RECT "\r\n  }\r\n}\r\n", NULL));
    t.q.clear = true;
    CHECK(plan_is(PAGE "{\\group(opacity:50%){" RECT "}}\n", &t.q, PAGE "{\\group{" RECT "}}\n",
                  NULL));
#undef COMPACT_TURN
#undef TURN
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSFORM, "f", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROTATION;
    t.q.ratio[0] = (litryn_quantity_rational){90, 1, false};
#define STORY_FRAME "\\story(s,through:[f]){Text.}\n" PAGE "{"
    CHECK(plan_is(STORY_FRAME TEXT_FRAME("f") "}\n", &t.q,
                  STORY_FRAME
                  "\\group(rotation: 90deg, origin: (x: 2in, y: 2in)){" TEXT_FRAME("f") "}}\n",
                  NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SHADOW;
    t.q.specified = 4;
    CHECK(plan_is(STORY_FRAME TEXT_FRAME("f") "}\n", &t.q,
                  STORY_FRAME "\\group(shadow: black){" TEXT_FRAME("f") "}}\n", NULL));
    t.q.specified = 2;
    t.q.clear = true;
    CHECK(plan_is(STORY_FRAME "\\group(shadow:(paint: black, blur: 2mm)){" TEXT_FRAME("f") "}}\n",
                  &t.q, STORY_FRAME "\\group(shadow:black){" TEXT_FRAME("f") "}}\n", NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_GLOW;
    t.q.specified = 4;
    t.q.clear = false;
    CHECK(plan_is(STORY_FRAME TEXT_FRAME("f") "}\n", &t.q,
                  STORY_FRAME "\\group(glow: white){" TEXT_FRAME("f") "}}\n", NULL));
#undef STORY_FRAME
    return true;
}

/* Reflection and a whole matrix are admitted transforms; a singular one has no inverse to edit
 * through, so it refuses. */
static bool reflection_and_matrix(void)
{
    doc d;
    CHECK(ready_doc(&d, PAGE "{\\group(scale:(x:-100%,y:100%)){" RECT "}\n"
                             "\\group(matrix:[0.5,0,0.25,2,1in,-1in]){" RECT "}}\n"));
    CHECK(map_is(&group_effect_at(&d, 0)->matrix, -INCH, 0, 0, INCH, 0, 0));
    CHECK(map_is(&group_effect_at(&d, 1)->matrix, INCH / 2, 0, INCH / 4, 2 * INCH, INCH, -INCH));
    doc_close(&d);
    /* `skew` (LANGUAGE §5): one angle is x's, a counter-clockwise turn of the vertical axis on
     * the y-down page, so x gains -tan(angle) y; a record gives y's too; between the turn and the
     * scale, about the origin. */
    CHECK(ready_doc(&d, PAGE "{\\group(skew:45deg){" RECT "}\n"
                             "\\group(skew:(x:0deg,y:-45deg),scale:200%){" RECT "}\n"
                             "\\group(x:1in,skew:45deg,origin:(x:1in,y:1in)){" RECT "}}\n"));
    CHECK(map_is(&group_effect_at(&d, 0)->matrix, INCH, 0, -INCH, INCH, 0, 0));
    CHECK(map_is(&group_effect_at(&d, 1)->matrix, 2 * INCH, 2 * INCH, 0, 2 * INCH, 0, 0));
    CHECK(map_is(&group_effect_at(&d, 2)->matrix, INCH, 0, -INCH, INCH, 2 * INCH, 0));
    CHECK(!litryn_publishing_effect_is_translation(group_effect_at(&d, 0)));
    doc_close(&d);
    CHECK(graph_refuses(PAGE "{\\group(skew:90deg){" RECT "}}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_VALUE_KIND, "90deg"));
    CHECK(graph_refuses(PAGE "{\\group(skew:1in){" RECT "}}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_VALUE_KIND, "1in"));
    /* An angle's field takes an Angle and nothing else (LANGUAGE §12, "Values"). */
    CHECK(graph_refuses(PAGE "{\\group(skew:20){" RECT "}}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_VALUE_KIND, "20"));
    CHECK(graph_refuses(PAGE "{\\group(skew:10deg,matrix:[1,0,0,1,0in,0in]){" RECT "}}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_TRANSFORM_TWICE,
                        "matrix"));
    CHECK(graph_refuses(PAGE "{\\group(scale:0%){" RECT "}}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_VALUE_KIND, "0%"));
    CHECK(graph_refuses(PAGE "{\\group(matrix:[1,2,1,2,0in,0in]){" RECT "}}\n",
                        LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX, "\\group"));
    CHECK(graph_refuses(PAGE "{\\group(rotation:10deg,matrix:[1,0,0,1,0in,0in]){" RECT "}}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_TRANSFORM_TWICE,
                        "matrix"));
    /* The map beside a named one is left out, the named one kept. */
    CHECK(doc_open(&d, PAGE "{\\group(x:1in,matrix:[1,0,0,1,0in,0in]){" RECT "}}\n") &&
          d.report.result && d.view.problem_count == 1 &&
          d.view.problems[0].hint == LITRYN_PUBLISHING_HINT_TRANSFORM_TWICE &&
          group_effect_at(&d, 0)->has_translate && !group_effect_at(&d, 0)->has_matrix);
    doc_close(&d);
    /* Six entries, no more and no fewer, in a list (3424). */
    CHECK(graph_refuses(PAGE "{\\group(matrix:[1,0,0,1,0in]){" RECT "}}\n",
                        LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_MATRIX_FORM, "["));
    CHECK(graph_refuses(PAGE "{\\group(matrix:1){" RECT "}}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_MATRIX_FORM, "1)"));
    /* The inverse undoes a map to within a few last places, and the singular one has none. */
    const litryn_affine m = {INCH / 2, INCH / 3, -INCH / 5, 2 * INCH, 7 * INCH, -3 * INCH};
    litryn_affine inverse, back;
    CHECK(litryn_affine_invert(&m, &inverse) == LITRYN_OK);
    CHECK(litryn_affine_multiply(&inverse, &m, &back) == LITRYN_OK);
    const int64_t want[6] = {INCH, 0, 0, INCH, 0, 0};
    const int64_t got[6] = {back.a, back.b, back.c, back.d, back.e, back.f};
    for (size_t i = 0; i < 6; ++i)
    {
        CHECK(got[i] - want[i] < 64 && want[i] - got[i] < 64);
    }
    const litryn_affine flat = {INCH, 2 * INCH, INCH, 2 * INCH, 0, 0};
    CHECK(litryn_affine_invert(&flat, &inverse) == LITRYN_ERROR_LIMIT);
    return true;
}

/* A plan is judged by what it builds: reparenting through anything keeps the leaf's world map. */
/* The world map of the one drawn shape at x = `inches`. */
static bool world_of(const char *source, litryn_u64 inches, litryn_affine *out)
{
    doc d;
    CHECK(ready_doc(&d, source));
    size_t found = 0;
    for (size_t i = 0; i < d.view.graphic_count; ++i)
    {
        const litryn_quantity_rational x = d.view.graphics[i].lengths[0].absolute;
        if (x.numerator == inches && x.denominator == 1 && !x.negative)
        {
            *out = d.view.nodes[d.view.graphics[i].node].world;
            ++found;
        }
    }
    doc_close(&d);
    CHECK(found == 1);
    return true;
}

/* Across spaces that differ by more than a translation only a group can hold the difference: it
 * receives a matrix, and a leaf asked to move so refuses. */
static bool reparent_keeps_appearance(void)
{
    /* The rectangle that moves stands at x = 2in; the other at 1in. */
#define MOVING "\\rectangle(x:2in,y:1in,width:1in,height:1in," COLOR ")"
    static const char *const sources[] = {
        /* Into a rotation; with no options at all, the matrix is the moved group's list. */
        PAGE "{\\group(x:1in,y:2in,rotation:-30deg){" RECT "}\n\\group{" MOVING "}}\n",
        /* Out of a nonuniform scale under a rotation: only a shear can hold this. */
        PAGE "{\\group(rotation:-30deg){\\group(scale:(x:200%,y:50%)){\\group("
             "rotation:-20deg){" MOVING "}}}\n\\group{" RECT "}}\n",
        /* Into a reflection, from a reflection. */
        PAGE "{\\group(scale:(x:-100%,y:100%)){\\group{" MOVING
             "}}\n\\group(scale:(x:100%,y:-100%)){" RECT "}}\n",
        /* Its own x and y first, as Move writes them: they go with one separator. */
        PAGE "{\\group(rotation:30deg){" RECT "}\n\\group(x: 1in, y: 1in, opacity:50%){" MOVING
             "}}\n",
        /* Its x and y are its whole list, which the matrix replaces. */
        PAGE "{\\group(rotation:30deg){" RECT "}\n\\group(x: 1in, y: 1in){" MOVING "}}\n",
    };
#undef MOVING
    /* The group holding the moving rectangle moves into the one holding the other. */
    static const char *const moving[] = {"group:1", "group:2", "group:1", "group:1", "group:1"};
    static const char *const target[] = {"group:0", "group:3", "group:2", "group:0", "group:0"};
    static const char *const leaf[] = {"shape:1", "shape:0", "shape:0", "shape:1", "shape:1"};
    /* Spaced as the group's own list is; a new list has a space after its colons. */
    static const char *const matrix[] = {"matrix: [", "matrix:[", "matrix: [", "matrix: [",
                                         "matrix: ["};
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
    {
        litryn_affine before, after;
        CHECK(world_of(sources[i], 2, &before));
        tree t;
        tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, leaf[i], NULL);
        strcpy(t.target, target[i]);
        CHECK(plan_refuses(sources[i], &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
        doc d;
        CHECK(doc_open(&d, sources[i]));
        tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, moving[i], NULL);
        strcpy(t.target, target[i]);
        tree keyed;
        tree_keys(&d, &t.q, &keyed);
        litryn_publishing_arrange_plan plan = {0};
        litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
        CHECK(litryn_publishing_tree_action(litryn_allocator_system(), d.report.result, d.source,
                                            ID, d.revision, &keyed.q, &plan,
                                            &refusal) == LITRYN_OK);
        CHECK(litryn_source_apply(d.source, d.revision, plan.edits.data, plan.edits.length) ==
              LITRYN_OK);
        const size_t length = litryn_source_length(d.source);
        char *moved = calloc(length + 1, 1);
        CHECK(moved && litryn_source_copy(d.source, litryn_source_revision(d.source), 0, length,
                                          moved) == LITRYN_OK);
        litryn_publishing_arrange_plan_destroy(&plan);
        doc_close(&d);
        CHECK(strstr(moved, matrix[i]) != NULL && !strstr(moved, "rotation:-20deg") &&
              !strstr(moved, "x: 1in") && !strstr(moved, "()"));
        CHECK(world_of(moved, 2, &after));
        const int64_t b[6] = {before.a, before.b, before.c, before.d, before.e, before.f};
        const int64_t e[6] = {after.a, after.b, after.c, after.d, after.e, after.f};
        for (size_t k = 0; k < 6; ++k)
        {
            CHECK(e[k] - b[k] <= 4096 && b[k] - e[k] <= 4096);
        }
        free(moved);
    }
    return true;
}

/* An inline mask is read into an unnamed artwork of its own, on a group; a leaf has no mask. */
static bool inline_mask_admission(void)
{
    doc d;
    CHECK(ready_doc(&d, PAGE "{\\group(mask:\\group{" RECT "}){" RECT
                             "}\n\\group(mask:\\group{" RECT "}){" RECT "}}\n"));
    size_t unnamed = 0;
    for (size_t i = 0; i < d.view.owner_count; ++i)
    {
        unnamed +=
            d.view.owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !d.view.owners[i].id[0];
    }
    CHECK(unnamed == 2);
    /* The page's two groups each hold their own. */
    size_t masked = 0;
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        const litryn_publishing_node *n = &d.view.nodes[i];
        if (n->kind == LITRYN_PUBLISHING_NODE_GROUP &&
            d.view.owners[n->owner].kind == LITRYN_PUBLISHING_OWNER_PAGE)
        {
            CHECK(litryn_publishing_node_effect(&d.view, n)->mask != SIZE_MAX &&
                  !litryn_publishing_node_effect(&d.view, n)->mask_id[0]);
            ++masked;
        }
    }
    CHECK(masked == 2);
    doc_close(&d);
    CHECK(graph_refuses(
        PAGE "{\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ",mask:\\group{" RECT "})}\n",
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "mask:"));
    return true;
}

/* A refusal located exactly: its origin starts where `located` first appears. */
static bool refused_at(const char *text, litryn_publishing_outcome outcome,
                       litryn_publishing_hint hint, const char *located)
{
    doc d;
    CHECK(doc_open(&d, text));
    graph_first_problem(&d.report);
    const litryn_publishing_report r = d.report;
    const char *at = strstr(text, located);
    const bool same = r.outcome == outcome && r.hint == hint && !r.result && at &&
                      r.origin.start == (size_t)(at - text) && r.origin.length;
    if (!same)
    {
        fprintf(stderr, "outcome %d hint %d at %zu+%zu, expected %d hint %d at %zu for:\n%s\n",
                (int)r.outcome, (int)r.hint, r.origin.start, r.origin.length, (int)outcome,
                (int)hint, at ? (size_t)(at - text) : (size_t)0, text);
    }
    doc_close(&d);
    return same;
}

/* A group's box and fit (LANGUAGE §5): admission, and every refusal where it belongs. */
static bool fit_admission(void)
{
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    const litryn_publishing_hint box = LITRYN_PUBLISHING_HINT_GROUP_BOX;
    const litryn_publishing_hint fit = LITRYN_PUBLISHING_HINT_GROUP_FIT;
    /* Width and height together, positive. */
    CHECK(refused_at(BODY("\\group(width:2in){" RECT "}"), no, box, "\\group(width"));
    CHECK(refused_at(BODY("\\group(height:2in){" RECT "}"), no, box, "\\group(height"));
    CHECK(refused_at(BODY("\\group(width:0in,height:2in){" RECT "}"), LITRYN_PUBLISHING_GEOMETRY,
                     LITRYN_PUBLISHING_HINT_VALUE_KIND, "0in,height"));
    CHECK(refused_at(BODY("\\group(width:-1in,height:2in){" RECT "}"), LITRYN_PUBLISHING_GEOMETRY,
                     LITRYN_PUBLISHING_HINT_VALUE_KIND, "-1in,height"));
    /* Fit and clip: bounds need the box; content-align needs fit; each value is one of its own. */
    CHECK(refused_at(BODY("\\group(fit:cover){" RECT "}"), no, box, "cover){"));
    CHECK(refused_at(BODY("\\group(clip:bounds){" RECT "}"), no, box, "bounds){"));
    CHECK(refused_at(BODY("\\group(width:1in,height:1in,fit:fill){" RECT "}"), no, box, "fill){"));
    CHECK(refused_at(BODY("\\group(width:1in,height:1in,content-align:top-left){" RECT "}"), no,
                     box, "top-left){"));
    CHECK(refused_at(BODY("\\group(width:1in,height:1in,fit:cover,content-align:middle){" RECT "}"),
                     no, box, "middle){"));
    /* Content with no exact bounds or no area refuses at what lacks them. */
    CHECK(refused_at(BODY("\\group(width:1in,height:1in,fit:contain){}"), no, fit, "(width:"));
    CHECK(refused_at(BODY("\\group(width:1in,height:1in,fit:contain){\\group{}}"), no, fit,
                     "(width:"));
    CHECK(refused_at(BODY("\\group(width:1in,height:1in,fit:stretch){"
                          "\\line(x:0in,y:0in,to:(x:1in,y:0in))}"),
                     no, fit, "(width:"));
    /* An image's box is always known: its file's natural size, or one length's scaling of it.
     * 1000 by 500 pixels 1in wide is 1in by 0.5in, which cover scales by 2 into a 1in square. */
    {
        doc d;
        CHECK(ready_doc(&d, BODY("\\group(width:1in,height:1in,fit:cover){"
                                 "\\image(\"r.png\",x:0in,y:0in,width:1in)}"
                                 "\\group(width:1in,height:1in,fit:contain){"
                                 "\\image(\"r.png\",x:0in,y:0in)}")));
        const litryn_publishing_effect *e = group_effect_at(&d, 0);
        CHECK(e->fit_scale[0].numerator == 2 * e->fit_scale[0].denominator &&
              e->fit_scale[1].numerator == 2 * e->fit_scale[1].denominator);
        /* Natural size, 1000/72in wide: contain scales it by 72/1000. */
        e = group_effect_at(&d, 1);
        CHECK(e->fit_scale[0].numerator * 1000 == 72 * e->fit_scale[0].denominator);
        doc_close(&d);
    }
    /* A use's box is its artwork's extent (LANGUAGE §5), drawn with the inputs it gives: its
     * rectangle from 1in to 2in, which cover scales by 1 into a 1in square, wherever an input
     * places it. */
    {
        doc d;
        CHECK(ready_doc(&d, "\\artwork(art){" RECT "}\n" BODY(
                                "\\group(width:1in,height:1in,fit:cover){\\art(x:0in,y:0in)}")));
        const litryn_publishing_effect *e = group_effect_at(&d, 0);
        CHECK(e->fit_scale[0].numerator == e->fit_scale[0].denominator);
        doc_close(&d);
    }
    {
        doc d;
        CHECK(ready_doc(&d,
                        "\\artwork(art,inputs:(at:1in)){\\rectangle(x:at,y:1in,width:1in,"
                        "height:1in," COLOR ")}\n" BODY("\\group(width:1in,height:1in,fit:cover){"
                                                        "\\art(x:0in,y:0in,at:3in)}")));
        const litryn_publishing_effect *e = group_effect_at(&d, 0);
        CHECK(e->fit_scale[0].numerator == e->fit_scale[0].denominator);
        doc_close(&d);
    }
    CHECK(refused_at(
        BODY("\\group(width:1in,height:1in,fit:cover){\\rectangle(area:page," COLOR ")}"), no, fit,
        "(area:page"));
    /* An input may size the box: each use's instance fits by its own, and a use giving the
     * defaults draws the artwork's own. */
    {
        doc d;
        CHECK(ready_doc(&d, "\\artwork(card,inputs:(w:1in)){\\group(width:w,height:w,fit:"
                            "contain){" RECT "}}\n" BODY("\\card(x:0in,y:0in,w:2in)"
                                                         "\\card(x:0in,y:0in,w:1in)")));
        CHECK(d.view.placement_count == 2 && d.view.placements[1].artwork < d.view.owner_count &&
              !d.view.owners[d.view.placements[1].artwork].instance &&
              d.view.owners[d.view.placements[0].artwork].instance);
        const litryn_publishing_effect *own = group_effect_at(&d, 0);
        const litryn_publishing_effect *wide = group_effect_at(&d, 1);
        CHECK(own->fit_scale[0].numerator == own->fit_scale[0].denominator);
        CHECK(wide->fit_scale[0].numerator == 2 * wide->fit_scale[0].denominator);
        doc_close(&d);
    }
    /* A scale beyond Q31.32 refuses at the group, not by the scale field's own bound. */
    CHECK(refused_at(BODY("\\group(width:8in,height:8in,fit:contain){\\rectangle(x:0in,y:0in,width:"
                          "0.000000001in,height:0.000000001in,"
                          ")}"),
                     LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX, "(width:"));
    /* A box alone scales nothing: the group stays a translation, and `bounds` is its rectangle. */
    doc d;
    CHECK(ready_doc(&d, BODY("\\group(x:1in,width:2in,height:3in,clip:bounds){" RECT
                             "}\\group(width:2in,height:3in){" RECT "}")));
    const litryn_publishing_effect *e = group_effect_at(&d, 0);
    CHECK(e->has_box && e->clip_bounds && e->clip != SIZE_MAX && !e->clip_id[0] &&
          e->fit == LITRYN_PUBLISHING_FIT_NONE);
    const litryn_publishing_shape *bounds = &d.view.shapes[e->clip];
    CHECK(bounds->kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE && !bounds->id[0] &&
          !bounds->lengths[0].absolute.numerator && !bounds->lengths[1].absolute.numerator &&
          bounds->lengths[2].absolute.numerator == 2 && bounds->lengths[3].absolute.numerator == 3);
    const litryn_path_segment *ring = d.view.path_segments + bounds->segments;
    CHECK(bounds->segment_count && ring[0].x[0] == 0 && ring[0].y[0] == 0 &&
          ring[2].x[0] == 2 * INCH && ring[2].y[0] == 3 * INCH);
    CHECK(map_is(&leaf_at(&d, 0)->world, INCH, 0, 0, INCH, INCH, 0));
    CHECK(litryn_publishing_effect_is_neutral(group_effect_at(&d, 1)));
    CHECK(map_is(&group_at(&d, 1)->content, INCH, 0, 0, INCH, 0, 0));
    doc_close(&d);
    puts("PASS group box and fit: admission and located refusals");
    return true;
}

/* T(align share of the free space - scale * content start) * S(scale), worked by hand: the
 * rectangle is at (1in, 1in), one inch square. */
static bool fit_matrices(void)
{
    const int64_t I = INCH;

    static const struct
    {
        const char *group;
        int64_t fit[6];
    } cases[] = {
        /* Contain in a tall box: scale 2, free height 2in. */
        {"width:2in,height:4in,fit:contain", {2 * I, 0, 0, 2 * I, -2 * I, -I}},
        {"width:2in,height:4in,fit:contain,content-align:top-left",
         {2 * I, 0, 0, 2 * I, -2 * I, -2 * I}},
        {"width:2in,height:4in,fit:contain,content-align:bottom-right",
         {2 * I, 0, 0, 2 * I, -2 * I, 0}},
        {"width:2in,height:4in,fit:contain,content-align:right", {2 * I, 0, 0, 2 * I, -2 * I, -I}},
        /* Cover: scale 4, 2in wider than the box. */
        {"width:2in,height:4in,fit:cover", {4 * I, 0, 0, 4 * I, -5 * I, -4 * I}},
        {"width:2in,height:4in,fit:cover,content-align:left", {4 * I, 0, 0, 4 * I, -4 * I, -4 * I}},
        {"width:2in,height:4in,fit:cover,content-align:bottom-right",
         {4 * I, 0, 0, 4 * I, -6 * I, -4 * I}},
        {"width:2in,height:4in,fit:cover,content-align:top", {4 * I, 0, 0, 4 * I, -5 * I, -4 * I}},
        /* Stretch: each axis its own; nothing is free to align. */
        {"width:1in,height:3in,fit:stretch", {I, 0, 0, 3 * I, -I, -3 * I}},
        {"width:1in,height:3in,fit:stretch,content-align:bottom-left",
         {I, 0, 0, 3 * I, -I, -3 * I}},
        /* A box the content's size: only the content's start moves. */
        {"width:1in,height:1in,fit:stretch", {I, 0, 0, I, -I, -I}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[512];
        snprintf(source, sizeof(source), BODY("\\group(x:1in,y:1in,%s){" RECT "}"), cases[i].group);
        doc d;
        CHECK(ready_doc(&d, source));
        const litryn_publishing_node *g = group_at(&d, 0);
        const int64_t *f = cases[i].fit;
        CHECK(map_is(&litryn_publishing_node_effect(&d.view, g)->fit_matrix, f[0], f[1], f[2], f[3],
                     f[4], f[5]));
        /* The group's own space is its box's; its children's is through the fit. */
        CHECK(map_is(&g->world, I, 0, 0, I, I, I));
        CHECK(map_is(&g->content, f[0], 0, 0, f[3], f[4] + I, f[5] + I));
        CHECK(map_is(&leaf_at(&d, 0)->world, f[0], 0, 0, f[3], f[4] + I, f[5] + I));
        CHECK(!litryn_publishing_effect_is_translation(litryn_publishing_node_effect(&d.view, g)));
        doc_close(&d);
    }
    /* A third of an inch: 2^32 / 3 rounds down, and so does the offset's magnitude. */
    doc d;
    CHECK(ready_doc(&d, BODY("\\group(width:1in,height:3in,fit:stretch){\\rectangle(x:1in,y:0in,"
                             "width:3in,height:3in,"
                             ")}")));
    CHECK(map_is(&group_effect_at(&d, 0)->fit_matrix, INT64_C(1431655765), 0, 0, I,
                 -INT64_C(1431655765), 0));
    const litryn_publishing_effect *third = group_effect_at(&d, 0);
    CHECK(third->fit_scale[0].numerator == 1 && third->fit_scale[0].denominator == 3 &&
          third->fit_offset[0].absolute.numerator == 1 &&
          third->fit_offset[0].absolute.denominator == 3 && third->fit_offset[0].absolute.negative);
    doc_close(&d);
    /* Nested: the inner group stretches a 4in by 2in rectangle into its inch, so it occupies
     * (1in, 1in) to (2in, 2in) of the outer, which contains that in two inches. */
    CHECK(ready_doc(&d, BODY("\\group(width:2in,height:2in,fit:contain){"
                             "\\group(x:1in,y:1in,width:1in,height:1in,fit:stretch,"
                             "clip:bounds){\\rectangle(x:0in,y:0in,width:4in,"
                             "height:2in," COLOR ")}}")));
    CHECK(map_is(&group_effect_at(&d, 0)->fit_matrix, 2 * I, 0, 0, 2 * I, -2 * I, -2 * I));
    CHECK(map_is(&group_effect_at(&d, 1)->fit_matrix, I / 4, 0, 0, I / 2, 0, 0));
    CHECK(map_is(&group_at(&d, 1)->world, 2 * I, 0, 0, 2 * I, 0, 0));
    CHECK(map_is(&leaf_at(&d, 0)->world, I / 2, 0, 0, I, 0, 0));
    doc_close(&d);
    /* A turned child is bounded by its turned corners: (0, -1in) to (2in, 0), contained at half
     * size and centred down the box. */
    CHECK(ready_doc(&d, BODY("\\group(width:1in,height:1in,fit:contain){"
                             "\\group(rotation:90deg){\\rectangle("
                             "x:0in,y:0in,width:1in,height:2in," COLOR ")}}")));
    CHECK(map_is(&group_effect_at(&d, 0)->fit_matrix, I / 2, 0, 0, I / 2, 0, 3 * I / 4));
    doc_close(&d);
    /* A group's own transform comes after its fit: content = world * fit. */
    CHECK(ready_doc(&d, BODY("\\group(x:1in,y:2in,rotation:-90deg,width:2in,height:2in,"
                             "fit:contain){" RECT "}")));
    CHECK(map_is(&group_at(&d, 0)->world, 0, I, -I, 0, I, 2 * I));
    CHECK(map_is(&group_effect_at(&d, 0)->fit_matrix, 2 * I, 0, 0, 2 * I, -2 * I, -2 * I));
    CHECK(map_is(&leaf_at(&d, 0)->world, 0, 2 * I, -2 * I, 0, 3 * I, 0));
    doc_close(&d);
    /* A frame under fit keeps its own coordinates: its text composes in them, and a caret maps
     * through the frame's world, which holds the fit. */
    CHECK(ready_doc(&d, "\\story(s,through:[f]){Words.}\n" BODY(
                            "\\group(x:1in,y:1in,width:1in,height:1in,fit:stretch){"
                            "\\frame(f,x:0in,y:0in,width:2in,height:4in)}")));
    CHECK(map_is(&node_named(&d, "f")->world, I / 2, 0, 0, I / 4, I, I));
    CHECK(litryn_publishing_frame_at(d.view.order, 0)
              .definition->lengths[LITRYN_PUBLISHING_WIDTH]
              .absolute.numerator == 2);
    doc_close(&d);
    puts("PASS group fit: contain, cover, stretch and alignment against hand matrices");
    return true;
}

/* `clip: outline` (LANGUAGE §5): the children's combined outline in the clip's coordinates.
 * One child's is its outline exactly as drawn; more are their union on the boolean grid; a line
 * adds nothing; a use of an artwork is refused. */
static bool clip_outline(void)
{
    const int64_t I = INCH;
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    const litryn_publishing_hint outline = LITRYN_PUBLISHING_HINT_CLIP_OUTLINE;
    CHECK(LITRYN_PUBLISHING_HINT_CLIP_OUTLINE == 186);
    CHECK(refused_at(BODY("\\group(clip:outline){\\line(x:0in,y:0in,to:(x:1in,y:0in))}"), no,
                     outline, "outline){"));
    CHECK(refused_at(BODY("\\group(clip:outline){}"), no, outline, "outline){"));
    CHECK(refused_at(
        BODY("\\group(clip:outline){\\group(clip:bounds,width:1in,height:1in){" RECT "}}"), no,
        outline, "bounds,"));
    CHECK(refused_at("\\artwork(art){" RECT "}\n" BODY("\\group(clip:outline){\\art(x:0in,y:0in)}"),
                     no, outline, "(x:0in,y:0in)"));
    /* One ellipse: its six segments, as drawn, moved by its x and y. */
    doc d;
    CHECK(ready_doc(&d, BODY("\\group(x:1in,clip:outline){\\ellipse(x:1in,y:2in,width:2in,"
                             "height:1in," COLOR ")}")));
    const litryn_publishing_effect *e = group_effect_at(&d, 0);
    CHECK(e->clip_outline && e->clip != SIZE_MAX && !e->clip_id[0] && !e->clip_bounds);
    const litryn_publishing_shape *row = &d.view.shapes[e->clip];
    litryn_path_segment ring[6];
    CHECK(litryn_path_ellipse_segments(I, 2 * I, 3 * I, 3 * I, ring) == LITRYN_OK);
    CHECK(row->segment_count == 6 && same_segments(d.view.path_segments + row->segments, ring, 6));
    doc_close(&d);
    /* Two overlapping squares and a line: one ring around both squares, (0, 0) to (3in, 2in). A
     * fitted group's outline is in its box's coordinates: there, halved. */
    static const char *const cases[2] = {
        BODY("\\group(clip:outline){\\rectangle(x:0in,y:0in,width:2in,height:2in," COLOR ")"
             "\\rectangle(x:1in,y:0in,width:2in,height:1in," COLOR ")"
             "\\line(x:0in,y:1in,to:(x:3in,y:0in))}"),
        BODY("\\group(width:1.5in,height:1in,fit:contain,clip:outline){"
             "\\rectangle(x:0in,y:0in,width:2in,height:2in," COLOR ")"
             "\\rectangle(x:1in,y:0in,width:2in,height:1in," COLOR ")}")};
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(ready_doc(&d, cases[k]));
        e = group_effect_at(&d, 0);
        row = &d.view.shapes[e->clip];
        int64_t extent[4];
        CHECK(row->segment_count &&
              litryn_path_bounds(d.view.path_segments + row->segments, row->segment_count, extent));
        CHECK(extent[0] == 0 && extent[1] == 0 && extent[2] == (k ? 3 * I / 2 : 3 * I) &&
              extent[3] == (k ? I : 2 * I));
        size_t moves = 0;
        for (size_t s = 0; s < row->segment_count; ++s)
        {
            moves += d.view.path_segments[row->segments + s].verb == LITRYN_PATH_MOVE;
        }
        CHECK(moves == 1);
        doc_close(&d);
    }
    /* Under an arrangement each child is where it stands: a row of a 1in and a 2in square, 1in
     * apart, centred down the row: (0, 0.5in) to (1in, 1.5in) and (2in, 0) to (4in, 2in). */
    CHECK(ready_doc(&d, BODY("\\group(arrange:row,gap:1in,clip:outline){"
                             "\\rectangle(width:1in,height:1in," COLOR ")"
                             "\\rectangle(width:2in,height:2in," COLOR ")}")));
    e = group_effect_at(&d, 0);
    row = &d.view.shapes[e->clip];
    CHECK(row->segment_count == 10);
    const litryn_path_segment *rings = d.view.path_segments + row->segments;
    int64_t boxes[2][4];
    CHECK(litryn_path_bounds(rings, 5, boxes[0]) && litryn_path_bounds(rings + 5, 5, boxes[1]));
    const size_t small = boxes[0][2] - boxes[0][0] == I ? 0 : 1;
    CHECK(boxes[small][0] == 0 && boxes[small][1] == I / 2 && boxes[small][2] == I &&
          boxes[small][3] == 3 * I / 2);
    CHECK(boxes[1 - small][0] == 2 * I && boxes[1 - small][1] == 0 &&
          boxes[1 - small][2] == 4 * I && boxes[1 - small][3] == 2 * I);
    doc_close(&d);
    /* A frame and an image are their boxes: one rectangle each, here side by side. */
    CHECK(ready_doc(&d, "\\story(s,through:[f]){x}\n" BODY(
                            "\\group(clip:outline){\\frame(f,x:0in,y:0in,width:1in,height:2in)"
                            "\\image(\"r.png\",x:1in,y:0in,width:1in)}")));
    e = group_effect_at(&d, 0);
    row = &d.view.shapes[e->clip];
    int64_t extent[4];
    CHECK(row->segment_count &&
          litryn_path_bounds(d.view.path_segments + row->segments, row->segment_count, extent));
    CHECK(extent[0] == 0 && extent[1] == 0 && extent[2] == 2 * I && extent[3] == 2 * I);
    doc_close(&d);
    puts("PASS clip: outline: the children's outline, exact for one, their union for more");
    return true;
}

/* Arrange (LANGUAGE §5), worked by hand: cells from (0, 0) row by row, a column as wide as its
 * widest child and a row as tall as its tallest, `gap` between, each child in its cell by
 * content-align (centre when unsaid), whatever its own x and y. */
static bool arrange_places(void)
{
    const int64_t I = INCH;
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    const litryn_publishing_hint arrange = LITRYN_PUBLISHING_HINT_GROUP_ARRANGE;
    CHECK(LITRYN_PUBLISHING_HINT_GROUP_ARRANGE == 185);
    CHECK(refused_at(BODY("\\group(arrange:stack){" RECT "}"), no, arrange, "stack){"));
    CHECK(refused_at(BODY("\\group(arrange:grid){" RECT "}"), no, arrange, "arrange:grid"));
    CHECK(refused_at(BODY("\\group(arrange:row,columns:7){" RECT "}"), no, arrange, "7){"));
    CHECK(refused_at(BODY("\\group(arrange:grid,columns:7,rows:9){" RECT "}"), no, arrange, "9){"));
    CHECK(refused_at(BODY("\\group(arrange:grid,columns:0){" RECT "}"), no, arrange, "0){"));
    CHECK(refused_at(BODY("\\group(arrange:grid,columns:1.5){" RECT "}"), no, arrange, "1.5){"));
    CHECK(refused_at(BODY("\\group(gap:1in){" RECT "}"), no, arrange, "1in){\\rect"));
    /* content-align needs fit or arrange; an arranged child needs bounds, which a use has as its
     * artwork's extent, drawn with the inputs it gives. */
    CHECK(refused_at(BODY("\\group(content-align:top){" RECT "}"), no,
                     LITRYN_PUBLISHING_HINT_GROUP_BOX, "top){"));
    {
        doc arranged;
        CHECK(ready_doc(&arranged, "\\artwork(art){" RECT
                                   "}\n" BODY("\\group(arrange:row){\\art(x:0in,y:0in)}")));
        doc_close(&arranged);
    }
    {
        doc arranged;
        CHECK(ready_doc(&arranged, "\\artwork(art,inputs:(at:1in)){\\rectangle(x:at,y:1in,"
                                   "width:1in,height:1in," COLOR
                                   ")}\n" BODY("\\group(arrange:row){\\art(at:2in)}")));
        doc_close(&arranged);
    }
    /* A row: 1in by 2in, 2in by 1in at (5in, 5in), 1in square; gap 0.5in; centred down the row's
     * 2in. Its children take no x or y. */
    doc d;
    CHECK(ready_doc(&d, BODY("\\group(x:1in,y:1in,arrange:row,gap:0.5in){"
                             "\\rectangle(width:1in,height:2in," COLOR ")"
                             "\\rectangle(x:5in,y:5in,width:2in,height:1in," COLOR ")"
                             "\\rectangle(width:1in,height:1in," COLOR ")}")));
    const litryn_publishing_node *g = group_at(&d, 0);
    CHECK(litryn_publishing_node_effect(&d.view, g)->arrange == LITRYN_PUBLISHING_ARRANGE_ROW &&
          !litryn_publishing_effect_is_neutral(litryn_publishing_node_effect(&d.view, g)));
    CHECK(map_is(&leaf_at(&d, 0)->world, I, 0, 0, I, I, I));
    CHECK(map_is(&leaf_at(&d, 1)->world, I, 0, 0, I, I + 3 * I / 2 - 5 * I, I + I / 2 - 5 * I));
    CHECK(map_is(&leaf_at(&d, 2)->world, I, 0, 0, I, I + 4 * I, I + I / 2));
    CHECK(leaf_effect_at(&d, 1)->arranged && !leaf_effect_at(&d, 1)->has_translate);
    /* Dense rows: the arranging group and each child it moves have effects of their own. */
    CHECK(d.view.effect_count == 4 && d.view.wrap_count == 0);
    doc_close(&d);
    /* A plain group and plain shapes share the neutral effect and have no wrap: no rows, the
     * identity map. */
    CHECK(ready_doc(&d, BODY("\\group{\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ")"
                             "\\rectangle(x:2in,y:1in,width:1in,height:1in," COLOR ")}"
                             "\\rectangle(x:3in,y:1in,width:1in,height:1in," COLOR ")")));
    CHECK(d.view.node_count == 4 && d.view.effect_count == 0 && d.view.wrap_count == 0);
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        const litryn_publishing_effect *e =
            litryn_publishing_node_effect(&d.view, &d.view.nodes[i]);
        CHECK(litryn_publishing_effect_is_neutral(e) && map_is(&e->matrix, I, 0, 0, I, 0, 0));
    }
    doc_close(&d);
    /* A group's opacity and wrap give it rows of its own; its shape has none. */
    CHECK(ready_doc(&d, BODY("\\group(wrap:bounds,opacity:50%){\\rectangle(x:1in,y:1in,"
                             "width:1in,height:1in," COLOR ")}")));
    CHECK(d.view.node_count == 2 && d.view.effect_count == 1 && d.view.wrap_count == 1 &&
          d.view.nodes[1].effect == 0 && d.view.nodes[1].wrap == 0);
    doc_close(&d);
    /* A column, aligned right: widths 1in and 2in. */
    CHECK(ready_doc(&d, BODY("\\group(arrange:column,content-align:right){"
                             "\\rectangle(width:1in,height:2in," COLOR ")"
                             "\\rectangle(width:2in,height:1in," COLOR ")}")));
    CHECK(map_is(&leaf_at(&d, 0)->world, I, 0, 0, I, I, 0));
    CHECK(map_is(&leaf_at(&d, 1)->world, I, 0, 0, I, 0, 2 * I));
    doc_close(&d);
    /* A grid two rows high, so two columns for three children, top-left: column widths 2in and
     * 1in, row heights 1in and 3in, gap 0.25in; a line occupies its length. */
    CHECK(
        ready_doc(&d, BODY("\\group(arrange:grid,rows:2,gap:0.25in,content-align:top-left){"
                           "\\rectangle(width:2in,height:1in," COLOR ")"
                           "\\rectangle(width:1in,height:0.5in," COLOR ")"
                           "\\group(x:3in){\\rectangle(x:0in,y:1in,width:1in,height:3in," COLOR ")}"
                           "\\line(to:(x:1in,y:0in))}")));
    CHECK(map_is(&leaf_at(&d, 0)->world, I, 0, 0, I, 0, 0));
    CHECK(map_is(&leaf_at(&d, 1)->world, I, 0, 0, I, 2 * I + I / 4, 0));
    /* The inner group is moved, its own x cancelled; its child keeps its place inside it. */
    CHECK(map_is(&group_at(&d, 1)->world, I, 0, 0, I, 0, I + I / 4 - I));
    CHECK(map_is(&leaf_at(&d, 2)->world, I, 0, 0, I, 0, I + I / 4 - I));
    CHECK(map_is(&leaf_at(&d, 3)->world, I, 0, 0, I, 2 * I + I / 4, I + I / 4));
    doc_close(&d);
    /* Arrange comes before fit: the row's bounds, 3in by 1in, contained in 6in by 6in. */
    CHECK(ready_doc(&d, BODY("\\group(width:6in,height:6in,fit:contain,arrange:row){"
                             "\\rectangle(x:4in,width:1in,height:1in," COLOR ")"
                             "\\rectangle(width:2in,height:1in," COLOR ")}")));
    CHECK(map_is(&group_effect_at(&d, 0)->fit_matrix, 2 * I, 0, 0, 2 * I, 0, 2 * I));
    CHECK(map_is(&leaf_at(&d, 1)->world, 2 * I, 0, 0, 2 * I, 2 * I, 2 * I));
    doc_close(&d);
    /* Groups in one another, as many as the language takes, are each measured once, whatever holds
     * them: with two more measures at every level the innermost of these would take 3^15 of them.
     */
    {
        enum
        {
            LEVELS = 15
        };

        static const char opening[] =
            "\\group(arrange:column,gap:0.25in){\\rectangle(width:1in,height:1in," COLOR ")";
        char body[sizeof(opening) * LEVELS + LEVELS + 256];
        size_t used = (size_t)snprintf(body, sizeof(body), "%s", PAGE "{");
        for (size_t i = 0; i < LEVELS; ++i)
        {
            used += (size_t)snprintf(body + used, sizeof(body) - used, "%s", opening);
        }
        memset(body + used, '}', LEVELS);
        snprintf(body + used + LEVELS, sizeof(body) - used - LEVELS, "}\n");
        CHECK(ready_doc(&d, body));
        for (size_t i = 0; i < LEVELS; ++i)
        {
            CHECK(map_is(&leaf_at(&d, i)->world, I, 0, 0, I, 0, (int64_t)i * (I + I / 4)));
        }
        doc_close(&d);
    }
    puts("PASS group arrange: row, column and grid against hand matrices; located refusals");
    return true;
}

/* The oracle of the fit: an image fitted by its group paints where a figure's picture of the same
 * box and fit, placed by its own calculation, puts it. The picture is 1000 by 500 pixels. */
static bool fit_matches_picture_fit(void)
{
    static const char *const fits[] = {"cover", "contain"};
    static const char *const sizes[][2] = {{"1in", "1in"}, {"2in", "0.75in"}, {"0.5in", "3in"}};
    static const litryn_quantity_length boxes[][2] = {
        {{{1, 1, false}, {0, 1, false}}, {{1, 1, false}, {0, 1, false}}},
        {{{2, 1, false}, {0, 1, false}}, {{3, 4, false}, {0, 1, false}}},
        {{{1, 2, false}, {0, 1, false}}, {{3, 1, false}, {0, 1, false}}}};
    for (size_t f = 0; f < 2; ++f)
    {
        for (size_t z = 0; z < 3; ++z)
        {
            char source[1024];
            snprintf(source, sizeof(source),
                     BODY("\\group(x:1in,y:2in,width:%s,height:%s,fit:%s,clip:bounds){"
                          "\\image(\"r.png\",x:0in,y:0in)}"),
                     sizes[z][0], sizes[z][1], fits[f]);
            doc d;
            CHECK(ready_doc(&d, source));
            const litryn_publishing_node *a = kind_at(&d, LITRYN_PUBLISHING_NODE_IMAGE, 0);
            const litryn_publishing_node *g = group_at(&d, 0);
            const litryn_publishing_image *image = &d.view.images[a->object];
            const litryn_publishing_resource *file = &d.view.resources[image->resource];
            litryn_publishing_image_box box;
            CHECK(litryn_publishing_picture_materialize(boxes[z], file,
                                                        f ? LITRYN_PUBLISHING_FIT_CONTAIN
                                                          : LITRYN_PUBLISHING_FIT_COVER,
                                                        4, true, &box) == LITRYN_OK);
            litryn_publishing_image_box own;
            CHECK(litryn_publishing_image_materialize(image, file, &own) == LITRYN_OK);
            /* The image's corners through its world, against the picture's, moved to the group's
             * place. */
            int64_t corner[4];
            CHECK(litryn_affine_apply(&a->world, own.image[0], own.image[1], &corner[0],
                                      &corner[1]) == LITRYN_OK);
            CHECK(litryn_affine_apply(&a->world, own.image[2], own.image[3], &corner[2],
                                      &corner[3]) == LITRYN_OK);
            /* And the box's corners through the group's own space, against the picture's box. */
            int64_t clip[4];
            const size_t row = litryn_publishing_node_effect(&d.view, g)->clip;
            const litryn_path_segment *ring = d.view.path_segments + d.view.shapes[row].segments;
            CHECK(litryn_affine_apply(&g->world, ring[0].x[0], ring[0].y[0], &clip[0], &clip[1]) ==
                  LITRYN_OK);
            CHECK(litryn_affine_apply(&g->world, ring[2].x[0], ring[2].y[0], &clip[2], &clip[3]) ==
                  LITRYN_OK);
            const int64_t place[2] = {INCH, 2 * INCH};
            for (size_t k = 0; k < 4; ++k)
            {
                const int64_t off = corner[k] - (box.image[k] + place[k % 2]);
                const int64_t clip_off = clip[k] - (box.frame[k] + place[k % 2]);
                /* The fit's scale rounds once to Q31.32, which the image's 1000/72in-wide
                 * coordinates carry: a few units, a few billionths of an inch. */
                if (off > 8 || off < -8 || clip_off)
                {
                    fprintf(stderr, "%s %s x %s: corner %zu off by %lld, clip by %lld\n", fits[f],
                            sizes[z][0], sizes[z][1], k, (long long)off, (long long)clip_off);
                    return false;
                }
            }
            doc_close(&d);
        }
    }
    puts("PASS group fit: an image fitted by its group lands where a figure picture's fit puts it");
    return true;
}

/* The image tools act on the image's group (LANGUAGE §5): Fit once writes a group's fit as the
 * image's own placement; Crop and Fit edit the image's only-child group in place, or wrap the
 * image in a new one, in one plan. s.png is 8 by 6 pixels, so 4in wide is 3in tall. */
static bool image_tool_actions(void)
{
#define LENGTH(n, d) n, d, false
#define S_IMAGE(place) "\\image(\"s.png\"," place ")"
#define CROP(x, y, w, h, ix, iy, iw) \
    do \
    { \
        tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_CROP, "image:0", NULL); \
        t.q.dx = length_of(x); \
        t.q.dy = length_of(y); \
        t.q.width = length_of(w); \
        t.q.height = length_of(h); \
        t.q.placed[0] = length_of(ix); \
        t.q.placed[1] = length_of(iy); \
        t.q.placed[2] = length_of(iw); \
    } while (0)
#define FIT(fit, position) \
    do \
    { \
        tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_FIT, "image:0", NULL); \
        strcpy(t.name, fit); \
        t.q.content_align = position; \
        t.q.clear = !(fit)[0]; \
    } while (0)
    tree t;
    /* Fit once: contain into a 2in square, from the top: the image's x, y and width; the group
     * keeps its box and clip and loses its fit and content-align. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_FIT_ONCE, "image:0", NULL);
    CHECK(plan_is(BODY("\\group(x:1in,y:1in,width:2in,height:2in,fit:contain,content-align:"
                       "bottom,clip:bounds){" S_IMAGE("x:0in,y:0in,width:4in") "}"),
                  &t.q,
                  BODY("\\group(x:1in,y:1in,width:2in,height:2in,clip:bounds){" S_IMAGE(
                      "x:0in,y:0.5in,width:2in") "}"),
                  NULL));
    /* Cover overflows its box, and a height gives way to the width: thirds of an inch, exact in
     * points. */
    CHECK(plan_is(
        BODY("\\group(width:2in,height:2in,fit:cover){" S_IMAGE("x:0in,y:0in,height:3in") "}"),
        &t.q, BODY("\\group(width:2in,height:2in){" S_IMAGE("x:-24pt,y:0in,width:192pt") "}"),
        NULL));
    /* At its natural size, 1/9in by 1/12in: the width it is fitted to follows y. */
    CHECK(plan_is(
        BODY("\\group(width:2in,height:2in,fit:contain){" S_IMAGE("x:0in,y:0in") "}"), &t.q,
        BODY("\\group(width:2in,height:2in){" S_IMAGE("x:0in,y:0.25in,width:2in") "}"), NULL));
    /* No group, no fit, a stretch: nothing to write as the image's own. */
    CHECK(plan_refuses(BODY(S_IMAGE("x:0in,y:0in,width:4in")), &t.q, LITRYN_PUBLISHING_TREE_NO_FIT,
                       NULL));
    CHECK(plan_refuses(BODY("\\group(width:2in,height:2in){" S_IMAGE("x:0in,y:0in,width:4in") "}"),
                       &t.q, LITRYN_PUBLISHING_TREE_NO_FIT, NULL));
    CHECK(plan_refuses(
        BODY("\\group(width:2in,height:2in,fit:stretch){" S_IMAGE("x:0in,y:0in,width:4in") "}"),
        &t.q, LITRYN_PUBLISHING_TREE_NO_FIT, NULL));
    /* A group with another child fits them together: not the image's alone. */
    CHECK(plan_refuses(BODY("\\group(width:2in,height:2in,fit:contain){" S_IMAGE(
                           "x:0in,y:0in,width:4in") RECT "}"),
                       &t.q, LITRYN_PUBLISHING_TREE_NO_FIT, NULL));

    /* Crop with no group: a new one wraps the image, its box the window in the image's unit,
     * clip: bounds; the image's coordinates become the window's. */
    CROP(LENGTH(2, 1), LENGTH(3, 2), LENGTH(2, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1),
         LENGTH(4, 1));
    CHECK(plan_is(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                  BODY("\\group(x: 2in, y: 1.5in, width: 2in, height: 1in, clip: bounds){" S_IMAGE(
                      "x:-1in,y:-0.5in,width:4in") "}"),
                  NULL));
    /* At its natural size, in a window over its corner, spaced or compact. */
    CROP(LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1),
         LENGTH(1, 9));
    CHECK(plan_is(BODY(S_IMAGE("x:1in,y:1in")), &t.q,
                  BODY("\\group(x: 1in, y: 1in, width: 1in, height: 1in, clip: bounds){" S_IMAGE(
                      "x:0in,y:0in,width:8pt") "}"),
                  NULL));
    t.q.compact = true;
    CHECK(plan_is(BODY(S_IMAGE("x:1in,y:1in")), &t.q,
                  BODY("\\group(x:1in,y:1in,width:1in,height:1in,clip:bounds){" S_IMAGE(
                      "x:0in,y:0in,width:8pt") "}"),
                  NULL));
    CROP(LENGTH(2, 1), LENGTH(3, 2), LENGTH(2, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1),
         LENGTH(4, 1));
    /* On its own line, the new group keeps the line's indentation and holds the image two
     * deeper. */
    CHECK(plan_is(PAGE "{\n  " S_IMAGE("x:1in,y:1in,width:4in") "\n}\n", &t.q,
                  PAGE "{\n  \\group(x: 2in, y: 1.5in, width: 2in, height: 1in, clip: bounds){\n"
                       "    " S_IMAGE("x:-1in,y:-0.5in,width:4in") "\n  }\n}\n",
                  NULL));
    /* Inside a group with other children, the new group is one of them. */
    CHECK(plan_is(BODY("\\group{" RECT S_IMAGE("x:1in,y:1in,width:4in") "}"), &t.q,
                  BODY("\\group{" RECT "\\group(x: 2in, y: 1.5in, width: 2in, height: 1in, clip: "
                       "bounds){" S_IMAGE("x:-1in,y:-0.5in,width:4in") "}}"),
                  NULL));
    /* Inside a turned group, the image's only one: a new group, in the turned coordinates. */
    CHECK(plan_is(BODY("\\group(rotation:30deg){" S_IMAGE("x:1in,y:1in,width:4in") "}"), &t.q,
                  BODY("\\group(rotation:30deg){\\group(x: 2in, y: 1.5in, width: 2in, height: "
                       "1in, clip: bounds){" S_IMAGE("x:-1in,y:-0.5in,width:4in") "}}"),
                  NULL));
    /* New fields join the first replaced one, so no two edits share a place. */
    CROP(LENGTH(1, 2), LENGTH(1, 4), LENGTH(2, 1), LENGTH(1, 1), LENGTH(0, 1), LENGTH(0, 1),
         LENGTH(4, 1));
    CHECK(plan_is(PAGE "{\n  \\group(x: 1in, y: 2in, width: 4in, height: 3in){\n  " S_IMAGE(
                      "x:0in,y:0in,width:4in") "\n  }\n}\n",
                  &t.q,
                  PAGE "{\n  \\group(x: 1.5in, clip: bounds, y: 2.25in, width: 2in, height: 1in){\n"
                       "  " S_IMAGE("x:-0.5in,y:-0.25in,width:4in") "\n  }\n}\n",
                  NULL));
    /* Its own group, edited in place: the window's corner moves the group, the box and clip are
     * the window's, and the fit goes; the image sits where the fit put it, at its new width. */
    CROP(LENGTH(0, 1), LENGTH(1, 4), LENGTH(2, 1), LENGTH(3, 2), LENGTH(0, 1), LENGTH(1, 4),
         LENGTH(2, 1));
    CHECK(plan_is(BODY("\\group(x:1in,y:1in,width:2in,height:2in,fit:contain){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  &t.q,
                  BODY("\\group(x:1in,y:1.25in,clip:bounds,width:2in,height:1.5in){" S_IMAGE(
                      "x:0in,y:0in,width:2in") "}"),
                  NULL));
    /* A second crop of that group: only what changes. */
    CROP(LENGTH(1, 2), LENGTH(0, 1), LENGTH(1, 1), LENGTH(3, 2), LENGTH(0, 1), LENGTH(0, 1),
         LENGTH(2, 1));
    CHECK(plan_is(BODY("\\group(x:1in,y:1in,width:2in,height:1.5in,clip:bounds){" S_IMAGE(
                      "x:0in,y:0in,width:2in") "}"),
                  &t.q,
                  BODY("\\group(x:1.5in,y:1in,width:1in,height:1.5in,clip:bounds){" S_IMAGE(
                      "x:-0.5in,y:0in,width:2in") "}"),
                  NULL));
    /* Refusals: a field reading a shared value, an artwork's input, a comment, a window with no
     * area, and what is no image. */
    CROP(LENGTH(2, 1), LENGTH(3, 2), LENGTH(2, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1),
         LENGTH(4, 1));
    CHECK(plan_refuses("\\let(m:1in)\n" BODY(S_IMAGE("x:m,y:1in,width:4in")), &t.q,
                       LITRYN_PUBLISHING_TREE_RELATIONSHIP, NULL));
    CHECK(plan_refuses("\\artwork(card,inputs:(w:1in)){" S_IMAGE("x:w,y:1in,width:4in") "}\n" BODY(
                           "\\card(x:0in,y:0in)"),
                       &t.q, LITRYN_PUBLISHING_TREE_RELATIONSHIP, NULL));
    CHECK(plan_refuses(BODY(S_IMAGE("x:1in\n-- here\n+ 0in,y:1in,width:4in")), &t.q,
                       LITRYN_PUBLISHING_TREE_COMMENT, NULL));
    t.q.width = length_of(0, 1, false);
    CHECK(plan_refuses(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                       LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    CROP(LENGTH(2, 1), LENGTH(3, 2), LENGTH(2, 1), LENGTH(1, 1), LENGTH(1, 1), LENGTH(1, 1),
         LENGTH(4, 1));
    /* A stretch has no placement one length could keep. */
    CHECK(plan_refuses(
        BODY("\\group(width:2in,height:2in,fit:stretch){" S_IMAGE("x:1in,y:1in,width:4in") "}"),
        &t.q, LITRYN_PUBLISHING_TREE_NO_FIT, NULL));
    /* Under a fitted group, which would fit the window and the image again with the rest. */
    CHECK(plan_refuses(BODY("\\group(width:4in,height:4in,fit:contain){" RECT S_IMAGE(
                           "x:1in,y:1in,width:4in") "}"),
                       &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
    CHECK(plan_refuses(BODY("\\group(width:4in,height:4in,fit:contain){\\group{" S_IMAGE(
                           "x:1in,y:1in,width:4in") "}" RECT "}"),
                       &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_CROP, "shape:0", NULL);
    CHECK(plan_refuses(BODY(RECT), &t.q, LITRYN_PUBLISHING_TREE_NOT_SHARED, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_CROP, "gone", NULL);
    CHECK(plan_refuses(BODY(RECT), &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    /* No image has that name. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_IMAGE_CROP, "i", NULL);
    CHECK(plan_refuses(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN,
                       NULL));

    /* Fit, with no group: the image's rectangle becomes a new group's box, so nothing moves. */
    FIT("contain", 4);
    CHECK(plan_is(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                  BODY("\\group(x: 1in, y: 1in, width: 4in, height: 3in, fit: contain){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  NULL));
    FIT("cover", 0);
    CHECK(plan_is(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                  BODY("\\group(x: 1in, y: 1in, width: 4in, height: 3in, fit: cover, "
                       "content-align: top-left){" S_IMAGE("x:0in,y:0in,width:4in") "}"),
                  NULL));
    /* Its own group with a box: its fit and content-align, the centre written as none. */
    CHECK(plan_is(BODY("\\group(width:2in,height:2in,fit:contain,content-align:top){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  &t.q,
                  BODY("\\group(width:2in,height:2in,fit:cover,content-align:top-left){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  NULL));
    /* The same fit again is no edit. */
    CHECK(plan_is(BODY("\\group(width:2in,height:2in,fit:cover,content-align:top-left){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  &t.q,
                  BODY("\\group(width:2in,height:2in,fit:cover,content-align:top-left){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  NULL));
    FIT("stretch", 4);
    CHECK(plan_is(
        BODY("\\group(width:2in,height:2in,fit:contain,content-align:top){" S_IMAGE(
            "x:0in,y:0in,width:4in") "}"),
        &t.q,
        BODY("\\group(width:2in,height:2in,fit:stretch){" S_IMAGE("x:0in,y:0in,width:4in") "}"),
        NULL));
    /* Its own group with no box: the group moves to the image's corner and takes its size. */
    FIT("contain", 4);
    CHECK(plan_is(BODY("\\group(x:1in){" S_IMAGE("x:1in,y:1in,width:4in") "}"), &t.q,
                  BODY("\\group(x:2in,y:1in,width:4in,height:3in,fit:contain){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  NULL));
    /* None removes a fit and its content-align, and with no fit changes nothing. */
    FIT("", 4);
    CHECK(plan_is(BODY("\\group(width:2in,height:2in,fit:contain,content-align:top){" S_IMAGE(
                      "x:0in,y:0in,width:4in") "}"),
                  &t.q, BODY("\\group(width:2in,height:2in){" S_IMAGE("x:0in,y:0in,width:4in") "}"),
                  NULL));
    CHECK(plan_is(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                  BODY(S_IMAGE("x:1in,y:1in,width:4in")), NULL));
    FIT("fill", 4);
    CHECK(plan_refuses(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                       LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    FIT("contain", 9);
    CHECK(plan_refuses(BODY(S_IMAGE("x:1in,y:1in,width:4in")), &t.q,
                       LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
#undef FIT
#undef CROP
#undef S_IMAGE
#undef LENGTH
    puts("PASS image tools: Fit once, Crop and Fit edit the image's group or wrap the image");
    return true;
}

/* Arrange in the inspector (LANGUAGE §5): each field one edit of the group's options; a grid
 * always has its count, a count and a gap need what they belong to, and an arranged child does
 * not move alone. */
static bool arrange_actions(void)
{
    static const char plain[] = BODY("\\group{" RECT "}");
#define ARRANGED(fields) BODY("\\group(" fields "){" RECT "}")
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ARRANGE;
    strcpy(t.name, "row");
    CHECK(plan_is(plain, &t.q, ARRANGED("arrange: row"), NULL));
    CHECK(plan_is(ARRANGED("arrange:grid,columns:3"), &t.q, ARRANGED("arrange:row"), NULL));
    strcpy(t.name, "grid");
    CHECK(plan_is(plain, &t.q, ARRANGED("arrange: grid, columns: 2"), NULL));
    CHECK(plan_is(ARRANGED("arrange:column,gap:1mm"), &t.q,
                  ARRANGED("arrange:grid,columns:2,gap:1mm"), NULL));
    strcpy(t.name, "stack");
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.clear = true;
    CHECK(plan_is(ARRANGED("arrange:grid,rows:2,gap:1mm"), &t.q, plain, NULL));
    t.q.clear = false;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROWS;
    t.q.ratio[0] = (litryn_quantity_rational){4, 1, false};
    CHECK(plan_is(ARRANGED("arrange:grid,columns:3"), &t.q, ARRANGED("arrange:grid,rows:4"), NULL));
    CHECK(plan_refuses(ARRANGED("arrange:row"), &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    t.q.ratio[0] = (litryn_quantity_rational){3, 2, false};
    CHECK(plan_refuses(ARRANGED("arrange:grid,columns:3"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY,
                       NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_GAP;
    t.q.width = length_of(10, 127, false);
    CHECK(plan_is(ARRANGED("arrange:row"), &t.q, ARRANGED("gap:2mm,arrange:row"), NULL));
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    t.q.clear = true;
    CHECK(plan_is(ARRANGED("arrange:row,gap:2mm"), &t.q, ARRANGED("arrange:row"), NULL));
    t.q.clear = false;
    /* Content-align arranges too. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CONTENT_ALIGN;
    strcpy(t.name, "top");
    CHECK(plan_is(ARRANGED("arrange:row"), &t.q, ARRANGED("content-align:top,arrange:row"), NULL));
    /* A child placed by the arrangement moves with its group. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "#1", NULL);
    t.q.dx = length_of(1, 1, false);
    CHECK(plan_refuses(ARRANGED("arrange:row"), &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
#undef ARRANGED
    puts("PASS group arrange actions: arrange, a grid's count and the gap, each one edit");
    return true;
}

/* One field of a text wrap, `edge` of its gap from 1. */
typedef struct wrap_set
{
    litryn_publishing_tree_field field;
    unsigned edge;
    const char *value;
} wrap_set;

static bool wraps_to(const char *source, const char *id, wrap_set set, const char *expected)
{
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, id, NULL);
    t.q.field = set.field;
    t.q.specified = set.edge;
    t.q.name = set.value;
    return plan_is(source, &t.q, expected, NULL);
}

/* The text wrap of a group, a drawn shape, an image, a use and a decoration, as one writer writes
 * it: a new option last in its list, in the list's spacing; `none` takes the gap and the side out
 * with it and `both` and no gap are no option, each written where the object's style gives another;
 * an edge opens the record of the four sides, which four alike close again. */
static bool tree_wraps(void)
{
#define WRAPPED(fields) BODY("\\group(" fields "){" RECT "}")
#define DRAWN(fields) BODY("\\rectangle(x:0in,y:0in,width:1in,height:1in" fields ")")
#define PICTURE(fields) BODY("\\image(\"r.png\"" fields ")")
#define USED(use) "\\artwork(art){" RECT "}\n" BODY(use)
#define DECORATED(entry) \
    "\\artwork(art){" RECT "}\n\\page(p,width:4in,height:4in,decorations:[" entry "]){}\n"
#define STYLED(object) "\\style(w,wrap:bounds,wrap-gap:4pt,wrap-side:left)\n" object
#define SHARED(object) "\\let(air:3mm)\n" object

    static const litryn_publishing_tree_field kind = LITRYN_PUBLISHING_TREE_FIELD_WRAP,
                                              gap = LITRYN_PUBLISHING_TREE_FIELD_WRAP_GAP,
                                              side = LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE;

    const struct
    {
        const char *source, *id;
        wrap_set set;
        const char *expected;
    } rows[] = {
        {BODY("\\group{" RECT "}"), "group:0", {kind, 0, "bounds"}, WRAPPED("wrap: bounds")},
        {BODY("\\group{" RECT "}"), "group:0", {kind, 0, "outline"}, WRAPPED("wrap: outline")},
        {WRAPPED("wrap:jump,wrap-gap:2pt"),
         "group:0",
         {kind, 0, "none"},
         BODY("\\group{" RECT "}")},
        {WRAPPED("x:1in,wrap:bounds,wrap-gap:2pt,wrap-side:left"),
         "group:0",
         {kind, 0, "none"},
         WRAPPED("x:1in")},
        {WRAPPED("wrap:bounds,wrap-gap:2pt,wrap-side:left"),
         "group:0",
         {kind, 0, "jump"},
         WRAPPED("wrap:jump,wrap-gap:2pt")},
        {WRAPPED("wrap:bounds"), "group:0", {gap, 0, "3mm"}, WRAPPED("wrap:bounds,wrap-gap:3mm")},
        {WRAPPED("wrap:bounds,wrap-gap:3mm"), "group:0", {gap, 0, "0mm"}, WRAPPED("wrap:bounds")},
        {WRAPPED("wrap:bounds,wrap-gap:3mm"), "group:0", {gap, 0, ""}, WRAPPED("wrap:bounds")},
        {WRAPPED("wrap: bounds, wrap-gap: 3mm"),
         "group:0",
         {gap, 1, "2pt"},
         WRAPPED("wrap: bounds, wrap-gap: (top: 2pt, right: 3mm, bottom: 3mm, left: 3mm)")},
        {WRAPPED("wrap:bounds,wrap-gap:3mm"),
         "group:0",
         {gap, 6, "5mm"},
         WRAPPED("wrap:bounds,wrap-gap:(top:3mm,bottom:3mm,inside:3mm,outside:5mm)")},
        {WRAPPED("wrap:bounds,wrap-gap:(top:2pt,right:3mm,bottom:3mm,left:3mm)"),
         "group:0",
         {gap, 1, "3mm"},
         WRAPPED("wrap:bounds,wrap-gap:3mm")},
        {WRAPPED("wrap:bounds,wrap-gap:(top:3mm,bottom:3mm,inside:3mm,outside:5mm)"),
         "group:0",
         {gap, 6, "3mm"},
         WRAPPED("wrap:bounds,wrap-gap:3mm")},
        {WRAPPED("wrap:bounds,wrap-gap:(top:2pt,left:3mm)"),
         "group:0",
         {gap, 1, "0pt"},
         WRAPPED("wrap:bounds,wrap-gap:(left:3mm)")},
        {WRAPPED("wrap:bounds,wrap-gap:(left:3mm)"),
         "group:0",
         {gap, 4, ""},
         WRAPPED("wrap:bounds")},
        {WRAPPED("wrap:bounds"),
         "group:0",
         {gap, 3, "1cm"},
         WRAPPED("wrap:bounds,wrap-gap:(bottom:1cm)")},
        {WRAPPED("wrap:bounds"),
         "group:0",
         {side, 0, "largest"},
         WRAPPED("wrap:bounds,wrap-side:largest")},
        {WRAPPED("wrap:bounds,wrap-side:largest"),
         "group:0",
         {side, 0, "both"},
         WRAPPED("wrap:bounds")},
        /* Over what its style gives. */
        {STYLED(WRAPPED("style:w")),
         "group:0",
         {side, 0, "both"},
         STYLED(WRAPPED("style:w,wrap-side:both"))},
        {STYLED(WRAPPED("style:w")),
         "group:0",
         {gap, 0, "0mm"},
         STYLED(WRAPPED("style:w,wrap-gap:0mm"))},
        {STYLED(WRAPPED("style:w")),
         "group:0",
         {gap, 0, ""},
         STYLED(WRAPPED("style:w,wrap-gap:0pt"))},
        {STYLED(WRAPPED("style:w")),
         "group:0",
         {kind, 0, "none"},
         STYLED(WRAPPED("style:w,wrap:none"))},
        {STYLED(WRAPPED("wrap-gap:2pt,style:w")),
         "group:0",
         {kind, 0, "none"},
         STYLED(WRAPPED("style:w,wrap:none"))},
        {STYLED(WRAPPED("wrap:jump,style:w")),
         "group:0",
         {kind, 0, "none"},
         STYLED(WRAPPED("wrap:none,style:w"))},
        /* A drawn shape's and an image's. */
        {DRAWN(""), "shape:0", {kind, 0, "bounds"}, DRAWN(",wrap:bounds")},
        {DRAWN(",wrap:bounds"), "shape:0", {gap, 0, "9pt"}, DRAWN(",wrap:bounds,wrap-gap:9pt")},
        {DRAWN(",wrap:outline,wrap-gap:2pt,fill:black"),
         "shape:0",
         {kind, 0, "none"},
         DRAWN(",fill:black")},
        {STYLED(DRAWN(",style:w")),
         "shape:0",
         {side, 0, "both"},
         STYLED(DRAWN(",style:w,wrap-side:both"))},
        {PICTURE(",x:1in,y:1in"),
         "image:0",
         {kind, 0, "outline"},
         PICTURE(",x:1in,y:1in,wrap:outline")},
        {PICTURE(",wrap:outline"),
         "image:0",
         {side, 0, "right"},
         PICTURE(",wrap:outline,wrap-side:right")},
        {PICTURE(",wrap:outline,wrap-gap:2pt,wrap-side:left,x:1in"),
         "image:0",
         {kind, 0, "none"},
         PICTURE(",x:1in")},
        /* A use's, and a decoration's in its `decorations:` entry, where a bare name becomes a
         * call. */
        {USED("\\art"), "#1", {kind, 0, "jump"}, USED("\\art(wrap: jump)")},
        {USED("\\art(x:1in)"), "#1", {kind, 0, "jump"}, USED("\\art(x:1in,wrap:jump)")},
        {DECORATED("art"), "#1", {kind, 0, "jump"}, DECORATED("\\art(wrap: jump)")},
        {DECORATED("\\art"), "#1", {kind, 0, "jump"}, DECORATED("\\art(wrap: jump)")},
        {DECORATED("\\art(wrap:bounds)"),
         "#1",
         {gap, 0, "9pt"},
         DECORATED("\\art(wrap:bounds,wrap-gap:9pt)")},
        {DECORATED("\\art(wrap:bounds,wrap-gap:9pt)"), "#1", {kind, 0, "none"}, DECORATED("\\art")},
    };

    for (size_t k = 0; k < sizeof(rows) / sizeof(*rows); ++k)
    {
        if (!wraps_to(rows[k].source, rows[k].id, rows[k].set, rows[k].expected))
        {
            fprintf(stderr, "wrap row %zu\n", k);
            CHECK(false);
        }
    }

    /* What is left as it is: a value read from \\let, whose own place changes it, whole or one edge
     * of it; one side named both ways; a comment where the change goes; a frame, which has none. */
    const struct
    {
        const char *source, *id;
        wrap_set set;
        litryn_publishing_tree_refusal refusal;
    } refused[] = {
        {SHARED(WRAPPED("wrap:bounds,wrap-gap:air")),
         "group:0",
         {gap, 0, "2mm"},
         LITRYN_PUBLISHING_TREE_RELATIONSHIP},
        {SHARED(WRAPPED("wrap:bounds,wrap-gap:air")),
         "group:0",
         {gap, 2, "2mm"},
         LITRYN_PUBLISHING_TREE_RELATIONSHIP},
        {SHARED(WRAPPED("wrap:bounds,wrap-gap:(top:air)")),
         "group:0",
         {gap, 1, "2mm"},
         LITRYN_PUBLISHING_TREE_RELATIONSHIP},
        {WRAPPED("wrap:bounds,wrap-gap:(top:2mm,left:3mm)"),
         "group:0",
         {gap, 5, "2mm"},
         LITRYN_PUBLISHING_TREE_VALUE_INVALID},
        {WRAPPED("wrap:bounds -- why\n,wrap-gap:2mm"),
         "group:0",
         {kind, 0, "none"},
         LITRYN_PUBLISHING_TREE_COMMENT},
        {WRAPPED("x:1in, -- why\nwrap:bounds"),
         "group:0",
         {kind, 0, "none"},
         LITRYN_PUBLISHING_TREE_COMMENT},
        {BODY("\\frame(f,x:1in,y:1in,width:2in,height:2in){Some text}"),
         "f",
         {kind, 0, "bounds"},
         LITRYN_PUBLISHING_TREE_NOT_SHARED},
    };

    for (size_t k = 0; k < sizeof(refused) / sizeof(*refused); ++k)
    {
        tree t;
        tree_init(&t, LITRYN_PUBLISHING_TREE_SET, refused[k].id, NULL);
        t.q.field = refused[k].set.field;
        t.q.specified = refused[k].set.edge;
        t.q.name = refused[k].set.value;
        if (!plan_refuses(refused[k].source, &t.q, refused[k].refusal, NULL))
        {
            fprintf(stderr, "refused wrap row %zu\n", k);
            CHECK(false);
        }
    }
#undef SHARED
#undef STYLED
#undef DECORATED
#undef USED
#undef PICTURE
#undef DRAWN
#undef WRAPPED
    return true;
}

/* Planners write a box, a fit and its alignment, and never a document the graph refuses. */
static bool fit_actions(void)
{
    static const char plain[] = BODY("\\group{" RECT "}");
#define FIT_WITH(fields) BODY("\\group(" fields "){" RECT "}")
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_BOX;
    t.q.width = length_of(2, 1, false);
    t.q.height = length_of(1, 2, false);
    CHECK(plan_is(plain, &t.q, FIT_WITH("width: 144pt, height: 36pt"), NULL));
    CHECK(
        plan_is(FIT_WITH("width:1in,height:1in"), &t.q, FIT_WITH("width:2in,height:0.5in"), NULL));
    t.q.height = length_of(0, 1, false);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    /* Clearing the box takes what needs it along. */
    t.q.clear = true;
    CHECK(plan_is(FIT_WITH("width:1in,height:1in,fit:cover,content-align:top,clip:bounds"), &t.q,
                  plain, NULL));
    t.q.clear = false;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_FIT;
    strcpy(t.name, "stretch");
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    CHECK(plan_is(FIT_WITH("width:1in,height:1in"), &t.q,
                  FIT_WITH("fit:stretch,width:1in,height:1in"), NULL));
    strcpy(t.name, "fill");
    CHECK(plan_refuses(FIT_WITH("width:1in,height:1in"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY,
                       NULL));
    t.q.clear = true;
    CHECK(plan_is(FIT_WITH("width:1in,height:1in,fit:cover,content-align:top"), &t.q,
                  FIT_WITH("width:1in,height:1in"), NULL));
    t.q.clear = false;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CONTENT_ALIGN;
    strcpy(t.name, "bottom-right");
    CHECK(
        plan_refuses(FIT_WITH("width:1in,height:1in"), &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    CHECK(plan_is(FIT_WITH("width:1in,height:1in,fit:cover,content-align:top"), &t.q,
                  FIT_WITH("width:1in,height:1in,fit:cover,content-align:bottom-right"), NULL));
    strcpy(t.name, "middle");
    CHECK(plan_refuses(FIT_WITH("width:1in,height:1in,fit:cover"), &t.q,
                       LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    /* A blend mode (LANGUAGE §5) by its name; clearing it is normal. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_BLEND;
    strcpy(t.name, "multiply");
    CHECK(plan_is(plain, &t.q, FIT_WITH("blend: multiply"), NULL));
    strcpy(t.name, "color-dodge");
    CHECK(plan_is(FIT_WITH("blend:screen"), &t.q, FIT_WITH("blend:color-dodge"), NULL));
    strcpy(t.name, "plus");
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.clear = true;
    CHECK(plan_is(FIT_WITH("blend:screen"), &t.q, plain, NULL));
    t.q.clear = false;
    /* Blending has no flat form: such a group is not taken apart. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "group:0", NULL);
    CHECK(plan_refuses(FIT_WITH("blend:multiply"), &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    CHECK(plan_refuses(FIT_WITH("shadow:black"), &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    /* A shadow's and a glow's parts (LANGUAGE §5), each merged into the written option. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SHADOW;
    t.q.specified = 4; /* The effect itself, with its defaults. */
    CHECK(plan_is(plain, &t.q, FIT_WITH("shadow: black"), NULL));
    CHECK(plan_refuses(FIT_WITH("shadow:black"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.specified = 2; /* Blur, in millimetres where exact. */
    t.q.width = length_of(10, 127, false);
    CHECK(plan_is(plain, &t.q, FIT_WITH("shadow: (blur: 2mm)"), NULL));
    CHECK(plan_is(FIT_WITH("shadow:black"), &t.q, FIT_WITH("shadow:(paint:black,blur:2mm)"), NULL));
    CHECK(plan_is(FIT_WITH("shadow:(opacity:50%,blur:1mm, paint:white)"), &t.q,
                  FIT_WITH("shadow:(paint:white,blur:2mm,opacity:50%)"), NULL));
    t.q.width = length_of(0, 1, false); /* Zero: a hard shade. */
    CHECK(plan_is(plain, &t.q, FIT_WITH("shadow: (blur: 0pt)"), NULL));
    t.q.width = length_of(1, 1, true);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.specified = 1; /* Offset: in the shadow's millimetres, a third of an inch in points. */
    t.q.dx = length_of(1, 3, false);
    t.q.dy = length_of(5, 127, true);
    CHECK(plan_is(FIT_WITH("shadow:(blur:3mm)"), &t.q,
                  FIT_WITH("shadow:(offset:(x:24pt,y:-1mm),blur:3mm)"), NULL));
    t.q.specified = 3; /* Opacity. */
    t.q.ratio[0] = (litryn_quantity_rational){2, 5, false};
    CHECK(plan_is(FIT_WITH("shadow:black"), &t.q, FIT_WITH("shadow:(paint:black,opacity:40%)"),
                  NULL));
    t.q.ratio[0] = (litryn_quantity_rational){3, 2, false};
    CHECK(plan_refuses(FIT_WITH("shadow:black"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.specified = 0; /* Paint, by a colour's name or as (r:, g:, b:). */
    strcpy(t.name, "white");
    CHECK(plan_is(FIT_WITH("shadow:(blur:3mm)"), &t.q, FIT_WITH("shadow:(paint:white,blur:3mm)"),
                  NULL));
    CHECK(plan_is(FIT_WITH("shadow:black"), &t.q, FIT_WITH("shadow:white"), NULL));
    t.name[0] = 0;
    t.q.rgb[0] = 10;
    t.q.rgb[1] = 20;
    t.q.rgb[2] = 30;
    CHECK(plan_is(FIT_WITH("shadow:black"), &t.q, FIT_WITH("shadow:(r:10,g:20,b:30)"), NULL));
    strcpy(t.name, "nothing");
    CHECK(plan_refuses(FIT_WITH("shadow:black"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    /* Any colour by name, CMYK too, and a gradient for a blurred shade, never a hard one. */
#define SWATCHED(fields) \
    "\\let(dusk:\\linear-gradient([black,white]),ink:(c:0%,m:50%,y:0%,k:0%))\n" FIT_WITH(fields)
    strcpy(t.name, "dusk");
    CHECK(plan_is(SWATCHED("shadow:black"), &t.q, SWATCHED("shadow:dusk"), NULL));
    CHECK(plan_refuses(SWATCHED("shadow:(blur:0mm)"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    strcpy(t.name, "ink");
    CHECK(plan_is(SWATCHED("shadow:(blur:0mm)"), &t.q, SWATCHED("shadow:(paint:ink,blur:0mm)"),
                  NULL));
    t.name[0] = 0;
    t.q.specified = 2;
    t.q.width = length_of(0, 1, false);
    /* A part beside a paint that reads a shared value is that value's to change. */
    CHECK(plan_refuses(SWATCHED("shadow:(paint:dusk)"), &t.q, LITRYN_PUBLISHING_TREE_RELATIONSHIP,
                       NULL));
    t.q.specified = 0;
#undef SWATCHED
    t.name[0] = 0;
    /* Cleared parts go back to their defaults; a paint left alone is written alone; nothing left
     * is the default paint; clearing the effect removes it. */
    t.q.clear = true;
    t.q.specified = 2;
    CHECK(plan_is(FIT_WITH("shadow:(paint:white,blur:3mm)"), &t.q, FIT_WITH("shadow:white"), NULL));
    CHECK(plan_is(FIT_WITH("shadow:(blur:3mm)"), &t.q, FIT_WITH("shadow:black"), NULL));
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.specified = 4;
    CHECK(plan_is(FIT_WITH("shadow:(paint:white,blur:3mm)"), &t.q, plain, NULL));
    /* A feather: a length in millimetres where exact; clearing removes it. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_FEATHER;
    t.q.clear = false;
    t.q.width = length_of(15, 127, false);
    CHECK(plan_is(plain, &t.q, FIT_WITH("feather: 3mm"), NULL));
    CHECK(plan_is(FIT_WITH("feather:1mm"), &t.q, FIT_WITH("feather:3mm"), NULL));
    t.q.width = length_of(0, 1, false);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    t.q.clear = true;
    CHECK(plan_is(FIT_WITH("feather:1mm"), &t.q, plain, NULL));
    CHECK(tree_wraps());
    t.name[0] = 0;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_SHADOW;
    t.q.specified = 4;
    /* A glow has no offset. */
    t.q.clear = false;
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_GLOW;
    CHECK(plan_is(plain, &t.q, FIT_WITH("glow: white"), NULL));
    t.q.specified = 1;
    CHECK(plan_refuses(FIT_WITH("glow:white"), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "group:0", NULL);
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "group:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_CLIP;
    strcpy(t.name, "bounds");
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    CHECK(plan_is(FIT_WITH("width:1in,height:1in"), &t.q,
                  FIT_WITH("clip:bounds,width:1in,height:1in"), NULL));
    t.q.clear = true;
    CHECK(plan_is(FIT_WITH("width:1in,height:1in,clip:bounds"), &t.q,
                  FIT_WITH("width:1in,height:1in"), NULL));
    /* A leaf has no box. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "shape:0", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_BOX;
    t.q.width = t.q.height = length_of(1, 1, false);
    CHECK(plan_refuses(plain, &t.q, LITRYN_PUBLISHING_TREE_NOT_GROUP, NULL));
    /* Fitting has no flat form, and what joins a fitted group would be fitted with the rest. */
    static const char fitted[] = BODY("\\group(width:2in,height:2in,fit:contain){" RECT RECT
                                      "\\group(x:1in){" RECT "}}\\group{" RECT "}");
    tree_init(&t, LITRYN_PUBLISHING_TREE_UNGROUP, "group:0", NULL);
    CHECK(plan_refuses(fitted, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:3", NULL);
    strcpy(t.target, "group:0");
    CHECK(plan_refuses(fitted, &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
    strcpy(t.target, "group:1");
    CHECK(plan_refuses(fitted, &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
    /* A leaf leaving it cannot hold the fit; a group can, as a matrix. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:0", NULL);
    strcpy(t.target, "group:2");
    CHECK(plan_refuses(fitted, &t.q, LITRYN_PUBLISHING_TREE_COORDINATES, NULL));
    /* Reordering inside it keeps its bounds. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:0", NULL);
    strcpy(t.target, "group:0");
    CHECK(plan_is(fitted, &t.q,
                  BODY("\\group(width:2in,height:2in,fit:contain){" RECT "\\group(x:1in){" RECT
                       "}" RECT "}\\group{" RECT "}"),
                  NULL));
    /* Removing its last content would leave nothing to fit. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "shape:0", "shape:1");
    strcpy(t.ids[t.q.count++], "group:1");
    CHECK(plan_refuses(fitted, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "shape:2", "shape:1");
    strcpy(t.ids[t.q.count++], "shape:0");
    CHECK(plan_refuses(fitted, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    /* Nor may a move take its last content away. */
    static const char only[] = BODY("\\group(width:2in,height:2in,fit:contain){\\group("
                                    "x:1in){" RECT "}}\\group{" RECT "}");
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "group:1", NULL);
    strcpy(t.target, "group:2");
    CHECK(plan_refuses(only, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "shape:0", NULL);
    CHECK(plan_refuses(only, &t.q, LITRYN_PUBLISHING_TREE_EFFECT, NULL));
    /* Moving it moves its own x and y. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "group:0", NULL);
    t.q.dx = length_of(1, 1, false);
    CHECK(plan_is(fitted, &t.q,
                  BODY("\\group(x:1in,width:2in,height:2in,fit:contain){" RECT RECT
                       "\\group(x:1in){" RECT "}}\\group{" RECT "}"),
                  NULL));
#undef FIT_WITH
    puts("PASS group fit: box, fit, alignment and bounds planners");
    return true;
}

/* A group leaving a fitted group keeps its appearance with a matrix that holds the fit. */
static bool fit_reparent_keeps_appearance(void)
{
    static const char source[] = PAGE
        "{\\group(x:1in,y:1in,width:1in,height:3in,fit:cover){\\group(x:0.5in){"
        "\\rectangle(x:2in,y:1in,width:1in,height:1in," COLOR ")}" RECT "}\n\\group{" RECT "}}\n";
    litryn_affine before, after;
    CHECK(world_of(source, 2, &before));
    doc d;
    CHECK(doc_open(&d, source));
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_MOVE, "group:1", NULL);
    strcpy(t.target, "group:2");
    tree keyed;
    tree_keys(&d, &t.q, &keyed);
    litryn_publishing_arrange_plan plan = {0};
    litryn_publishing_tree_refusal refusal = LITRYN_PUBLISHING_TREE_ACCEPTED;
    CHECK(litryn_publishing_tree_action(litryn_allocator_system(), d.report.result, d.source, ID,
                                        d.revision, &keyed.q, &plan, &refusal) == LITRYN_OK);
    CHECK(litryn_source_apply(d.source, d.revision, plan.edits.data, plan.edits.length) ==
          LITRYN_OK);
    const size_t length = litryn_source_length(d.source);
    char *moved = calloc(length + 1, 1);
    CHECK(moved && litryn_source_copy(d.source, litryn_source_revision(d.source), 0, length,
                                      moved) == LITRYN_OK);
    litryn_publishing_arrange_plan_destroy(&plan);
    doc_close(&d);
    CHECK(strstr(moved, "\\group(matrix:[") != NULL);
    CHECK(world_of(moved, 2, &after));
    free(moved);
    const int64_t b[6] = {before.a, before.b, before.c, before.d, before.e, before.f};
    const int64_t e[6] = {after.a, after.b, after.c, after.d, after.e, after.f};
    for (size_t k = 0; k < 6; ++k)
    {
        CHECK(e[k] - b[k] <= 4096 && b[k] - e[k] <= 4096);
    }
    puts("PASS group fit: reparenting out of a fitted group keeps appearance");
    return true;
}

/* `\document(non-printing: [...])` names declared layers, each once (LANGUAGE §7, §12). Their
 * content lays out: frames keep their rows and stories, flagged with the paint rows the output
 * leaves out; a story's frames are all printing or all not; its entries are no reference target
 * and are not read. */
static bool non_printing_graph(void)
{
#define LAYERED(more) "\\document(layers:[art,notes],default-layer:art" more ")\n"
    CHECK(graph_refuses(LAYERED(",non-printing:[gone]") PAGE "{}\n", LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_LAYERS, "gone"));
    CHECK(graph_refuses(LAYERED(",non-printing:[notes,notes]") PAGE "{}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LAYERS, ",notes])"));
    CHECK(graph_refuses("\\document(non-printing:[notes])\n" PAGE "{}\n",
                        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LAYERS, "[notes]"));
    /* One layer named alone is the list of it (LANGUAGE "Values"): an undeclared one refuses. */
    CHECK(graph_refuses(LAYERED(",non-printing:gone") PAGE "{}\n", LITRYN_PUBLISHING_UNSUPPORTED,
                        LITRYN_PUBLISHING_HINT_LAYERS, "gone)"));

    /* One story read partly in output is pending: a problem at the frame that differs, the story
     * read as its first frame's (LANGUAGE "Problems and their stand-ins"). */
    CHECK(graph_refuses(
        LAYERED(",non-printing:[notes]") "\\story(s,through:[f,g]){x}\n" PAGE
                                         "{\\frame(f,x:1in,y:1in,width:2in,height:2in)"
                                         "\\group(layer:notes){\\frame(g,x:1in,y:4in,width:"
                                         "2in,height:2in)}}\n",
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_NON_PRINTING_THREAD, "\\frame(g"));
    CHECK(litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_NON_PRINTING_THREAD));
    static const char source[] =
        LAYERED(",non-printing:[notes]") "\\story(s,through:[f]){\\heading(a,level:1){A}\n\n"
                                         "See \\ref(b).}\n"
                                         "\\story(t,through:[g]){\\heading(b,level:1){B}}\n" PAGE
                                         "{\\frame(f,x:1in,y:1in,width:2in,height:2in)"
                                         "\\group(layer:notes){\\frame(g,x:1in,y:4in,width:"
                                         "2in,height:2in)" RECT "}}\n";
    doc d;
    CHECK(ready_doc(&d, source));
    CHECK(d.view.document_layer_count == 2 && !d.view.non_printing_layers[0] &&
          d.view.non_printing_layers[1]);
    size_t flagged = 0, rows = 0;
    for (size_t page = 0; page < d.view.page_count; ++page)
    {
        for (size_t i = 0; i < litryn_publishing_page_at(d.view.order, page).layer_count; ++i)
        {
            const litryn_publishing_layer local = litryn_publishing_layer_at(&d.view, page, i);
            const litryn_publishing_layer *row = &local;
            const bool under_note =
                row->node != SIZE_MAX &&
                (&d.view.nodes[row->node] == group_at(&d, 0) ||
                 d.view.nodes[row->node].parent == (size_t)(group_at(&d, 0) - d.view.nodes));
            flagged += row->non_printing;
            ++rows;
            if (row->kind == LITRYN_PUBLISHING_LAYER_FRAME)
            {
                CHECK(row->non_printing ==
                      !strcmp(litryn_publishing_frame_at(d.view.order, row->object).id, "g"));
                CHECK(litryn_publishing_frame_at(d.view.order, row->object).non_printing ==
                      row->non_printing);
            }
            CHECK(!under_note || row->non_printing);
        }
    }
    CHECK(rows == 4 && flagged == 3); /* f; the notes group, its frame g and its rectangle r. */
    const litryn_semantic_index *semantics = litryn_publishing_semantics(d.report.result);
    CHECK(litryn_semantic_issue_count(semantics) == 1);
    const litryn_semantic_issue issue =
        litryn_semantic_issue_at(semantics, &(litryn_semantic_records_cursor){0}, 0);
    CHECK(issue.kind == LITRYN_SEMANTIC_NON_PRINTING_TARGET && !strcmp(issue.label, "b"));
    const litryn_semantic_entry *b = litryn_semantic_find_label(semantics, "b");
    const litryn_semantic_entry *a = litryn_semantic_find_label(semantics, "a");
    CHECK(a && b && !a->non_printing && a->reading && b->non_printing && !b->reading);
    doc_close(&d);
    /* Printing again, the same document has no issue and reads both stories (the reference shows
     * the unnumbered heading's title, which it has). */
    CHECK(ready_doc(&d, LAYERED("") "\\story(s,through:[f]){\\heading(a,level:1){A}\n\n"
                                    "See \\ref(b, show: title).}\n"
                                    "\\story(t,through:[g]){\\heading(b,level:1){B}}\n" PAGE
                                    "{\\frame(f,x:1in,y:1in,width:2in,height:2in)"
                                    "\\group(layer:notes){\\frame(g,x:1in,y:4in,width:2in,"
                                    "height:2in)}}\n"));
    CHECK(!litryn_semantic_issue_count(litryn_publishing_semantics(d.report.result)));
    for (size_t page = 0; page < d.view.page_count; ++page)
    {
        for (size_t i = 0; i < litryn_publishing_page_at(d.view.order, page).layer_count; ++i)
        {
            CHECK(!litryn_publishing_layer_at(&d.view, page, i).non_printing);
        }
    }
    doc_close(&d);
#undef LAYERED
    puts("PASS non-printing: declared layers once; rows and frames flagged; no target; not read");
    return true;
}

/* Lines between objects (LANGUAGE "Lines between objects"): where each starts and how far it goes,
 * in inches, as worked out by hand from where its objects stand. */
static bool tied_lines(void)
{
#define A "\\rectangle(a,width:1in,height:1in," COLOR ")"
#define A2 "\\rectangle(width:1in,height:1in," COLOR ")"
#define B "\\rectangle(b,x:3in,width:1in,height:1in," COLOR ")"
#define INKED "stroke:(paint:black,width:0.1in)"
#define ARROW "stroke:(paint:black,width:0.1in,end:arrow)"

    static const struct
    {
        const char *source;
        double from[2], way[2];
    } lines[] = {
        /* Edge to edge, level; to a stroke's outer edge for a head's tip, and through it without.
         */
        {BODY(A B "\\line(from:a,to:b)"), {1, 0.5}, {2, 0}},
        {BODY("\\line(from:a,to:b)" B A), {1, 0.5}, {2, 0}},
        {BODY(A B "\\line(from:b,to:a)"), {3, 0.5}, {-2, 0}},
        {BODY(A "\\rectangle(b,x:3in,width:1in,height:1in," INKED ")\\line(from:a,to:b)"),
         {1, 0.5},
         {2, 0}},
        {BODY(A "\\rectangle(b,x:3in,width:1in,height:1in," INKED ")\\line(from:a,to:b," ARROW ")"),
         {1, 0.5},
         {1.65, 0}},
        {BODY(A "\\rectangle(b,x:3in,width:1in,height:1in,stroke:(bottom:black))"
                "\\line(from:a,to:b," ARROW ")"),
         {1, 0.5},
         {1.7, 0}},
        /* An outline: an ellipse's, a rounded corner's, a path's own two sides. */
        {BODY(A "\\ellipse(b,x:3in,y:3in,width:1in,height:1in," COLOR ")\\line(from:a,to:b)"),
         {1, 1},
         {2.5 - 0.35355339, 2.5 - 0.35355339}},
        {BODY("\\rectangle(a,width:1in,height:1in,corner:0.5in," COLOR ")"
              "\\rectangle(b,x:3in,y:3in,width:1in,height:1in,corner:0.5in," COLOR ")"
              "\\line(from:a,to:b)"),
         {0.85355339, 0.85355339},
         {3 - 0.70710678, 3 - 0.70710678}},
        {BODY(A "\\path(b,x:3in,y:0.5in," INKED "){\\to(x:1in,y:1in)\\to(x:0in,y:2in)}"
                "\\line(from:b.left,to:a.bottom)"),
         {3, 1.5},
         {-2.5, -0.5}},
        {BODY("\\path(b,x:3in," INKED "){\\to(x:1in,y:1in)\\to(x:0in,y:2in)}"
              "\\line(x:0in,y:1in,to:b)"),
         {0, 1},
         {3.5, 0}},
        {BODY("\\path(b,x:3in," COLOR "){\\to(x:1in,y:1in)\\to(x:0in,y:2in)}"
              "\\line(x:0in,y:1in,to:b)"),
         {0, 1},
         {3, 0}},
        /* A point of a box, the middle through its edge, and an end of the line's own. */
        {BODY(A B "\\line(from:a.right,to:b.top-left)"), {1, 0.5}, {2, -0.5}},
        {BODY(A B "\\line(from:a.bottom,to:b.center)"), {0.5, 1}, {3, -0.5}},
        {BODY(B "\\line(x:1in,y:0.5in,to:b)"), {1, 0.5}, {2, 0}},
        {BODY(A "\\line(from:a,to:(x:0in,y:2in))"), {0.5, 1}, {0, 2}},
        {BODY(A "\\line(from:a.right,to:(x:0in,y:2in))"), {1, 0.5}, {0, 2}},
        {"\\let(far:(x:0in,y:2in))\n" BODY(A "\\line(from:a,to:far)"), {0.5, 1}, {0, 2}},
        /* In the line's own coordinates where groups move, turn, scale and arrange. */
        {BODY(A
              "\\group(x:1in,y:1in){\\group(x:2in){\\rectangle(b,y:-1in,width:1in,height:1in," COLOR
              ")}\\line(from:a,to:b)}"),
         {0, -0.5},
         {2, 0}},
        {BODY(A "\\group(b,x:3in,scale:50%){\\rectangle(width:2in,height:2in," COLOR
                ")}\\line(from:a,to:b)"),
         {1, 0.5},
         {2, 0}},
        {BODY("\\group(arrange:row,gap:2in){\\frame(a,width:1in,height:3in){A}"
              "\\line(from:a,to:b)\\frame(b,width:1in,height:1in){B}}"),
         {1, 1.5},
         {2, 0}},
        {BODY("\\group(arrange:row,gap:2in){\\group{\\rectangle(a,width:1in,height:1in)}"
              "\\group(b){" A2 A2 "}\\line(from:a,to:b)}"),
         {1, 0.5},
         {2, 0}},
        /* An empty group keeps its cell of a grid. */
        {BODY("\\group(arrange:grid,columns:2,gap:1in){" A "\\group{}\\group{}" B
              "\\line(from:a,to:b.left)}"),
         {0.875, 1},
         {1.125, 1.5}},
        {BODY("\\group(width:4in,height:4in,fit:contain){\\rectangle(a,width:1in,height:1in)"
              "\\rectangle(b,x:1in,y:1in,width:1in,height:1in)\\line(from:a.left,to:b.right)}"),
         {0, 0.5},
         {2, 1}},
        {"\\artwork(tag){\\rectangle(width:1in,height:1in," COLOR
         ")}\n" BODY("\\tag(id:a)\\tag(x:3in,width:2in,id:b)\\line(from:a,to:b.left)"),
         {0.75 + 0.25, 0.5 + 0.5 * 0.5 / 2.5 * 1},
         {2, 1 - (0.5 + 0.5 * 0.5 / 2.5)}},
        /* A style's arrowhead. */
        {"\\style(for:\\line,stroke:(width:0.1in,end:arrow))\n" BODY(A B "\\line(from:a,to:b)"),
         {1, 0.5},
         {1.7, 0}},
        {"\\style(way,stroke:(width:0.1in,end:arrow,position:inside))\n" BODY(
             A "\\rectangle(b,x:3in,width:1in,height:1in,style:way)\\line(from:a,to:b,style:way)"),
         {1, 0.5},
         {1.7, 0}},
        /* Over one another they leave no way between their edges: from middle to middle. */
        {BODY(A "\\rectangle(b,x:0.5in,width:1in,height:1in," COLOR ")\\line(from:a,to:b)"),
         {0.5, 0.5},
         {0.5, 0}},
        /* Heads with no room keep an eighth of the way for the line. */
        {BODY(A "\\rectangle(b,x:1.4in,width:1in,height:1in," COLOR
                ")\\line(from:a,to:b,stroke:(paint:black,width:0.1in,start:arrow,end:arrow))"),
         {1.175, 0.5},
         {0.05, 0}},
    };

    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i)
    {
        doc d;
        CHECK(ready_doc(&d, lines[i].source));
        const litryn_publishing_graphic *line = NULL;
        for (size_t k = 0; k < d.view.graphic_count; ++k)
        {
            line = d.view.graphics[k].kind == LITRYN_PUBLISHING_LINE ? d.view.graphics + k : line;
        }
        bool same = line && line->ends && d.view.line_end_count == 1;
        double at[4] = {0};
        for (size_t k = 0; same && k < 4; ++k)
        {
            const litryn_quantity_rational *q = &line->lengths[k].absolute;
            at[k] = (double)q->numerator / (double)q->denominator * (q->negative ? -1 : 1);
            same = fabs(at[k] - (k < 2 ? lines[i].from[k] : lines[i].way[k - 2])) < 1.0 / 1024;
        }
        /* A level line is exactly level. */
        same = same && (lines[i].way[1] != 0 || at[3] == 0);
        if (!same)
        {
            fprintf(stderr, "tied line %zu: from %.4f %.4f by %.4f %.4f in\n%s\n", i, at[0], at[1],
                    at[2], at[3], lines[i].source);
        }
        doc_close(&d);
        CHECK(same);
    }

    static const struct
    {
        const char *source, *located;
        litryn_publishing_hint hint;
    } refused[] = {
        {BODY(A "\\line(from:a,to:gone)"), "gone", LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {BODY(A B "\\line(from:a,to:b.middle)"), "b.middle", LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {BODY(A B "\\line(from:a.left.top,to:b)"), "a.left.top",
         LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {BODY(A "\\line(from:(x:1in,y:1in),to:a)"), "(x:1in,y:1in)",
         LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {BODY(A "\\group(b){}\\line(from:a,to:b)"), "b)}", LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {BODY(A) "\\page(q,width:8in,height:9in){\\line(x:0in,y:0in,to:a)}\n", "a)}\n",
         LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {"\\artwork(t){" A "}\n" BODY("\\t\\line(x:0in,y:0in,to:a)"), "a)}\n",
         LITRYN_PUBLISHING_HINT_LINE_OBJECT},
        {BODY(A B "\\line(y:1in,from:a,to:b)"), "1in,from", LITRYN_PUBLISHING_HINT_LINE_ENDS},
        {BODY(A "\\line(from:a,to:a)"), "\\line(from:a,to:a)", LITRYN_PUBLISHING_HINT_LINE_ENDS},
        {BODY(A B "\\line(from:a,to:b,wrap:bounds)"), "bounds", LITRYN_PUBLISHING_HINT_WRAP_OBJECT},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(graph_refuses(refused[i].source, LITRYN_PUBLISHING_UNSUPPORTED, refused[i].hint,
                            refused[i].located));
    }
    CHECK(graph_refuses(BODY(A "\\line(from:a,to:(x:0in,y:0in))"), LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_OBJECT_BOX, "\\line(from"));
#undef ARROW
#undef INKED
#undef B
#undef A2
#undef A
    puts("PASS a line between objects goes from edge to edge or point to point, however they are "
         "placed, turned and arranged; one with nowhere to go is told");
    return true;
}

/* Labels on lines (LANGUAGE "Labels on lines"): where the top left of each stands, in inches, one
 * 0.8in wide and 0.2in high in a text of 0.2in, on a line 0.1in wide: a quarter of its text's size
 * and half the line's width from the line's middle. */
static bool labels_on_lines(void)
{
#define INKED "stroke:(paint:black,width:0.1in)"
#define TWO(at) \
    "\\rectangle(a,width:1in,height:1in," COLOR ")\\rectangle(b," at \
    ",width:1in,height:1in," COLOR ")"

#define EDGED "stroke:(paint:black,width:0.2in)"
#define HEADED "stroke:(paint:black,width:0.1in,end:arrow)"
#define THREE(way) \
    "\\group(arrange:" way ",gap:0.5in){\\rectangle(a,width:1in,height:1in," COLOR \
    ")\\rectangle(b,width:1in,height:1in," COLOR ")\\rectangle(c,width:1in,height:1in," COLOR ")"

    static const struct
    {
        const char *source;
        double place[2];
    } labels[] = {
        {BODY("\\line(x:1in,y:1in,to:(x:2in,y:0in)," INKED "){L}"), {1.6, 0.7}},
        {BODY("\\line(x:1in,y:1in,to:(x:2in,y:0in)," INKED ",label-side:bottom){L}"), {1.6, 1.1}},
        {BODY("\\line(x:1in,y:1in,to:(x:0in,y:2in)," INKED "){L}"), {1.1, 1.9}},
        {BODY("\\line(x:1in,y:1in,to:(x:0in,y:2in)," INKED ",label-side:left){L}"), {0.1, 1.9}},
        {BODY("\\line(x:1in,y:1in,to:(x:2in,y:0in)," INKED ",label-side:center){L}"), {1.6, 0.9}},
        /* Over all of a slanted line that stands below it. */
        {BODY("\\line(x:1in,y:1in,to:(x:2in,y:1in)," INKED "){L}"), {1.6, 1.0}},
        {BODY("\\line(x:1in,y:2in,to:(x:2in,y:-1in)," INKED "){L}"), {1.6, 1.0}},
        {BODY("\\line(x:1in,y:1in,to:(x:2in,y:0in)," INKED ",label-at:25%){L}"), {1.1, 0.7}},
        {BODY("\\line(x:1in,y:1in,to:(x:2in,y:0in)," INKED ",label-at:0.5in){L}"), {1.1, 0.7}},
        {"\\style(way,label-at:0.5in,label-side:bottom)\n" BODY(
             "\\line(x:1in,y:1in,to:(x:2in,y:0in)," INKED ",style:way){L}"),
         {1.1, 1.1}},
        /* A line with right angles: its longest piece, of pieces as long its last, and where it is
         * told to stand. */
        {BODY(TWO("x:3in,y:2in") "\\line(from:a,to:b,route:elbow," INKED "){L}"), {1.6, 1.2}},
        {BODY(TWO("x:0.5in,y:2in") "\\line(from:a,to:b,route:elbow," INKED "){L}"), {1.1, 1.65}},
        {BODY(TWO("x:3in,y:2in") "\\line(from:a,to:b,route:elbow,label-at:0.25in," INKED "){L}"),
         {0.6, 1.15}},
        /* A head ends outside its box's line, which makes its piece no shorter than the others. */
        {BODY("\\rectangle(a,width:1in,height:1in," EDGED ")\\rectangle(b,x:3in,y:1in,width:1in,"
              "height:1in," EDGED ")\\line(from:a,to:b,route:elbow," HEADED "){L}"),
         {2.05, 1.2}},
        /* Past a neighbour it goes round, on the right in a column and below in a row, its label
         * on the outside. */
        {BODY(THREE("column") "\\line(from:c,to:a,route:elbow," INKED "){L}}"), {1.29685, 1.9}},
        {BODY(THREE("column") "\\line(from:a,to:c,route:elbow," INKED "){L}}"), {1.29685, 1.9}},
        {BODY(THREE("row") "\\line(from:a,to:c,route:elbow," INKED "){L}}"), {1.6, 1.29685}},
        /* A neighbour is gone to straight, and a written side stays. */
        {BODY(THREE("column") "\\line(from:b,to:c,route:elbow," INKED "){L}}"), {0.6, 2.65}},
        {BODY(THREE("column") "\\line(from:c.left,to:a.left,route:elbow," INKED "){L}}"),
         {-1.09685, 1.9}},
    };

    const int64_t I = INCH;
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i)
    {
        doc d;
        CHECK(ready_doc(&d, labels[i].source));
        size_t node = SIZE_MAX;
        for (size_t k = 0; k < d.view.node_count; ++k)
        {
            node = d.view.nodes[k].label ? k : node;
        }
        CHECK(node != SIZE_MAX && d.view.nodes[node].kind == LITRYN_PUBLISHING_NODE_FRAME);
        const litryn_publishing_frame_fit fit =
            litryn_publishing_frame_at(d.view.order, d.view.nodes[node].object).definition->fit;
        CHECK(fit.spaced && fit.wide && fit.grow && d.view.grown_count == 3);
        int64_t measured[3];
        measured[fit.widened] = 8 * I / 10;
        measured[fit.grown] = measured[fit.size] = 2 * I / 10;
        const litryn_publishing_occurrences sizes = {.grown = measured, .grown_count = 3};
        CHECK(doc_build(&d, &sizes) && d.report.outcome == LITRYN_PUBLISHING_READY);
        const litryn_publishing_frame *label =
            litryn_publishing_frame_at(d.view.order, d.view.nodes[node].object).definition;
        double at[2];
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_quantity_rational *q = &label->lengths[LITRYN_PUBLISHING_X + k].absolute;
            at[k] = (double)q->numerator / (double)q->denominator * (q->negative ? -1 : 1);
        }
        const bool same = fabs(at[0] - labels[i].place[0]) < 1.0 / 1024 &&
                          fabs(at[1] - labels[i].place[1]) < 1.0 / 1024;
        if (!same)
        {
            fprintf(stderr, "label %zu at %.4f %.4f in\n%s\n", i, at[0], at[1], labels[i].source);
        }
        if (strstr(labels[i].source, "center"))
        {
            /* The line stops a quarter of the text's size before the label and goes on as far
             * behind it. */
            const litryn_publishing_graphic *line = d.view.graphics;
            const litryn_path_segment *s = d.view.path_segments + line->segments;
            CHECK(line->segment_count == 4 && s[2].verb == LITRYN_PATH_MOVE);
            CHECK(llabs(s[1].x[0] - 55 * I / 100) < 16 && llabs(s[2].x[0] - 145 * I / 100) < 16 &&
                  llabs(s[3].x[0] - 2 * I) < 16);
        }
        doc_close(&d);
        CHECK(same);
    }
#undef TWO
#undef THREE
#undef HEADED
#undef EDGED
#undef INKED
    puts("PASS a line's label stands beside its longest piece or where it is told to, and on the "
         "line, which stops for it");
    return true;
}

/* A line's two ends through the editor's actions: each stays with its object, or where it is drawn.
 */
static bool tied_line_plans(void)
{
#define BOX(name, x) "\\rectangle(" name "x:" x ",width:1in,height:1in," COLOR ")"
#define WAY(options) "\\line(" options ",stroke:(paint:black,width:0.1in))"
    tree t;
    /* A new name is its name at the lines tied to it, and nowhere else. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_RENAME, "a", NULL);
    strcpy(t.name, "check");
    CHECK(plan_is(
        BODY(BOX("a,", "0in") BOX("ab,", "3in") WAY("from:a.right,to:ab") WAY("x:1in,y:4in,to:a")),
        &t.q,
        BODY(BOX("check,", "0in") BOX("ab,", "3in") WAY("from:check.right,to:ab")
                 WAY("x:1in,y:4in,to:check")),
        NULL));
    /* And wherever the text refers to the object; not to a name the text has. */
#define NAMING(name) \
    "\\paginate(t){See \\ref(" name ") and \\link(" name "){it}, not \\ref(ab) or \\ref(h).\n\n" \
    "\\heading(h){A heading}}\n"
    CHECK(plan_is(NAMING("a") BODY(BOX("a,", "0in") BOX("ab,", "3in")), &t.q,
                  NAMING("check") BODY(BOX("check,", "0in") BOX("ab,", "3in")), NULL));
    strcpy(t.name, "h");
    CHECK(plan_refuses(NAMING("a") BODY(BOX("a,", "0in")), &t.q, LITRYN_PUBLISHING_TREE_NAME_TAKEN,
                       NULL));
#undef NAMING

    /* Without its object an end is the place where it is drawn. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "a", NULL);
    CHECK(plan_is(
        PAGE
        "{\n  " BOX("a,", "0in") "\n  " BOX("b,", "3in") "\n  " WAY("from:a.right,to:b") "\n}\n",
        &t.q, PAGE "{\n  " BOX("b,", "3in") "\n  " WAY("x:1in,y:0.5in,to:b") "\n}\n", NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "b", NULL);
    CHECK(plan_is(
        PAGE "{\n  " BOX("a,", "0in") "\n  " BOX("b,", "3in") "\n  " WAY("from:a,to:b") "\n}\n",
        &t.q, PAGE "{\n  " BOX("a,", "0in") "\n  " WAY("from:a,to:(x:2in,y:0in)") "\n}\n", NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "a", "b");
    CHECK(plan_is(
        PAGE "{\n  " BOX("a,", "0in") "\n  " BOX("b,", "3in") "\n  " WAY("from:a,to:b") "\n}\n",
        &t.q, PAGE "{\n  " WAY("x:1in,y:0.5in,to:(x:2in,y:0in)") "\n}\n", NULL));

    /* A line moves with its objects, and its free start moves. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:2", "shape:0");
    t.q.dx = length_of(1, 2, false);
    CHECK(plan_is(BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("from:a,to:b")), &t.q,
                  BODY(BOX("a,", "0.5in") BOX("b,", "3in") WAY("from:a,to:b")), NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:1", NULL);
    t.q.dx = length_of(1, 2, false);
    CHECK(plan_is(BODY(BOX("a,", "0in") WAY("x:1in,y:4in,to:a")), &t.q,
                  BODY(BOX("a,", "0in") WAY("x:1.5in,y:4in,to:a")), NULL));

    /* A copy of an object has a name of its own; one of a line goes between places. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_COPY, "a", NULL);
    t.q.dy = length_of(1, 2, false);
    CHECK(plan_is(PAGE "{\n  " BOX("a,", "0in") "\n}\n", &t.q,
                  PAGE "{\n  " BOX("a,", "0in") "\n  \\rectangle(a-2,x:0in,y:0.5in,width:1in,"
                                                "height:1in," COLOR ")\n}\n",
                  NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_COPY, "shape:2", NULL);
    t.q.dy = length_of(1, 2, false);
    CHECK(plan_is(PAGE "{\n  " BOX("a,", "0in") BOX("b,", "3in") "\n  " WAY("from:a,to:b") "\n}\n",
                  &t.q,
                  PAGE "{\n  " BOX("a,", "0in") BOX("b,", "3in") "\n  " WAY(
                      "from:a,to:b") "\n  " WAY("x:1in,y:1in,to:(x:2in,y:0in)") "\n}\n",
                  NULL));

    /* A line's label goes where its line does: in front, in a group with what stands behind it,
     * copied, and out. No change names it. */
#define LABELLED(y) "\\line(x:1in,y:" y ",to:(x:2in,y:0in),stroke:black,layer:ink){yes}"
#define LAYERED "\\document(layers: [paper, ink], default-layer: paper)\n" PAGE
    tree_init(&t, LITRYN_PUBLISHING_TREE_FRONT, "shape:0", NULL);
    CHECK(plan_is(LAYERED "{\n  " LABELLED("4in") "\n  " BOX("a,layer:ink,", "0in") "\n}\n", &t.q,
                  LAYERED "{\n  " BOX("a,layer:ink,", "0in") "\n  " LABELLED("4in") "\n}\n", NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "group:0", NULL);
    t.q.dy = length_of(1, 1, false);
    CHECK(plan_is(PAGE "{\n  \\group{\\line(x:1in,y:4in,to:(x:2in,y:0in)){yes}}\n}\n", &t.q,
                  PAGE "{\n  \\group{\\line(x:1in,y:5in,to:(x:2in,y:0in)){yes}}\n}\n", NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_COPY, "shape:0", NULL);
    t.q.dy = length_of(1, 1, false);
    CHECK(plan_is(LAYERED "{\n  " LABELLED("4in") "\n  " BOX("a,layer:ink,", "0in") "\n}\n", &t.q,
                  LAYERED "{\n  " LABELLED("4in") "\n  " LABELLED("5in") "\n  " BOX("a,layer:ink,",
                                                                                    "0in") "\n}\n",
                  NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "shape:0", NULL);
    CHECK(plan_is(LAYERED "{\n  " LABELLED("4in") "\n  " BOX("a,layer:ink,", "0in") "\n}\n", &t.q,
                  LAYERED "{\n  " BOX("a,layer:ink,", "0in") "\n}\n", NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "#1", NULL);
    CHECK(plan_refuses(LAYERED "{\n  " LABELLED("4in") "\n}\n", &t.q,
                       LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
#undef LAYERED
#undef LABELLED
    tree_init(&t, LITRYN_PUBLISHING_TREE_GROUP, "shape:0", "a");
    CHECK(plan_is(
        PAGE "{\n  \\line(x:1in,y:4in,to:(x:2in,y:0in)){yes}\n  " BOX("a,", "0in") "\n}\n", &t.q,
        PAGE "{\n  \\group{\n    \\line(x:1in,y:4in,to:(x:2in,y:0in)){yes}\n    " BOX(
            "a,", "0in") "\n  }\n}\n",
        NULL));

    /* Tied: at a point, and by name alone. An object without a name takes one. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TIE, "shape:2", NULL);
    t.q.specified = 3;
    strcpy(t.name, "a.right");
    strcpy(t.before, "b");
    CHECK(plan_is(BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("x:1in,y:4in,to:(x:1in,y:0in)")), &t.q,
                  BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("from:a.right,to:b")), NULL));
    strcpy(t.name, "#0.bottom");
    t.q.specified = 1;
    CHECK(plan_is(BODY(BOX("", "0in") BOX("b,", "3in") WAY("x:1in,y:4in,to:b")), &t.q,
                  BODY("\\rectangle(rectangle-1,x:0in,width:1in,height:1in," COLOR
                       ")" BOX("b,", "3in") WAY("from:rectangle-1.bottom,to:b")),
                  NULL));
    /* An end that stays where it is, and one put at a place. */
    strcpy(t.name, "a");
    CHECK(plan_is(BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("x:2in,y:3in,to:(x:1.5in,y:-2.5in)")),
                  &t.q, BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("from:a,to:(x:2.5in,y:0in)")),
                  NULL));
    t.q.specified = 2;
    t.before[0] = 0;
    t.q.width = length_of(4, 1, false);
    t.q.height = length_of(1, 2, false);
    CHECK(plan_is(BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("from:a,to:b")), &t.q,
                  BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("from:a,to:(x:3in,y:0in)")), NULL));
    t.q.specified = 1;
    t.name[0] = 0;
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(5, 1, false);
    CHECK(plan_is(BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("from:a,to:b")), &t.q,
                  BODY(BOX("a,", "0in") BOX("b,", "3in") WAY("x:1in,y:5in,to:b")), NULL));

    /* A new line, in the nearest group round both objects. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TIE, NULL, NULL);
    t.q.specified = 3;
    strcpy(t.target, "p");
    strcpy(t.name, "a.bottom");
    strcpy(t.before, "b.top");
    CHECK(plan_is(PAGE "{\n  \\group(arrange: column, gap: 1in){\n    " BOX(
                      "a,", "0in") "\n    " BOX("b,", "0in") "\n  }\n}\n",
                  &t.q,
                  PAGE
                  "{\n  \\group(arrange: column, gap: 1in){\n    " BOX("a,", "0in") "\n    " BOX(
                      "b,", "0in") "\n    \\line(from: a.bottom, to: b.top)\n  }\n}\n",
                  NULL));
    t.before[0] = 0;
    t.q.width = length_of(50, 127, false);
    t.q.height = length_of(5, 1, false);
    CHECK(plan_is(PAGE "{\n  " BOX("a,", "0in") "\n}\n", &t.q,
                  PAGE "{\n  " BOX("a,", "0in") "\n  \\line(from: a.bottom, to: (x: -2.5mm, y: "
                                                "101.5mm))\n}\n",
                  NULL));

    /* How a line goes and where its label stands. Straight, it has no turns; a style's route is
     * overruled where the line says so. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_SET, "shape:2", NULL);
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_ROUTE;
    strcpy(t.name, "elbow");
#define FLOW(styles, options) \
    styles BODY(BOX("a,", "0in") BOX("b,", "3in") "\\line(from:a,to:b" options "){yes}")
#define ELBOW "\\style(arrow,for:\\line,route:elbow)\n"
    CHECK(plan_is(FLOW("", ""), &t.q, FLOW("", ",route:elbow"), NULL));
    strcpy(t.name, "straight");
    CHECK(plan_is(FLOW("", ",route:elbow,turn-at:0.5in,corner:0.1in,label-at:20%"), &t.q,
                  FLOW("", ",label-at:20%"), NULL));
    CHECK(plan_is(FLOW(ELBOW, ""), &t.q, FLOW(ELBOW, ",route:straight"), NULL));
    CHECK(plan_is(FLOW(ELBOW, ",route:elbow"), &t.q, FLOW(ELBOW, ",route:straight"), NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_TURN_AT;
    strcpy(t.name, "8mm");
    CHECK(plan_is(FLOW(ELBOW, ""), &t.q, FLOW(ELBOW, ",turn-at:8mm"), NULL));
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_LABEL_SIDE;
    strcpy(t.name, "center");
    CHECK(plan_is(FLOW("", ",label-side:top"), &t.q, FLOW("", ",label-side:center"), NULL));
    t.q.clear = true;
    CHECK(plan_is(FLOW("", ",label-side:top"), &t.q, FLOW("", ""), NULL));
    /* Its label taken out with what says where it stands, and written, empty. */
    t.q.field = LITRYN_PUBLISHING_TREE_FIELD_LABEL;
    CHECK(plan_is(FLOW("", ",label-at:20%,stroke:black,label-side:top"), &t.q,
                  BODY(BOX("a,", "0in") BOX("b,", "3in") "\\line(from:a,to:b,stroke:black)"),
                  NULL));
    t.q.clear = false;
    CHECK(plan_is(BODY(BOX("a,", "0in") BOX("b,", "3in") "\\line(from:a,to:b)"), &t.q,
                  BODY(BOX("a,", "0in") BOX("b,", "3in") "\\line(from:a,to:b){}"), NULL));
    strcpy(t.ids[0], "a");
    CHECK(plan_refuses(FLOW("", ""), &t.q, LITRYN_PUBLISHING_TREE_NOT_SHARED, NULL));
#undef ELBOW
#undef FLOW

    /* Nothing to go to, itself, and what stands elsewhere. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_TIE, NULL, NULL);
    t.q.specified = 3;
    strcpy(t.target, "p");
    strcpy(t.name, "a.bottom");
    strcpy(t.before, "a");
    CHECK(plan_refuses(BODY(BOX("a,", "0in")), &t.q, LITRYN_PUBLISHING_TREE_GEOMETRY, NULL));
    strcpy(t.before, "gone");
    CHECK(plan_refuses(BODY(BOX("a,", "0in")), &t.q, LITRYN_PUBLISHING_TREE_UNKNOWN, NULL));
    strcpy(t.before, "c");
    CHECK(plan_refuses(
        BODY(BOX("a,", "0in")) "\\page(q,width:8in,height:9in){" BOX("c,", "0in") "}\n", &t.q,
        LITRYN_PUBLISHING_TREE_CROSS_OWNER, NULL));
    puts("PASS tied lines: renamed, deleted, moved, copied, tied and freed objects");
    return true;
#undef WAY
#undef BOX
}

/* `\\path` (LANGUAGE §3, §12): its segments in coordinates whose origin is its x and y, the
 * first outline starting there; `via` is a point the curve passes through halfway. */
static bool path_graph(void)
{
    const int64_t I = INCH;
    doc d;
    CHECK(ready_doc(&d, BODY("\\path(x:1in,y:2in,fill:(r:1,g:2,b:3),stroke:black){"
                             "\\to(x:1in,y:0in)\n"
                             "  \\to(x:1in,y:1in,via:(x:1.5in,y:0.5in)) \\close\n"
                             "\\move(x:-0.5in,y:0in)\\to(x:-0.5in,y:1in)}"
                             "\\path{\\move(x:1in/3,y:0in)\\to(x:0in,y:-1in)}")));
    CHECK(d.view.graphic_count == 2);
    const litryn_publishing_graphic *g = &d.view.graphics[0];
    CHECK(g->kind == LITRYN_PUBLISHING_PATH && g->shape == SIZE_MAX &&
          g->paints == (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED) &&
          g->lengths[0].absolute.numerator == 1 && g->lengths[1].absolute.numerator == 2 &&
          !g->lengths[2].absolute.numerator && !g->lengths[3].absolute.numerator &&
          g->lengths[4].absolute.numerator == 1 && g->lengths[4].absolute.denominator == 72);

    /* MOVE at the origin, LINE, the curve through (1.5in, 0.5in): its control point is
     * 2 (1.5in, 0.5in) - ((1in, 0in) + (1in, 1in)) / 2 = (2in, 0.5in); CLOSE; a second outline,
     * left open. */
    static const struct
    {
        litryn_path_verb verb;
        int64_t x[2], y[2];
    } want[] = {
        {LITRYN_PATH_MOVE, {0, 0}, {0, 0}},         {LITRYN_PATH_LINE, {I, 0}, {0, 0}},
        {LITRYN_PATH_QUAD, {2 * I, I}, {I / 2, I}}, {LITRYN_PATH_CLOSE, {0, 0}, {0, 0}},
        {LITRYN_PATH_MOVE, {-I / 2, 0}, {0, 0}},    {LITRYN_PATH_LINE, {-I / 2, 0}, {I, 0}}};

    CHECK(g->segment_count == sizeof(want) / sizeof(want[0]));
    const litryn_path_segment *segments = d.view.path_segments + g->segments;
    for (size_t i = 0; i < g->segment_count; ++i)
    {
        CHECK(segments[i].verb == want[i].verb && segments[i].x[0] == want[i].x[0] &&
              segments[i].x[1] == want[i].x[1] && segments[i].y[0] == want[i].y[0] &&
              segments[i].y[1] == want[i].y[1]);
    }
    /* With no option list it is at (0, 0) and draws the 1pt outline; a third of an inch
     * materializes once, rounded down. */
    g = &d.view.graphics[1];
    segments = d.view.path_segments + g->segments;
    CHECK(g->kind == LITRYN_PUBLISHING_PATH && g->paints == LITRYN_PUBLISHING_STROKED &&
          g->segment_count == 2 && !g->lengths[0].absolute.numerator &&
          segments[0].verb == LITRYN_PATH_MOVE && segments[0].x[0] == INT64_C(1431655765) &&
          segments[1].y[0] == -I);
    doc_close(&d);

    /* A curve by two control points holds them as written. An arc is its pieces, of at most 45
     * degrees each and ending at the point written: three quarters of a circle by the longer way
     * round with the clock are eight, passing the circle's own points; the quarter it leaves is
     * two, against the clock; an ellipse's half is four. A piece of no length draws a straight one.
     */
    CHECK(ready_doc(
        &d, BODY("\\path{\\to(x:3in,y:0in,controls:[(x:1in,y:-1in),(x:2in,y:1in/3)])}"
                 "\\path{\\move(x:1in,y:0in)\\to(x:0in,y:-1in,radius:1in,long:true)"
                 "\\to(x:1in,y:0in,radius:1in)}"
                 "\\path{\\move(x:1in,y:0in)"
                 "\\to(x:0in,y:-1in,radius:1in,direction:counterclockwise)}"
                 "\\path{\\to(x:0in,y:4in,radius:(x:1in,y:2in))\\to(x:0in,y:4in,radius:1in)}")));
    CHECK(d.view.graphic_count == 4);
    segments = d.view.path_segments + d.view.graphics[0].segments;
    CHECK(d.view.graphics[0].segment_count == 2 && segments[1].verb == LITRYN_PATH_CUBIC &&
          segments[1].x[0] == I && segments[1].y[0] == -I && segments[1].x[1] == 2 * I &&
          segments[1].y[1] == INT64_C(1431655765) && segments[1].x[2] == 3 * I &&
          !segments[1].y[2]);

    static const struct
    {
        size_t count, at; /* The path's segments, and the one whose end is looked at. */
        int64_t x, y;
    } arcs[] = {
        {11, 8, 0, -INCH}, /* The written end. */
        {11, 10, INCH, 0}, /* The next arc's, a quarter with the clock from there. */
        {3, 2, 0, -INCH},  /* Against the clock. */
        {6, 2, INCH,
         2 * INCH},          /* The ellipse's half, at its middle: with the clock from the top. */
        {6, 5, 0, 4 * INCH}, /* No way at all. */
    };

    static const size_t of[] = {1, 1, 2, 3, 3};
    for (size_t i = 0; i < sizeof(arcs) / sizeof(arcs[0]); ++i)
    {
        g = &d.view.graphics[of[i]];
        const litryn_path_segment *s = d.view.path_segments + g->segments + arcs[i].at;
        const size_t end = s->verb == LITRYN_PATH_CUBIC ? 2 : 0;
        CHECK(g->segment_count == arcs[i].count &&
              s->verb == (i == 4 ? LITRYN_PATH_LINE : LITRYN_PATH_CUBIC) &&
              llabs(s->x[end] - arcs[i].x) < 16 && llabs(s->y[end] - arcs[i].y) < 16);
    }
    doc_close(&d);

    /* A radius that does not reach is the one problem of its piece, which is then straight; so is
     * the second way to curve of a piece that keeps its first. */
    static const struct
    {
        const char *piece;
        litryn_path_verb verb;
    } kept[] = {
        {"radius:0.4in,direction:counterclockwise,long:true", LITRYN_PATH_LINE},
        {"via:(x:0in,y:1in),radius:1in,direction:counterclockwise", LITRYN_PATH_QUAD},
        {"radius:1in,direction:left", LITRYN_PATH_CUBIC},
    };

    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); ++i)
    {
        char source[256];
        CHECK(snprintf(source, sizeof(source), BODY("\\path{\\to(x:1in,y:0in,%s)}"),
                       kept[i].piece) > 0);
        CHECK(doc_open(&d, source));
        CHECK(d.report.result && d.view.problem_count == 1 && d.view.graphic_count == 1 &&
              d.view.graphics[0].segment_count > 1 &&
              d.view.path_segments[d.view.graphics[0].segments + 1].verb == kept[i].verb);
        doc_close(&d);
    }

    /* A fit takes a path's box of end points and its curves' extremes: here (0, 1in) to (2in,
     * 2in), the arc through its `via` point, not to its control point at 3in: stretched, y scales
     * by two (to within the bound's few units). */
    CHECK(ready_doc(&d, BODY("\\group(width:2in,height:2in,fit:stretch){\\path(x:1in,y:1in,"
                             "fill:black){\\move(x:-1in,y:0in)"
                             "\\to(x:1in,y:0in,via:(x:0in,y:1in))\\close}}")));
    const litryn_affine *stretched = &group_effect_at(&d, 0)->fit_matrix;
    CHECK(stretched->a == I && !stretched->b && !stretched->c && !stretched->e &&
          stretched->d <= 2 * I && stretched->d > 2 * I - 256 && stretched->f >= -2 * I &&
          stretched->f < -2 * I + 1024);
    doc_close(&d);

    /* Paint as a rectangle's: a gradient or a tint fills; in an artwork it is placed by each use
     * and as a decoration, its origin an input. */
    CHECK(ready_doc(&d,
                    "\\let(sand:(r:222,g:203,b:164))\n"
                    "\\artwork(mark,inputs:(at:1in)){\\path(x:at,y:0in,fill:sand){"
                    "\\to(x:1in,y:0in)\\to(x:0in,y:1in)\\close}}\n"
                    "\\page(p,width:8in,height:9in,decorations:[mark]){"
                    "\\path(fill:\\linear-gradient([black,white]),stroke:\\tint(sand,amount:40%)){"
                    "\\to(x:1in,y:1in)}\\mark(x:1in,y:1in,at:2in)}\n"));
    /* The artwork's own path, the page's, and the use's instance of the artwork at 2in. */
    CHECK(d.view.graphic_count == 3 &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->fill.count == 2 &&
          d.view.graphics[1].paints == (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED) &&
          d.view.graphics[2].lengths[0].absolute.numerator ==
              2 * d.view.graphics[2].lengths[0].absolute.denominator);
    doc_close(&d);
    /* A path's whole stroke takes a gradient too, in place or as a named line's paint (LANGUAGE
     * §5); a \\line's named gradient line is its paint. */
    CHECK(ready_doc(&d, "\\let(glow:(paint:\\linear-gradient([black,white]),width:2pt))\n" PAGE
                        "{\\path(stroke:\\linear-gradient([black,white])){\\to(x:1in,y:1in)}"
                        "\\path(stroke:glow){\\to(x:1in,y:1in)}"
                        "\\line(x:1in,y:1in,to:(x:1in,y:0in),stroke:glow)}\n"));
    CHECK(d.view.graphic_count == 3 &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[0]).gradients->stroke.count == 2 &&
          !GRAPHIC_PARTS(d.view, &d.view.graphics[0]).gradients->fill.count &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[1]).line->named &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->stroke.count == 2 &&
          !GRAPHIC_PARTS(d.view, &d.view.graphics[1]).gradients->fill.count &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[2]).line->named &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[2]).gradients->fill.count == 2 &&
          !GRAPHIC_PARTS(d.view, &d.view.graphics[2]).gradients->stroke.count);
    doc_close(&d);

    /* Refusals, located at what is wrong. */
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    const litryn_publishing_hint limit = LITRYN_PUBLISHING_HINT_SHAPE_LIMIT;

    static const struct
    {
        const char *body, *at;
        litryn_publishing_outcome outcome;
        litryn_publishing_hint hint;
    } refused[] = {
        /* Nothing drawn. */
        {"\\path(fill:black)", "\\path", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){ }", "\\path", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\move(x:0in,y:0in)}", "\\move", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        /* A \\close closes something drawn; only a \\move follows it; a \\move draws. */
        {"\\path(fill:black){\\close}", "\\close", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\move(x:0in,y:0in)\\close}", "\\close", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in,y:0in)\\close\\close}", "\\close}",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in,y:0in)\\close\\to(x:0in,y:1in)}", "\\to(x:0in",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\move(x:0in,y:0in)\\move(x:1in,y:0in)\\to(x:0in,y:1in)}",
         "\\move(x:1in", LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in,y:0in)\\move(x:1in,y:1in)}", "\\move",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        /* A body of segments only, each with both coordinates. */
        {"\\path(fill:black){\\to(x:1in,y:0in) and text}", "and text",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in,y:0in)\\gone}", "\\gone", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in)}", "\\to", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in,y:0in,via:(x:1in))}", "(x:1in))",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path(fill:black){\\to(x:1in,y:0in,z:1in)}", "z:1in", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {"\\path(fill:black){\\move(x:1in,y:0in,via:(x:0in,y:0in))\\to(x:0in,y:0in)}",
         "via:", LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {"\\path(fill:black){\\close(x:1in)}", "x:1in", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        /* A point is absolute, and within plus or minus 4096in of the origin; so is a control
         * point a via makes. */
        {"\\path(fill:black){\\to(x:1em,y:0in)}", "1em", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_CONTEXT},
        {"\\path(fill:black){\\to(x:10%,y:0in)}", "10%", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_CONTEXT},
        {"\\path(fill:black){\\to(x:4096in,y:-4097in)}", "-4097in", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_SHAPE_LIMIT},
        {"\\path(fill:black){\\to(x:1in,y:0in,via:(x:3000in,y:0in))}", "(x:3000in",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT},
        /* A curve is made in one way, its parts whole. */
        {"\\path{\\to(x:1in,y:0in,controls:[(x:0in,y:1in),(x:1in,y:1in)],via:(x:0in,y:1in))}",
         "[(x:0in", LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,via:(x:0in,y:1in),radius:2in)}", "2in)",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,controls:[(x:0in,y:1in)])}", "[(x:0in",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,controls:[(x:0in,y:1in),(y:1in)])}", "(y:1in)])",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_FORM},
        {"\\path{\\to(x:1in,y:0in,controls:[(x:0in,y:4097in),(x:1in,y:1in)])}", "4097in",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT},
        {"\\path{\\to(x:1in,y:0in,direction:clockwise)}", "clockwise",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,long:true)}", "true", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,radius:0in)}", "0in)}", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,radius:(x:2in))}", "(x:2in", LITRYN_PUBLISHING_UNSUPPORTED,
         LITRYN_PUBLISHING_HINT_PATH_CURVE},
        {"\\path{\\to(x:1in,y:0in,radius:0.49in,direction:counterclockwise,long:true)}", "0.49in",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_PATH_RADIUS},
        {"\\path{\\to(x:1in,y:0in,radius:2in,direction:left)}", "left", LITRYN_PUBLISHING_GEOMETRY,
         LITRYN_PUBLISHING_HINT_VALUE_KIND},
        {"\\path{\\move(x:4096in,y:0in)\\to(x:4096in,y:1in,radius:4in)}", "4in)}",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT},
        /* No area or box; a stroke's width is positive. */
        {"\\path(width:1in,fill:black){\\to(x:1in,y:0in)}", "width:1in",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {"\\path(area:page,fill:black){\\to(x:1in,y:0in)}", "area:page",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {"\\path(stroke:(paint:black,width:0pt)){\\to(x:1in,y:0in)}", "0pt",
         LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LINE_PART},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        char source[512];
        CHECK(snprintf(source, sizeof(source), BODY("%s"), refused[i].body) > 0);
        CHECK(refused_at(source, refused[i].outcome, refused[i].hint, refused[i].at));
    }
    CHECK(refused_at("\\move(x:0in,y:0in)\n", no, LITRYN_PUBLISHING_HINT_COMMAND_PLACE, "\\move"));
    CHECK(refused_at("\\path{\\to(x:1in,y:0in)}\n", no, LITRYN_PUBLISHING_HINT_COMMAND_PLACE,
                     "\\path"));
    static const char *const reserved[] = {"path", "move", "to", "close"};
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i)
    {
        char source[128];
        snprintf(source, sizeof(source), "\\artwork(%s){" RECT "}\n", reserved[i]);
        CHECK(refused_at(source, no, LITRYN_PUBLISHING_HINT_ARTWORK_NAME, reserved[i]));
    }
    /* At most 4,096 segments: the first outline's MOVE and 4,095 more fit; one more refuses. */
    const size_t capacity = 64 + 4096 * 24;
    char *many = malloc(capacity);
    CHECK(many);
    for (size_t count = 4095; count <= 4096; ++count)
    {
        size_t used = (size_t)snprintf(many, capacity, PAGE "{\\path(fill:black){");
        for (size_t i = 0; i < count; ++i)
        {
            used +=
                (size_t)snprintf(many + used, capacity - used, "\\to(x:%zuin,y:0in)", i % 2 + 1);
        }
        snprintf(many + used, capacity - used, "}}\n");
        if (count == 4095)
        {
            CHECK(ready_doc(&d, many));
            CHECK(d.view.graphics[0].segment_count == 4096);
            doc_close(&d);
        }
        else
        {
            CHECK(refused_at(many, no, limit, "\\path"));
        }
    }
    free(many);

    /* Move writes x and y, the segments staying as they are; with no option list, a list of its
     * own. */
    tree t;
    tree_init(&t, LITRYN_PUBLISHING_TREE_TRANSLATE, "shape:0", NULL);
    t.q.dx = length_of(1, 1, false);
    t.q.dy = length_of(2, 1, false);
    CHECK(plan_is(BODY("\\path{\\to(x:1in,y:1in)}"), &t.q,
                  BODY("\\path(x: 72pt, y: 144pt){\\to(x:1in,y:1in)}"), NULL));
    CHECK(plan_is(BODY("\\path(" COLOR "){\\to(x:1in,y:1in)}"), &t.q,
                  BODY("\\path(x:72pt,y:144pt," COLOR "){\\to(x:1in,y:1in)}"), NULL));
    CHECK(plan_is(BODY("\\path(x:-1in,y:1in," COLOR "){\\to(x:1in,y:1in)\\close}"), &t.q,
                  BODY("\\path(x:0in,y:3in," COLOR "){\\to(x:1in,y:1in)\\close}"), NULL));
    /* It is grouped, and deleted, as any leaf. */
    tree_init(&t, LITRYN_PUBLISHING_TREE_GROUP, "shape:0", NULL);
    CHECK(plan_is(BODY("\\path(" COLOR "){\\to(x:1in,y:1in)}"), &t.q,
                  BODY("\\group{\\path(" COLOR "){\\to(x:1in,y:1in)}}"), NULL));
    tree_init(&t, LITRYN_PUBLISHING_TREE_DELETE, "shape:1", NULL);
    CHECK(plan_is(BODY(RECT "\\path(" COLOR "){\\to(x:1in,y:1in)}"), &t.q, BODY(RECT), NULL));
    puts("PASS paths: segments from the origin, curves through via, bounds, refusals, move");
    return true;
}

/* Outlines (LANGUAGE §5): a geometry value's x and y offset it exactly, a declared outline drawn
 * or joining a boolean is offset by its own, a boolean by its own after combining, and a drawn
 * outline is placed by its x and y. Clips take a call or a name. */
static bool outline_graph(void)
{
    const int64_t I = INCH;
    doc d;
    CHECK(ready_doc(&d, "\\let(tri:\\path(x:1in/3,y:-1in){\\to(x:1in,y:0in)\\to(x:0in,y:1in)"
                        "\\close},\n"
                        "box:\\rectangle(x:1in,y:1in,width:1in,height:1in),\n"
                        "pair:\\union(x:2in){\\box \\box(x:2in,y:-1in)})\n" BODY(
                            "\\tri(x:1in,y:2in,fill:(r:1,g:2,b:3),stroke:black)"
                            "\\pair(" COLOR ")"
                            "\\subtract(x:1in){\\rectangle(width:3in,height:3in)"
                            "\\box \\tri(x:1in)}"
                            "\\group(clip:box){" RECT "}"
                            "\\group(clip:\\ellipse(x:1in,width:2in,height:1in)){" RECT "}")));
    CHECK(d.view.value_count == 3 && d.view.values[0].kind == LITRYN_PUBLISHING_VALUE_OUTLINE &&
          d.view.values[1].kind == LITRYN_PUBLISHING_VALUE_OUTLINE &&
          d.view.values[2].kind == LITRYN_PUBLISHING_VALUE_OUTLINE &&
          !strcmp(d.view.shapes[d.view.values[0].shape].id, "tri"));
    /* The path value's points carry its offset, added exactly before the one rounding: 1in/3
     * rounds once, so its moved points sit a third of an inch over theirs, not two roundings. */
    const litryn_publishing_shape *tri = &d.view.shapes[d.view.values[0].shape];
    const litryn_path_segment *s = d.view.path_segments + tri->segments;
    CHECK(tri->kind == LITRYN_PUBLISHING_SHAPE_PATH && tri->segment_count == 4 &&
          s[0].verb == LITRYN_PATH_MOVE && s[0].x[0] == INT64_C(1431655765) && s[0].y[0] == -I &&
          s[1].x[0] == INT64_C(1431655765) + I && s[2].x[0] == INT64_C(1431655765) &&
          s[2].y[0] == 0 && s[3].verb == LITRYN_PATH_CLOSE);
    /* Drawn: the declared row itself, placed at x, y; filled and stroked, 1pt. */
    CHECK(d.view.graphic_count == 5); /* The two clipped rectangles last. */
    const litryn_publishing_graphic *g = &d.view.graphics[0];
    CHECK(g->shape == d.view.values[0].shape && g->kind == LITRYN_PUBLISHING_RECTANGLE &&
          g->paints == (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED) &&
          g->lengths[0].absolute.numerator == 1 && g->lengths[1].absolute.numerator == 2 &&
          g->lengths[4].absolute.denominator == 72 && g->name.length == 3);
    /* The union: the box at (1in, 1in) and its copy moved by (2in, -1in), then the whole by its
     * own x: rings from 3in to 4in and from 5in to 6in across. */
    const litryn_publishing_shape *pair = &d.view.shapes[d.view.values[2].shape];
    int64_t box[4];
    CHECK(pair->kind == LITRYN_PUBLISHING_SHAPE_COMBINE &&
          litryn_path_bounds(d.view.path_segments + pair->segments, pair->segment_count, box) &&
          box[0] == 3 * I && box[1] == 0 && box[2] == 6 * I && box[3] == 2 * I);
    CHECK(d.view.graphics[1].shape == d.view.values[2].shape &&
          d.view.graphics[1].name.length == 4);
    /* A boolean drawn in place is an anonymous row, its operands after it: the declared ones
     * named, the second offset. */
    g = &d.view.graphics[2];
    const litryn_publishing_shape *cut = &d.view.shapes[g->shape];
    CHECK(cut->kind == LITRYN_PUBLISHING_SHAPE_COMBINE && cut->combine == LITRYN_PATH_SUBTRACT &&
          !cut->id[0] && g->lengths[0].absolute.numerator == 1 && !g->name.length);
    size_t operands = 0;
    for (size_t i = 0; i < d.view.shape_count; ++i)
    {
        if (d.view.shapes[i].parent == g->shape)
        {
            ++operands;
            CHECK(d.view.shapes[i].kind == (operands == 1 ? LITRYN_PUBLISHING_SHAPE_RECTANGLE
                                                          : LITRYN_PUBLISHING_SHAPE_USE));
        }
    }
    CHECK(operands == 3);
    /* Clips: a name resolves to its row; a call is a row of its own. */
    CHECK(group_effect_at(&d, 0)->clip == d.view.values[1].shape &&
          !strcmp(group_effect_at(&d, 0)->clip_id, "box"));
    const litryn_publishing_shape *oval = &d.view.shapes[group_effect_at(&d, 1)->clip];
    CHECK(oval->kind == LITRYN_PUBLISHING_SHAPE_ELLIPSE && !oval->id[0] &&
          oval->lengths[0].absolute.numerator == 1 && !oval->lengths[1].absolute.numerator);
    doc_close(&d);

    /* A drawn outline is filled and stroked as a path is: a gradient fills; a group fits the box
     * of its result's points at its x and y. */
    CHECK(ready_doc(&d, "\\let(box:\\rectangle(width:2in,height:1in))\n" BODY(
                            "\\group(width:1in,height:1in,fit:stretch){\\box(x:1in,y:1in,"
                            "fill:\\linear-gradient([black,white]))}")));
    CHECK(map_is(&group_effect_at(&d, 0)->fit_matrix, I / 2, 0, 0, I, -I / 2, -I));
    doc_close(&d);

    /* Graphic edit, which takes an outline's request as a box's, moves one written with no
     * options: x and y become a list of their own after its name. */
    static const char *const bare[][2] = {
        {"\\let(box:\\rectangle(width:1in,height:1in))\n" BODY("\\box"),
         "\\let(box:\\rectangle(width:1in,height:1in))\n" BODY("\\box(x: 72pt, y: 144pt)")},
        {BODY("\\union{\\ellipse(width:1in,height:1in)\\ellipse(x:1in,width:1in,height:1in)}"),
         BODY("\\union(x: 72pt, y: 144pt){\\ellipse(width:1in,height:1in)"
              "\\ellipse(x:1in,width:1in,height:1in)}")}};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(ready_doc(&d, bare[i][0]));
        litryn_publishing_graphic request = d.view.graphics[0];
        char key[24];
        snprintf(key, sizeof(key), "#%zu", request.node);
        request.id = key;
        for (size_t k = 0; k < 4; ++k)
        {
            request.lengths[k] = length_of(k == 1 ? 2 : 1, 1, false);
        }
        char bytes[1024];
        litryn_publishing_graphic_plan plan;
        CHECK(litryn_publishing_graphic_edit(
                  d.report.result, d.source, ID, d.revision, LITRYN_PUBLISHING_GRAPHIC_UPDATE,
                  &request, bytes, sizeof(bytes), &plan, false, LITRYN_FORM_EXACT) == LITRYN_OK);
        CHECK(litryn_source_apply(d.source, d.revision, plan.edits, plan.count) == LITRYN_OK);
        d.revision = litryn_source_revision(d.source);
        char *after = doc_text(&d);
        CHECK(after && !strcmp(after, bare[i][1]));
        free(after);
        doc_close(&d);
    }
    /* A shape written in text is edited in its text: identically spelled ones share one
     * artwork, so its row's `#N` names no one site and a graphic edit through it refuses. */
    CHECK(ready_doc(&d, "\\paginate(t){A \\rectangle(width:1in,height:1in,fill:black) and "
                        "\\rectangle(width:1in,height:1in,fill:black) B.}"));
    CHECK(d.view.graphic_count == 1);
    {
        litryn_publishing_graphic request = d.view.graphics[0];
        char key[24];
        snprintf(key, sizeof(key), "#%zu", request.node);
        request.id = key;
        request.lengths[0] = length_of(2, 1, false);
        char bytes[1024];
        litryn_publishing_graphic_plan plan;
        CHECK(litryn_publishing_graphic_edit(
                  d.report.result, d.source, ID, d.revision, LITRYN_PUBLISHING_GRAPHIC_UPDATE,
                  &request, bytes, sizeof(bytes), &plan, false, LITRYN_FORM_EXACT) != LITRYN_OK);
    }
    doc_close(&d);
    puts("PASS outlines: values offset exactly, drawn by name and in place, booleans, clips");
    return true;
}

/* Line values (LANGUAGE §5): a stroke is a paint, a line's name or a record of the parts its
 * shape takes, merging by part with the default line (1pt, solid, butt, mitred, centred, no
 * heads; a `\\line` black); `align` and the heads where the outline allows them. */
static bool line_values(void)
{
    doc d;
    CHECK(ready_doc(&d, "\\let(ink:(r:20,g:30,b:40),hairline:(paint:ink,width:0.25pt),"
                        "thick:(width:3pt,cap:round),plain:(dash:[]))\n" PAGE "{"
                        "\\line(x:1in,y:1in,to:(x:1in,y:0in),stroke:(width:0.5pt))"
                        "\\line(x:1in,y:2in,to:(x:1in,y:0in),stroke:(dash:[3pt,2pt],cap:round,"
                        "join:bevel,start:circle,end:arrow))"
                        "\\line(x:1in,y:3in,to:(x:1in,y:0in),stroke:hairline)"
                        "\\line(x:1in,y:4in,to:(x:1in,y:0in),stroke:thick)"
                        "\\rectangle(x:3in,y:1in,width:1in,height:1in,fill:ink,stroke:(paint:ink,"
                        "position:inside,dash:[1pt]))"
                        "\\ellipse(x:3in,y:3in,width:1in,height:1in,stroke:(paint:ink,"
                        "position:outside,width:2pt))"
                        "\\path(x:5in,y:1in,fill:ink,stroke:(paint:ink,position:outside)){"
                        "\\to(x:1in,y:0in)\\to(x:0in,y:1in)\\close}"
                        "\\path(x:5in,y:3in,stroke:(paint:ink,start:bar,end:triangle)){"
                        "\\to(x:1in,y:0in)\\move(x:0in,y:1in)\\to(x:1in,y:1in)}"
                        "\\line(x:1in,y:5in,to:(x:1in,y:0in),stroke:plain)}\n"));
    CHECK(d.view.graphic_count == 9 && d.view.value_count == 4 &&
          d.view.values[1].kind == LITRYN_PUBLISHING_VALUE_LINE &&
          d.view.values[3].kind == LITRYN_PUBLISHING_VALUE_LINE);
    const litryn_publishing_graphic *g = d.view.graphics;
    /* Width alone: thin and black, the other parts their defaults. */
    CHECK(g[0].lengths[4].absolute.numerator == 1 && g[0].lengths[4].absolute.denominator == 144 &&
          !g[0].rgb[0] && !g[0].rgb[1] && !g[0].rgb[2] &&
          !GRAPHIC_PARTS(d.view, &g[0]).line->line.dash_count &&
          !GRAPHIC_PARTS(d.view, &g[0]).line->line.cap &&
          !GRAPHIC_PARTS(d.view, &g[0]).line->line.join &&
          !GRAPHIC_PARTS(d.view, &g[0]).line->line.align &&
          !GRAPHIC_PARTS(d.view, &g[0]).line->line.start &&
          !GRAPHIC_PARTS(d.view, &g[0]).line->line.end &&
          GRAPHIC_PARTS(d.view, &g[0]).line->line.written == LITRYN_LINE_WIDTH &&
          GRAPHIC_PARTS(d.view, &g[0]).line->bindings[1].length == 11 &&
          GRAPHIC_PARTS(d.view, &g[0]).line->parts[1].length == 5);
    CHECK(GRAPHIC_PARTS(d.view, &g[1]).line->line.dash_count == 2 &&
          first_dash(d.view.stops, GRAPHIC_PARTS(d.view, &g[1]).line->line.dash).numerator == 1 &&
          first_dash(d.view.stops, GRAPHIC_PARTS(d.view, &g[1]).line->line.dash).denominator ==
              24 &&
          GRAPHIC_PARTS(d.view, &g[1]).line->line.cap == LITRYN_LINE_CAP_ROUND &&
          GRAPHIC_PARTS(d.view, &g[1]).line->line.join == LITRYN_LINE_JOIN_BEVEL &&
          GRAPHIC_PARTS(d.view, &g[1]).line->line.start == LITRYN_LINE_HEAD_CIRCLE &&
          GRAPHIC_PARTS(d.view, &g[1]).line->line.end == LITRYN_LINE_HEAD_ARROW &&
          g[1].lengths[4].absolute.denominator == 72 && !GRAPHIC_PARTS(d.view, &g[1]).line->named);
    /* A named line is the whole line: its paint and width; a part it leaves out stays black. */
    CHECK(GRAPHIC_PARTS(d.view, &g[2]).line->named && g[2].rgb[0] == 20 && g[2].rgb[2] == 40 &&
          g[2].lengths[4].absolute.denominator == 288 && !g[2].color_value.length &&
          !GRAPHIC_PARTS(d.view, &g[2]).line->bindings[1].length && !g[2].origins[4].length);
    CHECK(GRAPHIC_PARTS(d.view, &g[3]).line->named && !g[3].rgb[0] &&
          GRAPHIC_PARTS(d.view, &g[3]).line->line.cap == LITRYN_LINE_CAP_ROUND &&
          g[3].lengths[4].absolute.numerator == 1 && g[3].lengths[4].absolute.denominator == 24 &&
          (g[3].paints & LITRYN_PUBLISHING_STROKED));
    CHECK(GRAPHIC_PARTS(d.view, &g[4]).line->line.align == LITRYN_LINE_ALIGN_INSIDE &&
          GRAPHIC_PARTS(d.view, &g[4]).line->line.dash_count == 1 && g[4].stroke_rgb[0] == 20);
    CHECK(GRAPHIC_PARTS(d.view, &g[5]).line->line.align == LITRYN_LINE_ALIGN_OUTSIDE &&
          !(g[5].paints & LITRYN_PUBLISHING_FILLED));
    CHECK(GRAPHIC_PARTS(d.view, &g[6]).line->line.align == LITRYN_LINE_ALIGN_OUTSIDE &&
          GRAPHIC_PARTS(d.view, &g[7]).line->line.start == LITRYN_LINE_HEAD_BAR &&
          GRAPHIC_PARTS(d.view, &g[7]).line->line.end == LITRYN_LINE_HEAD_TRIANGLE);
    /* `[]` is solid, written. */
    CHECK(GRAPHIC_PARTS(d.view, &g[8]).line->named &&
          !GRAPHIC_PARTS(d.view, &g[8]).line->line.dash_count &&
          (GRAPHIC_PARTS(d.view, &g[8]).line->line.written & LITRYN_LINE_DASH));
    doc_close(&d);

    /* Any number of lengths: thirteen, an odd count, each kept as written, in one list a second
     * line equal to it shares. */
    CHECK(ready_doc(&d, PAGE "{\\line(x:1in,y:1in,to:(x:1in,y:0in),stroke:(paint:black,dash:[1pt,"
                             "2pt,3pt,4pt,5pt,6pt,7pt,8pt,9pt,10pt,11pt,12pt,13pt]))"
                             "\\line(x:1in,y:2in,to:(x:1in,y:0in),stroke:(paint:black,dash:[1pt,"
                             "2pt,3pt,4pt,5pt,6pt,7pt,8pt,9pt,10pt,11pt,12pt,13pt]))}\n"));
    {
        const litryn_line_value *l = &GRAPHIC_PARTS(d.view, &d.view.graphics[0]).line->line;
        const litryn_quantity_length *dash = NULL;
        size_t n = 0;
        CHECK(l->dash_count == 13 && litryn_stop_table_dash(d.view.stops, l->dash, &dash, &n) &&
              n == 13 && l->dash == GRAPHIC_PARTS(d.view, &d.view.graphics[1]).line->line.dash);
        for (size_t k = 0; k < 13; ++k)
        {
            CHECK(dash[k].absolute.numerator * 72 == (k + 1) * dash[k].absolute.denominator);
        }
    }
    doc_close(&d);

    /* A width reading a shared value is that field's binding, which Use fixed value writes. */
    CHECK(ready_doc(&d, "\\let(side:2pt)\n" PAGE "{\\line(x:1in,y:1in,to:(x:1in,y:0in),"
                        "stroke:(paint:black,width:side))}\n"));
    CHECK(d.view.value_binding_count == 1 && d.view.value_bindings[0].origin.length == 4 &&
          d.view.graphics[0].lengths[4].absolute.denominator == 36);
    doc_close(&d);

    /* Refusals, located at what is wrong. */
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
#define LINE_AT(stroke) "\\line(x:1in,y:1in,to:(x:1in,y:0in),stroke:" stroke ")"
#define SHUT "{\\to(x:1in,y:0in)\\to(x:0in,y:1in)\\close}"

    static const struct
    {
        const char *source, *at;
        litryn_publishing_hint hint;
    } refused[] = {
        /* Each part's value. */
        {BODY(LINE_AT("(width:0pt)")), "0pt", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(width:-1pt)")), "-1pt", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(width:1em)")), "1em", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(dash:[0pt])")), "[0pt]", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(dash:[1pt,-1pt])")), "[1pt,-1pt]", LITRYN_PUBLISHING_HINT_LINE_PART},
        /* One length alone is the list of it, refused as that one would be. */
        {BODY(LINE_AT("(dash:0pt)")), "0pt)", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(cap:pointy)")), "pointy", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(join:none)")), "none", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(end:spear)")), "spear", LITRYN_PUBLISHING_HINT_LINE_PART},
        /* Unknown, repeated, and parts a site does not take: no align on a line, no heads on a
         * rectangle, an ellipse or a boolean, no offset on a shape. */
        {BODY(LINE_AT("(width:1pt,colour:black)")), "colour", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(width:1pt,width:2pt)")), "width:2pt", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(position:center)")), "position", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(LINE_AT("(offset:1pt)")), "offset", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY("\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:(paint:black,end:arrow))"),
         "end:", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY("\\ellipse(x:1in,y:1in,width:1in,height:1in,stroke:(paint:black,start:bar))"),
         "start:", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY("\\union(stroke:(paint:black,end:arrow)){" RECT RECT "}"),
         "end:", LITRYN_PUBLISHING_HINT_LINE_PART},
        /* A named line's parts are taken where it is used. */
        {"\\let(l:(position:inside))\n" BODY(LINE_AT("l")), "l)", LITRYN_PUBLISHING_HINT_LINE_PART},
        {"\\let(l:(paint:black,end:arrow))\n" BODY(
             "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:l)"),
         "l)", LITRYN_PUBLISHING_HINT_LINE_PART},
        /* A line's declaration checks every part it writes. */
        {"\\let(l:(width:1pt,cap:pointy))\n" BODY(LINE_AT("l")), "pointy",
         LITRYN_PUBLISHING_HINT_LINE_PART},
        /* Alignment needs every outline closed, and outside a path its fill. */
        {BODY("\\path(stroke:(paint:black,position:inside)){\\to(x:1in,y:0in)\\to(x:0in,y:1in)}"),
         "inside)", LITRYN_PUBLISHING_HINT_LINE_ALIGN},
        {BODY("\\path(stroke:(paint:black,position:inside))" SHUT),
         "align:", LITRYN_PUBLISHING_HINT_NONE},
        {BODY("\\path(stroke:(paint:black,position:outside))" SHUT), "outside)",
         LITRYN_PUBLISHING_HINT_LINE_ALIGN},
        /* Heads need open ends: the first outline's start, the last one's end. */
        {BODY("\\path(stroke:(paint:black,start:arrow))" SHUT), "arrow)",
         LITRYN_PUBLISHING_HINT_LINE_HEAD},
        {BODY("\\path(stroke:(paint:black,end:arrow)){\\to(x:1in,y:0in)\\move(x:0in,y:1in)"
              "\\to(x:1in,y:1in)\\close}"),
         "arrow)", LITRYN_PUBLISHING_HINT_LINE_HEAD},
        {"\\let(l:(paint:black,end:arrow))\n" BODY("\\path(stroke:l)" SHUT), "l)",
         LITRYN_PUBLISHING_HINT_LINE_HEAD},
        /* A line is no paint, and no number. */
        {"\\let(l:(width:1pt))\n" BODY(RECT "\\rectangle(x:1in,y:1in,width:1in,height:1in,"
                                            "fill:l)"),
         "l)", LITRYN_PUBLISHING_HINT_VALUE_KIND},
        {"\\let(l:(width:1pt))\n" BODY(LINE_AT("(width:l)")), "l)",
         LITRYN_PUBLISHING_HINT_VALUE_KIND},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        if (refused[i].hint == LITRYN_PUBLISHING_HINT_NONE)
        {
            /* Inside a closed path, unfilled: drawn. */
            CHECK(ready_doc(&d, refused[i].source));
            CHECK(GRAPHIC_PARTS(d.view, &d.view.graphics[0]).line->line.align ==
                  LITRYN_LINE_ALIGN_INSIDE);
            doc_close(&d);
            continue;
        }
        CHECK(refused_at(refused[i].source, no, refused[i].hint, refused[i].at));
    }
#undef LINE_AT
#undef SHUT
    puts("PASS line values: parts by site, merge with the default, named lines, located refusals");
    return true;
}

/* Corners and a frame's own paint (LANGUAGE §5): `corner:` on a rectangle, drawn or as an
 * outline, and on a frame, one length or a record merging by part with zero; a frame's `fill:` and
 * `stroke:` read as a rectangle's, in a row of its own; misuse located. */
/* A graphic's rare parts are rows of their own (litryn_publishing_graphic_parts): a shape writing
 * none of them has no row and reads the neutral parts, all zero; each part written takes one row
 * of its own table; a frame's paint takes rows as a shape does; a paint taken from an object style
 * keeps the style's parts as written in rows of their own, beside the object's. */
static bool part_rows(void)
{
    static const litryn_publishing_gradients no_gradients;
    static const litryn_publishing_line_part no_line;
    static const litryn_publishing_corner_part no_corner;
    doc d;
    CHECK(ready_doc(&d, PAGE "{" RECT "\\line(x:1in,y:1in,to:(x:1in,y:0in))"
                             "\\ellipse(x:1in,y:1in,width:1in,height:1in,stroke:black)}\n"));
    CHECK(d.view.graphic_count == 3 && !d.view.gradient_count && !d.view.line_part_count &&
          !d.view.corner_part_count);
    for (size_t i = 0; i < d.view.graphic_count; ++i)
    {
        const litryn_publishing_graphic *g = &d.view.graphics[i];
        const litryn_publishing_part_view parts = GRAPHIC_PARTS(d.view, g);
        CHECK(!g->gradients && !g->line_part && !g->corner_part &&
              !memcmp(parts.gradients, &no_gradients, sizeof(no_gradients)) &&
              !memcmp(parts.line, &no_line, sizeof(no_line)) &&
              !memcmp(parts.corner, &no_corner, sizeof(no_corner)));
    }
    doc_close(&d);
    /* A gradient fill, a stroke's record and a corner: each its own row and nothing else. */
    CHECK(ready_doc(&d, PAGE "{\\rectangle(x:1in,y:1in,width:1in,height:1in,"
                             "fill:\\linear-gradient([black,white]))"
                             "\\rectangle(x:1in,y:1in,width:1in,height:1in,"
                             "stroke:(paint:black,cap:round))"
                             "\\rectangle(x:1in,y:1in,width:1in,height:1in,corner:2pt," COLOR ")"
                             "\\frame(f,x:4in,y:1in,width:2in,height:2in,"
                             "fill:\\radial-gradient([black,white]),corner:1pt){x}}\n"));
    const litryn_publishing_graphic *g = d.view.graphics;
    CHECK(d.view.graphic_count == 3 && d.view.frame_paint_count == 1 &&
          d.view.gradient_count == 2 && d.view.line_part_count == 1 &&
          d.view.corner_part_count == 2);
    CHECK(g[0].gradients == 1 && !g[0].line_part && !g[0].corner_part &&
          GRAPHIC_PARTS(d.view, &g[0]).gradients->fill.count == 2);
    CHECK(!g[1].gradients && g[1].line_part == 1 && !g[1].corner_part &&
          GRAPHIC_PARTS(d.view, &g[1]).line->line.cap == LITRYN_LINE_CAP_ROUND &&
          GRAPHIC_PARTS(d.view, &g[1]).line->bindings[3].length == 9);
    CHECK(!g[2].gradients && !g[2].line_part && g[2].corner_part == 1 &&
          GRAPHIC_PARTS(d.view, &g[2]).corner->corner.form == 1 &&
          GRAPHIC_PARTS(d.view, &g[2]).corner->value.length == 3);
    const litryn_publishing_graphic *box = &d.view.frame_paints[0];
    CHECK(box->gradients == 2 && !box->line_part && box->corner_part == 2 &&
          GRAPHIC_PARTS(d.view, box).gradients->fill.radial &&
          GRAPHIC_PARTS(d.view, box).corner->value.length == 3);
    doc_close(&d);
    /* A corner from an object style: the style's paint, the frame's own row, which holds no
     * origin of the style's, and the styled paint's row, the style's value as written. */
    CHECK(ready_doc(&d, "\\style(boxed,corner:4pt)\n" PAGE
                        "{\\frame(f,x:1in,y:1in,width:2in,height:1in,style:boxed){x}}\n"));
    CHECK(d.view.frame_paint_count == 2 &&
          litryn_publishing_frame_at(d.view.order, 0).definition->paint_box == 2 &&
          d.view.corner_part_count == 3);
    box = &d.view.frame_paints[1];
    CHECK(box->corner_part && box->styled && GRAPHIC_PARTS(d.view, box).corner->corner.form == 1 &&
          !GRAPHIC_PARTS(d.view, box).corner->value.length &&
          (box->styled_options & LITRYN_PUBLISHING_STYLED_CORNER));
    doc_close(&d);
    puts("PASS part rows: none for a shape writing none, one per part written, styled kept apart");
    return true;
}

static bool corner_values(void)
{
    doc d;
    CHECK(ready_doc(&d,
                    "\\let(ink:(r:20,g:30,b:40),soft:3pt)\n" PAGE "{"
                    "\\rectangle(x:1in,y:1in,width:2in,height:1in,corner:4pt," COLOR ")"
                    "\\rectangle(x:1in,y:3in,width:2in,height:1in,corner:(top-left:2pt,"
                    "bottom-right:soft),stroke:ink)"
                    "\\rectangle(x:1in,y:5in,width:2in,height:1in,corner:()," COLOR ")"
                    "\\group(clip:\\rectangle(width:2in,height:2in,corner:0.5in)){" RECT "}"
                    "\\frame(f,x:4in,y:1in,width:2in,height:2in,inset:4pt,fill:ink,"
                    "stroke:(paint:ink,width:2pt,position:inside),corner:6pt){Boxed.}"
                    "\\frame(g,x:4in,y:4in,width:2in,height:2in){Plain.}"
                    "\\frame(h,x:4in,y:7in,width:2in,height:1in,corner:2pt){Square paint.}}\n"));
    const litryn_publishing_graphic *g = d.view.graphics;
    CHECK(d.view.graphic_count == 4 && d.view.frame_paint_count == 2);
    /* One length is every corner's. */
    CHECK(GRAPHIC_PARTS(d.view, &g[0]).corner->corner.form == 1 &&
          GRAPHIC_PARTS(d.view, &g[0]).corner->value.length == 3);
    for (size_t k = 0; k < 4; ++k)
    {
        CHECK(GRAPHIC_PARTS(d.view, &g[0]).corner->corner.radius[k].absolute.numerator == 1 &&
              GRAPHIC_PARTS(d.view, &g[0]).corner->corner.radius[k].absolute.denominator == 18);
    }
    /* A record names its corners; the others stay square. A radius may read a shared value. */
    CHECK(GRAPHIC_PARTS(d.view, &g[1]).corner->corner.form == 2 &&
          GRAPHIC_PARTS(d.view, &g[1]).corner->corner.radius[0].absolute.denominator == 36 &&
          !GRAPHIC_PARTS(d.view, &g[1]).corner->corner.radius[1].absolute.numerator &&
          !GRAPHIC_PARTS(d.view, &g[1]).corner->corner.radius[3].absolute.numerator &&
          GRAPHIC_PARTS(d.view, &g[1]).corner->corner.radius[2].absolute.denominator == 24 &&
          (g[1].paints & 2u) && !(g[1].paints & 1u));
    CHECK(GRAPHIC_PARTS(d.view, &g[2]).corner->corner.form == 2 &&
          !GRAPHIC_PARTS(d.view, &g[2]).corner->corner.radius[0].absolute.numerator);
    /* An ellipse, a line, a path and a boolean have none. */
    CHECK(!GRAPHIC_PARTS(d.view, &g[3]).corner->corner.form);
    /* The clip's outline is rounded: four quarter circles, ten segments. */
    const litryn_publishing_node *group = NULL;
    for (size_t i = 0; i < d.view.node_count; ++i)
    {
        group = d.view.nodes[i].kind == LITRYN_PUBLISHING_NODE_GROUP ? &d.view.nodes[i] : group;
    }
    CHECK(group && litryn_publishing_node_effect(&d.view, group)->clip != SIZE_MAX);
    const litryn_publishing_shape *clip =
        &d.view.shapes[litryn_publishing_node_effect(&d.view, group)->clip];
    CHECK(clip->corner.form == 1 && clip->segment_count == 10);
    size_t cubics = 0;
    for (size_t k = 0; k < clip->segment_count; ++k)
    {
        cubics += d.view.path_segments[clip->segments + k].verb == LITRYN_PATH_CUBIC;
    }
    CHECK(cubics == 4);
    /* A frame's paint is its own row; a frame without any of the three has none. */
    size_t f = SIZE_MAX, plain = SIZE_MAX, square = SIZE_MAX;
    for (size_t i = 0; i < d.view.frame_count; ++i)
    {
        f = !strcmp(litryn_publishing_frame_at(d.view.order, i).id, "f") ? i : f;
        plain = !strcmp(litryn_publishing_frame_at(d.view.order, i).id, "g") ? i : plain;
        square = !strcmp(litryn_publishing_frame_at(d.view.order, i).id, "h") ? i : square;
    }
    CHECK(f != SIZE_MAX && plain != SIZE_MAX && square != SIZE_MAX);
    CHECK(litryn_publishing_frame_at(d.view.order, f).definition->paint_box == 1 &&
          !litryn_publishing_frame_at(d.view.order, plain).definition->paint_box &&
          litryn_publishing_frame_at(d.view.order, square).definition->paint_box == 2);
    const litryn_publishing_graphic *box = &d.view.frame_paints[0];
    CHECK(box->paints == 3u && box->rgb[0] == 20 && box->stroke_rgb[2] == 40 &&
          GRAPHIC_PARTS(d.view, box).line->line.align == LITRYN_LINE_ALIGN_INSIDE &&
          box->lengths[4].absolute.denominator == 36 &&
          GRAPHIC_PARTS(d.view, box).corner->corner.form == 1 &&
          GRAPHIC_PARTS(d.view, box).corner->corner.radius[0].absolute.denominator == 12 &&
          box->fill_name == 12 && box->stroke_name == 12 && box->color_value.length == 3);
    /* Corners alone paint nothing. */
    CHECK(!d.view.frame_paints[1].paints &&
          GRAPHIC_PARTS(d.view, &d.view.frame_paints[1]).corner->corner.form == 1);
    doc_close(&d);

    /* A paint's name is known to the editor wherever its \\let is written. */
    CHECK(ready_doc(&d, PAGE "{\\frame(f,x:1in,y:1in,width:1in,height:1in,fill:late,"
                             "stroke:white){x}}\n\\let(late:(r:1,g:2,b:3))\n"));
    CHECK(d.view.frame_paint_count == 1 && d.view.frame_paints[0].fill_name == 12 &&
          d.view.frame_paints[0].stroke_name == 2 && d.view.frame_paints[0].rgb[2] == 3);
    doc_close(&d);

    /* Edges beside rounded corners, on a rectangle and a frame, either written first. */
    CHECK(ready_doc(&d, PAGE "{\\rectangle(x:1in,y:1in,width:1in,height:1in,corner:2pt,"
                             "stroke:(top:black))\n"
                             "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:(top:black),"
                             "corner:(bottom-left:1pt))\n"
                             "\\frame(f,x:1in,y:1in,width:1in,height:1in,stroke:(left:black),"
                             "corner:3pt){x}}\n"));
    CHECK(d.view.graphic_count == 2 && d.view.graphics[0].edges && d.view.graphics[1].edges &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[0]).corner->corner.form == 1 &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[1]).corner->corner.form == 2 &&
          d.view.frame_paint_count == 1 && d.view.frame_paints[0].edges &&
          GRAPHIC_PARTS(d.view, &d.view.frame_paints[0]).corner->corner.form == 1 &&
          d.view.box_edge_count == 3);
    doc_close(&d);

    /* An artwork's frame takes them too. */
    CHECK(ready_doc(&d, "\\artwork(a){\\frame(x:0in,y:0in,width:1in,height:1in,fill:black,"
                        "corner:2pt){\\body}}\n" PAGE "{\\a(x:1in,y:1in){Tag}}\n"));
    CHECK(d.view.furniture_count == 1 && d.view.furniture[0].paint_box == 1 &&
          d.view.frame_paint_count == 1 && d.view.frame_paints[0].paints == 1u);
    doc_close(&d);

    /* Refusals, located at what is wrong. */
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
#define BOX(options) "\\rectangle(x:1in,y:1in,width:1in,height:1in," options ")"

    static const struct
    {
        const char *source, *at;
        litryn_publishing_hint hint;
    } refused[] = {
        {BODY(BOX("corner:-2pt")), "-2pt", LITRYN_PUBLISHING_HINT_CORNER},
        {BODY(BOX("corner:2")), "2)", LITRYN_PUBLISHING_HINT_CORNER},
        {BODY(BOX("corner:(top:2pt)")), "top:", LITRYN_PUBLISHING_HINT_CORNER},
        {BODY(BOX("corner:(top-left:2pt,top-left:3pt)")), "top-left:3pt",
         LITRYN_PUBLISHING_HINT_CORNER},
        {BODY(BOX("corner:(top-left:-1pt)")), "-1pt", LITRYN_PUBLISHING_HINT_CORNER},
        {BODY("\\frame(f,x:1in,y:1in,width:1in,height:1in,corner:(left:1pt)){x}"),
         "left:", LITRYN_PUBLISHING_HINT_CORNER},
        /* Only a rectangle and a frame are rounded. */
        {BODY("\\ellipse(x:1in,y:1in,width:1in,height:1in,corner:2pt," COLOR ")"), "corner",
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {BODY("\\path(corner:2pt," COLOR "){\\to(x:1in,y:0in)\\to(x:0in,y:1in)\\close}"), "corner",
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {BODY("\\union(corner:2pt," COLOR "){" RECT RECT "}"), "corner",
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        {BODY("\\group(clip:\\ellipse(width:1in,height:1in,corner:2pt)){" RECT "}"), "corner",
         LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION},
        /* A corner is geometry: allowed in an outline, where paint is not. */
        {"\\let(card:\\rectangle(width:1in,height:1in,corner:2pt,fill:black))\n" BODY(RECT), "fill",
         LITRYN_PUBLISHING_HINT_GEOMETRY_PAINT},
        /* A frame's stroke is a box's line: no arrowheads. */
        {BODY("\\frame(f,x:1in,y:1in,width:1in,height:1in,stroke:(paint:black,end:arrow)){x}"),
         "end:", LITRYN_PUBLISHING_HINT_LINE_PART},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i].source, no, refused[i].hint, refused[i].at));
    }
    /* A colour is no length: an unknown name where a number belongs. */
    CHECK(refused_at(BODY(BOX("corner:black")), LITRYN_PUBLISHING_REFERENCE,
                     LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, "black"));
#undef BOX
    /* A declared outline keeps its corner; a frame's gradient fill spans its box. */
    CHECK(ready_doc(&d,
                    "\\let(card:\\rectangle(width:1in,height:1in,corner:(bottom-left:4pt)))\n" PAGE
                    "{\\card(x:1in,y:1in," COLOR ")\\group(clip:card){" RECT "}"
                    "\\frame(f,x:4in,y:1in,width:2in,height:2in,"
                    "fill:\\linear-gradient([black,white])){x}}\n"));
    CHECK(d.view.frame_paint_count == 1 &&
          GRAPHIC_PARTS(d.view, &d.view.frame_paints[0]).gradients->fill.count == 2);
    doc_close(&d);
    /* A frame's edge takes a gradient as its whole stroke does (LANGUAGE §5). */
    CHECK(ready_doc(&d, PAGE "{\\frame(f,x:1in,y:1in,width:1in,height:1in,"
                             "stroke:(top:\\linear-gradient([black,white]))){x}}\n"));
    CHECK(d.view.frame_paint_count == 1 && d.view.frame_paints[0].edges &&
          d.view.frame_paints[0].edges <= d.view.box_edge_count &&
          d.view.box_edges[d.view.frame_paints[0].edges - 1].edge[0].line.gradient.count == 2);
    doc_close(&d);
    puts("PASS corner values: rectangles, outlines and frames rounded, a frame's own fill and "
         "stroke, located refusals");
    return true;
}

/* A box's stroke by edge (LANGUAGE §5, §12): a record of top, right, bottom and left, each a
 * line merged by part with the default line, an edge not written not stroked; on a rectangle
 * drawn as itself and a frame. Each edge's line is moved half its width when aligned, rounded once
 * from the exact sum. */
static bool edge_values(void)
{
    doc d;
    CHECK(ready_doc(
        &d,
        "\\let(ink:(r:20,g:30,b:40),fine-rule:(paint:ink,width:0.25pt))\n" PAGE "{"
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:ink,stroke:(top:black,"
        "bottom:(paint:white,width:3pt,position:inside,dash:[1pt])))"
        "\\rectangle(x:3in,y:1in,width:1in,height:1in," COLOR ",stroke:(left:none))"
        "\\rectangle(x:5in,y:1in,width:1in,height:1in,corner:(top-left:0pt),"
        "stroke:(right:fine-rule,top:(paint:black,width:3pt,position:outside),left:(width:2pt)))"
        "\\frame(f,x:1in,y:3in,width:2in,height:1in,stroke:(bottom:ink)){x}}\n"));
    CHECK(d.view.graphic_count == 3 && d.view.box_edge_count == 4 && d.view.frame_paint_count == 1);
    const litryn_publishing_graphic *g = d.view.graphics;
    const litryn_publishing_stroke_edges *rows = d.view.box_edges;
    /* Top and bottom: the bottom's parts as written, the top the default line in black. */
    CHECK(g[0].edges == 1 && g[0].paints == 3u && rows[0].written == 5u &&
          g[0].stroke_value.length == 69 && !GRAPHIC_PARTS(d.view, &g[0]).line->named);
    const litryn_publishing_stroke_edge *top = &rows[0].edge[0], *bottom = &rows[0].edge[2];
    CHECK(top->line.painted && top->line.rgb == 0 && !top->line.written &&
          top->line.width.absolute.numerator == 1 && top->line.width.absolute.denominator == 72 &&
          top->value.length == 5 && top->binding.length == 9 && top->paint_name == 1);
    CHECK(bottom->line.painted && bottom->line.rgb == 0xffffffu &&
          bottom->line.width.absolute.denominator == 24 &&
          bottom->line.align == LITRYN_LINE_ALIGN_INSIDE && bottom->line.dash_count == 1 &&
          bottom->parts[1].length == 3 && bottom->bindings[2].length == 10 &&
          bottom->paint_name == 2);
    /* An edge written as none strokes nothing. */
    CHECK(g[1].edges == 2 && g[1].paints == 1u && rows[1].written == 8u &&
          !rows[1].edge[3].line.painted);
    /* A line's name; a record without a paint is black, as a box's stroke is; a zero corner is
     * square. */
    CHECK(g[2].edges == 3 && rows[2].written == 11u && rows[2].edge[1].named &&
          rows[2].edge[3].line.painted && !rows[2].edge[3].line.rgb &&
          rows[2].edge[3].line.width.absolute.denominator == 36 &&
          rows[2].edge[1].line.rgb == 0x141e28u &&
          rows[2].edge[1].line.width.absolute.denominator == 288 && rows[2].edge[0].line.painted &&
          rows[2].edge[0].line.rgb == 0 && rows[2].edge[0].line.align == LITRYN_LINE_ALIGN_OUTSIDE);
    CHECK(litryn_publishing_frame_at(d.view.order, 0).definition->paint_box == 1 &&
          d.view.frame_paints[0].edges == 4 && d.view.frame_paints[0].paints == 2u &&
          rows[3].written == 4u && rows[3].edge[2].paint_name == 12);
    /* Each edge's line, its box's edge moved half its width, the sum rounded once: 3pt is
     * 178956970.67 units, half of it 89478485.33, so the inside bottom of a box ending at 2in
     * runs at 2in less that, never at a rounded width halved. */
    litryn_publishing_edge_box at;
    CHECK(litryn_publishing_edges_materialize(&g[0], &rows[0], &at) == LITRYN_OK);
    CHECK(at.painted == 5u && at.stroke[0] == 59652324 && at.stroke[2] == 178956971 &&
          at.at[0] == 4294967296 && at.at[2] == 8589934592 - 89478485 && !at.stroke[1] &&
          !at.at[3]);
    CHECK(litryn_publishing_edges_materialize(&g[2], &rows[2], &at) == LITRYN_OK);
    CHECK(at.painted == 11u && at.at[0] == 4294967296 - 89478485 && at.at[1] == 6 * 4294967296LL &&
          at.stroke[1] == 14913081);
    doc_close(&d);

    /* Edges beside rounded corners, on a rectangle and a frame, either written first. */
    CHECK(ready_doc(&d, PAGE "{\\rectangle(x:1in,y:1in,width:1in,height:1in,corner:2pt,"
                             "stroke:(top:black))\n"
                             "\\rectangle(x:1in,y:1in,width:1in,height:1in,stroke:(top:black),"
                             "corner:(bottom-left:1pt))\n"
                             "\\frame(f,x:1in,y:1in,width:1in,height:1in,stroke:(left:black),"
                             "corner:3pt){x}}\n"));
    CHECK(d.view.graphic_count == 2 && d.view.graphics[0].edges && d.view.graphics[1].edges &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[0]).corner->corner.form == 1 &&
          GRAPHIC_PARTS(d.view, &d.view.graphics[1]).corner->corner.form == 2 &&
          d.view.frame_paint_count == 1 && d.view.frame_paints[0].edges &&
          GRAPHIC_PARTS(d.view, &d.view.frame_paints[0]).corner->corner.form == 1 &&
          d.view.box_edge_count == 3);
    doc_close(&d);

    /* An artwork's frame takes them too. */
    CHECK(ready_doc(&d, "\\artwork(a){\\frame(x:0in,y:0in,width:1in,height:1in,"
                        "stroke:(top:black)){\\body}}\n" PAGE "{\\a(x:1in,y:1in){Tag}}\n"));
    CHECK(d.view.frame_paint_count == 1 && d.view.frame_paints[0].edges == 1 &&
          d.view.box_edge_count == 1);
    doc_close(&d);

    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
#define BOX(options) "\\rectangle(x:1in,y:1in,width:1in,height:1in," options ")"

    static const struct
    {
        const char *source, *at;
        litryn_publishing_hint hint;
    } refused[] = {
        /* Edges never mix with a line's parts: located where the record leaves its first kind. */
        {BODY(BOX("stroke:(top:black,paint:white)")), "paint:", LITRYN_PUBLISHING_HINT_EDGE},
        {BODY(BOX("stroke:(paint:white,width:2pt,top:black)")),
         "top:", LITRYN_PUBLISHING_HINT_EDGE},
        {BODY(BOX("stroke:(top:black,middle:white)")), "middle:", LITRYN_PUBLISHING_HINT_EDGE},
        {BODY(BOX("stroke:(left:black,left:white)")), "left:white", LITRYN_PUBLISHING_HINT_EDGE},
        {BODY("\\frame(f,x:1in,y:1in,width:1in,height:1in,stroke:(bottom:black,cap:round)){x}"),
         "cap:", LITRYN_PUBLISHING_HINT_EDGE},
        /* Each edge is a box's line: no arrowheads or offset (a gradient paints it). */
        {BODY(BOX("stroke:(top:(paint:black,end:arrow))")),
         "end:", LITRYN_PUBLISHING_HINT_LINE_PART},
        {BODY(BOX("stroke:(top:(offset:1pt))")), "offset:", LITRYN_PUBLISHING_HINT_LINE_PART},
        /* Only a box has edges: elsewhere an edge record is no paint, refused as before. */
        {BODY("\\ellipse(x:1in,y:1in,width:1in,height:1in,stroke:(top:black))"),
         "(top:", LITRYN_PUBLISHING_HINT_COLOR},
        {BODY("\\line(x:1in,y:1in,to:(x:1in,y:0in),stroke:(top:black))"),
         "(top:", LITRYN_PUBLISHING_HINT_COLOR},
        {BODY("\\path(stroke:(top:black)){\\to(x:1in,y:0in)}"),
         "(top:", LITRYN_PUBLISHING_HINT_COLOR},
        {BODY("\\union(stroke:(top:black)){" RECT "}"), "(top:", LITRYN_PUBLISHING_HINT_COLOR},
        {"\\let(card:\\rectangle(width:1in,height:1in))\n" BODY("\\card(x:1in,stroke:(top:black))"),
         "(top:", LITRYN_PUBLISHING_HINT_COLOR},
        {BODY("\\ellipse(x:1in,y:1in,width:1in,height:1in,stroke:(paint:black,top:white))"),
         "top:", LITRYN_PUBLISHING_HINT_LINE_PART},
        /* An outline paints nothing, edges included. */
        {BODY("\\group(clip:\\rectangle(width:1in,height:1in,stroke:(top:black))){" RECT "}"),
         "stroke", LITRYN_PUBLISHING_HINT_GEOMETRY_PAINT},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i].source, no, refused[i].hint, refused[i].at));
    }
    /* A record naming edges is never a line's: no colour read from it. */
    CHECK(refused_at(BODY(BOX("stroke:(top:black,bottom:nothing)")), LITRYN_PUBLISHING_REFERENCE,
                     LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN, "nothing"));
#undef BOX
    puts("PASS edge values: rectangles and frames stroked by edge, each edge a line, aligned "
         "exactly, located refusals");
    return true;
}

/* With the first value of a list left out for its problem, the others are read as they are without
 * it: the edges of a box's stroke are edges, and a comma stands only between two keywords. */
static bool first_value_left_out(void)
{
    doc d;
    CHECK(doc_open(&d, BODY("\\rectangle(x:1in,y:1in,width:1in,height:1in,"
                            "stroke:(top:nothing,bottom:black))")) &&
          d.report.result);
    CHECK(d.view.problem_count == 1 &&
          d.view.problems[0].hint == LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN);
    CHECK(d.view.box_edge_count == 1 && d.view.box_edges[0].written == 4u);
    doc_close(&d);

    CHECK(doc_open(&d, "\\document(keywords:[1in,\"tide\",\"mill\"])\n" BODY("")) &&
          d.report.result);
    CHECK(d.view.problem_count == 1 && d.view.identity_length[3] == 10 &&
          !memcmp(d.view.identity[3], "tide, mill", 10));
    doc_close(&d);
    puts("PASS a list whose first value has a problem is read from the next one");
    return true;
}

/* A style's paragraph box (LANGUAGE §6), read where it is declared: its fill, stroke and corner
 * into a frame-paint row the style points at, each value's place kept for the editor; its inset
 * and box-width checked. Wrong values are the problems a frame's are, at what is wrong. */
static bool style_box_values(void)
{
    doc d;
    CHECK(ready_doc(&d,
                    "\\let(sand:(r:222,g:203,b:164))\n"
                    "\\style(callout,fill:sand,stroke:(top:black,bottom:(paint:sand,width:2pt)),"
                    "inset:(top:2pt),box-width:text)\n"
                    "\\style(rounded,corner:3pt,stroke:sand,font-size:9pt)\n"
                    "\\style(wide,box-width:30mm)\n"
                    "\\style(plain,font-size:9pt)\n" PAGE "{}\n"));
    CHECK(d.view.style_count == 4 && d.view.frame_paint_count == 2 && d.view.box_edge_count == 1);
    const litryn_publishing_style *callout = &d.view.styles[0], *round = &d.view.styles[1],
                                  *wide = &d.view.styles[2], *plain = &d.view.styles[3];
    CHECK(callout->box_specified == 0x1bu && callout->paint_box == 1 &&
          callout->box_values[LITRYN_PUBLISHING_BOX_WIDTH].length == 4 &&
          callout->box_bindings[LITRYN_PUBLISHING_BOX_INSET].length == 15);
    const litryn_publishing_graphic *paint = &d.view.frame_paints[0];
    CHECK(paint->paints == 3u && paint->fill_name == 12 && paint->edges == 1 &&
          d.view.box_edges[0].written == 5u && paint->node == SIZE_MAX);
    CHECK(round->box_specified == 6u && round->paint_box == 2 &&
          GRAPHIC_PARTS(d.view, &d.view.frame_paints[1]).corner->corner.form &&
          d.view.frame_paints[1].stroke_name == 12);
    CHECK(wide->box_specified == 16u && !wide->paint_box && !plain->box_specified &&
          !plain->paint_box);
    doc_close(&d);
    /* A style's box stroked by edge beside rounded corners. */
    CHECK(ready_doc(&d, "\\style(s,stroke:(top:black),corner:2pt)\n" PAGE "{}\n"));
    CHECK(d.view.frame_paint_count == 1 && d.view.frame_paints[0].edges == 1 &&
          GRAPHIC_PARTS(d.view, &d.view.frame_paints[0]).corner->corner.form == 1);
    doc_close(&d);

    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;

    static const struct
    {
        const char *source, *at;
        litryn_publishing_hint hint;
        litryn_publishing_outcome outcome;
    } refused[] = {
        {"\\style(s,stroke:(top:black,cap:round))\n" PAGE "{}\n",
         "cap:", LITRYN_PUBLISHING_HINT_EDGE, LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\style(s,corner:(middle:1pt))\n" PAGE "{}\n", "middle:", LITRYN_PUBLISHING_HINT_CORNER,
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\style(s,fill:3pt)\n" PAGE "{}\n", "3pt", LITRYN_PUBLISHING_HINT_COLOR,
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\style(s,inset:(middle:1pt))\n" PAGE "{}\n", "middle:", LITRYN_PUBLISHING_HINT_INSETS,
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\style(s,box-width:wide)\n" PAGE "{}\n", "wide", LITRYN_PUBLISHING_HINT_BOX_WIDTH,
         LITRYN_PUBLISHING_UNSUPPORTED},
        {"\\style(s,box-width:0in)\n" PAGE "{}\n", "0in", LITRYN_PUBLISHING_HINT_BOX_WIDTH,
         LITRYN_PUBLISHING_UNSUPPORTED},
        /* A figure's style holds its counter options alone. */
        {"\\style(for:\\figure,fill:black)\n" PAGE "{}\n", "\\figure",
         LITRYN_PUBLISHING_HINT_FIGURE_STYLE, LITRYN_PUBLISHING_UNSUPPORTED},
    };

    (void)no;
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i].source, refused[i].outcome, refused[i].hint, refused[i].at));
    }
    return true;
}

/* Tab stops (LANGUAGE §4): any number of stops, each leader text on one line of any length, kept
 * with its stop in a list the graph's records share by handle; anything else is refused at the
 * leader with problem 3078's explanation. */
static bool tab_stop_values(void)
{
    doc d;
    /* Thirteen stops, the last with a leader of forty bytes. */
    CHECK(ready_doc(&d, "\\style(s,tab-stops:[30mm,(at:end,align:end,leader:\". \")])\n"
                        "\\style(u,tab-stops:[(at:20mm,leader:\"\xe2\x80\xa6\")])\n"
                        "\\style(v,tab-stops:[(at:20mm,leader:\"\xe2\x80\xa6\")])\n"
                        "\\style(w,tab-stops:[1mm,2mm,3mm,4mm,5mm,6mm,7mm,8mm,9mm,10mm,11mm,12mm,"
                        "(at:13mm,leader:\"-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=\")])\n" PAGE
                        "{}\n"));
    CHECK(d.view.style_count == 4);
    const litryn_tab_table *lists = litryn_publishing_tab_lists(d.report.result);
    litryn_tab_stops s, u, w;
    CHECK(litryn_tab_table_stops(lists, litryn_publishing_tab_stops(&d.view.styles[0].paragraph),
                                 &s));
    CHECK(litryn_tab_table_stops(lists, litryn_publishing_tab_stops(&d.view.styles[1].paragraph),
                                 &u));
    CHECK(litryn_tab_table_stops(lists, litryn_publishing_tab_stops(&d.view.styles[3].paragraph),
                                 &w));
    CHECK(s.count == 2 && !s.stop[0].leader_length && s.stop[1].end &&
          s.stop[1].align == LITRYN_TAB_ALIGN_END && s.stop[1].leader_length == 2 &&
          !memcmp(s.text + s.stop[1].leader, ". ", 2));
    CHECK(u.count == 1 && u.stop[0].leader_length == 3 &&
          !memcmp(u.text + u.stop[0].leader, "\xe2\x80\xa6", 3));
    /* Equal stops are one list, named by one handle. */
    CHECK(d.view.styles[1].paragraph.tab_stops == d.view.styles[2].paragraph.tab_stops &&
          d.view.styles[0].paragraph.tab_stops != d.view.styles[1].paragraph.tab_stops);
    CHECK(w.count == 13 && w.stop[12].at_numerator && w.stop[12].leader_length == 40);
    doc_close(&d);

    static const struct
    {
        const char *source, *at;
    } refused[] = {
        {"\\style(s,tab-stops:[(at:end,leader:\"\")])\n" PAGE "{}\n", "\"\""},
        {"\\style(s,tab-stops:[(at:end,leader:\".\\n\")])\n" PAGE "{}\n", "\".\\n\""},
        {"\\style(s,tab-stops:[(at:end,leader:\"\\t\")])\n" PAGE "{}\n", "\"\\t\""},
        {"\\style(s,tab-stops:[(at:end,leader:\"\\u{2028}\")])\n" PAGE "{}\n", "\"\\u{2028}\""},
        {"\\style(s,tab-stops:[(at:end,leader:dots)])\n" PAGE "{}\n", "dots"},
        {"\\style(s,tab-stops:[(at:end,leader:2pt)])\n" PAGE "{}\n", "2pt"},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i].source, LITRYN_PUBLISHING_UNSUPPORTED,
                         LITRYN_PUBLISHING_HINT_TAB_STOPS, refused[i].at));
    }

    /* A stop without its place (3416) or with a place no stop has (3078) is left out alone,
     * the stops after it kept: a list of none is `[]`'s. */
    static const struct
    {
        const char *source, *item;
        litryn_publishing_hint hint;
        size_t kept;
    } stopless[] = {
        {"\\style(s,tab-stops:[10mm,17,20mm])\n" PAGE "{}\n", "17",
         LITRYN_PUBLISHING_HINT_LENGTH_UNIT, 2},
        {"\\style(s,tab-stops:[()])\n" PAGE "{}\n", "()", LITRYN_PUBLISHING_HINT_FIELD_REQUIRED, 0},
        {"\\style(s,tab-stops:[(align:end),20mm])\n" PAGE "{}\n", "(align:end)",
         LITRYN_PUBLISHING_HINT_FIELD_REQUIRED, 1},
        {"\\style(s,tab-stops:[(at:start),20mm])\n" PAGE "{}\n", "(at:start)",
         LITRYN_PUBLISHING_HINT_TAB_STOPS, 1},
    };

    for (size_t i = 0; i < sizeof(stopless) / sizeof(stopless[0]); ++i)
    {
        const char *source = stopless[i].source;
        CHECK(doc_open(&d, source));
        CHECK(d.report.result && d.view.problem_count == 1 && d.view.style_count == 1);
        const litryn_publishing_problem *problem = &d.view.problems[0];
        const size_t item = (size_t)(strstr(source, stopless[i].item) - source);
        CHECK(problem->hint == stopless[i].hint && problem->origin.start == item &&
              problem->origin.length == strlen(stopless[i].item) &&
              problem->left_out.start == item &&
              problem->left_out.length == strlen(stopless[i].item));
        CHECK(litryn_tab_table_stops(litryn_publishing_tab_lists(d.report.result),
                                     litryn_publishing_tab_stops(&d.view.styles[0].paragraph), &s));
        CHECK(s.count == stopless[i].kept &&
              (!s.count || (s.stop[0].at_numerator && !s.stop[0].end)));
        doc_close(&d);
    }
    puts("PASS tab stops: any number, leaders of any length kept with their stops in one shared "
         "list; empty, multi-line, tab and non-text leaders refused at the leader; a stop without "
         "its place left out alone");
    return true;
}

/* Drop caps (LANGUAGE §4): `drop-cap` is 1 to 10 lines, `drop-cap-letters` 1 to 8, kept on
 * the style; anything else is refused at the value with problem 3079's explanation, and a
 * `drop-cap-style` naming no style is refused at that name. */
static bool drop_cap_values(void)
{
    doc d;
    CHECK(ready_doc(&d, "\\style(capital,font-weight:700)\n"
                        "\\style(s,drop-cap:3,drop-cap-letters:2,drop-cap-style:capital)\n"
                        "\\style(t,drop-cap:10)\n" PAGE "{}\n"));
    CHECK(d.view.style_count == 3);
    const litryn_publishing_paragraph *s = &d.view.styles[1].paragraph;
    const litryn_publishing_paragraph *t = &d.view.styles[2].paragraph;
    CHECK(s->drop_cap == 3 && s->drop_cap_letters == 2 && !strcmp(s->drop_cap_style, "capital") &&
          (s->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_STYLE)));
    CHECK(t->drop_cap == 10 && !(t->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_LETTERS)));
    doc_close(&d);
    static const char *const refused[][2] = {
        {"\\style(s,drop-cap:0)\n" PAGE "{}\n", "0)"},
        {"\\style(s,drop-cap:11)\n" PAGE "{}\n", "11"},
        {"\\style(s,drop-cap:2.5)\n" PAGE "{}\n", "2.5"},
        {"\\style(s,drop-cap:3pt)\n" PAGE "{}\n", "3pt"},
        {"\\style(s,drop-cap:3,drop-cap-letters:0)\n" PAGE "{}\n", "0)"},
        {"\\style(s,drop-cap:3,drop-cap-letters:9)\n" PAGE "{}\n", "9"},
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i][0], LITRYN_PUBLISHING_UNSUPPORTED,
                         LITRYN_PUBLISHING_HINT_DROP_CAP, refused[i][1]));
    }
    CHECK(refused_at("\\style(s,drop-cap:3,drop-cap-style:missing)\n" PAGE "{}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN,
                     "missing"));
    puts("PASS drop caps: lines, letters and style kept on the style; out of range values refused "
         "at the value, an unknown style at its name");
    return true;
}

/* Indents (LANGUAGE §4): `start-indent`, `first-indent` and `end-indent` are absolute
 * lengths kept on the style, the first one signed; a negative start or end indent, or a number
 * without a unit, is refused at the value with problem 3080's explanation, and `em` at the value as
 * elsewhere. */
static bool indent_values(void)
{
    doc d;
    CHECK(ready_doc(&d, "\\style(s,start-indent:12mm,first-indent:-12mm,end-indent:6pt)\n"
                        "\\style(t,first-indent:0.25in)\n" PAGE "{}\n"));
    CHECK(d.view.style_count == 2);
    const litryn_publishing_paragraph *s = &d.view.styles[0].paragraph;
    const litryn_publishing_paragraph *t = &d.view.styles[1].paragraph;
    CHECK(s->first_indent.absolute.negative && s->first_indent.absolute.numerator &&
          !s->end_indent.absolute.negative && s->end_indent.absolute.numerator == 1 &&
          s->end_indent.absolute.denominator == 12 &&
          (s->specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)) &&
          (s->specified & (1u << LITRYN_PUBLISHING_END_INDENT)));
    CHECK(t->first_indent.absolute.numerator == 1 && t->first_indent.absolute.denominator == 4 &&
          !t->first_indent.absolute.negative &&
          !(t->specified & (1u << LITRYN_PUBLISHING_END_INDENT)));
    doc_close(&d);
    static const char *const refused[][2] = {
        {"\\style(s,end-indent:-1pt)\n" PAGE "{}\n", "-1pt"},
        {"\\style(s,start-indent:-1pt)\n" PAGE "{}\n", "-1pt"},
        {"\\style(s,first-indent:3)\n" PAGE "{}\n", "3)"},
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i][0], LITRYN_PUBLISHING_UNSUPPORTED,
                         LITRYN_PUBLISHING_HINT_INDENT, refused[i][1]));
    }
    /* An em indent is kept as written (the paragraph's font size resolves it); a negative em
     * start indent and a first indent whose parts differ in sign are refused at the value. */
    CHECK(refused_at("\\style(s,start-indent:-1em)\n" PAGE "{}\n", LITRYN_PUBLISHING_UNSUPPORTED,
                     LITRYN_PUBLISHING_HINT_INDENT, "-1em"));
    CHECK(refused_at("\\style(s,first-indent:1em - 2pt)\n" PAGE "{}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_INDENT, "1em - 2pt"));
    puts("PASS indents: start, first (signed) and end indents, absolute or em, kept on the style; "
         "negative start or end, mixed-sign first and non-lengths refused at the value");
    return true;
}

/* First-line styles (LANGUAGE §4): `first-line-style` names a declared style, kept on the
 * style; a name that is no style is refused at that name, and a style the first line cannot take
 * (no text property it takes: paragraph properties alone; or language, underline or overline) is
 * refused at the `first-line-style:` value with problem 3087's explanation, through its base too.
 */
static bool first_line_values(void)
{
    doc d;
    CHECK(ready_doc(&d, "\\style(lead,caps:small,tracking:0.05em)\n"
                        "\\style(s,first-line-style:lead)\n" PAGE "{}\n"));
    const litryn_publishing_paragraph *s = &d.view.styles[1].paragraph;
    CHECK(!strcmp(s->first_line_style, "lead") &&
          (s->specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)));
    doc_close(&d);
    static const char *const refused[] = {
        "\\style(lead,space-after:6pt)\n\\style(s,first-line-style:lead)\n" PAGE "{}\n",
        "\\style(lead,caps:small,language:\"fr\")\n\\style(s,first-line-style:lead)\n" PAGE "{}\n",
        "\\style(lead,underline:true)\n\\style(s,first-line-style:lead)\n" PAGE "{}\n",
        "\\style(lead,color:black,text-stroke:(width:1pt))\n\\style(s,first-line-style:lead)\n" PAGE
        "{}\n",
        "\\style(base,overline:true)\n\\style(lead,base:base,caps:small)\n"
        "\\style(s,first-line-style:lead)\n" PAGE "{}\n",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(refused_at(refused[i], LITRYN_PUBLISHING_UNSUPPORTED,
                         LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE, "lead)\n" PAGE));
    }
    CHECK(refused_at("\\style(s,first-line-style:missing)\n" PAGE "{}\n",
                     LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN,
                     "missing"));
    puts("PASS first-line styles: the name kept on the style; an unknown style refused at its "
         "name, a paragraph-only style and one setting language, underline or overline (also by "
         "its base) refused at the value");
    return true;
}

/* Shadows and glows (LANGUAGE §5): the defaults merged by part, the content's bounds kept for
 * paint, and each refusal located at the option or its part. */
static bool shade_graph(void)
{
#define BODY(content) PAGE "{" content "}\n"
#define SQUARE "\\rectangle(x:1in,y:1in,width:1in,height:1in," COLOR ")"
    {
        doc d;
        CHECK(ready_doc(&d, BODY("\\group(x:0.5in,shadow:black,glow:(paint:(r:255,g:200,b:0),"
                                 "blur:3mm)){" SQUARE "}")));
        const litryn_publishing_effect *e =
            litryn_publishing_node_effect(&d.view, &d.view.nodes[0]);
        const litryn_publishing_shade *shadow = &e->shade[LITRYN_PUBLISHING_SHADOW];
        const litryn_publishing_shade *glow = &e->shade[LITRYN_PUBLISHING_GLOW];
        CHECK(shadow->present && !shadow->record && glow->present && glow->record);
        CHECK(!shadow->rgb[0] && !shadow->rgb[1] && !shadow->rgb[2]);
        CHECK(shadow->opacity.numerator == 3 && shadow->opacity.denominator == 4);
        CHECK(shadow->offset[0].absolute.numerator == 5 &&
              shadow->offset[0].absolute.denominator == 127 &&
              shadow->blur.absolute.numerator == 5 && shadow->blur.absolute.denominator == 127);
        CHECK(glow->rgb[0] == 255 && glow->rgb[1] == 200 && !glow->rgb[2]);
        CHECK(glow->blur.absolute.numerator == 15 && glow->blur.absolute.denominator == 127 &&
              !glow->offset_units[0] && !glow->offset_units[1]);
        CHECK(glow->opacity.numerator == 3 && glow->opacity.denominator == 4);
        /* Its content's bounds in its parent's (the page's) coordinates, a 1200th wider. */
        const int64_t slack = LITRYN_AFFINE_ONE / 1200 + 1;
        CHECK(e->shade_bounds[0] == (LITRYN_AFFINE_ONE * 3 / 2) - slack &&
              e->shade_bounds[1] == LITRYN_AFFINE_ONE - slack &&
              e->shade_bounds[2] == (LITRYN_AFFINE_ONE * 5 / 2) + slack &&
              e->shade_bounds[3] == 2 * LITRYN_AFFINE_ONE + slack);
        CHECK(!litryn_publishing_effect_is_neutral(e) &&
              !litryn_publishing_effect_is_translation(e));
        doc_close(&d);
        /* Inside a group that only moves it: bounds in that group's children's coordinates. */
        CHECK(ready_doc(
            &d, BODY("\\group(x:1in,clip:\\rectangle(width:5in,height:5in)){"
                     "\\group(rotation:30deg,shadow:(offset:(x:0mm,y:2mm),opacity:50%)){" SQUARE
                     "\\ellipse(x:0in,y:0in,width:1in,height:1in," COLOR ")"
                     "\\image(\"op.png\",x:2in,y:2in)\\image(\"j.jpg\",x:3in,y:0in)"
                     "\\group(opacity:50%,clip:\\ellipse(width:1in,height:1in)){" SQUARE "}}}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[1])->shade[0].present &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[1])->shade_bounds[2]);
        doc_close(&d);
        /* A feather alone, its length kept and materialized. */
        CHECK(ready_doc(&d, BODY("\\group(feather:2mm){" SQUARE "}")));
        CHECK(
            litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->has_feather &&
            litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->feather.absolute.numerator ==
                10 &&
            litryn_publishing_node_effect(&d.view, &d.view.nodes[0])
                    ->feather.absolute.denominator == 127 &&
            litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2] &&
            !litryn_publishing_effect_is_neutral(
                litryn_publishing_node_effect(&d.view, &d.view.nodes[0])));
        doc_close(&d);
        /* Strokes, lines and edges are drawn; a stroke widens the bounds by five widths. */
        CHECK(ready_doc(&d, BODY("\\group(shadow:black){\\rectangle(x:1in,y:1in,width:1in,"
                                 "height:1in,stroke:(paint:black,width:0.015625in))}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[0] ==
                  LITRYN_AFFINE_ONE - 5 * (LITRYN_AFFINE_ONE / 64) - slack &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[3] ==
                  2 * LITRYN_AFFINE_ONE + 5 * (LITRYN_AFFINE_ONE / 64) + slack);
        doc_close(&d);
        CHECK(ready_doc(&d, BODY("\\group(glow:white,rotation:30deg){\\line(x:0in,y:0in,to:(x:1in,"
                                 "y:1in),stroke:(paint:black,end:arrow,dash:[2pt,1pt]))"
                                 "\\rectangle(x:0in,y:0in,width:1in,height:1in,stroke:(top:black,"
                                 "left:(paint:black,width:2pt)))}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
        /* A stroke whose map skews its pen, or scales it unevenly: drawn (the raster maps the
         * pen), bounded by its reach before the map. */
        CHECK(ready_doc(&d, BODY("\\group(shadow:black,scale:(x:50%,y:100%)){\\line(x:0in,y:0in,"
                                 "to:(x:1in,y:1in),stroke:black)}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].present &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2] >
                  litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[0]);
        doc_close(&d);
        CHECK(ready_doc(&d, BODY("\\group(shadow:black){\\group(matrix:[1,0,0.25,1,0in,0in]){"
                                 "\\ellipse(x:0in,y:0in,width:1in,height:1in,stroke:black)}}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].present &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
        /* A blurred shade's gradient, kept whole for the pixels' box; its first stop previews. */
        CHECK(ready_doc(&d, BODY("\\group(glow:(paint:\\linear-gradient([black,white]),"
                                 "blur:2mm)){" SQUARE "}")));
        {
            const litryn_publishing_shade *g =
                &litryn_publishing_node_effect(&d.view, &d.view.nodes[0])
                     ->shade[LITRYN_PUBLISHING_GLOW];
            const litryn_gradient_stop *stops = NULL;
            size_t count = 0;
            CHECK(g->present && g->device && g->gradient.count == 2 && !g->rgb[0] &&
                  litryn_stop_table_gradient(d.view.stops, g->gradient.stops, &stops, &count) &&
                  count == 2 && stops[1].rgb == 0xffffffu);
        }
        doc_close(&d);
        /* Any ink at blur 0: hard copies paint it. */
        CHECK(ready_doc(
            &d, BODY("\\group(shadow:(paint:(c:0%,m:0%,y:0%,k:50%),blur:0mm)){" SQUARE "}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].hard &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].device &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].ink.space ==
                  LITRYN_INK_CMYK);
        doc_close(&d);
        /* Any ink blurred too: CMYK, Lab, a spot, kept with their ink. */
        CHECK(
            ready_doc(&d, BODY("\\group(shadow:(paint:(c:0%,m:0%,y:0%,k:50%)),glow:(spot:\"Gold\","
                               "fallback:(c:0%,m:20%,y:90%,k:0%))){" SQUARE "}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].device &&
              !litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].hard &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].ink.space ==
                  LITRYN_INK_CMYK &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[1].device &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[1].ink.space ==
                  LITRYN_INK_SPOT);
        doc_close(&d);
        /* A PNG that can be transparent covers by its alpha. */
        CHECK(ready_doc(&d, BODY("\\group(shadow:black,feather:1mm){\\image(\"r.png\",x:0in,"
                                 "y:0in)}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
        /* Blur 0: a hard shade, drawn as vector, so no pixels however large. */
        CHECK(ready_doc(&d, BODY("\\group(shadow:(blur:0mm),glow:(blur:0in)){"
                                 "\\rectangle(x:0in,y:0in,width:60in,height:60in," COLOR ")}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].hard &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[1].hard &&
              !litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].blur_units &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
        /* A frame's text is drawn: its ink is bounded at paint, so a frame alone adds no bounds
         * here, only that it holds text. */
        CHECK(ready_doc(&d, "\\story(s,through:[f]){x}\n" BODY(
                                "\\group(feather:2mm,glow:white){" TEXT_FRAME("f") "}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_paint_bounds &&
              !litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[0] &&
              !litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
        CHECK(ready_doc(&d, "\\story(s,through:[f]){x}\n" BODY(
                                "\\group(glow:white){" TEXT_FRAME("f") SQUARE "}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_paint_bounds &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
        /* Under a hard shade too: paint copies its glyphs' outlines. */
        CHECK(ready_doc(&d, "\\story(s,through:[f]){x}\n" BODY(
                                "\\group(glow:white,shadow:(blur:0mm)){" TEXT_FRAME("f") "}")));
        CHECK(litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_paint_bounds &&
              litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade[0].hard);
        doc_close(&d);
        /* Anywhere but a page's body under groups that at most move it, drawn per occurrence in
         * page space: bounded and sized at paint, so no bounds here. */
        static const char *const devices[] = {
            "\\artwork(a){\\group(shadow:black){" SQUARE "}}\n" BODY("\\a"),
            BODY("\\group(rotation:10deg){\\group(shadow:black){" SQUARE "}}"),
            BODY("\\group(scale:50%){\\group(glow:white){" SQUARE "}}"),
            BODY("\\group(rotation:5deg){\\group(feather:2mm){" SQUARE "}}"),
            BODY("\\group(width:2in,height:2in,fit:contain){\\group(shadow:black){" SQUARE "}}"),
            BODY("\\group(mask:\\group{\\group(shadow:black){" SQUARE "}}){" SQUARE "}")};
        for (size_t k = 0; k < sizeof(devices) / sizeof(devices[0]); ++k)
        {
            CHECK(ready_doc(&d, devices[k]));
            bool device = false;
            for (size_t n = 0; n < d.view.node_count; ++n)
            {
                const litryn_publishing_effect *x =
                    litryn_publishing_node_effect(&d.view, &d.view.nodes[n]);
                if (litryn_publishing_effect_shaded(x))
                {
                    device = x->shade_device && !x->shade_bounds[0] && !x->shade_bounds[2];
                }
            }
            CHECK(device);
            doc_close(&d);
        }
        /* What the graph cannot bound is bounded at paint: a use of an artwork, a group
         * with effects of its own; a mask and a placed SVG paint within their leaves' bounds,
         * and a hard shade copies a PNG that can be transparent through a mask of it. */
        static const char *const painted[] = {
            "\\artwork(a){" SQUARE "}\n" BODY("\\group(shadow:black){\\a}"),
            BODY("\\group(shadow:black){\\group(glow:white){" SQUARE "}}"),
            BODY("\\group(shadow:(blur:0mm)){\\group(feather:1mm){" SQUARE "}}")};
        for (size_t k = 0; k < sizeof(painted) / sizeof(painted[0]); ++k)
        {
            CHECK(ready_doc(&d, painted[k]));
            size_t at = 0;
            while (at < d.view.node_count &&
                   !litryn_publishing_effect_shaded(
                       litryn_publishing_node_effect(&d.view, &d.view.nodes[at])))
            {
                ++at;
            }
            CHECK(at < d.view.node_count &&
                  litryn_publishing_node_effect(&d.view, &d.view.nodes[at])->shade_paint_bounds);
            doc_close(&d);
        }
        static const char *const bounded[] = {
            "\\artwork(a){" SQUARE "}\n" BODY("\\group(shadow:black,mask:a){" SQUARE "}"),
            "\\artwork(a){" SQUARE "}\n" BODY("\\group(shadow:black){\\group(mask:a){" SQUARE "}}"),
            BODY("\\group(glow:white,shadow:(blur:0mm)){\\image(\"r.png\",x:0in,y:0in)}"),
            BODY("\\group(shadow:black){\\image(\"d.svg\",x:0in,y:0in)}")};
        for (size_t k = 0; k < sizeof(bounded) / sizeof(bounded[0]); ++k)
        {
            CHECK(ready_doc(&d, bounded[k]));
            size_t at = 0;
            while (at < d.view.node_count &&
                   !litryn_publishing_effect_shaded(
                       litryn_publishing_node_effect(&d.view, &d.view.nodes[at])))
            {
                ++at;
            }
            CHECK(at < d.view.node_count &&
                  !litryn_publishing_node_effect(&d.view, &d.view.nodes[at])->shade_paint_bounds &&
                  litryn_publishing_node_effect(&d.view, &d.view.nodes[at])->shade_bounds[2]);
            doc_close(&d);
        }
        /* A group painting nothing has nothing to shade. */
        CHECK(ready_doc(&d, BODY("\\group(shadow:black){\\group{}}")));
        CHECK(!litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_paint_bounds);
        CHECK(!litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[0] &&
              !litryn_publishing_node_effect(&d.view, &d.view.nodes[0])->shade_bounds[2]);
        doc_close(&d);
    }

    static const struct
    {
        const char *source, *located;
        litryn_publishing_hint hint;
    } refused[] = {
        /* The form, located at the part. */
        {BODY("\\group(shadow:(size:1mm)){" SQUARE "}"), "(size:1mm)",
         LITRYN_PUBLISHING_HINT_EFFECT_FORM},
        {BODY("\\group(shadow:(blur:1mm,size:1mm)){" SQUARE "}"), "size:1mm",
         LITRYN_PUBLISHING_HINT_EFFECT_FORM},
        {BODY("\\group(glow:(offset:(x:1mm,y:1mm))){" SQUARE "}"),
         "offset:", LITRYN_PUBLISHING_HINT_EFFECT_FORM},
        {BODY("\\group(shadow:(paint:black,paint:white)){" SQUARE "}"), "paint:white",
         LITRYN_PUBLISHING_HINT_EFFECT_FORM},
        {BODY("\\group(shadow:(opacity:150%)){" SQUARE "}"), "150%",
         LITRYN_PUBLISHING_HINT_EFFECT_FORM},
        {BODY("\\group(shadow:(offset:3mm)){" SQUARE "}"), "3mm",
         LITRYN_PUBLISHING_HINT_EFFECT_FORM},
        /* A gradient spans a blurred shade's pixels; a hard one has none. */
        {BODY("\\group(shadow:(paint:\\linear-gradient([black,white]),blur:0mm)){" SQUARE "}"),
         "\\linear-gradient", LITRYN_PUBLISHING_HINT_EFFECT_PAINT},
        {BODY("\\group(shadow:(blur:-1mm)){" SQUARE "}"), "-1mm",
         LITRYN_PUBLISHING_HINT_EFFECT_BLUR},
        {BODY("\\group(glow:(blur:50%)){" SQUARE "}"), "50%", LITRYN_PUBLISHING_HINT_EFFECT_BLUR},
        {BODY("\\group(feather:0mm){" SQUARE "}"), "feather:0mm",
         LITRYN_PUBLISHING_HINT_EFFECT_BLUR},
        {BODY("\\group(feather:-1mm){" SQUARE "}"), "feather:-1mm",
         LITRYN_PUBLISHING_HINT_EFFECT_BLUR},
        {BODY("\\group(feather:2){" SQUARE "}"), "feather:2", LITRYN_PUBLISHING_HINT_EFFECT_BLUR},
        /* A placed PDF page, whose content nothing reads, at the option. */
        {BODY("\\group(shadow:black){\\image(\"p.pdf\",x:0in,y:0in)}"), "shadow:black",
         LITRYN_PUBLISHING_HINT_EFFECT_CONTENT},
        {BODY("\\group(feather:1mm){\\group{\\image(\"p.pdf\",x:0in,y:0in)}}"), "feather:1mm",
         LITRYN_PUBLISHING_HINT_EFFECT_CONTENT},
        /* More than 65536 pixels on a side, at that effect: 230 inches at the finest step. */
        {BODY("\\group(glow:white,shadow:(blur:0.1mm)){\\rectangle(x:0in,y:0in,width:230in,"
              "height:1in," COLOR ")}"),
         "shadow:(blur:0.1mm)", LITRYN_PUBLISHING_HINT_EFFECT_SIZE},
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
    {
        CHECK(graph_refuses(refused[i].source, LITRYN_PUBLISHING_UNSUPPORTED, refused[i].hint,
                            refused[i].located));
    }
    /* Groups only: a leaf takes no shadow. */
    CHECK(graph_refuses(
        BODY("\\rectangle(x:0in,y:0in,width:1in,height:1in," COLOR ",shadow:black)"),
        LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "shadow:black"));
#undef SQUARE
#undef BODY
    puts("PASS shadows and glows: merged by part over the defaults, bounds kept, every refusal "
         "located");
    return true;
}

/* The `k`th drawn leaf of the artwork use `p` draws: its instance's, or the artwork's own. */
static const litryn_publishing_graphic *drawn_leaf(const doc *d, size_t p, size_t k)
{
    const size_t owner = d->view.placements[p].artwork;
    for (size_t i = 0; i < d->view.node_count; ++i)
    {
        const litryn_publishing_node *n = &d->view.nodes[i];
        if (n->owner == owner && n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC && !k--)
        {
            return &d->view.graphics[n->object];
        }
    }
    return NULL;
}

/* An artwork's inputs (LANGUAGE §12 "Inputs"): each input name stands for a value of its kind
 * wherever such a value is read inside the artwork, and a use draws an instance of the artwork
 * with the values it gives, read in the calling document; uses giving the same values share one;
 * every misuse located. */
static bool artwork_paint_inputs(void)
{
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    const litryn_publishing_hint form = LITRYN_PUBLISHING_HINT_INPUT_FORM;
    const litryn_publishing_hint required = LITRYN_PUBLISHING_HINT_INPUT_REQUIRED;
#define BODY(content) PAGE "{" content "}\n"
#define TAG(inputs, leaf) "\\artwork(tag,inputs:(" inputs ")){" leaf "}\n"
#define SQUARE(paint) "\\rectangle(x:0in,y:0in,width:1in,height:1in," paint ")"
    {
        doc d;
        CHECK(ready_doc(&d, "\\let(sand:(r:200,g:180,b:150),rust:(c:0%,m:60%,y:80%,k:20%))\n" TAG(
                                "tone:sand,edge:color",
                                SQUARE("fill:tone,stroke:(paint:edge,width:2pt)") " \\line(x:0in,"
                                                                                  "y:2in,to:(x:1in,"
                                                                                  "y:0in),stroke:"
                                                                                  "tone)")
                                BODY("\\tag(x:1in,y:1in,edge:black)"
                                     "\\tag(x:3in,y:1in,tone:rust,"
                                     "edge:(r:1,g:2,b:3))"
                                     "\\tag(x:5in,y:1in,edge:(r:1,g:2,b:3),tone:rust)")));
        /* Each use's instance paints with its values; the second and third give the same, and
         * the first what the artwork's own reads (a required colour reads black there). */
        CHECK(d.view.placement_count == 3);
        const size_t first = d.view.placements[0].artwork, second = d.view.placements[1].artwork;
        CHECK(first != second && d.view.placements[2].artwork == second &&
              !d.view.owners[first].instance && d.view.owners[second].instance);
        const litryn_publishing_graphic *plain = drawn_leaf(&d, 0, 0);
        const litryn_publishing_graphic *rust = drawn_leaf(&d, 1, 0);
        const litryn_publishing_graphic *line = drawn_leaf(&d, 1, 1);
        CHECK(plain && rust && line);
        CHECK(plain->rgb[0] == 200 && !plain->stroke_rgb[0] &&
              !GRAPHIC_PARTS(d.view, plain).gradients->stroke.count);
        CHECK(rust->ink.space == LITRYN_INK_CMYK &&
              !GRAPHIC_PARTS(d.view, rust).gradients->fill.count && rust->stroke_rgb[0] == 1 &&
              rust->stroke_rgb[2] == 3);
        CHECK(line->ink.space == LITRYN_INK_CMYK);
        doc_close(&d);
    }
    /* Uses that give alike share one, however many give what, and each other draws its own. */
    {
        char text[4096];
        int length = snprintf(text, sizeof text,
                              TAG("size:1in", "\\rectangle(x:0in,y:0in,width:size,height:1in,"
                                              "fill:black)") PAGE "{");
        for (int k = 0; k < 40; ++k)
        {
            length += snprintf(text + length, sizeof text - (size_t)length,
                               "\\tag(x:1in,y:1in,size:%din)", 2 + k / 2);
        }
        snprintf(text + length, sizeof text - (size_t)length, "}\n");
        doc d;
        CHECK(ready_doc(&d, text));
        CHECK(d.view.placement_count == 40 && !d.view.problem_count);
        for (size_t k = 0; k < 40; ++k)
        {
            const size_t own = d.view.placements[k].artwork;
            const litryn_publishing_graphic *leaf = drawn_leaf(&d, k, 0);
            CHECK(d.view.owners[own].instance && leaf);
            CHECK(leaf->lengths[2].absolute.numerator ==
                  (2 + k / 2) * leaf->lengths[2].absolute.denominator);
            CHECK(k % 2 ? own == d.view.placements[k - 1].artwork
                        : !k || own != d.view.placements[k - 1].artwork);
        }
        doc_close(&d);
    }
    /* A gradient default makes a paint input, which a use may give a colour. */
    {
        doc d;
        CHECK(ready_doc(&d, TAG("tone:\\linear-gradient([black,white])", SQUARE("fill:tone"))
                                BODY("\\tag(x:1in,y:1in,tone:white)\\tag(x:3in,y:1in)")));
        const litryn_publishing_graphic *white = drawn_leaf(&d, 0, 0);
        const litryn_publishing_graphic *own = drawn_leaf(&d, 1, 0);
        CHECK(white && own && white->rgb[0] == 255 &&
              !GRAPHIC_PARTS(d.view, white).gradients->fill.count &&
              GRAPHIC_PARTS(d.view, own).gradients->fill.count == 2 &&
              !d.view.owners[d.view.placements[1].artwork].instance);
        doc_close(&d);
    }
    /* Every kind stands where a value of it is read: an angle and a percentage in a group, a
     * length in a stroke's width, a list in its dash, a choice of words in its cap, a colour in
     * a gradient's stop and an edge's stroke. */
    {
        doc d;
        CHECK(ready_doc(
            &d, TAG("turn:0deg,see:100%,w:1pt,beat:[3pt,2pt],ends:\\choice([butt,round]),"
                    "tone:black",
                    "\\group(rotation:turn,opacity:see){" SQUARE(
                        "fill:\\linear-gradient([tone,white]),stroke:(top:(paint:tone,width:w,"
                        "dash:beat,cap:ends))") "}")
                    BODY("\\tag(x:1in,y:1in,turn:30deg,see:50%,w:2pt,beat:[1pt,1pt],ends:round,"
                         "tone:(r:9,g:8,b:7))")));
        CHECK(group_at(&d, 0) && group_at(&d, 1));
        const litryn_publishing_effect *own = group_effect_at(&d, 0);
        const litryn_publishing_effect *turned = group_effect_at(&d, 1);
        CHECK(own->matrix.b == 0 && turned->matrix.b != 0 && turned->has_opacity &&
              turned->opacity_fixed * 2 == LITRYN_AFFINE_ONE);
        const litryn_publishing_graphic *g = drawn_leaf(&d, 0, 0);
        CHECK(g && GRAPHIC_PARTS(d.view, g).gradients->fill.count == 2);
        doc_close(&d);
    }
    /* A required input is given by every use and every decoration. */
    CHECK(refused_at(TAG("tone:color", SQUARE("fill:tone")) BODY("\\tag(x:1in,y:1in)"), no,
                     required, "\\tag(x:1in"));
    CHECK(refused_at(TAG("tone:paint", SQUARE("fill:tone")) "\\paginate(r,decorations:[tag]){x}\n",
                     no, required, "tag]"));
    /* A mask by name paints its artwork's defaults, which a required input lacks. */
    CHECK(refused_at(TAG("tone:color", SQUARE("fill:tone"))
                         BODY("\\group(mask:tag){\\rectangle(x:0in,y:0in,width:1in,height:1in)}"),
                     no, required, "tag){"));
    /* A colour input takes no gradient, no word and no length: refused at the value given. */
    CHECK(refused_at(TAG("tone:color", SQUARE("fill:tone"))
                         BODY("\\tag(x:1in,y:1in,tone:\\linear-gradient([black,white]))"),
                     no, form, "\\linear-gradient([black,white]))"));
    CHECK(refused_at(TAG("tone:black", SQUARE("fill:tone")) BODY("\\tag(x:1in,y:1in,tone:none)"),
                     no, form, "none)"));
    CHECK(refused_at(TAG("tone:black", SQUARE("fill:tone")) BODY("\\tag(x:1in,y:1in,tone:3mm)"), no,
                     form, "3mm)"));
    /* A choice takes one of its entries alone. */
    CHECK(refused_at(TAG("ends:\\choice([butt,round])", SQUARE("stroke:(paint:black,cap:ends)"))
                         BODY("\\tag(x:1in,y:1in,ends:square)"),
                     no, form, "square)"));
    /* An input stands only where a value of its kind is read: refused at its name as its value
     * written there is. */
    CHECK(refused_at(TAG("tone:black", SQUARE("fill:black") "\\rectangle(x:0in,y:0in,width:tone,"
                                                            "height:1in)") BODY(""),
                     LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN,
                     "tone,height"));
    CHECK(refused_at(TAG("tone:black", SQUARE("fill:black") "\\rectangle(x:0in,y:0in,width:black,"
                                                            "height:1in)") BODY(""),
                     LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN,
                     "black,height"));
    /* What no input's default is: an empty choice, a word alone, a geometry with nothing to
     * stand for it; a name its kind's options read as a word; a choice of words and values. */
    CHECK(refused_at(TAG("side:\\choice([])", SQUARE("fill:black")) BODY(""), no, form, "side:"));
    CHECK(refused_at(TAG("tone:none", SQUARE("fill:black")) BODY(""), no, form, "tone:none"));
    CHECK(refused_at(TAG("cut:geometry", SQUARE("fill:black")) BODY(""), no, form, "cut:geometry"));
    CHECK(refused_at(TAG("white:black", SQUARE("fill:black")) BODY(""), no,
                     LITRYN_PUBLISHING_HINT_WORD_NAME, "white:black"));
    CHECK(refused_at("\\let(wide:4mm)\n" TAG("size:\\choice([narrow,wide])", SQUARE("fill:black"))
                         BODY(""),
                     no, LITRYN_PUBLISHING_HINT_CHOICE_MIX, "\\choice([narrow"));
    /* A value of a choice that has a problem is left out: the first of the others is the default,
     * and without others the input is left out too, for those problems alone. */
    {
        static const struct
        {
            const char *text, *at[2];
            size_t inputs;
        } left[] = {{TAG("size:\\choice([1in/0,3mm,4mm]),tone:black", SQUARE("fill:tone"))
                         BODY("\\tag(x:1in,y:1in,size:4mm)"),
                     {"1in/0"},
                     2},
                    {TAG("size:\\choice([1in/0]),tone:black", SQUARE("fill:tone"))
                         BODY("\\tag(x:1in,y:1in)"),
                     {"1in/0"},
                     1},
                    {TAG("side:\\choice([\\nosuch,a.b])", SQUARE("fill:black"))
                         BODY("\\tag(x:1in,y:1in)"),
                     {"\\nosuch", "a.b"},
                     0}};

        for (size_t i = 0; i < sizeof(left) / sizeof(left[0]); ++i)
        {
            const char *text = left[i].text;
            const size_t count = left[i].at[1] ? 2 : 1;
            doc d;
            CHECK(doc_open(&d, text));
            CHECK(d.report.result && d.view.problem_count == count &&
                  d.view.input_count == left[i].inputs);
            for (size_t k = 0; k < count; ++k)
            {
                CHECK(d.view.problems[k].origin.start ==
                      (size_t)(strstr(text, left[i].at[k]) - text));
            }
            doc_close(&d);
        }
    }
    /* A choice of any number of words (LANGUAGE "Limits"): seventy, the last given by a use. */
    {
        char words[1024] = "";
        for (int k = 0; k < 70; ++k)
        {
            char word[16];
            snprintf(word, sizeof word, "%sw%d", k ? "," : "", k);
            strcat(words, word);
        }
        char text[2048];
        snprintf(text, sizeof text,
                 "\\artwork(tag,inputs:(side:\\choice([%s]))){" SQUARE(
                     "fill:black") "}\n" PAGE "{\\tag(x:1in,y:1in,side:w69)\\tag(x:3in,y:1in)}\n",
                 words);
        doc d;
        CHECK(ready_doc(&d, text));
        CHECK(drawn_leaf(&d, 0, 0) && drawn_leaf(&d, 1, 0));
        doc_close(&d);
    }
    /* A command's choice alike; one of words alone is free beside a value of another name. */
    CHECK(refused_at("\\let(warn:2mm)\n\\command(note,inputs:(kind:\\choice([info,warn])),"
                     "takes:inline){return doc.text('x')}\n" BODY(""),
                     no, LITRYN_PUBLISHING_HINT_CHOICE_MIX, "\\choice([info"));
#undef SQUARE
#undef TAG
#undef BODY
    puts("PASS artwork inputs: one instance per distinct set of values, each kind where its "
         "values are read, defaults and required inputs, every refusal located");
    return true;
}

/* Whether `q` is exactly n/d inches. */
static bool inches_are(litryn_quantity_length q, litryn_u64 n, litryn_u64 d)
{
    return !q.absolute.negative && !q.em.numerator &&
           q.absolute.numerator * d == n * q.absolute.denominator;
}

/* Every placed picture sizes alike (LANGUAGE §5 "Placed pictures size alike"): an artwork's use, on
 * a page, in an artwork, in text and as a figure's picture, takes one of `width:` or `height:`,
 * which scales its artwork in proportion about its origin, exactly; both refuse at the second, as
 * an image's do; a decoration takes no size, no input is named for one, and an artwork with no size
 * right of and below its origin refuses at the length. */
static bool placed_pictures(void)
{
#define DOT "\\artwork(dot){\\rectangle(width:1in,height:0.5in," COLOR ")}\n"
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    {
        doc d;
        CHECK(ready_doc(&d, DOT
                        "\\artwork(pair){\\dot(width:2in) \\dot(x:2.5in,height:0.5in)}\n" PAGE
                        "{\\dot(x:1in,y:1in,width:2in) \\dot(height:2in) \\pair(width:7in)}\n"));
        /* Its size, as written and as followed; its map scales it by that ratio about its x and
         * y. */
        static const litryn_u64 sizes[3][4] = {{2, 1, 1, 1}, {4, 1, 2, 1}, {7, 1, 2, 1}};
        size_t seen = 0;
        for (size_t p = 0; p < d.view.placement_count; ++p)
        {
            const litryn_publishing_placement *row = &d.view.placements[p];
            const litryn_publishing_node *n = &d.view.nodes[row->node];
            if (!row->sized || d.view.owners[n->owner].kind != LITRYN_PUBLISHING_OWNER_PAGE)
            {
                continue;
            }
            CHECK(seen < 3 && row->scaled &&
                  inches_are(row->size[0], sizes[seen][0], sizes[seen][1]) &&
                  inches_are(row->size[1], sizes[seen][2], sizes[seen][3]));
            const int64_t ratio = seen == 0 ? 2 : seen == 1 ? 4 : 2;
            CHECK(n->world.a == ratio * LITRYN_AFFINE_ONE &&
                  n->world.d == ratio * LITRYN_AFFINE_ONE && !n->world.b && !n->world.c);
            ++seen;
        }
        CHECK(seen == 3);
        /* An artwork using a sized use is as large as that use draws it. */
        for (size_t i = 0; i < d.view.owner_count; ++i)
        {
            if (!strcmp(d.view.owners[i].id, "pair"))
            {
                CHECK(d.view.owners[i].sized && inches_are(d.view.owners[i].natural[0], 7, 2) &&
                      inches_are(d.view.owners[i].natural[1], 1, 1));
            }
        }
        doc_close(&d);
    }
    {
        /* In text and as a figure's picture: drawn as its own instance, its natural size the
         * scaled one. */
        doc d;
        CHECK(ready_doc(&d, DOT "\\paginate{A \\dot(height:0.25in) mark.\n\n"
                                "\\figure{\\dot(width:3in) \\caption{Scaled.}}}\n"));
        bool small = false, large = false;
        for (size_t i = 0; i < d.view.owner_count; ++i)
        {
            const litryn_publishing_owner *o = &d.view.owners[i];
            if (o->used)
            {
                small |=
                    o->sized && inches_are(o->natural[0], 1, 2) && inches_are(o->natural[1], 1, 4);
                large |=
                    o->sized && inches_are(o->natural[0], 3, 1) && inches_are(o->natural[1], 3, 2);
            }
        }
        CHECK(small && large);
        doc_close(&d);
    }
    const litryn_publishing_hint scale = LITRYN_PUBLISHING_HINT_PICTURE_SCALE;
    CHECK(refused_at(DOT PAGE "{\\dot(x:1in,width:1in,y:0in,height:1in)}\n", no, scale,
                     "height:1in"));
    CHECK(refused_at(DOT PAGE "{\\dot(height:1in,x:1in,width:3in)}\n", no, scale, "width:3in"));
    CHECK(refused_at(DOT "\\paginate{A \\dot(height:1in, width:2in).}\n", no, scale, "width:2in"));
    CHECK(refused_at(DOT "\\paginate{\\figure{\\dot(width:2in,height:1in)}}\n", no, scale,
                     "height:1in"));
    CHECK(refused_at(DOT "\\artwork(two){\\dot(width:2in,height:1in)}\n" PAGE "{\\two}\n", no,
                     scale, "height:1in"));
    CHECK(graph_refuses(DOT PAGE "{\\dot(width:0in)}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_VALUE_KIND, "0in"));
    CHECK(graph_refuses(DOT PAGE "{\\dot(height:1em)}\n", LITRYN_PUBLISHING_GEOMETRY,
                        LITRYN_PUBLISHING_HINT_VALUE_CONTEXT, "1em"));
    CHECK(graph_refuses(DOT "\\page(p,width:8in,height:9in,decorations:[\\dot(width:4in)]){}\n", no,
                        LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION, "4in"));
    CHECK(graph_refuses("\\artwork(e,inputs:(width:1in)){" RECT "}\n", no,
                        LITRYN_PUBLISHING_HINT_INPUT_FORM, "width"));
    CHECK(refused_at("\\artwork(l){\\line(x:0in,y:1in,to:(x:-1in,y:0in))}\n" PAGE
                     "{\\l(width:1in)}\n",
                     no, LITRYN_PUBLISHING_HINT_PICTURE_SIZE, "1in)}"));
    CHECK(refused_at("\\artwork(l){\\line(x:0in,y:1in,to:(x:-1in,y:0in))}\n"
                     "\\paginate{A \\l(height:1in).}\n",
                     no, LITRYN_PUBLISHING_HINT_PICTURE_SIZE, "1in)."));
#undef DOT
    puts("PASS placed pictures size alike: a use's one length scales its artwork in proportion "
         "on a page, in an artwork, in text and in a figure; both, a decoration's and an input's "
         "refused where written");
    return true;
}

/* An option's default, written, is accepted and lowers as leaving it out: `arrange: none`, a
 * document's `binding: none` and `path-start: 0in`. A tab stop without its `at` is a problem
 * (3078) located at that item, never no stop; `[]` is no stops. */
#define BODY(content) PAGE "{" content "}\n"

static bool written_defaults(void)
{
    const litryn_publishing_outcome no = LITRYN_PUBLISHING_UNSUPPORTED;
    doc d;
    CHECK(ready_doc(&d, BODY("\\group(arrange:none){" RECT "}")));
    doc_close(&d);
    /* Unarranged as when left out: a gap or a count still needs an arrangement. */
    CHECK(refused_at(BODY("\\group(arrange:none,gap:1in){" RECT "}"), no,
                     LITRYN_PUBLISHING_HINT_GROUP_ARRANGE, "1in){"));
    CHECK(refused_at(BODY("\\group(arrange:none,columns:2){" RECT "}"), no,
                     LITRYN_PUBLISHING_HINT_GROUP_ARRANGE, "2){"));
    CHECK(ready_doc(&d, "\\document(binding:none)\n" BODY("")));
    doc_close(&d);
    /* Unbound as when left out: its pages have no side to break to. */
    CHECK(refused_at("\\document(binding:none)\n\\style(s,break-before:left)\n" BODY(""), no,
                     LITRYN_PUBLISHING_HINT_SIDE_BREAK, "left)"));

#define ALONG(options) \
    PAGE "{\\frame(f,x:0in,y:0in,along:\\path{\\move(x:0in,y:0in) \\to(x:3in,y:0in)}" options \
         "){x}}\n"
    doc omitted;
    CHECK(ready_doc(&omitted, ALONG("")));
    CHECK(ready_doc(&d, ALONG(",path-start:0in")));
    const litryn_publishing_frame *left =
                                      litryn_publishing_frame_at(omitted.view.order, 0).definition,
                                  *zero = litryn_publishing_frame_at(d.view.order, 0).definition;
    CHECK(zero->along_start == 0 && zero->along_start == left->along_start &&
          zero->along_end == left->along_end && zero->along_length == left->along_length);
    doc_close(&d);
    doc_close(&omitted);
    /* An end at zero leaves the text no length. */
    CHECK(refused_at(ALONG(",path-end:0in"), no, LITRYN_PUBLISHING_HINT_FRAME_ALONG, "0in){x}"));
#undef ALONG

    /* A stop without at is 3416 at its item, which alone is left out (tab_stop_values); `[]`
     * writes no stops. */
    CHECK(ready_doc(&d, "\\style(s,tab-stops:[])\n" PAGE "{}\n"));
    doc_close(&d);
    puts("PASS written defaults: arrange: none, binding: none and path-start: 0in lower as left "
         "out; [] writes no stops");
    return true;
}

#undef BODY

int main(void)
{
    return admission_hints() && text_wrapper_alone() && non_printing_graph() && admission_graph() &&
                   matrices() && placement_from_source() && translate_actions() &&
                   gesture_lengths() && ungroup_actions() && reparent_actions() &&
                   object_style_actions() && image_alt_actions() && frame_wrap_actions() &&
                   set_actions() && materialize_actions() && rename_actions() &&
                   leaf_set_actions() && object_transform_actions() && unnamed_actions() &&
                   wide_indent_actions() && grouped_lines_move() && inline_mask_admission() &&
                   reflection_and_matrix() && reparent_keeps_appearance() && fit_admission() &&
                   fit_matrices() && arrange_places() && arrange_actions() && clip_outline() &&
                   fit_matches_picture_fit() && fit_actions() && image_tool_actions() &&
                   fit_reparent_keeps_appearance() && path_graph() && tied_lines() &&
                   labels_on_lines() && tied_line_plans() && outline_graph() && line_values() &&
                   part_rows() && corner_values() && edge_values() && first_value_left_out() &&
                   style_box_values() && tab_stop_values() && drop_cap_values() &&
                   indent_values() && first_line_values() && shade_graph() &&
                   artwork_paint_inputs() && placed_pictures() && written_defaults()
               ? 0
               : 1;
}
