/* Independent evidence of composed output: this runs the shipped `litryn compile` and reads the
 * files it writes, with its own small PDF reader and no engine code but core's inflater for image
 * samples. What it asserts comes from
 * AUTHORING's processing order and from PDF 1.7, not from the emitter. pdftoppm, when present, adds
 * real rendered pixels; without it those checks say so and are skipped. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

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
    CHECK(!fseek(f, 0, SEEK_END));
    const long size = ftell(f);
    CHECK(size >= 0 && !fseek(f, 0, SEEK_SET));
    out->data = malloc((size_t)size + 1);
    CHECK(out->data);
    out->length = fread(out->data, 1, (size_t)size, f);
    out->data[out->length] = 0;
    CHECK(out->length == (size_t)size && !fclose(f));
    return true;
}

static bool write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(text, 1, strlen(text), f) == strlen(text) && !fclose(f));
    return true;
}

static int run(const char *command)
{
    const int status = system(command);
    return status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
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
             "'%s' compile '%s' -o '%s/%s%s' --font-dir '%s/tests/fonts/tinos' %s %s 2>'%s/%s.err'",
             litryn, input, work, name, ext, root, project, extra, work, name);
    return run(command);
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
    return read_file(path, out);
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

/* The bytes of object `id`'s stream, by its indirect /Length: exact even over binary samples. */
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
    const unsigned long id = strtoul((const char *)key + 8, NULL, 10);
    const unsigned char *number;
    size_t number_length;
    CHECK(pdf_object(pdf, id, &number, &number_length));
    *length = strtoul((const char *)number, NULL, 10);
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
    for (size_t i = 0;; ++i)
    {
        at = find_in(at, pdf->length - (size_t)(at - pdf->data), "/Contents ");
        CHECK(at);
        if (i == page)
        {
            break;
        }
        at += 10;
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
    CHECK(count(&pdf, "/ca 0.500000000 /CA 0.500000000") == 1);
    CHECK(count(&pdf, "/SMask /None") == 1);
    CHECK(count(&pdf, "/Subtype /Form /FormType 1 /BBox [-100000") == 1);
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
    CHECK(!find_in(page, page_length, "0.117647059 0.352941176 0.627450980 rg"));
    CHECK(count_in(form, form_length, "0.117647059 0.352941176 0.627450980 rg") == 1);
    CHECK(count_in(form, form_length, "0.784313725 0.352941176 0.156862745 rg") == 1);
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
    CHECK(count_in(page, page_length, "1.000000000 1.000000000 cm") == 1);
    CHECK(moved && state && moved < state);
    CHECK(!find_in(painted, painted_length, " cm") &&
          !find_in(art, art_length, "1.000000000 1.000000000 cm"));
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
 * (LANGUAGE_12 §11): `adjust:` is no field of an image. */
static bool image_sample_evidence(void)
{
    static const char source[] =
        PAGE_OPEN "\\image(\"resources/gradient.png\",x:1in,y:1in,width:2in)\n}\n";
    bytes pdf = {0}, svg = {0};
    CHECK(output_of(source, "samples", ".pdf", "", &pdf));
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
        CHECK(count(&said, "no field with this name") == 1);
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
    /* Inputs (LANGUAGE_12 §3): a length an artwork's leaf takes whole, given per use or by default.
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
            "\\artwork(rule,inputs:(end:1.5in)){\\line(x:0.5in,y:0.2in,to:(x:end,y:0in))}\n"
            "\\page(p,width:6in,height:6in){\\rule(x:1in,y:1in,end:2.5in)\\rule(x:1in,y:2in)"
            "\\rule(x:2in,y:3in,end:-1.5in)}\n";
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
        /* Refused, located: an input read anywhere but a leaf's whole geometry, one with no default
         * or named like a use's option, and a use giving an input its artwork lacks. */
        static const char *const refused[] = {
            "\\artwork(t,inputs:(w:1in)){\\group(x:w,y:0in){"
            "\\rectangle(x:0in,y:0in,width:1in,height:1in,fill:(r:1,g:2,b:3))}}"
            "\n\\page(p,width:2in,height:2in){\\t}\n",
            "\\artwork(t,inputs:(w:1in)){\\rectangle(x:0in,y:0in,width:w * "
            "2,height:1in,fill:(r:1,g:2,b:3))}\n\\page(p,width:2in,height:2in){\\t}\n",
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
        /* A leaf needs no id (LANGUAGE_12 §3): an input and an `area:` reach exactly the leaf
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
                 "\\story(s,through:[f]){\\block(objective:fit-first,align:%s){Short.}}\n"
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
    "\\story(s,through:[f]){Plain \\format(loud){styled words} plain.}\n" \
    "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n"
    bytes a = {0};
    CHECK(output_of(APPEARANCE("color:(r:255,g:0,b:17)"), "color", ".svg", "", &a));
    CHECK(count(&a, "fill=\"#ff0011\"") > 0 && !count(&a, "data-rule"));
    bytes_free(&a);
    CHECK(output_of(APPEARANCE("color:(r:255,g:0,b:17)"), "color", ".pdf", "", &a));
    CHECK(count(&a, "rg\n") > 1); /* The page's black, then each colored glyph's own fill. */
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
        "\\story(s,through:[f]){\\format(underline:true){On \\format(underline:false){off} "
        "on.}}\n"
        "\\page(p,width:6in,height:9in){\\frame(f,x:1in,y:1in,width:4in,height:1in)}\n";
    CHECK(output_of(cleared, "cleared", ".svg", "", &a));
    CHECK(count(&a, "data-rule") == 2);
    bytes_free(&a);
#undef APPEARANCE
    puts("PASS text appearance: color, underline and overline in one style system");
    return true;
}

/* Text a stranger's PDF reader finds, whatever paints it: the outlines stay what is drawn. */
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
    CHECK(count(&pdf, "/Subtype /Type3") == 1 && count(&pdf, "/ToUnicode") == 1);
    CHECK(count(&pdf, "/Type /XObject /Subtype /Form"));
    bytes_free(&pdf);
    if (system("pdftotext -v > /dev/null 2>&1") != 0)
    {
        puts("SKIP searchable text: pdftotext is not available");
        return true;
    }
    char command[2048];
    snprintf(command, sizeof(command), "pdftotext -layout %s/searchable.pdf %s/searchable.txt",
             work, work);
    CHECK(system(command) == 0);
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
    CHECK(!count(&help, "--output") && count(&help, "--format") == 1);
    bytes_free(&help);
    puts("PASS --output is an unknown option with the usage exit class");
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
             "'%s/tests/fonts/tinos'",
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

/* A page of 17,000 graphics, past the former 16,384 paint records, renders to SVG and PDF
 * (ROADMAP D11). */
static bool many_records_evidence(void)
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
    bytes svg = {0}, pdf = {0};
    const bool rendered = output_of(text, "many-records", ".svg", "", &svg) &&
                          output_of(text, "many-records", ".pdf", "", &pdf);
    free(text);
    CHECK(rendered);
    CHECK(count(&svg, "<rect") + count(&svg, "<path") >= 17000);
    CHECK(pdf.length > 0);
    bytes_free(&svg);
    bytes_free(&pdf);
    return true;
}

/* A story of 10,001 paragraphs, past the former 10,000, composes (ROADMAP D11). */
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
 * keeps its own bounds (ROADMAP D11). */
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

/* A group's fit (LANGUAGE_12 §5) paints where the same placement written out does, Fit once's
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

int main(int argc, char **argv)
{
    if (argc != 4)
    {
        fprintf(stderr, "usage: %s LITRYN ROOT WORK\n", argv[0]);
        return 2;
    }
    litryn = argv[1];
    root = argv[2];
    work = argv[3];
    return group_opacity_evidence() && mask_evidence() && image_sample_evidence() &&
                   non_printing_evidence() && neutral_identity_evidence() &&
                   leaf_effect_evidence() && flow_and_artwork_evidence() && placement_evidence() &&
                   text_appearance_evidence() && searchable_evidence() &&
                   reading_order_evidence() && written_page_evidence() &&
                   written_page_beside_endnotes_evidence() &&
                   written_page_in_paragraph_evidence() && block_in_paragraph_evidence() &&
                   identity_evidence() && page_label_evidence() && gradient_evidence() &&
                   opentype_evidence() && script_evidence() && math_evidence() &&
                   math_font_evidence() && tracking_evidence() && text_position_evidence() &&
                   text_mapping_evidence() && text_scope_evidence() &&
                   repeated_furniture_evidence() && writing_direction_evidence() &&
                   link_evidence() && tagged_structure_evidence() && tagged_nested_list_first() &&
                   tagged_table_evidence() && bookmark_evidence() && note_span_evidence() &&
                   math_tagging_evidence() && math_site_evidence() && math_break_evidence() &&
                   math_glue_evidence() && tagged_edge_evidence() && figure_caption_order() &&
                   figure_anchor_align() && natural_size_objects() && figure_pictures() &&
                   artwork_uses_in_text() && anchored_edges() && anchored_margins() &&
                   anchored_spans() && text_wrap_layout() && shaped_frame_layout() &&
                   frame_alignment_layout() && first_baseline_layout() && path_text_output() &&
                   path_text_in_group() && stream_structure_evidence() && command_line_evidence() &&
                   rendered_evidence() && many_records_evidence() && many_paragraphs_evidence() &&
                   many_calls_evidence() && group_fit_evidence()
               ? 0
               : 1;
}
