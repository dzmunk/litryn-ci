/* Independent evidence of PDF/X-4 output (OUTPUT "PDF/X-4"): this runs the shipped
 * `litryn compile --pdf-standard x4` and reads the files it writes with its own small reader, no
 * engine code but core's ICC judge (icc.h) for the sRGB profile. Each rule the writer claims is a
 * predicate over the file's bytes, from ISO 15930-7 (PDF/X-4) and ISO 32000-1, not from the
 * emitter; each has a negative control: the predicate refuses the ordinary PDF of the same
 * document, or the X file with that one rule broken by a byte edit. Then each located refusal
 * (problems 3225 to 3233), each beside a control X-4 takes, the located warning (4020) of an ICC
 * profile of version 4.3 or 4.4 in each place one stands, the command line's usage errors, and
 * reproducible output. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "icc.h"
#include "pdf.h"
#include "pdf_streams.h"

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

static bool write_bytes(const char *path, const void *data, size_t length)
{
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(data, 1, length, f) == length && !fclose(f));
    return true;
}

static bool copy_file(const char *from, const char *to)
{
    bytes b = {0};
    CHECK(read_file(from, &b));
    const bool ok = write_bytes(to, b.data, b.length);
    bytes_free(&b);
    return ok;
}

static int run(const char *command)
{
    const int status = system(command);
    return status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Compile work/name.litryn (written from `source`) with the project at `work`, to work/name.pdf,
 * with `extra` options and SOURCE_DATE_EPOCH fixed; returns the exit status. */
static int compile(const char *source, const char *name, const char *extra)
{
    char path[1024], command[4096];
    snprintf(path, sizeof(path), "%s/%s.litryn", work, name);
    if (!write_bytes(path, source, strlen(source)))
    {
        return -1;
    }
    snprintf(command, sizeof(command),
             "SOURCE_DATE_EPOCH=1764547200 '%s' compile '%s' -o '%s/%s.pdf' --font-dir "
             "'%s/dependencies/fonts/tinos' --library-root '%s' %s 2>'%s/%s.err'",
             litryn, path, work, name, root, work, extra, work, name);
    return run(command);
}

static bool error_says(const char *name, const char *text)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.err", work, name);
    bytes b = {0};
    CHECK(read_file(path, &b));
    const bool found = strstr((const char *)b.data, text) != NULL;
    if (!found)
    {
        fprintf(stderr, "%s.err lacks \"%s\":\n%s", name, text, (const char *)b.data);
    }
    bytes_free(&b);
    return found;
}

/* How many times name.err says `text`. */
static size_t error_count(const char *name, const char *text)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.err", work, name);
    bytes b = {0};
    if (!read_file(path, &b))
    {
        return SIZE_MAX;
    }
    size_t count = 0;
    for (const char *at = (const char *)b.data; (at = strstr(at, text)); ++at)
    {
        ++count;
    }
    bytes_free(&b);
    return count;
}

static bool output_raw(const char *name, bytes *out)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.pdf", work, name);
    return read_file(path, out);
}

/* name.pdf as the rules read it: its object streams' objects in their places and its compressed
 * streams inflated (pdf_streams.h). */
static bool output(const char *name, bytes *out)
{
    bytes raw = {0};
    CHECK(output_raw(name, &raw));
    /* Its file structure whole (OUTPUT "PDF file structure"), as ISO 15930-7 admits it. */
    pdf_streams_file file;
    CHECK(pdf_streams_structure(raw.data, raw.length, &file));
    litryn_vector expanded;
    const bool made = pdf_streams_expand(raw.data, raw.length, &expanded);
    bytes_free(&raw);
    CHECK(made);
    out->data = malloc(expanded.length + 1);
    CHECK(out->data);
    memcpy(out->data, expanded.data, expanded.length);
    out->data[expanded.length] = 0;
    out->length = expanded.length;
    litryn_vector_destroy(&expanded);
    return true;
}

static const unsigned char *find_in(const unsigned char *data, size_t length, const char *needle)
{
    const size_t n = strlen(needle);
    for (size_t i = 0; n && i + n <= length; ++i)
    {
        if (!memcmp(data + i, needle, n))
        {
            return data + i;
        }
    }
    return NULL;
}

static const unsigned char *find(const bytes *b, const char *needle)
{
    return find_in(b->data, b->length, needle);
}

/* The value after `key ` in [at, end): a number. */
static unsigned long number_after(const unsigned char *at, const char *key)
{
    return strtoul((const char *)at + strlen(key), NULL, 10);
}

/* Object `id`'s bytes after its "N 0 obj" line up to its endobj. */
static bool object_of(const bytes *pdf, unsigned long id, const unsigned char **out, size_t *length)
{
    char head[40];
    snprintf(head, sizeof(head), "\n%lu 0 obj\n", id);
    const unsigned char *at = find(pdf, head);
    if (!at)
    {
        return false;
    }
    *out = at + strlen(head);
    const unsigned char *end = find_in(*out, pdf->length - (size_t)(*out - pdf->data), "\nendobj");
    if (!end)
    {
        return false;
    }
    *length = (size_t)(end - *out);
    return true;
}

/* A stream object's data, by its /Length, direct or indirect; a stream the writer compressed
 * (/FlateDecode, no /DecodeParms) inflated into *held, which the caller frees. */
static bool stream_of(const bytes *pdf, unsigned long id, const unsigned char **data,
                      size_t *length, bytes *held)
{
    *held = (bytes){0};
    const unsigned char *object;
    size_t size;
    if (!object_of(pdf, id, &object, &size))
    {
        return false;
    }
    const unsigned char *start = find_in(object, size, ">>\nstream\n");
    const unsigned char *key = find_in(object, size, "/Length ");
    if (!start || !key || key > start)
    {
        return false;
    }
    unsigned long n = number_after(key, "/Length ");
    const char *after = (const char *)key + strlen("/Length ");
    while (*after >= '0' && *after <= '9')
    {
        ++after;
    }
    if (!strncmp(after, " 0 R", 4))
    {
        const unsigned char *value;
        size_t value_length;
        if (!object_of(pdf, n, &value, &value_length))
        {
            return false;
        }
        n = strtoul((const char *)value, NULL, 10);
    }
    *data = start + strlen(">>\nstream\n");
    *length = n;
    if (*data + n > pdf->data + pdf->length || memcmp(*data + n, "\nendstream", 10))
    {
        return false;
    }
    const size_t head = (size_t)(start - object);
    if (!find_in(object, head, "/Filter /FlateDecode ") || find_in(object, head, "/DecodeParms"))
    {
        return true;
    }
    for (size_t capacity = 8 * n + 1024;; capacity *= 2)
    {
        free(held->data);
        held->data = malloc(capacity);
        if (!held->data)
        {
            return false;
        }
        const litryn_result r = litryn_pdf_inflate(*data, n, held->data, capacity, &held->length);
        if (r == LITRYN_OK)
        {
            *data = held->data;
            *length = held->length;
            return true;
        }
        if (r != LITRYN_ERROR_LIMIT)
        {
            bytes_free(held);
            return false;
        }
    }
}

/* The trailer's entries: the cross-reference stream's dictionary (OUTPUT "PDF file structure"). */
static const unsigned char *trailer(const bytes *pdf)
{
    return find(pdf, "<< /Type /XRef ");
}

/* ---- The rules -------------------------------------------------------------------------- */

/* PDF/X-4 is based on PDF 1.6. */
static bool rule_version(const bytes *pdf)
{
    return pdf->length > 9 && !memcmp(pdf->data, "%PDF-1.6\n", 9);
}

/* The catalog's output intent: GTS_PDFX, a condition identifier, an /Info, and a destination
 * profile that is an ICC output profile (class prtr) for CMYK, of /N 4, whose header's size is
 * its length. */
static bool rule_output_intent(const bytes *pdf)
{
    const unsigned char *intent = find(pdf, "/OutputIntents [<< /Type /OutputIntent ");
    if (!intent)
    {
        return false;
    }
    const unsigned char *end = find_in(intent, pdf->length - (size_t)(intent - pdf->data), ">>]");
    const unsigned char *profile_key =
        find_in(intent, pdf->length - (size_t)(intent - pdf->data), "/DestOutputProfile ");
    if (!end || !profile_key || profile_key > end ||
        !find_in(intent, (size_t)(end - intent), "/S /GTS_PDFX ") ||
        !find_in(intent, (size_t)(end - intent), "/OutputConditionIdentifier (") ||
        !find_in(intent, (size_t)(end - intent), "/Info ("))
    {
        return false;
    }
    const unsigned long id = number_after(profile_key, "/DestOutputProfile ");
    const unsigned char *object, *data;
    size_t size, length;
    bytes held = {0};
    if (!object_of(pdf, id, &object, &size) || !find_in(object, size, "/N 4 ") ||
        !stream_of(pdf, id, &data, &length, &held) || length < 132)
    {
        bytes_free(&held);
        return false;
    }
    const uint32_t stated =
        (uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 | (uint32_t)data[2] << 8 | data[3];
    const bool holds = stated == length && !memcmp(data + 12, "prtr", 4) &&
                       !memcmp(data + 16, "CMYK", 4) && !memcmp(data + 36, "acsp", 4);
    bytes_free(&held);
    return holds;
}

/* The Info dictionary: GTS_PDFXVersion (PDF/X-4), Trapped /False, a Title and both dates. */
static bool rule_info(const bytes *pdf)
{
    const unsigned char *t = trailer(pdf);
    const unsigned char *key =
        t ? find_in(t, pdf->length - (size_t)(t - pdf->data), "/Info ") : NULL;
    const unsigned char *info;
    size_t size;
    return key && object_of(pdf, number_after(key, "/Info "), &info, &size) &&
           find_in(info, size, "/GTS_PDFXVersion (PDF/X-4)") &&
           find_in(info, size, "/Trapped /False ") &&
           (find_in(info, size, "/Title (") || find_in(info, size, "/Title <FEFF")) &&
           find_in(info, size, "/CreationDate (D:20251201000000Z)") &&
           find_in(info, size, "/ModDate (D:20251201000000Z)");
}

/* The catalog's XMP metadata: GTS_PDFXVersion, VersionID, RenditionClass, DocumentID, Trapped,
 * the dates as Info states them, and the title as Info's. */
static bool rule_metadata(const bytes *pdf)
{
    const unsigned char *key = find(pdf, "/Metadata ");
    const unsigned char *head, *xml;
    size_t head_size, length;
    bytes held = {0};
    if (!key) // The catalog's reference.
    {
        return false;
    }
    const unsigned long id = number_after(key, "/Metadata ");
    if (!object_of(pdf, id, &head, &head_size) ||
        !find_in(head, head_size, "/Type /Metadata /Subtype /XML") ||
        !stream_of(pdf, id, &xml, &length, &held) || held.data)
    {
        /* X-4 readers find the metadata as it is: it is never compressed. */
        bytes_free(&held);
        return false;
    }
    static const char *const required[] = {
        "<pdfxid:GTS_PDFXVersion>PDF/X-4</pdfxid:GTS_PDFXVersion>",
        "<xmpMM:VersionID>1</xmpMM:VersionID>",
        "<xmpMM:RenditionClass>default</xmpMM:RenditionClass>",
        "<xmpMM:DocumentID>uuid:",
        "<pdf:Trapped>False</pdf:Trapped>",
        "<xmp:CreateDate>2025-12-01T00:00:00Z</xmp:CreateDate>",
        "<xmp:ModifyDate>2025-12-01T00:00:00Z</xmp:ModifyDate>",
        "<xmp:MetadataDate>2025-12-01T00:00:00Z</xmp:MetadataDate>",
        "<rdf:li xml:lang=\"x-default\">Rules &amp; &lt;checks&gt;</rdf:li>",
        "<?xpacket end=\"w\"?>"};
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i)
    {
        if (!find_in(xml, length, required[i]))
        {
            return false;
        }
    }
    return true;
}

/* The trailer's file identifier, two strings of 16 bytes. */
static bool rule_identifier(const bytes *pdf)
{
    const unsigned char *t = trailer(pdf);
    const unsigned char *id =
        t ? find_in(t, pdf->length - (size_t)(t - pdf->data), "/ID [<") : NULL;
    if (!id)
    {
        return false;
    }
    const char *at = (const char *)id + 6;
    for (size_t k = 0; k < 2; ++k)
    {
        for (size_t i = 0; i < 32; ++i)
        {
            if (!strchr("0123456789abcdef", at[i]) || !at[i])
            {
                return false;
            }
        }
        at += 32;
        if (strncmp(at, k ? ">]" : "> <", k ? 2 : 3))
        {
            return false;
        }
        at += 3;
    }
    return true;
}

/* No DeviceRGB anywhere: uncharacterised RGB (ISO 15930-7 with a CMYK output intent). */
static bool rule_no_device_rgb(const bytes *pdf)
{
    return !find(pdf, "/DeviceRGB") && !find(pdf, " rg\n") && !find(pdf, " RG\n");
}

/* Every transparency group blends in a space the output intent characterises: DeviceCMYK, or its
 * parent's. */
static bool rule_blend_space(const bytes *pdf)
{
    size_t groups = 0;
    for (const unsigned char *at = pdf->data;
         (at = find_in(at, pdf->length - (size_t)(at - pdf->data), "/S /Transparency ")); ++at)
    {
        ++groups;
        const char *next = (const char *)at + strlen("/S /Transparency ");
        if (!strncmp(next, "/I true ", 8))
        {
            next += 8;
        }
        if (!strncmp(next, "/CS ", 4) && strncmp(next, "/CS /DeviceCMYK", 15))
        {
            return false;
        }
    }
    return groups > 0;
}

/* The sRGB colour space every sRGB colour, shading and image names is ICC sRGB (core's judge, by
 * its colorimetry), and every /ICCBased stream a profile PDF can carry. */
static bool rule_srgb(const bytes *pdf)
{
    const unsigned char *named = find(pdf, "/srgb [/ICCBased ");
    if (!named)
    {
        return false;
    }
    size_t references = 0;
    for (const unsigned char *at = pdf->data;
         (at = find_in(at, pdf->length - (size_t)(at - pdf->data), "[/ICCBased ")); ++at)
    {
        const unsigned long id = number_after(at, "[/ICCBased ");
        const unsigned char *object, *data;
        size_t size, length;
        bytes held = {0};
        if (!object_of(pdf, id, &object, &size) || !stream_of(pdf, id, &data, &length, &held))
        {
            return false;
        }
        const bool three = find_in(object, size, "/N 3 ") != NULL;
        litryn_icc_parts parts = {.count = 1, .seen = 1, .total = length};
        parts.bytes[0] = data;
        parts.lengths[0] = length;
        uint32_t stated;
        const litryn_icc_verdict verdict =
            litryn_icc_judge(&parts, three ? LITRYN_ICC_RGB : LITRYN_ICC_GRAY, &stated);
        bytes_free(&held);
        if (verdict == LITRYN_ICC_REFUSED || (at == named + 6 && verdict != LITRYN_ICC_SRGB))
        {
            return false;
        }
        ++references;
    }
    return references > 0;
}

/* Every page's boxes nest: TrimBox inside BleedBox inside MediaBox. */
static bool rule_boxes(const bytes *pdf)
{
    size_t pages = 0;
    for (const unsigned char *at = pdf->data;
         (at = find_in(at, pdf->length - (size_t)(at - pdf->data), "/Type /Page /")); ++at)
    {
        const unsigned char *end = find_in(at, pdf->length - (size_t)(at - pdf->data), "endobj");
        static const char *const keys[3] = {"/MediaBox [", "/BleedBox [", "/TrimBox ["};
        double box[3][4];
        for (size_t k = 0; k < 3; ++k)
        {
            const unsigned char *key = end ? find_in(at, (size_t)(end - at), keys[k]) : NULL;
            if (!key || sscanf((const char *)key + strlen(keys[k]), "%lf %lf %lf %lf", &box[k][0],
                               &box[k][1], &box[k][2], &box[k][3]) != 4)
            {
                return false;
            }
        }
        for (size_t k = 1; k < 3; ++k)
        {
            if (box[k][0] < box[k - 1][0] || box[k][1] < box[k - 1][1] ||
                box[k][2] > box[k - 1][2] || box[k][3] > box[k - 1][3])
            {
                return false;
            }
        }
        ++pages;
    }
    return pages > 0;
}

/* No annotation on the page (X-4 admits only trap networks and printer's marks there). */
static bool rule_no_annotations(const bytes *pdf)
{
    return !find(pdf, "/Annots") && !find(pdf, "/Type /Annot");
}

/* No /Interpolate true. */
static bool rule_no_interpolation(const bytes *pdf)
{
    return !find(pdf, "/Interpolate true") && find(pdf, "/Interpolate false");
}

/* No associated or embedded file, PDF 2.0's, outside PDF 1.6. */
static bool rule_no_files(const bytes *pdf)
{
    return !find(pdf, "/AF [") && !find(pdf, "/EmbeddedFile");
}

typedef struct rule
{
    const char *name;
    bool (*holds)(const bytes *);
    /* The negative control: a byte edit of the X file that breaks this rule alone, or NULL when
     * the ordinary PDF of the same document is the control. */
    const char *from, *to;
    bool last; /* The edit is at from's last occurrence: the writer's own sRGB profile is the last
                  stream before the metadata, after any profile an image brings. */
} rule;

static const rule rules[] = {
    {"version", rule_version, "%PDF-1.6", "%PDF-1.7", false},
    {"output intent", rule_output_intent, "prtrCMYKLab ", "mntrCMYKLab ", false},
    {"info", rule_info, "/Trapped /False", "/Trapped /Fakse", false},
    {"metadata", rule_metadata, "<xmpMM:RenditionClass>", "<xmpMM:RenditionKlass>", false},
    {"identifier", rule_identifier, "/ID [<", "/IX [<", false},
    {"no DeviceRGB", rule_no_device_rgb, NULL, NULL, false},
    {"blend space", rule_blend_space, "/CS /DeviceCMYK", "/CS /DeviceRGB ", false},
    {"sRGB profile", rule_srgb, "mntrRGB XYZ ", "mntrRGB Lab ", true},
    {"boxes", rule_boxes, "/TrimBox [", "/TrimBux [", false},
    {"no annotations", rule_no_annotations, NULL, NULL, false},
    {"no interpolation", rule_no_interpolation, NULL, NULL, false},
    {"no associated files", rule_no_files, NULL, NULL, false},
};

/* A document using everything the X writer changes: sRGB paint and a gradient, a shadow (an
 * effect raster), a JPEG, a PNG and a TIFF in RGB, a blend, a link and maths (an associated file
 * in ordinary output). */
static const char rich[] =
    "\\document(title: \"Rules & <checks>\", author: \"Litryn\", cmyk-profile: \"press.icc\")\n"
    "\\let(dusk: \\linear-gradient([(r: 255, g: 150, b: 60), (r: 150, g: 70, b: 230)], angle: "
    "90deg))\n"
    "\\paginate(text, width: 3in, height: 4in, bleed: 3mm){\\heading(top, level: 1){Top}\n\n"
    "See \\link(top){the top}, and \\(x^2\\).}\n"
    "\\page(p, size: a6, bleed: 3mm){\n"
    "\\rectangle(x: 5mm, y: 5mm, width: 20mm, height: 10mm, fill: (r: 200, g: 30, b: 30))\n"
    "\\rectangle(x: 5mm, y: 20mm, width: 20mm, height: 10mm, fill: dusk)\n"
    "\\group(shadow: (offset: (x: 1mm, y: 1mm), blur: 1mm, opacity: 75%)){\n"
    "  \\rectangle(x: 40mm, y: 5mm, width: 20mm, height: 10mm, fill: (r: 30, g: 200, b: 30))}\n"
    "\\group(blend: multiply){\\rectangle(x: 40mm, y: 20mm, width: 20mm, height: 10mm, fill: (c: "
    "0%, m: 60%, y: 0%, k: 0%))}\n"
    "\\image(\"harbour.jpg\", x: 5mm, y: 40mm, width: 30mm)\n"
    "\\image(\"river.png\", x: 40mm, y: 40mm, width: 30mm)\n"
    "\\image(\"harbour.tif\", x: 5mm, y: 70mm, width: 30mm)\n"
    "}\n";

static bool project_files(void)
{
    static const char *const files[] = {"harbour.jpg", "river.png", "harbour.tif", "leaflet.pdf",
                                        "litryn-cmyk.icc"};
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
    {
        char from[1024], to[1024];
        snprintf(from, sizeof(from), "%s/examples/resources/%s", root, files[i]);
        snprintf(to, sizeof(to), "%s/%s", work,
                 strcmp(files[i], "litryn-cmyk.icc") ? files[i] : "press.icc");
        CHECK(copy_file(from, to));
    }
    return true;
}

static bool rules_hold(void)
{
    char math[1100];
    snprintf(math, sizeof(math),
             "--math-font '%s/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'", root);
    char x4[1200];
    snprintf(x4, sizeof(x4), "%s --pdf-standard x4", math);
    /* The rules read the file written with --pdf-uncompressed, which is the compressed one, every
     * stream inflated (pdf_streams.h), and hold in the compressed one as written too. */
    char x4_plain[1300], math_plain[1200];
    snprintf(x4_plain, sizeof(x4_plain), "%s --pdf-uncompressed", x4);
    snprintf(math_plain, sizeof(math_plain), "%s --pdf-uncompressed", math);
    CHECK(compile(rich, "rich-x4-packed", x4) == 0);
    CHECK(compile(rich, "rich-x4", x4_plain) == 0);
    CHECK(compile(rich, "rich", math_plain) == 0);
    bytes x = {0}, ordinary = {0}, packed = {0};
    {
        bytes a_raw = {0}, b_raw = {0};
        CHECK(output_raw("rich-x4-packed", &a_raw) && output_raw("rich-x4", &b_raw));
        const litryn_vector a = {.data = a_raw.data, .length = a_raw.length, .element_size = 1};
        const litryn_vector b = {.data = b_raw.data, .length = b_raw.length, .element_size = 1};
        CHECK(pdf_streams_same(&a, &b) && a_raw.length < b_raw.length);
        bytes_free(&a_raw);
        bytes_free(&b_raw);
    }
    CHECK(output("rich-x4", &x) && output("rich", &ordinary) && output("rich-x4-packed", &packed));
    for (size_t i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i)
    {
        const rule *r = &rules[i];
        if (!r->holds(&x) || !r->holds(&packed))
        {
            fprintf(stderr, "rule %s does not hold in X output\n", r->name);
            return false;
        }
        if (!r->from)
        {
            if (r->holds(&ordinary))
            {
                fprintf(stderr, "rule %s holds in the ordinary control\n", r->name);
                return false;
            }
            continue;
        }
        unsigned char *at = (unsigned char *)find(&x, r->from);
        for (const unsigned char *later = at; r->last && later;)
        {
            at = (unsigned char *)later;
            later = find_in(later + 1, x.length - (size_t)(later + 1 - x.data), r->from);
        }
        CHECK(at && strlen(r->from) == strlen(r->to));
        unsigned char kept[64];
        memcpy(kept, at, strlen(r->from));
        memcpy(at, r->to, strlen(r->to));
        const bool broken = !r->holds(&x);
        memcpy(at, kept, strlen(r->from));
        if (!broken)
        {
            fprintf(stderr, "rule %s holds with its negative control\n", r->name);
            return false;
        }
    }
    /* Each RGB image (the JPEG, the PNG, the TIFF) and the shadow's raster names the profile. */
    size_t images = 0;
    for (const unsigned char *at = x.data;
         (at = find_in(at, x.length - (size_t)(at - x.data), "/ColorSpace [/ICCBased ")); ++at)
    {
        ++images;
    }
    CHECK(images >= 4);
    /* The same pages as the ordinary file, in CMYK where it blends. */
    CHECK(find(&ordinary, "%PDF-1.7\n") && find(&ordinary, "/DeviceRGB"));
    bytes_free(&x);
    bytes_free(&ordinary);
    bytes_free(&packed);
    return true;
}

/* The same source and SOURCE_DATE_EPOCH make the same bytes. */
static bool reproducible(void)
{
    static const char plain[] = "\\document(title: \"Plain\", cmyk-profile: \"press.icc\")\n"
                                "\\page(p, size: a6){\\rectangle(x: 5mm, y: 5mm, width: 20mm, "
                                "height: 10mm, fill: (r: 10, g: 20, b: 30))}\n";
    CHECK(compile(plain, "same-a", "--pdf-standard x4") == 0);
    CHECK(compile(plain, "same-b", "--pdf-standard x4") == 0);
    bytes a = {0}, b = {0};
    CHECK(output_raw("same-a", &a) && output_raw("same-b", &b));
    CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
    bytes_free(&a);
    bytes_free(&b);
    CHECK(output("same-a", &a) && output("same-b", &b));
    /* A publication with no story holds every rule but those of what it does not paint. */
    CHECK(rule_version(&a) && rule_output_intent(&a) && rule_info(&a) && rule_identifier(&a) &&
          rule_no_device_rgb(&a) && rule_srgb(&a) && rule_boxes(&a));
    bytes_free(&a);
    bytes_free(&b);
    return true;
}

/* A minimal one-page PDF whose content and one extra object are given, its xref computed. */
static bool tiny_pdf(const char *name, const char *content_head, const char *content,
                     const char *extra)
{
    char body[4096];
    size_t offsets[6];
    size_t n = (size_t)snprintf(body, sizeof(body), "%%PDF-1.4\n");
    const char *objects[5];
    char object[5][1024];
    snprintf(object[0], sizeof(object[0]), "<< /Type /Catalog /Pages 2 0 R >>");
    snprintf(object[1], sizeof(object[1]), "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    snprintf(object[2], sizeof(object[2]),
             "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << "
             "/I 5 0 R >> >> /Contents 4 0 R >>");
    snprintf(object[3], sizeof(object[3]), "<< %s/Length %zu >>\nstream\n%s\nendstream",
             content_head, strlen(content), content);
    snprintf(object[4], sizeof(object[4]), "%s", extra);
    for (size_t i = 0; i < 5; ++i)
    {
        objects[i] = object[i];
        offsets[i] = n;
        n += (size_t)snprintf(body + n, sizeof(body) - n, "%zu 0 obj\n%s\nendobj\n", i + 1,
                              objects[i]);
    }
    const size_t xref = n;
    n += (size_t)snprintf(body + n, sizeof(body) - n, "xref\n0 6\n0000000000 65535 f \n");
    for (size_t i = 0; i < 5; ++i)
    {
        n += (size_t)snprintf(body + n, sizeof(body) - n, "%010zu 00000 n \n", offsets[i]);
    }
    n += (size_t)snprintf(body + n, sizeof(body) - n,
                          "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    CHECK(n < sizeof(body));
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", work, name);
    return write_bytes(path, body, n);
}

/* One object of a built PDF: `head` alone, or a stream dictionary's entries before `data`. */
typedef struct pdf_object
{
    const char *head;
    const unsigned char *data;
    size_t length;
} pdf_object;

/* A one-page PDF (100 points square) whose page resources, content and objects from 5 on are given,
 * its xref computed; a stream's data may hold any byte. */
static bool built_pdf(const char *name, const char *resources, const char *content,
                      const pdf_object *extra, size_t extra_count)
{
    bytes out = {0};
    size_t capacity = 8192, offsets[16];
    for (size_t i = 0; i < extra_count; ++i)
    {
        capacity += extra[i].length + 256;
    }
    CHECK(extra_count <= 12 && (out.data = malloc(capacity)));
#define PUT(...) \
    out.length += \
        (size_t)snprintf((char *)out.data + out.length, capacity - out.length, __VA_ARGS__)
    PUT("%%PDF-1.6\n");
    offsets[0] = out.length;
    PUT("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offsets[1] = out.length;
    PUT("2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    offsets[2] = out.length;
    PUT("3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources %s /Contents 4 "
        "0 R >>\nendobj\n",
        resources);
    offsets[3] = out.length;
    PUT("4 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", strlen(content), content);
    for (size_t i = 0; i < extra_count; ++i)
    {
        offsets[4 + i] = out.length;
        if (!extra[i].data)
        {
            PUT("%zu 0 obj\n%s\nendobj\n", i + 5, extra[i].head);
            continue;
        }
        PUT("%zu 0 obj\n<< %s /Length %zu >>\nstream\n", i + 5, extra[i].head, extra[i].length);
        memcpy(out.data + out.length, extra[i].data, extra[i].length);
        out.length += extra[i].length;
        PUT("\nendstream\nendobj\n");
    }
    const size_t xref = out.length, count = extra_count + 5;
    PUT("xref\n0 %zu\n0000000000 65535 f \n", count);
    for (size_t i = 0; i + 1 < count; ++i)
    {
        PUT("%010zu 00000 n \n", offsets[i]);
    }
    PUT("trailer\n<< /Size %zu /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", count, xref);
#undef PUT
    const bool fits = out.length < capacity;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", work, name);
    const bool written = fits && write_bytes(path, out.data, out.length);
    bytes_free(&out);
    CHECK(written);
    return true;
}

/* An RGB display profile's bytes (harbour-wide.jpg's, ICC v2) with its header's version set. */
static bool rgb_profile(bytes *out, unsigned char major, unsigned char minor)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/examples/resources/harbour-wide.jpg", root);
    bytes jpeg = {0};
    CHECK(read_file(path, &jpeg));
    const unsigned char *at = find(&jpeg, "ICC_PROFILE");
    CHECK(at && at + 18 <= jpeg.data + jpeg.length);
    const unsigned char *profile = at + 14;
    const size_t size =
        (size_t)profile[0] << 24 | (size_t)profile[1] << 16 | (size_t)profile[2] << 8 | profile[3];
    CHECK(size >= 132 && profile + size <= jpeg.data + jpeg.length);
    CHECK((out->data = malloc(size)));
    memcpy(out->data, profile, size);
    out->length = size;
    bytes_free(&jpeg);
    CHECK(!memcmp(out->data + 12, "mntrRGB ", 8));
    out->data[8] = major;
    out->data[9] = minor;
    return true;
}

/* A file's copy at `to` in the project, its bytes at [at, at + length) replaced. */
static bool patched(const char *from, const char *to, size_t at, const void *with, size_t length)
{
    bytes b = {0};
    CHECK(read_file(from, &b));
    CHECK(at + length <= b.length);
    memcpy(b.data + at, with, length);
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", work, to);
    const bool ok = write_bytes(path, b.data, b.length);
    bytes_free(&b);
    return ok;
}

/* name.pdf, already written, read as the same source written with --pdf-uncompressed, which it is
 * with every stream inflated (pdf_streams.h). */
static bool output_expanded(const char *source, const char *name, const char *extra, bytes *out)
{
    char plain[256], flags[1300];
    snprintf(plain, sizeof(plain), "%s-plain", name);
    snprintf(flags, sizeof(flags), "%s --pdf-uncompressed", extra);
    CHECK(compile(source, plain, flags) == 0);
    bytes packed = {0}, unpacked = {0};
    CHECK(output_raw(name, &packed) && output_raw(plain, &unpacked));
    const litryn_vector a = {.data = packed.data, .length = packed.length, .element_size = 1};
    const litryn_vector b = {.data = unpacked.data, .length = unpacked.length, .element_size = 1};
    const bool same = pdf_streams_same(&a, &b);
    bytes_free(&packed);
    bytes_free(&unpacked);
    return same && output(plain, out);
}

static bool refusal(const char *source, const char *name, const char *says)
{
    if (compile(source, name, "--pdf-standard x4") != 7 || !error_says(name, says))
    {
        fprintf(stderr, "%s: no refusal saying \"%s\"\n", name, says);
        return false;
    }
    return true;
}

/* The ICC version warning (4020): its sentence on the command line. */
#define NEWER_ICC "warning: this ICC profile's version is newer than the 4.2 this export reads"

/* `source` is written as PDF/X-4 (exit 0, a PDF 1.6 file) with exactly one ICC version warning,
 * saying `at` (its place) and `version` ("4.3"); its ordinary PDF warns of nothing. */
static bool warned(const char *source, const char *name, const char *at, const char *version)
{
    char says[256], plain[256];
    snprintf(says, sizeof(says), "%s %s", at, NEWER_ICC);
    bytes pdf = {0};
    if (compile(source, name, "--pdf-standard x4") != 0 || !error_says(name, says) ||
        error_count(name, NEWER_ICC) != 1 || !output(name, &pdf))
    {
        fprintf(stderr, "%s: not written with one warning at \"%s\"\n", name, at);
        return false;
    }
    const bool x4 = rule_version(&pdf) && rule_output_intent(&pdf);
    bytes_free(&pdf);
    snprintf(says, sizeof(says), "(ICC version %s)", version);
    snprintf(plain, sizeof(plain), "%s-ordinary", name);
    CHECK(x4 && error_says(name, says));
    CHECK(compile(source, plain, "") == 0 && error_count(plain, "ICC") == 0);
    return true;
}

#define PLACE(file) \
    "\\document(title: \"Placed\", cmyk-profile: \"press.icc\")\n\\page(p, size: " \
    "a6){\\image(\"" file "\", x: 5mm, y: 5mm)}\n"

static bool refusals(void)
{
    /* 3225 to 3228: the document's own, at its \\document (a field's at its value), and with no
     * \\document nowhere. */
    CHECK(refusal("\\document(title: \"T\")\n\\page(p, size: a6){}\n", "no-profile",
                  "PDF/X-4 needs the press's CMYK profile"));
    CHECK(error_says("no-profile", "no-profile.litryn:1:1: PDF/X-4 needs the press's"));
    CHECK(refusal("\\page(p, size: a6){}\n", "no-document", "PDF/X-4 needs a title"));
    CHECK(error_says("no-document", "litryn compile: PDF/X-4 needs the press's CMYK profile"));
    CHECK(error_says("no-document", "litryn compile: PDF/X-4 needs a title"));
    bytes profile = {0};
    char path[1024];
    snprintf(path, sizeof(path), "%s/press.icc", work);
    CHECK(read_file(path, &profile));
    memcpy(profile.data + 12, "scnr", 4);
    snprintf(path, sizeof(path), "%s/scanner.icc", work);
    CHECK(write_bytes(path, profile.data, profile.length));
    bytes_free(&profile);
    CHECK(
        refusal("\\document(title: \"T\", cmyk-profile: \"scanner.icc\")\n\\page(p, size: a6){}\n",
                "input-profile", "input-profile.litryn:1:"));
    CHECK(error_says("input-profile", "is not an output profile (class prtr)"));
    /* The maintainer's decision: an output profile of ICC 4.3 (ICC.1:2010) or 4.4 (ICC.1:2022),
     * newer than the 4.2 X-4 is read as citing, is the output intent with a warning at the option;
     * 4.2 is without one; 4.5 and 5 (iccMAX) are not its output intent (3226). */
    snprintf(path, sizeof(path), "%s/press.icc", work);
    CHECK(patched(path, "press-43.icc", 8, "\x04\x30", 2));
    CHECK(patched(path, "press-44.icc", 8, "\x04\x40", 2));
    CHECK(patched(path, "press-45.icc", 8, "\x04\x50", 2));
    CHECK(patched(path, "press-50.icc", 8, "\x05\x00", 2));
    CHECK(patched(path, "press-42.icc", 8, "\x04\x20", 2));
#define PROFILED(file) \
    "\\document(title: \"T\", cmyk-profile: \"" file "\")\n\\page(p, size: a6){}\n"
    CHECK(warned(PROFILED("press-43.icc"), "profile-43", "profile-43.litryn:1:37:", "4.3"));
    CHECK(warned(PROFILED("press-44.icc"), "profile-44", "profile-44.litryn:1:37:", "4.4"));
    CHECK(refusal(PROFILED("press-45.icc"), "profile-45",
                  "profile-45.litryn:1:37: PDF/X-4's output intent"));
    CHECK(refusal(PROFILED("press-50.icc"), "profile-50",
                  "profile-50.litryn:1:37: PDF/X-4's output intent"));
    CHECK(error_count("profile-50", NEWER_ICC) == 0);
    CHECK(compile(PROFILED("press-42.icc"), "profile-42", "--pdf-standard x4") == 0);
    CHECK(error_count("profile-42", "warning:") == 0);
#undef PROFILED
    CHECK(refusal("\\document(cmyk-profile: \"press.icc\")\n\\page(p, size: a6){}\n", "no-title",
                  "no-title.litryn:1:1: PDF/X-4 needs a title"));
    CHECK(refusal("\\document(title: \"ab\", author: \"a\\u{1}b\", cmyk-profile: \"press.icc\")\n"
                  "\\page(p, size: a6){}\n",
                  "control", "control.litryn:1:32: PDF/X-4's metadata cannot carry a control"));
    /* 3232: past 14,400 units (200 inches) a side with bleed and slug, once by its \\page or
     * \\paginate; exactly 200 inches is taken, and the ordinary PDF writes the page. */
    static const char large[] =
        "\\document(title: \"T\", cmyk-profile: \"press.icc\", slug: 0.25in)\n"
        "\\page(edge, width: 199.5in, height: 5in, bleed: 0.25in){}\n"
        "\\page(tall, width: 5in, height: 200in){}\n"
        "\\paginate(wide, width: 210in, height: 5in){One\n\n\\page(inner, size: a6){}\n\nTwo}\n";
    CHECK(refusal(large, "large", "large.litryn:3:1: PDF/X-4 takes pages up to 14,400 points"));
    CHECK(error_says("large", "large.litryn:4:1: PDF/X-4 takes pages up to 14,400 points"));
    CHECK(error_count("large", "PDF/X-4 takes pages up to") == 2);
    CHECK(compile(large, "large-ordinary", "") == 0);
    CHECK(compile("\\document(title: \"T\", cmyk-profile: \"press.icc\")\n"
                  "\\page(p, width: 200in, height: 200in){}\n",
                  "largest", "--pdf-standard x4") == 0);
    /* An image's own ICC profile of version 4.3 or 4.4 is written with a warning at its \\image,
     * once by its file; 4.5 is refused there (3233), and 5 is no profile any PDF carries, refused
     * at admission as in every export; 4.2 is written without a warning, and an sRGB profile at
     * 4.3 too, as the built-in sRGB profile stands for it. */
    char from[1024];
    snprintf(from, sizeof(from), "%s/examples/resources/harbour-wide.jpg", root);
    bytes jpeg = {0};
    CHECK(read_file(from, &jpeg));
    const size_t wide = (size_t)(find(&jpeg, "ICC_PROFILE") + 14 + 8 - jpeg.data);
    bytes_free(&jpeg);
    CHECK(patched(from, "wide-43.jpg", wide, "\x04\x30", 2));
    CHECK(patched(from, "wide-44.jpg", wide, "\x04\x40", 2));
    CHECK(patched(from, "wide-45.jpg", wide, "\x04\x50", 2));
    CHECK(patched(from, "wide-50.jpg", wide, "\x05\x00", 2));
    CHECK(patched(from, "wide-42.jpg", wide, "\x04\x20", 2));
    snprintf(from, sizeof(from), "%s/examples/resources/harbour.jpg", root);
    CHECK(read_file(from, &jpeg));
    const size_t srgb = (size_t)(find(&jpeg, "ICC_PROFILE") + 14 + 8 - jpeg.data);
    bytes_free(&jpeg);
    CHECK(patched(from, "srgb-43.jpg", srgb, "\x04\x30", 2));
    CHECK(warned(PLACE("wide-43.jpg"), "image-43", "image-43.litryn:2:27:", "4.3"));
    CHECK(warned(PLACE("wide-44.jpg"), "image-44", "image-44.litryn:2:27:", "4.4"));
    CHECK(
        warned("\\document(title: \"Placed\", cmyk-profile: \"press.icc\")\n\\page(p, size: "
               "a6){\\image(\"wide-43.jpg\", x: 5mm, y: 5mm)\n\\image(\"wide-43.jpg\", x: 5mm, y: "
               "60mm)}\n",
               "image-twice", "image-twice.litryn:2:27:", "4.3"));
    CHECK(refusal(PLACE("wide-45.jpg"), "image-45", "image-45.litryn:2:"));
    CHECK(
        error_says("image-45", "this image's own ICC profile is a version PDF/X-4 does not take"));
    /* A profile no PDF carries is the image file's problem: the image stands in, left out. */
    CHECK(compile(PLACE("wide-50.jpg"), "image-50", "--pdf-standard x4") == 3);
    CHECK(error_says("image-50", "image-50.litryn:2:20: this image's embedded colour profile"));
    CHECK(compile(PLACE("wide-42.jpg"), "image-42", "--pdf-standard x4") == 0);
    CHECK(error_count("image-42", "ICC") == 0);
    CHECK(compile(PLACE("srgb-43.jpg"), "image-srgb", "--pdf-standard x4") == 0);
    CHECK(error_count("image-srgb", "ICC") == 0);
    /* 3229 to 3231: placed PDF pages, each at its \image; and one X-4 takes. */
    CHECK(refusal(PLACE("leaflet.pdf"), "placed-rgb", "placed-rgb.litryn:2:"));
    CHECK(error_says("placed-rgb", "paints in device RGB"));
    CHECK(tiny_pdf("interpolated.pdf", "", "q 100 0 0 100 0 0 cm /I Do Q",
                   "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceGray "
                   "/BitsPerComponent 8 /Interpolate true /Length 1 >>\nstream\n\x80\nendstream"));
    CHECK(refusal(PLACE("interpolated.pdf"), "placed-forbidden", "holds what PDF/X-4 forbids"));
    CHECK(tiny_pdf("hex.pdf", "/Filter /ASCIIHexDecode ", "30 30 30 20 6B>", "<< >>"));
    CHECK(refusal(PLACE("hex.pdf"), "placed-unread", "does not read"));
    CHECK(tiny_pdf("press-ready.pdf", "", "0 0 0 1 k 10 10 50 50 re f q 100 0 0 100 0 0 cm /I Do Q",
                   "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceGray "
                   "/BitsPerComponent 8 /Interpolate false /Length 1 >>\nstream\n\x80\nendstream"));
    CHECK(compile(PLACE("press-ready.pdf"), "placed-ready", "--pdf-standard x4") == 0);
    bytes placed = {0};
    CHECK(output_expanded(PLACE("press-ready.pdf"), "placed-ready", "--pdf-standard x4", &placed));
    CHECK(rule_no_device_rgb(&placed) && rule_version(&placed) && rule_info(&placed));
    bytes_free(&placed);
    /* The same RGB page prints in an ordinary PDF. */
    CHECK(compile(PLACE("leaflet.pdf"), "placed-ordinary", "") == 0);
    /* DeviceRGB characterised by a CIE-based DefaultRGB in every resource dictionary is taken, and
     * written with it; without one, with a CMYK profile, where a form's own resources lack one, or
     * blending in DeviceRGB, it is device RGB (3229). */
    bytes rgb = {0}, later = {0};
    CHECK(rgb_profile(&rgb, 2, 0x10) && rgb_profile(&later, 4, 0x30));
    const pdf_object tagged[] = {{"/N 3", rgb.data, rgb.length}};
    static const char painted[] = "1 0 0 rg 10 10 50 50 re f";
    CHECK(built_pdf("in-default-rgb.pdf", "<< /ColorSpace << /DefaultRGB [/ICCBased 5 0 R] >> >>",
                    painted, tagged, 1));
    CHECK(compile(PLACE("in-default-rgb.pdf"), "default-rgb", "--pdf-standard x4") == 0);
    bytes characterised = {0};
    CHECK(output("default-rgb", &characterised));
    CHECK(find(&characterised, "/DefaultRGB [/ICCBased "));
    bytes_free(&characterised);
    CHECK(built_pdf(
        "in-calibrated-rgb.pdf",
        "<< /ColorSpace << /DefaultRGB [/CalRGB << /WhitePoint [0.9505 1 1.089] >>] >> >>", painted,
        NULL, 0));
    CHECK(compile(PLACE("in-calibrated-rgb.pdf"), "calibrated-rgb", "--pdf-standard x4") == 0);
    CHECK(built_pdf("in-bare-rgb.pdf", "<< >>", painted, NULL, 0));
    CHECK(refusal(PLACE("in-bare-rgb.pdf"), "bare-rgb", "paints in device RGB"));
    const pdf_object cmyk[] = {{"/N 4", rgb.data, rgb.length}};
    CHECK(built_pdf("in-cmyk-default.pdf", "<< /ColorSpace << /DefaultRGB [/ICCBased 5 0 R] >> >>",
                    painted, cmyk, 1));
    CHECK(refusal(PLACE("in-cmyk-default.pdf"), "cmyk-default", "paints in device RGB"));
    const pdf_object form[] = {
        {"/N 3", rgb.data, rgb.length},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>",
         (const unsigned char *)painted, strlen(painted)}};
    CHECK(built_pdf("in-form-bare.pdf",
                    "<< /ColorSpace << /DefaultRGB [/ICCBased 5 0 R] >> /XObject << /F 6 0 R >> >>",
                    "/F Do", form, 2));
    CHECK(refusal(PLACE("in-form-bare.pdf"), "form-bare", "paints in device RGB"));
    CHECK(built_pdf(
        "in-group-rgb.pdf",
        "<< /ColorSpace << /DefaultRGB [/ICCBased 5 0 R] >> /ExtGState << /G << /CA "
        "0.5 >> >> /XObject << /F 6 0 R >> >>",
        "/F Do",
        (const pdf_object[]){{"/N 3", rgb.data, rgb.length},
                             {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S "
                              "/Transparency /CS /DeviceRGB >> /Resources << /ColorSpace << "
                              "/DefaultRGB [/ICCBased 5 0 R] >> >>",
                              (const unsigned char *)painted, strlen(painted)}},
        2));
    CHECK(refusal(PLACE("in-group-rgb.pdf"), "group-rgb", "paints in device RGB"));
    /* An ICC profile of version 4.3 or 4.4 anywhere the page reaches is written with a warning at
     * its \\image, one a version; one of 4.5 or 5 is forbidden (3230); 2.1 is taken silently. */
    static const char spaced[] = "<< /ColorSpace << /P [/ICCBased 5 0 R] >> >>";
    static const char tinted[] = "/P cs 1 0 0 sc 10 10 50 50 re f";
    const pdf_object newer[] = {{"/N 3", later.data, later.length}};
    CHECK(built_pdf("in-profile-43.pdf", spaced, tinted, newer, 1));
    CHECK(warned(PLACE("in-profile-43.pdf"), "placed-43", "placed-43.litryn:2:27:", "4.3"));
    bytes fourth = {0}, fifth = {0}, beyond = {0};
    CHECK(rgb_profile(&fourth, 4, 0x40) && rgb_profile(&fifth, 4, 0x50) &&
          rgb_profile(&beyond, 5, 0));
    CHECK(built_pdf("in-profile-44.pdf", spaced, tinted,
                    (const pdf_object[]){{"/N 3", fourth.data, fourth.length}}, 1));
    CHECK(warned(PLACE("in-profile-44.pdf"), "placed-44", "placed-44.litryn:2:27:", "4.4"));
    CHECK(built_pdf("in-profile-45.pdf", spaced, tinted,
                    (const pdf_object[]){{"/N 3", fifth.data, fifth.length}}, 1));
    CHECK(refusal(PLACE("in-profile-45.pdf"), "placed-45", "holds what PDF/X-4 forbids"));
    CHECK(built_pdf("in-profile-50.pdf", spaced, tinted,
                    (const pdf_object[]){{"/N 3", beyond.data, beyond.length}}, 1));
    CHECK(refusal(PLACE("in-profile-50.pdf"), "placed-50", "placed-50.litryn:2:"));
    CHECK(error_says("placed-50", "holds what PDF/X-4 forbids"));
    CHECK(error_count("placed-50", NEWER_ICC) == 0);
    /* Both on one page: two warnings, 4.3's and 4.4's, at the same \\image. */
    CHECK(built_pdf("in-profile-both.pdf",
                    "<< /ColorSpace << /P [/ICCBased 5 0 R] /Q [/ICCBased 6 0 R] >> >>",
                    "/P cs 1 0 0 sc 10 10 50 50 re f /Q cs 0 1 0 sc 20 20 50 50 re f",
                    (const pdf_object[]){{"/N 3", later.data, later.length},
                                         {"/N 3", fourth.data, fourth.length}},
                    2));
    CHECK(compile(PLACE("in-profile-both.pdf"), "placed-both", "--pdf-standard x4") == 0);
    CHECK(error_count("placed-both", NEWER_ICC) == 2);
    CHECK(error_says("placed-both", "(ICC version 4.3)") &&
          error_says("placed-both", "(ICC version 4.4)"));
    CHECK(built_pdf("in-profile-21.pdf", spaced, tinted, tagged, 1));
    CHECK(compile(PLACE("in-profile-21.pdf"), "placed-21", "--pdf-standard x4") == 0);
    CHECK(error_count("placed-21", "ICC") == 0);
    bytes_free(&rgb);
    bytes_free(&later);
    bytes_free(&fourth);
    bytes_free(&fifth);
    bytes_free(&beyond);
    return true;
}

static bool usage(void)
{
    static const char plain[] = "\\document(title: \"T\", cmyk-profile: \"press.icc\")\n"
                                "\\page(p, size: a6){}\n";
    CHECK(compile(plain, "standard-x5", "--pdf-standard x5") == 2);
    CHECK(error_says("standard-x5", "unknown PDF standard (use x4): x5"));
    CHECK(compile(plain, "standard-svg", "--format svg --pdf-standard x4") == 2);
    CHECK(error_says("standard-svg", "--pdf-standard needs pdf output"));
    CHECK(compile(plain, "standard-twice", "--pdf-standard x4 --pdf-standard x4") == 2);
    /* --check checks without writing. */
    char command[4096];
    snprintf(command, sizeof(command),
             "'%s' compile '%s/standard-x5.litryn' --check --pdf-standard x4 --font-dir "
             "'%s/dependencies/fonts/tinos' --library-root '%s' 2>/dev/null",
             litryn, work, root, work);
    CHECK(run(command) == 0);
    snprintf(command, sizeof(command),
             "SOURCE_DATE_EPOCH=soon '%s' compile '%s/standard-x5.litryn' -o '%s/soon.pdf' "
             "--pdf-standard x4 --font-dir '%s/dependencies/fonts/tinos' --library-root '%s' "
             "2>/dev/null",
             litryn, work, work, root, work);
    CHECK(run(command) == 2);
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
    char command[1100];
    snprintf(command, sizeof(command), "mkdir -p '%s'", work);
    if (run(command))
    {
        return 1;
    }
    return project_files() && rules_hold() && reproducible() && refusals() && usage() ? 0 : 1;
}
