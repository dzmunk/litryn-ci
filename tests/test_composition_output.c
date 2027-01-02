/* Independent evidence of composed output: this runs the shipped `litryn compile` and reads the
 * files it writes, with its own small PDF reader and no engine code but core's inflater for image
 * samples and the list of commands. What it asserts comes from
 * PUBLISHING's processing order and from PDF 1.7, not from the emitter. pdftoppm, when present,
 * adds real rendered pixels; without it those checks say so and are skipped. */
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "command_names.h"
#include "pdf_streams.h"
#include "platform.h"
#include "test_pdf_samples.h"

#define CHECK(x) \
    do \
    { \
        if (!(x)) \
        { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
            return false; \
        } \
    } while (0)

static const char *litryn, *root, *work;

#define PAGE_OPEN "\\page(p,width:6in,height:9in){\n"
#define RECT_AT(x, y, w, h, r, g, b) \
    "\\rectangle(x:" x ",y:" y ",width:" w ",height:" h ",fill:(r:" r ",g:" g ",b:" b "))\n"

typedef struct bytes
{
    unsigned char *data;
    size_t length;
} bytes;

static void bytes_free(bytes *b)
{
    free(b->data);
    *b = (bytes){0};
}

static bool read_file(const char *path, bytes *out)
{
    FILE *f = fopen(path, "rb");
    CHECK(f);
    const long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    unsigned char *data = size >= 0 && (uintmax_t)size < SIZE_MAX && !fseek(f, 0, SEEK_SET)
                              ? calloc((size_t)size + 1, 1)
                              : NULL;
    const bool read_all = data && fread(data, 1, (size_t)size, f) == (size_t)size;
    const bool closed = fclose(f) == 0;
    if (!read_all || !closed)
    {
        free(data);
        return false;
    }
    *out = (bytes){data, (size_t)size};
    return true;
}

static bool write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    CHECK(f);
    const size_t length = strlen(text);
    const size_t written = fwrite(text, 1, length, f);
    CHECK(!fclose(f) && written == length);
    return true;
}

static int run(const char *command)
{
    return litryn_platform_shell(command);
}

/* Compile `source` to work/name.ext under a configuration; returns the exit status. */
static int compile_as(const char *source, const char *name, const char *ext, const char *extra)
{
    char input[1024], command[4096];
    snprintf(input, sizeof(input), "%s/%s.litryn", work, name);
    if (!write_text(input, source))
    {
        return -1;
    }
    /* Images name their files in the examples project, unless a test chooses its own. */
    char project[1100] = "";
    if (!strstr(extra, "--library-root"))
    {
        snprintf(project, sizeof(project), "--library-root '%s/examples'", root);
    }
    snprintf(command, sizeof(command),
             "'%s' compile '%s' -o '%s/%s%s' --font-dir '%s/dependencies/fonts/tinos' %s %s "
             "2>'%s/%s.err'",
             litryn, input, work, name, ext, root, project, extra, work, name);
    return run(command);
}

/* A PDF the writer wrote at `path`, its file structure read whole (pdf_streams_structure), with
 * its object streams' objects in their places and its compressed streams inflated. */
static bool read_pdf(const char *path, bytes *out)
{
    bytes packed = {0};
    CHECK(read_file(path, &packed));
    pdf_streams_file file;
    litryn_vector expanded;
    const bool made = pdf_streams_structure(packed.data, packed.length, &file) &&
                      pdf_streams_expand(packed.data, packed.length, &expanded);
    bytes_free(&packed);
    CHECK(made);
    out->data = expanded.length < SIZE_MAX ? malloc(expanded.length + 1) : NULL;
    if (!out->data)
    {
        litryn_vector_destroy(&expanded);
        return false;
    }
    memcpy(out->data, expanded.data, expanded.length);
    out->data[expanded.length] = 0;
    out->length = expanded.length;
    litryn_vector_destroy(&expanded);
    return true;
}

static bool output_of(const char *source, const char *name, const char *ext, const char *extra,
                      bytes *out)
{
    const int status = compile_as(source, name, ext, extra);
    if (status)
    {
        char err[1024];
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes message = {0};
        if (read_file(err, &message))
        {
            fprintf(stderr, "compile exit %d: %s", status, (const char *)message.data);
            bytes_free(&message);
        }
        return false;
    }
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s%s", work, name, ext);
    if (strcmp(ext, ".pdf"))
    {
        return read_file(path, out);
    }
    /* A PDF is read with every stream the writer compressed inflated (pdf_streams.h): as
     * --pdf-uncompressed writes it but for cross-reference offsets (uncompressed_twin). */
    return read_pdf(path, out);
}

/* name.pdf, written from `source`, is the same source written with --pdf-uncompressed, every
 * stream inflated, object by object (pdf_streams.h), and no longer. */
static bool uncompressed_twin(const char *source, const char *name, const char *extra)
{
    char path[1024], plain_name[512], plain_extra[1024];
    snprintf(plain_name, sizeof(plain_name), "%s-plain", name);
    snprintf(plain_extra, sizeof(plain_extra), "%s --pdf-uncompressed", extra);
    CHECK(compile_as(source, plain_name, ".pdf", plain_extra) == 0);
    bytes packed = {0}, plain = {0};
    snprintf(path, sizeof(path), "%s/%s.pdf", work, name);
    CHECK(read_file(path, &packed));
    snprintf(path, sizeof(path), "%s/%s.pdf", work, plain_name);
    CHECK(read_file(path, &plain));
    const litryn_vector a = {.data = packed.data, .length = packed.length, .element_size = 1};
    const litryn_vector b = {.data = plain.data, .length = plain.length, .element_size = 1};
    const bool same = pdf_streams_same(&a, &b) && packed.length < plain.length;
    bytes_free(&packed);
    bytes_free(&plain);
    return same;
}

static const unsigned char *find_in(const unsigned char *data, size_t length, const char *needle)
{
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; ++i)
    {
        if (!memcmp(data + i, needle, n))
        {
            return data + i;
        }
    }
    return NULL;
}

static size_t count_in(const unsigned char *data, size_t length, const char *needle)
{
    size_t count = 0;
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= length; ++i)
    {
        count += !memcmp(data + i, needle, n);
    }
    return count;
}

static size_t count(const bytes *b, const char *needle)
{
    return count_in(b->data, b->length, needle);
}

/* The bytes of object `id`'s stream, by its /Length: exact even over binary samples. */
static bool pdf_object(const bytes *pdf, unsigned long id, const unsigned char **out,
                       size_t *length)
{
    char head[40];
    snprintf(head, sizeof(head), "\n%lu 0 obj\n", id);
    const unsigned char *at = find_in(pdf->data, pdf->length, head);
    CHECK(at);
    *out = at + strlen(head);
    const unsigned char *end = find_in(*out, pdf->length - (size_t)(*out - pdf->data), "endobj");
    CHECK(end);
    *length = (size_t)(end - *out);
    return true;
}

static bool pdf_stream_after(const bytes *pdf, const unsigned char *dictionary,
                             const unsigned char **out, size_t *length)
{
    const size_t left = pdf->length - (size_t)(dictionary - pdf->data);
    const unsigned char *dict_end = find_in(dictionary, left, ">>\nstream\n");
    CHECK(dict_end);
    /* The last /Length before the stream: a form's /Group dictionary has none. */
    const unsigned char *key = NULL;
    for (const unsigned char *p = dictionary; p < dict_end; ++p)
    {
        if (!memcmp(p, "/Length ", 8))
        {
            key = p;
        }
    }
    CHECK(key);
    char *after = NULL;
    const unsigned long value = strtoul((const char *)key + 8, &after, 10);
    if (!strncmp(after, " 0 R", 4))
    {
        const unsigned char *number;
        size_t number_length;
        CHECK(pdf_object(pdf, value, &number, &number_length));
        *length = strtoul((const char *)number, NULL, 10);
    }
    else
    {
        *length = value; /* A font program's, written direct. */
    }
    *out = dict_end + strlen(">>\nstream\n");
    CHECK(*out + *length <= pdf->data + pdf->length);
    CHECK(!memcmp(*out + *length, "\nendstream", 10));
    return true;
}

/* Every page's content stream, in order. */
static bool pdf_page_stream(const bytes *pdf, size_t page, const unsigned char **out,
                            size_t *length)
{
    const unsigned char *at = pdf->data;
    for (size_t i = 0;; at += 10)
    {
        at = find_in(at, pdf->length - (size_t)(at - pdf->data), "/Contents ");
        CHECK(at);
        /* A link's own is text, not the number of a stream. */
        if (at[10] >= '0' && at[10] <= '9' && i++ == page)
        {
            break;
        }
    }
    const unsigned long id = strtoul((const char *)at + 10, NULL, 10);
    const unsigned char *object;
    size_t object_length;
    CHECK(pdf_object(pdf, id, &object, &object_length));
    return pdf_stream_after(pdf, object, out, length);
}

static bool pdf_form_stream(const bytes *pdf, size_t form, const unsigned char **out,
                            size_t *length)
{
    const unsigned char *at = pdf->data;
    for (size_t i = 0;; ++i)
    {
        at = find_in(at, pdf->length - (size_t)(at - pdf->data), "/Group << /S /Transparency");
        CHECK(at);
        if (i == form)
        {
            break;
        }
        at += 10;
    }
    return pdf_stream_after(pdf, at, out, length);
}

/* q and Q balance across a stream, and never go below zero. */
static bool balanced(const unsigned char *data, size_t length)
{
    long depth = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const bool separated = (!i || data[i - 1] == '\n' || data[i - 1] == ' ') &&
                               i + 1 < length && (data[i + 1] == '\n' || data[i + 1] == ' ');
        if (separated && data[i] == 'q')
        {
            ++depth;
        }
        else if (separated && data[i] == 'Q')
        {
            --depth;
        }
        if (depth < 0)
        {
            return false;
        }
    }
    return !depth;
}

/* Two overlapping shapes under one opacity: one group, one alpha, never a child's. */
static bool group_opacity_evidence(void)
{
    static const char source[] =
        PAGE_OPEN "\\group(opacity:50%,"
                  "clip:\\rectangle(width:4in,height:4in)){\n" RECT_AT("0.5in", "0.5in", "1.5in",
                                                                       "1.5in", "30", "90", "160")
                      RECT_AT("1.25in", "1.25in", "1.5in", "1.5in", "200", "90", "40") "}\n}\n";
    bytes pdf = {0}, svg = {0};
    CHECK(output_of(source, "veil", ".pdf", "", &pdf));
    CHECK(output_of(source, "veil", ".svg", "", &svg));
    /* Exactly one transparency group, with its alpha in one graphics state. */
    CHECK(count(&pdf, "/S /Transparency") == 1);
    CHECK(count(&pdf, "/Type /ExtGState") == 1);
    CHECK(count(&pdf, "/ca .5 /CA .5") == 1);
    CHECK(count(&pdf, "/SMask /None") == 1);
    /* Its box is the page and an inch around it: nothing beyond the page shows. */
    CHECK(count(&pdf, "/Subtype /Form /FormType 1 /BBox [-1 -1 7 10] /Group") == 1);
    const unsigned char *page, *form;
    size_t page_length, form_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(pdf_form_stream(&pdf, 0, &form, &form_length));
    CHECK(balanced(page, page_length) && balanced(form, form_length));
    /* The clip is on the page, before the state and the form it governs. */
    const unsigned char *clip = find_in(page, page_length, "W n\n");
    const unsigned char *state = find_in(page, page_length, " gs ");
    const unsigned char *use = find_in(page, page_length, " Do\n");
    CHECK(clip && state && use && clip < state && state < use);
    CHECK(count_in(page, page_length, " gs ") == 1 && count_in(page, page_length, " Do\n") == 1);
    /* The rectangles paint in the form, fully opaque there: no alpha reaches a child. */
    CHECK(!find_in(page, page_length, ".117647059 .352941176 .62745098 rg"));
    CHECK(count_in(form, form_length, ".117647059 .352941176 .62745098 rg") == 1);
    CHECK(count_in(form, form_length, ".784313725 .352941176 .156862745 rg") == 1);
    CHECK(!find_in(form, form_length, " gs") && !find_in(form, form_length, "/ca"));
    /* SVG: one scope with the opacity and the clip, and no opacity on anything else. */
    CHECK(count(&svg, "opacity=") == 1);
    CHECK(count(&svg, "opacity=\"0.500000000\"") == 1);
    CHECK(count(&svg, "<g data-scope=\"1\"") == 1 && count(&svg, "</g>") == 1);
    const unsigned char *defined = find_in(svg.data, svg.length, "<clipPath");
    const unsigned char *opened = find_in(svg.data, svg.length, "<g data-scope");
    CHECK(defined && opened && defined < opened);
    CHECK(
        find_in(opened, svg.length - (size_t)(opened - svg.data), "clip-path=\"url(#litryn-clip-"));
    bytes_free(&pdf);
    bytes_free(&svg);
    puts("PASS group opacity: one transparency group with /ca, clip before it, no per-child alpha");
    return true;
}

static bool mask_evidence(void)
{
    static const char source[] =
        "\\artwork(art){\\group(width:3in,height:2in,fit:stretch){\\image(\"resources/"
        "fade.png\",x:0in,y:0in,height:2in)}}"
        "\n" PAGE_OPEN "\\group(x:1in,y:1in,mask:art){\n" RECT_AT("0in", "0in", "3in", "2in", "20",
                                                                  "120", "80") "}\n}\n";
    bytes pdf = {0}, svg = {0};
    CHECK(output_of(source, "mask", ".pdf", "", &pdf));
    CHECK(output_of(source, "mask", ".svg", "", &svg));
    /* A group for the mask's artwork and one for the masked children. */
    CHECK(count(&pdf, "/S /Transparency") == 2);
    CHECK(count(&pdf, "/SMask << /Type /Mask /S /Alpha /G ") == 1);
    CHECK(!count(&pdf, "/S /Luminosity"));
    const unsigned char *page, *art, *painted;
    size_t page_length, art_length, painted_length;
    CHECK(pdf_page_stream(&pdf, 0, &page, &page_length));
    CHECK(pdf_form_stream(&pdf, 0, &art, &art_length));
    CHECK(pdf_form_stream(&pdf, 1, &painted, &painted_length));
    /* The artwork form holds the image; the other, the wash. The mask comes first by stream. */
    CHECK(find_in(art, art_length, " Do") && !find_in(art, art_length, " rg"));
    CHECK(find_in(painted, painted_length, " rg"));
    /* The translation applies once, on the page, before the mask's state is set. */
    const unsigned char *moved = find_in(page, page_length, " cm\n");
    const unsigned char *state = find_in(page, page_length, " gs ");
    CHECK(count_in(page, page_length, "1 1 cm") == 1);
    CHECK(moved && state && moved < state);
    CHECK(!find_in(painted, painted_length, " cm") && !find_in(art, art_length, "1 1 cm"));
    /* SVG: an alpha mask, defined before the scope that names it, by exactly that name. */
    CHECK(count(&svg, "mask-type=\"alpha\"") == 1);
    const unsigned char *def = find_in(svg.data, svg.length, "<mask id=\"litryn-mask-0_1\"");
    const unsigned char *use = find_in(svg.data, svg.length, "mask=\"url(#litryn-mask-0_1)\"");
    CHECK(def && use && def < use);
    bytes_free(&pdf);
    bytes_free(&svg);
    puts("PASS masks: /SMask /S /Alpha over a transparency group, mask before its scope");
    return true;
}

/* An image paints its file's own samples: the 8 by 6 pixels (30x, 40y, 90, 255) of gradient.png
 * are the PDF's, and the SVG embeds the file unchanged. Photo adjustments capture a new image
 * (LANGUAGE §10): `adjust:` is no field of an image. */
static bool image_sample_evidence(void)
{
    static const char source[] =
        PAGE_OPEN "\\image(\"resources/gradient.png\",x:1in,y:1in,width:2in)\n}\n";
    bytes pdf = {0}, svg = {0};
    CHECK(output_of(source, "samples", ".pdf", "", &pdf));
    CHECK(uncompressed_twin(source, "samples", ""));
    CHECK(output_of(source, "samples", ".svg", "", &svg));
    /* Its samples compressed (its alpha is opaque, so no soft mask), read back by core's
     * inflater and PNG's predictors (test_pdf_samples.h). */
    const unsigned char *image =
        find_in(pdf.data, pdf.length, "/Width 8 /Height 6 /ColorSpace /DeviceRGB");
    CHECK(image && !count(&pdf, "/SMask "));
    unsigned char *samples = NULL;
    uint32_t width = 0, height = 0;
    CHECK(pdf_samples_rgba(pdf.data, pdf.length, image, &samples, &width, &height) && width == 8 &&
          height == 6);
    for (long y = 0; y < 6; ++y)
    {
        for (long x = 0; x < 8; ++x)
        {
            const unsigned char *pixel = samples + (y * 8 + x) * 4;
            CHECK(pixel[0] == 30 * x && pixel[1] == 40 * y && pixel[2] == 90 && pixel[3] == 255);
        }
    }
    free(samples);
    CHECK(count(&svg, "href=\"data:image/png;base64,iVBORw0KGgo") == 1);
    CHECK(!count(&svg, "<filter") && !count(&svg, "feComponentTransfer"));
    bytes_free(&pdf);
    bytes_free(&svg);
    static const char adjusted[] =
        PAGE_OPEN "\\image(\"resources/gradient.png\",x:1in,y:1in,width:2in,"
                  "adjust:(brightness:10%,contrast:120%))\n}\n";
    CHECK(compile_as(adjusted, "adjusted", ".pdf", "") == 3); /* An unknown name. */
    puts("PASS image samples: the file's own in PDF and SVG; adjust: is no field");
    return true;
}

/* `text-style:` on a text owner (LANGUAGE §4, §6) is the style its text starts in: the same
 * PDF, byte for byte, as its text wrapped in a \block of that style, for each kind of owner. */
static bool text_style_identity_evidence(void)
{
#define TEXT_STYLES \
    "\\document(font-size: 10pt, leading: 12pt)\n" \
    "\\style(lead, font-size: 1.5em, leading: 18pt, start-indent: 12pt, space-before: 6pt,\n" \
    "  italic: true, align: center, word-spacing: (desired: 120%, max: 150%))\n" \
    "\\style(aside, base: lead, font-size: 8pt, italic: false)\n"
#define TEXT_BODY \
    "First paragraph of the text.\n\nA second, \\strong{with} \\block(aside){an aside}.\n"
    static const char *const pairs[][2] = {
        {TEXT_STYLES "\\story(s,text-style:lead,through:[t]){" TEXT_BODY "}\n" PAGE_OPEN
                     "\\frame(t,x:1in,y:1in,width:3in,height:4in)\n}\n",
         TEXT_STYLES "\\story(s,through:[t]){\\block(lead){" TEXT_BODY "}}\n" PAGE_OPEN
                     "\\frame(t,x:1in,y:1in,width:3in,height:4in)\n}\n"},
        {TEXT_STYLES PAGE_OPEN
         "\\frame(t,x:1in,y:1in,width:3in,height:4in,text-style:aside){" TEXT_BODY "}\n}\n",
         TEXT_STYLES PAGE_OPEN
         "\\frame(t,x:1in,y:1in,width:3in,height:4in){\\block(aside){" TEXT_BODY "}}\n}\n"},
        {TEXT_STYLES "\\paginate(text,size:a6,margin:14mm,text-style:lead){" TEXT_BODY "}\n",
         TEXT_STYLES "\\paginate(text,size:a6,margin:14mm){\\block(lead){" TEXT_BODY "}}\n"},
        {TEXT_STYLES
         "\\artwork(head){\\frame(t,x:0in,y:0in,width:3in,height:4in,text-style:aside){" TEXT_BODY
         "}}\n" PAGE_OPEN "\\head(x:1in,y:1in)\n}\n",
         TEXT_STYLES
         "\\artwork(head){\\frame(t,x:0in,y:0in,width:3in,height:4in){\\block(aside){" TEXT_BODY
         "}}}\n" PAGE_OPEN "\\head(x:1in,y:1in)\n}\n"},
    };
#undef TEXT_BODY
#undef TEXT_STYLES
    for (size_t i = 0; i < sizeof(pairs) / sizeof(*pairs); ++i)
    {
        bytes a = {0}, b = {0};
        CHECK(output_of(pairs[i][0], "text-style-a", ".pdf", "", &a));
        CHECK(output_of(pairs[i][1], "text-style-b", ".pdf", "", &b));
        if (a.length != b.length || memcmp(a.data, b.data, a.length))
        {
            fprintf(stderr, "text-style owner %zu: %zu and %zu bytes\n", i, a.length, b.length);
        }
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        bytes_free(&a);
        bytes_free(&b);
    }
    static const char unknown[] = "\\story(s,text-style:missing,through:[t]){Text.}\n" PAGE_OPEN
                                  "\\frame(t,x:1in,y:1in,width:3in,height:4in)\n}\n";
    CHECK(compile_as(unknown, "text-style-unknown", ".pdf", "") != 0);
    puts("PASS text-style: the same PDF as a \\block of the style round the text, for a story, a "
         "frame's own text, a paginate and an artwork's frame");
    return true;
}

/* A colour written as its parts (LANGUAGE §5, §8): `\\color(r:, g:, b:)` and `\\tint`'s parts are
 * the same colour as their record, byte for byte, and a gradient stop's `paint:` the colour it
 * places; parts that are no colour's, and a stop's unknown part, are refused. */
static bool colour_parts_evidence(void)
{
    static const char *const pairs[][2] = {
        {PAGE_OPEN
         "\\frame(t,x:1in,y:1in,width:3in,height:2in){A \\color(r:200,g:0,b:0){red} word.}\n}\n",
         PAGE_OPEN
         "\\frame(t,x:1in,y:1in,width:3in,height:2in){A \\color((r:200,g:0,b:0)){red} word.}\n}\n"},
        {PAGE_OPEN "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:\\tint(c:0%,m:60%,y:90%,k:0%,"
                   "amount:40%))\n}\n",
         PAGE_OPEN
         "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:\\tint((c:0%,m:60%,y:90%,k:0%),"
         "amount:40%))\n}\n"},
        {PAGE_OPEN "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:\\linear-gradient([(at:0%,"
                   "paint:black),(at:100%,paint:white)]))\n}\n",
         PAGE_OPEN "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:\\linear-gradient([black,"
                   "white]))\n}\n"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(*pairs); ++i)
    {
        bytes a = {0}, b = {0};
        CHECK(output_of(pairs[i][0], "colour-parts-a", ".pdf", "", &a));
        CHECK(output_of(pairs[i][1], "colour-parts-b", ".pdf", "", &b));
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        bytes_free(&a);
        bytes_free(&b);
    }
    static const char *const refused[] = {
        PAGE_OPEN "\\frame(t,x:1in,y:1in,width:3in,height:2in){\\color(r:200,g:0){red}}\n}\n",
        PAGE_OPEN
        "\\frame(t,x:1in,y:1in,width:3in,height:2in){\\color(r:1,g:2,b:3,size:2){red}}\n}\n",
        PAGE_OPEN "\\frame(t,x:1in,y:1in,width:3in,height:2in){\\color(rust,r:1){red}}\n}\n",
        PAGE_OPEN
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:\\tint(rust,r:1,amount:40%))\n}\n",
        PAGE_OPEN "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:\\linear-gradient([(at:0%,"
                  "color:black),(at:100%,color:white)]))\n}\n",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); ++i)
    {
        CHECK(compile_as(refused[i], "colour-parts-refused", ".pdf", "") != 0);
    }
    puts("PASS a colour's parts as \\color's and \\tint's options are its record, and a stop's "
         "paint: "
         "its colour; other parts refuse");
    return true;
}

static bool neutral_identity_evidence(void)
{
    static const char with_groups[] =
        "\\story(s,through:[t]){Text under a graphic.}\n" PAGE_OPEN
        "\\group{\n\\group{\n" RECT_AT("1in", "1in", "1in", "1in", "9", "8",
                                       "7") "}\n"
                                            "\\frame(t,x:1in,y:1in,width:3in,height:2in)\n"
                                            "}\n"
                                            "\\group{}\n"
                                            "\\group{\\image(\"resources/"
                                            "gradient.png\",x:0in,y:4in,width:1in)" RECT_AT(
                                                "4in", "4in", "1in", "1in", "6", "5", "4") "}\n}\n";
    static const char without_groups[] =
        "\\story(s,through:[t]){Text under a graphic.}\n" PAGE_OPEN RECT_AT(
            "1in", "1in", "1in", "1in", "9", "8",
            "7") "\\frame(t,x:1in,y:1in,width:3in,height:2in)\n"
                 "\\image(\"resources/gradient.png\",x:0in,y:4in,width:1in)" RECT_AT(
                     "4in", "4in", "1in", "1in", "6", "5", "4") "}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(with_groups, "neutral-a", ".pdf", "", &a));
    CHECK(output_of(without_groups, "neutral-b", ".pdf", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    CHECK(!count(&a, "/S /Transparency"));
    bytes_free(&a);
    bytes_free(&b);
    CHECK(output_of(with_groups, "neutral-a", ".svg", "", &a));
    CHECK(output_of(without_groups, "neutral-b", ".svg", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    CHECK(!count(&a, "data-scope"));
    bytes_free(&a);
    bytes_free(&b);
    puts("PASS neutral groups: byte-identical PDF and SVG, no scope record");
    return true;
}

/* A leaf places and paints: its transform, mask and opacity belong to a group holding it, so the
 * same fields on the leaf refuse. A leaf's own clip paints as a single-child group's clip does,
 * byte for byte in both outputs. */
static bool leaf_effect_evidence(void)
{
#define LEAF_STORY "\\story(s,through:[t]){Text in a turned frame.}\n"
#define EFFECT "x:1in,y:0in,rotation:-30deg,origin:(x:1in,y:1in),opacity:50%"
#define LEAF_MASK "\\artwork(fade){" RECT_AT("0in", "0in", "6in", "6in", "9", "9", "9") "}\n"
    static const char grouped[] = LEAF_STORY LEAF_MASK PAGE_OPEN
        "\\group(" EFFECT ")"
        "{\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:9,g:8,b:7))}\n"
        "\\group(mask:fade," EFFECT "){\\image(\"resources/gradient.png\",x:0in,y:3in,width:1in)}\n"
        "\\group(clip:\\rectangle(x:1in,y:4in,width:2in,height:2in)," EFFECT
        "){\\frame(t,x:1in,y:4in,width:3in,height:2in)}\n"
        "}\n";
    static const char *const leaves[] = {
        LEAF_STORY LEAF_MASK PAGE_OPEN
        "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:9,g:8,b:7),"
        "rotation:-30deg)\n\\frame(t,x:1in,y:4in,width:3in,height:2in)\n}\n",
        LEAF_STORY LEAF_MASK PAGE_OPEN
        "\\image(\"resources/gradient.png\",x:0in,y:3in,width:1in,mask:fade)\n"
        "\\frame(t,x:1in,y:4in,width:3in,height:2in)\n}\n",
        LEAF_STORY LEAF_MASK PAGE_OPEN
        "\\frame(t,x:1in,y:4in,width:3in,height:2in,opacity:50%)\n}\n",
        LEAF_STORY LEAF_MASK PAGE_OPEN
        "\\frame(t,x:1in,y:4in,width:3in,height:2in,origin:(x:1in,y:1in))\n}\n",
        LEAF_STORY PAGE_OPEN
        "\\frame(t,x:1in,y:4in,width:3in,height:2in,clip:\\rectangle(x:1in,y:4in,"
        "width:2in,height:2in))\n}\n",
    };
    static const char clipped_group[] =
        LEAF_STORY PAGE_OPEN "\\group(clip:\\rectangle(x:1in,y:4in,width:2in,height:2in))"
                             "{\\frame(t,x:1in,y:4in,width:3in,height:2in)}\n}\n";
    static const char *const extensions[] = {".pdf", ".svg"};
    for (size_t i = 0; i < 2; ++i)
    {
        bytes a = {0};
        CHECK(output_of(grouped, "leaf-grouped", extensions[i], "", &a));
        CHECK(count(&a, extensions[i][1] == 'p' ? "/S /Transparency" : "data-scope"));
        bytes_free(&a);
        CHECK(output_of(clipped_group, "leaf-clip-grouped", extensions[i], "", &a));
        bytes_free(&a);
    }
    for (size_t i = 0; i < sizeof(leaves) / sizeof(leaves[0]); ++i)
    {
        char name[64], err[1024];
        snprintf(name, sizeof(name), "leaf-effect-refused-%zu", i);
        CHECK(compile_as(leaves[i], name, ".pdf", "") != 0);
        /* Refused as a field the leaf does not have, not for anything else. */
        snprintf(err, sizeof(err), "%s/%s.err", work, name);
        bytes said = {0};
        CHECK(read_file(err, &said));
        CHECK(count(&said, "no option of this name") == 1);
        bytes_free(&said);
    }
    /* A named mask and an inline one with the same artwork paint alike. */
    static const char inline_mask[] = LEAF_STORY PAGE_OPEN "\\group(mask:\\group{" RECT_AT(
        "0in", "0in", "6in", "6in", "9", "9",
        "9") "}){\\image(\"resources/gradient.png\",x:0in,y:3in,width:1in)}\n"
             "\\frame(t,x:1in,y:4in,width:3in,height:2in)\n"
             "}\n";
    static const char named_mask[] = LEAF_STORY LEAF_MASK PAGE_OPEN
        "\\group(mask:fade){\\image(\"resources/gradient.png\",x:0in,y:3in,width:1in)}\n"
        "\\frame(t,x:1in,y:4in,width:3in,height:2in)\n"
        "}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(inline_mask, "mask-inline", ".svg", "", &a));
    CHECK(output_of(named_mask, "mask-named", ".svg", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
#undef LEAF_STORY
#undef EFFECT
#undef LEAF_MASK
    puts("PASS leaf effects: a group's alone, clip too; inline mask");
    return true;
}

/* A flow's text area is the page minus its margins: the same story set in a fixed frame there
 * paints identically. Artworks paint as the groups that would hold their leaves. */
static bool flow_and_artwork_evidence(void)
{
#define WORDS \
    "Words that run on through the text area of the page and fill it in turn, so that the " \
    "story text here composes as a frame of the same measure would compose it."
#define PAGE_SIZE "width:6in,height:9in"
    static const char fixed[] = "\\story(s,through:[a]){" WORDS "}\n"
                                "\\page(p," PAGE_SIZE "){\n"
                                "\\frame(a,x:0.75in,y:0.75in,width:4.5in,height:7.5in)\n"
                                "}\n";
    static const char flowed[] = "\\paginate(p," PAGE_SIZE "){" WORDS "}\n";
    bytes a = {0}, b = {0};
    CHECK(output_of(fixed, "flow-fixed", ".svg", "", &a));
    CHECK(output_of(flowed, "flow-flowed", ".svg", "", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
    /* An occurrence's frame cannot read a paginate's own text. */
    CHECK(compile_as("\\paginate(p," PAGE_SIZE "){" WORDS "}\n"
                     "\\occurrence(paginate:p,number:1){\n"
                     "\\frame(second,x:1in,y:1in,width:4in,height:1in)\n"
                     "}\n",
                     "flow-second-reader", ".pdf", "") != 0);
#undef WORDS
#undef PAGE_SIZE
    /* A use paints as a group holding the artwork's leaves would, at its own x and y. */
    {
#define ART_LEAF "x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3)"
        static const char group[] =
            "\\page(p,width:4in,height:4in){\\group(x:1in,y:1in,rotation:-10deg){"
            "\\group(x:0.5in,y:0.25in){\\rectangle(" ART_LEAF ")}}}\n";
        static const char use[] =
            "\\artwork(a){\\rectangle(" ART_LEAF ")}\n"
            "\\page(p,width:4in,height:4in){\\group(x:1in,y:1in,rotation:-10deg){"
            "\\a(x:0.5in,y:0.25in)}}\n";
        bytes first = {0}, second = {0};
        CHECK(output_of(group, "use-group", ".pdf", "", &first));
        CHECK(output_of(use, "use-placed", ".pdf", "", &second));
        CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
        bytes_free(&first);
        bytes_free(&second);
        /* Located refusals, none of which runs anything. */
        CHECK(compile_as("\\page(p,width:4in,height:4in){\\absent(x:1in)}\n", "use-missing", ".pdf",
                         "") != 0);
        CHECK(compile_as("\\artwork(a){\\b}\n"
                         "\\artwork(b){\\a}\n"
                         "\\page(p,width:4in,height:4in){\\a}\n",
                         "use-cycle", ".pdf", "") != 0);
        CHECK(compile_as("\\artwork(a){\\rectangle(" ART_LEAF ")}\n"
                         "\\page(p,width:4in,height:4in){\\a(rotation:10deg)}\n",
                         "use-option", ".pdf", "") != 0);
#undef ART_LEAF
        CHECK(compile_as("\\story(s,through:[f]){x}\n"
                         "\\artwork(a){\\frame(f,x:0in,y:0in,width:1in,height:1in)}\n",
                         "use-frame", ".pdf", "") != 0);
    }
    /* Inputs (LANGUAGE §3): a length an artwork's leaf takes whole, given per use or by default.
     * Two uses paint exactly as the two literal expansions would. */
    {
#define INPUT_ART \
    "\\artwork(tag,inputs:(wide:1in,drop:0.5in)){" \
    "\\rectangle(x:0in,y:drop,width:wide,height:0.25in," \
    "fill:(r:1,g:2,b:3))" \
    "\\frame(label,x:0in,y:0in,width:wide,height:0.5in){Tag}}\n"
        static const char inputs[] = INPUT_ART "\\page(p,width:6in,height:6in){"
                                               "\\tag(x:1in,y:1in,wide:3in)\\tag(x:1in,y:3in)}\n";
        static const char literal[] =
            "\\artwork(a3){\\rectangle(x:0in,y:0.5in,width:3in,height:"
            "0.25in,fill:(r:1,g:2,b:3))\\frame(label3,x:0in,y:0in,width:3in,height:0.5in){Tag}}"
            "\n"
            "\\artwork(a1){\\rectangle(x:0in,y:0.5in,width:1in,height:"
            "0.25in,fill:(r:1,g:2,b:3))\\frame(label,x:0in,y:0in,width:1in,height:0.5in){Tag}}"
            "\n"
            "\\page(p,width:6in,height:6in){\\a3(x:1in,y:1in)\\a1(x:1in,y:3in)}\n";
        bytes first = {0}, second = {0};
        CHECK(output_of(inputs, "use-inputs", ".pdf", "", &first));
        CHECK(output_of(literal, "use-literal", ".pdf", "", &second));
        CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
        bytes_free(&first);
        bytes_free(&second);
        /* A line's `to:` is a coordinate an input may give, whole, even below zero: each use's
         * line from x 0.5in ends where its literal twin's does. */
        static const char lined[] =
            "\\artwork(rule,inputs:(reach:1.5in)){\\line(x:0.5in,y:0.2in,to:(x:reach,y:0in))}\n"
            "\\page(p,width:6in,height:6in){\\rule(x:1in,y:1in,reach:2.5in)\\rule(x:1in,y:2in)"
            "\\rule(x:2in,y:3in,reach:-1.5in)}\n";
        static const char lined_literal[] =
            "\\artwork(r3){\\line(x:0.5in,y:0.2in,to:(x:2.5in,y:0in))}\n"
            "\\artwork(r2){\\line(x:0.5in,y:0.2in,to:(x:1.5in,y:0in))}\n"
            "\\artwork(rm){\\line(x:0.5in,y:0.2in,to:(x:-1.5in,y:0in))}\n"
            "\\page(p,width:6in,height:6in){\\r3(x:1in,y:1in)\\r2(x:1in,y:2in)\\rm(x:2in,y:3in)}\n";
        CHECK(output_of(lined, "line-inputs", ".pdf", "", &first));
        CHECK(output_of(lined_literal, "line-literal", ".pdf", "", &second));
        CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
        bytes_free(&first);
        bytes_free(&second);
        /* An input is read wherever a length is, a group's x and arithmetic among them. */
        static const char computed[] =
            "\\artwork(t,inputs:(w:1in)){\\group(x:w,y:0in){\\rectangle(x:0in,y:0in,width:w * 2,"
            "height:1in,fill:(r:1,g:2,b:3))}}\n\\page(p,width:3in,height:2in){\\t(w:0.5in)}\n";
        static const char computed_literal[] =
            "\\artwork(t){\\group(x:0.5in,y:0in){\\rectangle(x:0in,y:0in,width:1in,"
            "height:1in,fill:(r:1,g:2,b:3))}}\n\\page(p,width:3in,height:2in){\\t}\n";
        CHECK(output_of(computed, "computed-inputs", ".pdf", "", &first));
        CHECK(output_of(computed_literal, "computed-literal", ".pdf", "", &second));
        CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
        bytes_free(&first);
        bytes_free(&second);
        /* Refused, located: an input with no default or named like a use's option, a use giving
         * an input its artwork lacks, and a value no width is. */
        static const char *const refused[] = {
            "\\artwork(t,inputs:(w:length)){\\rectangle(x:0in,y:0in,width:w,"
            "height:1in,fill:(r:1,g:2,b:3))}\n\\page(p,width:2in,height:2in){\\t}\n",
            "\\artwork(t,inputs:(x:1in)){\\rectangle(x:0in,y:0in,width:1in,"
            "height:1in,fill:(r:1,g:2,b:3))}\n\\page(p,width:2in,height:2in){\\t}\n",
            "\\artwork(t,inputs:(w:1in)){\\rectangle(x:0in,y:0in,width:w,"
            "height:1in,fill:(r:1,g:2,b:3))}\n\\page(p,width:2in,height:2in){\\t(h:1in)}\n",
            "\\artwork(t,inputs:(w:1in)){\\rectangle(x:0in,y:0in,width:w,"
            "height:1in,fill:(r:1,g:2,b:3))}\n\\page(p,width:2in,height:2in){\\t(w:0in)}\n"};
        for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
        {
            CHECK(compile_as(refused[i], "use-input-refused", ".pdf", "") != 0);
        }
        /* A decoration entry may be a call: its inputs and its body, on every page it decorates. */
        static const char decorated[] =
            "\\artwork(head,inputs:(rule:2in)){\\rectangle(x:0in,y:0.5in,"
            "width:rule,height:0.1in,fill:(r:1,g:2,b:3))\\frame(t,x:0in,y:0in,width:3in,"
            "height:0.4in){\\body}}\n"
            "\\paginate(text,decorations:[\\head(rule:4in){Results}]){Body text.}\n";
        static const char spelled[] =
            "\\artwork(head){\\rectangle(x:0in,y:0.5in,width:4in,height:0.1in,"
            "fill:(r:1,g:2,b:3))\\frame(t,x:0in,y:0in,width:3in,height:0.4in){Results}}\n"
            "\\paginate(text,decorations:[head]){Body text.}\n";
        CHECK(output_of(decorated, "decoration-call", ".pdf", "", &first));
        CHECK(output_of(spelled, "decoration-literal", ".pdf", "", &second));
        CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
        bytes_free(&first);
        bytes_free(&second);
        CHECK(compile_as("\\artwork(head){\\frame(t,x:0in,y:0in,width:3in,height:0.4in){\\body}}"
                         "\n\\paginate(text,decorations:[\\head(x:1in){R}]){Body.}\n",
                         "decoration-call-x", ".pdf", "") != 0);
        /* A leaf needs no id (LANGUAGE §3): an input and an `area:` reach exactly the leaf
         * that reads them, never another leaf without one. Each pair paints byte-identically. */
        static const char *const pairs[][2] = {
            {"\\artwork(t,inputs:(w:1in)){\\rectangle(x:0in,y:0in,width:w,"
             "height:1in,fill:(r:1,g:2,b:3))\\rectangle(x:0in,y:1in,width:"
             "0.5in,height:0.5in,fill:(r:4,g:5,b:6))}\n"
             "\\page(p,width:6in,height:6in){\\t(x:1in,y:1in,w:3in)\\t(x:1in,y:3in)}\n",
             "\\artwork(t,inputs:(w:1in)){\\rectangle(x:0in,y:0in,width:w,"
             "height:1in,fill:(r:1,g:2,b:3))\\rectangle(x:0in,y:1in,width:"
             "0.5in,height:0.5in,fill:(r:4,g:5,b:6))}\n"
             "\\page(p,width:6in,height:6in){\\t(x:1in,y:1in,w:3in)\\t(x:1in,y:3in)}\n"},
            {"\\artwork(edge){\\rectangle(area:page,fill:(r:1,g:2,b:3))"
             "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:4,g:5,"
             "b:6))}\n\\page(p,width:4in,height:4in,decorations:[edge])\n",
             "\\artwork(edge){\\rectangle(area:page,fill:(r:1,g:2,b:3))"
             "\\rectangle(x:1in,y:1in,width:1in,height:1in,fill:(r:4,g:5,"
             "b:6))}\n\\page(p,width:4in,height:4in,decorations:[edge])\n"},
            /* A page's own groups and graphics, nested, composed and plain; graphics named or not.
             */
            {"\\page(p,width:4in,height:4in){\\group(opacity:50%){\\rectangle(x:0.5in,y:0.5in,"
             "width:2in,height:2in,fill:(r:1,g:2,b:3))\\group(x:"
             "1in,y:1in){\\rectangle(x:0in,y:0in,width:2in,height:2in,fill:(r:"
             "4,g:5,b:6))}}\\line(x:0in,y:3in,to:(x:4in,y:0in),stroke:(r:7,g:8,b:9))}\n",
             "\\page(p,width:4in,height:4in){\\group(opacity:50%){\\rectangle(x:0.5in,y:0.5in,"
             "width:2in,height:2in,fill:(r:1,g:2,b:3))\\group(x:"
             "1in,y:1in){\\rectangle(x:0in,y:0in,width:2in,height:2in,fill:(r:"
             "4,g:5,b:6))}}\\line(x:0in,y:3in,to:(x:4in,y:0in),stroke:(r:7,g:8,b:9))}\n"}};
        for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        {
            CHECK(output_of(pairs[i][0], "leaf-named", ".pdf", "", &first));
            CHECK(output_of(pairs[i][1], "leaf-unnamed", ".pdf", "", &second));
            CHECK(first.length == second.length && !memcmp(first.data, second.data, first.length));
            bytes_free(&first);
            bytes_free(&second);
        }
#undef INPUT_ART
    }
    /* Repeated text is no story: two uses, two pages, and the story is consumed once. A use's
     * body is its `\\body` frame's text; a decoration has none, so that frame is empty there. */
    {
        CHECK(compile_as("\\artwork(brand){\\frame(title,x:0in,y:0in,width:4in,height:0."
                         "4in){\\body}\\frame(name,x:0in,y:0.5in,width:4in,height:0.4in){Brand}}\n"
                         "\\page(cover,width:6in,height:9in){\\brand(x:1in,y:1in){Cover}}\n"
                         "\\paginate(f,decorations:[brand]){Report text.}\n",
                         "use-text", ".pdf", "") == 0);
        /* A group in the artwork moves its text as it moves its graphics: the glyphs are drawn
         * inside the group's own scope. */
        bytes group_text = {0};
        CHECK(output_of("\\artwork(a){\\group(x:1in,y:0.5in){\\frame(t,"
                        "x:0.5in,y:0in,width:3in,height:0.5in){Grouped}}}\n"
                        "\\page(p,width:6in,height:4in,decorations:[a])\n",
                        "artwork-group-text", ".svg", "", &group_text));
        CHECK(find_in(group_text.data, group_text.length,
                      "1.000000000 1.000000000 0.500000000)\"><use href=\"#g0\""));
        bytes_free(&group_text);
    }
    puts("PASS flows and uses: byte-identical to fixed frames and groups; rules; refusals");
    return true;
}

/* The first glyph's page x, from its exact draw record: where the line's text begins. */
static bool first_glyph_x(const bytes *svg, double *out)
{
    const unsigned char *use = find_in(svg->data, svg->length, "<use ");
    CHECK(use);
    const size_t left = svg->length - (size_t)(use - svg->data);
    const unsigned char *draw = find_in(use, left, "data-draw=\"");
    CHECK(draw);
    unsigned long long skipped[4], x;
    CHECK(sscanf((const char *)draw + 11, "%llu %llu %llu %llu %llu", &skipped[0], &skipped[1],
                 &skipped[2], &skipped[3], &x) == 5);
    *out = (double)x / 4294967296.0;
    return true;
}

/* A short line sits where its paragraph says: center is half the slack, end all of it, and in a
 * right-to-left paragraph start and end trade edges while center stays put. */
static bool placement_evidence(void)
{
    double at[3];
    static const char *const choices[] = {"start", "center", "end"};
    for (size_t i = 0; i < 3; ++i)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "\\story(s,through:[f]){\\block(align:%s){Short.}}\n"
                 "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n",
                 choices[i]);
        bytes out = {0};
        CHECK(output_of(source, "placement", ".svg", "", &out));
        CHECK(first_glyph_x(&out, &at[i]));
        bytes_free(&out);
    }
    CHECK(at[0] < at[1] && at[1] < at[2]);
    const double half = at[1] - at[0];
    const double whole = at[2] - at[0];
    CHECK(whole - 2 * half < 0.001 && 2 * half - whole < 0.001);
    puts("PASS placement: center is half the slack, end is all of it");
    return true;
}

static bool colored_pixels(const char *pdf);

/* Color and line decorations go through the one style system, in every output, on rules too. */
static bool text_appearance_evidence(void)
{
#define APPEARANCE(fields) \
    "\\style(loud," fields ")\n" \
    "\\story(s,through:[f]){Plain \\format(loud){rolled words} plain.}\n" \
    "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n"
    bytes a = {0};
    CHECK(output_of(APPEARANCE("color:(r:255,g:0,b:17)"), "color", ".svg", "", &a));
    CHECK(count(&a, "fill=\"#ff0011\"") > 0 && !count(&a, "data-rule"));
    bytes_free(&a);
    CHECK(output_of(APPEARANCE("color:(r:255,g:0,b:17)"), "color", ".pdf", "", &a));
    CHECK(count(&a, "\n1 0 .066666667 rg\n") == 1); /* The coloured words' fill. */
    bytes_free(&a);
    /* What a viewer sees: a big colored word has pixels of that color and none of black. */
    if (run("pdftoppm -v > /dev/null 2>&1") == 0)
    {
        static const char big[] =
            "\\story(s,through:[f]){\\format(font-size:60pt,color:(r:255,g:0,b:0)){III}}\n"
            "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:2in)}\n";
        CHECK(output_of(big, "red", ".pdf", "", &a));
        bytes_free(&a);
        char pdf[1024];
        snprintf(pdf, sizeof(pdf), "%s/red.pdf", work);
        CHECK(colored_pixels(pdf));
    }
    CHECK(output_of(APPEARANCE("underline:true"), "under", ".svg", "", &a));
    CHECK(count(&a, "data-rule") == 1 && !count(&a, "fill=\"#"));
    bytes_free(&a);
    CHECK(output_of(APPEARANCE("overline:true,underline:true,color:(r:0,g:0,b:255)"), "both",
                    ".svg", "", &a));
    CHECK(count(&a, "data-rule") == 2 && count(&a, "fill=\"#0000ff\"") >= 2);
    bytes_free(&a);
    /* A nested style clears what an outer one set; the words themselves never change position. */
    static const char cleared[] =
        "\\story(s,through:[f]){\\format(underline:true){On \\format(underline:none){off} "
        "on.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    CHECK(output_of(cleared, "cleared", ".svg", "", &a));
    CHECK(count(&a, "data-rule") == 2);
    bytes_free(&a);
#undef APPEARANCE
    /* Three paragraphs each in a gradient of its own, the last in the first one's again: every
     * one is painted with the stops it names. */
    static const char graded[] =
        "\\story(s,through:[f]){\\color(\\linear-gradient([(r:255,g:0,b:0),white])){Red.}\n\n"
        "Plain.\n\n\\color(\\linear-gradient([(r:0,g:255,b:0),white])){Green.}\n\n"
        "\\color(\\linear-gradient([(r:0,g:0,b:255),white])){Blue.}\n\n"
        "\\color(\\linear-gradient([(r:255,g:0,b:0),white])){Red.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:3in)}\n";
    CHECK(output_of(graded, "graded", ".svg", "", &a));
    CHECK(count(&a, "<linearGradient ") == 3 && count(&a, "stop-color=\"#ff0000\"") == 1 &&
          count(&a, "stop-color=\"#00ff00\"") == 1 && count(&a, "stop-color=\"#0000ff\"") == 1 &&
          count(&a, "stop-color=\"#ffffff\"") == 3);
    bytes_free(&a);
    CHECK(output_of(graded, "graded", ".pdf", "", &a));
    CHECK(count(&a, "/ShadingType 2") == 3 && count(&a, "/C0 [1 0 0 ] /C1 [1 1 1 ]") == 1 &&
          count(&a, "/C0 [0 1 0 ] /C1 [1 1 1 ]") == 1 &&
          count(&a, "/C0 [0 0 1 ] /C1 [1 1 1 ]") == 1);
    bytes_free(&a);
    puts("PASS text appearance: color, underline, overline and gradients in one style system");
    return true;
}

/* Text a stranger's PDF reader finds, in the fonts that paint it. */
static bool searchable_evidence(void)
{
    static const char source[] =
        "\\story(s,through:[f]){Naïve café Ωmega words \\strong{in bold} and "
        "\\emph{italic}.\n"
        "\n"
        "A second paragraph with enough words to wrap onto another line of the frame.}\n"
        "\\story(t,through:[g]){Turned words.}\n"
        "\\page(p,width:6in,height:9in){\n"
        "\\frame(f,x:1in,y:1in,width:2.5in,height:3in)\n"
        "\\group(x:0.5in,y:0in,scale:150%){"
        "\\frame(g,x:1in,y:3.5in,width:3in,height:1in)}\n"
        "}\n"
        "\\page(q,width:6in,height:9in){\\frame(h,x:1in,y:1in,width:3in,height:1in)\n"
        "\\group(opacity:50%){\\frame(v,x:1in,y:3in,width:3in,height:1in)}}\n"
        "\\story(u,through:[h]){Second page text.}\n"
        "\\story(w,through:[v]){Faded form words.}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "searchable", ".pdf", "", &pdf));
    /* Tinos in three faces, each a subset of its own. */
    CHECK(count(&pdf, "/Subtype /Type0 ") >= 3 && count(&pdf, "/Subtype /CIDFontType2 ") >= 3 &&
          count(&pdf, "/FontFile2 ") == 3 && !count(&pdf, "/Type3"));
    CHECK(count(&pdf, "/Type /XObject /Subtype /Form"));
    bytes_free(&pdf);
    if (run("pdftotext -v > /dev/null 2>&1") != 0)
    {
        puts("SKIP searchable text: pdftotext is not available");
        return true;
    }
    char command[2048];
    snprintf(command, sizeof(command), "pdftotext -layout %s/searchable.pdf %s/searchable.txt",
             work, work);
    CHECK(run(command) == 0);
    char path[1024];
    snprintf(path, sizeof(path), "%s/searchable.txt", work);
    bytes text = {0};
    CHECK(read_file(path, &text));
    for (const char *const *want =
             (const char *const[]){"Naïve", "café", "Ωmega", "in bold", "italic", "Turned words",
                                   "Second page text", "Faded form words", NULL};
         *want; ++want)
    {
        if (!count(&text, *want))
        {
            fprintf(stderr, "missing from extraction: %s\n%.*s\n", *want, (int)text.length,
                    (const char *)text.data);
            return false;
        }
    }
    bytes_free(&text);
    puts("PASS searchable PDF: pdftotext reads Unicode, styles, transforms and pages");
    return true;
}

static uint64_t little_word(const unsigned char *p)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
    {
        value |= (uint64_t)p[i] << (8 * i);
    }
    return value;
}

/* The facts of the paint stream: OPEN and CLOSE balance on each page, in order. */
static bool scopes_balance_per_page(const bytes *facts, size_t pages, size_t opens)
{
    long open[8] = {0};
    size_t seen = 0;
    CHECK(pages <= 8);
    static const char *const names[] = {"<scope>", "</scope>"};
    for (size_t i = 0; i + 8 < facts->length; ++i)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            const size_t n = strlen(names[k]);
            if (i + n + 8 <= facts->length && !memcmp(facts->data + i, names[k], n) &&
                little_word(facts->data + i - 8) == n)
            {
                const uint64_t page = little_word(facts->data + i + n);
                CHECK(page < pages);
                open[page] += k ? -1 : 1;
                CHECK(open[page] >= 0);
                seen += !k;
            }
        }
    }
    for (size_t i = 0; i < pages; ++i)
    {
        CHECK(!open[i]);
    }
    CHECK(seen == opens);
    return true;
}

/* A transformed frame's lines paint inside its bracket; a figure's masked artwork, inserted among
 * a page's other masks by where layout placed it, keeps every mask's name right. */
static bool stream_structure_evidence(void)
{
    static const char source[] =
        "\\artwork(art){\\image(\"resources/"
        "fade.png\",x:0in,y:0in,width:1in)}\n"
        "\\artwork(plate){\\group(mask:art){" RECT_AT(
            "0in", "0in", "1in", "1in", "12", "34",
            "56") "}}\n"
                  "\\story(s,through:[main]){Opening paragraph.\n"
                  "\n"
                  "\\figure{\\group(width:1in,height:1in,alt:\"A plate\"){\\plate}\\caption{The "
                  "plate.}}\n"
                  "\n"
                  "Closing paragraph.}\n"
                  "\\story(u,through:[other]){Words in the turned frame.}\n" PAGE_OPEN
                  "\\group(mask:art){" RECT_AT(
                      "0in", "0in", "1in", "1in", "21", "22",
                      "23") "}\n"
                            "\\group(rotation:-90deg,origin:(x:1in,y:1in)){\n"
                            "\\frame(main,x:1in,y:1in,width:4in,height:6in)\n"
                            "}\n"
                            "\\group(mask:art){" RECT_AT(
                                "0in", "7in", "1in", "1in", "31", "32",
                                "33") "}\n"
                                      "}\n"
                                      "\\page(q,width:6in,height:9in){\n"
                                      "\\group(x:1in,y:0in){\n"
                                      "\\frame(other,x:1in,y:1in,width:4in,height:1in)\n"
                                      "}\n"
                                      "}\n";
    bytes facts = {0};
    CHECK(output_of(source, "stream", ".ltf", "", &facts));
    /* first, holder, plate's own scope around the figure, its mask group, last; turned. */
    CHECK(scopes_balance_per_page(&facts, 2, 6));
    bytes_free(&facts);
    bytes pdf = {0};
    CHECK(output_of(source, "stream", ".pdf", "", &pdf));
    CHECK(uncompressed_twin(source, "stream", ""));
    /* Three masks by now: first's, the figure's, last's. Each mask a form, each masked group too.
     */
    CHECK(count(&pdf, "/SMask << /Type /Mask /S /Alpha /G ") == 3);
    CHECK(count(&pdf, "/S /Transparency") == 6);
    for (size_t page = 0; page < 2; ++page)
    {
        const unsigned char *data;
        size_t length;
        CHECK(pdf_page_stream(&pdf, page, &data, &length) && balanced(data, length));
    }
    for (size_t form = 0; form < 6; ++form)
    {
        const unsigned char *data;
        size_t length;
        CHECK(pdf_form_stream(&pdf, form, &data, &length) && balanced(data, length));
    }
    bytes_free(&pdf);
    /* The standalone SVG holds one page: drop the second and read it by name. */
    static const char *const second = "\\page(q,";
    char one_page[4096];
    const char *cut = strstr(source, second);
    CHECK(cut && (size_t)(cut - source) < sizeof(one_page));
    memcpy(one_page, source, (size_t)(cut - source));
    one_page[cut - source] = 0;
    /* The second story still needs a place to be: keep it placed on this page's own frame. */
    char *story = strstr(one_page, "\\story(u,through:[other])");
    CHECK(story);
    char *story_end = strchr(story, '\n');
    CHECK(story_end);
    memmove(story, story_end + 1, strlen(story_end + 1) + 1);
    bytes svg = {0};
    CHECK(output_of(one_page, "stream-one", ".svg", "", &svg));
    /* Scopes balance as written. */
    CHECK(count(&svg, "<g data-scope=\"1\"") == count(&svg, "</g>"));
    /* Each name defined once, in stream order, each before the scope naming it. */
    for (unsigned ordinal = 1; ordinal <= 3; ++ordinal)
    {
        char def[64], use[64];
        snprintf(def, sizeof(def), "<mask id=\"litryn-mask-0_%u\"", ordinal);
        snprintf(use, sizeof(use), "mask=\"url(#litryn-mask-0_%u)\"", ordinal);
        CHECK(count(&svg, def) == 1 && count(&svg, use) == 1);
        CHECK(find_in(svg.data, svg.length, def) < find_in(svg.data, svg.length, use));
    }
    CHECK(!count(&svg, "litryn-mask-0_4"));
    /* The mask ordinals follow the page: first's before the text, last's after it, and the
     * figure's at its place among the lines. The rectangle after the text names the third. */
    const unsigned char *first_use =
        find_in(svg.data, svg.length, "mask=\"url(#litryn-mask-0_1)\"");
    const unsigned char *middle_use =
        find_in(svg.data, svg.length, "mask=\"url(#litryn-mask-0_2)\"");
    const unsigned char *last_use = find_in(svg.data, svg.length, "mask=\"url(#litryn-mask-0_3)\"");
    const unsigned char *fill_first = find_in(svg.data, svg.length, "#151617"); /* 21 22 23 */
    const unsigned char *fill_plate = find_in(svg.data, svg.length, "#0c2238"); /* 12 34 56 */
    const unsigned char *fill_last = find_in(svg.data, svg.length, "#1f2021");  /* 31 32 33 */
    CHECK(first_use && middle_use && last_use && fill_first && fill_plate && fill_last);
    CHECK(first_use < fill_first && fill_first < middle_use && middle_use < fill_plate &&
          fill_plate < last_use && last_use < fill_last);
    /* The turned frame: its bracket's matrix, and every glyph inside that bracket. */
    const unsigned char *turned = find_in(svg.data, svg.length, "transform=\"matrix(0.000000000 ");
    CHECK(turned);
    const unsigned char *glyph = find_in(svg.data, svg.length, "<use href=");
    CHECK(glyph && glyph > turned);
    /* Walk to the bracket's own end: every glyph on this page lies within it, the figure's
     * nested scopes included. */
    long depth = 1;
    const unsigned char *walk = turned;
    const unsigned char *const stop = svg.data + svg.length;
    for (; walk < stop && depth; ++walk)
    {
        if (walk + 3 < stop && !memcmp(walk, "<g ", 3))
        {
            ++depth;
        }
        else if (walk + 4 <= stop && !memcmp(walk, "</g>", 4))
        {
            --depth;
        }
    }
    CHECK(!depth);
    const size_t in_bracket = count_in(turned, (size_t)(walk - turned), "<use href=");
    CHECK(in_bracket > 0 && in_bracket == count(&svg, "<use href="));
    /* Nothing of the text sits after the bracket that holds it. */
    const unsigned char *after_text = fill_last;
    CHECK(!find_in(after_text, svg.length - (size_t)(after_text - svg.data), "<use href="));
    bytes_free(&svg);
    puts(
        "PASS paint stream: balance per page, frames inside brackets, mask ordinals with a figure");
    return true;
}

static bool command_line_evidence(void)
{
    /* Output participation is the document's (`non-printing:`), not a compile option: `--output`
     * is an unknown option like any other. */
    static const char source[] = PAGE_OPEN "}\n";
    CHECK(compile_as(source, "usage", ".pdf", "--output proof") == 2);
    CHECK(compile_as(source, "usage", ".pdf", "--output final") == 2);
    CHECK(compile_as(source, "usage", ".pdf", "") == 0);
    char command[2048];
    snprintf(command, sizeof(command), "'%s' compile --help > '%s/help.txt'", litryn, work);
    CHECK(run(command) == 0);
    char path[1024];
    snprintf(path, sizeof(path), "%s/help.txt", work);
    bytes help = {0};
    CHECK(read_file(path, &help));
    const bool usage = !count(&help, "--output") && count(&help, "--format") == 1 &&
                       count(&help, "--pdf-uncompressed") == 1;
    bytes_free(&help);
    CHECK(usage);
    /* The uncompressed switch is PDF's alone. */
    CHECK(compile_as(source, "usage-uncompressed", ".svg", "--pdf-uncompressed") == 2);
    bytes said = {0};
    snprintf(path, sizeof(path), "%s/usage-uncompressed.err", work);
    CHECK(read_file(path, &said));
    const bool refused = count(&said, "--pdf-uncompressed needs pdf output") == 1;
    bytes_free(&said);
    CHECK(refused);
    puts("PASS --output is an unknown option with the usage exit class; --pdf-uncompressed needs "
         "PDF");
    return true;
}

/* Binary PPM, as pdftoppm writes it. */
typedef struct image
{
    bytes raw;
    const unsigned char *pixels;
    size_t width, height;
} image;

static bool ppm_read(const char *path, image *out)
{
    CHECK(read_file(path, &out->raw));
    unsigned max = 0;
    int used = 0;
    CHECK(sscanf((const char *)out->raw.data, "P6 %zu %zu %u%n", &out->width, &out->height, &max,
                 &used) == 3 &&
          max == 255);
    out->pixels = out->raw.data + used + 1;
    CHECK((size_t)used + 1 + out->width * out->height * 3 == out->raw.length);
    return true;
}

static bool near_color(const image *m, size_t x, size_t y, int r, int g, int b, int tolerance)
{
    CHECK(x < m->width && y < m->height);
    const unsigned char *p = m->pixels + (y * m->width + x) * 3;
    if (abs(p[0] - r) > tolerance || abs(p[1] - g) > tolerance || abs(p[2] - b) > tolerance)
    {
        fprintf(stderr, "pixel (%zu,%zu) is %u %u %u, expected %d %d %d\n", x, y, p[0], p[1], p[2],
                r, g, b);
        return false;
    }
    return true;
}

static bool rendered_page(const char *pdf, unsigned page, image *out)
{
    char command[2048], path[1024];
    snprintf(command, sizeof(command), "pdftoppm -r 72 -singlefile -f %u -l %u '%s' '%s/page%u'",
             page, page, pdf, work, page);
    CHECK(run(command) == 0);
    snprintf(path, sizeof(path), "%s/page%u.ppm", work, page);
    return ppm_read(path, out);
}

/* Pure red pixels exist, and no black ones: the fill reached the glyph outlines. */
static bool colored_pixels(const char *pdf)
{
    image page;
    CHECK(rendered_page(pdf, 1, &page));
    size_t red = 0;
    size_t black = 0;
    for (size_t at = 0; at < page.width * page.height * 3; at += 3)
    {
        const unsigned char *p = page.pixels + at;
        red += p[0] > 240 && p[1] < 16 && p[2] < 16;
        black += p[0] < 16 && p[1] < 16 && p[2] < 16;
    }
    CHECK(red > 100 && !black);
    bytes_free(&page.raw);
    return true;
}

/* The bundled example, rendered at one pixel per point: what a reader actually sees. */
static bool rendered_evidence(void)
{
    if (run("command -v pdftoppm >/dev/null 2>&1"))
    {
        puts("SKIP rendered pixels: pdftoppm is not installed");
        return true;
    }
    char command[4096], pdf[1024];
    snprintf(pdf, sizeof(pdf), "%s/composition.pdf", work);
    snprintf(command, sizeof(command),
             "'%s' compile '%s/examples/composition.litryn' -o '%s' --font-dir "
             "'%s/dependencies/fonts/tinos'",
             litryn, root, pdf, root);
    CHECK(run(command) == 0);
    image groups = {0};
    CHECK(rendered_page(pdf, 2, &groups));
    CHECK(groups.width == 432 && groups.height == 648);
    /* veil: a (30,90,160) and b (200,90,40), together at 50% over white. */
    CHECK(near_color(&groups, 54, 54, 143, 173, 208, 3));   /* a alone. */
    CHECK(near_color(&groups, 180, 180, 228, 173, 148, 3)); /* b alone. */
    /* The overlap shows b, the top shape, blended once. A per-child alpha would give
     * (171, 131, 124) here: half of b over a half-blended a. */
    CHECK(near_color(&groups, 126, 126, 228, 173, 148, 3));
    /* Outside everything. */
    CHECK(near_color(&groups, 10, 10, 255, 255, 255, 0));
    /* masked: (20,120,80) through fade's left-to-right alpha, over white, across 3in. */
    const size_t mask_y = 342;                                  /* 4.75in */
    CHECK(near_color(&groups, 218, mask_y, 250, 250, 250, 8));  /* Almost nothing at the left. */
    CHECK(near_color(&groups, 324, mask_y, 138, 188, 168, 12)); /* Half at the middle. */
    CHECK(near_color(&groups, 429, mask_y, 24, 123, 84, 12));   /* Nearly all at the right. */
    bytes_free(&groups.raw);
    image crops = {0};
    CHECK(rendered_page(pdf, 1, &crops));
    /* porthole: a 2in circle centered at (1.5in, 6.75in). The box's corner is white; a point just
     * inside the left edge is image, and just outside it is white again. */
    const unsigned char *center = crops.pixels + ((size_t)(6.75 * 72) * crops.width + 108) * 3;
    CHECK(center[0] != 255 || center[1] != 255 || center[2] != 255);
    CHECK(near_color(&crops, 40, 418, 255, 255, 255, 0)); /* (0.55in, 5.8in), the corner. */
    CHECK(near_color(&crops, 34, 486, 255, 255, 255, 0)); /* Left of the circle's edge. */
    const unsigned char *inside = crops.pixels + (486 * crops.width + 38) * 3;
    CHECK(inside[0] != 255 || inside[1] != 255 || inside[2] != 255);
    bytes_free(&crops.raw);
    /* The flow's band is one decoration, across the page. */
    image shared = {0};
    CHECK(rendered_page(pdf, 4, &shared));
    CHECK(near_color(&shared, 216, 20, 228, 236, 244, 2));
    CHECK(near_color(&shared, 360, 22, 228, 236, 244, 2));
    bytes_free(&shared.raw);
    puts("PASS rendered pixels: group opacity, a clip edge, a mask, and a decoration");
    return true;
}

#include "test_pdf_reading.h"

/* A long stretch of another language is one Span, in however many chunks its paragraph is realized
 * (PUBLISHING, `part_before`), and the maths in it is read there; a link in it parts it. */
static bool long_span_evidence(void)
{
    enum
    {
        WORDS = 150
    };

    static const char open[] = "\\paginate(t){One \\format(language: fr){";
    static const char word[] = "mot \\(x\\) \\emph{long} ";
    static const char close[] = "\\link(\"https://example.org\"){fin}.} two.}\n";
    char source[sizeof(open) + WORDS * sizeof(word) + sizeof(close)];
    size_t length = 0;
    memcpy(source, open, sizeof(open));
    length += sizeof(open) - 1;
    for (size_t i = 0; i < WORDS; ++i, length += sizeof(word) - 1)
    {
        memcpy(source + length, word, sizeof(word));
    }
    memcpy(source + length, close, sizeof(close));
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    bytes pdf = {0};
    CHECK(output_of(source, "long-span", ".pdf", extra, &pdf));
    /* The words before the link, those in it and the point after it. */
    CHECK(count(&pdf, "/S /Span ") == 3 && count(&pdf, "/S /Span /P ") == 3);
    CHECK(count(&pdf, "/Lang (fr) ") == 3 && count(&pdf, "/S /Link ") == 1);
    const unsigned char *first = find_in(pdf.data, pdf.length, "/S /Formula /P ");
    CHECK(first);
    char formula[64] = {0};
    for (size_t i = 0; i + 1 < sizeof(formula) && first[i] != 'R'; ++i)
    {
        formula[i] = (char)first[i];
    }
    CHECK(count(&pdf, "/S /Formula ") == WORDS && count(&pdf, formula) == WORDS);
    bytes_free(&pdf);
    puts("PASS a long stretch of another language is one Span");
    return true;
}

/* A page of 17,000 graphics, past the former 16,384 paint records, renders to SVG and PDF
 * (DEVELOPMENT "No artificial limits"): two cases, each composing the page once (each alone in a
 * ctest shard). */
/* A page break after a page written in a paginate's text (LANGUAGE §4 rule 3, §7): with a binding,
 * sizing composes once more to settle the written page's place, and that pass, which fits all the
 * text, keeps the pages it uses: one, the written page, two, as without a binding. */
static bool written_page_break_evidence(void)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/tests/fixtures/break-settling.litryn", root);
    bytes source = {0};
    CHECK(read_file(path, &source));
    const char *binding = strstr((const char *)source.data, ", binding: left");
    CHECK(binding);
    char unbound[2048];
    const size_t before = (size_t)(binding - (const char *)source.data);
    CHECK(source.length < sizeof(unbound));
    snprintf(unbound, sizeof(unbound), "%.*s%s", (int)before, (const char *)source.data,
             binding + strlen(", binding: left"));
    bytes sided = {0}, plain = {0};
    CHECK(output_of((const char *)source.data, "break-settling", ".pdf", "", &sided));
    CHECK(output_of(unbound, "break-settling-unbound", ".pdf", "", &plain));
    bytes_free(&source);
    CHECK(count(&sided, "/Type /Page /") == 3 && count(&plain, "/Type /Page /") == 3);
    bytes_free(&sided);
    bytes_free(&plain);
    if (run("pdftotext -v > /dev/null 2>&1") != 0)
    {
        puts("SKIP written page break text: pdftotext is not available");
        return true;
    }
    static const char *const pages[] = {"Second paragraph", "Inserted", "Two"};
    for (size_t page = 0; page < 3; ++page)
    {
        char command[2048];
        snprintf(command, sizeof(command),
                 "pdftotext -f %zu -l %zu %s/break-settling.pdf %s/break-settling-%zu.txt",
                 page + 1, page + 1, work, work, page + 1);
        CHECK(run(command) == 0);
        snprintf(path, sizeof(path), "%s/break-settling-%zu.txt", work, page + 1);
        bytes text = {0};
        CHECK(read_file(path, &text));
        CHECK(count(&text, pages[page]));
        bytes_free(&text);
    }
    return true;
}

static bool many_records_output(const char *ext, bytes *out)
{
    const size_t objects = 17000;
    const size_t capacity = objects * 110 + 128;
    char *text = malloc(capacity);
    CHECK(text);
    size_t at = (size_t)snprintf(text, capacity, "\\page(p,width:8in,height:9in){\n");
    for (size_t i = 0; i < objects; ++i)
    {
        at += (size_t)snprintf(text + at, capacity - at,
                               "\\rectangle(x:%zuin,y:1in,width:1in,height:1in,"
                               "fill:(r:1,g:2,b:3))\n",
                               i % 7);
    }
    snprintf(text + at, capacity - at, "}\n");
    const bool rendered = output_of(text, "many-records", ext, "", out);
    free(text);
    return rendered;
}

static bool many_records_svg(void)
{
    bytes svg = {0};
    CHECK(many_records_output(".svg", &svg));
    CHECK(count(&svg, "<rect") + count(&svg, "<path") >= 17000);
    bytes_free(&svg);
    return true;
}

static bool many_records_pdf(void)
{
    bytes pdf = {0};
    CHECK(many_records_output(".pdf", &pdf));
    CHECK(pdf.length > 0);
    bytes_free(&pdf);
    return true;
}

/* A story of 10,001 paragraphs, past the former 10,000, composes (DEVELOPMENT "No artificial
 * limits"). */
static bool many_paragraphs_evidence(void)
{
    const size_t paragraphs = 10001;
    const size_t capacity = paragraphs * 16 + 128;
    char *text = malloc(capacity);
    CHECK(text);
    size_t at = (size_t)snprintf(text, capacity, "\\paginate(r,width:6in,height:9in){\n");
    for (size_t i = 0; i < paragraphs; ++i)
    {
        at += (size_t)snprintf(text + at, capacity - at, "P%zu.\n\n", i);
    }
    snprintf(text + at, capacity - at, "}\n");
    const int status = compile_as(text, "many-paragraphs", ".ltf", "");
    free(text);
    CHECK(status == 0);
    return true;
}

/* 1,001 evaluated command calls, past the former 1,000 a document could make, compose; each call
 * keeps its own bounds (DEVELOPMENT "No artificial limits"). */
static bool many_calls_evidence(void)
{
    static const char head[] = "\\command(aside, takes: inline){ return body }\n"
                               "\\paginate(r){\n";
    const size_t calls = 1001;
    const size_t capacity = sizeof(head) + calls * 32 + 64;
    char *text = malloc(capacity);
    CHECK(text);
    size_t at = (size_t)snprintf(text, capacity, "%s", head);
    for (size_t i = 0; i < calls; ++i)
    {
        at += (size_t)snprintf(text + at, capacity - at, "P\\aside{%zu}.\n\n", i);
    }
    snprintf(text + at, capacity - at, "}\n");
    const int status = compile_as(text, "many-calls", ".ltf", "--evaluate");
    free(text);
    CHECK(status == 0);
    return true;
}

/* The operands of every `op` in a content stream, in order: up to `count` numbers each. */
static size_t operands_of(const unsigned char *data, size_t length, const char *op, size_t count,
                          double (*out)[6], size_t max)
{
    double recent[6] = {0};
    size_t seen = 0, found = 0;
    const size_t n = strlen(op);
    for (size_t i = 0; i < length;)
    {
        while (i < length && (data[i] == ' ' || data[i] == '\n' || data[i] == '\r'))
        {
            ++i;
        }
        size_t end = i;
        while (end < length && data[end] != ' ' && data[end] != '\n' && data[end] != '\r')
        {
            ++end;
        }
        if (end == i)
        {
            break;
        }
        char token[64] = {0};
        memcpy(token, data + i, end - i < sizeof(token) - 1 ? end - i : sizeof(token) - 1);
        char *rest = NULL;
        const double value = strtod(token, &rest);
        if (rest != token && !*rest)
        {
            memmove(recent, recent + 1, sizeof(double) * 5);
            recent[5] = value;
            ++seen;
        }
        else
        {
            if (end - i == n && !memcmp(data + i, op, n) && seen >= count && found < max)
            {
                memcpy(out[found++], recent + 6 - count, sizeof(double) * count);
            }
            seen = 0;
        }
        i = end;
    }
    return found;
}

/* left * right, right first, as PDF's `cm` and SVG's nested transforms compose. */
static void compose(const double left[6], const double right[6], double out[6])
{
    const double r[6] = {left[0] * right[0] + left[2] * right[1],
                         left[1] * right[0] + left[3] * right[1],
                         left[0] * right[2] + left[2] * right[3],
                         left[1] * right[2] + left[3] * right[3],
                         left[0] * right[4] + left[2] * right[5] + left[4],
                         left[1] * right[4] + left[3] * right[5] + left[5]};
    memcpy(out, r, sizeof(r));
}

static bool near(double a, double b)
{
    return a - b < 1e-6 && b - a < 1e-6;
}

/* A group's fit (LANGUAGE §5) paints where the same placement written out does, Fit once's
 * spelling: the river picture is 640 by 400 pixels, so 3.2in wide is 2in tall, and covering a 2in
 * by 1.5in box scales it by 3/4 and centres it, 0.2in left. The written-out one is three inches
 * right of the other, clipped by its own group's box. A stretched graphic fills its box. */
static bool group_fit_evidence(void)
{
    static const char source[] =
        PAGE_OPEN "\\group(x:0.5in,y:1in,width:2in,height:1.5in,fit:cover,clip:bounds){\n"
                  "\\image(\"resources/river.png\",x:0in,y:0in,width:3.2in)\n"
                  "}\n"
                  "\\group(x:3.5in,y:1in,width:2in,height:1.5in,clip:bounds){\n"
                  "\\image(\"resources/river.png\",x:-0.2in,y:0in,width:2.4in)\n"
                  "}\n"
                  "\\group(x:0.5in,y:4in,width:2in,height:1in,fit:stretch){\n" RECT_AT(
                      "1in", "1in", "1in", "1in", "200", "20", "20") "}\n}\n";
    bytes pdf = {0};
    CHECK(output_of(source, "fit", ".pdf", "", &pdf));
    const unsigned char *data;
    size_t length;
    CHECK(pdf_page_stream(&pdf, 0, &data, &length) && balanced(data, length));
    /* The page's map; the group, its fit and its image; the other group and its image; the
     * stretch and its fit. */
    double cm[9][6];
    CHECK(operands_of(data, length, "cm", 6, cm, 9) == 8);
    double fitted[6];
    compose(cm[1], cm[2], fitted);
    compose(fitted, cm[3], fitted);
    double written[6];
    compose(cm[4], cm[5], written);
    const double own[6] = {written[0], written[1],     written[2],
                           written[3], written[4] - 3, written[5]};
    for (size_t k = 0; k < 6; ++k)
    {
        if (!near(fitted[k], own[k]))
        {
            fprintf(stderr, "fit coefficient %zu: %.9f, written out %.9f\n", k, fitted[k], own[k]);
            return false;
        }
    }
    CHECK(near(own[0], 2.4) && near(own[3], -1.5) && near(own[4], 0.3) && near(own[5], 2.5));
    /* Each box clip, through its group's own map only: the same box, three inches apart. */
    double at[4][6];
    CHECK(operands_of(data, length, "m", 2, at, 4) == 2);
    double corner[8][6];
    CHECK(operands_of(data, length, "l", 2, corner, 8) == 6);
    CHECK(near(cm[1][4] + at[0][0], cm[4][4] + at[1][0] - 3) &&
          near(cm[1][5] + at[0][1], cm[4][5] + at[1][1]) &&
          near(corner[1][0] - at[0][0], corner[4][0] - at[1][0]) &&
          near(corner[1][1] - at[0][1], corner[4][1] - at[1][1]));
    /* Stretched: the 1in square at (1in, 1in) fills the 2in by 1in box at (0.5in, 4in). */
    double stretched[6];
    compose(cm[6], cm[7], stretched);
    CHECK(near(stretched[0], 2) && near(stretched[3], 1) &&
          near(stretched[0] + stretched[4], 0.5) && near(stretched[3] + stretched[5], 4));
    bytes_free(&pdf);
    /* SVG carries the same two maps, the fit inside the clip. */
    bytes svg = {0};
    CHECK(output_of(source, "fit", ".svg", "", &svg));
    const char *outer = strstr((const char *)svg.data, "clip-path=\"url(#litryn-clip-");
    CHECK(outer);
    CHECK(strstr((const char *)svg.data,
                 "<g data-scope=\"1\" transform=\"matrix(1.000000000 0.000000000 0.000000000 "
                 "1.000000000 0.500000000 1.000000000)\" clip-path=\"url(#litryn-clip-0_1)\"><g "
                 "data-scope=\"1\" transform=\"matrix(0.750000000 0.000000000 0.000000000 "
                 "0.750000000 -0.200000000 0.000000000)\"><svg data-image="));
    CHECK(strstr((const char *)svg.data, "<image x=\"0.000000000\" y=\"0.000000000\" "
                                         "width=\"3.200000000\" height=\"2.000000000\""));
    CHECK(strstr((const char *)svg.data, "<image x=\"-0.200000000\" y=\"0.000000000\" "
                                         "width=\"2.400000000\" height=\"1.500000000\""));
    CHECK(
        strstr((const char *)svg.data,
               "<clipPath id=\"litryn-clip-0_1\"><path d=\"M 0.000000000 0.000000000 L "
               "2.000000000 0.000000000 L 2.000000000 1.500000000 L 0.000000000 1.500000000 Z\""));
    bytes_free(&svg);
    /* A frame under fit composes as it would unfitted: the same glyphs at the same places in its
     * own coordinates, only the scope's map differs. */
    static const char text[] = "\\story(s,through:[f]){Words in the fitted frame, enough of "
                               "them to wrap onto several lines here.}\n" PAGE_OPEN
                               "\\group(x:1in,y:1in%s){\\frame(f,x:0in,y:0in,width:3in,"
                               "height:2in)}\n}\n";
    char spelled[2][1024];
    snprintf(spelled[0], sizeof(spelled[0]), text, ",width:2in,height:1in,fit:stretch");
    snprintf(spelled[1], sizeof(spelled[1]), text, "");
    bytes drawn[2] = {{0}};
    CHECK(output_of(spelled[0], "fit-text", ".svg", "", &drawn[0]));
    CHECK(output_of(spelled[1], "plain-text", ".svg", "", &drawn[1]));
    const char *first[2];
    const char *last[2];
    for (size_t k = 0; k < 2; ++k)
    {
        first[k] = strstr((const char *)drawn[k].data, "<use ");
        CHECK(first[k]);
        const char *after = first[k];
        for (const char *next = after; next; next = strstr(next + 1, "<use "))
        {
            after = next;
        }
        last[k] = strchr(after, '>');
        CHECK(last[k]);
    }
    CHECK(count(&drawn[0], "<use ") > 20 && count(&drawn[0], "<use ") == count(&drawn[1], "<use "));
    CHECK(last[0] - first[0] == last[1] - first[1] &&
          !memcmp(first[0], first[1], (size_t)(last[0] - first[0])));
    CHECK(strstr((const char *)drawn[0].data,
                 "transform=\"matrix(0.666666667 0.000000000 0.000000000 0.500000000 0.000000000 "
                 "0.000000000)\""));
    bytes_free(&drawn[0]);
    bytes_free(&drawn[1]);
    puts("PASS group fit: placed as an image's own fit, its clip the box, its text unchanged");
    return true;
}

/* Where an SVG's shapes or its glyphs stand on its page, `each` the opening of their tag: the first
 * point of an outline or a glyph's origin, through every scope round it. */
static bool standing(const bytes *svg, const char *each, double (*out)[2], size_t room,
                     size_t *count)
{
    double scopes[20][6] = {{1, 0, 0, 1, 0, 0}};
    size_t open = 0;
    *count = 0;
    for (const char *at = (const char *)svg->data; (at = strchr(at, '<')) != NULL; ++at)
    {
        const char *close = strchr(at, '>');
        CHECK(close);
        const char *matrix = strstr(at, "matrix(");
        double own[6] = {1, 0, 0, 1, 0, 0};
        if (matrix && matrix < close)
        {
            CHECK(sscanf(matrix, "matrix(%lf %lf %lf %lf %lf %lf)", &own[0], &own[1], &own[2],
                         &own[3], &own[4], &own[5]) == 6);
        }
        if (!strncmp(at, "</g>", 4))
        {
            CHECK(open);
            --open;
        }
        else if (!strncmp(at, "<g ", 3))
        {
            CHECK(open + 1 < sizeof(scopes) / sizeof(*scopes));
            compose(scopes[open], own, scopes[open + 1]);
            ++open;
        }
        else if (!strncmp(at, each, strlen(each)))
        {
            double point[6] = {1, 0, 0, 1, own[4], own[5]}, placed[6];
            const char *outline = strstr(at, " d=\"M ");
            CHECK(!outline || outline > close ||
                  sscanf(outline, " d=\"M %lf %lf", &point[4], &point[5]) == 2);
            compose(scopes[open], point, placed);
            CHECK(*count < room);
            memcpy(out[(*count)++], placed + 4, sizeof(*out));
        }
    }
    CHECK(!open);
    return true;
}

/* A group in an artwork arranges its frames as one on a page does (LANGUAGE §5): each frame's own
 * paint and its words stand in its cell, where the artwork is placed and as a figure in text. */
static bool arranged_frames_in_artworks(void)
{
    static const char *const groups[] = {"arrange:row", "arrange:column", "arrange:grid,columns:2",
                                         "arrange:row,rotation:20deg",
                                         "width:3in,height:1in,fit:contain,arrange:row"};
    /* What stands before the group and after it. */
    static const char *const uses[][2] = {
        {"\\page(p,width:7in,height:7in){\\group(x:1in,y:1in){", "}}\n"},
        {"\\artwork(flow){", "}\n\\page(p,width:7in,height:7in){\\flow(x:1in,y:1in)}\n"},
        {"\\artwork(flow){",
         "}\n\\paginate(p,width:7in,height:7in,margin:1in){\\figure{\\flow}}\n"}};
    for (size_t g = 0; g < sizeof(groups) / sizeof(*groups); ++g)
    {
        char group[512];
        snprintf(group, sizeof(group),
                 "\\group(%s,gap:0.25in){"
                 "\\frame(width:1in,height:0.5in,fill:(r:1,g:2,b:3)){Read}"
                 "\\frame(width:1in,height:0.75in,fill:(r:1,g:2,b:3)){Check}"
                 "\\frame(width:1.5in,height:0.5in,fill:(r:1,g:2,b:3)){Send}}",
                 groups[g]);
        double box[3][3][2], glyph[3][13][2];
        for (size_t u = 0; u < 3; ++u)
        {
            char source[1024], name[32];
            snprintf(source, sizeof(source), "%s%s%s", uses[u][0], group, uses[u][1]);
            snprintf(name, sizeof(name), "arranged-%zu-%zu", g, u);
            bytes svg = {0};
            size_t boxes = 0, glyphs = 0;
            CHECK(output_of(source, name, ".svg", "", &svg));
            CHECK(standing(&svg, "<path data-graphic=", box[u], 3, &boxes) && boxes == 3);
            CHECK(standing(&svg, "<use href=\"#g", glyph[u], 13, &glyphs) && glyphs == 13);
            bytes_free(&svg);
            /* A figure stands where its column puts it: seen from its first box. */
            for (size_t axis = 0; axis < 2; ++axis)
            {
                const double moved = u == 2 ? box[2][0][axis] - box[0][0][axis] : 0;
                for (size_t k = 0; k < boxes; ++k)
                {
                    CHECK(near(box[u][k][axis] - moved, box[0][k][axis]));
                }
                for (size_t k = 0; k < glyphs; ++k)
                {
                    CHECK(near(glyph[u][k][axis] - moved, glyph[0][k][axis]));
                }
            }
        }
        CHECK(!near(box[0][0][0], box[0][1][0]) || !near(box[0][0][1], box[0][1][1]));
    }
    puts("PASS arranged frames in an artwork: boxes and words in their cells, on a page and in "
         "text, as the page's own group's");
    return true;
}

/* What a form's content stream paints (PDF 1.7 8.5): the box of its path's control points, and
 * the stroke state its S uses, its width, cap and join, miter limit 10 unless set. */
typedef struct form_paint
{
    double box[4];
    size_t points, segments;
    bool closed;
    double width, miter;
    int cap, join;
} form_paint;

static void form_paint_point(form_paint *p, double x, double y)
{
    p->box[0] = !p->points || x < p->box[0] ? x : p->box[0];
    p->box[1] = !p->points || y < p->box[1] ? y : p->box[1];
    p->box[2] = !p->points || x > p->box[2] ? x : p->box[2];
    p->box[3] = !p->points || y > p->box[3] ? y : p->box[3];
    ++p->points;
}

static void form_paint_read(const unsigned char *data, size_t length, form_paint *p)
{
    *p = (form_paint){.miter = 10};
    double recent[6] = {0};
    for (size_t i = 0; i < length;)
    {
        size_t end = i;
        while (end < length && !strchr(" \n\r[]", data[end]))
        {
            ++end;
        }
        if (end == i)
        {
            ++i;
            continue;
        }
        char token[64] = {0};
        memcpy(token, data + i, end - i < sizeof(token) - 1 ? end - i : sizeof(token) - 1);
        i = end;
        char *rest = NULL;
        const double value = strtod(token, &rest);
        if (rest != token && !*rest)
        {
            memmove(recent, recent + 1, sizeof(double) * 5);
            recent[5] = value;
            continue;
        }
        if (!strcmp(token, "m") || !strcmp(token, "l"))
        {
            form_paint_point(p, recent[4], recent[5]);
            p->segments = *token == 'm' ? 0 : p->segments + 1;
        }
        else if (!strcmp(token, "c"))
        {
            for (size_t k = 0; k < 6; k += 2)
            {
                form_paint_point(p, recent[k], recent[k + 1]);
            }
            ++p->segments;
        }
        p->closed |= !strcmp(token, "h");
        p->width = !strcmp(token, "w") ? recent[5] : p->width;
        p->cap = !strcmp(token, "J") ? (int)recent[5] : p->cap;
        p->join = !strcmp(token, "j") ? (int)recent[5] : p->join;
        p->miter = !strcmp(token, "M") ? recent[5] : p->miter;
    }
}

/* Whether `box` holds a form's paint with the same room on every side, `room` or one of `rooms`
 * when `room` is zero (a glyph's, an em of its face), after rounding outward to multiples of
 * `step`. The paint reaches past its path by the stroke's reach (PDF 1.7 8.4.3): half its width,
 * times the miter limit at mitred joins (a path of more than one segment) and the square root of
 * two at a projecting square cap's corners; a fill by nothing. */
static bool form_box_fits(const double box[4], const form_paint *p, bool stroked, double room,
                          double step)
{
    if (!p->points)
    {
        CHECK(box[0] == 0 && box[1] == 0 && box[2] == 0 && box[3] == 0);
        return true;
    }
    double times = stroked && p->cap == 2 ? sqrt(2.0) : 1;
    if (stroked && !p->join && (p->segments > 1 || p->closed) && p->miter > times)
    {
        times = p->miter;
    }
    const double reach = stroked ? p->width / 2 * times : 0, slack = 1e-6;
    if (room == 0)
    {
        /* A glyph's em: Tinos's 2048 units or STIX Two Math's 1000. */
        room = p->box[0] - reach - box[0] >= 2048 - slack ? 2048 : 1000;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const double below = p->box[k] - reach - box[k], above = box[k + 2] - p->box[k + 2] - reach;
        CHECK(below >= room - slack && below < room + step + slack);
        CHECK(above >= room - slack && above < room + step + slack);
    }
    return true;
}

/* The four numbers after `key` in `data`. */
static bool four_after(const unsigned char *data, size_t length, const char *key, double out[4])
{
    const unsigned char *at = find_in(data, length, key);
    CHECK(at);
    const char *p = (const char *)at + strlen(key);
    for (size_t k = 0; k < 4; ++k)
    {
        char *rest = NULL;
        out[k] = strtod(p, &rest);
        CHECK(rest != p);
        p = rest;
    }
    return true;
}

/* An object in text with a wrap stays where it was found when its own jump sends its line on
 * (LANGUAGE "Objects in text"): painted once, on that page, a Figure boxed there and read between
 * the text before it and the text it stands by, which the next page holds. Written in a line, its
 * U+FFFC is read on that next page. */
static bool objects_past_their_line(void)
{
    static const struct
    {
        unsigned line;
        bool in_line;
        const char *call;
        double box[4];
    } cases[] = {
        {21,
         false,
         "\\group(anchor: top, align: start, wrap: jump, alt: \"Kept\"){\\slab}",
         {36, 252, 126, 306}},
        {22,
         false,
         "\\group(anchor: free, x: 1in, y: -1in, wrap: jump, alt: \"Kept\"){\\slab}",
         {108, 72, 198, 126}},
        {22,
         true,
         "\\group(anchor: free, x: 1in, y: -1in, wrap: jump, alt: \"Kept\"){\\slab}",
         {108, 72, 198, 126}},
    };

    static const char fill[] = ".784313725 .235294118 .078431373 rg";
    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char source[4096];
        size_t n = (size_t)snprintf(
            source, sizeof(source), "%s",
            "\\document(font-size: 10pt, leading: 12pt, space-after: 0pt)\n"
            "\\artwork(slab){\\rectangle(width: 1.25in, height: 0.75in, fill: (r: 200, g: 60, "
            "b: 20))}\n"
            "\\paginate(main, width: 5in, height: 4.75in, margin: 0.5in){");
        for (unsigned line = 1; line < 30; ++line)
        {
            const bool here = line == cases[k].line;
            n += (size_t)snprintf(source + n, sizeof(source) - n, "%s%sLine %s%u.%s",
                                  here && !cases[k].in_line ? cases[k].call : "",
                                  here && !cases[k].in_line ? "\n\n" : "",
                                  here && cases[k].in_line ? cases[k].call : "", line,
                                  line + 1 < 30 ? "\n\n" : "}\n");
        }
        bytes pdf = {0};
        CHECK(output_of(source, "past-its-line", ".pdf", "", &pdf));
        CHECK(count(&pdf, "/Type /Page ") == 2 && count(&pdf, "/S /Figure") == 1);
        double box[4];
        CHECK(four_after(pdf.data, pdf.length, "/O /Layout /BBox [", box));
        for (size_t i = 0; i < 4; ++i)
        {
            CHECK(fabs(box[i] - cases[k].box[i]) < 0.001);
        }
        const unsigned char *pages[2];
        size_t lengths[2];
        for (size_t page = 0; page < 2; ++page)
        {
            CHECK(pdf_page_stream(&pdf, page, &pages[page], &lengths[page]));
        }
        CHECK(count_in(pages[0], lengths[0], fill) == 1 && !count_in(pages[1], lengths[1], fill));
        CHECK(count_in(pages[0], lengths[0], "/Figure << /MCID") == 1 &&
              count_in(pages[1], lengths[1], "/Figure << /MCID") == (cases[k].in_line ? 1u : 0u));
        bytes_free(&pdf);
        if (tool_available("pdfinfo", "pdfinfo -v"))
        {
            char before[16], after[16];
            snprintf(before, sizeof(before), "\"Line %u.\"", cases[k].line - 1);
            snprintf(after, sizeof(after), cases[k].in_line ? "\"%u.\"" : "\"Line %u.\"",
                     cases[k].line);
            bytes report = {0};
            CHECK(tool_read("pdfinfo", "-struct-text", "past-its-line", &report));
            CHECK(
                in_order(&report, (const char *const[]){before, "Figure [\"Kept\"]", after, NULL}));
            bytes_free(&report);
        }
    }
    puts("PASS an object whose own jump sends its line to the next page: painted, boxed and read "
         "where it stands, before its text; its U+FFFC read in its line");
    return true;
}

/* What a text's objects paint, each a colour of its own: once each inside groups with a shadow
 * inside one another, whose shadows cover them; and in a table's repeated header row the one in
 * its line on every page, a free one and a margin note by the written row only (LANGUAGE "Objects
 * in text"). */
static bool objects_painted_once(void)
{
    static const char *const fills[] = {".784313725 .235294118 .078431373 rg",
                                        ".078431373 .235294118 .784313725 rg",
                                        ".078431373 .62745098 .078431373 rg"};
#define OBJECT_COLOURS \
    "\\document(font-size: 10pt, leading: 12pt, space-after: 0pt)\n" \
    "\\artwork(slab){\\rectangle(width: 0.2in, height: 0.1in, fill: (r: 200, g: 60, b: 20))}\n" \
    "\\artwork(mark){\\rectangle(width: 0.2in, height: 0.1in, fill: (r: 20, g: 60, b: 200))}\n" \
    "\\artwork(note){\\rectangle(width: 0.2in, height: 0.1in, fill: (r: 20, g: 160, b: 20))}\n"
#define SHADED(body) \
    "\\group(shadow: (paint: black, offset: (x: 2pt, y: 2pt), blur: 3pt)){" body "}"
    static const char shaded[] = OBJECT_COLOURS "\\page(p, width: 5in, height: 5in){" SHADED(SHADED(
        "\\frame(f, x: 0.5in, y: 0.5in, width: 4in, height: 4in)")) "}\n\\story(s, through: "
                                                                    "[f]){Words "
                                                                    "before.\n\n\\note(anchor: "
                                                                    "above)\n\nWords after, and "
                                                                    "\\slab in a "
                                                                    "line.\n\n\\mark(anchor: free, "
                                                                    "x: 2in, y: 0.5in)\n\nThe "
                                                                    "end.}\n";
    bytes pdf = {0};
    CHECK(output_of(shaded, "shaded-twice", ".pdf", "", &pdf));
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(count(&pdf, fills[i]) == 1);
    }
    bytes_free(&pdf);
#undef SHADED
    char table[4096];
    size_t n = (size_t)snprintf(
        table, sizeof(table), "%s",
        OBJECT_COLOURS
        "\\paginate(main, width: 5in, height: 3in, margin: 0.5in){"
        "\\table(header-rows: 1){\n\\row{In \\slab line | Free \\mark(anchor: free, x: "
        "0.5in, y: 0in) here | Side \\note(anchor: outside)note}\n");
#undef OBJECT_COLOURS
    for (unsigned row = 1; row < 25; ++row)
    {
        n += (size_t)snprintf(table + n, sizeof(table) - n, "\\row{Row %u | b | c}\n%s", row,
                              row + 1 < 25 ? "" : "}}\n");
    }
    CHECK(output_of(table, "repeated-objects", ".pdf", "", &pdf));
    const size_t pages = count(&pdf, "/Type /Page ");
    CHECK(pages > 2 && count(&pdf, fills[0]) == pages && count(&pdf, fills[1]) == 1 &&
          count(&pdf, fills[2]) == 1);
    bytes_free(&pdf);
    puts("PASS a text's objects paint once under shadows inside one another, and in repeated table "
         "rows the one in its line on every page, a free one and a margin note where written");
    return true;
}

/* The map in force where a page's content draws resource `name` (`/f2 Do`, `/gs1 gs`): its cm's
 * composed through q and Q, in points. */
static bool map_at(const unsigned char *data, size_t length, const char *name, double out[6])
{
    double stack[64][6] = {{1, 0, 0, 1, 0, 0}}, recent[6] = {0};
    size_t depth = 0;
    const size_t n = strlen(name);
    for (size_t i = 0; i < length;)
    {
        size_t end = i;
        while (end < length && !strchr(" \n\r", data[end]))
        {
            ++end;
        }
        if (end == i)
        {
            ++i;
            continue;
        }
        char token[64] = {0};
        memcpy(token, data + i, end - i < sizeof(token) - 1 ? end - i : sizeof(token) - 1);
        if (end - i == n && !memcmp(data + i, name, n))
        {
            memcpy(out, stack[depth], sizeof(stack[depth]));
            return true;
        }
        i = end;
        char *rest = NULL;
        const double value = strtod(token, &rest);
        if (rest != token && !*rest)
        {
            memmove(recent, recent + 1, sizeof(double) * 5);
            recent[5] = value;
        }
        else if (!strcmp(token, "q"))
        {
            CHECK(depth + 1 < 64);
            memcpy(stack[depth + 1], stack[depth], sizeof(stack[depth]));
            ++depth;
        }
        else if (!strcmp(token, "Q"))
        {
            CHECK(depth);
            --depth;
        }
        else if (!strcmp(token, "cm"))
        {
            compose(stack[depth], recent, stack[depth]);
        }
    }
    return false;
}

/* Whether a transparency group's or mask's `box` is the media box, `media` in points, and an inch
 * around it, mapped back through `map` and rounded outward to thousandths: nothing beyond the
 * media shows. */
static bool form_box_is_media(const double box[4], const double map[6], const double media[4])
{
    const double det = map[0] * map[3] - map[1] * map[2];
    CHECK(det != 0);
    const double room[4] = {media[0] - 72, media[1] - 72, media[2] + 72, media[3] + 72};
    double least[2] = {INFINITY, INFINITY}, most[2] = {-INFINITY, -INFINITY};
    for (size_t k = 0; k < 4; ++k)
    {
        const double x = room[k & 1 ? 2 : 0] - map[4], y = room[k & 2 ? 3 : 1] - map[5];
        const double back[2] = {(map[3] * x - map[2] * y) / det, (map[0] * y - map[1] * x) / det};
        for (size_t c = 0; c < 2; ++c)
        {
            least[c] = back[c] < least[c] ? back[c] : least[c];
            most[c] = back[c] > most[c] ? back[c] : most[c];
        }
    }
    for (size_t c = 0; c < 2; ++c)
    {
        CHECK(box[c] <= least[c] + 1e-6 && box[c] > least[c] - 0.001 - 1e-6);
        CHECK(box[c + 2] >= most[c] - 1e-6 && box[c + 2] < most[c] + 0.001 + 1e-6);
    }
    return true;
}

/* Every form's /BBox bounds what it paints, so a reader that clips to it in device space (pdf.js
 * does) keeps the clip near the form's own size at any zoom, and leaves room past the ink so an
 * antialiased clip edge changes no pixel. A gradient stroke's path (a line, a square-capped line,
 * a mitred outline) lies in its box, its control box plus the stroke's reach and an inch. A
 * transparency group's and a mask's box is the page's media box and an inch around it in the
 * group's space: a moved group's and a turned and scaled masked group's, its mask's the same, and
 * SVG's region for that mask too. Glyphs, maths among them, are text in fonts: no form. */
static bool form_bounds_evidence(void)
{
    static const char source[] =
        "\\let(sky:\\linear-gradient([(r:255,g:0,b:0),(r:0,g:0,b:255)],angle:30deg))\n"
        "\\artwork(art){\\rectangle(width:1in,height:0.5in,fill:(r:0,g:0,b:0))}\n"
        "\\paginate(t,width:6in,height:9in,margin:1in){Sums \\(x = \\sqrt{a^2 + b^2} + "
        "\\sum_{i=1}^{n} i\\) and \\(\\int_0^1 f\\,dx\\) set.}\n" PAGE_OPEN
        "\\line(x:0.5in,y:1.75in,to:(x:3in,y:0in),stroke:(paint:sky,width:1in))\n"
        "\\line(x:0.5in,y:2.5in,to:(x:3in,y:2.5in),stroke:(paint:sky,width:0.25in,cap:square))\n"
        "\\rectangle(x:0.5in,y:3in,width:1in,height:1in,stroke:(paint:sky,width:0.2in))\n"
        "\\group(x:2in,y:3in,opacity:50%){" RECT_AT(
            "0in", "0in", "1in", "1in", "200", "90",
            "40") "}\n"
                  "\\group(x:3in,y:5in,rotation:30deg,scale:200%,opacity:50%,mask:art){" RECT_AT(
                      "0in", "0in", "1in", "0.5in", "30", "90", "160") "}\n}\n";
    char extra[1200];
    snprintf(extra, sizeof(extra),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    bytes pdf = {0};
    CHECK(output_of(source, "form-bounds", ".pdf", extra, &pdf));
    static const char form[] = "/Subtype /Form /FormType 1 /BBox [";
    size_t others = 0, strokes = 0, groups = 0;
    const unsigned char *resources = find_in(pdf.data, pdf.length, "\n3 0 obj\n");
    CHECK(resources);
    for (const unsigned char *at = pdf.data;
         (at = find_in(at, pdf.length - (size_t)(at - pdf.data), form)); at += sizeof(form) - 1)
    {
        double box[4];
        CHECK(four_after(at, sizeof(form) - 1 + 200, "/BBox [", box));
        const unsigned char *stream;
        size_t stream_length;
        CHECK(pdf_stream_after(&pdf, at, &stream, &stream_length));
        const size_t dictionary = (size_t)(stream - at);
        form_paint paint;
        if (find_in(at, dictionary, "/Group << /S /Transparency"))
        {
            /* Its object number, the resource naming it, and where the page draws that. */
            const unsigned char *head = at;
            while (head > pdf.data && memcmp(head, " 0 obj\n", 7))
            {
                --head;
            }
            const unsigned char *digits = head;
            while (digits > pdf.data && digits[-1] >= '0' && digits[-1] <= '9')
            {
                --digits;
            }
            char reference[40], name[40] = {0};
            snprintf(reference, sizeof(reference), " %lu 0 R",
                     strtoul((const char *)digits, NULL, 10));
            const unsigned char *named =
                find_in(resources, pdf.length - (size_t)(resources - pdf.data), reference);
            CHECK(named);
            /* A group's form is named in /XObject; a mask's first in the state that sets it,
             * `/gsN << … /G ref`, and drawn where that state is. */
            const unsigned char *slash = named;
            while (*slash != '/')
            {
                --slash;
            }
            if (!memcmp(slash, "/G ", 3))
            {
                while (memcmp(slash, "/gs", 3))
                {
                    --slash;
                }
            }
            memcpy(name, slash, (size_t)(strchr((const char *)slash, ' ') - (const char *)slash));
            double map[6], media[4];
            bool drawn = false;
            for (size_t page = 0; !drawn && page < 2; ++page)
            {
                const unsigned char *content;
                size_t content_length;
                CHECK(pdf_page_stream(&pdf, page, &content, &content_length));
                drawn = map_at(content, content_length, name, map);
                if (drawn)
                {
                    const unsigned char *page_at = pdf.data;
                    for (size_t k = 0; k <= page; ++k)
                    {
                        page_at =
                            find_in(page_at + 1, pdf.length - (size_t)(page_at + 1 - pdf.data),
                                    "/MediaBox [");
                        CHECK(page_at);
                    }
                    CHECK(four_after(page_at, 200, "/MediaBox [", media));
                }
            }
            CHECK(drawn && form_box_is_media(box, map, media));
            ++groups;
        }
        else if (find_in(at, dictionary, "/PatternType 2"))
        {
            form_paint_read(stream, stream_length, &paint);
            CHECK(paint.points && paint.width > 0 && find_in(stream, stream_length, " S\n"));
            CHECK(form_box_fits(box, &paint, true, 1, 0.001));
            ++strokes;
        }
        else
        {
            ++others;
        }
    }
    /* Three strokes; two groups and a mask; nothing else. */
    CHECK(!others && strokes == 3 && groups == 3);
    bytes_free(&pdf);
    /* SVG's region for a mask is the PDF's box for its form, the page and an inch around it in
     * the group it masks. */
    static const char masked[] =
        "\\artwork(art){\\rectangle(width:1in,height:0.5in,fill:(r:0,g:0,b:0))}\n" PAGE_OPEN
        "\\group(x:3in,y:5in,rotation:30deg,scale:200%,opacity:50%,mask:art){" RECT_AT(
            "0in", "0in", "1in", "0.5in", "30", "90", "160") "}\n}\n";
    bytes svg = {0};
    CHECK(output_of(masked, "mask-region", ".pdf", "", &pdf));
    CHECK(output_of(masked, "mask-region", ".svg", "", &svg));
    double box[4], region[4];
    CHECK(count(&pdf, "/Group << /S /Transparency") == 2);
    CHECK(four_after(pdf.data, pdf.length, "/Subtype /Form /FormType 1 /BBox [", box));
    const unsigned char *mask = find_in(svg.data, svg.length, "<mask id=");
    CHECK(mask && count(&svg, "<mask id=") == 1);
    const char *at = (const char *)mask;
    static const char *const names[] = {" x=\"", " y=\"", " width=\"", " height=\""};
    for (size_t k = 0; k < 4; ++k)
    {
        at = strstr(at, names[k]);
        CHECK(at);
        at += strlen(names[k]);
        region[k] = strtod(at, NULL);
    }
    CHECK(near(region[0], box[0]) && near(region[1], box[1]) &&
          near(region[0] + region[2], box[2]) && near(region[1] + region[3], box[3]));
    bytes_free(&pdf);
    bytes_free(&svg);
    puts("PASS form bounds: each glyph's, stroke's, group's and mask's /BBox bounds its paint, and "
         "an SVG mask's region is its form's box");
    return true;
}

/* The first point of the outline filled in `fill` in an SVG output: its x. */
static bool first_x(const bytes *svg, const char *fill, double *x)
{
    const char *at = strstr((const char *)svg->data, fill);
    CHECK(at);
    while (at > (const char *)svg->data && strncmp(at, "<path", 5))
    {
        --at;
    }
    const char *d = strstr(at, " d=\"M ");
    CHECK(d && sscanf(d + 6, "%lf", x) == 1);
    return true;
}

/* Text in a placed SVG is set in the document's declared face, painted as its
 * outlines in its colour inside the drawing, in SVG and PDF alike: its anchor takes none, half or
 * all of its advance (the middle run stands half as far left of the start as the end one); a
 * family the document does not declare, a character the face has no glyph for, and right-to-left
 * text refuse at the image (exit 3). */
static bool svg_text_evidence(void)
{
    char dir[1100], path[1200], command[4096];
    snprintf(dir, sizeof(dir), "%s/svg-text", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/"
             "Tinos-Regular.ttf' '%s/fonts/tinos.ttf'",
             dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    static const char *const anchors[] = {"start", "middle", "end"};
    double x[3];
    for (size_t k = 0; k < 3; ++k)
    {
        char drawing[1024];
        snprintf(drawing, sizeof(drawing),
                 "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
                 "viewBox=\"0 0 200 100\"><rect width=\"200\" height=\"100\" fill=\"#f0e8d8\"/>"
                 "<text x=\"100\" y=\"60\" font-family=\"Tinos\" font-size=\"24\" "
                 "text-anchor=\"%s\" fill=\"#a03020\">Harbour</text></svg>",
                 anchors[k]);
        snprintf(path, sizeof(path), "%s/label.svg", dir);
        CHECK(write_text(path, drawing));
        bytes svg = {0};
        CHECK(output_of(source, "svg-text", ".svg", extra, &svg));
        CHECK(count(&svg, "fill=\"#a03020\"") == 1 && count(&svg, "data-image=") == 1);
        CHECK(first_x(&svg, "fill=\"#a03020\"", &x[k]));
        bytes_free(&svg);
        bytes pdf = {0};
        CHECK(output_of(source, "svg-text", ".pdf", extra, &pdf));
        CHECK(pdf.length > 8 && !memcmp(pdf.data, "%PDF-1.7", 8));
        bytes_free(&pdf);
    }
    const double halves = (x[0] - x[1]) * 2 - (x[0] - x[2]);
    CHECK(x[0] > 100 && x[1] < x[0] && x[2] < x[1] && halves < 1e-6 && halves > -1e-6);
    static const char *const refused[] = {
        "<text x=\"9\" y=\"50\" font-family=\"Arimo\">a</text>",
        "<text x=\"9\" y=\"50\" font-family=\"Tinos\">\xe6\xbc\xa2</text>",
        "<text x=\"9\" y=\"50\" font-family=\"Tinos\">\xd7\xa9\xd7\x9c</text>",
    };
    for (size_t k = 0; k < sizeof(refused) / sizeof(refused[0]); ++k)
    {
        char drawing[1024];
        snprintf(drawing, sizeof(drawing),
                 "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\">%s</svg>",
                 refused[k]);
        snprintf(path, sizeof(path), "%s/label.svg", dir);
        CHECK(write_text(path, drawing));
        CHECK(compile_as(source, "svg-text-refused", ".pdf", extra) == 3);
        snprintf(path, sizeof(path), "%s/svg-text-refused.err", work);
        bytes err = {0};
        CHECK(read_file(path, &err));
        CHECK(strstr((const char *)err.data, ":3:1: this SVG has text a placed SVG cannot set"));
        bytes_free(&err);
    }
    puts("PASS text in a placed SVG is set in its declared face, anchored, in SVG and PDF alike");
    return true;
}

/* The outline data (`d`) of the `nth` path filled `fill` in an SVG output, copied into `out`. */
static bool fill_path(const bytes *svg, const char *fill, size_t nth, char *out, size_t room)
{
    char needle[32];
    snprintf(needle, sizeof(needle), "fill=\"%s\"", fill);
    size_t seen = 0;
    for (const char *at = strstr((const char *)svg->data, "<path "); at;
         at = strstr(at + 1, "<path "))
    {
        const char *end = strchr(at, '>');
        const char *f = strstr(at, needle);
        if (!end || !f || f > end || seen++ != nth)
        {
            continue;
        }
        const char *d = strstr(at, " d=\"");
        CHECK(d && d < end);
        d += 4;
        const char *close = strchr(d, '"');
        CHECK(close && (size_t)(close - d) < room);
        memcpy(out, d, (size_t)(close - d));
        out[close - d] = 0;
        return true;
    }
    return false;
}

/* `text` appended to `out` (of `room` bytes), after a space unless `out` is empty. */
static bool append_path(char *out, size_t room, const char *text)
{
    const size_t n = strlen(out), more = strlen(text), space = n ? 1 : 0;
    CHECK(n + space + more < room);
    out[n] = ' ';
    memcpy(out + n + space, text, more + 1);
    return true;
}

/* Whether outline data `moved` is `from` with every point mapped by (x, y) -> (a x + c y + e,
 * b x + d y + f), each within 1e-6. */
static bool moved_by(const char *from, const char *moved, const double m[6])
{
    const char *p = from, *q = moved;
    size_t points = 0;
    for (;;)
    {
        while (*p == ' ' || (*p >= 'A' && *p <= 'Z'))
        {
            CHECK(*q == *p);
            ++p;
            ++q;
        }
        if (!*p)
        {
            return !*q && points > 4;
        }
        char *after_p, *after_q;
        const double x = strtod(p, &after_p);
        CHECK(*after_p == ' ');
        const double y = strtod(after_p + 1, &after_p);
        const double x2 = strtod(q, &after_q);
        CHECK(*after_q == ' ');
        const double y2 = strtod(after_q + 1, &after_q);
        const double ex = m[0] * x + m[2] * y + m[4], ey = m[1] * x + m[3] * y + m[5];
        if (!(x2 - ex < 1e-6 && ex - x2 < 1e-6 && y2 - ey < 1e-6 && ey - y2 < 1e-6))
        {
            fprintf(stderr, "point %zu: %f %f, not %f %f\n", points, x2, y2, ex, ey);
            return false;
        }
        ++points;
        p = after_p;
        q = after_q;
    }
}

/* A positioned text in a placed SVG (SVG 2 §11.5): its characters placed by x, y, dx, dy and
 * rotate lists and its runs going on from one another set exactly as the same glyphs set by texts
 * of one run each, at sizes whose scale is exact: lists as separate texts; a tspan going on as one
 * run; dx as the glyphs after it moved; rotate as the upright glyph turned about its origin; each
 * chunk anchored alone; a mark's own x not read, so it stands with its base; a ligature broken
 * where its second letter has an x of its own; a transparent run advancing those after it; one
 * space joining runs where the file has white space. PDF output compiles too. */
static bool svg_positioned_text_evidence(void)
{
    char dir[1100], path[1200], command[4096];
    snprintf(dir, sizeof(dir), "%s/svg-positioned", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' "
             "'%s/fonts/tinos.ttf' && cp '%s/tests/fonts/source-serif/SourceSerif4-Regular.otf' "
             "'%s/fonts/serif.otf'",
             dir, root, dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\font(\"Source Serif 4\",file:\"fonts/serif.otf\")\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
        "viewBox=\"0 0 200 100\"><g font-family=\"Tinos\" font-size=\"32\">"
        "<text x=\"10 60 110\" y=\"20\" fill=\"#010000\">abc</text>"
        "<text x=\"10\" y=\"20\" fill=\"#010001\">a</text>"
        "<text x=\"60\" y=\"20\" fill=\"#010001\">b</text>"
        "<text x=\"110\" y=\"20\" fill=\"#010001\">c</text>"
        "<text x=\"10\" y=\"45\" fill=\"#020000\">ab<tspan fill=\"#020001\">cd</tspan></text>"
        "<text x=\"10\" y=\"45\" fill=\"#020002\">abcd</text>"
        "<text x=\"10\" y=\"70\" dx=\"0 5\" fill=\"#030000\">ab</text>"
        "<text x=\"10\" y=\"70\" fill=\"#030001\">ab</text>"
        "<text x=\"10\" y=\"70\" fill=\"#030002\">a</text>"
        "<text x=\"150\" y=\"70\" rotate=\"90\" fill=\"#040000\">l</text>"
        "<text x=\"150\" y=\"70\" fill=\"#040001\">l</text>"
        "<text x=\"100\" y=\"95\" text-anchor=\"middle\" fill=\"#050000\">ab<tspan x=\"160\">"
        "cd</tspan></text>"
        "<text x=\"100\" y=\"95\" text-anchor=\"middle\" fill=\"#050001\">ab</text>"
        "<text x=\"160\" y=\"95\" text-anchor=\"middle\" fill=\"#050001\">cd</text>"
        "<text x=\"10 80\" y=\"95\" fill=\"#060000\">e\xcc\x81</text>"
        "<text x=\"10\" y=\"95\" fill=\"#060001\">e\xcc\x81</text>"
        "<text x=\"10\" y=\"20\" fill=\"#080000\">ab<tspan opacity=\"0\">cd</tspan>"
        "<tspan fill=\"#080001\">ef</tspan></text>"
        "<text x=\"10\" y=\"20\" fill=\"#080002\">abcdef</text>"
        "<text x=\"10\" y=\"45\" fill=\"#090000\">ab\n  <tspan fill=\"#090001\">cd</tspan></text>"
        "<text x=\"10\" y=\"45\" fill=\"#090002\">ab cd</text>"
        "<text x=\"100\" dx=\"20\" y=\"70\" text-anchor=\"middle\" fill=\"#0a0000\">ab</text>"
        "<text x=\"120\" y=\"70\" text-anchor=\"middle\" fill=\"#0a0001\">ab</text>"
        "<text x=\"10\" y=\"95\" fill=\"#0b0000\">ab <tspan font-size=\"8\">cd</tspan></text>"
        "<text x=\"10\" y=\"95\" fill=\"#0b0001\">ab<tspan> </tspan><tspan font-size=\"8\">cd"
        "</tspan></text>"
        "<text x=\"10\" y=\"45\" fill=\"#0c0000\">ab<tspan dx=\"5 6\"> cd</tspan></text>"
        "<text x=\"10\" y=\"45\" dx=\"0 0 5 6\" fill=\"#0c0001\">ab cd</text></g>"
        "<g font-family=\"Source Serif 4\" font-size=\"31.25\">"
        "<text x=\"120 150\" y=\"20\" fill=\"#070000\">fi</text>"
        "<text x=\"120\" y=\"20\" fill=\"#070001\">f</text>"
        "<text x=\"150\" y=\"20\" fill=\"#070001\">i</text>"
        "<text x=\"120\" y=\"20\" fill=\"#070002\">fi</text>"
        "<text x=\"120\" y=\"20\" fill=\"#070002\">i</text>"
        "<text x=\"120\" y=\"20\" rotate=\"10\" dx=\"0 0\" fill=\"#070003\">fi</text></g></svg>";
    snprintf(path, sizeof(path), "%s/label.svg", dir);
    CHECK(write_text(path, drawing));
    bytes svg = {0};
    CHECK(output_of(source, "svg-positioned", ".svg", extra, &svg));
    static char a[1 << 17], b[1 << 16], c[1 << 16], joined[1 << 17];

    /* Lists, a run going on, chunks and a ligature broken: the runs of one run each, joined. */
    static const struct
    {
        const char *positioned[2], *alone;
        size_t own, parts; /* The records of positioned[0], and of alone. */
    } joins[] = {{{"#010000", NULL}, "#010001", 1, 3}, {{"#020000", "#020001"}, "#020002", 1, 1},
                 {{"#050000", NULL}, "#050001", 2, 2}, {{"#060000", NULL}, "#060001", 1, 1},
                 {{"#070000", NULL}, "#070001", 1, 2}, {{"#090000", "#090001"}, "#090002", 1, 1},
                 {{"#0a0000", NULL}, "#0a0001", 1, 1}, {{"#0b0000", NULL}, "#0b0001", 2, 2},
                 {{"#0c0000", NULL}, "#0c0001", 2, 1}};

    for (size_t k = 0; k < sizeof(joins) / sizeof(joins[0]); ++k)
    {
        joined[0] = 0;
        for (size_t part = 0; part < joins[k].own; ++part)
        {
            CHECK(fill_path(&svg, joins[k].positioned[0], part, c, sizeof(c)) &&
                  append_path(joined, sizeof(joined), c));
        }
        CHECK(!joins[k].positioned[1] ||
              (fill_path(&svg, joins[k].positioned[1], 0, c, sizeof(c)) &&
               append_path(joined, sizeof(joined), c)));
        a[0] = 0;
        for (size_t part = 0; part < joins[k].parts; ++part)
        {
            CHECK(fill_path(&svg, joins[k].alone, part, c, sizeof(c)) &&
                  append_path(a, sizeof(a), c));
        }
        if (strcmp(joined, a))
        {
            fprintf(stderr, "positioned %s differs from its runs alone\n", joins[k].positioned[0]);
        }
        CHECK(!strcmp(joined, a));
    }
    /* The ligature is one: "fi" set whole is not f then i at its advance. */
    CHECK(fill_path(&svg, "#070002", 0, a, sizeof(a)) &&
          fill_path(&svg, "#070001", 0, b, sizeof(b)));
    CHECK(strncmp(a, b, strlen(b)));
    /* One turn and no move on all of its letters keep it one: the same commands as upright. */
    CHECK(fill_path(&svg, "#070003", 0, b, sizeof(b)));
    size_t letters[2] = {0, 0};
    for (const char *t = a; *t; ++t)
    {
        letters[0] += *t >= 'A' && *t <= 'Z';
    }
    for (const char *t = b; *t; ++t)
    {
        letters[1] += *t >= 'A' && *t <= 'Z';
    }
    CHECK(letters[0] == letters[1] && strcmp(a, b));
    /* dx: the glyphs after it moved by it. */
    CHECK(fill_path(&svg, "#030000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#030001", 0, b, sizeof(b)) &&
          fill_path(&svg, "#030002", 0, c, sizeof(c)));
    const size_t first = strlen(c);
    CHECK(!strncmp(a, c, first) && !strncmp(b, c, first) && a[first] == ' ' && b[first] == ' ');
    static const double shifted[6] = {1, 0, 0, 1, 5, 0};
    CHECK(moved_by(b + first + 1, a + first + 1, shifted));
    /* rotate 90: turned clockwise about its origin (150, 70). */
    CHECK(fill_path(&svg, "#040000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#040001", 0, b, sizeof(b)));
    static const double turned[6] = {0, 1, -1, 0, 150 + 70, 70 - 150};
    CHECK(moved_by(b, a, turned));
    /* A transparent run is laid out: the runs about it stand where the whole text sets them. */
    CHECK(fill_path(&svg, "#080000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#080001", 0, b, sizeof(b)) &&
          fill_path(&svg, "#080002", 0, c, sizeof(c)));
    const size_t whole = strlen(c), tail = strlen(b);
    CHECK(!strncmp(c, a, strlen(a)) && c[strlen(a)] == ' ' && whole > tail &&
          !strcmp(c + whole - tail, b) && c[whole - tail - 1] == ' ');
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "svg-positioned", ".pdf", extra, &pdf));
    CHECK(pdf.length > 8 && !memcmp(pdf.data, "%PDF-1.7", 8));
    bytes_free(&pdf);
    puts("PASS a positioned text in a placed SVG is set as its glyphs set alone: lists, runs going "
         "on, dx, rotate, chunks anchored alone, marks with their base, ligatures broken, "
         "transparent runs laid out");
    return true;
}

/* The number of subpaths (moves) of the outlines filled `fill` in an SVG output. */
static size_t moves_of(const bytes *svg, const char *fill)
{
    static char d[1 << 16];
    size_t moves = 0;
    for (size_t nth = 0; fill_path(svg, fill, nth, d, sizeof(d)); ++nth)
    {
        for (const char *c = d; *c; ++c)
        {
            moves += *c == 'M';
        }
    }
    return moves;
}

/* Text on a path in a placed SVG (SVG 2 §11.8): set as the same glyphs set by plain
 * texts where the path makes that exact: along a straight line as at its start; startOffset as a
 * dx; half its length, centred, as a centred text at its middle; the right side of a reversed line
 * as the left of the line; the second leg of a right angle as the text turned a quarter about the
 * corner; bent (method="stretch") along a line as upright, decorations with it; a run after the
 * path at its end point; glyphs off an open path not drawn and a closed one wrapping round. PDF
 * output compiles too. */
static bool svg_text_path_evidence(void)
{
    char dir[1100], path[1200], command[4096];
    snprintf(dir, sizeof(dir), "%s/svg-text-path", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' "
             "'%s/fonts/tinos.ttf'",
             dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
        "viewBox=\"0 0 200 100\"><defs><path id=\"h\" d=\"M10 40 L190 40\"/>"
        "<path id=\"r\" d=\"M190 40 L10 40\"/><path id=\"v\" d=\"M10 40 L100 40 L100 100\"/>"
        "<circle id=\"o\" cx=\"100\" cy=\"50\" r=\"30\"/></defs>"
        "<g font-family=\"Tinos\" font-size=\"16\">"
        "<text fill=\"#010000\"><textPath href=\"#h\">Harbour</textPath></text>"
        "<text x=\"10\" y=\"40\" fill=\"#010001\">Harbour</text>"
        "<text fill=\"#020000\"><textPath href=\"#h\" startOffset=\"20\">Harbour</textPath></text>"
        "<text x=\"10\" y=\"40\" dx=\"20\" fill=\"#020001\">Harbour</text>"
        "<text fill=\"#030000\" text-anchor=\"middle\"><textPath href=\"#h\" startOffset=\"50%\">"
        "Harbour</textPath></text>"
        "<text x=\"100\" y=\"40\" text-anchor=\"middle\" fill=\"#030001\">Harbour</text>"
        "<text fill=\"#040000\"><textPath href=\"#r\" side=\"right\">Harbour</textPath></text>"
        "<text fill=\"#050000\"><textPath href=\"#v\" startOffset=\"90\">lll</textPath></text>"
        "<text x=\"100\" y=\"40\" fill=\"#050001\">lll</text>"
        "<text fill=\"#060000\"><textPath href=\"#h\" method=\"stretch\">Harbour</textPath></text>"
        "<text fill=\"#070000\"><textPath href=\"#h\">ab</textPath><tspan fill=\"#070001\">cd"
        "</tspan></text>"
        "<text x=\"190\" y=\"40\" fill=\"#070002\">cd</text>"
        "<text fill=\"#080000\"><textPath href=\"#h\" startOffset=\"300\">ll</textPath></text>"
        "<text fill=\"#090000\"><textPath href=\"#o\" startOffset=\"95%\">Harbour</textPath>"
        "</text><text fill=\"#0a0000\" text-decoration=\"underline\"><textPath href=\"#h\" "
        "method=\"stretch\">Harbour</textPath></text><text x=\"10\" y=\"40\" fill=\"#0a0001\" "
        "text-decoration=\"underline\">Harbour</text><text fill=\"#0b0000\" "
        "style=\"text-decoration: overline dashed\"><textPath href=\"#h\" method=\"stretch\">"
        "Harbour</textPath></text><text x=\"10\" y=\"40\" fill=\"#0b0001\" "
        "style=\"text-decoration: overline dashed\">Harbour</text><text fill=\"#0c0000\" "
        "style=\"text-decoration: underline wavy\"><textPath href=\"#o\" method=\"stretch\">"
        "Harbour</textPath></text><text fill=\"#0d0000\" text-decoration=\"underline\">"
        "<textPath href=\"#o\" method=\"stretch\" startOffset=\"95%\">Harbour</textPath>"
        "</text><text fill=\"#0e0000\" text-decoration=\"underline\"><textPath href=\"#o\" "
        "method=\"stretch\">Harbour</textPath></text></g></svg>";
    snprintf(path, sizeof(path), "%s/label.svg", dir);
    CHECK(write_text(path, drawing));
    bytes svg = {0};
    CHECK(output_of(source, "svg-text-path", ".svg", extra, &svg));
    static char a[1 << 16], b[1 << 16];
    static const char *const same[][2] = {{"#010000", "#010001"},
                                          {"#020000", "#020001"},
                                          {"#030000", "#030001"},
                                          {"#040000", "#010001"},
                                          {"#070001", "#070002"}};
    for (size_t k = 0; k < sizeof(same) / sizeof(same[0]); ++k)
    {
        CHECK(fill_path(&svg, same[k][0], 0, a, sizeof(a)) &&
              fill_path(&svg, same[k][1], 0, b, sizeof(b)));
        if (strcmp(a, b))
        {
            fprintf(stderr, "on a path %s differs from %s\n", same[k][0], same[k][1]);
        }
        CHECK(!strcmp(a, b));
    }
    /* Down the second leg: turned clockwise a quarter about the corner (100, 40). */
    CHECK(fill_path(&svg, "#050000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#050001", 0, b, sizeof(b)));
    static const double turned[6] = {0, 1, -1, 0, 100 + 40, 40 - 100};
    CHECK(moved_by(b, a, turned));
    /* Bent along a straight line: as upright, within the flattening's rounding. */
    CHECK(fill_path(&svg, "#060000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#010001", 0, b, sizeof(b)));
    static const double unmoved[6] = {1, 0, 0, 1, 0, 0};
    CHECK(moved_by(b, a, unmoved));
    /* Off the end of an open path: nothing drawn; round a closed one: every letter. */
    CHECK(count(&svg, "fill=\"#080000\"") == 0);
    CHECK(moves_of(&svg, "#090000") == moves_of(&svg, "#010001"));
    /* Decorations bent with their glyphs (method="stretch"): along a line, an underline and a
     * dashed overline exactly as on the plain text; round the circle (r 30 about (100, 50)) one
     * ribbon, Tinos's underline at 16 units from 223/128 to 323/128 inside it, and a wave from the
     * underline's top four thicknesses (100/128 each) further in, every point within 0.03 of its
     * radii (the flattening's chords); across a closed path's start, where its glyphs wrap, two. */
    static const char *const decorated[][2] = {{"#0a0000", "#0a0001"}, {"#0b0000", "#0b0001"}};
    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(fill_path(&svg, decorated[k][0], 0, a, sizeof(a)) &&
              fill_path(&svg, decorated[k][1], 0, b, sizeof(b)) && !strcmp(a, b));
    }

    static const struct
    {
        const char *fill;
        double inner, outer;
    } round[] = {{"#0e0000", 30 - 323.0 / 128, 30 - 223.0 / 128},
                 {"#0c0000", 30 - 223.0 / 128 - 400.0 / 128, 30 - 223.0 / 128}};

    for (size_t k = 0; k < 2; ++k)
    {
        CHECK(fill_path(&svg, round[k].fill, 0, a, sizeof(a)));
        size_t points = 0, moves = 0;
        double v[2], least = 1e300, most = 0;
        for (const char *c = a; *c;)
        {
            moves += *c == 'M';
            if ((*c >= '0' && *c <= '9') || *c == '-')
            {
                char *end;
                v[points++ % 2] = strtod(c, &end);
                c = end;
                if (points % 2 == 0)
                {
                    const double radius = (v[0] - 100) * (v[0] - 100) + (v[1] - 50) * (v[1] - 50);
                    least = radius < least ? radius : least;
                    most = radius > most ? radius : most;
                }
                continue;
            }
            ++c;
        }
        /* Squared radii against squared bounds. */
        const double low[2] = {(round[k].inner - 0.03) * (round[k].inner - 0.03),
                               (round[k].inner + 0.03) * (round[k].inner + 0.03)};
        const double high[2] = {(round[k].outer - 0.03) * (round[k].outer - 0.03),
                                (round[k].outer + 0.03) * (round[k].outer + 0.03)};
        if (moves != 1 || least < low[0] || least > low[1] || most < high[0] || most > high[1])
        {
            fprintf(stderr, "%s round the circle: %zu ribbons, radii squared %.6f to %.6f\n",
                    round[k].fill, moves, least, most);
        }
        CHECK(moves == 1 && least > low[0] && least < low[1] && most > high[0] && most < high[1]);
    }
    CHECK(moves_of(&svg, "#0d0000") > 0 && fill_path(&svg, "#0d0000", 0, a, sizeof(a)) &&
          count_in((const unsigned char *)a, strlen(a), "M ") == 2);
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "svg-text-path", ".pdf", extra, &pdf));
    CHECK(pdf.length > 8 && !memcmp(pdf.data, "%PDF-1.7", 8));
    bytes_free(&pdf);
    puts("PASS text on a path in a placed SVG: along a line as plain text, offsets, centring, the "
         "right side, a corner turned, bent along a line and decorated, a run after it, glyphs off "
         "an "
         "open path "
         "hidden and round a closed one wrapped");
    return true;
}

/* The `nth` subpath (from its M up to the next) of outline data `d`, copied into `out`. */
static bool subpath(const char *d, size_t nth, char *out, size_t room)
{
    const char *at = d;
    for (size_t k = 0; at && k < nth; ++k)
    {
        at = strstr(at + 1, "M ");
    }
    CHECK(at && *at == 'M');
    const char *end = strstr(at + 1, " M ");
    const size_t n = end ? (size_t)(end - at) : strlen(at);
    CHECK(n < room);
    memcpy(out, at, n);
    out[n] = 0;
    return true;
}

/* textLength in a placed SVG (SVG 2 §11.5.2): lengthAdjust="spacing" moves each
 * character after the first by an equal step, the last by the whole difference, and nothing after
 * the element; "spacingAndGlyphs" scales the glyphs and their places about the start. Set at a
 * size whose scale is exact, compared between two lengths. */
static bool svg_text_length_evidence(void)
{
    char dir[1100], path[1200], command[4096];
    snprintf(dir, sizeof(dir), "%s/svg-text-length", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' "
             "'%s/fonts/tinos.ttf'",
             dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
        "viewBox=\"0 0 200 100\"><g font-family=\"Tinos\" font-size=\"32\">"
        "<text x=\"10\" y=\"30\" textLength=\"40\" fill=\"#010000\">lll</text>"
        "<text x=\"10\" y=\"30\" textLength=\"50\" fill=\"#010001\">lll</text>"
        "<text x=\"10\" y=\"60\" textLength=\"30\" lengthAdjust=\"spacingAndGlyphs\" "
        "fill=\"#020000\">lol</text>"
        "<text x=\"10\" y=\"60\" textLength=\"60\" lengthAdjust=\"spacingAndGlyphs\" "
        "fill=\"#020001\">lol</text>"
        "<text x=\"10\" y=\"90\" fill=\"#030000\">ab<tspan textLength=\"70\" fill=\"#030001\">cd"
        "</tspan>ef</text>"
        "<text x=\"10\" y=\"90\" fill=\"#030002\">ab<tspan fill=\"#030003\">cd</tspan>ef</text>"
        "</g></svg>";
    snprintf(path, sizeof(path), "%s/label.svg", dir);
    CHECK(write_text(path, drawing));
    bytes svg = {0};
    CHECK(output_of(source, "svg-text-length", ".svg", extra, &svg));
    static char a[1 << 16], b[1 << 16], c[1 << 16], e[1 << 16];
    /* spacing: ten more units move the second letter by five and the third by ten. */
    CHECK(fill_path(&svg, "#010000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#010001", 0, b, sizeof(b)));
    for (size_t k = 0; k < 3; ++k)
    {
        const double moved[6] = {1, 0, 0, 1, 5.0 * (double)k, 0};
        CHECK(subpath(a, k, c, sizeof(c)) && subpath(b, k, e, sizeof(e)) && moved_by(c, e, moved));
    }
    /* spacingAndGlyphs: twice the length is every point twice as far from the start. */
    CHECK(fill_path(&svg, "#020000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#020001", 0, b, sizeof(b)));
    static const double doubled[6] = {2, 0, 0, 1, -10, 0};
    CHECK(moved_by(a, b, doubled));
    /* A tspan's textLength moves its own letters, not those after it. */
    CHECK(fill_path(&svg, "#030000", 1, a, sizeof(a)) &&
          fill_path(&svg, "#030002", 1, b, sizeof(b)) && !strcmp(a, b));
    CHECK(fill_path(&svg, "#030001", 0, a, sizeof(a)) &&
          fill_path(&svg, "#030003", 0, b, sizeof(b)) && strcmp(a, b));
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "svg-text-length", ".pdf", extra, &pdf));
    CHECK(pdf.length > 8 && !memcmp(pdf.data, "%PDF-1.7", 8));
    bytes_free(&pdf);
    puts("PASS textLength in a placed SVG: spacing in equal steps to the last letter, glyphs and "
         "spacing scaled about the start, a tspan's length not moving what follows it");
    return true;
}

/* SVG text painted as shapes are and spaced as CSS spaces it: a stroke drawn over
 * the very outlines filled, a stroke alone with no fill, letter-spacing as a dx after each letter,
 * word-spacing as one after each space, xml:space="preserve" keeping two spaces as two no-break
 * spaces stand, and a tspan's clip. PDF output compiles too. */
/* The geometry of the first gradient whose first stop is `first` (x1, y1, x2, y2 of a linear one;
 * cx, cy, r of a radial one), user units as the SVG writes them. */
static bool gradient_geometry(const bytes *svg, const char *first, double out[4])
{
    char needle[48];
    snprintf(needle, sizeof(needle), "stop-color=\"%s\"", first);
    const char *text = (const char *)svg->data;
    const char *stop = strstr(text, needle);
    if (!stop)
    {
        return false;
    }
    const char *head = NULL;
    for (const char *at = strstr(text, "Gradient id="); at && at < stop;
         at = strstr(at + 1, "Gradient id="))
    {
        head = at;
    }
    if (!head)
    {
        return false;
    }
    const char *x = strstr(head, " x1=\"");
    if (x && x < stop)
    {
        return sscanf(x, " x1=\"%lf\" y1=\"%lf\" x2=\"%lf\" y2=\"%lf\"", &out[0], &out[1], &out[2],
                      &out[3]) == 4;
    }
    const char *c = strstr(head, " cx=\"");
    out[3] = 0;
    return c && c < stop &&
           sscanf(c, " cx=\"%lf\" cy=\"%lf\" r=\"%lf\"", &out[0], &out[1], &out[2]) == 3;
}

/* A path's extent over every point it names (left, top, right, bottom) and its subpaths. */
static void path_extent(const char *d, double box[4], size_t *subpaths)
{
    box[0] = box[1] = 1e300;
    box[2] = box[3] = -1e300;
    *subpaths = 0;
    double v[2];
    size_t k = 0;
    for (const char *p = d; *p;)
    {
        if (*p == 'M')
        {
            ++*subpaths;
        }
        if ((*p >= '0' && *p <= '9') || *p == '-')
        {
            char *end;
            v[k++ % 2] = strtod(p, &end);
            p = end;
            if (k % 2 == 0)
            {
                box[0] = v[0] < box[0] ? v[0] : box[0];
                box[1] = v[1] < box[1] ? v[1] : box[1];
                box[2] = v[0] > box[2] ? v[0] : box[2];
                box[3] = v[1] > box[3] ? v[1] : box[3];
            }
            continue;
        }
        ++p;
    }
}

static bool svg_text_paint_evidence(void)
{
    char dir[1100], path[1200], command[4096];
    snprintf(dir, sizeof(dir), "%s/svg-text-paint", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' "
             "'%s/fonts/tinos.ttf'",
             dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    static const char drawing[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
        "viewBox=\"0 0 200 100\"><defs><clipPath id=\"c\"><rect width=\"15\" height=\"100\"/>"
        "</clipPath></defs><g font-family=\"Tinos\" font-size=\"32\">"
        "<text x=\"10\" y=\"30\" fill=\"#110000\" stroke=\"#110001\" stroke-width=\"2\" "
        "stroke-dasharray=\"3 1\">ab</text>"
        "<text x=\"10\" y=\"30\" fill=\"#110002\">ab</text>"
        "<text x=\"10\" y=\"30\" fill=\"none\" stroke=\"#120001\">ab</text>"
        "<text x=\"10\" y=\"60\" letter-spacing=\"5\" fill=\"#130000\">lll</text>"
        "<text x=\"10\" y=\"60\" dx=\"0 5 5\" fill=\"#130001\">lll</text>"
        "<text x=\"10\" y=\"60\" word-spacing=\"7\" fill=\"#150000\">l l</text>"
        "<text x=\"10\" y=\"60\" dx=\"0 0 7\" fill=\"#150001\">l l</text>"
        "<text x=\"10\" y=\"60\" letter-spacing=\"5\" fill=\"#170000\">fi</text>"
        "<text x=\"10\" y=\"60\" dx=\"0 5\" fill=\"#170001\">fi</text>"
        "<text x=\"10\" y=\"90\" xml:space=\"preserve\" fill=\"#160000\">l  l</text>"
        "<text x=\"10\" y=\"90\" fill=\"#160001\">l&#160;&#160;l</text>"
        "<text x=\"10\" y=\"90\"><tspan clip-path=\"url(#c)\" fill=\"#140000\">ll</tspan></text>"
        "</g></svg>";
    /* Gradient fills: each box gradient across its text's box, the union of its glyph cells
     * (its advance wide, Tinos's ascent 1825 and descent 443 of 2048 to the em high); one in user
     * units as written; on a straight path, turned or bent, the same box as along a line. */
    static const char gradients[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
        "viewBox=\"0 0 200 100\"><defs>"
        "<linearGradient id=\"h1\"><stop stop-color=\"#210000\"/><stop offset=\"1\"/>"
        "</linearGradient><linearGradient id=\"v\" x2=\"0\" y2=\"1\"><stop "
        "stop-color=\"#220000\"/><stop offset=\"1\"/></linearGradient>"
        "<linearGradient id=\"u\" gradientUnits=\"userSpaceOnUse\" x1=\"1\" x2=\"9\"><stop "
        "stop-color=\"#230000\"/><stop offset=\"1\"/></linearGradient>"
        "<linearGradient id=\"h2\" href=\"#h1\"><stop stop-color=\"#240000\"/><stop "
        "offset=\"1\"/></linearGradient><linearGradient id=\"h3\" href=\"#h1\"><stop "
        "stop-color=\"#250000\"/><stop offset=\"1\"/></linearGradient>"
        "<path id=\"s\" d=\"M10 90H190\"/></defs><g font-family=\"Tinos\" font-size=\"32\">"
        "<text x=\"10\" y=\"30\" fill=\"url(#h1)\">H<tspan>lb</tspan></text>"
        "<text x=\"110\" y=\"60\" fill=\"url(#v)\" stroke=\"#000\">Hlb</text>"
        "<text x=\"10\" y=\"60\" fill=\"url(#u)\">Hlb</text>"
        "<text fill=\"url(#h2)\"><textPath href=\"#s\">Hlb</textPath></text>"
        "<text fill=\"url(#h3)\"><textPath href=\"#s\" method=\"stretch\">Hlb</textPath>"
        "</text></g></svg>";
    snprintf(path, sizeof(path), "%s/label.svg", dir);
    CHECK(write_text(path, drawing));
    bytes svg = {0};
    CHECK(output_of(source, "svg-text-paint", ".svg", extra, &svg));
    static char a[1 << 16], b[1 << 16];
    static const char *const same[][2] = {{"#110000", "#110002"},
                                          {"#130000", "#130001"},
                                          {"#150000", "#150001"},
                                          {"#170000", "#170001"},
                                          {"#160000", "#160001"}};
    for (size_t k = 0; k < sizeof(same) / sizeof(same[0]); ++k)
    {
        CHECK(fill_path(&svg, same[k][0], 0, a, sizeof(a)) &&
              fill_path(&svg, same[k][1], 0, b, sizeof(b)));
        if (strcmp(a, b))
        {
            fprintf(stderr, "%s differs from %s\n", same[k][0], same[k][1]);
        }
        CHECK(!strcmp(a, b));
    }
    /* The strokes: one each, the first dashed, the second's text unfilled. */
    CHECK(count(&svg, "stroke=\"#110001\"") == 1 && count(&svg, "stroke=\"#120001\"") == 1 &&
          count(&svg, "stroke-dasharray=") >= 1);
    CHECK(count(&svg, "fill=\"#140000\"") == 1 && count(&svg, "<clipPath") >= 2);
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "svg-text-paint", ".pdf", extra, &pdf));
    CHECK(pdf.length > 8 && !memcmp(pdf.data, "%PDF-1.7", 8));
    bytes_free(&pdf);

    CHECK(write_text(path, gradients));
    CHECK(output_of(source, "svg-text-gradient", ".svg", extra, &svg));

    /* "Hlb": 1479 + 569 + 1024 = 3072 units, 48 user units at 32 to the em of 2048. */
    static const struct
    {
        const char *stop;
        double geometry[4];
    } expected[] = {
        {"#210000", {10, 30 - 28.515625, 10 + 48, 30 - 28.515625}},
        {"#220000", {110, 60 - 28.515625, 110, 60 + 6.921875}},
        {"#230000", {1, 0, 9, 0}},
        {"#240000", {10, 90 - 28.515625, 10 + 48, 90 - 28.515625}},
        {"#250000", {10, 90 - 28.515625, 10 + 48, 90 - 28.515625}},
    };

    for (size_t k = 0; k < sizeof(expected) / sizeof(expected[0]); ++k)
    {
        double v[4];
        CHECK(gradient_geometry(&svg, expected[k].stop, v));
        for (size_t c = 0; c < 4; ++c)
        {
            if (v[c] < expected[k].geometry[c] - 1e-6 || v[c] > expected[k].geometry[c] + 1e-6)
            {
                fprintf(stderr, "%s: %zu is %.9f, not %.9f\n", expected[k].stop, c, v[c],
                        expected[k].geometry[c]);
            }
            CHECK(v[c] >= expected[k].geometry[c] - 1e-6 && v[c] <= expected[k].geometry[c] + 1e-6);
        }
    }
    /* Every glyph of a text takes its gradient: "Hlb"'s three, the stroked one's stroke black. */
    CHECK(count(&svg, "url(#litryn-gradient") >= 5 && count(&svg, "stroke=\"#000000\"") >= 1);
    bytes_free(&svg);
    CHECK(output_of(source, "svg-text-gradient", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/ShadingType 2") >= 5);
    bytes_free(&pdf);
    /* A radial one on a box not square is an ellipse (SVG 1.1 §13.2.3, its geometry in the box's
     * units): "Hlb" at 16 units is 24 wide, from 14.2578125 above its baseline at 30 to 3.4609375
     * below, so radii 12 and 8.859375 about (22, 24.6015625); written as the unit circle under
     * that map, a gradientTransform in SVG and in PDF a cm before the shading, whose circles
     * are the unit circle's. */
    CHECK(write_text(path, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
                           "viewBox=\"0 0 200 100\"><defs><radialGradient id=\"r\"><stop "
                           "stop-color=\"#260000\"/><stop offset=\"1\" stop-color=\"#fff\"/>"
                           "</radialGradient></defs><text x=\"10\" y=\"30\" font-family=\"Tinos\" "
                           "fill=\"url(#r)\">Hlb</text></svg>"));
    CHECK(output_of(source, "svg-text-radial", ".svg", extra, &svg));
    {
        const char *text = (const char *)svg.data;
        const char *stop = strstr(text, "stop-color=\"#260000\"");
        static const char head[] = "cx=\"0.000000000\" cy=\"0.000000000\" r=\"1.000000000\" "
                                   "gradientTransform=\"matrix(";
        const char *map = strstr(text, head);
        double m[6] = {0};
        CHECK(stop && map && map < stop &&
              sscanf(map + sizeof(head) - 1, "%lf %lf %lf %lf %lf %lf)", &m[0], &m[1], &m[2], &m[3],
                     &m[4], &m[5]) == 6);
        const double want[6] = {12, 0, 0, 8.859375, 22, 24.6015625};
        for (size_t c = 0; c < 6; ++c)
        {
            CHECK(m[c] >= want[c] - 1e-6 && m[c] <= want[c] + 1e-6);
        }
    }
    bytes_free(&svg);
    CHECK(output_of(source, "svg-text-radial", ".pdf", extra, &pdf));
    CHECK(count(&pdf, "/ShadingType 3") == 1 &&
          count(&pdf, "/Coords [0 0 0 0 0 "
                      "1 ]") == 1 &&
          count(&pdf, "W n 12 0 0 8.859375 22 "
                      "24.6015625 cm /sh") == 1);
    bytes_free(&pdf);

    /* Decorations (CSS Text Decoration 3): bands of Tinos's own lines at 32 units to
     * its em of 2048 (an underline about -223, 100 thick; a strikeout from 420 down, 100 thick; an
     * overline up from its ascender 1825), across each run's glyphs from the pen over the advance
     * and the spacing after it, in the decorating element's paint: an underline before its text,
     * a line-through after it, an overline across a tspan of another colour in its own text's, a
     * turned glyph's band its own, one band at the text's own size across a larger tspan. */
    CHECK(write_text(path,
                     "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1.5in\" "
                     "viewBox=\"0 0 200 150\"><g font-family=\"Tinos\" font-size=\"32\">"
                     "<text x=\"10\" y=\"30\" fill=\"#310000\" text-decoration=\"underline\">Hlb"
                     "</text><text x=\"10\" y=\"60\" fill=\"#320000\" letter-spacing=\"2\" "
                     "text-decoration=\"line-through\">Hlb</text><text x=\"10\" y=\"95\" "
                     "fill=\"#330000\" text-decoration=\"overline\">H<tspan fill=\"#330001\">l"
                     "</tspan>b</text><text x=\"10\" y=\"130\" rotate=\"90\" fill=\"#340000\" "
                     "text-decoration=\"underline\">ll</text><text x=\"100\" y=\"30\" "
                     "fill=\"#350000\" text-decoration=\"underline\">H<tspan font-size=\"64\">l"
                     "</tspan>b</text></g></svg>"));
    CHECK(output_of(source, "svg-text-decoration", ".svg", extra, &svg));

    static const struct
    {
        const char *fill;
        size_t nth;
        double left, top, right, bottom;
    } bands[] = {
        {"#310000", 0, 10, 30 + 223.0 / 64, 58, 30 + 323.0 / 64},
        {"#320000", 1, 10, 60 - 420.0 / 64, 58 + 3 * 2, 60 - 320.0 / 64},
        {"#330000", 0, 10, 95 - 1925.0 / 64, 58, 95 - 1825.0 / 64},
        /* One band across a larger tspan, at its text's size (CSS Text Decoration 3 §2.4): l's
         * 569 units at 64 to the em. */
        {"#350000", 0, 100, 30 + 223.0 / 64, 100 + 1479.0 / 64 + 569.0 / 32 + 1024.0 / 64,
         30 + 323.0 / 64},
    };

    for (size_t k = 0; k < sizeof(bands) / sizeof(bands[0]); ++k)
    {
        double v[8];
        CHECK(fill_path(&svg, bands[k].fill, bands[k].nth, a, sizeof(a)));
        const int n = sscanf(a, "M %lf %lf L %lf %lf L %lf %lf L %lf %lf Z", &v[0], &v[1], &v[2],
                             &v[3], &v[4], &v[5], &v[6], &v[7]);
        const double want[8] = {bands[k].left,  bands[k].top,    bands[k].right, bands[k].top,
                                bands[k].right, bands[k].bottom, bands[k].left,  bands[k].bottom};
        bool placed = n == 8 && !strstr(a, "Z M");
        for (size_t c = 0; placed && c < 8; ++c)
        {
            placed = v[c] > want[c] - 1e-6 && v[c] < want[c] + 1e-6;
        }
        if (!placed)
        {
            fprintf(stderr, "%s's band: %s\n", bands[k].fill, a);
        }
        CHECK(placed);
    }
    /* The tspan's glyph in its own colour; the turned glyphs' bands two. */
    CHECK(fill_path(&svg, "#330001", 0, a, sizeof(a)) && !fill_path(&svg, "#330001", 1, a, 4));
    CHECK(fill_path(&svg, "#340000", 0, a, sizeof(a)) &&
          count_in((const unsigned char *)a, strlen(a), "M ") == 2);
    bytes_free(&svg);
    CHECK(output_of(source, "svg-text-decoration", ".pdf", extra, &pdf));
    bytes_free(&pdf);

    /* Styles and thicknesses (CSS Text Decoration 3 §2.3, 4 §2.4): Tinos's underline
     * at 32 units, t = 100/64 thick from 223/64 to 323/64 below the baseline at 30, across "Hlb"
     * from 10 to 58: dashed, six dashes 3t long every 6t from the start, the last cut at the end;
     * double, a second band half a thickness below the first; dotted, sixteen dots of diameter t
     * about the line's centre every 2t from the start; wavy, one outline from the line's top four
     * thicknesses down, from the start to the end; a thickness of 4 down from the face's top
     * (post underlinePosition is the line's top; an underline grows away from the text). */
    CHECK(write_text(path,
                     "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
                     "viewBox=\"0 0 200 100\"><g font-family=\"Tinos\" font-size=\"32\">"
                     "<text x=\"10\" y=\"30\" fill=\"#360000\" style=\"text-decoration: underline "
                     "dashed\">Hlb</text><text x=\"10\" y=\"30\" fill=\"#370000\" "
                     "style=\"text-decoration: underline double\">Hlb</text><text x=\"10\" "
                     "y=\"30\" fill=\"#380000\" style=\"text-decoration: underline dotted\">Hlb"
                     "</text><text x=\"10\" y=\"30\" fill=\"#390000\" style=\"text-decoration: "
                     "underline wavy\">Hlb</text><text x=\"10\" y=\"30\" fill=\"#3a0000\" "
                     "style=\"text-decoration: underline 4px\">Hlb</text><text x=\"10\" y=\"30\" "
                     "fill=\"#3b0001\" text-decoration=\"underline\">Hlb</text><g fill=\"#3b0000\" "
                     "text-decoration=\"underline\"><text x=\"10\" y=\"30\" fill=\"#3b0002\">Hlb"
                     "</text></g><defs><text id=\"t\" x=\"10\" y=\"30\" fill=\"#3c0002\">Hlb</text>"
                     "</defs><g fill=\"#3c0000\" text-decoration=\"underline\"><use href=\"#t\"/>"
                     "</g></g></svg>"));
    CHECK(output_of(source, "svg-text-decoration-styles", ".svg", extra, &svg));
    /* A container's underline (CSS Text Decoration 3 §2.1), in its own fill, across the text
     * under it as the text's own, through a use too. */
    {
        static char own[1 << 12];
        CHECK(fill_path(&svg, "#3b0001", 0, own, sizeof(own)));
        CHECK(fill_path(&svg, "#3b0000", 0, a, sizeof(a)) && !strcmp(a, own));
        CHECK(fill_path(&svg, "#3c0000", 0, a, sizeof(a)) && !strcmp(a, own));
        CHECK(fill_path(&svg, "#3b0002", 0, a, sizeof(a)) &&
              fill_path(&svg, "#3c0002", 0, a, sizeof(a)));
    }
    {
        const double th = 100.0 / 64, top = 30 + 223.0 / 64, bottom = 30 + 323.0 / 64;

        static const struct
        {
            const char *fill;
            size_t subpaths;
            double box[4];
        } styled[] = {
            {"#360000", 6, {10, 30 + 223.0 / 64, 58, 30 + 323.0 / 64}},
            {"#370000", 2, {10, 30 + 223.0 / 64, 58, 30 + 473.0 / 64}},
            {"#380000",
             16,
             {10 - 50.0 / 64, 30 + 223.0 / 64, 10 + 15 * 200.0 / 64 + 50.0 / 64, 30 + 323.0 / 64}},
            {"#390000", 1, {10, 30 + 223.0 / 64, 58, 30 + 623.0 / 64}},
            {"#3a0000", 1, {10, 30 + 223.0 / 64, 58, 30 + 223.0 / 64 + 4}},
        };

        for (size_t k = 0; k < sizeof(styled) / sizeof(styled[0]); ++k)
        {
            double box[4];
            size_t subpaths = 0;
            CHECK(fill_path(&svg, styled[k].fill, 0, a, sizeof(a)));
            path_extent(a, box, &subpaths);
            bool placed = subpaths == styled[k].subpaths;
            for (size_t c = 0; placed && c < 4; ++c)
            {
                placed = box[c] > styled[k].box[c] - 1e-6 && box[c] < styled[k].box[c] + 1e-6;
            }
            if (!placed)
            {
                fprintf(stderr, "%s: %zu subpaths, %.9f %.9f %.9f %.9f\n", styled[k].fill, subpaths,
                        box[0], box[1], box[2], box[3]);
            }
            CHECK(placed);
        }
        /* The first dash and the last, cut at the end; the double's second band. */
        double v[8];
        CHECK(fill_path(&svg, "#360000", 0, a, sizeof(a)) &&
              sscanf(a, "M %lf %lf L %lf %lf L %lf %lf L %lf %lf Z", &v[0], &v[1], &v[2], &v[3],
                     &v[4], &v[5], &v[6], &v[7]) == 8);
        CHECK(near(v[0], 10) && near(v[2], (10 + 3 * th)) && near(v[1], top) && near(v[5], bottom));
        const char *last = strrchr(a, 'M');
        CHECK(last && sscanf(last, "M %lf %lf L %lf", &v[0], &v[1], &v[2]) == 3 &&
              near(v[0], (10 + 30 * th)) && near(v[2], 58));
        CHECK(fill_path(&svg, "#370000", 0, a, sizeof(a)));
        const char *second = strstr(a + 1, "M");
        CHECK(second &&
              sscanf(second, "M %lf %lf L %lf %lf L %lf %lf", &v[0], &v[1], &v[2], &v[3], &v[4],
                     &v[5]) == 6 &&
              near(v[1], (bottom + th / 2)) && near(v[5], (bottom + 1.5 * th)));
    }
    bytes_free(&svg);
    CHECK(output_of(source, "svg-text-decoration-styles", ".pdf", extra, &pdf));
    bytes_free(&pdf);
    puts("PASS SVG text stroked as shapes are, letter- and word-spaced, its white space preserved, "
         "a tspan clipped, filled with gradients across its glyph cells' box, and decorated");
    return true;
}

/* Points sampled along outline data `d` (absolute M, L, Q, C and Z, as the writers write them),
 * at most 0.004 units apart along each segment's control polygon, into `out` (x, y pairs, room
 * for `room`); their count. */
static size_t outline_samples(const char *d, double (*out)[2], size_t room)
{
    size_t n = 0;
    double pen[2] = {0, 0}, start[2] = {0, 0};
    for (const char *c = d; *c;)
    {
        const char verb = *c;
        if (verb != 'M' && verb != 'L' && verb != 'Q' && verb != 'C' && verb != 'Z')
        {
            ++c;
            continue;
        }
        ++c;
        const size_t points = verb == 'Q' ? 2 : verb == 'C' ? 3 : verb == 'Z' ? 0 : 1;
        double p[4][2] = {{pen[0], pen[1]}};
        for (size_t i = 0; i < points; ++i)
        {
            char *end;
            p[i + 1][0] = strtod(c, &end);
            p[i + 1][1] = strtod(end, &end);
            c = end;
        }
        if (verb == 'M')
        {
            memcpy(start, p[1], sizeof(start));
            memcpy(pen, p[1], sizeof(pen));
            continue;
        }
        size_t degree = points;
        if (verb == 'Z')
        {
            memcpy(p[1], start, sizeof(start));
            degree = 1;
        }
        double reach = 0;
        for (size_t i = 0; i < degree; ++i)
        {
            const double dx = p[i + 1][0] - p[i][0], dy = p[i + 1][1] - p[i][1];
            reach += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        }
        const size_t steps = (size_t)(reach / 0.004) + 8;
        for (size_t k = 0; k <= steps && n < room; ++k)
        {
            const double t = (double)k / (double)steps, u = 1 - t;
            for (size_t axis = 0; axis < 2; ++axis)
            {
                out[n][axis] =
                    degree == 1   ? u * p[0][axis] + t * p[1][axis]
                    : degree == 2 ? u * u * p[0][axis] + 2 * u * t * p[1][axis] + t * t * p[2][axis]
                                  : u * u * u * p[0][axis] + 3 * u * u * t * p[1][axis] +
                                        3 * u * t * t * p[2][axis] + t * t * t * p[3][axis];
            }
            ++n;
        }
        memcpy(pen, p[degree], sizeof(pen));
    }
    return n;
}

/* Whether an upright decoration's pieces (`cut`, rectangles as the writers write them) are its
 * whole band (`whole`, one rectangle) less the gaps where the text's ink (`ink`, its outline
 * data) crosses the band from `low` to `high` (y, down), each widened by the line's thickness
 * on either side: each piece the band's height, inside it and in order; no ink sample in the
 * band within a thickness of a piece; each end of a piece inside the band a thickness from an
 * ink sample (to 0.02 units, the sampling's reach); *pieces their count. */
static bool skips_ink(const char *cut, const char *whole, const char *ink, double low, double high,
                      size_t *pieces)
{
    static double samples[1 << 20][2];
    const size_t count = outline_samples(ink, samples, sizeof(samples) / sizeof(samples[0]));
    double band[4], piece[64][4];
    size_t one = 0;
    path_extent(whole, band, &one);
    CHECK(one == 1 && count > 0 && count < sizeof(samples) / sizeof(samples[0]));
    const double th = band[3] - band[1], tol = 0.02;
    *pieces = 0;
    for (const char *m = strchr(cut, 'M'); m; m = strchr(m + 1, 'M'))
    {
        CHECK(*pieces < 64);
        double *v = piece[*pieces];
        double q[8];
        CHECK(sscanf(m, "M %lf %lf L %lf %lf L %lf %lf L %lf %lf Z", &q[0], &q[1], &q[2], &q[3],
                     &q[4], &q[5], &q[6], &q[7]) == 8);
        v[0] = q[0];
        v[1] = q[1];
        v[2] = q[4];
        v[3] = q[5];
        CHECK(near(v[1], band[1]) && near(v[3], band[3]) && near(q[2], v[2]) && near(q[6], v[0]) &&
              v[0] < v[2] && v[0] > band[0] - 1e-6 && v[2] < band[2] + 1e-6 &&
              (!*pieces || v[0] > piece[*pieces - 1][2]));
        ++*pieces;
    }
    for (size_t k = 0; k < *pieces; ++k)
    {
        bool near_left = piece[k][0]<band[0] + 1e-6, near_right = piece[k][2]> band[2] - 1e-6;
        for (size_t i = 0; i < count; ++i)
        {
            const double x = samples[i][0], y = samples[i][1];
            if (y < low || y > high)
            {
                continue;
            }
            CHECK(x <= piece[k][0] - th + tol || x >= piece[k][2] + th - tol);
            const double left = x - (piece[k][0] - th), right = x - (piece[k][2] + th);
            near_left |= left < tol && left > -tol;
            near_right |= right < tol && right > -tol;
        }
        if (!near_left || !near_right)
        {
            fprintf(stderr, "piece %zu from %.6f to %.6f: no ink a thickness from its %s\n", k,
                    piece[k][0], piece[k][2], near_left ? "right" : "left");
        }
        CHECK(near_left && near_right);
    }
    return true;
}

static int by_x(const void *a, const void *b)
{
    const double x = ((const double *)a)[0], y = ((const double *)b)[0];
    return (x > y) - (x < y);
}

/* Whether a styled decoration's outline (`deco`) keeps clear of the text's ink (`ink`) in its
 * reach from `low` to `high` (y, down) by its thickness `th` (less 0.02 units, the sampling's
 * reach) along x, its outline sampled as the ink is; *drawn whether it drew anything. */
static bool clear_of_ink(const char *deco, const char *ink, double low, double high, double th,
                         bool *drawn)
{
    static double inked[1 << 20][2], line[1 << 18][2];
    const size_t count = outline_samples(ink, inked, sizeof(inked) / sizeof(inked[0]));
    const size_t points = outline_samples(deco, line, sizeof(line) / sizeof(line[0]));
    CHECK(count < sizeof(inked) / sizeof(inked[0]) && points < sizeof(line) / sizeof(line[0]));
    *drawn = points > 0;
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (inked[i][1] >= low && inked[i][1] <= high)
        {
            inked[kept][0] = inked[i][0];
            inked[kept++][1] = inked[i][1];
        }
    }
    /* By x, so each point of the line needs only the ink nearest it on either side. */
    qsort(inked, kept, sizeof(inked[0]), by_x);
    const double reach = th - 0.02;
    for (size_t k = 0; k < points; ++k)
    {
        size_t lo = 0, hi = kept;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (inked[mid][0] < line[k][0])
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (size_t i = lo ? lo - 1 : 0; i < kept && i <= lo; ++i)
        {
            const double dx = line[k][0] - inked[i][0];
            if (dx < reach && dx > -reach)
            {
                fprintf(stderr, "a decoration's point (%.4f, %.4f) %.4f from ink at (%.4f, %.4f)\n",
                        line[k][0], line[k][1], dx, inked[i][0], inked[i][1]);
                return false;
            }
        }
    }
    return true;
}

/* Decorations skip ink (text-decoration-skip-ink, CSS Text Decoration 4 §2.6): an
 * underline and an overline are cut where the glyphs' outlines cross their band, a thickness
 * wide either side, checked against the outlines the writers wrote, sampled; a line-through is
 * never cut; `none` (set on the text or inherited from a group) keeps them whole and a tspan's
 * value does not govern its text's line; under `auto` a Han run's underline is whole, under
 * `all` cut. */
static bool svg_skip_ink_evidence(void)
{
    char dir[1100], path[1200], command[4096];
    snprintf(dir, sizeof(dir), "%s/svg-skip-ink", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' "
             "'%s/fonts/tinos.ttf' && cp '%s/tests/fonts/droid-japanese/DroidSansJapanese.ttf' "
             "'%s/fonts/droid.ttf'",
             dir, root, dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char source[] = "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
                                 "\\font(\"Droid\",file:\"fonts/droid.ttf\")\n"
                                 "\\page(p,width:4in,height:4in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    snprintf(path, sizeof(path), "%s/label.svg", dir);
    CHECK(write_text(
        path,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"2in\" "
        "viewBox=\"0 0 200 200\"><g font-family=\"Tinos\" font-size=\"32\">"
        "<text x=\"10\" y=\"30\" fill=\"#400000\" text-decoration=\"underline\">gjp yo</text>"
        "<text x=\"10\" y=\"30\" fill=\"#400001\" style=\"text-decoration: underline; "
        "text-decoration-skip-ink: none\">gjp yo</text>"
        "<g style=\"text-decoration-skip-ink: none\"><text x=\"10\" y=\"30\" fill=\"#400002\" "
        "text-decoration=\"underline\">gjp yo</text></g>"
        "<text x=\"10\" y=\"30\" fill=\"#400003\" text-decoration=\"underline\">gj<tspan "
        "style=\"text-decoration-skip-ink: none\">p</tspan> yo</text>"
        "<text x=\"10\" y=\"80\" fill=\"#410000\" style=\"text-decoration: overline; "
        "text-decoration-skip-ink: all\">a<tspan font-size=\"48\">bl\u00c9</tspan>a</text>"
        "<text x=\"10\" y=\"80\" fill=\"#410001\" style=\"text-decoration: overline; "
        "text-decoration-skip-ink: none\">a<tspan font-size=\"48\">bl\u00c9</tspan>a</text>"
        "<text x=\"10\" y=\"120\" fill=\"#420000\" text-decoration=\"line-through\">gjp</text>"
        "<text x=\"10\" y=\"120\" fill=\"#420001\" style=\"text-decoration: line-through; "
        "text-decoration-skip-ink: none\">gjp</text>"
        "<text x=\"110\" y=\"30\" fill=\"#440000\" style=\"text-decoration: underline "
        "dotted\">gjp yo</text>"
        "<text x=\"110\" y=\"30\" fill=\"#440001\" style=\"text-decoration: underline "
        "dashed\">gjp yo</text>"
        "<text x=\"110\" y=\"30\" fill=\"#440002\" style=\"text-decoration: underline "
        "wavy\">gjp yo</text>"
        "<text x=\"110\" y=\"30\" fill=\"#440003\" style=\"text-decoration: underline "
        "double\">gjp yo</text>"
        "<text x=\"10\" y=\"170\" font-family=\"Droid\" fill=\"#430000\" "
        "text-decoration=\"underline\">\u6f22\u5b57</text>"
        "<text x=\"10\" y=\"170\" font-family=\"Droid\" fill=\"#430001\" "
        "style=\"text-decoration: underline; text-decoration-skip-ink: none\">\u6f22\u5b57</text>"
        "<text x=\"10\" y=\"170\" font-family=\"Droid\" fill=\"#430002\" "
        "style=\"text-decoration: underline; text-decoration-skip-ink: all\">\u6f22\u5b57</text>"
        "</g></svg>"));
    bytes svg = {0};
    CHECK(output_of(source, "svg-skip-ink", ".svg", extra, &svg));
    static char cut[1 << 14], whole[1 << 14], ink[1 << 17], other[1 << 16];
    size_t pieces = 0;
    /* Tinos at 32 units: the underline from 223/64 to 323/64 below the baseline at 30, the
     * overline from the ascender, 1825/64, up 100/64. */
    const double under[2] = {30 + 223.0 / 64, 30 + 323.0 / 64},
                 over[2] = {80 - 1925.0 / 64, 80 - 1825.0 / 64};
    CHECK(fill_path(&svg, "#400000", 0, cut, sizeof(cut)) &&
          fill_path(&svg, "#400001", 0, whole, sizeof(whole)) &&
          fill_path(&svg, "#400000", 1, ink, sizeof(ink)));
    CHECK(skips_ink(cut, whole, ink, under[0], under[1], &pieces) && pieces >= 2);
    const size_t descenders = pieces;
    /* `none` inherited from a group keeps the line whole; a tspan's own does not govern it. */
    CHECK(fill_path(&svg, "#400002", 0, other, sizeof(other)) && !strcmp(other, whole));
    CHECK(fill_path(&svg, "#400003", 0, other, sizeof(other)) && !strcmp(other, cut));
    /* An overline at the text's size over a larger tspan's ascenders and accent, under `all`:
     * the ink of its three runs. */
    CHECK(fill_path(&svg, "#410000", 0, cut, sizeof(cut)) &&
          fill_path(&svg, "#410001", 0, whole, sizeof(whole)));
    ink[0] = 0;
    for (size_t run = 1; run <= 3; ++run)
    {
        CHECK(fill_path(&svg, "#410000", run, other, sizeof(other)) &&
              append_path(ink, sizeof(ink), other));
    }
    CHECK(skips_ink(cut, whole, ink, over[0], over[1], &pieces) && pieces >= 2);
    /* A line-through is never cut. */
    CHECK(fill_path(&svg, "#420000", 1, cut, sizeof(cut)) &&
          fill_path(&svg, "#420001", 1, whole, sizeof(whole)) && !strcmp(cut, whole));
    /* Each style cut where it falls, clear of the ink over its reach: dots and dashes in part,
     * the wave's outline, both bands of a double line. */
    {
        const double th = 100.0 / 64;

        static const struct
        {
            const char *fill;
            double low, high;
        } styles[] = {{"#440000", 30 + 223.0 / 64, 30 + 323.0 / 64},
                      {"#440001", 30 + 223.0 / 64, 30 + 323.0 / 64},
                      {"#440002", 30 + 223.0 / 64, 30 + 623.0 / 64},
                      {"#440003", 30 + 223.0 / 64, 30 + 473.0 / 64}};

        for (size_t k = 0; k < sizeof(styles) / sizeof(styles[0]); ++k)
        {
            bool drawn = false;
            CHECK(fill_path(&svg, styles[k].fill, 0, cut, sizeof(cut)) &&
                  fill_path(&svg, styles[k].fill, 1, ink, sizeof(ink)) &&
                  clear_of_ink(cut, ink, styles[k].low, styles[k].high, th, &drawn) && drawn);
        }
    }
    /* Han under `auto`: whole; under `all`: cut as its ink crosses. */
    CHECK(fill_path(&svg, "#430000", 0, cut, sizeof(cut)) &&
          fill_path(&svg, "#430001", 0, whole, sizeof(whole)) && !strcmp(cut, whole));
    double box[4];
    size_t one = 0;
    path_extent(whole, box, &one);
    CHECK(fill_path(&svg, "#430002", 0, cut, sizeof(cut)) &&
          fill_path(&svg, "#430002", 1, ink, sizeof(ink)));
    CHECK(skips_ink(cut, whole, ink, box[1], box[3], &pieces));
    printf("SVG skip-ink: %zu pieces under gjp yo, %zu under the Han text with all\n", descenders,
           pieces);
    bytes_free(&svg);
    bytes pdf = {0};
    CHECK(output_of(source, "svg-skip-ink", ".pdf", extra, &pdf));
    bytes_free(&pdf);
    puts("PASS SVG decorations skip ink: an underline and overline cut a thickness clear of the "
         "glyphs' outlines, a line-through whole, none inherited, Han whole under auto");
    return true;
}

static bool white(const image *m, size_t x, size_t y)
{
    const unsigned char *p = m->pixels + (y * m->width + x) * 3;
    return p[0] > 250 && p[1] > 250 && p[2] > 250;
}

/* Native underlines and overlines skip ink (LANGUAGE §5), by the
 * algorithm an SVG's decorations take (svg_skip_ink_evidence): checked against what a reader
 * sees. The PDF, rendered without anti-aliasing, of red text with a blue underline cut, drawn
 * whole (`skip: false`) and absent: every blue pixel of the cut line is one of the whole line's,
 * at least its thickness (less a pixel's rounding) from any red ink in its band, and where the
 * line is cut the ink is; the cut line's parts are the SVG's rule elements, end for end. An
 * overline over accents is cut too; a strike and an underline under Han are whole. */
static bool native_skip_ink_evidence(void)
{
    if (run("command -v pdftoppm >/dev/null 2>&1"))
    {
        puts("SKIP native skip-ink: pdftoppm is not installed");
        return true;
    }
    char dir[1100], command[4096];
    snprintf(dir, sizeof(dir), "%s/native-skip-ink", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' "
             "'%s/fonts/tinos.ttf' && cp '%s/tests/fonts/droid-japanese/DroidSansJapanese.ttf' "
             "'%s/fonts/droid.ttf'",
             dir, root, dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char page[] =
        "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
        "\\font(\"Droid\",file:\"fonts/droid.ttf\")\n"
        "\\style(basic,font-family:\"Tinos\",font-size:40pt,color:(r:255,g:0,b:0))\n"
        "\\document(style:basic)\n"
        "\\paginate(t,width:5in,height:2in,margin:0.25in){\\format(%s){%s}}\n";
    static const char *const lines[3] = {"underline:(paint:(r:0,g:0,b:255))",
                                         "underline:(paint:(r:0,g:0,b:255),skip:false)",
                                         "underline:none"};
    image m[3];
    bytes svg = {0};
    for (size_t k = 0; k < 3; ++k)
    {
        char source[1024], name[64], pdf[1300];
        snprintf(source, sizeof(source), page, lines[k], "ag ap ay a");
        snprintf(name, sizeof(name), "native-skip-ink-%zu", k);
        bytes out = {0};
        CHECK(output_of(source, name, ".pdf", extra, &out));
        bytes_free(&out);
        if (!k)
        {
            CHECK(output_of(source, name, ".svg", extra, &svg));
        }
        snprintf(pdf, sizeof(pdf), "%s/%s.pdf", work, name);
        snprintf(command, sizeof(command),
                 "pdftoppm -r 144 -aa no -aaVector no -singlefile '%s' '%s/%s'", pdf, work, name);
        CHECK(run(command) == 0);
        snprintf(pdf, sizeof(pdf), "%s/%s.ppm", work, name);
        CHECK(ppm_read(pdf, &m[k]));
        CHECK(m[k].width == m[0].width && m[k].height == m[0].height);
    }
    const size_t w = m[0].width, h = m[0].height;
#define PIXEL(k, x, y) (m[k].pixels + ((y) * w + (x)) * 3)
#define BLUE(p) ((p)[2] > 200 && (p)[0] < 60 && (p)[1] < 60)
#define RED(p) ((p)[0] > 200 && (p)[1] < 60 && (p)[2] < 60)
    /* The band: the rows the whole line paints. */
    size_t top = SIZE_MAX, bottom = 0, whole = 0, cut = 0;
    for (size_t y = 0; y < h; ++y)
    {
        for (size_t x = 0; x < w; ++x)
        {
            if (BLUE(PIXEL(1, x, y)))
            {
                top = y < top ? y : top;
                bottom = y > bottom ? y : bottom;
                ++whole;
            }
        }
    }
    CHECK(top <= bottom && bottom - top < 12);
    const size_t thickness = bottom - top + 1;
    /* Each column's ink in the band, from the text alone. */
    static bool ink[4096];
    CHECK(w <= sizeof(ink));
    for (size_t x = 0; x < w; ++x)
    {
        ink[x] = false;
        for (size_t y = top; y <= bottom; ++y)
        {
            ink[x] |= RED(PIXEL(2, x, y));
        }
    }
    /* The cut line: within the whole one, clear of the ink, in runs. */
    size_t runs = 0, run_start[32], run_end[32];
    bool previous = false;
    for (size_t x = 0; x < w; ++x)
    {
        bool blue = false;
        for (size_t y = 0; y < h; ++y)
        {
            const bool here = BLUE(PIXEL(0, x, y));
            CHECK(!here || BLUE(PIXEL(1, x, y)));
            blue |= here;
            cut += here;
        }
        if (blue)
        {
            for (size_t d = 0; d + 1 < thickness; ++d)
            {
                CHECK((x < d || !ink[x - d]) && (x + d >= w || !ink[x + d]));
            }
        }
        if (blue && !previous)
        {
            CHECK(runs < 32);
            run_start[runs] = x;
        }
        if (!blue && previous)
        {
            run_end[runs++] = x;
        }
        previous = blue;
    }
    CHECK(!previous);
    /* g, p and y cross it apart: at least three gaps inside the line, so four parts. */
    CHECK(runs >= 4 && cut < whole);
    /* The SVG's parts are the PDF's: each element's ends, in inches, at its run's to a pixel. */
    CHECK(count(&svg, "data-rule") == runs);
    const char *at = (const char *)svg.data;
    for (size_t k = 0; k < runs; ++k)
    {
        at = strstr(at, "data-rule=");
        CHECK(at);
        const char *d = strstr(at, " d=\"M ");
        double x0 = 0, y0 = 0, x1 = 0;
        CHECK(d && sscanf(d, " d=\"M %lf %lf L %lf", &x0, &y0, &x1) == 3);
        if (!(x0 * 144 - (double)run_start[k] < 1.5 && (double)run_start[k] - x0 * 144 < 1.5) ||
            !(x1 * 144 - (double)run_end[k] < 1.5 && (double)run_end[k] - x1 * 144 < 1.5))
        {
            fprintf(stderr, "native skip-ink part %zu: SVG %.2f to %.2f px, PDF %zu to %zu\n", k,
                    x0 * 144, x1 * 144, run_start[k], run_end[k]);
            return false;
        }
        at = d;
    }
    bytes_free(&svg);
    for (size_t k = 0; k < 3; ++k)
    {
        bytes_free(&m[k].raw);
    }
#undef PIXEL
#undef BLUE
#undef RED

    /* An overline lowered through accents and ascenders cut (the face's own stands clear of
     * Tinos's tallest accents); drawn whole by `skip: false`; a strike never
     * cut, and refusing `skip`; Han under its underline whole, the Latin beside it cut. */
    static const struct
    {
        const char *format, *text;
        size_t rules; /* SIZE_MAX: more than one. */
    } kinds[] = {{"overline:(offset:-27pt)", "\xc3\x85l\xc3\x89", SIZE_MAX},
                 {"overline:(offset:-27pt,skip:false)", "\xc3\x85l\xc3\x89", 1},
                 {"strike:true", "gjp", 1},
                 {"underline:true,font-family:\"Droid\"", "\xe6\xbc\xa2\xe5\xad\x97", 1},
                 {"underline:true", "\\format(font-family:\"Droid\"){\xe6\xbc\xa2\xe5\xad\x97}gy",
                  SIZE_MAX}};

    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k)
    {
        char source[1024], name[64];
        snprintf(source, sizeof(source), page, kinds[k].format, kinds[k].text);
        snprintf(name, sizeof(name), "native-skip-ink-kind-%zu", k);
        CHECK(output_of(source, name, ".svg", extra, &svg));
        const size_t n = count(&svg, "data-rule");
        if (kinds[k].rules == SIZE_MAX ? n < 2 : n != kinds[k].rules)
        {
            fprintf(stderr, "native skip-ink %s: %zu rules\n", kinds[k].format, n);
            return false;
        }
        bytes_free(&svg);
    }
    char source[1024];
    snprintf(source, sizeof(source), page, "strike:(skip:false)", "gjp");
    CHECK(compile_as(source, "native-skip-ink-strike", ".svg", extra) != 0);
    printf("native skip-ink: %zu parts under ag ap ay a\n", runs);
    puts("PASS native underlines and overlines skip ink: cut a thickness clear of the glyphs, "
         "PDF and SVG alike; skip: false whole; strike and Han whole");
    return true;
}

/* A text-stroke goes along the edges of the text's own lines too, in its own colour or the text's
 * (LANGUAGE "Text lines"), unless a line writes its own width, which is drawn as written; and an
 * underline's gaps stand clear of the stroked letters. At two sizes, one style in em: the SVG's
 * rule elements measured against the same line without the stroke, and against the PDF as a reader
 * sees it, rendered with the line and with the letters alone. */
static bool strokes_reach_lines(void)
{
    const bool renders = !run("command -v pdftoppm >/dev/null 2>&1");
    static const char page[] = "\\document(margin:0.5in)\n\\paginate(t,width:3in,height:1.5in){"
                               "\\format(font-family:\"Tinos\",font-size:%s%s%s){ag ap ay a}}\n";

    static const struct
    {
        const char *text;
        double points;
    } sizes[] = {{"12pt", 12}, {"24pt", 24}};

    static const struct
    {
        const char *text, *color;
    } strokes[] = {{",text-stroke:(width:0.05em)", "#000000"},
                   {",text-stroke:(paint:(r:0,g:0,b:255),width:0.05em,join:round)", "#0000ff"}};

    static const struct
    {
        const char *text;
        double width; /* Its own, in em; zero: the face's, which the stroke reaches. */
        bool cut;     /* Round descenders. */
    } lines[] = {{",underline:true", 0, true},
                 {",underline:(offset:0.2em)", 0, true},
                 {",underline:(paint:(r:255,g:0,b:0),dash:[40pt])", 0, true},
                 {",strike:true", 0, false},
                 {",overline:true", 0, false},
                 {",underline:(width:0.1em,offset:0.2em)", 0.1, true},
                 {",overline:(width:0.1em,offset:-0.8em)", 0.1, false},
                 {",strike:(width:0.04em)", 0.04, false}};

    static const double inch = 288; /* Pixels. */

    for (size_t n = 0; n < sizeof(sizes) / sizeof(*sizes); ++n)
    {
        for (size_t c = 0; c < sizeof(strokes) / sizeof(*strokes); ++c)
        {
            image letters = {0};
            for (size_t k = 0; k <= sizeof(lines) / sizeof(*lines); ++k)
            {
                /* The letters alone first, then each line. */
                const bool alone = !k;
                char source[1024], name[64], path[1300], command[4096];
                snprintf(name, sizeof(name), "stroked-line-%zu-%zu-%zu", n, c, k);
                image seen = {0};
                bytes svg = {0}, plain = {0}, pdf = {0};
                snprintf(source, sizeof(source), page, sizes[n].text, strokes[c].text,
                         alone ? "" : lines[k - 1].text);
                CHECK(output_of(source, name, ".svg", "--format svg", &svg));
                if (renders)
                {
                    CHECK(output_of(source, name, ".pdf", "", &pdf));
                    bytes_free(&pdf);
                    snprintf(command, sizeof(command),
                             "pdftoppm -r %.0f -aa no -aaVector no -singlefile '%s/%s.pdf' '%s/%s'",
                             inch, work, name, work, name);
                    CHECK(run(command) == 0);
                    snprintf(path, sizeof(path), "%s/%s.ppm", work, name);
                    CHECK(ppm_read(path, &seen));
                }
                if (alone)
                {
                    CHECK(!count(&svg, "data-rule"));
                    bytes_free(&svg);
                    letters = seen;
                    continue;
                }
                snprintf(source, sizeof(source), page, sizes[n].text, "", lines[k - 1].text);
                snprintf(path, sizeof(path), "%s-plain", name);
                CHECK(output_of(source, path, ".svg", "--format svg", &plain));
                /* The pen along its edges, or none for its own width. */
                const bool stroked = !(lines[k - 1].width > 0);
                char pen[128];
                snprintf(pen, sizeof(pen), " stroke=\"%s\" stroke-width=\"%.9f\"%s",
                         strokes[c].color, 0.05 * sizes[n].points / 72,
                         c ? " stroke-linejoin=\"round\"" : "");
                const double half = stroked ? 0.05 * sizes[n].points / 72 / 2 : 0;
                double band[2] = {0};
                CHECK(strstr((const char *)plain.data, "data-rule") &&
                      sscanf(strstr(strstr((const char *)plain.data, "data-rule"), " d=\"M "),
                             " d=\"M %*f %lf L %*f %*f L %*f %lf", &band[0], &band[1]) == 2);
                if (!stroked)
                {
                    const double width = lines[k - 1].width * sizes[n].points / 72;
                    CHECK(fabs(band[1] - band[0] - width) < 2e-9);
                }
                size_t parts = 0;
                double end = 0;
                for (const char *at = (const char *)svg.data; (at = strstr(at, "data-rule="));
                     ++parts)
                {
                    const char *close = strstr(at, "/>"), *d = strstr(at, " d=\"M "),
                               *drawn = strstr(at, pen);
                    double x[2], y[2];
                    CHECK(close && d && (stroked == (drawn && drawn < close)) &&
                          sscanf(d, " d=\"M %lf %lf L %lf %*f L %*f %lf", &x[0], &y[0], &x[1],
                                 &y[1]) == 4);
                    /* Where the line without the stroke is. */
                    CHECK(fabs(y[0] - band[0]) < 2e-9 && fabs(y[1] - band[1]) < 2e-9);
                    at = close;
                    if (!renders)
                    {
                        continue;
                    }
                    /* What a reader sees: ink where the SVG draws it, and the letters' own no
                     * nearer a cut line than its thickness, both to a pixel. */
                    const double thick = band[1] - band[0] + 2 * half;
                    const size_t top = (size_t)ceil((band[0] - half) * inch + 1),
                                 bottom = (size_t)floor((band[1] + half) * inch - 1);
                    const double left = (x[0] - half) * inch, right = (x[1] + half) * inch;
                    CHECK(top < seen.height && bottom < seen.height && right < (double)seen.width);
                    for (size_t row = top; row <= bottom; ++row)
                    {
                        for (size_t px = (size_t)ceil(left + 1); (double)px + 2 < right; ++px)
                        {
                            CHECK(!white(&seen, px, row));
                        }
                        if (!lines[k - 1].cut)
                        {
                            continue;
                        }
                        const double clear = thick * inch - 2;
                        for (size_t px = (size_t)(left > clear ? left - clear : 0);
                             (double)px < right + clear && px < seen.width; ++px)
                        {
                            if (!white(&letters, px, row))
                            {
                                fprintf(stderr,
                                        "%s: a letter at %zu,%zu, the line from %.1f to %.1f\n",
                                        name, px, row, left, right);
                                return false;
                            }
                        }
                        /* And nothing between two parts but letters. */
                        for (size_t px = (size_t)ceil(end + 1); end > 0 && (double)px + 2 < left;
                             ++px)
                        {
                            CHECK(white(&seen, px, row) || !white(&letters, px, row));
                        }
                    }
                    end = right;
                }
                CHECK(lines[k - 1].cut ? parts >= 3 : parts == 1);
                bytes_free(&svg);
                bytes_free(&plain);
                bytes_free(&seen.raw);
            }
            bytes_free(&letters.raw);
        }
    }
    puts("PASS a text-stroke goes along its text's lines but those with their own width, and a "
         "line's gaps stand clear of stroked letters: two sizes, SVG and PDF alike");
    return true;
}

/* Letter spacing goes between typographic character units (CSS Text 3 §8): the
 * engine's `tracking` and SVG `letter-spacing` keep a conjunct whole (Noto Sans Devanagari's ल्म is
 * two shaping clusters, a half form and its consonant, in one grapheme cluster: no spacing
 * between them), keep Arabic's joining forms and required lam-alef (Amiri: the same glyphs as
 * untracked), and turn optional ligatures off (Source Serif's fi: two glyphs, each spaced). */
static bool letter_spacing_cluster_evidence(void)
{
    char dir[1100], command[8192];
    snprintf(dir, sizeof(dir), "%s/spacing-clusters", work);
    snprintf(command, sizeof(command),
             "mkdir -p '%s/fonts' && cp '%s/dependencies/harfbuzz/test/subset/data/fonts/"
             "NotoSansDevanagari-Regular.ttf' '%s/fonts/deva.ttf' && cp '%s/dependencies/harfbuzz/"
             "test/subset/data/fonts/Amiri-Regular.ttf' '%s/fonts/amiri.ttf' && cp "
             "'%s/tests/fonts/source-serif/SourceSerif4-Regular.otf' '%s/fonts/serif.otf'",
             dir, root, dir, root, dir, root, dir);
    CHECK(run(command) == 0);
    char extra[1200];
    snprintf(extra, sizeof(extra), "--library-root '%s'", dir);
    static const char page[] =
        "\\font(\"Noto Sans Devanagari\",file:\"fonts/deva.ttf\")\n"
        "\\font(\"Amiri\",file:\"fonts/amiri.ttf\")\n"
        "\\font(\"Source Serif 4\",file:\"fonts/serif.otf\")\n"
        "\\style(basic,font-family:\"%s\",font-size:12pt)\n\\document(style:basic)\n"
        "\\paginate(t,width:5in,height:3in){%s%s%s}\n";
    /* क्ष 0, मा 9 (म, then ा at 12), space 15, फ़ि 16, ल् 25 (a half form, joined to) म 31. */
    static const char deva[] = "\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\xb7\xe0\xa4\xae\xe0\xa4\xbe "
                               "\xe0\xa4\xab\xe0\xa4\xbc\xe0\xa4\xbf\xe0\xa4\xb2\xe0\xa5\x8d"
                               "\xe0\xa4\xae";
    /* سلام لله */
    static const char arabic[] = "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 \xd9\x84\xd9\x84\xd9\x87";

    static const struct
    {
        const char *family, *text;
    } cases[] = {{"Noto Sans Devanagari", deva}, {"Amiri", arabic}, {"Source Serif 4", "fifl"}};

    static drawn_glyph g[2][3][64];
    static long long x[2][3][64];
    static unsigned long long line[64];
    size_t n[2][3];
    for (size_t c = 0; c < 3; ++c)
    {
        for (size_t tracked = 0; tracked < 2; ++tracked)
        {
            char source[2048], name[64];
            snprintf(source, sizeof(source), page, cases[c].family,
                     tracked ? "\\format(tracking:0.25em){" : "", cases[c].text,
                     tracked ? "}" : "");
            snprintf(name, sizeof(name), "spacing-clusters-%zu-%zu", c, tracked);
            bytes svg = {0};
            CHECK(output_of(source, name, ".svg", extra, &svg));
            n[tracked][c] = drawn_glyphs(&svg, g[tracked][c], 64);
            CHECK(svg_glyphs(&svg, line, x[tracked][c], 64) == n[tracked][c]);
            bytes_free(&svg);
            CHECK(n[tracked][c] != SIZE_MAX && n[tracked][c] > 1);
        }
    }
    /* Devanagari: the same glyphs, each moved by the spacing of the units before it; मा's sign
     * moved as its consonant and the half form's consonant as the half form, so no spacing stands
     * inside a unit (the engine's clusters are its characters: म and ा are two). */
    const long long amount = 178956971; /* round(round(2^32 / 6) / 4) */
    CHECK(n[0][0] == n[1][0]);
    for (size_t k = 0; k < n[0][0]; ++k)
    {
        const unsigned long long at = g[0][0][k].logical;
        const long long units = (at >= 9) + (at >= 15) + (at >= 25); /* क्ष, मा, फ़ि end. */
        const long long moved = x[1][0][k] - x[0][0][k];
        if (g[0][0][k].glyph != g[1][0][k].glyph || moved - units * amount > 1 ||
            units * amount - moved > 1)
        {
            fprintf(stderr, "tracked Devanagari glyph %zu at %llu moved %lld, not %lld\n", k, at,
                    moved, units * amount);
            return false;
        }
    }
    /* Arabic: its joining forms and lam-alef kept, glyph for glyph. */
    CHECK(n[0][1] == n[1][1]);
    for (size_t k = 0; k < n[0][1]; ++k)
    {
        CHECK(g[0][1][k].glyph == g[1][1][k].glyph);
    }
    /* Latin: fi and fl set as ligatures plain, as four letters tracked. */
    CHECK(n[0][2] == 2 && n[1][2] == 4);
    /* A letter and its zero-advance mark (कं; x and U+0301 in Tinos) take one amount, after the
     * mark: the mark stands on its letter, the next letter one amount on. */
    static const char marked[] =
        "\\font(\"Noto Sans Devanagari\",file:\"fonts/deva.ttf\")\n"
        "\\font(\"Tinos\",file:\"fonts/tinos.ttf\")\n"
        "\\style(basic,font-family:\"Noto Sans Devanagari\",font-size:12pt)\n"
        "\\document(style:basic)\n\\paginate(t,width:5in,height:3in){%s\xe0\xa4\x95\xe0\xa4"
        "\x82\xe0\xa4\x95 \\format(font-family:\"Tinos\"){x\xcc\x81x}%s}\n";
    snprintf(command, sizeof(command),
             "cp '%s/dependencies/fonts/tinos/Tinos-Regular.ttf' '%s/fonts/tinos.ttf'", root, dir);
    CHECK(run(command) == 0);
    long long mx[2][16];
    for (size_t tracked = 0; tracked < 2; ++tracked)
    {
        char text[2048], name[64];
        snprintf(text, sizeof(text), marked, tracked ? "\\format(tracking:0.25em){" : "",
                 tracked ? "}" : "");
        snprintf(name, sizeof(name), "spacing-clusters-marks-%zu", tracked);
        bytes svg = {0};
        CHECK(output_of(text, name, ".svg", extra, &svg));
        CHECK(svg_glyphs(&svg, line, mx[tracked], 16) == 7);
        bytes_free(&svg);
    }
    /* क ं क space x ́ x: the units before each glyph. */
    static const long long before[7] = {0, 0, 1, 2, 2, 2, 3};
    for (size_t k = 0; k < 7; ++k)
    {
        const long long moved = mx[1][k] - mx[0][k];
        if (moved - before[k] * amount > 1 || before[k] * amount - moved > 1)
        {
            fprintf(stderr, "tracked mark glyph %zu moved %lld, not %lld\n", k, moved,
                    before[k] * amount);
            return false;
        }
    }

    /* SVG letter-spacing: the same Devanagari as a dx after each unit (none inside ल्म). */
    static const char source[] = "\\font(\"Noto Sans Devanagari\",file:\"fonts/deva.ttf\")\n"
                                 "\\page(p,width:4in,height:3in){\n"
                                 "\\image(\"label.svg\",x:1in,y:1in)\n}\n";
    char drawing[2048], path[1200];
    snprintf(drawing, sizeof(drawing),
             "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2in\" height=\"1in\" "
             "viewBox=\"0 0 200 100\"><g font-family=\"Noto Sans Devanagari\" font-size=\"24\">"
             "<text x=\"10\" y=\"40\" letter-spacing=\"5\" fill=\"#010000\">%s</text>"
             "<text x=\"10\" y=\"40\" dx=\"0 0 0 5 0 5 5 0 0 5\" fill=\"#010001\">%s</text>"
             "<text x=\"10\" y=\"40\" dx=\"0 0 0 5 0 5 5 0 0 5 0 5\" fill=\"#010002\">%s</text>"
             "</g></svg>",
             deva, deva, deva);
    snprintf(path, sizeof(path), "%s/label.svg", dir);
    CHECK(write_text(path, drawing));
    bytes svg = {0};
    CHECK(output_of(source, "spacing-clusters-svg", ".svg", extra, &svg));
    static char a[1 << 16], b[1 << 16];
    CHECK(fill_path(&svg, "#010000", 0, a, sizeof(a)) &&
          fill_path(&svg, "#010001", 0, b, sizeof(b)));
    if (strcmp(a, b))
    {
        fprintf(stderr, "letter-spaced Devanagari differs from its dx\n");
        return false;
    }
    /* Spacing between the half form and its consonant would move the consonant. */
    CHECK(fill_path(&svg, "#010002", 0, b, sizeof(b)) && strcmp(a, b));
    bytes_free(&svg);
    puts("PASS letter spacing between typographic character units: a conjunct whole, Arabic's "
         "forms kept, optional ligatures off; tracking and SVG letter-spacing alike");
    return true;
}

/* Where an option takes a list, one item written alone is that one-item list (LANGUAGE "Values"):
 * each option's two spellings write the same PDF, byte for byte; where the option shows in the
 * PDF, another value of it writes another. */
static bool one_item_lists(void)
{
    static const char artwork[] = "\\artwork(folio){\\frame(x: 10mm, y: 140mm, width: 80mm, "
                                  "height: 6mm){Page \\page-number}}\n";
#define DASHED \
    "\\page{\\rectangle(x: 1in, y: 1in, width: 2in, height: 1in, stroke: (paint: black, dash: "

    static const struct
    {
        const char *option, *before, *listed, *alone, *after, *without;
    } options[] = {
        {"through", "\\page{\\frame(a, x: 1in, y: 1in, width: 3in, height: 2in)}\n\\story(s, ",
         "through: [a]", "through: a", "){Text.}", NULL},
        {"decorations", artwork, "\\paginate(book, decorations: [folio]",
         "\\paginate(book, decorations: folio", "){Text.}", "\\paginate(book"},
        {"decorations by page", artwork, "\\paginate(book, decorations: (first: [], rest: [folio])",
         "\\paginate(book, decorations: (first: [], rest: folio)", "){Text.\\break(page)More.}",
         "\\paginate(book, decorations: (first: [], rest: [])"},
        {"layers", "", "\\document(layers: [art], default-layer: art)",
         "\\document(layers: art, default-layer: art)", "\n\\paginate{Text.}", NULL},
        {"non-printing", "\\document(layers: [art, notes], default-layer: art, ",
         "non-printing: [notes]", "non-printing: notes", ")\n\\paginate{Text.}", NULL},
        {"reading-order", "\\paginate(main){Text.}\n", "\\document(reading-order: [main])",
         "\\document(reading-order: main)", "", NULL},
        {"keywords", "\\document(", "keywords: [\"tides\"]", "keywords: \"tides\"",
         ")\n\\paginate{Text.}", "keywords: \"harbour\""},
        {"column-widths", "\\paginate{\\table(", "column-widths: [2in]", "column-widths: 2in",
         "){\\row{\\cell{A}}}}", "column-widths: [1in]"},
        {"column-align", "\\paginate{\\table(", "column-align: [end]", "column-align: end",
         "){\\row{\\cell{A}}}}", "column-align: [start]"},
        {"tab-stops", "\\paginate{\\block(", "tab-stops: [40mm]", "tab-stops: 40mm", "){A\\tab B}}",
         "tab-stops: [20mm]"},
        {"tab-stops record", "\\paginate{\\block(", "tab-stops: [(at: end, align: end)]",
         "tab-stops: (at: end, align: end)", "){A\\tab B}}", "tab-stops: []"},
        {"dash", DASHED, "[3pt]", "3pt", "))}", "[]"},
        /* A \\let length named alone is one dash; a \\let list's name is still that list. */
        {"dash by name", "\\let(beat: 3pt)\n" DASHED, "[beat]", "beat", "))}", NULL},
        {"dash by list name", "\\let(beat: [3pt, 2pt])\n" DASHED, "[3pt, 2pt]", "beat", "))}",
         "[3pt]"},
        {"features", "\\paginate{\\format(", "features: [\"zero\"]", "features: \"zero\"", "){0}}",
         NULL},
        {"stylistic-sets", "\\paginate{\\format(", "stylistic-sets: [1]", "stylistic-sets: 1",
         "){a}}", NULL},
        {"font-family", "\\paginate{\\format(", "font-family: [\"Tinos\"]",
         "font-family: \"Tinos\"", "){Text.}}", NULL},
        {"protrusion-amounts", "\\document(protrusion: true, ",
         "protrusion-amounts: [(characters: \".\", right: 100%)]",
         "protrusion-amounts: (characters: \".\", right: 100%)", ")\n\\paginate{Text.}", NULL},
        {"hyphenate-exceptions", "\\document(", "hyphenate-exceptions: (en-us: [\"tide-way\"])",
         "hyphenate-exceptions: (en-us: \"tide-way\")", ")\n\\paginate{Text.}", NULL},
    };

    char source[1024], path[1024];
    for (size_t i = 0; i < sizeof(options) / sizeof(*options); ++i)
    {
        const char *before = options[i].before, *after = options[i].after;
        const char *spelled[3] = {options[i].listed, options[i].alone, options[i].without};
        bytes pdf[3] = {{0}};
        for (size_t k = 0; k < 3 && spelled[k]; ++k)
        {
            char name[64];
            snprintf(name, sizeof(name), "one-item-%zu-%zu", i, k);
            snprintf(source, sizeof(source), "%s%s%s\n", before, spelled[k], after);
            if (compile_as(source, name, ".pdf", "") != 0)
            {
                fprintf(stderr, "%s: %s does not compile\n", options[i].option, spelled[k]);
                return false;
            }
            snprintf(path, sizeof(path), "%s/%s.pdf", work, name);
            CHECK(read_file(path, pdf + k));
        }
        const bool same =
            pdf[0].length == pdf[1].length && !memcmp(pdf[0].data, pdf[1].data, pdf[0].length);
        const bool shown = !spelled[2] || pdf[2].length != pdf[0].length ||
                           memcmp(pdf[2].data, pdf[0].data, pdf[0].length);
        for (size_t k = 0; k < 3; ++k)
        {
            bytes_free(pdf + k);
        }
        if (!same || !shown)
        {
            fprintf(stderr, "%s: %s\n", options[i].option,
                    !same ? "one item alone writes another PDF than the list of it"
                          : "another value writes the same PDF");
            return false;
        }
    }
    puts("PASS one item written alone is that one-item list, for every option that takes a list");
    return true;
}

#undef DASHED

/* What the document says of every paragraph (LANGUAGE §6) a plain one takes, which stands in no
 * paragraph scope of its own, as one in a \\block does: each property in turn, the same two
 * paragraphs written plain and as \\blocks draw the same page. Each row's page differs from the
 * row's before, so that its property is seen to show. */
static bool documents_paragraphs_plain_and_in_blocks(void)
{
    static const char *const says[] = {
        "align: start",
        "align: start, balance-lines: true",
        "break-before: column",
        "space-before: 9pt",
        "space-after: 15pt",
        "space-after: 0pt",
        "leading: 1.6em",
        "keep-together: true",
        "widows: 4",
        "orphans: 8",
        "tab-size: 0.5in",
        "tab-size: 0.75in",
        "tab-stops: [1in]",
        "tab-stops: [(at: 1in, leader: \".\")]",
        "drop-cap: 2",
        "drop-cap: 2, drop-cap-letters: 2",
        "drop-cap: 2, drop-cap-style: capital",
        "split: 2",
        "split: 2, split-gutter: 0.3in",
        "span: all",
        "start-indent: 14pt",
        "first-indent: 14pt",
        "end-indent: 20pt",
        "hyphenate: true",
        "hyphenate: true, hyphenate-min-before: 6",
        "hyphenate: true, hyphenate-capitalized: false",
        "hyphenate: true, hyphenate-min-word: 16",
        "hyphenate: true, hyphenate-min-after: 9",
        "hyphenate: true, hyphenate-zone: 3em",
        "hyphenate: true, hyphenate-limit: 1",
        "align: end",
        "align: justify, word-spacing: (min: 60%, desired: 90%, max: 200%)",
        "direction: rtl",
    };
    static const char *const words[2] = {
        "Due\\tab and extraordinarily considerable responsibilities, internationalization and the "
        "rest of what goes on over the ends of its lines, Extraordinarily complicated "
        "misunderstandings and all their characteristically incomprehensible consequences that "
        "need some more.",
        "Another\\tab with Extraordinarily complicated misunderstandings, counterrevolutionaries "
        "and characterizations that go on for some lines more, as everything here does with its "
        "institutionalization and what follows from it."};
    bytes before = {0};
    for (size_t i = 0; i < sizeof(says) / sizeof(*says); ++i)
    {
        bytes page[2] = {{0}};
        for (size_t blocks = 0; blocks < 2; ++blocks)
        {
            const char *open = blocks ? "\\block{" : "", *close = blocks ? "}" : "";
            char source[2048], name[64];
            const int n = snprintf(
                source, sizeof(source),
                "\\style(capital, font-weight: 700, color: red)\n"
                "\\document(font-family: \"Tinos\", font-size: 12pt, language: \"en-us\", %s)\n"
                "\\paginate(width: 4.5in, height: 4in, margin: 0.25in, columns: 2){"
                "%s%s%s\n\n%s%s%s}\n",
                says[i], open, words[0], close, open, words[1], close);
            CHECK(n > 0 && (size_t)n < sizeof(source));
            snprintf(name, sizeof(name), "documents-paragraphs-%zu-%zu", i, blocks);
            CHECK(output_of(source, name, ".svg", "", &page[blocks]));
        }
        const bool same =
            page[0].length == page[1].length && !memcmp(page[0].data, page[1].data, page[0].length);
        const bool shown =
            before.length != page[0].length || memcmp(before.data, page[0].data, page[0].length);
        bytes_free(&before);
        bytes_free(&page[1]);
        before = page[0];
        if (!same || !shown)
        {
            fprintf(stderr, "\\document(%s): %s\n", says[i],
                    !same ? "a plain paragraph is not set as one in a \\block"
                          : "the page is the row's before");
            bytes_free(&before);
            return false;
        }
    }
    bytes_free(&before);
    puts("PASS what the document says of every paragraph, a plain one takes as one in a \\block");
    return true;
}

/* Every case in order. ctest runs them in shards (--shard K/M), each its own process writing
 * into its own folder WORK/K, so that names two cases share (page1.ppm, a -plain twin) never meet.
 * The cases marked ALONE, each several times the others' mean, take the first shards, one each;
 * the rest go round-robin over the shards after them. Without --shard every case runs in WORK.
 * After a failure the shard's remaining cases are skipped. */
#define CASE(name) {#name, name, false}
#define ALONE(name) {#name, name, true}

static const struct
{
    const char *name;
    bool (*run)(void);
    bool alone;
} cases[] = {
    CASE(group_opacity_evidence),
    CASE(mask_evidence),
    CASE(image_sample_evidence),
    CASE(non_printing_evidence),
    CASE(neutral_identity_evidence),
    CASE(text_style_identity_evidence),
    CASE(colour_parts_evidence),
    CASE(leaf_effect_evidence),
    CASE(flow_and_artwork_evidence),
    CASE(placement_evidence),
    CASE(text_appearance_evidence),
    CASE(searchable_evidence),
    CASE(reading_order_evidence),
    CASE(written_page_evidence),
    CASE(written_page_beside_endnotes_evidence),
    CASE(written_page_in_paragraph_evidence),
    CASE(block_in_paragraph_evidence),
    CASE(identity_evidence),
    CASE(page_label_evidence),
    CASE(long_page_label_evidence),
    CASE(label_title_evidence),
    CASE(gradient_evidence),
    CASE(opentype_evidence),
    CASE(features_evidence),
    CASE(optical_kerning_evidence),
    CASE(script_evidence),
    CASE(math_evidence),
    CASE(math_script_evidence),
    CASE(math_long_evidence),
    CASE(math_font_evidence),
    CASE(tracking_evidence),
    CASE(transform_evidence),
    CASE(variable_font_evidence),
    CASE(emphasis_toggle_evidence),
    CASE(text_position_evidence),
    CASE(text_mapping_evidence),
    CASE(text_scope_evidence),
    CASE(repeated_furniture_evidence),
    CASE(writing_direction_evidence),
    CASE(link_evidence),
    CASE(tagged_structure_evidence),
    CASE(tagged_nested_list_first),
    CASE(tagged_links_by_paragraph),
    CASE(tagged_table_evidence),
    CASE(bookmark_evidence),
    CASE(note_span_evidence),
    CASE(long_span_evidence),
    CASE(math_tagging_evidence),
    CASE(math_site_evidence),
    CASE(math_break_evidence),
    CASE(math_direction_evidence),
    CASE(math_glue_evidence),
    CASE(tagged_edge_evidence),
    CASE(figure_caption_order),
    CASE(figure_anchor_align),
    CASE(natural_size_objects),
    CASE(figure_pictures),
    CASE(artwork_uses_in_text),
    CASE(shapes_in_text),
    CASE(groups_in_text),
    CASE(fitted_frames_evidence),
    CASE(objects_in_any_text),
    CASE(objects_in_text_tagged),
    CASE(objects_past_their_line),
    CASE(objects_painted_once),
    CASE(nudged_objects),
    CASE(nudged_tables),
    CASE(anchored_edges),
    CASE(anchored_margins),
    CASE(edges_where_blocks_stand),
    CASE(margin_notes_in_lines),
    CASE(free_objects),
    CASE(free_objects_named),
    CASE(kern_across_notes),
    CASE(element_ids_shared),
    CASE(style_property_warnings),
    CASE(document_style_takes),
    CASE(style_applies_nothing),
    CASE(artwork_frame_styles),
    CASE(artwork_text_body),
    CASE(element_references),
    CASE(element_links),
    CASE(linked_elements),
    CASE(objects_stand),
    CASE(alignments_said),
    CASE(options_switched_off),
    CASE(table_spaces_kept),
    CASE(picture_texts_found),
    CASE(picture_shares_taken),
    CASE(columns_aligned),
    CASE(unplaced_alignments_told),
    CASE(anchored_spans),
    ALONE(text_wrap_layout),
    CASE(shaped_frame_layout),
    CASE(shaped_column_tops),
    CASE(frame_alignment_layout),
    CASE(artwork_alignment),
    CASE(first_baseline_layout),
    CASE(path_text_output),
    CASE(path_text_in_group),
    CASE(stream_structure_evidence),
    CASE(command_line_evidence),
    CASE(rendered_evidence),
    ALONE(many_records_svg),
    ALONE(many_records_pdf),
    CASE(many_paragraphs_evidence),
    CASE(many_calls_evidence),
    CASE(group_fit_evidence),
    CASE(form_bounds_evidence),
    CASE(svg_text_evidence),
    CASE(svg_positioned_text_evidence),
    CASE(svg_text_path_evidence),
    CASE(svg_text_length_evidence),
    CASE(svg_text_paint_evidence),
    CASE(svg_skip_ink_evidence),
    CASE(native_skip_ink_evidence),
    CASE(strokes_reach_lines),
    CASE(letter_spacing_cluster_evidence),
    CASE(inputs_in_text),
    CASE(objects_in_repeated_text),
    CASE(one_item_lists),
    CASE(documents_paragraphs_plain_and_in_blocks),
    CASE(frame_paint_inputs),
    CASE(string_inputs),
    CASE(list_inputs),
    CASE(choice_inputs),
    CASE(artwork_text_in_text),
    CASE(valued_choices),
    CASE(spine_words),
    CASE(side_choices),
    CASE(written_page_break_evidence),
    CASE(group_state_inputs),
    CASE(page_image_tags),
    CASE(arranged_frames_in_artworks),
};

#undef CASE
#undef ALONE

int main(int argc, char **argv)
{
    size_t shard = 0, shards = SIZE_MAX; /* No shard: every case, in WORK. */
    bool usage = argc != 4;
    if (argc == 6 && !strcmp(argv[4], "--shard"))
    {
        char *end = NULL;
        shard = strtoul(argv[5], &end, 10);
        shards = *end == '/' ? strtoul(end + 1, &end, 10) : 0;
        usage = *end || !shard || !shards || shard > shards;
    }
    if (usage)
    {
        fprintf(stderr, "usage: %s LITRYN ROOT WORK [--shard K/M]\n", argv[0]);
        return 2;
    }
    const size_t total = sizeof(cases) / sizeof(cases[0]);
    size_t alone = 0;
    for (size_t i = 0; i < total; ++i)
    {
        alone += cases[i].alone;
    }
    if (shards <= alone)
    {
        fprintf(stderr, "%zu shards: the %zu cases run alone need one more\n", shards, alone);
        return 2;
    }
    litryn = argv[1];
    root = argv[2];
    work = argv[3];
    static char shard_work[1024];
    if (shard)
    {
        /* Each shard writes into its own folder, made here. */
        char command[2200];
        snprintf(shard_work, sizeof(shard_work), "%s/%zu", work, shard);
        snprintf(command, sizeof(command), "mkdir -p '%s'", shard_work);
        if (run(command))
        {
            fprintf(stderr, "cannot make %s\n", shard_work);
            return 1;
        }
        work = shard_work;
    }
    for (size_t i = 0, alone_seen = 0, shared_seen = 0; i < total; ++i)
    {
        /* This case's shard, 1-based: its own, or its turn among the shards after those. */
        const size_t own =
            cases[i].alone ? ++alone_seen : alone + 1 + shared_seen++ % (shards - alone);
        if (shard && own != shard)
        {
            continue;
        }
        /* Each case's wall time, its compiles included, to balance the shards by. */
        struct timespec start, end;
        (void)timespec_get(&start, TIME_UTC);
        const bool passed = cases[i].run();
        (void)timespec_get(&end, TIME_UTC);
        printf("%s %s: %.2f s\n", passed ? "case" : "FAIL", cases[i].name,
               (double)(end.tv_sec - start.tv_sec) + (double)(end.tv_nsec - start.tv_nsec) / 1e9);
        if (!passed)
        {
            return 1;
        }
    }
    return 0;
}
