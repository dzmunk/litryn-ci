#include "pdf.h"
#include "pdf_fixtures.h"
#include "test.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The placed-page reader (pdf.h): the fixtures of tests/pdf (classic and compressed
 * cross-references, an incremental update, rotation, every box, several content streams), then
 * every refusal on documents built here, the memory bound, every allocation failure, and seeded
 * random corruptions, none of which may read outside its bytes (sanitizer builds) or leak. */

#define MEMORY ((size_t)32 << 20)

static const pdf_fixture *fixture(const char *name)
{
    for (size_t i = 0; i < sizeof(pdf_fixtures) / sizeof(pdf_fixtures[0]); ++i)
    {
        if (!strcmp(pdf_fixtures[i].name, name))
        {
            return &pdf_fixtures[i];
        }
    }
    CHECK(false);
    return NULL;
}

/* Reads with and without a package, which agree; a package is checked for the shape a writer
 * reads and released. Nothing stays allocated. */
static litryn_pdf_refusal outcome(const unsigned char *bytes, size_t count, size_t page,
                                  litryn_pdf_box box, size_t memory)
{
    litryn_pdf_refusal first = LITRYN_PDF_ADMITTED;
    for (unsigned package = 0; package < 2; ++package)
    {
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        litryn_pdf_page p;
        litryn_pdf_refusal why = LITRYN_PDF_ADMITTED;
        const litryn_result r =
            litryn_pdf_page_read(a, bytes, count, page, box, memory, package, &p, &why);
        if (r == LITRYN_OK)
        {
            CHECK(why == LITRYN_PDF_ADMITTED && p.peak_bytes <= memory);
            CHECK(p.page == page && p.pages >= page && p.size[0] > 0 && p.size[1] > 0);
            CHECK(!p.content_length || p.content);
            CHECK(package || (!p.text && !p.objects && !p.patches));
            const litryn_pdf_part parts[4] = {p.resources, p.group, p.filter, p.parms};
            size_t covered = 0;
            for (size_t k = 0; k < p.object_count; ++k)
            {
                const litryn_pdf_object *o = &p.objects[k];
                CHECK(o->head.start == covered && o->head.length);
                CHECK(!o->stream ||
                      (o->data >= bytes && o->data + o->data_length <= bytes + count));
                covered += o->head.length;
            }
            for (size_t k = 0; package && k < 4; ++k)
            {
                CHECK(parts[k].start == covered);
                covered += parts[k].length;
            }
            CHECK(covered == p.text_length);
            for (size_t k = 0; k < p.patch_count; ++k)
            {
                const litryn_pdf_patch *x = &p.patches[k];
                CHECK(x->at + x->length <= p.text_length && p.text[x->at + x->length - 1] == 'R');
                CHECK(x->object == SIZE_MAX || x->object < p.object_count);
            }
            litryn_pdf_page_release(a, &p);
        }
        else
        {
            CHECK(why != LITRYN_PDF_ADMITTED);
            CHECK(r ==
                  (why == LITRYN_PDF_BOUND ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT));
            CHECK(!p.text && !p.objects && !p.patches && !p.owned_content);
        }
        CHECK(!state.live_count && !state.metadata_error);
        if (package)
        {
            /* A package holds more, so only the bound may differ. */
            CHECK(why == first || (first == LITRYN_PDF_ADMITTED && why == LITRYN_PDF_BOUND));
        }
        first = package ? first : why;
        if (package && why != first)
        {
            return why;
        }
    }
    return first;
}

static litryn_pdf_refusal read_fixture(const char *name, size_t page, litryn_pdf_box box)
{
    const pdf_fixture *f = fixture(name);
    return outcome(f->bytes, f->size, page, box, MEMORY);
}

/* A package kept for checking: read with the test allocator, released by `done`. */
typedef struct held
{
    test_allocator_state state;
    litryn_allocator a;
    litryn_pdf_page p;
} held;

static void open_held(held *h, const unsigned char *bytes, size_t count, size_t page,
                      litryn_pdf_box box)
{
    *h = (held){0};
    h->a = test_allocator_make(&h->state);
    litryn_pdf_refusal why;
    CHECK(litryn_pdf_page_read(h->a, bytes, count, page, box, MEMORY, true, &h->p, &why) ==
          LITRYN_OK);
}

static void done(held *h)
{
    litryn_pdf_page_release(h->a, &h->p);
    CHECK(!h->state.live_count && !h->state.metadata_error);
}

/* The first `text` in bytes at or after `from`, or NULL: bytes hold binary streams. */
static unsigned char *locate(unsigned char *bytes, size_t count, size_t from, const char *text)
{
    const size_t n = strlen(text);
    for (size_t k = from; k + n <= count; ++k)
    {
        if (!memcmp(bytes + k, text, n))
        {
            return bytes + k;
        }
    }
    return NULL;
}

static bool contains(const unsigned char *bytes, size_t count, const char *text)
{
    return locate((unsigned char *)(uintptr_t)bytes, count, 0, text) != NULL;
}

static bool part_is(const litryn_pdf_page *p, litryn_pdf_part part, const char *text)
{
    return part.length == strlen(text) && !memcmp(p->text + part.start, text, part.length);
}

#define PT(n) ((int64_t)(n) * LITRYN_PDF_UNIT)

static void fixtures(void)
{
    held h;
    /* Classic: 200 by 100, one Flate content stream copied as it is, the font, its six glyph
     * procedures and the picture reached from a direct resource dictionary. */
    const pdf_fixture *f = fixture("classic.pdf");
    open_held(&h, f->bytes, f->size, 1, LITRYN_PDF_CROP);
    CHECK(h.p.pages == 1 && h.p.rotate == 0 && h.p.version == 14);
    CHECK(h.p.box[0] == 0 && h.p.box[1] == 0 && h.p.box[2] == PT(200) && h.p.box[3] == PT(100));
    CHECK(h.p.size[0] == PT(200) && h.p.size[1] == PT(100));
    CHECK(part_is(&h.p, h.p.filter, "/FlateDecode") && !h.p.parms.length && !h.p.group.length);
    CHECK(h.p.content > f->bytes && h.p.content + h.p.content_length < f->bytes + f->size);
    CHECK(h.p.content[0] == 0x78 && h.p.object_count == 8);
    CHECK(h.p.text[h.p.resources.start] == '<' && h.p.resources.patch_count == 2);
    size_t streams = 0;
    for (size_t k = 0; k < h.p.object_count; ++k)
    {
        streams += h.p.objects[k].stream;
    }
    CHECK(streams == 7); /* Six glyphs and the picture; the font is a dictionary. */
    done(&h);
    /* Rotated a quarter by the page tree: 100 by 200 as shown. */
    f = fixture("rotated.pdf");
    open_held(&h, f->bytes, f->size, 1, LITRYN_PDF_CROP);
    CHECK(h.p.rotate == 90 && h.p.size[0] == PT(100) && h.p.size[1] == PT(200));
    done(&h);
    /* Every box of the cropped page, normalized and within the media box. */
    static const int64_t boxes[5][4] = {{40, 30, 250, 160},
                                        {70, 50, 230, 140},
                                        {60, 40, 240, 150},
                                        {30, 20, 260, 170},
                                        {0, 0, 300, 200}};
    f = fixture("cropped.pdf");
    for (unsigned b = 0; b < 5; ++b)
    {
        open_held(&h, f->bytes, f->size, 1, (litryn_pdf_box)b);
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK(h.p.box[k] == PT(boxes[b][k]));
        }
        CHECK(h.p.size[0] == PT(boxes[b][2] - boxes[b][0]));
        done(&h);
    }
    /* Object streams and an xref stream with the PNG Up predictor; page 2 has an indirect
     * length; page 3 is past the document. */
    f = fixture("object-streams.pdf");
    open_held(&h, f->bytes, f->size, 1, LITRYN_PDF_CROP);
    CHECK(h.p.pages == 2 && h.p.size[0] == PT(200) && h.p.version == 15);
    done(&h);
    open_held(&h, f->bytes, f->size, 2, LITRYN_PDF_MEDIA);
    CHECK(h.p.size[0] == PT(150) && h.p.size[1] == PT(250) && h.p.object_count == 8);
    done(&h);
    CHECK(read_fixture("object-streams.pdf", 3, LITRYN_PDF_CROP) == LITRYN_PDF_PAGE);
    /* Two content streams sharing graphics state: decoded and joined, with no filter. */
    f = fixture("contents-array.pdf");
    open_held(&h, f->bytes, f->size, 1, LITRYN_PDF_CROP);
    CHECK(!h.p.filter.length && contains(h.p.content, h.p.content_length, "% split\n"));
    CHECK(contains(h.p.content, h.p.content_length, "q 0.2 0.6 0.3 rg\n\n150 70 30 20 re f Q\n\n"));
    CHECK(h.p.content[h.p.content_length - 1] == '\n');
    done(&h);
    /* The update's contents, not the original's. */
    f = fixture("incremental.pdf");
    open_held(&h, f->bytes, f->size, 1, LITRYN_PDF_CROP);
    unsigned char inflated[4096];
    size_t n = 0;
    CHECK(litryn_pdf_inflate(h.p.content, h.p.content_length, inflated, sizeof(inflated), &n) ==
          LITRYN_OK);
    CHECK(contains(inflated, n, "% updated") && !contains(inflated, n, "% original"));
    done(&h);
}

/* ---- Documents built here ------------------------------------------------------------------- */

typedef struct built
{
    unsigned char bytes[16384];
    size_t size;
} built;

static void put(built *b, const char *text)
{
    const size_t n = strlen(text);
    CHECK(b->size + n <= sizeof(b->bytes));
    memcpy(b->bytes + b->size, text, n);
    b->size += n;
}

/* A file of `count` objects (object k + 1 is objects[k]; NULL leaves it free), a classic table,
 * and a trailer with `trailer` added. */
static built document(const char *header, const char *const *objects, size_t count,
                      const char *trailer)
{
    static built b;
    b.size = 0;
    put(&b, header);
    size_t offsets[64] = {0};
    CHECK(count < 64);
    for (size_t k = 0; k < count; ++k)
    {
        if (!objects[k])
        {
            continue;
        }
        offsets[k + 1] = b.size;
        char line[32];
        snprintf(line, sizeof(line), "%zu 0 obj\n", k + 1);
        put(&b, line);
        put(&b, objects[k]);
        put(&b, "\nendobj\n");
    }
    const size_t xref = b.size;
    char line[96];
    snprintf(line, sizeof(line), "xref\n0 %zu\n0000000000 65535 f \n", count + 1);
    put(&b, line);
    for (size_t k = 1; k <= count; ++k)
    {
        snprintf(line, sizeof(line), "%010zu 00000 %c \n", offsets[k], offsets[k] ? 'n' : 'f');
        put(&b, line);
    }
    snprintf(line, sizeof(line), "trailer\n<< /Size %zu /Root 1 0 R ", count + 1);
    put(&b, line);
    put(&b, trailer);
    snprintf(line, sizeof(line), " >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    put(&b, line);
    return b;
}

/* One page 100 by 50 with `page` added to its dictionary and `resources` as its resources,
 * then `extra` objects from 6. */
static litryn_pdf_refusal page_with(const char *page, const char *resources,
                                    const char *const *extra, size_t extras, size_t memory)
{
    static char page_text[1024];
    snprintf(page_text, sizeof(page_text),
             "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 50] /Contents 4 0 R "
             "/Resources 5 0 R %s >>",
             page);
    const char *objects[32] = {"<< /Type /Catalog /Pages 2 0 R >>",
                               "<< /Type /Pages /Kids [3 0 R] /Count 1 >>", page_text,
                               "<< /Length 15 >>\nstream\n0 0 m 10 10 l S\nendstream", resources};
    CHECK(extras + 5 <= 32);
    for (size_t k = 0; k < extras; ++k)
    {
        objects[5 + k] = extra[k];
    }
    const built b = document("%PDF-1.4\n", objects, 5 + extras, "");
    return outcome(b.bytes, b.size, 1, LITRYN_PDF_CROP, memory);
}

static litryn_pdf_refusal page_alone(const char *page, const char *resources)
{
    return page_with(page, resources, NULL, 0, MEMORY);
}

static void refusals(void)
{
    /* The baseline document reads, and its variants refuse exactly. */
    CHECK(page_alone("", "<< >>") == LITRYN_PDF_ADMITTED);
    CHECK(page_alone("/Annots []", "<< >>") == LITRYN_PDF_ADMITTED);
    CHECK(page_alone("/Annots [6 0 R]", "<< >>") == LITRYN_PDF_ANNOTATIONS);
    CHECK(page_alone("/UserUnit 1.0", "<< >>") == LITRYN_PDF_ADMITTED);
    CHECK(page_alone("/UserUnit 2", "<< >>") == LITRYN_PDF_UNSUPPORTED);
    CHECK(page_alone("/Rotate -90", "<< >>") == LITRYN_PDF_ADMITTED);
    CHECK(page_alone("/Rotate 450", "<< >>") == LITRYN_PDF_ADMITTED);
    CHECK(page_alone("/Rotate 45", "<< >>") == LITRYN_PDF_UNSUPPORTED);
    CHECK(page_alone("/CropBox [0 0 100.0000000000 50]", "<< >>") == LITRYN_PDF_ADMITTED);
    CHECK(page_alone("/CropBox [0 0 99.9999999999 50]", "<< >>") == LITRYN_PDF_UNSUPPORTED);
    CHECK(page_alone("/CropBox [200 0 300 50]", "<< >>") == LITRYN_PDF_MALFORMED);
    CHECK(page_alone("/CropBox [0 0 100]", "<< >>") == LITRYN_PDF_MALFORMED);
    /* Optional content: an XObject marked /OC, a property list naming an OCG or an OCMD. */
    static const char *const oc[] = {"<< /Type /OCG /Name (Layer) >>"};
    CHECK(page_with("", "<< /Properties << /L 6 0 R >> >>", oc, 1, MEMORY) ==
          LITRYN_PDF_OPTIONAL_CONTENT);
    CHECK(page_alone("", "<< /Properties << /M << /Type /OCMD >> >> >>") ==
          LITRYN_PDF_OPTIONAL_CONTENT);
    static const char *const form[] = {
        "<< /Type /XObject /Subtype /Form /BBox [0 0 1 1] /OC 7 0 R /Length 0 >>\nstream\n"
        "\nendstream",
        "<< /Type /OCG /Name (Layer) >>"};
    CHECK(page_with("", "<< /XObject << /X 6 0 R >> >>", form, 2, MEMORY) ==
          LITRYN_PDF_OPTIONAL_CONTENT);
    /* Fonts: a standard font with no program refuses; a TrueType with FontFile2, a Type 3 and
     * a Type 0 whose descendant embeds read. */
    CHECK(page_alone("", "<< /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> "
                         ">> >>") == LITRYN_PDF_FONT);
    static const char *const truetype[] = {
        "<< /Type /Font /Subtype /TrueType /BaseFont /House /FontDescriptor 7 0 R >>",
        "<< /Type /FontDescriptor /FontName /House /FontFile2 8 0 R >>",
        "<< /Length 4 >>\nstream\nabcd\nendstream"};
    CHECK(page_with("", "<< /Font << /F 6 0 R >> >>", truetype, 3, MEMORY) == LITRYN_PDF_ADMITTED);
    static const char *const bare[] = {
        "<< /Type /Font /Subtype /TrueType /BaseFont /House /FontDescriptor 7 0 R >>",
        "<< /Type /FontDescriptor /FontName /House >>"};
    CHECK(page_with("", "<< /Font << /F 6 0 R >> >>", bare, 2, MEMORY) == LITRYN_PDF_FONT);
    static const char *const composite[] = {
        "<< /Type /Font /Subtype /Type0 /BaseFont /C /DescendantFonts [7 0 R] >>",
        "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /C /FontDescriptor 8 0 R >>",
        "<< /Type /FontDescriptor /FontName /C >>"};
    CHECK(page_with("", "<< /Font << /F 6 0 R >> >>", composite, 3, MEMORY) == LITRYN_PDF_FONT);
    CHECK(page_alone("", "<< /Font << /F << /Type /Font /Subtype /Type3 /CharProcs << >> >> >> "
                         ">>") == LITRYN_PDF_ADMITTED);
    /* Resources reaching the page tree, an external stream, a stream's /F. */
    CHECK(page_alone("", "<< /X << /P 3 0 R >> >>") == LITRYN_PDF_UNSUPPORTED);
    static const char *const external[] = {"<< /Length 0 /F (other.bin) >>\nstream\n\nendstream"};
    CHECK(page_with("", "<< /XObject << /X 6 0 R >> >>", external, 1, MEMORY) ==
          LITRYN_PDF_UNSUPPORTED);
    /* A reference to a free object, or to another generation, is null and written so. */
    CHECK(page_alone("", "<< /X 40 0 R /Y 5 3 R >>") == LITRYN_PDF_ADMITTED);
    /* Nesting past the bound. */
    char deep[256] = "<< /A ";
    for (size_t k = 0; k < 40; ++k)
    {
        strcat(deep, "[");
    }
    for (size_t k = 0; k < 40; ++k)
    {
        strcat(deep, "]");
    }
    strcat(deep, " >>");
    CHECK(page_alone("", deep) == LITRYN_PDF_BOUND);
    /* Syntax: a dictionary key that is no name, an unterminated string, a lone `)`. */
    CHECK(page_alone("", "<< 5 6 >>") == LITRYN_PDF_MALFORMED);
    CHECK(page_alone("/X (open", "<< >>") == LITRYN_PDF_MALFORMED);
    CHECK(page_alone("/X )", "<< >>") == LITRYN_PDF_MALFORMED);
    /* The page tree: a cycle, a lying /Count, a kid that is no page, no media box. */
    {
        const char *objects[] = {"<< /Type /Catalog /Pages 2 0 R >>",
                                 "<< /Type /Pages /Kids [3 0 R 2 0 R] /Count 2 >>",
                                 "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 10 10] >>"};
        const built b = document("%PDF-1.4\n", objects, 3, "");
        CHECK(outcome(b.bytes, b.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
        objects[1] = "<< /Type /Pages /Kids [3 0 R] /Count 2 >>";
        const built c = document("%PDF-1.4\n", objects, 3, "");
        CHECK(outcome(c.bytes, c.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
        objects[1] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
        objects[2] = "<< /Type /Page /Parent 2 0 R >>";
        const built d = document("%PDF-1.4\n", objects, 3, "");
        CHECK(outcome(d.bytes, d.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
        objects[2] = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 10 10] >>";
        const built e = document("%PDF-1.4\n", objects, 3, "");
        CHECK(outcome(e.bytes, e.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_ADMITTED);
        CHECK(outcome(e.bytes, e.size, 2, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_PAGE);
        /* Encryption, a version after 1.7 in the header or the catalog. */
        const built f = document("%PDF-1.4\n", objects, 3, "/Encrypt << /Filter /Standard >>");
        CHECK(outcome(f.bytes, f.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_ENCRYPTED);
        const built g = document("%PDF-2.0\n", objects, 3, "");
        CHECK(outcome(g.bytes, g.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_UNSUPPORTED);
        objects[0] = "<< /Type /Catalog /Pages 2 0 R /Version /2.0 >>";
        const built v = document("%PDF-1.4\n", objects, 3, "");
        CHECK(outcome(v.bytes, v.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_UNSUPPORTED);
        objects[0] = "<< /Type /Catalog /Pages 2 0 R /Version /1.7 >>";
        const built w = document("%PDF-1.4\n", objects, 3, "");
        CHECK(outcome(w.bytes, w.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_ADMITTED);
        /* A /Prev to itself, or past the file. */
        char prev[64];
        objects[0] = "<< /Type /Catalog /Pages 2 0 R >>";
        built self = document("%PDF-1.4\n", objects, 3, "/Prev 999999");
        CHECK(outcome(self.bytes, self.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
        /* The table's own offset as its /Prev: a loop. */
        built copy = e;
        const unsigned char *at = locate(copy.bytes, copy.size, 0, "xref\n0 ");
        CHECK(at);
        snprintf(prev, sizeof(prev), "/Prev %zu", (size_t)(at - copy.bytes));
        self = document("%PDF-1.4\n", objects, 3, prev);
        CHECK(outcome(self.bytes, self.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
    }
}

/* Damage to a fixture's cross-reference: no repair is attempted. */
static void damaged(void)
{
    const pdf_fixture *f = fixture("classic.pdf");
    static unsigned char b[8192];
    CHECK(f->size <= sizeof(b));
    /* An offset one byte off. */
    memcpy(b, f->bytes, f->size);
    const unsigned char *row = locate(b, f->size, 0, "xref\n0 ");
    CHECK(row);
    const size_t first = (size_t)(row - b) + strlen("xref\n0 12\n") + 20;
    CHECK(b[first + 9] >= '0' && b[first + 9] <= '8');
    ++b[first + 9];
    CHECK(outcome(b, f->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
    /* No startxref; startxref at nothing; an entry of 19 bytes. */
    memcpy(b, f->bytes, f->size);
    unsigned char *s = locate(b, f->size, 0, "startxref");
    memcpy(s, "startxreF", 9);
    CHECK(outcome(b, f->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
    memcpy(b, f->bytes, f->size);
    s = locate(b, f->size, 0, "startxref") + 10;
    s[0] = s[0] == '1' ? '2' : '1';
    CHECK(outcome(b, f->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
    memcpy(b, f->bytes, f->size);
    b[first + 18] = '\n';
    CHECK(outcome(b, f->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
    /* Truncated anywhere before its last line ends: refused, never read past. */
    for (size_t cut = 0; cut + 1 < f->size; ++cut)
    {
        test_allocator_state memory = {0};
        const litryn_allocator a = test_allocator_make(&memory);
        unsigned char *bytes = NULL;
        CHECK(litryn_allocate(a, cut ? cut : 1, 1, (void **)&bytes) == LITRYN_OK);
        memcpy(bytes, f->bytes, cut);
        CHECK(outcome(bytes, cut, 1, LITRYN_PDF_CROP, MEMORY) != LITRYN_PDF_ADMITTED);
        litryn_deallocate(a, bytes, cut ? cut : 1, 1);
    }
    /* A filter other than Flate on the object stream, or on one of several content streams;
     * a predictor other than PNG's on the xref stream. */
    const pdf_fixture *o = fixture("object-streams.pdf");
    memcpy(b, o->bytes, o->size);
    s = locate(b, o->size, 0, "/ObjStm");
    CHECK(s);
    s = locate(b, o->size, (size_t)(s - b), "/FlateDecode");
    memcpy(s, "/LZWDecode  ", 12);
    CHECK(outcome(b, o->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_FILTER);
    memcpy(b, o->bytes, o->size);
    s = locate(b, o->size, 0, "/Predictor 12");
    memcpy(s, "/Predictor 02", 13);
    CHECK(outcome(b, o->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_FILTER);
    const pdf_fixture *c = fixture("contents-array.pdf");
    memcpy(b, c->bytes, c->size);
    s = locate(b, c->size, 0, "4 0 obj");
    s = locate(b, c->size, (size_t)(s - b), "/FlateDecode");
    memcpy(s, "/LZWDecode  ", 12);
    CHECK(outcome(b, c->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_FILTER);
    /* A filter on one content stream is the form's own, whatever it is. */
    memcpy(b, f->bytes, f->size);
    s = locate(b, f->size, 0, "4 0 obj");
    s = locate(b, f->size, (size_t)(s - b), "/FlateDecode");
    memcpy(s, "/LZWDecode  ", 12);
    CHECK(outcome(b, f->size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_ADMITTED);
}

/* A hybrid file: its table lists the page object free, its /XRefStm (unfiltered) places it in an
 * object stream (unfiltered too). */
static void hybrid(void)
{
    static built b;
    b.size = 0;
    put(&b, "%PDF-1.5\n");
    size_t offsets[8] = {0};
    const char *const direct[] = {"<< /Type /Catalog /Pages 2 0 R >>",
                                  "<< /Type /Pages /Kids [3 0 R] /Count 1 >>"};
    for (size_t k = 0; k < 2; ++k)
    {
        offsets[k + 1] = b.size;
        char line[32];
        snprintf(line, sizeof(line), "%zu 0 obj\n", k + 1);
        put(&b, line);
        put(&b, direct[k]);
        put(&b, "\nendobj\n");
    }
    const char *page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 30 20] >>";
    char body[256];
    snprintf(body, sizeof(body), "3 0 %s", page);
    char line[256];
    offsets[4] = b.size;
    snprintf(line, sizeof(line), "4 0 obj\n<< /Type /ObjStm /N 1 /First 4 /Length %zu >>\nstream\n",
             strlen(body));
    put(&b, line);
    put(&b, body);
    put(&b, "\nendstream\nendobj\n");
    /* The xref stream: W [1 2 1], entries for 3 (in 4 at 0) and 5 (itself). */
    const size_t stm = b.size;
    unsigned char rows[8] = {2, 0, 4, 0, 1, 0, 0, 0};
    rows[5] = (unsigned char)(stm >> 8);
    rows[6] = (unsigned char)stm;
    snprintf(line, sizeof(line),
             "5 0 obj\n<< /Type /XRef /Size 6 /W [1 2 1] /Index [3 1 5 1] /Length 8 >>\nstream\n");
    put(&b, line);
    CHECK(b.size + 8 < sizeof(b.bytes));
    memcpy(b.bytes + b.size, rows, 8);
    b.size += 8;
    put(&b, "\nendstream\nendobj\n");
    const size_t xref = b.size;
    put(&b, "xref\n0 6\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 5; ++k)
    {
        snprintf(line, sizeof(line), "%010zu 00000 %c \n", offsets[k], offsets[k] ? 'n' : 'f');
        put(&b, line);
    }
    snprintf(line, sizeof(line),
             "trailer\n<< /Size 6 /Root 1 0 R /XRefStm %zu >>\nstartxref\n%zu\n%%%%EOF\n", stm,
             xref);
    put(&b, line);
    held h;
    open_held(&h, b.bytes, b.size, 1, LITRYN_PDF_CROP);
    CHECK(h.p.size[0] == PT(30) && h.p.size[1] == PT(20) && !h.p.content_length);
    done(&h);
    /* Without its /XRefStm the page is free: the tree names nothing. */
    unsigned char *x = locate(b.bytes, b.size, 0, "/XRefStm");
    memcpy(x, "/XRefStX", 8);
    CHECK(outcome(b.bytes, b.size, 1, LITRYN_PDF_CROP, MEMORY) == LITRYN_PDF_MALFORMED);
}

static void inflater(void)
{
    /* A stored block, "abc"; then the same with a wrong check, cut short, too small an output,
     * a preset dictionary, a block type 3. */
    const unsigned char good[] = {0x78, 0x01, 0x01, 0x03, 0x00, 0xfc, 0xff,
                                  'a',  'b',  'c',  0x02, 0x4d, 0x01, 0x27};
    unsigned char out[8];
    size_t n = 0;
    CHECK(litryn_pdf_inflate(good, sizeof(good), out, sizeof(out), &n) == LITRYN_OK && n == 3 &&
          !memcmp(out, "abc", 3));
    unsigned char bad[sizeof(good)];
    memcpy(bad, good, sizeof(good));
    bad[13] ^= 1;
    CHECK(litryn_pdf_inflate(bad, sizeof(bad), out, sizeof(out), &n) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    for (size_t cut = 0; cut < sizeof(good); ++cut)
    {
        CHECK(litryn_pdf_inflate(good, cut, out, sizeof(out), &n) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_pdf_inflate(good, sizeof(good), out, 2, &n) == LITRYN_ERROR_LIMIT);
    memcpy(bad, good, sizeof(good));
    bad[1] = 0x20; /* FDICT, with a header check that still holds. */
    CHECK((0x78 * 256 + bad[1]) % 31 == 0);
    CHECK(litryn_pdf_inflate(bad, sizeof(bad), out, sizeof(out), &n) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    memcpy(bad, good, sizeof(good));
    bad[2] = 0x07; /* Final, type 3. */
    CHECK(litryn_pdf_inflate(bad, sizeof(bad), out, sizeof(out), &n) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    /* A fixed block whose first code is a match: a distance before the output's start. */
    const unsigned char far[] = {0x78, 0x01, 0x03, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
    CHECK(litryn_pdf_inflate(far, sizeof(far), out, sizeof(out), &n) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
}

/* The memory bound: a read holding exactly its peak succeeds, one byte less refuses. */
static void memory(void)
{
    for (size_t i = 0; i < sizeof(pdf_fixtures) / sizeof(pdf_fixtures[0]); ++i)
    {
        const pdf_fixture *f = &pdf_fixtures[i];
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        litryn_pdf_page p;
        litryn_pdf_refusal why;
        CHECK(litryn_pdf_page_read(a, f->bytes, f->size, 1, LITRYN_PDF_CROP, MEMORY, true, &p,
                                   &why) == LITRYN_OK);
        const size_t peak = p.peak_bytes;
        litryn_pdf_page_release(a, &p);
        CHECK(outcome(f->bytes, f->size, 1, LITRYN_PDF_CROP, peak) == LITRYN_PDF_ADMITTED);
        CHECK(outcome(f->bytes, f->size, 1, LITRYN_PDF_CROP, peak - 1) == LITRYN_PDF_BOUND);
        /* Every allocation failing in turn, with and without a package. */
        for (unsigned package = 0; package < 2; ++package)
        {
            for (size_t fail = 1;; ++fail)
            {
                test_allocator_state failing = {.fail_on_attempt = fail};
                const litryn_allocator b = test_allocator_make(&failing);
                const litryn_result r = litryn_pdf_page_read(
                    b, f->bytes, f->size, 1, LITRYN_PDF_CROP, MEMORY, package, &p, &why);
                if (r == LITRYN_OK)
                {
                    litryn_pdf_page_release(b, &p);
                    CHECK(!failing.live_count);
                    break;
                }
                CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !failing.live_count &&
                      !failing.metadata_error);
            }
        }
        /* PDF/X-4's scan: every allocation failing in turn, nothing left allocated. */
        for (size_t fail = 1;; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            const litryn_allocator b = test_allocator_make(&failing);
            unsigned flags = 0;
            const litryn_result r = litryn_pdf_page_pdfx(b, f->bytes, f->size, 1, LITRYN_PDF_CROP,
                                                         MEMORY, &flags, &why);
            CHECK(!failing.live_count && !failing.metadata_error);
            if (r != LITRYN_ERROR_OUT_OF_MEMORY)
            {
                CHECK(r == LITRYN_OK);
                break;
            }
        }
    }
}

/* PDF/X-4's flags for a page painting `content` with `resources` (object 5) and `extra` objects
 * from 6, read with every allocation failing in turn first, nothing left allocated. */
static unsigned x_flags(const char *content, const char *resources, const char *const *extra,
                        size_t extras)
{
    static char stream[512];
    snprintf(stream, sizeof(stream), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(content),
             content);
    const char *objects[16] = {
        "<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 50] /Contents 4 0 R "
        "/Resources 5 0 R >>",
        stream, resources};
    CHECK(extras + 5 <= 16);
    for (size_t k = 0; k < extras; ++k)
    {
        objects[5 + k] = extra[k];
    }
    const built b = document("%PDF-1.6\n", objects, 5 + extras, "");
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        const litryn_allocator a = test_allocator_make(&failing);
        unsigned flags = 0;
        litryn_pdf_refusal why;
        const litryn_result r =
            litryn_pdf_page_pdfx(a, b.bytes, b.size, 1, LITRYN_PDF_CROP, MEMORY, &flags, &why);
        CHECK(!failing.live_count && !failing.metadata_error);
        if (r != LITRYN_ERROR_OUT_OF_MEMORY)
        {
            CHECK(r == LITRYN_OK);
            return flags;
        }
    }
}

/* DeviceRGB is characterised where every resource dictionary holds a CIE-based DefaultRGB and no
 * group blends in it; ICC profiles are read for their version (X-4 takes 2 and 4.0 to 4.4, noting
 * 4.3 and 4.4, which are warned of). A profile here is its header's first twelve bytes, the version
 * at 8, as the scan reads no more. */
static void pdfx_scan(void)
{
    static const char painted[] = "1 0 0 rg 0 0 5 5 re f";
    static const char characterised[] = "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> >>";
    const char *v21[] = {
        "<< /N 3 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x02\x10\x01\x01\nendstream"};
    const char *v43[] = {
        "<< /N 3 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x04\x30\x01\x01\nendstream"};
    const char *v42[] = {
        "<< /N 3 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x04\x20\x01\x01\nendstream"};
    const char *v44[] = {
        "<< /N 3 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x04\x40\x01\x01\nendstream"};
    const char *v45[] = {
        "<< /N 3 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x04\x50\x01\x01\nendstream"};
    const char *v5[] = {
        "<< /N 3 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x05\x10\x01\x01\nendstream"};
    const char *cmyk[] = {
        "<< /N 4 /Length 12 >>\nstream\nprof\x01\x01\x01\x01\x02\x10\x01\x01\nendstream"};
    const char *hex[] = {"<< /N 3 /Filter /ASCIIHexDecode /Length 3 >>\nstream\n41>\nendstream"};
    const char *cut[] = {"<< /N 3 /Length 8 >>\nstream\nprofprof\nendstream"};
    CHECK(x_flags(painted, "<< >>", NULL, 0) == LITRYN_PDF_X_RGB);
    CHECK(x_flags("0 0 0 1 k 0 0 5 5 re f", "<< >>", NULL, 0) == 0);
    CHECK(x_flags(painted, characterised, v21, 1) == 0);
    CHECK(x_flags(painted, characterised, v42, 1) == 0);
    CHECK(x_flags(painted, characterised, cmyk, 1) == LITRYN_PDF_X_RGB);
    CHECK(x_flags(painted, characterised, v43, 1) == LITRYN_PDF_X_ICC_43);
    CHECK(x_flags(painted, characterised, v44, 1) == LITRYN_PDF_X_ICC_44);
    CHECK(x_flags(painted, characterised, v45, 1) == LITRYN_PDF_X_FORBIDDEN);
    CHECK(x_flags(painted, characterised, v5, 1) == LITRYN_PDF_X_FORBIDDEN);
    CHECK(x_flags(painted, characterised, hex, 1) == LITRYN_PDF_X_UNREAD);
    CHECK(x_flags(painted, characterised, cut, 1) == LITRYN_PDF_X_UNREAD);
    CHECK(x_flags(painted,
                  "<< /ColorSpace << /DefaultRGB [/CalRGB << /WhitePoint [0.95 1 1.09] >>] "
                  ">> >>",
                  NULL, 0) == 0);
    CHECK(x_flags(painted, "<< /ColorSpace << /DefaultRGB /DeviceRGB >> >>", NULL, 0) ==
          LITRYN_PDF_X_RGB);
    /* An image in RGB, characterised by the page's DefaultRGB; its own profile read too. */
    const char *image[] = {v21[0],
                           "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace "
                           "/DeviceRGB /BitsPerComponent 8 /Length 3 >>\nstream\nabc\nendstream"};
    CHECK(x_flags("/I Do",
                  "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> /XObject << /I 7 0 R "
                  ">> >>",
                  image, 2) == 0);
    CHECK(x_flags("/I Do", "<< /XObject << /I 7 0 R >> >>", image, 2) == LITRYN_PDF_X_RGB);
    const char *tagged[] = {v43[0],
                            "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace "
                            "[/ICCBased 6 0 R] /BitsPerComponent 8 /Length 3 >>\nstream\nabc\n"
                            "endstream"};
    CHECK(x_flags("/I Do", "<< /XObject << /I 7 0 R >> >>", tagged, 2) == LITRYN_PDF_X_ICC_43);
    /* Profiles of 4.3 and 4.4 on one page: both noted, one bit a version. */
    const char *both[] = {v43[0], v44[0],
                          "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace "
                          "[/ICCBased 7 0 R] /BitsPerComponent 8 /Length 3 >>\nstream\nabc\n"
                          "endstream"};
    CHECK(x_flags("1 0 0 rg 0 0 5 5 re f /I Do",
                  "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> /XObject << /I 8 0 R >> >>",
                  both, 3) == (LITRYN_PDF_X_ICC_43 | LITRYN_PDF_X_ICC_44));
    /* A form's own resources need their own DefaultRGB; a group blending in DeviceRGB is device
     * RGB with one. */
    const char *bare_form[] = {v21[0],
                               "<< /Type /XObject /Subtype /Form /BBox [0 0 9 9] /Resources "
                               "<< >> /Length 21 >>\nstream\n1 0 0 rg 0 0 5 5 re f\nendstream"};
    CHECK(x_flags("/F Do",
                  "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> /XObject << /F 7 0 R "
                  ">> >>",
                  bare_form, 2) == LITRYN_PDF_X_RGB);
    const char *own_form[] = {v21[0],
                              "<< /Type /XObject /Subtype /Form /BBox [0 0 9 9] /Resources << "
                              "/ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> >> /Length 21 >>\n"
                              "stream\n1 0 0 rg 0 0 5 5 re f\nendstream"};
    CHECK(x_flags("/F Do",
                  "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> /XObject << /F 7 0 R "
                  ">> >>",
                  own_form, 2) == 0);
    const char *group_form[] = {v21[0],
                                "<< /Type /XObject /Subtype /Form /BBox [0 0 9 9] /Group << /S "
                                "/Transparency /CS /DeviceRGB >> /Resources << /ColorSpace << "
                                "/DefaultRGB [/ICCBased 6 0 R] >> >> /Length 21 >>\nstream\n1 0 0 "
                                "rg 0 0 5 5 re f\nendstream"};
    CHECK(x_flags("/F Do",
                  "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> /XObject << /F 7 0 R "
                  ">> >>",
                  group_form, 2) == LITRYN_PDF_X_RGB);
    const char *indirect_group[] = {
        v21[0],
        "<< /Type /XObject /Subtype /Form /BBox [0 0 9 9] /Group << /S /Transparency /CS 8 0 R >> "
        "/Resources << /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> >> /Length 21 >>\nstream\n"
        "1 0 0 rg 0 0 5 5 re f\nendstream",
        "/DeviceRGB"};
    CHECK(x_flags("/F Do",
                  "<< /ColorSpace << /DefaultRGB [/ICCBased 6 0 R] >> /XObject << /F 7 0 R >> >>",
                  indirect_group, 3) == LITRYN_PDF_X_RGB);
}

/* Seeded random corruptions of every fixture: flipped bits, random bytes, delimiters inserted,
 * truncation. Each reads or refuses, for each page and box, and nothing reads outside it. */
static void corruptions(void)
{
    uint64_t state = UINT64_C(88172645463325252);
    size_t admitted = 0;
    size_t refused = 0;
    static const unsigned char delimiters[] = "()<>[]/%0 R\n";
    for (size_t i = 0; i < sizeof(pdf_fixtures) / sizeof(pdf_fixtures[0]); ++i)
    {
        const pdf_fixture *f = &pdf_fixtures[i];
        for (unsigned round = 0; round < 1200; ++round)
        {
            static unsigned char e[8192];
            CHECK(f->size <= sizeof(e));
            memcpy(e, f->bytes, f->size);
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            const unsigned kind = (unsigned)(state % 4);
            size_t size = f->size;
            if (kind == 0)
            {
                size = (size_t)(state >> 8) % f->size;
            }
            else
            {
                for (unsigned k = 0; k < 1 + (unsigned)((state >> 4) % 6); ++k)
                {
                    state ^= state << 13;
                    state ^= state >> 7;
                    state ^= state << 17;
                    const size_t at = (size_t)(state >> 16) % f->size;
                    e[at] =
                        (unsigned char)(kind == 1 ? state >> 8
                                        : kind == 2
                                            ? e[at] ^ (1u << (state % 8))
                                            : delimiters[(state >> 8) % (sizeof(delimiters) - 1)]);
                }
            }
            test_allocator_state memory = {0};
            const litryn_allocator a = test_allocator_make(&memory);
            unsigned char *bytes = NULL;
            CHECK(litryn_allocate(a, size ? size : 1, 1, (void **)&bytes) == LITRYN_OK);
            memcpy(bytes, e, size);
            const size_t page = 1 + (size_t)(state >> 40) % 2;
            const litryn_pdf_box box = (litryn_pdf_box)((state >> 44) % 5);
            const litryn_pdf_refusal why = outcome(bytes, size, page, box, (size_t)1 << 20);
            admitted += why == LITRYN_PDF_ADMITTED;
            refused += why != LITRYN_PDF_ADMITTED;
            litryn_deallocate(a, bytes, size ? size : 1, 1);
        }
    }
    CHECK(admitted && refused);
    printf("corruptions: %zu read, %zu refused\n", admitted, refused);
}

/* A value nested PDF_DEPTH deep (the page's dictionary and 31 levels in it, arrays and dictionaries
 * in turn) reads in the stack a test has (docs/VALIDATION.md "Stack"); one level more is past the
 * reader's bounds. */
static litryn_pdf_refusal nested(size_t levels)
{
    static char page[1024];
    size_t at = (size_t)snprintf(page, sizeof(page), "/Nested ");
    for (size_t k = 0; k < levels; ++k)
    {
        at += (size_t)snprintf(page + at, sizeof(page) - at, k % 2 ? "<< /K " : "[");
    }
    at += (size_t)snprintf(page + at, sizeof(page) - at, "1");
    for (size_t k = levels; k-- > 0;)
    {
        at += (size_t)snprintf(page + at, sizeof(page) - at, k % 2 ? " >>" : "]");
    }
    return page_alone(page, "<< >>");
}

static void nesting(void)
{
    CHECK(nested(31) == LITRYN_PDF_ADMITTED);
    CHECK(nested(32) == LITRYN_PDF_BOUND);
}

int main(void)
{
    fixtures();
    refusals();
    nesting();
    damaged();
    hybrid();
    inflater();
    memory();
    pdfx_scan();
    corruptions();
    puts("PASS pdf: classic and compressed cross-references, hybrid files, incremental updates, "
         "rotation, every box, joined content streams and values nested to the limit read; "
         "encryption, annotations, optional "
         "content, unembedded fonts, filters, damaged tables, pages past the document, the memory "
         "bound, allocation failure and random corruption refused or read in bounds; PDF/X-4's "
         "DefaultRGB scopes and ICC versions");
    return 0;
}
