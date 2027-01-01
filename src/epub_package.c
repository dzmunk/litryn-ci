#include "epub_package.h"
#include "xhtml.h"
#include "zip_store.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result tried = (x); \
        if (tried != LITRYN_OK) \
            return tried; \
    } while (0)

static litryn_result put(litryn_vector *out, const char *text)
{
    return litryn_vector_append(out, text, strlen(text));
}

bool litryn_epub_timestamp(int64_t time, char out[21])
{
    if (time < 0 || time > INT64_C(253402300799))
    {
        return false;
    }
    /* Days to a civil date (proleptic Gregorian), from 1970-01-01. */
    int64_t days = time / 86400;
    const int64_t seconds = time % 86400;
    days += 719468;
    const int64_t era = days / 146097;
    const int64_t day_of_era = days - era * 146097;
    const int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const int64_t shifted = (5 * day_of_year + 2) / 153;
    const int64_t day = day_of_year - (153 * shifted + 2) / 5 + 1;
    const int64_t month = shifted < 10 ? shifted + 3 : shifted - 9;
    const int64_t year = year_of_era + era * 400 + (month <= 2);
    const int64_t fields[6] = {year, month, day, seconds / 3600, seconds / 60 % 60, seconds % 60};
    static const char separators[6] = {'-', '-', 'T', ':', ':', 'Z'};
    size_t at = 0;
    for (size_t i = 0; i < 6; ++i)
    {
        const int digits = i ? 2 : 4;
        for (int d = digits - 1; d >= 0; --d)
        {
            int64_t v = fields[i];
            for (int k = 0; k < d; ++k)
            {
                v /= 10;
            }
            out[at++] = (char)('0' + v % 10);
        }
        out[at++] = separators[i];
    }
    out[at] = '\0';
    return true;
}

/* Whether `path` is a relative name an archive and a manifest both take as it is. */
static bool path_valid(const char *path)
{
    if (!path || !*path || *path == '/')
    {
        return false;
    }
    size_t segment = 0;
    bool dots = true;
    for (const char *c = path;; ++c)
    {
        if (*c == '/' || !*c)
        {
            if (!segment || (dots && segment <= 2))
            {
                return false; /* Empty, "." or "..". */
            }
            if (!*c)
            {
                return true;
            }
            segment = 0;
            dots = true;
            continue;
        }
        const bool letter = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                            (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.';
        if (!letter)
        {
            return false;
        }
        dots = dots && *c == '.';
        ++segment;
    }
}

static const char *language_of(const litryn_epub_metadata *m)
{
    return m->language && *m->language ? m->language : "und";
}

static litryn_result head(litryn_xhtml_writer *w, const litryn_epub_metadata *m)
{
    const char *language = language_of(m);
    const litryn_xhtml_attribute root[] = {
        {"xmlns", (const unsigned char *)"http://www.w3.org/1999/xhtml", SIZE_MAX},
        {"xmlns:epub", (const unsigned char *)"http://www.idpf.org/2007/ops", SIZE_MAX},
        {"lang", (const unsigned char *)language, SIZE_MAX},
        {"xml:lang", (const unsigned char *)language, SIZE_MAX}};
    TRY(litryn_xhtml_literal(w, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n"));
    TRY(litryn_xhtml_open(w, "html", root, 4, false));
    TRY(litryn_xhtml_open(w, "head", NULL, 0, true));
    const litryn_xhtml_attribute charset[] = {{"charset", (const unsigned char *)"UTF-8", 5}};
    TRY(litryn_xhtml_void(w, "meta", charset, 1, true));
    TRY(litryn_xhtml_open(w, "title", NULL, 0, true));
    TRY(litryn_xhtml_text(w, m->title, m->title_length));
    TRY(litryn_xhtml_close(w));
    return litryn_xhtml_close(w);
}

litryn_result litryn_epub_nav(const litryn_epub_metadata *m, const litryn_epub_heading *headings,
                              size_t heading_count, litryn_vector *out)
{
    if (!m || !out || (heading_count && !headings))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t was = out->length;
    litryn_xhtml_writer w;
    TRY(litryn_xhtml_init(&w, out->allocator, out, SIZE_MAX));
    (void)head(&w, m);
    const litryn_xhtml_attribute toc[] = {{"epub:type", (const unsigned char *)"toc", 3},
                                          {"id", (const unsigned char *)"toc", 3}};
    (void)litryn_xhtml_open(&w, "body", NULL, 0, true);
    (void)litryn_xhtml_open(&w, "nav", toc, 2, true);
    (void)litryn_xhtml_open(&w, "ol", NULL, 0, true);
    /* The levels of the lists open, the outermost first; each list but the outermost stands in
     * the item before it, which stays open while it does. A heading deeper than the one before
     * opens one list whatever levels it passes over. */
    unsigned levels[8] = {0};
    size_t depth = 1;
    bool item = false;
    for (size_t i = 0; i < heading_count; ++i)
    {
        const litryn_epub_heading *h = &headings[i];
        if (!h->href || h->level < 1 || h->level > 6)
        {
            litryn_xhtml_release(&w);
            out->length = was;
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!item)
        {
            levels[0] = h->level;
        }
        else if (h->level > levels[depth - 1])
        {
            (void)litryn_xhtml_open(&w, "ol", NULL, 0, true);
            levels[depth++] = h->level;
        }
        else
        {
            (void)litryn_xhtml_close(&w); /* The item before. */
            while (depth > 1 && h->level < levels[depth - 1])
            {
                (void)litryn_xhtml_close(&w); /* Its list. */
                (void)litryn_xhtml_close(&w); /* The item holding it. */
                --depth;
            }
        }
        (void)litryn_xhtml_open(&w, "li", NULL, 0, true);
        const litryn_xhtml_attribute href[] = {{"href", (const unsigned char *)h->href, SIZE_MAX}};
        (void)litryn_xhtml_open(&w, "a", href, 1, false);
        (void)litryn_xhtml_text(&w, h->title, h->title_length);
        (void)litryn_xhtml_close(&w);
        item = true;
    }
    if (!item)
    {
        /* A list holds at least one item: with no heading, the publication's start. */
        const litryn_xhtml_attribute href[] = {{"href", (const unsigned char *)"#", 1}};
        (void)litryn_xhtml_open(&w, "li", NULL, 0, true);
        (void)litryn_xhtml_open(&w, "a", href, 1, false);
        (void)litryn_xhtml_text(&w, m->title, m->title_length);
        (void)litryn_xhtml_close(&w);
    }
    while (litryn_xhtml_depth(&w))
    {
        (void)litryn_xhtml_close(&w);
    }
    (void)litryn_xhtml_literal(&w, "\n");
    const litryn_result r = litryn_xhtml_finish(&w);
    litryn_xhtml_release(&w);
    if (r != LITRYN_OK)
    {
        out->length = was;
    }
    return r;
}

/* File i's manifest id, `item-` and i + 1 in decimal: at most 26 bytes with its NUL. */
static void item_id(size_t i, char id[32])
{
    char digits[21];
    size_t n = 0;
    uint64_t v = (uint64_t)i + 1;
    do
    {
        digits[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    memcpy(id, "item-", 5);
    for (size_t k = 0; k < n; ++k)
    {
        id[5 + k] = digits[n - 1 - k];
    }
    id[5 + n] = '\0';
}

/* An element of text: `<name>text</name>` on a line of its own. */
static litryn_result element(litryn_vector *out, const char *open, const unsigned char *text,
                             size_t length, const char *close)
{
    TRY(put(out, open));
    TRY(litryn_xml_text(out, text, length));
    return put(out, close);
}

static litryn_result opf_body(const litryn_epub_metadata *m, const litryn_epub_file *files,
                              size_t count, litryn_vector *out)
{
    char stamp[21];
    if (!litryn_epub_timestamp(m->modified, stamp))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *language = language_of(m);
    TRY(put(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package "
                 "xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
                 "unique-identifier=\"uid\" xml:lang=\""));
    TRY(litryn_xml_text(out, (const unsigned char *)language, strlen(language)));
    TRY(put(out, "\">\n<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"));
    TRY(element(out, "<dc:identifier id=\"uid\">", (const unsigned char *)m->identifier,
                strlen(m->identifier), "</dc:identifier>\n"));
    TRY(element(out, "<dc:title>", m->title, m->title_length, "</dc:title>\n"));
    TRY(element(out, "<dc:language>", (const unsigned char *)language, strlen(language),
                "</dc:language>\n"));
    if (m->author_length)
    {
        TRY(element(out, "<dc:creator>", m->author, m->author_length, "</dc:creator>\n"));
    }
    if (m->description_length)
    {
        TRY(element(out, "<dc:description>", m->description, m->description_length,
                    "</dc:description>\n"));
    }
    TRY(element(out, "<meta property=\"dcterms:modified\">", (const unsigned char *)stamp,
                strlen(stamp), "</meta>\n"));
    TRY(put(out, "</metadata>\n<manifest>\n<item id=\"nav\" href=\"nav.xhtml\" "
                 "media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"));
    char id[32];
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_epub_file *f = &files[i];
        item_id(i, id);
        TRY(put(out, "<item id=\""));
        TRY(put(out, id));
        TRY(put(out, "\" href=\""));
        TRY(put(out, f->path));
        TRY(put(out, "\" media-type=\""));
        TRY(litryn_xml_text(out, (const unsigned char *)f->media_type, strlen(f->media_type)));
        TRY(put(out, "\""));
        if (f->properties & (LITRYN_EPUB_MATHML | LITRYN_EPUB_SVG))
        {
            TRY(put(out, " properties=\""));
            TRY(put(out, f->properties & LITRYN_EPUB_MATHML ? "mathml" : ""));
            TRY(put(out, (f->properties & LITRYN_EPUB_MATHML) && (f->properties & LITRYN_EPUB_SVG)
                             ? " "
                             : ""));
            TRY(put(out, f->properties & LITRYN_EPUB_SVG ? "svg" : ""));
            TRY(put(out, "\""));
        }
        TRY(put(out, "/>\n"));
    }
    TRY(put(out, "</manifest>\n<spine>\n"));
    for (size_t i = 0; i < count; ++i)
    {
        if (files[i].spine)
        {
            item_id(i, id);
            TRY(put(out, "<itemref idref=\""));
            TRY(put(out, id));
            TRY(put(out, "\"/>\n"));
        }
    }
    return put(out, "</spine>\n</package>\n");
}

/* Whether the metadata and files make a publication: a title, an identifier, valid distinct
 * paths, a media type each and something in the spine. */
static bool admissible(const litryn_epub_metadata *m, const litryn_epub_file *files, size_t count)
{
    if (!m || !m->title || !m->title_length || !m->identifier || !*m->identifier ||
        (count && !files) || (m->author_length && !m->author) ||
        (m->description_length && !m->description))
    {
        return false;
    }
    bool spine = false;
    for (size_t i = 0; i < count; ++i)
    {
        if (!path_valid(files[i].path) || !files[i].media_type || !*files[i].media_type ||
            (files[i].length && !files[i].bytes) || !strcmp(files[i].path, "nav.xhtml") ||
            !strcmp(files[i].path, "content.opf"))
        {
            return false;
        }
        for (size_t k = 0; k < i; ++k)
        {
            if (!strcmp(files[k].path, files[i].path))
            {
                return false;
            }
        }
        spine = spine || files[i].spine;
    }
    return spine;
}

/* The package document. */
static litryn_result package_document(const litryn_epub_metadata *m, const litryn_epub_file *files,
                                      size_t count, litryn_vector *out)
{
    if (!out || !admissible(m, files, count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t was = out->length;
    const litryn_result r = opf_body(m, files, count, out);
    if (r != LITRYN_OK)
    {
        out->length = was;
    }
    return r;
}

static const char container_xml[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
    "<rootfiles>\n"
    "<rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>\n"
    "</rootfiles>\n"
    "</container>\n";

litryn_result litryn_epub_write(litryn_allocator allocator, const litryn_epub_metadata *m,
                                const litryn_epub_heading *headings, size_t heading_count,
                                const litryn_epub_file *files, size_t count, size_t limit,
                                litryn_vector *out)
{
    if (!out || out->element_size != 1 || !admissible(m, files, count) ||
        (heading_count && !headings))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char stamp[21];
    if (!litryn_epub_timestamp(m->modified, stamp))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > (SIZE_MAX - 4) / (sizeof(litryn_zip_entry) + 64))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector opf = {0};
    litryn_vector nav = {0};
    litryn_vector names = {0};
    litryn_zip_entry *entries = NULL;
    const size_t entry_bytes = (count + 4) * sizeof(*entries);
    litryn_result r = litryn_vector_init(&opf, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&nav, allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&names, allocator, 1, 1) : r;
    r = r == LITRYN_OK ? package_document(m, files, count, &opf) : r;
    /* With no heading, the navigation goes to the first file read. */
    litryn_epub_heading start = {.level = 1, .title = m->title, .title_length = m->title_length};
    for (size_t i = 0; i < count && !start.href; ++i)
    {
        start.href = files[i].spine ? files[i].path : NULL;
    }
    r = r == LITRYN_OK ? litryn_epub_nav(m, heading_count ? headings : &start,
                                         heading_count ? heading_count : 1, &nav)
                       : r;
    r = r == LITRYN_OK
            ? litryn_allocate(allocator, entry_bytes, _Alignof(litryn_zip_entry), (void **)&entries)
            : r;
    /* Each file's name in the archive, under OEBPS/, held whole before any is pointed to. */
    size_t name_bytes = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t n = strlen(files[i].path) + 7;
        r = n > SIZE_MAX - name_bytes ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        name_bytes += r == LITRYN_OK ? n : 0;
    }
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&names, name_bytes ? name_bytes : 1) : r;
    if (r == LITRYN_OK)
    {
        static const char mimetype[] = "application/epub+zip";
        entries[0] =
            (litryn_zip_entry){"mimetype", (const unsigned char *)mimetype, sizeof(mimetype) - 1};
        entries[1] =
            (litryn_zip_entry){"META-INF/container.xml", (const unsigned char *)container_xml,
                               sizeof(container_xml) - 1};
        entries[2] = (litryn_zip_entry){"OEBPS/content.opf", opf.data, opf.length};
        entries[3] = (litryn_zip_entry){"OEBPS/nav.xhtml", nav.data, nav.length};
        for (size_t i = 0; i < count; ++i)
        {
            char *name = (char *)names.data + names.length;
            (void)litryn_vector_append(&names, "OEBPS/", 6); /* Reserved: never fails. */
            (void)litryn_vector_append(&names, files[i].path, strlen(files[i].path) + 1);
            entries[4 + i] = (litryn_zip_entry){name, files[i].bytes, files[i].length};
        }
        const size_t was = out->length;
        r = litryn_zip_store(entries, count + 4, out);
        if (r == LITRYN_OK && out->length - was > limit)
        {
            out->length = was;
            r = LITRYN_ERROR_LIMIT;
        }
    }
    if (entries)
    {
        litryn_deallocate(allocator, entries, entry_bytes, _Alignof(litryn_zip_entry));
    }
    litryn_vector_destroy(&names);
    litryn_vector_destroy(&nav);
    litryn_vector_destroy(&opf);
    return r;
}
