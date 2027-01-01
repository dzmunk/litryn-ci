/* Independent evidence of reflowable output (OUTPUT "HTML and EPUB"): this runs the shipped
 * `litryn compile` on bundled examples and reads what it writes with its own small readers, no
 * engine code but core's inflater for the PDF. The HTML's elements are the tagged PDF's elements in
 * the same order; every XHTML file, the folder's and the EPUB's, is well-formed XML; the EPUB's
 * mimetype comes first, stored; the same source gives the same bytes. Each face the style sheet
 * declares is a file there whose own name table names the declared family and keeps its SIL Open
 * Font License record, read by a reader of its own. With `--epubcheck JAR`, each
 * EPUB is also checked by EPUBCheck, when java and the jar are there (skipped, exit 77, when not).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_streams.h"
#include "platform.h"

#define CHECK(x) \
    do \
    { \
        if (!(x)) \
        { \
            if (!quiet) \
                fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
            return false; \
        } \
    } while (0)

static const char *litryn, *root, *work;
static bool quiet; /* While the negative controls run, whose refusals are expected. */

/* The examples read: headings, lists, notes, figures, tables, quotes, maths, code, languages,
 * links and contents between them. */
static const char *const examples[] = {"tagged-publication", "technical-article", "maths",
                                       "footnotes",          "endnotes",          "tables",
                                       "bell-street",        "generated-report",  "page-references",
                                       "counters",           "ebook-river"};

/* Text the HTML must hold, generated where it is set: what each says in print. */
static const struct
{
    const char *example, *text;
} generated[] = {
    /* \page-count and \page-number read the pages the PDF has. */
    {"page-references", "The guide has 5 pages, from page"},
    {"page-references", "This sentence is on page 4.</p>"},
    /* An equation's number, without the tab that sets it apart on the page. */
    {"maths", "</math><span class=\"litryn-equation-number\">(4)</span></p>"},
    /* A contents entry goes to its heading, maths in its title too. */
    {"maths", "<p><a href=\"#_h1\">Three results on <math"},
    /* Contents of figures, of each kind, go to them. */
    {"counters", "\">Plate I The east bank.</a></p>"},
    {"counters", "\">Figure 1.1 Depths at the weir.</a></p>"},
    /* A heading numbered with a tab after its number: its entry still goes to it. */
    {"ebook-river", "<p><a href=\"#_h2\">Chapter 2\tThe tides</a></p>"},
};

/* Every link within the document goes to an element it has: `href="#x"` to an `id="x"`. */
static bool links_resolve(const unsigned char *html, size_t length, const char *name)
{
    const unsigned char *end = html + length;
    for (const unsigned char *at = html; (at = pdf_streams_find(at, end, "href=\"#")) != NULL;)
    {
        at += strlen("href=\"#");
        const unsigned char *close = memchr(at, '"', (size_t)(end - at));
        char needle[300];
        const size_t n = close ? (size_t)(close - at) : 0;
        if (!n || n > sizeof(needle) - 7)
        {
            if (!quiet)
            {
                fprintf(stderr, "%s: a link goes to no element: %.40s\n", name, (const char *)at);
            }
            return false;
        }
        memcpy(needle, " id=\"", 5);
        memcpy(needle + 5, at, n);
        memcpy(needle + 5 + n, "\"", 2);
        if (!pdf_streams_find(html, end, needle))
        {
            if (!quiet)
            {
                fprintf(stderr, "%s: a link goes to %s, which no element is\n", name, needle + 1);
            }
            return false;
        }
    }
    return true;
}

/* The generated text each example's HTML must hold, and no tab in an equation's paragraph. */
static bool generated_text(const unsigned char *html, size_t length, const char *name)
{
    for (size_t i = 0; i < sizeof(generated) / sizeof(generated[0]); ++i)
    {
        if (!strcmp(generated[i].example, name) &&
            !pdf_streams_find(html, html + length, generated[i].text))
        {
            if (!quiet)
            {
                fprintf(stderr, "%s: the HTML does not hold %s\n", name, generated[i].text);
            }
            return false;
        }
    }
    return strcmp(name, "maths") || !memchr(html, '\t', length);
}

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
    if (!f)
    {
        fprintf(stderr, "cannot read %s\n", path);
        return false;
    }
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

/* Compiles `name`.litryn of a folder to work/name.EXT (`format` pdf, html or epub); its exit
 * status. */
static int compile_of(const char *folder, const char *name, const char *format, const char *ext)
{
    char command[4096];
    snprintf(command, sizeof(command),
             "cd '%s' && SOURCE_DATE_EPOCH=1700000000 '%s' compile --evaluate "
             "--format %s -o '%s/%s%s' '%s.litryn' 2>'%s/%s-%s.err'",
             folder, litryn, format, work, name, ext, name, work, name, format);
    return litryn_platform_shell(command);
}

/* The same of an example. */
static int compile(const char *name, const char *format, const char *ext)
{
    char folder[2048];
    snprintf(folder, sizeof(folder), "%s/examples", root);
    return compile_of(folder, name, format, ext);
}

/* -- A small XML reader ------------------------------------------------------------------------ */

static bool name_byte(unsigned char c, bool first)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' ||
           (!first && ((c >= '0' && c <= '9') || c == '-' || c == '.'));
}

/* A reference at `p` (after '&'): a predefined entity or a character reference. Its length past
 * '&', zero when it is none. */
static size_t reference(const unsigned char *p, const unsigned char *end)
{
    static const char *const named[] = {"amp;", "lt;", "gt;", "quot;", "apos;"};
    for (size_t i = 0; i < 5; ++i)
    {
        const size_t n = strlen(named[i]);
        if ((size_t)(end - p) >= n && !memcmp(p, named[i], n))
        {
            return n;
        }
    }
    if (p < end && *p == '#')
    {
        const bool hex = p + 1 < end && p[1] == 'x';
        size_t n = hex ? 2 : 1;
        size_t digits = 0;
        for (; p + n < end && p[n] != ';'; ++n, ++digits)
        {
            const unsigned char c = p[n];
            if (!((c >= '0' && c <= '9') ||
                  (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))))
            {
                return 0;
            }
        }
        return digits && p + n < end ? n + 1 : 0;
    }
    return 0;
}

/* Character data up to '<': every '&' a reference, no '>' after "]]", no control but tab, line
 * feed and carriage return, valid UTF-8 (checked whole by utf8_valid). */
static bool character_data(const unsigned char **at, const unsigned char *end, unsigned char stop)
{
    const unsigned char *p = *at;
    for (; p < end && *p != stop && *p != '<'; ++p)
    {
        if (*p == '&')
        {
            const size_t n = reference(p + 1, end);
            if (!n)
            {
                return false;
            }
            p += n;
        }
        else if (*p < 0x20 && *p != '\t' && *p != '\n' && *p != '\r')
        {
            return false;
        }
    }
    *at = p;
    return true;
}

static bool utf8_valid(const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n;)
    {
        const unsigned char c = p[i];
        const size_t length = c < 0x80                 ? 1
                              : c >= 0xc2 && c <= 0xdf ? 2
                              : c >= 0xe0 && c <= 0xef ? 3
                              : c >= 0xf0 && c <= 0xf4 ? 4
                                                       : 0;
        if (!length || i + length > n)
        {
            return false;
        }
        for (size_t k = 1; k < length; ++k)
        {
            if ((p[i + k] & 0xc0) != 0x80)
            {
                return false;
            }
        }
        if ((c == 0xe0 && p[i + 1] < 0xa0) || (c == 0xed && p[i + 1] >= 0xa0) ||
            (c == 0xf0 && p[i + 1] < 0x90) || (c == 0xf4 && p[i + 1] >= 0x90))
        {
            return false;
        }
        i += length;
    }
    return true;
}

/* One element event of a document read in order. */
typedef struct xml_event
{
    char name[32];
    char class_name[64];
    bool open, close; /* A start tag, an end tag; both for an empty element. */
} xml_event;

typedef void (*xml_visit)(void *, const xml_event *);

/* Whether `text` is a well-formed XML document of one root element, after an optional XML
 * declaration and doctype, each event passed to `visit` (may be NULL). Names up to 31 bytes. */
static bool well_formed(const unsigned char *text, size_t length, xml_visit visit, void *user)
{
    CHECK(utf8_valid(text, length));
    const unsigned char *p = text, *end = text + length;
    static const char declaration[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>";
    if ((size_t)(end - p) >= sizeof(declaration) - 1 &&
        !memcmp(p, declaration, sizeof(declaration) - 1))
    {
        p += sizeof(declaration) - 1;
    }
    while (p < end && (*p == '\n' || *p == ' '))
    {
        ++p;
    }
    static const char doctype[] = "<!DOCTYPE html>";
    if ((size_t)(end - p) >= sizeof(doctype) - 1 && !memcmp(p, doctype, sizeof(doctype) - 1))
    {
        p += sizeof(doctype) - 1;
    }
    char stack[256][32];
    size_t depth = 0;
    bool rooted = false;
    while (p < end)
    {
        if (*p != '<')
        {
            const unsigned char *from = p;
            CHECK(character_data(&p, end, '<'));
            for (const unsigned char *q = from; !depth && q < p; ++q)
            {
                CHECK(*q == '\n' || *q == ' ' || *q == '\t' || *q == '\r'); /* Outside the root. */
            }
            continue;
        }
        ++p;
        xml_event e = {0};
        if (p < end && *p == '/')
        {
            ++p;
            e.close = true;
        }
        size_t n = 0;
        CHECK(p < end && name_byte(*p, true));
        while (p < end && name_byte(*p, n == 0) && n < sizeof(e.name) - 1)
        {
            e.name[n++] = (char)*p++;
        }
        CHECK(p < end && !name_byte(*p, false));
        if (e.close)
        {
            CHECK(p < end && *p == '>' && depth && !strcmp(stack[depth - 1], e.name));
            ++p;
            --depth;
            if (visit)
            {
                visit(user, &e);
            }
            continue;
        }
        CHECK(!rooted || depth); /* One root. */
        rooted = true;
        e.open = true;
        char seen[16][32];
        size_t attributes = 0;
        for (;;)
        {
            const bool spaced = p < end && *p == ' ';
            while (p < end && (*p == ' ' || *p == '\n'))
            {
                ++p;
            }
            CHECK(p < end);
            if (*p == '>' || *p == '/')
            {
                break;
            }
            CHECK(spaced);
            char attribute[32] = {0};
            size_t k = 0;
            CHECK(name_byte(*p, true));
            while (p < end && name_byte(*p, k == 0) && k < sizeof(attribute) - 1)
            {
                attribute[k++] = (char)*p++;
            }
            CHECK(p + 1 < end && p[0] == '=' && p[1] == '"');
            p += 2;
            for (size_t i = 0; i < attributes; ++i)
            {
                CHECK(strcmp(seen[i], attribute)); /* Each attribute once. */
            }
            CHECK(attributes < 16);
            memcpy(seen[attributes++], attribute, sizeof(attribute));
            const unsigned char *value = p;
            CHECK(character_data(&p, end, '"'));
            CHECK(p < end && *p == '"');
            if (!strcmp(attribute, "class"))
            {
                const size_t v = (size_t)(p - value) < sizeof(e.class_name) - 1
                                     ? (size_t)(p - value)
                                     : sizeof(e.class_name) - 1;
                memcpy(e.class_name, value, v);
            }
            ++p;
        }
        if (*p == '/')
        {
            CHECK(p + 1 < end && p[1] == '>');
            p += 2;
            e.close = true;
        }
        else
        {
            ++p;
            CHECK(depth < sizeof(stack) / sizeof(stack[0]));
            memcpy(stack[depth++], e.name, sizeof(e.name));
        }
        if (visit)
        {
            visit(user, &e);
        }
    }
    CHECK(rooted && !depth);
    return true;
}

/* -- Roles in reading order ---------------------------------------------------------------------
 */

/* The block roles of a document, in order, as one string: "H1 P L LI P ...". Lbl, LBody and inline
 * elements are left out on both sides, notes' bodies too (the HTML writes them after the block
 * holding the mark, which the PDF nests at it), and consecutive Code is one listing. */
typedef struct roles
{
    char text[65536];
    size_t length;
    size_t notes, labels, captions; /* Marked notes, list item labels, figures' in lines. */
    bool overflow;
} roles;

static void role_add(roles *r, const char *role)
{
    const size_t n = strlen(role);
    if (r->length + n + 2 > sizeof(r->text))
    {
        r->overflow = true;
        return;
    }
    if (r->length)
    {
        r->text[r->length++] = ' ';
    }
    memcpy(r->text + r->length, role, n);
    r->length += n;
    r->text[r->length] = '\0';
}

typedef struct html_walk
{
    roles *out;
    size_t skip;    /* Inside an aside or maths: depth of elements to pass over. */
    bool code_last; /* The last block role was Code, with nothing since. */
} html_walk;

static void html_visit(void *user, const xml_event *e)
{
    html_walk *w = user;
    if (w->skip)
    {
        w->skip += e->open && !e->close;
        w->skip -= e->close && !e->open;
        return;
    }
    if (e->open && !e->close && (!strcmp(e->name, "aside") || !strcmp(e->name, "math")))
    {
        w->out->notes += !strcmp(e->name, "aside");
        w->skip = 1;
        return;
    }
    if (!e->open)
    {
        return;
    }

    static const struct
    {
        const char *element, *role;
    } map[] = {{"h1", "H1"},
               {"h2", "H2"},
               {"h3", "H3"},
               {"h4", "H4"},
               {"h5", "H5"},
               {"h6", "H6"},
               {"p", "P"},
               {"ul", "L"},
               {"ol", "L"},
               {"li", "LI"},
               {"figure", "Figure"},
               {"figcaption", "Caption"},
               {"caption", "Caption"},
               {"table", "Table"},
               {"thead", "THead"},
               {"tbody", "TBody"},
               {"tfoot", "TFoot"},
               {"tr", "TR"},
               {"th", "TH"},
               {"td", "TD"},
               {"blockquote", "BlockQuote"},
               {"pre", "Code"}};

    if (!strcmp(e->name, "span") && !strcmp(e->class_name, "litryn-label"))
    {
        ++w->out->labels;
        return;
    }
    if (!strcmp(e->name, "span") && !strcmp(e->class_name, "litryn-caption"))
    {
        ++w->out->captions;
        return;
    }
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
    {
        if (!strcmp(e->name, map[i].element))
        {
            role_add(w->out, map[i].role);
            return;
        }
    }
}

/* A structure element of the PDF: its role, its parent and its children in order. */
typedef struct element
{
    unsigned long id, parent;
    char role[24];
    unsigned long kids[512];
    size_t kid_count;
} element;

typedef struct tree
{
    element *items;
    size_t count;
} tree;

static element *element_of(const tree *t, unsigned long id)
{
    for (size_t i = 0; i < t->count; ++i)
    {
        if (t->items[i].id == id)
        {
            return &t->items[i];
        }
    }
    return NULL;
}

static void pdf_walk(const tree *t, const element *e, const element *parent, roles *out,
                     bool *code_last)
{
    const char *role = e->role;
    if (!strcmp(role, "Note"))
    {
        bool marked = false;
        for (size_t k = 0; k < e->kid_count; ++k)
        {
            const element *kid = element_of(t, e->kids[k]);
            marked = marked || (kid && !strcmp(kid->role, "Lbl"));
        }
        out->notes += marked;
        return;
    }
    /* A figure in a line is read in its paragraph's text, its captions too. */
    if (!strcmp(role, "Figure") && parent && !strcmp(parent->role, "P"))
    {
        for (size_t k = 0; k < e->kid_count; ++k)
        {
            const element *kid = element_of(t, e->kids[k]);
            out->captions += kid && !strcmp(kid->role, "Caption");
        }
        return;
    }
    const bool block = strcmp(role, "Document") && strcmp(role, "LBody") && strcmp(role, "Link") &&
                       strcmp(role, "Span") && strcmp(role, "Formula") && strcmp(role, "Lbl");
    if (!strcmp(role, "Lbl") && parent && !strcmp(parent->role, "LI"))
    {
        ++out->labels;
    }
    if (block && !(!strcmp(role, "Code") && *code_last))
    {
        role_add(out, role);
    }
    if (block)
    {
        *code_last = !strcmp(role, "Code");
    }
    /* HTML writes a table's caption first. */
    for (int pass = 0; pass < 2; ++pass)
    {
        for (size_t k = 0; k < e->kid_count; ++k)
        {
            const element *kid = element_of(t, e->kids[k]);
            const bool caption = kid && !strcmp(kid->role, "Caption");
            if (kid && (!strcmp(role, "Table") ? caption == (pass == 0) : pass == 0))
            {
                pdf_walk(t, kid, e, out, code_last);
            }
        }
    }
}

/* The PDF's structure tree, read from its StructElem objects. */
static bool pdf_roles(const bytes *pdf, roles *out)
{
    tree t = {calloc(4096, sizeof(element)), 0};
    CHECK(t.items);
    const unsigned char *at = pdf->data, *end = pdf->data + pdf->length;
    unsigned long document = 0;
    while ((at = pdf_streams_find(at, end, "<< /Type /StructElem /S /")) != NULL)
    {
        /* Its number: the "N 0 obj\n" just before. */
        const unsigned char *head = at;
        while (head > pdf->data && head[-1] != '\n')
        {
            --head;
        }
        const unsigned char *line = head - 1;
        while (line > pdf->data && line[-1] != '\n')
        {
            --line;
        }
        element *e = t.count < 4096 ? &t.items[t.count++] : NULL;
        if (!e)
        {
            free(t.items);
            return false;
        }
        e->id = strtoul((const char *)(head == at ? line : head), NULL, 10);
        at += strlen("<< /Type /StructElem /S /");
        size_t n = 0;
        while (at < end && *at != ' ' && n < sizeof(e->role) - 1)
        {
            e->role[n++] = (char)*at++;
        }
        const unsigned char *close = pdf_streams_find(at, end, "endobj");
        const unsigned char *parent = pdf_streams_find(at, close, "/P ");
        e->parent = parent ? strtoul((const char *)parent + 3, NULL, 10) : 0;
        const unsigned char *kids = pdf_streams_find(at, close, "/K [");
        for (const unsigned char *k = kids ? kids + 4 : close; k && k < close && *k != ']';)
        {
            char *after = NULL;
            const unsigned long v = strtoul((const char *)k, &after, 10);
            if ((const unsigned char *)after > k && !strncmp(after, " 0 R", 4) &&
                e->kid_count < 512)
            {
                e->kids[e->kid_count++] = v;
                k = (const unsigned char *)after + 4;
            }
            else
            {
                ++k;
            }
        }
        if (!strcmp(e->role, "Document"))
        {
            document = e->id;
        }
    }
    const element *top = element_of(&t, document);
    bool code_last = false;
    if (top)
    {
        pdf_walk(&t, top, NULL, out, &code_last);
    }
    free(t.items);
    CHECK(top && !out->overflow);
    return true;
}

/* -- The archive --------------------------------------------------------------------------------
 */

static unsigned le16(const unsigned char *p)
{
    return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Each stored entry of an archive by its local headers: the first `mimetype`, stored, holding
 * application/epub+zip; every .xhtml well-formed. */
static bool epub_entries(const bytes *epub, const char *name)
{
    const unsigned char *p = epub->data, *end = epub->data + epub->length;
    size_t entries = 0, documents = 0;
    while (p + 30 <= end && le32(p) == UINT32_C(0x04034b50))
    {
        const size_t name_length = le16(p + 26), extra = le16(p + 28);
        const size_t size = le32(p + 18);
        CHECK(le16(p + 8) == 0 && le32(p + 22) == size); /* Stored. */
        CHECK(p + 30 + name_length + extra + size <= end);
        const unsigned char *entry = p + 30;
        const unsigned char *data = entry + name_length + extra;
        if (!entries)
        {
            CHECK(name_length == 8 && !memcmp(entry, "mimetype", 8) && !extra && size == 20 &&
                  !memcmp(data, "application/epub+zip", 20));
        }
        if (name_length > 6 && !memcmp(entry + name_length - 6, ".xhtml", 6))
        {
            if (!well_formed(data, size, NULL, NULL))
            {
                fprintf(stderr, "%s: %.*s is not well-formed\n", name, (int)name_length, entry);
                return false;
            }
            ++documents;
        }
        ++entries;
        p = data + size;
    }
    CHECK(entries >= 5 && documents == 2 && p + 4 <= end && le32(p) == UINT32_C(0x02014b50));
    return true;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static unsigned be16(const unsigned char *p)
{
    return (unsigned)p[0] << 8 | p[1];
}

/* Whether some Windows Unicode record `id` of font's name table, read as ASCII, holds `text`
 * (all of it when `whole`). */
static bool font_name(const bytes *font, unsigned id, const char *text, bool whole)
{
    const unsigned char *f = font->data;
    CHECK(font->length >= 12);
    const size_t tables = be16(f + 4);
    CHECK(12 + 16 * tables <= font->length);
    for (size_t t = 0; t < tables; ++t)
    {
        const unsigned char *r = f + 12 + 16 * t;
        const size_t at = be32(r + 8), length = be32(r + 12);
        if (memcmp(r, "name", 4))
        {
            continue;
        }
        CHECK(at <= font->length && length <= font->length - at && length >= 6);
        const unsigned char *n = f + at;
        const size_t count = be16(n + 2), strings = be16(n + 4);
        CHECK(6 + 12 * count <= length && strings <= length);
        for (size_t i = 0; i < count; ++i)
        {
            const unsigned char *x = n + 6 + 12 * i;
            const size_t size = be16(x + 8), from = be16(x + 10);
            if (be16(x) != 3 || be16(x + 6) != id || size % 2 || from + size > length - strings ||
                size / 2 >= 256)
            {
                continue;
            }
            char ascii[256];
            for (size_t k = 0; k < size / 2; ++k)
            {
                const unsigned char *u = n + strings + from + 2 * k;
                ascii[k] = u[0] || u[1] > 0x7e ? '?' : (char)u[1];
            }
            ascii[size / 2] = '\0';
            if (whole ? !strcmp(ascii, text) : strstr(ascii, text) != NULL)
            {
                return true;
            }
        }
    }
    return false;
}

/* Each @font-face of the style sheet `css` in folder `dir`: its file there, named in its own name
 * table by the family the rule declares, with the licence kept; the number of them in *faces. */
static bool faces_named(const bytes *css, const char *dir, size_t *faces)
{
    const char *at = (const char *)css->data;
    *faces = 0;
    while ((at = strstr(at, "@font-face {\n  font-family: \"")) != NULL)
    {
        at += strlen("@font-face {\n  font-family: \"");
        const char *end = strchr(at, '"');
        const char *src = strstr(at, "src: url(\"");
        CHECK(end && src && end - at < 64);
        char family[64], path[2048];
        memcpy(family, at, (size_t)(end - at));
        family[end - at] = '\0';
        src += strlen("src: url(\"");
        const char *close = strchr(src, '"');
        CHECK(close && !strncmp(src, "fonts/", 6) && close - src < 200);
        snprintf(path, sizeof(path), "%s/%.*s", dir, (int)(close - src), src);
        bytes font = {0};
        CHECK(read_file(path, &font));
        const bool named =
            font_name(&font, 1, family, true) && font_name(&font, 13, "Open Font License", false);
        bytes_free(&font);
        if (!named)
        {
            fprintf(stderr, "%s does not name itself %s with its licence\n", path, family);
            return false;
        }
        ++*faces;
    }
    return true;
}

static bool example_evidence(const char *name)
{
    char path[2048];
    CHECK(compile(name, "pdf", ".pdf") == 0);
    CHECK(compile(name, "html", "-html") == 0);
    CHECK(compile(name, "epub", ".epub") == 0);
    bytes packed = {0}, html = {0}, epub = {0}, again = {0};
    litryn_vector pdf;
    snprintf(path, sizeof(path), "%s/%s.pdf", work, name);
    CHECK(read_file(path, &packed));
    const bool expanded = pdf_streams_expand(packed.data, packed.length, &pdf);
    bytes_free(&packed);
    CHECK(expanded);
    roles *want = calloc(1, sizeof(roles)), *got = calloc(1, sizeof(roles));
    const bytes view = {pdf.data, pdf.length};
    bool ok = want && got && pdf_roles(&view, want);
    litryn_vector_destroy(&pdf);
    snprintf(path, sizeof(path), "%s/%s-html/index.html", work, name);
    ok = ok && read_file(path, &html);
    html_walk walk = {got, 0, false};
    if (ok && !well_formed(html.data, html.length, html_visit, &walk))
    {
        fprintf(stderr, "%s: index.html is not well-formed\n", name);
        ok = false;
    }
    if (ok && (strcmp(want->text, got->text) || want->notes != got->notes ||
               want->labels != got->labels || want->captions != got->captions))
    {
        size_t at = 0;
        while (want->text[at] && want->text[at] == got->text[at])
        {
            ++at;
        }
        fprintf(stderr,
                "%s: the HTML's elements are not the PDF's\n  from byte %zu\n  PDF:  %.200s\n"
                "  HTML: %.200s\n  notes %zu/%zu, labels %zu/%zu, captions in lines %zu/%zu\n",
                name, at, want->text + (at > 20 ? at - 20 : 0), got->text + (at > 20 ? at - 20 : 0),
                want->notes, got->notes, want->labels, got->labels, want->captions, got->captions);
        ok = false;
    }
    ok = ok && links_resolve(html.data, html.length, name) &&
         generated_text(html.data, html.length, name);
    /* Its faces: the bundled faces are under the SIL Open Font License, so the article's are
     * there, each renamed. */
    bytes css = {0};
    size_t faces = 0;
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/%s-html", work, name);
    snprintf(path, sizeof(path), "%s/style.css", dir);
    ok = ok && read_file(path, &css) && faces_named(&css, dir, &faces) &&
         (faces || strcmp(name, "technical-article"));
    bytes_free(&css);
    /* The EPUB: its archive and documents; the same source gives the same bytes. */
    snprintf(path, sizeof(path), "%s/%s.epub", work, name);
    ok = ok && read_file(path, &epub) && epub_entries(&epub, name);
    ok = ok && compile(name, "epub", ".epub") == 0 && read_file(path, &again) &&
         again.length == epub.length && !memcmp(again.data, epub.data, epub.length);
    bytes_free(&again);
    bytes_free(&epub);
    bytes_free(&html);
    size_t count = 0;
    for (size_t i = 0; ok && got->text[i]; ++i)
    {
        count += got->text[i] == ' ';
    }
    if (ok)
    {
        printf("case %s: %zu elements, %zu notes, %zu labels, %zu captions in lines, %zu faces\n",
               name, count + 1, got->notes, got->labels, got->captions, faces);
    }
    free(want);
    free(got);
    return ok;
}

/* A forced line break is a `br` in the HTML and in the EPUB, whichever way the text has it; a
 * listing's lines, which `pre` keeps, end as they are. A link to a text that begins with a figure
 * whose picture is decoration, so read in no element, leads to the first element after it. */
static bool text_written(void)
{
    static const char source[] =
        "\\paginate(text){\n\\heading{On\\newline()two lines}\n\n"
        "One.\\newline()Two.\u2028\\strong{Three.\\newline()Four.}\n\n"
        "\\verbatim{\nfirst\n\nlast\n}\n\n\\link(after){On}\n}\n"
        "\\paginate(after){\n\\figure(numbering: none){\\image(\"mark.png\", "
        "width: 1in, alt: \"\")}\n\nAfter it.\n}\n";
    static const char *const held[] = {
        ">On<br/>two lines</h1>", ">One.<br/>Two.<br/><strong>Three.<br/>Four.</strong></p>",
        "<code>first\n\nlast</code>", "<a href=\"#after\">On</a>", "<p id=\"after\">After it.</p>"};
    char path[2048];
    snprintf(path, sizeof(path), "%s/text-written.litryn", work);
    FILE *f = fopen(path, "wb");
    CHECK(f);
    const bool written = fwrite(source, 1, strlen(source), f) == strlen(source);
    CHECK(fclose(f) == 0 && written);
    bytes picture = {0};
    snprintf(path, sizeof(path), "%s/examples/resources/fade.png", root);
    CHECK(read_file(path, &picture));
    snprintf(path, sizeof(path), "%s/mark.png", work);
    f = fopen(path, "wb");
    const bool copied = f && fwrite(picture.data, 1, picture.length, f) == picture.length;
    bytes_free(&picture);
    CHECK(f && fclose(f) == 0 && copied);
    static const char *const outputs[][3] = {{"html", "-html", "-html/index.html"},
                                             {"epub", ".epub", ".epub"}}; /* Its files stored. */
    for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); ++i)
    {
        CHECK(compile_of(work, "text-written", outputs[i][0], outputs[i][1]) == 0);
        bytes out = {0};
        snprintf(path, sizeof(path), "%s/text-written%s", work, outputs[i][2]);
        CHECK(read_file(path, &out));
        bool all = true;
        for (size_t k = 0; k < sizeof(held) / sizeof(held[0]); ++k)
        {
            if (!pdf_streams_find(out.data, out.data + out.length, held[k]))
            {
                fprintf(stderr, "text written: the %s does not hold %s\n", outputs[i][0], held[k]);
                all = false;
            }
        }
        bytes_free(&out);
        CHECK(all);
    }
    printf("case text written\n");
    return true;
}

/* The writer's well-formedness and roles hold for themselves: a negative control that the reader
 * refuses what is not XML, so its passing means something. */
static bool reader_controls(void)
{
    static const char *const bad[] = {
        "<a><b></a></b>",       "<a>&nbsp;</a>", "<a x=\"<\"/>",    "<a/><b/>",
        "<a x=\"1\" x=\"2\"/>", "<a>\x01</a>",   "<a>\xc0\x80</a>", "<a>"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    {
        quiet = true;
        const bool read = well_formed((const unsigned char *)bad[i], strlen(bad[i]), NULL, NULL);
        quiet = false;
        CHECK(!read);
    }
    static const char good[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n"
                               "<a x=\"&amp;&#xD;&#10;\"><b/>t&lt;</a>\n";
    CHECK(well_formed((const unsigned char *)good, strlen(good), NULL, NULL));
    /* A link to no element, and generated text missing, are refused. */
    static const char elsewhere[] = "<p id=\"a\"><a href=\"#b\">x</a></p>";
    static const char nowhere[] = "<p id=\"a\"><a href=\"#\">y</a></p>";
    static const char linked[] = "<p id=\"b\"><a href=\"#b\">x</a></p>";
    quiet = true;
    const bool refused =
        !links_resolve((const unsigned char *)elsewhere, strlen(elsewhere), "control") &&
        !links_resolve((const unsigned char *)nowhere, strlen(nowhere), "control") &&
        !generated_text((const unsigned char *)linked, strlen(linked), "maths");
    quiet = false;
    CHECK(refused && links_resolve((const unsigned char *)linked, strlen(linked), "control"));
    /* The name reader tells a bundled face's own family from the one an embedded face takes. */
    char path[2048];
    snprintf(path, sizeof(path), "%s/dependencies/fonts/tinos/Tinos-Regular.ttf", root);
    bytes font = {0};
    CHECK(read_file(path, &font));
    const bool names =
        font_name(&font, 1, "Tinos", true) && !font_name(&font, 1, "Litryn Face 1", true) &&
        !font_name(&font, 1, "Tino", true) && font_name(&font, 13, "Open Font License", false);
    bytes_free(&font);
    CHECK(names);
    printf("case reader controls\n");
    return true;
}

/* EPUBCheck on each example's EPUB, when java and the jar are there. */
static int epubcheck(const char *jar)
{
    char command[4096];
    snprintf(command, sizeof(command), "java -version >/dev/null 2>&1 && test -f '%s'", jar);
    if (litryn_platform_shell(command))
    {
        printf("skipped: no java or no EPUBCheck at %s\n", jar);
        return 77;
    }
    int failed = 0;
    for (size_t i = 0; i < sizeof(examples) / sizeof(examples[0]); ++i)
    {
        if (compile(examples[i], "epub", ".epub"))
        {
            fprintf(stderr, "%s: no EPUB\n", examples[i]);
            failed = 1;
            continue;
        }
        snprintf(command, sizeof(command), "java -jar '%s' '%s/%s.epub' >'%s/%s.epubcheck' 2>&1",
                 jar, work, examples[i], work, examples[i]);
        if (litryn_platform_shell(command))
        {
            fprintf(stderr, "%s: EPUBCheck refuses it (%s/%s.epubcheck)\n", examples[i], work,
                    examples[i]);
            failed = 1;
            continue;
        }
        printf("case epubcheck %s\n", examples[i]);
    }
    return failed;
}

int main(int argc, char **argv)
{
    if (argc != 4 && !(argc == 6 && !strcmp(argv[4], "--epubcheck")))
    {
        fprintf(stderr, "usage: %s LITRYN ROOT WORK [--epubcheck JAR]\n", argv[0]);
        return 2;
    }
    litryn = argv[1];
    root = argv[2];
    work = argv[3];
    char command[2200];
    snprintf(command, sizeof(command), "mkdir -p '%s'", work);
    if (litryn_platform_shell(command))
    {
        fprintf(stderr, "cannot make %s\n", work);
        return 1;
    }
    if (argc == 6)
    {
        return epubcheck(argv[5]);
    }
    bool ok = reader_controls();
    ok = text_written() && ok;
    for (size_t i = 0; i < sizeof(examples) / sizeof(examples[0]); ++i)
    {
        ok = example_evidence(examples[i]) && ok;
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
