#include "epub_package.h"
#include "sfnt_names.h"
#include "test.h"
#include "xhtml.h"
#include "zip_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The leaves of reflowable output (OUTPUT "HTML and EPUB"): XML text, the well-formed writer, the
 * stored ZIP archive, the EPUB package and an embedded face's licence and names, each exact to
 * the byte and leaving its output as it was on any failure. The face read is the one given as the
 * first argument (the release's Tinos Regular). */

static litryn_vector bytes_of(litryn_allocator a)
{
    litryn_vector v;
    CHECK(litryn_vector_init(&v, a, 1, 1) == LITRYN_OK);
    return v;
}

static bool holds(const litryn_vector *v, const char *text)
{
    const size_t n = strlen(text);
    return v->length == n && !memcmp(v->data, text, n);
}

static bool contains(const litryn_vector *v, const char *text)
{
    const size_t n = strlen(text);
    for (size_t i = 0; n <= v->length && i + n <= v->length; ++i)
    {
        if (!memcmp((const char *)v->data + i, text, n))
        {
            return true;
        }
    }
    return false;
}

static unsigned u16_at(const litryn_vector *v, size_t at)
{
    const unsigned char *b = (const unsigned char *)v->data + at;
    return (unsigned)b[0] | (unsigned)b[1] << 8;
}

static uint32_t u32_at(const litryn_vector *v, size_t at)
{
    const unsigned char *b = (const unsigned char *)v->data + at;
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* Text escapes the five markup characters a document's text and attributes need, writes a
 * carriage return as a reference (XML would read it as a line feed), and writes each byte no
 * well-formed XML text holds (malformed UTF-8, C0 controls but tab and line feed, U+FFFE and
 * U+FFFF) as U+FFFD; every other scalar is written as it is. */
static void xml_text(void)
{
    litryn_vector v = bytes_of(litryn_allocator_system());
    const char *in = "a<b&c>\"d\re\tf\ng";
    CHECK(litryn_xml_text(&v, (const unsigned char *)in, strlen(in)) == LITRYN_OK);
    CHECK(holds(&v, "a&lt;b&amp;c&gt;&quot;d&#xD;e\tf\ng"));
    v.length = 0;
    /* Malformed: a stray continuation, an overlong form, a surrogate, past U+10FFFF, a cut
     * sequence; then a control, U+FFFF, and scalars of each length kept. */
    static const unsigned char odd[] = {0x80, 0xc0, 0x80, 0xed, 0xa0, 0x80, 0xf4, 0x90, 0x80,
                                        0x80, 0x01, 0xef, 0xbf, 0xbf, 0xc3, 0xa9, 0xe2, 0x82,
                                        0xac, 0xf0, 0x9f, 0x98, 0x80, 0xe2, 0x82};
    CHECK(litryn_xml_text(&v, odd, sizeof(odd)) == LITRYN_OK);
    litryn_vector want = bytes_of(litryn_allocator_system());
    static const unsigned char replacement[] = {0xef, 0xbf, 0xbd};
    for (size_t i = 0; i < 12; ++i) /* 1 + 2 + 3 + 4 bytes malformed, the control, U+FFFF. */
    {
        CHECK(litryn_vector_append(&want, replacement, 3) == LITRYN_OK);
    }
    CHECK(litryn_vector_append(&want, odd + 14, 9) == LITRYN_OK); /* é € 😀 */
    for (size_t i = 0; i < 2; ++i)                                /* The cut sequence. */
    {
        CHECK(litryn_vector_append(&want, replacement, 3) == LITRYN_OK);
    }
    if (v.length != want.length || memcmp(v.data, want.data, v.length))
    {
        fprintf(stderr, "xml text: %zu bytes, %zu wanted\n", v.length, want.length);
    }
    CHECK(v.length == want.length && !memcmp(v.data, want.data, v.length));
    litryn_vector_destroy(&want);
    litryn_vector_destroy(&v);
}

/* The writer keeps its elements balanced, writes a block element on a line of its own, escapes
 * attribute values, refuses a close with nothing open and a finish with something open, keeps
 * its first failure and refuses output past its limit. */
static void xhtml_writer(void)
{
    litryn_vector out = bytes_of(litryn_allocator_system());
    litryn_xhtml_writer w;
    CHECK(litryn_xhtml_init(&w, litryn_allocator_system(), &out, SIZE_MAX) == LITRYN_OK);
    const litryn_xhtml_attribute a[] = {{"href", (const unsigned char *)"#a\"b", SIZE_MAX},
                                        {"lang", (const unsigned char *)"en-gbx", 5}};
    CHECK(litryn_xhtml_open(&w, "p", NULL, 0, true) == LITRYN_OK);
    CHECK(litryn_xhtml_open(&w, "a", a, 2, false) == LITRYN_OK);
    CHECK(litryn_xhtml_depth(&w) == 2);
    CHECK(litryn_xhtml_text(&w, (const unsigned char *)"x<y", 3) == LITRYN_OK);
    CHECK(litryn_xhtml_close(&w) == LITRYN_OK);
    CHECK(litryn_xhtml_void(&w, "br", NULL, 0, false) == LITRYN_OK);
    CHECK(litryn_xhtml_markup(&w, (const unsigned char *)"<m/>", 4) == LITRYN_OK);
    CHECK(litryn_xhtml_close(&w) == LITRYN_OK);
    CHECK(litryn_xhtml_open(&w, "div", NULL, 0, true) == LITRYN_OK);
    CHECK(litryn_xhtml_finish(&w) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(holds(&out, "<p><a href=\"#a&quot;b\" lang=\"en-gb\">x&lt;y</a><br/><m/></p>\n<div>"));
    /* Sticky: nothing more is written, but elements still close, so closing them all ends. */
    const size_t written = out.length;
    CHECK(litryn_xhtml_close(&w) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_xhtml_depth(&w) == 0 && out.length == written);
    litryn_xhtml_release(&w);
    out.length = 0;
    CHECK(litryn_xhtml_init(&w, litryn_allocator_system(), &out, SIZE_MAX) == LITRYN_OK);
    CHECK(litryn_xhtml_close(&w) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_xhtml_release(&w);
    out.length = 0;
    CHECK(litryn_xhtml_init(&w, litryn_allocator_system(), &out, 8) == LITRYN_OK);
    CHECK(litryn_xhtml_open(&w, "p", NULL, 0, false) == LITRYN_OK);
    CHECK(litryn_xhtml_text(&w, (const unsigned char *)"123456", 6) == LITRYN_ERROR_LIMIT);
    CHECK(litryn_xhtml_finish(&w) == LITRYN_ERROR_LIMIT);
    litryn_xhtml_release(&w);
    litryn_vector_destroy(&out);
    /* Allocation failure at every attempt fails the writer and nothing leaks. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        const litryn_allocator alloc = test_allocator_make(&state);
        litryn_vector into = bytes_of(alloc);
        litryn_xhtml_writer x;
        litryn_result r = litryn_xhtml_init(&x, alloc, &into, SIZE_MAX);
        for (int i = 0; r == LITRYN_OK && i < 40; ++i)
        {
            r = litryn_xhtml_open(&x, "span", a, 2, i % 3 == 0);
        }
        while (r == LITRYN_OK && litryn_xhtml_depth(&x))
        {
            r = litryn_xhtml_close(&x);
        }
        r = r == LITRYN_OK ? litryn_xhtml_finish(&x) : r;
        if (r == LITRYN_OK)
        {
            CHECK(fail > 1);
            litryn_xhtml_release(&x);
            litryn_vector_destroy(&into);
            CHECK(state.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_xhtml_release(&x);
        litryn_vector_destroy(&into);
        CHECK(state.live_count == 0);
    }
}

/* CRC-32 as ZIP and PNG check it: the standard check value, continued across pieces. */
static void crc32_values(void)
{
    CHECK(litryn_zip_crc32(0, NULL, 0) == 0);
    CHECK(litryn_zip_crc32(0, (const unsigned char *)"123456789", 9) == UINT32_C(0xcbf43926));
    const uint32_t first = litryn_zip_crc32(0, (const unsigned char *)"1234", 4);
    CHECK(litryn_zip_crc32(first, (const unsigned char *)"56789", 5) == UINT32_C(0xcbf43926));
    CHECK(litryn_zip_crc32(0, (const unsigned char *)"a", 1) == UINT32_C(0xe8b7be43));
}

/* A stored archive: each local header, its name and bytes, then the central directory and the
 * end record, exact to the byte; the same entries give the same bytes; a refused archive leaves
 * its output as it was. */
static void zip_layout(void)
{
    litryn_vector out = bytes_of(litryn_allocator_system());
    CHECK(litryn_vector_append(&out, "kept", 4) == LITRYN_OK);
    const litryn_zip_entry entries[] = {
        {"mimetype", (const unsigned char *)"application/epub+zip", 20},
        {"a/é.txt", (const unsigned char *)"x", 1},
        {"empty", NULL, 0}};
    CHECK(litryn_zip_store(entries, 3, &out) == LITRYN_OK);
    size_t at = 4;
    /* The first entry, stored, at the archive's start, its name and bytes after its header. */
    CHECK(u32_at(&out, at) == UINT32_C(0x04034b50) && u16_at(&out, at + 4) == 10 &&
          u16_at(&out, at + 6) == 0 && u16_at(&out, at + 8) == 0 && u16_at(&out, at + 10) == 0 &&
          u16_at(&out, at + 12) == 0x21);
    CHECK(u32_at(&out, at + 14) == litryn_zip_crc32(0, entries[0].bytes, 20) &&
          u32_at(&out, at + 18) == 20 && u32_at(&out, at + 22) == 20 &&
          u16_at(&out, at + 26) == 8 && u16_at(&out, at + 28) == 0);
    CHECK(!memcmp((const char *)out.data + at + 30, "mimetypeapplication/epub+zip", 28));
    at += 30 + 8 + 20;
    /* A UTF-8 name says so. */
    CHECK(u32_at(&out, at) == UINT32_C(0x04034b50) && u16_at(&out, at + 6) == 1u << 11);
    at += 30 + strlen("a/é.txt") + 1;
    CHECK(u32_at(&out, at) == UINT32_C(0x04034b50) && u32_at(&out, at + 14) == 0);
    at += 30 + 5;
    const size_t directory = at;
    CHECK(u32_at(&out, at) == UINT32_C(0x02014b50) && u32_at(&out, at + 42) == 0);
    at += 46 + 8;
    CHECK(u32_at(&out, at) == UINT32_C(0x02014b50) && u32_at(&out, at + 42) == 58);
    at += 46 + strlen("a/é.txt");
    CHECK(u32_at(&out, at) == UINT32_C(0x02014b50));
    at += 46 + 5;
    CHECK(u32_at(&out, at) == UINT32_C(0x06054b50) && u16_at(&out, at + 8) == 3 &&
          u16_at(&out, at + 10) == 3 && u32_at(&out, at + 12) == at - directory &&
          u32_at(&out, at + 16) == directory - 4 && u16_at(&out, at + 20) == 0);
    CHECK(out.length == at + 22);
    /* Exact: the same again. */
    litryn_vector again = bytes_of(litryn_allocator_system());
    CHECK(litryn_vector_append(&again, "kept", 4) == LITRYN_OK);
    CHECK(litryn_zip_store(entries, 3, &again) == LITRYN_OK);
    CHECK(again.length == out.length && !memcmp(again.data, out.data, out.length));
    litryn_vector_destroy(&again);
    /* Refusals leave the output as it was. */
    const size_t was = out.length;
    const litryn_zip_entry unnamed[] = {{"", NULL, 0}};
    CHECK(litryn_zip_store(unnamed, 1, &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_zip_entry no_bytes[] = {{"x", NULL, 1}};
    CHECK(litryn_zip_store(no_bytes, 1, &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    char *long_name = malloc(0x10001u);
    CHECK(long_name);
    memset(long_name, 'n', 0x10000u);
    long_name[0x10000u] = '\0';
    const litryn_zip_entry too_long[] = {{long_name, NULL, 0}};
    CHECK(litryn_zip_store(too_long, 1, &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    long_name[0xffffu] = '\0'; /* The longest a name may be. */
    CHECK(litryn_zip_store(too_long, 1, &out) == LITRYN_OK);
    free(long_name);
    out.length = was;
    /* An archive whose size would pass SIZE_MAX is refused before anything is written. */
    const litryn_zip_entry huge[] = {{"a", (const unsigned char *)"x", SIZE_MAX - 40}};
    CHECK(litryn_zip_store(huge, 1, &out) == LITRYN_ERROR_LIMIT);
    CHECK(out.length == was && !memcmp(out.data, "kept", 4));
    /* Allocation failure leaves it too. */
    test_allocator_state state = {.fail_on_attempt = 1};
    litryn_vector failing = bytes_of(test_allocator_make(&state));
    CHECK(litryn_zip_store(entries, 3, &failing) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(failing.length == 0 && state.live_count == 0);
    litryn_vector_destroy(&failing);
    litryn_vector_destroy(&out);
}

/* An archive of 65,535 entries or more takes the ZIP64 end records, its end record's counts
 * all ones pointing to them; one of fewer takes none. */
static void zip64_records(void)
{
    const size_t count = 0xffffu;
    litryn_zip_entry *entries = malloc(count * sizeof(*entries));
    char (*names)[8] = malloc(count * sizeof(*names));
    CHECK(entries && names);
    for (size_t i = 0; i < count; ++i)
    {
        (void)snprintf(names[i], sizeof(names[i]), "%05zx", i);
        entries[i] = (litryn_zip_entry){names[i], NULL, 0};
    }
    litryn_vector out = bytes_of(litryn_allocator_system());
    CHECK(litryn_zip_store(entries, count - 1, &out) == LITRYN_OK);
    size_t end = out.length - 22;
    CHECK(u32_at(&out, end) == UINT32_C(0x06054b50) && u16_at(&out, end + 10) == count - 1);
    CHECK(u32_at(&out, end - 20) != UINT32_C(0x07064b50));
    out.length = 0;
    CHECK(litryn_zip_store(entries, count, &out) == LITRYN_OK);
    end = out.length - 22;
    CHECK(u32_at(&out, end) == UINT32_C(0x06054b50) && u16_at(&out, end + 8) == 0xffffu &&
          u16_at(&out, end + 10) == 0xffffu);
    const size_t locator = end - 20;
    const size_t record = locator - 56;
    CHECK(u32_at(&out, locator) == UINT32_C(0x07064b50) && u32_at(&out, locator + 8) == record);
    CHECK(u32_at(&out, record) == UINT32_C(0x06064b50) && u32_at(&out, record + 24) == count &&
          u32_at(&out, record + 32) == count);
    litryn_vector_destroy(&out);
    free(names);
    free(entries);
}

/* The time a package is modified, in the form `dcterms:modified` takes. */
static void timestamps(void)
{
    char t[21];
    CHECK(litryn_epub_timestamp(0, t) && !strcmp(t, "1970-01-01T00:00:00Z"));
    CHECK(litryn_epub_timestamp(1700000000, t) && !strcmp(t, "2023-11-14T22:13:20Z"));
    CHECK(litryn_epub_timestamp(951782400, t) && !strcmp(t, "2000-02-29T00:00:00Z"));
    CHECK(litryn_epub_timestamp(253402300799, t) && !strcmp(t, "9999-12-31T23:59:59Z"));
    CHECK(!litryn_epub_timestamp(253402300800, t) && !litryn_epub_timestamp(-1, t));
}

static const litryn_epub_metadata metadata = {.title = (const unsigned char *)"A & B",
                                              .title_length = 5,
                                              .author = (const unsigned char *)"Ann",
                                              .author_length = 3,
                                              .language = "en",
                                              .identifier =
                                                  "urn:uuid:00000000-0000-8000-8000-000000000000",
                                              .modified = 1700000000};

/* The navigation document nests a heading one level deeper in a list of its own and closes them
 * where the levels rise again; with no headings it goes to the first content document. */
static void navigation(void)
{
    const litryn_epub_heading headings[] = {
        {1, "index.xhtml#a", (const unsigned char *)"One", 3},
        {2, "index.xhtml#b", (const unsigned char *)"One <1>", 7},
        {3, "index.xhtml#c", (const unsigned char *)"Deep", 4},
        {1, "index.xhtml#d", (const unsigned char *)"Two", 3}};
    litryn_vector nav = bytes_of(litryn_allocator_system());
    CHECK(litryn_epub_nav(&metadata, headings, 4, &nav) == LITRYN_OK);
    CHECK(contains(&nav, "<nav epub:type=\"toc\""));
    CHECK(contains(&nav, "<a href=\"index.xhtml#a\">One</a>"));
    CHECK(contains(&nav, "<a href=\"index.xhtml#b\">One &lt;1&gt;</a>"));
    CHECK(contains(&nav, "<a href=\"index.xhtml#c\">Deep</a></li></ol></li></ol></li>"));
    CHECK(contains(&nav, "<a href=\"index.xhtml#d\">Two</a></li></ol>"));
    litryn_vector_destroy(&nav);
}

/* The package: mimetype first and stored, the container, the package document naming every file
 * with its properties and the spine, the navigation, then the files under OEBPS/, exact; a file
 * path that could leave the package is refused and the output is left as it was. */
static void package(void)
{
    const litryn_epub_file files[] = {
        {"index.xhtml", "application/xhtml+xml", (const unsigned char *)"<html/>", 7,
         LITRYN_EPUB_MATHML, true},
        {"style.css", "text/css", (const unsigned char *)"p{}", 3, 0, false},
        {"images/a.png", "image/png", (const unsigned char *)"PNG", 3, 0, false}};
    litryn_vector out = bytes_of(litryn_allocator_system());
    CHECK(litryn_epub_write(litryn_allocator_system(), &metadata, NULL, 0, files, 3, SIZE_MAX,
                            &out) == LITRYN_OK);
    CHECK(!memcmp(out.data, "PK\3\4", 4) && u16_at(&out, 8) == 0 && u16_at(&out, 26) == 8 &&
          u16_at(&out, 28) == 0 && !memcmp((const char *)out.data + 30, "mimetype", 8) &&
          !memcmp((const char *)out.data + 38, "application/epub+zip", 20));
    CHECK(contains(&out, "META-INF/container.xml"));
    CHECK(contains(&out, "full-path=\"OEBPS/content.opf\""));
    CHECK(contains(&out, "<dc:title>A &amp; B</dc:title>"));
    CHECK(contains(&out, "<dc:creator>Ann</dc:creator>"));
    CHECK(contains(&out, "<dc:language>en</dc:language>"));
    CHECK(contains(&out, "<meta property=\"dcterms:modified\">2023-11-14T22:13:20Z</meta>"));
    CHECK(contains(&out, "href=\"index.xhtml\" media-type=\"application/xhtml+xml\" "
                         "properties=\"mathml\""));
    CHECK(contains(&out, "href=\"images/a.png\" media-type=\"image/png\""));
    CHECK(contains(&out, "properties=\"nav\""));
    CHECK(contains(&out, "<itemref idref=\"item-1\"/>"));
    CHECK(!contains(&out, "<itemref idref=\"item-2\"/>"));
    CHECK(contains(&out, "OEBPS/images/a.png"));
    /* Exact. */
    litryn_vector again = bytes_of(litryn_allocator_system());
    CHECK(litryn_epub_write(litryn_allocator_system(), &metadata, NULL, 0, files, 3, SIZE_MAX,
                            &again) == LITRYN_OK);
    CHECK(again.length == out.length && !memcmp(again.data, out.data, out.length));
    litryn_vector_destroy(&again);
    /* Refusals. */
    const size_t was = out.length;
    static const char *const unsafe[] = {"../x", "/x", "a//b", "a/./b", "a b", ""};
    for (size_t i = 0; i < sizeof(unsafe) / sizeof(unsafe[0]); ++i)
    {
        litryn_epub_file bad = files[1];
        bad.path = unsafe[i];
        CHECK(litryn_epub_write(litryn_allocator_system(), &metadata, NULL, 0, &bad, 1, SIZE_MAX,
                                &out) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(out.length == was);
    }
    CHECK(litryn_epub_write(litryn_allocator_system(), &metadata, NULL, 0, files, 3, was - 1,
                            &out) == LITRYN_ERROR_LIMIT);
    CHECK(out.length == was);
    litryn_vector_destroy(&out);
    /* Allocation failure at every attempt: refused, nothing kept, nothing leaked. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        const litryn_allocator alloc = test_allocator_make(&state);
        litryn_vector into = bytes_of(alloc);
        const litryn_result r =
            litryn_epub_write(alloc, &metadata, NULL, 0, files, 3, SIZE_MAX, &into);
        if (r == LITRYN_OK)
        {
            CHECK(fail > 1 && into.length == was);
            litryn_vector_destroy(&into);
            CHECK(state.live_count == 0);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && into.length == 0);
        litryn_vector_destroy(&into);
        CHECK(state.live_count == 0);
    }
}

static uint32_t be32_at(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* Whether a font's every table checksum, and head's checksum adjustment over the whole file,
 * hold. */
static bool sums_hold(const unsigned char *font, size_t length)
{
    CHECK(length % 4 == 0 && length >= 12);
    const size_t tables = (size_t)font[4] << 8 | font[5];
    uint32_t whole = 0;
    for (size_t i = 0; i < length; i += 4)
    {
        whole += be32_at(font + i);
    }
    CHECK(whole == 0xb1b0afbau);
    for (size_t t = 0; t < tables; ++t)
    {
        const unsigned char *r = font + 12 + 16 * t;
        const size_t offset = be32_at(r + 8), bytes = be32_at(r + 12);
        CHECK(offset % 4 == 0 && offset <= length && bytes <= length - offset);
        uint32_t sum = 0;
        for (size_t i = 0; i < bytes; i += 4)
        {
            unsigned char word[4] = {0, 0, 0, 0};
            memcpy(word, font + offset + i, bytes - i < 4 ? bytes - i : 4);
            if (!memcmp(r, "head", 4) && i == 8)
            {
                memset(word, 0, 4);
            }
            sum += be32_at(word);
        }
        CHECK(sum == be32_at(r + 4));
    }
    return true;
}

static void sfnt_names(const char *path)
{
    FILE *file = fopen(path, "rb");
    CHECK(file);
    CHECK(fseek(file, 0, SEEK_END) == 0);
    const long size = ftell(file);
    CHECK(size > 12 && fseek(file, 0, SEEK_SET) == 0);
    unsigned char *font = malloc((size_t)size);
    CHECK(font && fread(font, 1, (size_t)size, file) == (size_t)size);
    fclose(file);
    const size_t length = (size_t)size;
    litryn_sfnt_licence l;
    CHECK(litryn_sfnt_licence_read(font, length, &l) == LITRYN_OK);
    CHECK(l.open_font_licence && l.embeddable && l.subsettable && l.weight == 400 && !l.italic &&
          !l.variable);
    CHECK(litryn_sfnt_family_is(font, length, "Tinos", 5) &&
          litryn_sfnt_family_is(font, length, "tINOS", 5) &&
          !litryn_sfnt_family_is(font, length, "Tino", 4) &&
          !litryn_sfnt_family_is(font, length, "Arimo", 5));
    /* Renamed: the new family and none of the old, the licence and every sum kept. */
    litryn_vector out = bytes_of(litryn_allocator_system());
    CHECK(litryn_vector_append(&out, "x", 1) == LITRYN_OK);
    CHECK(litryn_sfnt_rename(font, length, "Litryn Face 1", "Bold Italic", &out) == LITRYN_OK);
    const unsigned char *renamed = (const unsigned char *)out.data + 1;
    const size_t renamed_length = out.length - 1;
    CHECK(sums_hold(renamed, renamed_length));
    CHECK(litryn_sfnt_family_is(renamed, renamed_length, "Litryn Face 1", 13) &&
          !litryn_sfnt_family_is(renamed, renamed_length, "Tinos", 5));
    litryn_sfnt_licence again;
    CHECK(litryn_sfnt_licence_read(renamed, renamed_length, &again) == LITRYN_OK &&
          again.open_font_licence && again.weight == l.weight);
    /* The same font renamed alike gives the same bytes. */
    litryn_vector twice = bytes_of(litryn_allocator_system());
    CHECK(litryn_sfnt_rename(font, length, "Litryn Face 1", "Bold Italic", &twice) == LITRYN_OK);
    CHECK(twice.length == renamed_length && !memcmp(twice.data, renamed, renamed_length));
    litryn_vector_destroy(&twice);
    /* Refusals leave the output as it was. */
    const size_t held = out.length;
    CHECK(litryn_sfnt_rename(font, length, "Litryn/Face", "Regular", &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_sfnt_rename(font, length, "Litryn Face 1", "Oblique", &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_sfnt_rename(font, 11, "Litryn Face 1", "Regular", &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_sfnt_licence_read(font, 11, &again) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* A table directory past the bytes, and a name table whose string lies past its end. */
    unsigned char *broken = malloc(length);
    CHECK(broken);
    memcpy(broken, font, length);
    broken[4] = 0xff;
    CHECK(litryn_sfnt_rename(broken, length, "Litryn Face 1", "Regular", &out) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    memcpy(broken, font, length);
    const size_t tables = (size_t)font[4] << 8 | font[5];
    for (size_t t = 0; t < tables; ++t)
    {
        unsigned char *r = broken + 12 + 16 * t;
        if (!memcmp(r, "name", 4))
        {
            r[12] = r[13] = r[14] = 0;
            r[15] = 8; /* Eight bytes: its header and less than one record. */
        }
    }
    CHECK(litryn_sfnt_rename(broken, length, "Litryn Face 1", "Regular", &out) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          litryn_sfnt_licence_read(broken, length, &again) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(out.length == held);
    free(broken);
    litryn_vector_destroy(&out);
    /* Allocation failure at every attempt: refused, the output as it was, nothing left. */
    size_t attempts = 0;
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state state = {.fail_on_attempt = fail};
        litryn_vector into = bytes_of(test_allocator_make(&state));
        const litryn_result r = litryn_sfnt_rename(font, length, "Litryn Face 1", "Regular", &into);
        if (r == LITRYN_OK)
        {
            attempts = fail - 1;
            litryn_vector_destroy(&into);
            CHECK(!state.live_count);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && into.length == 0);
        litryn_vector_destroy(&into);
        CHECK(!state.live_count && !state.metadata_error);
    }
    CHECK(attempts >= 2);
    free(font);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    xml_text();
    xhtml_writer();
    crc32_values();
    zip_layout();
    zip64_records();
    timestamps();
    navigation();
    package();
    sfnt_names(argv[1]);
    return EXIT_SUCCESS;
}
