/* A built scene's stories as reflowable XHTML, its style sheet and pictures (OUTPUT "HTML and
 * EPUB"): the elements are the tagged PDF's (native_scene_structure.c), the text each paragraph's
 * logical text in the itemization its semantic lists were read from. No paint or glyph order is
 * read for text; the paint records only say which picture a figure shows. */
#include "native_scene_html.h"
#include "epub_package.h"
#include "native_scene_fonts.h"
#include "native_scene_structure.h"
#include "resource_digest.h"
#include "xhtml.h"
#include "zip_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A tag as the HTML reads it. */
typedef struct tag_info
{
    size_t story, paragraph;              /* The paragraph it holds, SIZE_MAX for none. */
    size_t first_child, next, last_child; /* Its block children, in array order. */
    const char *id;                       /* A destination named here, NULL for none. */
    size_t image;                         /* One more than its picture's file, zero for none. */
    unsigned graphics;                    /* Paint records showing it as a figure. */
    bool picture_file;                    /* Each of them an image file a browser shows. */
    bool in_text;                         /* Read among its paragraph's text, not as a block. */
    size_t heading; /* A heading's place among the headings from one, which its generated id
                       names; zero for none. */
    bool listed;    /* A figure or table a contents may list: it has an id, made if not its own. */
    size_t note;    /* A footnote's place among the marks read, from one; zero until its is. */
    size_t endnote; /* An endnote's item: one more than its \\endnote's node; zero for others. */
} tag_info;

/* A paragraph style or an element kind and the first paragraph it was read from: one CSS rule. */
typedef struct style_rule
{
    const char *name; /* The style's name, or NULL for an element kind's rule. */
    size_t class_at;  /* Its class's name in the classes, NUL-ended. */
    const char *selector;
    const litryn_typography_context *context;
    size_t story;
    litryn_text_paragraph paragraph;
} style_rule;

/* A story's text as its evaluated view holds it: the itemization (its paragraphs, mappings and
 * objects) and the typography contexts its records name. */
typedef struct story_text
{
    litryn_text_itemization_view items;
    const litryn_typography_store *contexts;
    size_t context_count;
} story_text;

/* What waits to be written at the start of the next paragraph: a list item's label or a note's
 * way back to its mark. */
typedef struct prefix
{
    unsigned kind; /* 0 none, 1 a label (a paragraph), 2 a note's back-link. */
    size_t owner;  /* The item or note it belongs to. */
    size_t story, start, length;
    size_t number;
    /* A label's endnote: one more than its \\endnote's node, whose mark the label links back to;
     * zero for none. */
    size_t endnote;
} prefix;

typedef struct pending_note
{
    size_t tag, number, story, start, length;
} pending_note;

/* An endnote's item, by its `endnote` (tag_info). */
typedef struct endnote_item
{
    size_t endnote, tag;
} endnote_item;

static int by_endnote(const void *x, const void *y)
{
    const size_t a = ((const endnote_item *)x)->endnote;
    const size_t b = ((const endnote_item *)y)->endnote;
    return (a > b) - (a < b);
}

typedef struct named_tag
{
    uintptr_t name;
    size_t tag;
} named_tag;

static int by_name(const void *x, const void *y)
{
    const uintptr_t a = ((const named_tag *)x)->name;
    const uintptr_t b = ((const named_tag *)y)->name;
    return (a > b) - (a < b);
}

typedef struct build
{
    litryn_allocator a;
    const litryn_native_scene *s;
    const litryn_authored_result *authored;
    const litryn_semantic_index *semantics;
    litryn_native_scene_structure tree;
    litryn_native_semantic_lists *lists;
    size_t list_count;
    story_text *texts;
    tag_info *info;
    size_t tag_count;
    size_t info_bytes;
    /* Per destination its name and the tag of its line (SIZE_MAX for none), by the name's
     * address; per link the tag it goes to, SIZE_MAX for none or an address. */
    named_tag *named;
    size_t *link_tags;
    size_t root_first, root_last; /* The top-level elements, linked as children are. */
    litryn_xhtml_writer w;
    litryn_native_html *out;
    litryn_vector notes;    /* pending_note */
    litryn_vector endnotes; /* endnote_item, by endnote. */
    litryn_vector styles;   /* style_rule */
    litryn_vector classes;  /* Their class names, each NUL-ended. */
    litryn_vector
        shown; /* Text read last, where it shows other bytes than it holds (shown_text). */
    litryn_vector label;       /* An entry's, read last (entry_line), */
    litryn_semantic_near near; /* and where. */
    prefix pending;
    bool listing; /* While a listing's lines are written. */
    size_t note_count, contents_next, current_endnote, limit;
    /* Per semantic index entry the tag written for it, SIZE_MAX for none (entry_elements). */
    size_t *entry_tags;
    size_t entry_count;
    /* The families the styles name (litryn_native_family, each once, in the rules' order), and
     * the faces embedded for them (litryn_native_web_face) with each one's file (size_t). */
    litryn_vector families, faces, face_files;
} build;

#define B_TRY(x) \
    do \
    { \
        const litryn_result tried_ = (x); \
        if (tried_ != LITRYN_OK) \
            return tried_; \
    } while (0)

static const char *const hex_digits = "0123456789abcdef";

static const litryn_text_svg_tag *tag_at(const build *b, size_t t)
{
    return &b->tree.structure.tags[t];
}

static litryn_text_svg_role role_of(const build *b, size_t t)
{
    return t < b->tag_count ? tag_at(b, t)->role : LITRYN_TEXT_SVG_ROLE_COUNT;
}

static size_t parent_of(const build *b, size_t t)
{
    return t < b->tag_count ? tag_at(b, t)->parent : SIZE_MAX;
}

static const litryn_text_itemization_view *items_of(const build *b, size_t story)
{
    return &b->texts[story].items;
}

/* Context `index` of a story's text, or NULL. */
static const litryn_typography_context *context_of(const build *b, size_t story, size_t index)
{
    litryn_typography_cursor at = {0};
    return litryn_typography_context_in(b->texts[story].contexts, &at, index);
}

/* Bytes the output holds, within its limit. */
static litryn_result hold_bytes(build *b, size_t bytes)
{
    if (bytes > b->limit - b->out->bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    b->out->bytes += bytes;
    return LITRYN_OK;
}

/* An id for a destination's name: the name itself, which a link elsewhere may write, where it
 * starts with a letter (an XML name), else the name after `id-`. Generated ids start with `_`,
 * which no name does. */
static litryn_result put_id(litryn_vector *out, const char *name)
{
    const char c = name[0];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
    {
        B_TRY(litryn_vector_append(out, "id-", 3));
    }
    return litryn_vector_append(out, name, strlen(name));
}

/* A generated id or reference, `lead` and a decimal number, in `buffer`. */
static const char *numbered(char buffer[32], const char *lead, size_t number)
{
    char digits[24];
    size_t n = 0;
    do
    {
        digits[n++] = (char)('0' + number % 10);
        number /= 10;
    } while (number && n < sizeof(digits));
    size_t at = strlen(lead);
    memcpy(buffer, lead, at);
    while (n)
    {
        buffer[at++] = digits[--n];
    }
    buffer[at] = '\0';
    return buffer;
}

/* -- The structure as blocks ------------------------------------------------------------------ */

static bool inline_role(litryn_text_svg_role role)
{
    return role == LITRYN_TEXT_SVG_ROLE_LINK || role == LITRYN_TEXT_SVG_ROLE_FORMULA ||
           role == LITRYN_TEXT_SVG_ROLE_SPAN;
}

static size_t first_paragraph(const build *b, size_t t);
static size_t note_of(const build *b, size_t story, size_t context);

/* Each tag's paragraph, block children, id and picture. */
static litryn_result read_tags(build *b)
{
    const litryn_text_svg_structure *q = &b->tree.structure;
    for (size_t t = 0; t < b->tag_count; ++t)
    {
        b->info[t] = (tag_info){.story = SIZE_MAX,
                                .paragraph = SIZE_MAX,
                                .first_child = SIZE_MAX,
                                .next = SIZE_MAX,
                                .last_child = SIZE_MAX,
                                .picture_file = true};
    }
    /* Inline elements: links, formulas, spans and notes among their paragraph's text, and a span's
     * element (a note's mark, a picture in a line). */
    for (size_t k = 0; k < q->span_count; ++k)
    {
        const size_t tag = q->spans[k].tag;
        if (tag < b->tag_count)
        {
            b->info[tag].in_text = true;
            /* A note whose mark is read: read there, its body written after its block. */
            const size_t parent = q->tags[tag].parent;
            if (parent < b->tag_count && q->tags[parent].role == LITRYN_TEXT_SVG_ROLE_NOTE)
            {
                b->info[parent].in_text = true;
            }
        }
    }
    b->root_first = b->root_last = SIZE_MAX;
    const size_t stories_end = b->tag_count - q->page_pictures;
    for (size_t t = 0; t < stories_end; ++t)
    {
        const size_t parent = q->tags[t].parent;
        b->info[t].in_text = b->info[t].in_text || inline_role(q->tags[t].role) ||
                             (parent < b->tag_count && b->info[parent].in_text &&
                              q->tags[parent].role != LITRYN_TEXT_SVG_ROLE_NOTE);
        if (b->info[t].in_text)
        {
            continue;
        }
        size_t *first = parent < b->tag_count ? &b->info[parent].first_child : &b->root_first;
        size_t *last = parent < b->tag_count ? &b->info[parent].last_child : &b->root_last;
        if (*last == SIZE_MAX)
        {
            *first = t;
        }
        else
        {
            b->info[*last].next = t;
        }
        *last = t;
    }
    size_t headings = 0;
    for (size_t t = 0; t < stories_end; ++t)
    {
        b->info[t].heading =
            q->tags[t].role == LITRYN_TEXT_SVG_ROLE_H && !b->info[t].in_text ? ++headings : 0;
    }
    /* A Note's children are its body, read where the note is written out; the Note itself is
     * read at its mark. A note with no mark read (no Lbl span) stands where it is set. */
    for (size_t story = 0; story < b->list_count; ++story)
    {
        if (story >= b->s->single_story_count)
        {
            continue;
        }
        const litryn_vector *local = &b->lists[story].paragraph_tags;
        const size_t base = b->tree.tag_base[story];
        for (size_t i = 0; i < local->length; ++i)
        {
            const size_t tag = ((const size_t *)local->data)[i];
            if (tag == SIZE_MAX || tag + base >= b->tag_count ||
                b->info[tag + base].paragraph != SIZE_MAX)
            {
                continue;
            }
            b->info[tag + base].story = story;
            b->info[tag + base].paragraph = i;
        }
    }
    /* The endnotes, each an item where \\endnotes sets it. */
    for (size_t t = 0; t < stories_end; ++t)
    {
        const size_t p =
            q->tags[t].role == LITRYN_TEXT_SVG_ROLE_LI ? first_paragraph(b, t) : SIZE_MAX;
        if (p == SIZE_MAX)
        {
            continue;
        }
        const size_t story = b->info[p].story;
        const endnote_item item = {
            note_of(b, story,
                    litryn_text_paragraph_get(items_of(b, story), b->info[p].paragraph).context),
            t};
        b->info[t].endnote = item.endnote;
        B_TRY(item.endnote ? litryn_vector_append(&b->endnotes, &item, 1) : LITRYN_OK);
    }
    if (b->endnotes.length)
    {
        qsort(b->endnotes.data, b->endnotes.length, sizeof(endnote_item), by_endnote);
    }
    /* Each destination's element: the nearest of its role that its line stands in; for one that
     * names no element the tag of the line, as the PDF's goes there, or the element written for it
     * (a label's item, a listing's first line, the block holding an element read in a line). A
     * line in no element (a footnote's number, a picture that is decoration) stands before the
     * text it goes with. The first destination there names its id. */
    size_t at_run = 0;
    for (size_t d = 0; d < q->destination_count; ++d)
    {
        size_t line = q->destinations[d].line;
        const litryn_native_scene_run *run =
            line < b->s->line_count && q->line_tags
                ? litryn_native_scene_run_at(b->s->runs.data, b->s->runs.length, line, &at_run)
                : NULL;
        const size_t end = run ? run->first_line + run->count : 0;
        while (line < end && q->line_tags[line] == SIZE_MAX)
        {
            ++line;
        }
        size_t tag = line < end ? q->line_tags[line] : SIZE_MAX;
        size_t named = tag;
        while (named < b->tag_count && q->tags[named].role != q->destinations[d].role)
        {
            named = q->tags[named].parent;
        }
        for (size_t depth = 0; named >= b->tag_count && tag < b->tag_count && depth < b->tag_count;
             ++depth)
        {
            const litryn_text_svg_role role = q->tags[tag].role;
            const size_t parent = q->tags[tag].parent;
            if (b->info[tag].in_text || role == LITRYN_TEXT_SVG_ROLE_LBL ||
                role == LITRYN_TEXT_SVG_ROLE_LBODY)
            {
                tag = parent;
            }
            else if (role == LITRYN_TEXT_SVG_ROLE_CODE && tag &&
                     q->tags[tag - 1].role == LITRYN_TEXT_SVG_ROLE_CODE &&
                     q->tags[tag - 1].parent == parent)
            {
                tag = tag - 1;
            }
            else
            {
                break;
            }
        }
        tag = named < b->tag_count ? named : tag;
        b->named[d] =
            (named_tag){(uintptr_t)q->destinations[d].name, tag < b->tag_count ? tag : SIZE_MAX};
        if (tag < b->tag_count && !b->info[tag].id)
        {
            b->info[tag].id = q->destinations[d].name;
        }
    }
    /* Each link's element, its destination found by halving: a link names its destination by
     * the destination's own name. */
    if (q->destination_count)
    {
        qsort(b->named, q->destination_count, sizeof(*b->named), by_name);
    }
    for (size_t k = 0; k < q->link_count; ++k)
    {
        const named_tag key = {(uintptr_t)q->links[k].destination, 0};
        const named_tag *found =
            key.name && q->destination_count
                ? bsearch(&key, b->named, q->destination_count, sizeof(*b->named), by_name)
                : NULL;
        b->link_tags[k] = found ? found->tag : SIZE_MAX;
    }
    return LITRYN_OK;
}

/* The Figure a paint record shows, SIZE_MAX for none: its line's element, or the span its object
 * in a line starts. */
static size_t figure_of(const build *b, const litryn_text_svg_graphic *g)
{
    const litryn_text_svg_structure *q = &b->tree.structure;
    if (!g->figure || g->op != LITRYN_TEXT_SVG_PAINT || g->figure_line >= b->s->line_count ||
        !q->line_tags)
    {
        return SIZE_MAX;
    }
    size_t tag = q->line_tags[g->figure_line];
    if (g->in_text)
    {
        size_t at = 0;
        const size_t story =
            litryn_native_scene_run_at(b->s->runs.data, b->s->runs.length, g->figure_line, &at)
                ->owner.story;
        for (size_t k = 0; k < q->span_count; ++k)
        {
            if (q->spans[k].display == story && q->spans[k].logical_start == g->in_text_logical &&
                q->spans[k].tag < b->tag_count)
            {
                tag = q->spans[k].tag;
                break;
            }
        }
    }
    return tag < b->tag_count && role_of(b, tag) == LITRYN_TEXT_SVG_ROLE_FIGURE ? tag : SIZE_MAX;
}

/* A picture's file: its bytes once, named by their SHA-256. */
/* A file of the output, `folder` (with its slash) then its bytes' SHA-256 then `extension`: one
 * file for equal bytes. */
static litryn_result add_file(build *b, const char *folder, const unsigned char *bytes,
                              size_t length, const char *extension, const char *media_type,
                              size_t *index)
{
    unsigned char digest[32];
    B_TRY(litryn_resource_digest(bytes, length, digest));
    litryn_native_html_file file = {.media_type = media_type};
    const size_t lead = strlen(folder);
    memcpy(file.path, folder, lead);
    for (size_t i = 0; i < 32; ++i)
    {
        file.path[lead + 2 * i] = hex_digits[digest[i] >> 4];
        file.path[lead + 1 + 2 * i] = hex_digits[digest[i] & 15u];
    }
    memcpy(file.path + lead + 64, extension, strlen(extension) + 1);
    litryn_native_html_file *files = b->out->files.data;
    for (size_t i = 0; i < b->out->files.length; ++i)
    {
        if (!strcmp(files[i].path, file.path))
        {
            *index = i;
            return LITRYN_OK;
        }
    }
    B_TRY(hold_bytes(b, length));
    B_TRY(litryn_vector_init(&file.bytes, b->a, 1, 1));
    litryn_result r = litryn_vector_reserve_exact(&file.bytes, length ? length : 1);
    r = r == LITRYN_OK ? litryn_vector_append(&file.bytes, bytes, length) : r;
    r = r == LITRYN_OK ? litryn_vector_push(&b->out->files, &file, sizeof(file)) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&file.bytes);
        return r;
    }
    *index = b->out->files.length - 1;
    return LITRYN_OK;
}

/* Each Figure's picture: the image file its one paint record shows. A figure painted otherwise
 * (a drawing, several records, a PDF page, a placed SVG) has none and reads as its text. */
static litryn_result read_pictures(build *b)
{
    const litryn_text_svg_graphic *graphics = b->s->graphics.data;
    for (size_t g = 0; g < b->s->graphics.length; ++g)
    {
        const size_t tag = figure_of(b, &graphics[g]);
        if (tag == SIZE_MAX)
        {
            continue;
        }
        const litryn_text_svg_image *image = &graphics[g].image;
        const bool file =
            image->encoded && !image->pdf_page &&
            (image->format == LITRYN_TEXT_SVG_PNG || image->format == LITRYN_TEXT_SVG_JPEG ||
             (image->format == LITRYN_TEXT_SVG_TIFF && image->preview));
        b->info[tag].graphics += b->info[tag].graphics < UINT32_MAX;
        b->info[tag].picture_file = b->info[tag].picture_file && file;
    }
    for (size_t g = 0; g < b->s->graphics.length; ++g)
    {
        const size_t tag = figure_of(b, &graphics[g]);
        if (tag == SIZE_MAX || b->info[tag].graphics != 1 || !b->info[tag].picture_file ||
            b->info[tag].image)
        {
            continue;
        }
        const litryn_text_svg_image *image = &graphics[g].image;
        size_t index = 0;
        if (image->format == LITRYN_TEXT_SVG_TIFF)
        {
            B_TRY(add_file(b, "images/", image->preview, image->preview_bytes, ".png", "image/png",
                           &index));
        }
        else
        {
            const bool jpeg = image->format == LITRYN_TEXT_SVG_JPEG;
            B_TRY(add_file(b, "images/", image->encoded, image->bytes, jpeg ? ".jpg" : ".png",
                           jpeg ? "image/jpeg" : "image/png", &index));
        }
        b->info[tag].image = index + 1;
    }
    for (size_t t = 0; t < b->tag_count; ++t)
    {
        b->out->pictures_as_text += role_of(b, t) == LITRYN_TEXT_SVG_ROLE_FIGURE &&
                                    !b->info[t].image &&
                                    t < b->tag_count - b->tree.structure.page_pictures;
    }
    return LITRYN_OK;
}

/* -- Styles ----------------------------------------------------------------------------------- */

static bool letter(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* A style's class: its name where that is a letter then letters, digits and hyphens; an unnamed
 * style's (`#` and digits) `_` and its digits; otherwise `x_` then the name, each other byte (an
 * underscore too) `_` and two hexadecimal digits. Two names never share a class. */
static litryn_result put_class(litryn_vector *out, const char *name)
{
    bool unnamed = name[0] == '#' && name[1];
    for (const char *c = name + 1; unnamed && *c; ++c)
    {
        unnamed = *c >= '0' && *c <= '9';
    }
    if (unnamed)
    {
        B_TRY(litryn_vector_append(out, "_", 1));
        return litryn_vector_append(out, name + 1, strlen(name));
    }
    bool plain = letter((unsigned char)name[0]);
    for (const char *c = name; plain && *c; ++c)
    {
        plain = letter((unsigned char)*c) || (*c >= '0' && *c <= '9') || *c == '-';
    }
    if (plain)
    {
        return litryn_vector_append(out, name, strlen(name) + 1);
    }
    B_TRY(litryn_vector_append(out, "x_", 2));
    for (const unsigned char *c = (const unsigned char *)name; *c; ++c)
    {
        if (letter(*c) || (*c >= '0' && *c <= '9') || *c == '-')
        {
            B_TRY(litryn_vector_append(out, c, 1));
            continue;
        }
        const char escaped[3] = {'_', hex_digits[*c >> 4], hex_digits[*c & 15u]};
        B_TRY(litryn_vector_append(out, escaped, 3));
    }
    return litryn_vector_append(out, "", 1);
}

/* The rule a paragraph's element takes its look from: its named style's class, or its element
 * kind's. Its class attribute's value, NULL for none, valid until the next rule is made. */
static litryn_result style_for(build *b, size_t story, litryn_text_paragraph q,
                               const char *selector, const char **class_name)
{
    *class_name = NULL;
    const litryn_typography_context *c = context_of(b, story, q.context);
    if (!c)
    {
        return LITRYN_OK;
    }
    const char *name = c->paragraph_style && *c->paragraph_style ? c->paragraph_style : NULL;
    const style_rule *rules = b->styles.data;
    for (size_t i = 0; i < b->styles.length; ++i)
    {
        if (name ? rules[i].name && !strcmp(rules[i].name, name)
                 : !rules[i].name && !strcmp(rules[i].selector, selector))
        {
            *class_name = name ? (const char *)b->classes.data + rules[i].class_at : NULL;
            return LITRYN_OK;
        }
    }
    const style_rule rule = {name, b->classes.length, selector, c, story, q};
    const size_t was = b->classes.length;
    litryn_result r = name ? put_class(&b->classes, name) : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_vector_push(&b->styles, &rule, sizeof(rule)) : r;
    if (r != LITRYN_OK)
    {
        b->classes.length = was;
        return r;
    }
    *class_name = name ? (const char *)b->classes.data + rule.class_at : NULL;
    return LITRYN_OK;
}

static litryn_result put(litryn_vector *out, const char *text)
{
    return litryn_vector_append(out, text, strlen(text));
}

/* A nonnegative decimal of `value` (a rational times `scale`) to three places, no trailing
 * zeros. */
static litryn_result put_decimal(litryn_vector *out, litryn_quantity_rational value, unsigned scale)
{
    if (!value.denominator)
    {
        return put(out, "0");
    }
    /* Thousandths, rounded half up, computed without overflowing 64 bits for every value a
     * length takes (numerators and denominators below 2^40 in practice; larger ones lose only
     * precision through the division first). */
    const uint64_t whole = value.numerator / value.denominator;
    const uint64_t rest = value.numerator % value.denominator;
    const uint64_t fraction =
        rest > UINT64_MAX / (1000u * (uint64_t)scale)
            ? rest / (value.denominator / (1000u * (uint64_t)scale) + 1)
            : (rest * 1000u * scale + value.denominator / 2) / value.denominator;
    uint64_t thousandths = whole * 1000u * scale + fraction;
    char text[32];
    size_t n = 0;
    const bool negative = value.negative && thousandths;
    do
    {
        text[n++] = (char)('0' + thousandths % 10);
        thousandths /= 10;
    } while (thousandths && n < 24);
    while (n < 4)
    {
        text[n++] = '0';
    }
    char outtext[40];
    size_t at = 0;
    if (negative)
    {
        outtext[at++] = '-';
    }
    for (size_t i = n; i-- > 3;)
    {
        outtext[at++] = text[i];
    }
    size_t last = 3;
    while (last && text[3 - last] == '0')
    {
        --last;
    }
    if (last)
    {
        outtext[at++] = '.';
        for (size_t i = 3; i-- > 3 - last;)
        {
            outtext[at++] = text[i];
        }
    }
    return litryn_vector_append(out, outtext, at);
}

/* A length in CSS: points and ems, `calc()` when it has both. */
static litryn_result put_length(litryn_vector *out, litryn_quantity_length length)
{
    const bool absolute = length.absolute.numerator != 0;
    const bool em = length.em.numerator != 0;
    if (absolute && em)
    {
        B_TRY(put(out, "calc("));
    }
    if (absolute || !em)
    {
        B_TRY(put_decimal(out, length.absolute, 72));
        B_TRY(put(out, "pt"));
    }
    if (absolute && em)
    {
        B_TRY(put(out, length.em.negative ? " - " : " + "));
        length.em.negative = false;
    }
    if (em)
    {
        B_TRY(put_decimal(out, length.em, 1));
        B_TRY(put(out, "em"));
    }
    return absolute && em ? put(out, ")") : LITRYN_OK;
}

static litryn_result property(litryn_vector *out, const char *name)
{
    B_TRY(put(out, "\n  "));
    B_TRY(put(out, name));
    return put(out, ": ");
}

/* The family of the styles' families that is `name`, SIZE_MAX for none. */
static size_t family_index(const build *b, const unsigned char *name, size_t length)
{
    const litryn_native_family *f = b->families.data;
    for (size_t k = 0; k < b->families.length; ++k)
    {
        if (f[k].length == length && !memcmp(f[k].name, name, length))
        {
            return k;
        }
    }
    return SIZE_MAX;
}

/* Whether a face is embedded for family k. */
static bool embedded(const build *b, size_t k)
{
    const litryn_native_web_face *faces = b->faces.data;
    for (size_t i = 0; i < b->faces.length; ++i)
    {
        if (faces[i].family == k)
        {
            return true;
        }
    }
    return false;
}

/* A font-family list as CSS: each family quoted, after the embedded faces' name where some are
 * embedded for it, then the generic family its first name suggests. */
static litryn_result put_families(const build *b, litryn_vector *out, const unsigned char *bytes,
                                  size_t length)
{
    size_t from = 0;
    bool mono = false;
    bool sans = false;
    for (size_t i = 0; i <= length; ++i)
    {
        if (i < length && bytes[i] != 0x1fu)
        {
            continue;
        }
        const size_t family = i > from ? family_index(b, bytes + from, i - from) : SIZE_MAX;
        if (family != SIZE_MAX && embedded(b, family))
        {
            char name[48];
            snprintf(name, sizeof(name), "\"Litryn Face %zu\", ", family + 1);
            B_TRY(put(out, name));
        }
        if (i > from)
        {
            B_TRY(put(out, "\""));
            for (size_t k = from; k < i; ++k)
            {
                if (bytes[k] == '"' || bytes[k] == '\\' || bytes[k] < 0x20)
                {
                    B_TRY(put(out, "\\"));
                }
                B_TRY(litryn_vector_append(out, bytes + k, 1));
            }
            B_TRY(put(out, "\", "));
            if (!from)
            {
                for (size_t k = from; k + 4 <= i; ++k)
                {
                    mono = mono || !memcmp(bytes + k, "Mono", 4) || !memcmp(bytes + k, "Code", 4);
                    sans = sans || !memcmp(bytes + k, "Sans", 4) ||
                           (k + 5 <= i && !memcmp(bytes + k, "Arimo", 5)) ||
                           (k + 5 <= i && !memcmp(bytes + k, "Inter", 5));
                }
            }
        }
        from = i + 1;
    }
    return put(out, mono ? "monospace" : sans ? "sans-serif" : "serif");
}

static litryn_result rule_css(const build *b, const style_rule *rule, litryn_vector *out)
{
    if (rule->name)
    {
        B_TRY(put(out, "."));
        B_TRY(put(out, (const char *)b->classes.data + rule->class_at));
    }
    else
    {
        B_TRY(put(out, rule->selector));
    }
    B_TRY(put(out, " {"));
    const litryn_typography_values *v = rule->context->values;
    if (v)
    {
        const unsigned char *families =
            litryn_typography_text_in(b->texts[rule->story].contexts, v->font_family);
        if (v->font_family.length && families)
        {
            B_TRY(property(out, "font-family"));
            B_TRY(put_families(b, out, families, v->font_family.length));
            B_TRY(put(out, ";"));
        }
        if (v->font_size.absolute.numerator || v->font_size.em.numerator)
        {
            B_TRY(property(out, "font-size"));
            B_TRY(put_length(out, v->font_size));
            B_TRY(put(out, ";"));
        }
        char weight[32];
        B_TRY(property(out, "font-weight"));
        B_TRY(put(out, numbered(weight, "", litryn_typography_weight_number(v->weight))));
        B_TRY(put(out, ";"));
        B_TRY(property(out, "font-style"));
        B_TRY(put(out, v->style == LITRYN_TYPOGRAPHY_ITALIC ? "italic;" : "normal;"));
        if (v->color)
        {
            char color[8] = {'#'};
            for (size_t i = 0; i < 6; ++i)
            {
                color[1 + i] = hex_digits[(v->color >> (20 - 4 * i)) & 15u];
            }
            color[7] = '\0';
            B_TRY(property(out, "color"));
            B_TRY(put(out, color));
            B_TRY(put(out, ";"));
        }
        if (v->decoration & (LITRYN_TYPOGRAPHY_STRIKE | LITRYN_TYPOGRAPHY_UNDERLINE))
        {
            B_TRY(property(out, "text-decoration-line"));
            B_TRY(put(out, v->decoration & LITRYN_TYPOGRAPHY_UNDERLINE ? "underline" : ""));
            B_TRY(put(out, (v->decoration & LITRYN_TYPOGRAPHY_UNDERLINE) &&
                                   (v->decoration & LITRYN_TYPOGRAPHY_STRIKE)
                               ? " "
                               : ""));
            B_TRY(put(out, v->decoration & LITRYN_TYPOGRAPHY_STRIKE ? "line-through;" : ";"));
        }
    }
    const litryn_text_paragraph *q = &rule->paragraph;
    const litryn_publishing_paragraph *p = q->record->paragraph_defaults;
    if (p)
    {
        static const struct
        {
            const char *name;
            size_t field;
        } spaces[] = {{"margin-top", LITRYN_PUBLISHING_SPACE_BEFORE},
                      {"margin-bottom", LITRYN_PUBLISHING_SPACE_AFTER}};

        for (size_t i = 0; i < 2; ++i)
        {
            B_TRY(property(out, spaces[i].name));
            B_TRY(put_length(out, p->lengths[spaces[i].field]));
            B_TRY(put(out, ";"));
        }
        const litryn_quantity_length leading = p->lengths[LITRYN_PUBLISHING_LEADING];
        if (leading.absolute.numerator || leading.em.numerator)
        {
            B_TRY(property(out, "line-height"));
            if (leading.absolute.numerator)
            {
                B_TRY(put_length(out, leading));
            }
            else
            {
                B_TRY(put_decimal(out, leading.em, 1));
            }
            B_TRY(put(out, ";"));
        }
        if (p->start_indent.absolute.numerator || p->start_indent.em.numerator)
        {
            B_TRY(property(out, "margin-inline-start"));
            B_TRY(put_length(out, p->start_indent));
            B_TRY(put(out, ";"));
        }
        if (p->end_indent.absolute.numerator || p->end_indent.em.numerator)
        {
            B_TRY(property(out, "margin-inline-end"));
            B_TRY(put_length(out, p->end_indent));
            B_TRY(put(out, ";"));
        }
        if (p->first_indent.absolute.numerator || p->first_indent.em.numerator)
        {
            B_TRY(property(out, "text-indent"));
            B_TRY(put_length(out, p->first_indent));
            B_TRY(put(out, ";"));
        }
    }
    const litryn_composition_spec *c = &q->record->paragraph_composition;
    if (c->present)
    {
        B_TRY(property(out, "text-align"));
        const char *align = "start;";
        if (c->justify || c->placement == LITRYN_COMPOSITION_PLACE_JUSTIFIED)
        {
            align = "justify;";
        }
        else if (c->placement == LITRYN_COMPOSITION_PLACE_CENTER)
        {
            align = "center;";
        }
        else if (c->placement == LITRYN_COMPOSITION_PLACE_END)
        {
            align = "end;";
        }
        else if (c->placement == LITRYN_COMPOSITION_PLACE_LEFT)
        {
            align = "left;";
        }
        else if (c->placement == LITRYN_COMPOSITION_PLACE_RIGHT)
        {
            align = "right;";
        }
        B_TRY(put(out, align));
        if (c->placement == LITRYN_COMPOSITION_PLACE_JUSTIFIED)
        {
            B_TRY(property(out, "text-align-last"));
            B_TRY(put(out, "justify;"));
        }
        B_TRY(property(out, "hyphens"));
        B_TRY(put(out, c->hyphenation ? "auto;" : "manual;"));
    }
    return put(out, "\n}\n");
}

/* The style sheet: what every output needs, then a rule per paragraph style and element kind
 * read, from the values the first paragraph of each resolved. */
static const char base_css[] =
    "/* Made by Litryn from the document's resolved styles: output only. */\n"
    "body {\n  margin: 0 auto;\n  max-width: 40em;\n  padding: 0 1em;\n}\n"
    "img {\n  max-width: 100%;\n  height: auto;\n}\n"
    "figure {\n  margin: 1em 0;\n  text-align: center;\n}\n"
    "ol.litryn-list, ul.litryn-list {\n  list-style: none;\n  padding-inline-start: 2em;\n}\n"
    ".litryn-label {\n  display: inline-block;\n  min-width: 2em;\n  margin-inline-start: "
    "-2em;\n}\n"
    "a.litryn-noteref {\n  vertical-align: super;\n  font-size: 0.75em;\n  line-height: 0;\n}\n"
    "aside.litryn-footnote {\n  font-size: 0.9em;\n  margin: 0.5em 0 0.5em 2em;\n}\n"
    "table {\n  border-collapse: collapse;\n}\n"
    "th, td {\n  border: 1px solid #999;\n  padding: 0.2em 0.4em;\n  vertical-align: top;\n}\n"
    "pre {\n  white-space: pre-wrap;\n}\n"
    "math[display=\"block\"] {\n  display: block;\n  margin: 0.5em auto;\n}\n"
    ".litryn-equation-number {\n  display: block;\n  text-align: end;\n}\n";

static litryn_result write_css(build *b, litryn_vector *out)
{
    B_TRY(litryn_vector_append(out, base_css, sizeof(base_css) - 1));
    const litryn_native_web_face *faces = b->faces.data;
    const size_t *face_files = b->face_files.data;
    const litryn_native_html_file *files = b->out->files.data;
    for (size_t i = 0; i < b->faces.length; ++i)
    {
        char line[96];
        snprintf(line, sizeof(line), "@font-face {\n  font-family: \"Litryn Face %zu\";\n",
                 faces[i].family + 1);
        B_TRY(put(out, line));
        B_TRY(put(out, "  src: url(\""));
        B_TRY(put(out, files[face_files[i]].path));
        B_TRY(
            put(out, faces[i].cff ? "\") format(\"opentype\");\n" : "\") format(\"truetype\");\n"));
        snprintf(line, sizeof(line), "  font-weight: %u;\n  font-style: %s;\n}\n", faces[i].weight,
                 faces[i].italic ? "italic" : "normal");
        B_TRY(put(out, line));
    }
    const style_rule *rules = b->styles.data;
    for (size_t i = 0; i < b->styles.length; ++i)
    {
        B_TRY(rule_css(b, &rules[i], out));
    }
    return LITRYN_OK;
}

/* -- Text -------------------------------------------------------------------------------------- */

enum
{
    FORMAT_STRONG = 1u,
    FORMAT_EMPHASIS = 2u,
    FORMAT_STRIKE = 4u,
    FORMAT_UNDERLINE = 8u,
    FORMAT_SUPERSCRIPT = 16u,
    FORMAT_SUBSCRIPT = 32u,
    FORMAT_CODE = 64u
};

static const char *const format_elements[] = {"strong", "em", "s", "u", "sup", "sub", "code"};

/* The core form of the construct owning context c, NONE for none. */
static litryn_authored_core_form core_of(const build *b, const litryn_typography_context *c,
                                         litryn_authored_kind *kind)
{
    litryn_authored_node_info node;
    *kind = LITRYN_AUTHORED_DOCUMENT; /* None of the inline kinds. */
    if (!b->authored || c->identity.domain != LITRYN_FLOW_AUTHORED ||
        !litryn_authored_handle_is_valid(c->owner) ||
        litryn_authored_result_node(b->authored, c->owner, &node) != LITRYN_OK)
    {
        return LITRYN_AUTHORED_CORE_NONE;
    }
    *kind = node.kind;
    litryn_authored_construct_info construct;
    return node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                   litryn_authored_result_construct(b->authored, c->owner, &construct) == LITRYN_OK
               ? construct.core_form
               : LITRYN_AUTHORED_CORE_NONE;
}

/* Whether context `context` or one holding it is a `form` construct's. */
static bool within(const build *b, size_t story, size_t context, litryn_authored_core_form form)
{
    for (size_t depth = 0; depth < b->texts[story].context_count; ++depth)
    {
        const litryn_typography_context *c = context_of(b, story, context);
        litryn_authored_kind kind;
        if (!c)
        {
            return false;
        }
        if (core_of(b, c, &kind) == form)
        {
            return true;
        }
        context = litryn_typography_parent(b->texts[story].contexts, c, context);
    }
    return false;
}

/* The inline formatting a mapping's text is written in: the authored commands between its
 * context and its paragraph's, and a prose script's or a note mark's raised or lowered place. */
static unsigned format_of(const build *b, size_t story, size_t context, size_t paragraph_context,
                          size_t *endnote)
{
    unsigned bits = 0;
    *endnote = 0;
    const litryn_typography_context *own = context_of(b, story, context);
    const litryn_typography_context *paragraph = context_of(b, story, paragraph_context);
    const unsigned char position = own && own->values ? own->values->position : 0;
    const unsigned char paragraph_position =
        paragraph && paragraph->values ? paragraph->values->position : 0;
    if (position != paragraph_position)
    {
        bits |= position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT ? FORMAT_SUPERSCRIPT
                : position == LITRYN_TYPOGRAPHY_POSITION_SUBSCRIPT ? FORMAT_SUBSCRIPT
                                                                   : 0u;
    }
    for (size_t depth = 0; b->authored && context != LITRYN_TYPOGRAPHY_NONE &&
                           context != paragraph_context && depth < b->texts[story].context_count;
         ++depth)
    {
        const litryn_typography_context *c = context_of(b, story, context);
        if (!c)
        {
            break;
        }
        litryn_authored_kind kind;
        const litryn_authored_core_form form = core_of(b, c, &kind);
        /* A note's mark set in the text: a footnote's is the structure's (a Note), an endnote's
         * links to its note where \\endnotes sets it. */
        *endnote = litryn_authored_core_note(form) ? (size_t)c->owner.index + 1 : *endnote;
        bits |= kind == LITRYN_AUTHORED_STRONG        ? FORMAT_STRONG
                : kind == LITRYN_AUTHORED_EMPHASIS    ? FORMAT_EMPHASIS
                : kind == LITRYN_AUTHORED_STRIKE      ? FORMAT_STRIKE
                : kind == LITRYN_AUTHORED_UNDERLINE   ? FORMAT_UNDERLINE
                : kind == LITRYN_AUTHORED_SUPERSCRIPT ? FORMAT_SUPERSCRIPT
                : kind == LITRYN_AUTHORED_SUBSCRIPT   ? FORMAT_SUBSCRIPT
                : form == LITRYN_AUTHORED_CORE_CODE   ? FORMAT_CODE
                                                      : 0u;
        context = litryn_typography_parent(b->texts[story].contexts, c, context);
    }
    return bits;
}

/* The first record of a story's records (each a display, then a logical start) ending after
 * `at`, by halving: `at(i)` reads record i's display, start and length. */
#define FIRST_RECORD(records, count, story, at, out) \
    do \
    { \
        size_t lo_ = 0; \
        size_t hi_ = (count); \
        while (lo_ < hi_) \
        { \
            const size_t mid_ = lo_ + (hi_ - lo_) / 2; \
            const bool before_ = \
                (records)[mid_].display < (story) || \
                ((records)[mid_].display == (story) && \
                 (records)[mid_].logical_start + (records)[mid_].logical_length <= (at)); \
            if (before_) \
                lo_ = mid_ + 1; \
            else \
                hi_ = mid_; \
        } \
        (out) = lo_; \
    } while (0)

/* The open inline elements of a paragraph's text: its link, span and formatting, at the writer's
 * depths. */
typedef struct inline_state
{
    size_t base, link, link_depth, span, span_depth;
    unsigned format;
} inline_state;

static void close_to(build *b, size_t depth)
{
    while (litryn_xhtml_depth(&b->w) > depth)
    {
        (void)litryn_xhtml_close(&b->w);
    }
}

/* The id of tag t's element, written to `out`: nothing for one without. */
static litryn_result put_element_id(const build *b, size_t t, litryn_vector *out);

/* A link opened with the `count` attributes `a` (at most four) to tag `target`'s element, or for
 * SIZE_MAX to address `uri`. */
static litryn_result open_link(build *b, size_t target, const unsigned char *uri, size_t uri_length,
                               const litryn_xhtml_attribute *a, size_t count)
{
    litryn_vector href = {0};
    B_TRY(litryn_vector_init(&href, b->a, 1, 1));
    litryn_result r = target != SIZE_MAX ? litryn_vector_append(&href, "#", 1)
                                         : litryn_vector_append(&href, uri, uri_length);
    r = r == LITRYN_OK && target != SIZE_MAX ? put_element_id(b, target, &href) : r;
    if (r == LITRYN_OK)
    {
        litryn_xhtml_attribute all[5];
        for (size_t i = 0; i < count; ++i)
        {
            all[i] = a[i];
        }
        all[count] = (litryn_xhtml_attribute){"href", href.data, href.length};
        r = litryn_xhtml_open(&b->w, "a", all, count + 1, false);
    }
    litryn_vector_destroy(&href);
    return r;
}

/* Brings the open elements to the link, span and formatting `want` asks. */
static litryn_result sync(build *b, inline_state *st, size_t link, size_t span, unsigned format)
{
    const litryn_text_svg_structure *q = &b->tree.structure;
    if (link != st->link)
    {
        close_to(b, st->base);
        st->link = SIZE_MAX;
        st->span = SIZE_MAX;
        st->format = 0;
        /* A link to a place not written (a page, a frame) is its text alone. */
        if (link != SIZE_MAX && (q->links[link].destination ? b->link_tags[link] != SIZE_MAX
                                                            : q->links[link].uri_length != 0))
        {
            B_TRY(open_link(b, b->link_tags[link], q->links[link].uri, q->links[link].uri_length,
                            NULL, 0));
        }
        st->link = link;
        st->link_depth = litryn_xhtml_depth(&b->w);
    }
    if (span != st->span)
    {
        close_to(b, st->link_depth);
        st->span = SIZE_MAX;
        st->format = 0;
        const litryn_text_svg_tag *t = span != SIZE_MAX ? tag_at(b, q->spans[span].tag) : NULL;
        if (t && t->language_length)
        {
            const litryn_xhtml_attribute a[] = {{"lang", t->language, t->language_length},
                                                {"xml:lang", t->language, t->language_length}};
            B_TRY(litryn_xhtml_open(&b->w, "span", a, 2, false));
        }
        st->span = span;
        st->span_depth = litryn_xhtml_depth(&b->w);
    }
    if (format != st->format)
    {
        close_to(b, st->span_depth);
        for (size_t i = 0; i < sizeof(format_elements) / sizeof(format_elements[0]); ++i)
        {
            if (format & (1u << i))
            {
                B_TRY(litryn_xhtml_open(&b->w, format_elements[i], NULL, 0, false));
            }
        }
        st->format = format;
    }
    return LITRYN_OK;
}

/* Text, each forced line break in it a `br`; a listing's lines, which `pre` keeps, end as they
 * are. */
static litryn_result text_run(build *b, const unsigned char *bytes, size_t length)
{
    if (!bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t from = 0;
    for (size_t i = 0; i < length && !b->listing; ++i)
    {
        if (bytes[i] == '\n')
        {
            B_TRY(litryn_xhtml_text(&b->w, bytes + from, i - from));
            B_TRY(litryn_xhtml_void(&b->w, "br", NULL, 0, false));
            from = i + 1;
        }
    }
    return litryn_xhtml_text(&b->w, bytes + from, length - from);
}

/* Text of an equation's paragraph: its tabs, which set the formula and its number apart on the
 * page, are not written; what follows the formula, its number, is a span of its own. */
static litryn_result equation_text(build *b, const unsigned char *bytes, size_t length,
                                   bool numbered)
{
    if (!bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t from = 0; from < length;)
    {
        size_t to = from;
        while (to < length && bytes[to] != '\t')
        {
            ++to;
        }
        if (to > from && numbered)
        {
            const litryn_xhtml_attribute a[] = {
                {"class", (const unsigned char *)"litryn-equation-number", SIZE_MAX}};
            B_TRY(litryn_xhtml_open(&b->w, "span", a, 1, false));
            B_TRY(text_run(b, bytes + from, to - from));
            B_TRY(litryn_xhtml_close(&b->w));
        }
        else if (to > from)
        {
            B_TRY(text_run(b, bytes + from, to - from));
        }
        from = to + (to < length);
    }
    return LITRYN_OK;
}

static litryn_result write_picture(build *b, size_t figure, bool captioned);

/* The bytes [start, start + length) of a story's text, of one paragraph, as they show: until the
 * next ones are read. */
static litryn_result shown_text(build *b, const litryn_text_itemization_view *items, size_t start,
                                size_t length, const unsigned char **out)
{
    litryn_text_cursor at = {0};
    B_TRY(litryn_text_shown_at(items, &at, start, length, &b->shown, out));
    return *out ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result shown_run(build *b, const litryn_text_itemization_view *items, size_t start,
                               size_t length)
{
    const unsigned char *text;
    B_TRY(shown_text(b, items, start, length, &text));
    return text_run(b, text, length);
}

/* A note's mark: a link to its body, which waits to be written after the block it is in. */
static litryn_result note_mark(build *b, size_t note, size_t story, size_t start, size_t length)
{
    const litryn_text_itemization_view *items = items_of(b, story);
    const size_t number = ++b->note_count;
    char id[32];
    const litryn_xhtml_attribute a[] = {
        {"epub:type", (const unsigned char *)"noteref", 7},
        {"role", (const unsigned char *)"doc-noteref", 11},
        {"class", (const unsigned char *)"litryn-noteref", 14},
        {"id", (const unsigned char *)numbered(id, "_r", number), SIZE_MAX}};
    b->info[note].note = number;
    B_TRY(open_link(b, note, NULL, 0, a, 4));
    B_TRY(shown_run(b, items, start, length));
    B_TRY(litryn_xhtml_close(&b->w));
    const pending_note waiting = {note, number, story, start, length};
    return litryn_vector_push(&b->notes, &waiting, sizeof(waiting));
}

/* What waits for the start of a paragraph, written there. */
static litryn_result write_prefix(build *b)
{
    const prefix p = b->pending;
    b->pending.kind = 0;
    if (p.kind == 1)
    {
        const litryn_text_itemization_view *items = items_of(b, p.story);
        const litryn_xhtml_attribute a[] = {
            {"class", (const unsigned char *)"litryn-label", SIZE_MAX}};
        B_TRY(litryn_xhtml_open(&b->w, "span", a, 1, false));
        if (p.endnote)
        {
            char href[32];
            const litryn_xhtml_attribute back[] = {
                {"href", (const unsigned char *)numbered(href, "#_enr", p.endnote), SIZE_MAX},
                {"role", (const unsigned char *)"doc-backlink", SIZE_MAX}};
            B_TRY(litryn_xhtml_open(&b->w, "a", back, 2, false));
        }
        B_TRY(shown_run(b, items, p.start, p.length));
        B_TRY(litryn_xhtml_close(&b->w));
        if (p.endnote)
        {
            B_TRY(litryn_xhtml_close(&b->w));
        }
        return litryn_xhtml_literal(&b->w, " ");
    }
    if (p.kind == 2)
    {
        const litryn_text_itemization_view *items = items_of(b, p.story);
        char href[32];
        const litryn_xhtml_attribute a[] = {
            {"href", (const unsigned char *)numbered(href, "#_r", p.number), SIZE_MAX},
            {"role", (const unsigned char *)"doc-backlink", SIZE_MAX}};
        B_TRY(litryn_xhtml_open(&b->w, "a", a, 2, false));
        B_TRY(shown_run(b, items, p.start, p.length));
        B_TRY(litryn_xhtml_close(&b->w));
        return litryn_xhtml_literal(&b->w, " ");
    }
    return LITRYN_OK;
}

/* The first tag holding a paragraph among t's first descendants, SIZE_MAX for none. */
static size_t first_paragraph(const build *b, size_t t)
{
    for (size_t depth = 0;
         t != SIZE_MAX && b->info[t].paragraph == SIZE_MAX && depth < b->tag_count; ++depth)
    {
        t = b->info[t].first_child;
    }
    return t;
}

/* One more than the \\endnote's node whose note holds context `context`, zero for none. */
static size_t note_of(const build *b, size_t story, size_t context)
{
    for (size_t depth = 0; depth < b->texts[story].context_count; ++depth)
    {
        const litryn_typography_context *c = context_of(b, story, context);
        litryn_authored_kind kind;
        if (!c)
        {
            return 0;
        }
        if (litryn_authored_core_note(core_of(b, c, &kind)))
        {
            return (size_t)c->owner.index + 1;
        }
        context = litryn_typography_parent(b->texts[story].contexts, c, context);
    }
    return 0;
}

/* The next span of a story from k ending after `at` that is a language's Span (`language`) or one
 * of the elements read whole in a line (a note's mark, a picture). */
static size_t span_from(const build *b, size_t k, size_t story, size_t at, bool language)
{
    const litryn_text_svg_structure *s = &b->tree.structure;
    while (k < s->span_count && s->spans[k].display == story &&
           (s->spans[k].logical_start + s->spans[k].logical_length <= at ||
            (role_of(b, s->spans[k].tag) == LITRYN_TEXT_SVG_ROLE_SPAN) != language))
    {
        ++k;
    }
    return k;
}

/* The heading a contents entry's text names: the next heading from the last one named whose
 * title is the entry's, SIZE_MAX for none. */
/* The element each heading, figure and table entry of the semantic index is written as: the tag
 * whose first paragraph stands in that entry's construct, which so has an id. */
static litryn_result entry_elements(build *b)
{
    const litryn_semantic_index *index = b->semantics;
    const size_t n = litryn_semantic_count(index);
    if (b->entry_tags || !n)
    {
        return LITRYN_OK;
    }
    if (n > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    B_TRY(litryn_allocate(b->a, n * sizeof(size_t), _Alignof(size_t), (void **)&b->entry_tags));
    b->entry_count = n;
    for (size_t k = 0; k < n; ++k)
    {
        b->entry_tags[k] = SIZE_MAX;
    }
    for (size_t t = 0; t < b->tag_count; ++t)
    {
        const litryn_text_svg_role role = role_of(b, t);
        const size_t p = role == LITRYN_TEXT_SVG_ROLE_H || role == LITRYN_TEXT_SVG_ROLE_FIGURE ||
                                 role == LITRYN_TEXT_SVG_ROLE_TABLE
                             ? first_paragraph(b, t)
                             : SIZE_MAX;
        if (p == SIZE_MAX || b->info[t].in_text)
        {
            continue;
        }
        const size_t story = b->info[p].story;
        size_t context =
            litryn_text_paragraph_get(items_of(b, story), b->info[p].paragraph).context;
        for (size_t depth = 0; depth < b->texts[story].context_count; ++depth)
        {
            const litryn_typography_context *c = context_of(b, story, context);
            if (!c)
            {
                break;
            }
            const litryn_semantic_entry *e = c->identity.domain == LITRYN_FLOW_AUTHORED &&
                                                     litryn_authored_handle_is_valid(c->owner)
                                                 ? litryn_semantic_find_node(index, c->owner)
                                                 : NULL;
            if (e && litryn_semantic_kind_listed(e->kind))
            {
                const size_t k = litryn_semantic_place(index, e);
                b->entry_tags[k] = b->entry_tags[k] == SIZE_MAX ? t : b->entry_tags[k];
                b->info[t].listed = true;
                break;
            }
            context = litryn_typography_parent(b->texts[story].contexts, c, context);
        }
    }
    return LITRYN_OK;
}

/* Whether a contents entry's line, `text` at bytes [start, end) of the story's, is entry e's: its
 * label `number`, `n` bytes, a space and its title, as the contents made it from the entry, each
 * maths notation in the title (semantic_flow.h) one maths object of the line. */
static bool entry_line(const litryn_text_itemization_view *items, const unsigned char *text,
                       size_t start, size_t end, const litryn_semantic_entry *e, const char *number,
                       size_t n)
{
    /* Between them a space, which a number ending in its own space or tab (a numbering's {tab})
     * leaves out. */
    const bool spaced = n && number[n - 1] != ' ' && number[n - 1] != '\t';
    if (n &&
        (end - start < n + spaced || memcmp(text, number, n) != 0 || (spaced && text[n] != ' ')))
    {
        return false;
    }
    size_t at = start + n + spaced;
    litryn_text_object_cursor object = litryn_text_sequence_object(items->chunks, at);
    for (const char *title = e->title ? e->title : ""; *title;)
    {
        if (*title == LITRYN_SEMANTIC_MATH_OPEN)
        {
            const char *close = strchr(title, LITRYN_SEMANTIC_MATH_CLOSE);
            while (object.object && object.logical_start < at)
            {
                litryn_text_object_next(&object);
            }
            if (!close || !object.object || object.logical_start != at)
            {
                return false;
            }
            at += litryn_text_object_length(object.object);
            title = close + 1;
            continue;
        }
        if (at >= end || text[at - start] != (unsigned char)*title)
        {
            return false;
        }
        ++at;
        ++title;
    }
    return at == end;
}

/* The element a contents entry goes to: the next entry of the semantic index, from the last one
 * listed, whose line it is, as a \contents lists its entries in the index's order; SIZE_MAX for
 * an entry with no element written. */
static litryn_result contents_target(build *b, size_t story, size_t start, size_t end,
                                     size_t *target)
{
    *target = SIZE_MAX;
    const litryn_text_itemization_view *items = items_of(b, story);
    const unsigned char *text;
    B_TRY(shown_text(b, items, start, end - start, &text));
    B_TRY(entry_elements(b));
    for (size_t n = 0; n < b->entry_count; ++n)
    {
        const size_t k = (b->contents_next + n) % b->entry_count;
        if (b->entry_tags[k] == SIZE_MAX)
        {
            continue;
        }
        const litryn_semantic_entry *e = litryn_semantic_at(b->semantics, k);
        b->label.length = 0;
        B_TRY(litryn_semantic_label(b->semantics, &b->near, e, &b->label, NULL));
        if (entry_line(items, text, start, end, e, b->label.data, b->label.length))
        {
            b->contents_next = k + 1;
            *target = b->entry_tags[k];
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* A destination's name; made for a heading, for what a contents lists and for a note. */
static litryn_result put_element_id(const build *b, size_t t, litryn_vector *out)
{
    const tag_info *info = &b->info[t];
    if (info->id)
    {
        return put_id(out, info->id);
    }
    char made[32];
    return info->heading   ? put(out, numbered(made, "_h", info->heading))
           : info->listed  ? put(out, numbered(made, "_e", t + 1))
           : info->note    ? put(out, numbered(made, "_n", info->note))
           : info->endnote ? put(out, numbered(made, "_en", info->endnote))
                           : LITRYN_OK;
}

/* Paragraph `paragraph` of story `story`, its inline elements in their places. A contents entry
 * is a link to the heading it names, its page number left out. */
static litryn_result paragraph_text(build *b, size_t story, size_t paragraph)
{
    const litryn_text_itemization_view *items = items_of(b, story);
    const litryn_text_paragraph q_at = litryn_text_paragraph_get(items, paragraph);
    const litryn_text_paragraph *q = &q_at;
    B_TRY(write_prefix(b));
    if (q->record->transient || q->logical_start >= items->utf8_length)
    {
        return LITRYN_OK;
    }
    size_t cut = q->logical_length > items->utf8_length - q->logical_start
                     ? items->utf8_length
                     : q->logical_start + q->logical_length;
    const size_t outer = litryn_xhtml_depth(&b->w);
    if (within(b, story, q->context, LITRYN_AUTHORED_CORE_CONTENTS))
    {
        const unsigned char *text;
        B_TRY(shown_text(b, items, q->logical_start, cut - q->logical_start, &text));
        for (size_t i = cut; i-- > q->logical_start;)
        {
            if (text[i - q->logical_start] == '\t')
            {
                cut = i;
                break;
            }
        }
        size_t heading = SIZE_MAX;
        B_TRY(contents_target(b, story, q->logical_start, cut, &heading));
        if (heading != SIZE_MAX)
        {
            litryn_vector href = {0};
            B_TRY(litryn_vector_init(&href, b->a, 1, 1));
            litryn_result r = litryn_vector_append(&href, "#", 1);
            r = r == LITRYN_OK ? put_element_id(b, heading, &href) : r;
            const litryn_xhtml_attribute a[] = {{"href", href.data, href.length}};
            r = r == LITRYN_OK ? litryn_xhtml_open(&b->w, "a", a, 1, false) : r;
            litryn_vector_destroy(&href);
            B_TRY(r);
        }
    }
    const litryn_text_svg_structure *s = &b->tree.structure;
    size_t link = 0;
    size_t first_span = 0;
    size_t formula = 0;
    FIRST_RECORD(s->links, s->link_count, story, q->logical_start, link);
    FIRST_RECORD(s->spans, s->span_count, story, q->logical_start, first_span);
    FIRST_RECORD(s->formulas, s->formula_count, story, q->logical_start, formula);
    size_t span = first_span;
    size_t mark = first_span;
    litryn_text_object_cursor object = litryn_text_sequence_object(items->chunks, q->logical_start);
    inline_state st = {.base = litryn_xhtml_depth(&b->w), .link = SIZE_MAX, .span = SIZE_MAX};
    st.link_depth = st.span_depth = st.base;
    litryn_text_cursor mapping_at = {0};
    /* A note's own text is no mark; a mark's later runs carry no id of their own. */
    const bool in_note = note_of(b, story, q->context) != 0;
    const bool equation = within(b, story, q->context, LITRYN_AUTHORED_CORE_EQUATION);
    bool formula_written = false;
    size_t marked = 0;
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        if (!m.logical_length || m.logical_start >= cut)
        {
            continue;
        }
        const size_t end =
            m.logical_length > cut - m.logical_start ? cut : m.logical_start + m.logical_length;
        size_t endnote = 0;
        const unsigned format = format_of(b, story, m.context, q->context, &endnote);
        endnote = in_note ? 0 : endnote;
        for (size_t at = m.logical_start; at < end;)
        {
            while (link < s->link_count && s->links[link].display == story &&
                   s->links[link].logical_start + s->links[link].logical_length <= at)
            {
                ++link;
            }
            span = span_from(b, span, story, at, true);
            mark = span_from(b, mark, story, at, false);
            while (formula < s->formula_count && s->formulas[formula].display == story &&
                   s->formulas[formula].logical_start + s->formulas[formula].logical_length <= at)
            {
                ++formula;
            }
            while (object.object &&
                   object.logical_start + litryn_text_object_length(object.object) <= at)
            {
                litryn_text_object_next(&object);
            }
            const bool in_link = link < s->link_count && s->links[link].display == story &&
                                 s->links[link].logical_start <= at;
            const bool in_span = span < s->span_count && s->spans[span].display == story &&
                                 s->spans[span].logical_start <= at;
            const bool in_mark = mark < s->span_count && s->spans[mark].display == story &&
                                 s->spans[mark].logical_start <= at;
            const size_t want_link = in_link ? link : SIZE_MAX;
            const size_t want_span = in_span ? span : SIZE_MAX;
            /* A formula: its MathML once where it starts, else its notation as text. */
            if (formula < s->formula_count && s->formulas[formula].display == story &&
                s->formulas[formula].logical_start <= at)
            {
                const litryn_text_svg_formula *f = &s->formulas[formula];
                B_TRY(sync(b, &st, want_link, want_span, 0));
                formula_written = true;
                if (f->logical_start == at)
                {
                    const litryn_text_svg_tag *t = f->tag < b->tag_count ? tag_at(b, f->tag) : NULL;
                    if (t && t->mathml)
                    {
                        B_TRY(litryn_xhtml_markup(&b->w, t->mathml, t->mathml_length));
                        b->out->mathml = true;
                    }
                    else
                    {
                        B_TRY(litryn_xhtml_open(&b->w, "code", NULL, 0, false));
                        B_TRY(litryn_xhtml_text(&b->w, f->text, f->text_length));
                        B_TRY(litryn_xhtml_close(&b->w));
                    }
                }
                const size_t past = f->logical_start + f->logical_length;
                at = past < end ? past : end;
                continue;
            }
            /* A note's mark, or a picture in its line: written whole where it starts. */
            if (in_mark)
            {
                const litryn_text_svg_span *k = &s->spans[mark];
                const litryn_text_svg_role role = role_of(b, k->tag);
                const size_t parent = parent_of(b, k->tag);
                B_TRY(sync(b, &st, want_link, want_span, 0));
                if (k->logical_start == at && role == LITRYN_TEXT_SVG_ROLE_LBL &&
                    role_of(b, parent) == LITRYN_TEXT_SVG_ROLE_NOTE)
                {
                    B_TRY(note_mark(b, parent, story, k->logical_start, k->logical_length));
                }
                else if (k->logical_start == at && role == LITRYN_TEXT_SVG_ROLE_FIGURE)
                {
                    /* A figure in a line has no caption: a captioned figure is set as a block
                     * of its own. Its picture alone. */
                    B_TRY(write_picture(b, k->tag, false));
                }
                const size_t past = k->logical_start + k->logical_length;
                at = past < end ? past : end;
                continue;
            }
            /* Any other object (a picture without text to say what it shows) reads as nothing. */
            if (object.object && object.logical_start <= at)
            {
                const size_t past = object.logical_start + litryn_text_object_length(object.object);
                at = past < end ? past : end;
                continue;
            }
            size_t next = end;
            const size_t bounds[] = {
                link < s->link_count && s->links[link].display == story
                    ? (in_link ? s->links[link].logical_start + s->links[link].logical_length
                               : s->links[link].logical_start)
                    : SIZE_MAX,
                span < s->span_count && s->spans[span].display == story
                    ? (in_span ? s->spans[span].logical_start + s->spans[span].logical_length
                               : s->spans[span].logical_start)
                    : SIZE_MAX,
                mark < s->span_count && s->spans[mark].display == story
                    ? s->spans[mark].logical_start
                    : SIZE_MAX,
                formula < s->formula_count && s->formulas[formula].display == story
                    ? s->formulas[formula].logical_start
                    : SIZE_MAX,
                object.object ? object.logical_start : SIZE_MAX};
            for (size_t k = 0; k < sizeof(bounds) / sizeof(bounds[0]); ++k)
            {
                next = bounds[k] > at && bounds[k] < next ? bounds[k] : next;
            }
            if (endnote)
            {
                char id[32];
                const litryn_xhtml_attribute a[] = {
                    {"epub:type", (const unsigned char *)"noteref", 7},
                    {"role", (const unsigned char *)"doc-noteref", 11},
                    {"id", (const unsigned char *)numbered(id, "_enr", endnote), SIZE_MAX}};
                const endnote_item key = {.endnote = endnote};
                const endnote_item *item = b->endnotes.length
                                               ? bsearch(&key, b->endnotes.data, b->endnotes.length,
                                                         sizeof(key), by_endnote)
                                               : NULL;
                B_TRY(sync(b, &st, SIZE_MAX, want_span, format));
                /* One no \\endnotes sets is its mark alone. */
                B_TRY(item ? open_link(b, item->tag, NULL, 0, a, marked == endnote ? 2 : 3)
                           : LITRYN_OK);
                marked = endnote;
                B_TRY(shown_run(b, items, at, next - at));
                B_TRY(item ? litryn_xhtml_close(&b->w) : LITRYN_OK);
                at = next;
                continue;
            }
            B_TRY(sync(b, &st, want_link, want_span, format));
            const unsigned char *text;
            B_TRY(shown_text(b, items, at, next - at, &text));
            B_TRY(equation ? equation_text(b, text, next - at, formula_written)
                           : text_run(b, text, next - at));
            at = next;
        }
    }
    close_to(b, outer);
    return b->w.status;
}

/* -- Blocks ------------------------------------------------------------------------------------ */

static litryn_result write_block(build *b, size_t t);
static litryn_result write_children(build *b, size_t first);
static litryn_result flush_prefix(build *b);

/* The attributes an element of tag t takes: its id and its language where it has its own. */
static size_t element_attributes(build *b, size_t t, const char *class_name,
                                 litryn_xhtml_attribute *a, litryn_vector *id)
{
    size_t n = 0;
    const litryn_text_svg_tag *tag = tag_at(b, t);
    if (id->length)
    {
        a[n++] = (litryn_xhtml_attribute){"id", id->data, id->length};
    }
    if (class_name)
    {
        a[n++] = (litryn_xhtml_attribute){"class", (const unsigned char *)class_name, SIZE_MAX};
    }
    if (tag->language_length && tag->role != LITRYN_TEXT_SVG_ROLE_SPAN)
    {
        a[n++] = (litryn_xhtml_attribute){"lang", tag->language, tag->language_length};
        a[n++] = (litryn_xhtml_attribute){"xml:lang", tag->language, tag->language_length};
    }
    return n;
}

/* Element `name` for tag t, holding its paragraph's text or its children. */
static litryn_result element(build *b, size_t t, const char *name, const char *kind,
                             const char *extra_class, const litryn_xhtml_attribute *more,
                             size_t more_count)
{
    const tag_info *info = &b->info[t];
    const char *class_name = extra_class;
    if (info->paragraph != SIZE_MAX)
    {
        const litryn_text_itemization_view *items = items_of(b, info->story);
        const char *styled = NULL;
        B_TRY(style_for(b, info->story, litryn_text_paragraph_get(items, info->paragraph), kind,
                        &styled));
        class_name = styled ? styled : class_name;
    }
    litryn_vector id = {0};
    B_TRY(litryn_vector_init(&id, b->a, 1, 1));
    litryn_result r = put_element_id(b, t, &id);
    if (r == LITRYN_OK)
    {
        litryn_xhtml_attribute a[8];
        size_t n = element_attributes(b, t, class_name, a, &id);
        for (size_t i = 0; i < more_count && n < 8; ++i)
        {
            a[n++] = more[i];
        }
        r = litryn_xhtml_open(&b->w, name, a, n, true);
    }
    litryn_vector_destroy(&id);
    B_TRY(r);
    if (info->paragraph != SIZE_MAX)
    {
        B_TRY(paragraph_text(b, info->story, info->paragraph));
    }
    B_TRY(write_children(b, info->first_child));
    if (b->pending.kind && b->pending.owner == t)
    {
        B_TRY(flush_prefix(b));
    }
    return litryn_xhtml_close(&b->w);
}

/* A figure's picture: its image file, or the text that says what it shows. */
static litryn_result write_picture(build *b, size_t figure, bool captioned)
{
    const litryn_text_svg_tag *tag = tag_at(b, figure);
    const tag_info *info = &b->info[figure];
    if (info->image)
    {
        const litryn_native_html_file *file =
            (const litryn_native_html_file *)b->out->files.data + (info->image - 1);
        litryn_xhtml_attribute a[2] = {{"src", (const unsigned char *)file->path, SIZE_MAX},
                                       {"alt", tag->alt, tag->alt ? tag->alt_length : 0}};
        /* No alternative text: alt="" says decoration, except that a captioned figure's picture
         * may go without one, its caption saying what it shows. */
        return litryn_xhtml_void(&b->w, "img", a, tag->alt || !captioned ? 2 : 1, !captioned);
    }
    if (tag->alt && tag->alt_length)
    {
        const litryn_xhtml_attribute a[] = {
            {"class", (const unsigned char *)"litryn-picture-text", SIZE_MAX},
            {"role", (const unsigned char *)"img", 3},
            {"aria-label", tag->alt, tag->alt_length}};
        B_TRY(litryn_xhtml_open(&b->w, "span", a, 3, false));
        B_TRY(litryn_xhtml_text(&b->w, tag->alt, tag->alt_length));
        return litryn_xhtml_close(&b->w);
    }
    return LITRYN_OK;
}

/* Whether the paragraph of tag t may take the item label waiting: it stands in that item, in its
 * body. */
static bool takes_label(const build *b, size_t t)
{
    const size_t parent = parent_of(b, t);
    return b->pending.kind &&
           (parent == b->pending.owner || (role_of(b, parent) == LITRYN_TEXT_SVG_ROLE_LBODY &&
                                           parent_of(b, parent) == b->pending.owner));
}

static litryn_result flush_prefix(build *b)
{
    if (!b->pending.kind)
    {
        return LITRYN_OK;
    }
    if (b->pending.kind == 2)
    {
        B_TRY(litryn_xhtml_open(&b->w, "p", NULL, 0, true));
        B_TRY(write_prefix(b));
        return litryn_xhtml_close(&b->w);
    }
    return write_prefix(b);
}

/* Consecutive Code siblings from t: one listing, a line each. Returns the last read. */
static litryn_result write_listing(build *b, size_t t, size_t *last)
{
    const char *class_name = NULL;
    const tag_info *info = &b->info[t];
    if (info->paragraph != SIZE_MAX)
    {
        const litryn_text_itemization_view *items = items_of(b, info->story);
        B_TRY(style_for(b, info->story, litryn_text_paragraph_get(items, info->paragraph), "pre",
                        &class_name));
    }
    litryn_vector id = {0};
    B_TRY(litryn_vector_init(&id, b->a, 1, 1));
    litryn_xhtml_attribute a[8];
    litryn_result r = put_element_id(b, t, &id);
    r = r == LITRYN_OK
            ? litryn_xhtml_open(&b->w, "pre", a, element_attributes(b, t, class_name, a, &id), true)
            : r;
    litryn_vector_destroy(&id);
    B_TRY(r);
    B_TRY(litryn_xhtml_open(&b->w, "code", NULL, 0, false));
    size_t at = t;
    b->listing = true;
    for (;;)
    {
        if (b->info[at].paragraph != SIZE_MAX)
        {
            B_TRY(paragraph_text(b, b->info[at].story, b->info[at].paragraph));
        }
        const size_t next = b->info[at].next;
        if (next == SIZE_MAX || role_of(b, next) != LITRYN_TEXT_SVG_ROLE_CODE)
        {
            break;
        }
        B_TRY(litryn_xhtml_literal(&b->w, "\n"));
        at = next;
    }
    b->listing = false;
    *last = at;
    B_TRY(litryn_xhtml_close(&b->w));
    return litryn_xhtml_close(&b->w);
}

/* Siblings from `first` in order, consecutive Code siblings as one listing. */
static litryn_result write_children(build *b, size_t first)
{
    for (size_t c = first; c != SIZE_MAX; c = b->info[c].next)
    {
        if (role_of(b, c) == LITRYN_TEXT_SVG_ROLE_CODE)
        {
            if (b->pending.kind == 1 && !takes_label(b, c))
            {
                B_TRY(flush_prefix(b));
            }
            B_TRY(write_listing(b, c, &c));
            continue;
        }
        B_TRY(write_block(b, c));
    }
    return LITRYN_OK;
}

/* Whether a list's items are numbered: the item its first paragraph stands in is a numbered
 * list's, as the semantic index says. */
static bool ordered_list(const build *b, size_t list)
{
    /* Its first paragraph: the first item's label, else the first of its body. */
    const size_t t = first_paragraph(b, b->info[list].first_child);
    if (t == SIZE_MAX)
    {
        return false;
    }
    const tag_info *info = &b->info[t];
    /* Endnotes, which count. */
    size_t context = litryn_text_paragraph_get(items_of(b, info->story), info->paragraph).context;
    if (note_of(b, info->story, context))
    {
        return true;
    }
    if (!b->semantics)
    {
        return false;
    }
    for (size_t depth = 0; depth < b->texts[info->story].context_count; ++depth)
    {
        const litryn_typography_context *c = context_of(b, info->story, context);
        litryn_authored_kind kind;
        if (!c)
        {
            return false;
        }
        if (core_of(b, c, &kind) == LITRYN_AUTHORED_CORE_ITEM)
        {
            const litryn_semantic_entry *e = litryn_semantic_find_node(b->semantics, c->owner);
            return e && e->numbered;
        }
        context = litryn_typography_parent(b->texts[info->story].contexts, c, context);
    }
    return false;
}

static litryn_result children_of(build *b, size_t t)
{
    return write_children(b, b->info[t].first_child);
}

static litryn_result write_table(build *b, size_t t)
{
    litryn_vector id = {0};
    B_TRY(litryn_vector_init(&id, b->a, 1, 1));
    litryn_xhtml_attribute a[8];
    litryn_result r = put_element_id(b, t, &id);
    if (r == LITRYN_OK)
    {
        r = litryn_xhtml_open(&b->w, "table", a, element_attributes(b, t, NULL, a, &id), true);
    }
    litryn_vector_destroy(&id);
    B_TRY(r);
    /* HTML's order: the caption, then the header, body and footer rows. */
    static const litryn_text_svg_role order[] = {
        LITRYN_TEXT_SVG_ROLE_CAPTION, LITRYN_TEXT_SVG_ROLE_THEAD, LITRYN_TEXT_SVG_ROLE_TBODY,
        LITRYN_TEXT_SVG_ROLE_TR, LITRYN_TEXT_SVG_ROLE_TFOOT};
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); ++k)
    {
        for (size_t c = b->info[t].first_child; c != SIZE_MAX; c = b->info[c].next)
        {
            if (role_of(b, c) == order[k])
            {
                B_TRY(write_block(b, c));
            }
        }
    }
    return litryn_xhtml_close(&b->w);
}

static litryn_result write_figure(build *b, size_t t)
{
    litryn_vector id = {0};
    B_TRY(litryn_vector_init(&id, b->a, 1, 1));
    litryn_xhtml_attribute a[8];
    litryn_result r = put_element_id(b, t, &id);
    if (r == LITRYN_OK)
    {
        r = litryn_xhtml_open(&b->w, "figure", a, element_attributes(b, t, NULL, a, &id), true);
    }
    litryn_vector_destroy(&id);
    B_TRY(r);
    bool captioned = false;
    for (size_t c = b->info[t].first_child; c != SIZE_MAX; c = b->info[c].next)
    {
        captioned = captioned || role_of(b, c) == LITRYN_TEXT_SVG_ROLE_CAPTION;
    }
    /* A caption written first reads first (its key zero), the picture then, the rest after. */
    bool pictured = false;
    for (size_t c = b->info[t].first_child; c != SIZE_MAX; c = b->info[c].next)
    {
        if (!pictured && tag_at(b, c)->key != 0)
        {
            B_TRY(write_picture(b, t, captioned));
            pictured = true;
        }
        B_TRY(write_block(b, c));
    }
    if (!pictured)
    {
        B_TRY(write_picture(b, t, captioned));
    }
    return litryn_xhtml_close(&b->w);
}

/* Each note whose mark the block before wrote: an aside after it. */
static litryn_result write_notes(build *b)
{
    for (size_t k = 0; k < b->notes.length; ++k)
    {
        const pending_note note = ((const pending_note *)b->notes.data)[k];
        litryn_vector id = {0};
        B_TRY(litryn_vector_init(&id, b->a, 1, 1));
        litryn_result r = put_element_id(b, note.tag, &id);
        if (r == LITRYN_OK)
        {
            const litryn_xhtml_attribute a[] = {
                {"epub:type", (const unsigned char *)"footnote", SIZE_MAX},
                {"role", (const unsigned char *)"doc-footnote", SIZE_MAX},
                {"class", (const unsigned char *)"litryn-footnote", SIZE_MAX},
                {"id", id.data, id.length}};
            r = litryn_xhtml_open(&b->w, "aside", a, 4, true);
        }
        litryn_vector_destroy(&id);
        B_TRY(r);
        b->pending = (prefix){.kind = 2,
                              .owner = note.tag,
                              .story = note.story,
                              .start = note.start,
                              .length = note.length,
                              .number = note.number};
        for (size_t c = b->info[note.tag].first_child; c != SIZE_MAX; c = b->info[c].next)
        {
            if (role_of(b, c) != LITRYN_TEXT_SVG_ROLE_LBL)
            {
                B_TRY(write_block(b, c));
            }
        }
        B_TRY(flush_prefix(b));
        B_TRY(litryn_xhtml_close(&b->w));
    }
    b->notes.length = 0;
    return LITRYN_OK;
}

static litryn_result write_block(build *b, size_t t)
{
    const litryn_text_svg_tag *tag = tag_at(b, t);
    const size_t parent = tag->parent;
    const tag_info *info = &b->info[t];
    if (b->pending.kind == 1 && !takes_label(b, t) && tag->role != LITRYN_TEXT_SVG_ROLE_LBODY)
    {
        B_TRY(flush_prefix(b));
    }
    switch (tag->role)
    {
        case LITRYN_TEXT_SVG_ROLE_P:
        {
            const litryn_xhtml_attribute continues[] = {
                {"data-continues", (const unsigned char *)"true", 4}};
            return element(b, t, "p", "p", NULL, continues, tag->continues ? 1 : 0);
        }
        case LITRYN_TEXT_SVG_ROLE_H:
        {
            static const char *const names[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
            const unsigned level = tag->level >= 1 && tag->level <= 6 ? tag->level : 6;
            /* Every heading has an id (put_element_id), which the navigation and the contents go
             * to. */
            B_TRY(element(b, t, names[level - 1], names[level - 1], NULL, NULL, 0));
            if (!tag->title_length)
            {
                return LITRYN_OK;
            }
            litryn_vector *n = &b->out->names;
            litryn_native_html_heading h = {.level = level, .href_at = n->length};
            B_TRY(put(n, "index.xhtml#"));
            B_TRY(put_element_id(b, t, n));
            B_TRY(litryn_vector_append(n, "", 1));
            h.title_at = n->length;
            h.title_length = tag->title_length;
            B_TRY(litryn_vector_append(n, tag->title, tag->title_length));
            return litryn_vector_push(&b->out->headings, &h, sizeof(h));
        }
        case LITRYN_TEXT_SVG_ROLE_CODE:
        {
            size_t last = t;
            return write_listing(b, t, &last);
        }
        case LITRYN_TEXT_SVG_ROLE_CAPTION:
        {
            const bool table = role_of(b, parent) == LITRYN_TEXT_SVG_ROLE_TABLE;
            const bool figure = role_of(b, parent) == LITRYN_TEXT_SVG_ROLE_FIGURE;
            return element(b, t,
                           table    ? "caption"
                           : figure ? "figcaption"
                                    : "p",
                           table ? "caption" : "figcaption", NULL, NULL, 0);
        }
        case LITRYN_TEXT_SVG_ROLE_LBL:
            if (role_of(b, parent) == LITRYN_TEXT_SVG_ROLE_NOTE)
            {
                return LITRYN_OK; /* A note's mark, read in its text. */
            }
            if (info->paragraph != SIZE_MAX && role_of(b, parent) == LITRYN_TEXT_SVG_ROLE_LI)
            {
                const litryn_text_paragraph q =
                    litryn_text_paragraph_get(items_of(b, info->story), info->paragraph);
                b->pending = (prefix){.kind = 1,
                                      .owner = parent,
                                      .story = info->story,
                                      .start = q.logical_start,
                                      .length = q.logical_length,
                                      .endnote = b->current_endnote};
                return LITRYN_OK;
            }
            return element(b, t, "span", "span", "litryn-label", NULL, 0);
        case LITRYN_TEXT_SVG_ROLE_L:
        {
            const litryn_xhtml_attribute a[] = {
                {"class", (const unsigned char *)"litryn-list", 11}};
            return element(b, t, ordered_list(b, t) ? "ol" : "ul", "ul", NULL, a, 1);
        }
        case LITRYN_TEXT_SVG_ROLE_LI:
        {
            const litryn_xhtml_attribute a[] = {
                {"epub:type", (const unsigned char *)"endnote", SIZE_MAX},
                {"role", (const unsigned char *)"doc-endnote", SIZE_MAX}};
            const size_t was = b->current_endnote;
            b->current_endnote = info->endnote;
            const litryn_result r = element(b, t, "li", "li", NULL, a, info->endnote ? 2 : 0);
            b->current_endnote = was;
            return r;
        }
        case LITRYN_TEXT_SVG_ROLE_LBODY:
            return children_of(b, t);
        case LITRYN_TEXT_SVG_ROLE_BLOCKQUOTE:
            return element(b, t, "blockquote", "blockquote", NULL, NULL, 0);
        case LITRYN_TEXT_SVG_ROLE_FIGURE:
            return write_figure(b, t);
        case LITRYN_TEXT_SVG_ROLE_TABLE:
            return write_table(b, t);
        case LITRYN_TEXT_SVG_ROLE_THEAD:
            return element(b, t, "thead", "thead", NULL, NULL, 0);
        case LITRYN_TEXT_SVG_ROLE_TBODY:
            return element(b, t, "tbody", "tbody", NULL, NULL, 0);
        case LITRYN_TEXT_SVG_ROLE_TFOOT:
            return element(b, t, "tfoot", "tfoot", NULL, NULL, 0);
        case LITRYN_TEXT_SVG_ROLE_TR:
            return element(b, t, "tr", "tr", NULL, NULL, 0);
        case LITRYN_TEXT_SVG_ROLE_TH:
        case LITRYN_TEXT_SVG_ROLE_TD:
        {
            char rows[32];
            char columns[32];
            litryn_xhtml_attribute a[3];
            size_t n = 0;
            if (tag->role == LITRYN_TEXT_SVG_ROLE_TH)
            {
                a[n++] = (litryn_xhtml_attribute){"scope", (const unsigned char *)"col", 3};
            }
            if (tag->row_span > 1)
            {
                a[n++] = (litryn_xhtml_attribute){
                    "rowspan", (const unsigned char *)numbered(rows, "", tag->row_span), SIZE_MAX};
            }
            if (tag->column_span > 1)
            {
                a[n++] = (litryn_xhtml_attribute){
                    "colspan", (const unsigned char *)numbered(columns, "", tag->column_span),
                    SIZE_MAX};
            }
            const bool head = tag->role == LITRYN_TEXT_SVG_ROLE_TH;
            return element(b, t, head ? "th" : "td", head ? "th" : "td", NULL, a, n);
        }
        case LITRYN_TEXT_SVG_ROLE_NOTE:
        {
            /* A note with no mark read stands where it is set. */
            const litryn_xhtml_attribute a[] = {
                {"epub:type", (const unsigned char *)"footnote", SIZE_MAX},
                {"class", (const unsigned char *)"litryn-footnote", SIZE_MAX}};
            return element(b, t, "aside", "aside", NULL, a, 2);
        }
        default:
            return element(b, t, "div", "div", NULL, NULL, 0);
    }
}

/* -- The document ------------------------------------------------------------------------------ */

static litryn_result write_document(build *b, const unsigned char *title, size_t title_length)
{
    const litryn_text_svg_structure *q = &b->tree.structure;
    const unsigned char *language = q->language ? q->language : (const unsigned char *)"und";
    const size_t language_length = q->language ? q->language_length : 3;
    const litryn_xhtml_attribute root[] = {
        {"xmlns", (const unsigned char *)"http://www.w3.org/1999/xhtml", SIZE_MAX},
        {"xmlns:epub", (const unsigned char *)"http://www.idpf.org/2007/ops", SIZE_MAX},
        {"lang", language, language_length},
        {"xml:lang", language, language_length}};
    B_TRY(litryn_xhtml_literal(&b->w, "<!DOCTYPE html>\n"));
    B_TRY(litryn_xhtml_open(&b->w, "html", root, 4, false));
    B_TRY(litryn_xhtml_open(&b->w, "head", NULL, 0, true));
    const litryn_xhtml_attribute charset[] = {{"charset", (const unsigned char *)"UTF-8", 5}};
    B_TRY(litryn_xhtml_void(&b->w, "meta", charset, 1, true));
    B_TRY(litryn_xhtml_open(&b->w, "title", NULL, 0, true));
    B_TRY(litryn_xhtml_text(&b->w, title, title_length));
    B_TRY(litryn_xhtml_close(&b->w));
    const litryn_xhtml_attribute style[] = {{"rel", (const unsigned char *)"stylesheet", SIZE_MAX},
                                            {"type", (const unsigned char *)"text/css", SIZE_MAX},
                                            {"href", (const unsigned char *)"style.css", SIZE_MAX}};
    B_TRY(litryn_xhtml_void(&b->w, "link", style, 3, true));
    B_TRY(litryn_xhtml_close(&b->w));
    B_TRY(litryn_xhtml_open(&b->w, "body", NULL, 0, true));
    /* The stories' elements in reading order; pictures of the page tree, the last tags, are left
     * out (OUTPUT "HTML and EPUB"). */
    b->out->page_pictures = q->page_pictures;
    for (size_t t = b->root_first; t != SIZE_MAX; t = b->info[t].next)
    {
        if (role_of(b, t) == LITRYN_TEXT_SVG_ROLE_CODE)
        {
            B_TRY(write_listing(b, t, &t));
        }
        else
        {
            B_TRY(write_block(b, t));
        }
        B_TRY(flush_prefix(b));
        B_TRY(write_notes(b));
    }
    B_TRY(litryn_xhtml_close(&b->w));
    B_TRY(litryn_xhtml_literal(&b->w, "\n"));
    B_TRY(litryn_xhtml_close(&b->w));
    B_TRY(litryn_xhtml_literal(&b->w, "\n"));
    return litryn_xhtml_finish(&b->w);
}

void litryn_native_html_release(litryn_native_html *h)
{
    if (!h || !litryn_allocator_is_valid(h->allocator))
    {
        return;
    }
    litryn_native_html_file *files = h->files.data;
    for (size_t i = 0; i < h->files.length; ++i)
    {
        litryn_vector_destroy(&files[i].bytes);
    }
    litryn_vector_destroy(&h->files);
    litryn_vector_destroy(&h->headings);
    litryn_vector_destroy(&h->names);
    *h = (litryn_native_html){0};
}

static void build_release(build *b)
{
    litryn_xhtml_release(&b->w);
    litryn_vector_destroy(&b->families);
    litryn_native_web_faces_release(&b->faces);
    litryn_vector_destroy(&b->face_files);
    litryn_vector_destroy(&b->notes);
    litryn_vector_destroy(&b->endnotes);
    litryn_vector_destroy(&b->styles);
    litryn_vector_destroy(&b->classes);
    litryn_vector_destroy(&b->shown);
    litryn_vector_destroy(&b->label);
    if (b->info)
    {
        litryn_deallocate(b->a, b->info, b->info_bytes, _Alignof(tag_info));
    }
    const litryn_text_svg_structure *q = &b->tree.structure;
    if (b->named)
    {
        litryn_deallocate(b->a, b->named,
                          (q->destination_count ? q->destination_count : 1) * sizeof(named_tag),
                          _Alignof(named_tag));
    }
    if (b->link_tags)
    {
        litryn_deallocate(b->a, b->link_tags, (q->link_count ? q->link_count : 1) * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (b->entry_tags)
    {
        litryn_deallocate(b->a, b->entry_tags, b->entry_count * sizeof(size_t), _Alignof(size_t));
    }
    litryn_native_scene_structure_release(&b->tree);
    for (size_t i = 0; i < b->list_count; ++i)
    {
        litryn_native_semantic_lists_destroy(&b->lists[i]);
    }
    if (b->lists)
    {
        litryn_deallocate(b->a, b->lists, b->s->children.length * sizeof(*b->lists),
                          _Alignof(litryn_native_semantic_lists));
    }
    if (b->texts)
    {
        litryn_deallocate(b->a, b->texts, b->s->children.length * sizeof(*b->texts),
                          _Alignof(story_text));
    }
}

/* The families the style rules name, each once, and the faces embedded for them, each a file of
 * the output under fonts/. */
static litryn_result read_faces(build *b)
{
    const style_rule *rules = b->styles.data;
    for (size_t i = 0; i < b->styles.length; ++i)
    {
        const litryn_typography_values *v = rules[i].context->values;
        const unsigned char *list =
            v && v->font_family.length
                ? litryn_typography_text_in(b->texts[rules[i].story].contexts, v->font_family)
                : NULL;
        if (!list)
        {
            continue;
        }
        for (size_t from = 0, at = 0; at <= v->font_family.length; ++at)
        {
            if (at < v->font_family.length && list[at] != 0x1fu)
            {
                continue;
            }
            const litryn_native_family f = {list + from, at - from};
            if (f.length && family_index(b, f.name, f.length) == SIZE_MAX)
            {
                B_TRY(litryn_vector_push(&b->families, &f, sizeof(f)));
            }
            from = at + 1;
        }
    }
    B_TRY(litryn_native_scene_web_faces(b->s, b->a, b->families.data, b->families.length,
                                        b->limit - b->out->bytes, &b->faces));
    const litryn_native_web_face *faces = b->faces.data;
    for (size_t i = 0; i < b->faces.length; ++i)
    {
        size_t index = 0;
        B_TRY(add_file(b, "fonts/", faces[i].bytes.data, faces[i].bytes.length,
                       faces[i].cff ? ".otf" : ".ttf", faces[i].cff ? "font/otf" : "font/ttf",
                       &index));
        B_TRY(litryn_vector_push(&b->face_files, &index, sizeof(index)));
    }
    return LITRYN_OK;
}

static litryn_result build_html(build *b, const char *name)
{
    const litryn_native_scene *s = b->s;
    const size_t children = s->children.length;
    const child *held = s->children.data;
    if (children)
    {
        B_TRY(litryn_allocate(b->a, children * sizeof(*b->lists),
                              _Alignof(litryn_native_semantic_lists), (void **)&b->lists));
        B_TRY(litryn_allocate(b->a, children * sizeof(*b->texts), _Alignof(story_text),
                              (void **)&b->texts));
        memset(b->texts, 0, children * sizeof(*b->texts));
    }
    for (size_t i = 0; i < children; ++i)
    {
        B_TRY(litryn_native_semantics_lists(b->a, held[i].owner, &b->lists[i]));
        ++b->list_count;
        /* Its text as its evaluated view holds it: the itemization its lists were read from. */
        const litryn_native_presentation *p = held[i].owner;
        const litryn_evaluated_view *view =
            p->frame ? litryn_render_frame_semantics(p->frame) : NULL;
        litryn_evaluated_snapshot snapshot;
        if (view)
        {
            B_TRY(litryn_evaluated_get(view, &snapshot));
            story_text *t = &b->texts[i];
            t->items = snapshot.records;
            t->contexts = snapshot.contexts;
            t->context_count = snapshot.context_count;
        }
        /* A story whose paragraphs its lists do not number alike is not one this can read. */
        if (i < s->single_story_count &&
            b->texts[i].items.paragraph_count != b->lists[i].paragraph_tags.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Each child's first line among all, as the structure numbers lines. */
    size_t *first = NULL;
    const size_t first_bytes = (children ? children : 1) * sizeof(size_t);
    B_TRY(litryn_allocate(b->a, first_bytes, _Alignof(size_t), (void **)&first));
    size_t lines = 0;
    for (size_t i = 0; i < children; ++i)
    {
        first[i] = lines;
        lines += held[i].display.line_count;
    }
    const litryn_result made =
        litryn_native_scene_structure_make(s, b->a, b->limit, first, b->lists, &b->tree);
    litryn_deallocate(b->a, first, first_bytes, _Alignof(size_t));
    B_TRY(made);
    const litryn_text_svg_structure *q = &b->tree.structure;
    b->tag_count = q->tag_count;
    if (b->tag_count > SIZE_MAX / sizeof(tag_info) ||
        q->destination_count > SIZE_MAX / sizeof(named_tag) - 1 ||
        q->link_count > SIZE_MAX / sizeof(size_t) - 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    b->info_bytes = (b->tag_count ? b->tag_count : 1) * sizeof(tag_info);
    B_TRY(litryn_allocate(b->a, b->info_bytes, _Alignof(tag_info), (void **)&b->info));
    B_TRY(litryn_allocate(b->a,
                          (q->destination_count ? q->destination_count : 1) * sizeof(named_tag),
                          _Alignof(named_tag), (void **)&b->named));
    B_TRY(litryn_allocate(b->a, (q->link_count ? q->link_count : 1) * sizeof(size_t),
                          _Alignof(size_t), (void **)&b->link_tags));
    B_TRY(read_tags(b));
    /* Before any element is written: the ones a contents may go to have ids. */
    B_TRY(entry_elements(b));
    litryn_native_html *out = b->out;
    litryn_native_html_file document = {.media_type = "application/xhtml+xml"};
    memcpy(document.path, "index.xhtml", 12);
    litryn_native_html_file sheet = {.media_type = "text/css"};
    memcpy(sheet.path, "style.css", 10);
    B_TRY(litryn_vector_init(&document.bytes, b->a, 1, 1));
    litryn_result r = litryn_vector_push(&out->files, &document, sizeof(document));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&document.bytes);
        return r;
    }
    B_TRY(litryn_vector_init(&sheet.bytes, b->a, 1, 1));
    r = litryn_vector_push(&out->files, &sheet, sizeof(sheet));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&sheet.bytes);
        return r;
    }
    B_TRY(read_pictures(b));
    /* The identity: the document's own, its name standing for a title it does not write. */
    const unsigned char *identity = s->document_identity.data;
    for (size_t i = 0; i < 3; ++i)
    {
        out->identity_at[i] = out->names.length;
        if (s->identity_length[i])
        {
            B_TRY(litryn_vector_append(&out->names, identity + s->identity_at[i],
                                       s->identity_length[i]));
        }
        else if (!i && name)
        {
            B_TRY(litryn_vector_append(&out->names, name, strlen(name)));
        }
        else if (!i)
        {
            B_TRY(litryn_vector_append(&out->names, "Untitled", 8));
        }
        out->identity_length[i] = out->names.length - out->identity_at[i];
    }
    out->language_at = out->names.length;
    if (q->language_length)
    {
        B_TRY(litryn_vector_append(&out->names, q->language, q->language_length));
    }
    out->language_length = q->language_length;
    /* The title is written from a copy: the names grow while the document is written. */
    litryn_vector title = {0};
    B_TRY(litryn_vector_init(&title, b->a, 1, 1));
    r = litryn_vector_append(&title, (const unsigned char *)out->names.data + out->identity_at[0],
                             out->identity_length[0]);
    litryn_native_html_file *files = out->files.data;
    r = r == LITRYN_OK ? litryn_xhtml_init(&b->w, b->a, &files[0].bytes, b->limit - out->bytes) : r;
    r = r == LITRYN_OK ? write_document(b, title.data, title.length) : r;
    litryn_vector_destroy(&title);
    B_TRY(r);
    files = out->files.data;
    B_TRY(hold_bytes(b, files[0].bytes.length));
    B_TRY(read_faces(b));
    files = out->files.data;
    B_TRY(write_css(b, &files[1].bytes));
    B_TRY(hold_bytes(b, files[1].bytes.length));
    return hold_bytes(b, out->names.length +
                             out->headings.length * sizeof(litryn_native_html_heading));
}

litryn_result litryn_native_scene_html(const litryn_native_scene *s,
                                       const litryn_authored_result *authored,
                                       const litryn_semantic_index *semantics,
                                       litryn_allocator allocator, const char *name, size_t limit,
                                       litryn_native_html *out)
{
    if (!s || !out || !litryn_allocator_is_valid(allocator) || litryn_native_scene_stopped(s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_native_html){.allocator = allocator};
    build b = {.a = allocator,
               .s = s,
               .authored = authored,
               .semantics = semantics,
               .out = out,
               .limit = limit};
    litryn_result r = litryn_vector_init(&out->files, allocator, sizeof(litryn_native_html_file),
                                         _Alignof(litryn_native_html_file));
    r = r == LITRYN_OK
            ? litryn_vector_init(&out->headings, allocator, sizeof(litryn_native_html_heading),
                                 _Alignof(litryn_native_html_heading))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&out->names, allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&b.notes, allocator, sizeof(pending_note), _Alignof(pending_note))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&b.endnotes, allocator, sizeof(endnote_item),
                                            _Alignof(endnote_item))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&b.styles, allocator, sizeof(style_rule), _Alignof(style_rule))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&b.classes, allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&b.shown, allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&b.label, allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&b.families, allocator, sizeof(litryn_native_family),
                                            _Alignof(litryn_native_family))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&b.faces, allocator, sizeof(litryn_native_web_face),
                                            _Alignof(litryn_native_web_face))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&b.face_files, allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? build_html(&b, name) : r;
    build_release(&b);
    if (r != LITRYN_OK)
    {
        litryn_native_html_release(out);
        *out = (litryn_native_html){0};
    }
    return r;
}

/* The headings with their names' offsets made pointers, in `held` (headings.length of them). */
static void resolved_headings(const litryn_native_html *h, litryn_epub_heading *held)
{
    const litryn_native_html_heading *from = h->headings.data;
    const char *names = h->names.data;
    for (size_t i = 0; i < h->headings.length; ++i)
    {
        held[i] = (litryn_epub_heading){.level = from[i].level,
                                        .href = names + from[i].href_at,
                                        .title = (const unsigned char *)names + from[i].title_at,
                                        .title_length = from[i].title_length};
    }
}

litryn_result litryn_native_html_epub(const litryn_native_html *h, int64_t time, size_t limit,
                                      litryn_vector *out)
{
    if (!h || !out || h->files.length < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = h->files.length;
    const size_t headings = h->headings.length;
    if (count > SIZE_MAX / sizeof(litryn_epub_file) ||
        headings > SIZE_MAX / sizeof(litryn_epub_heading))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_epub_file *files = NULL;
    litryn_epub_heading *held = NULL;
    const size_t file_bytes = count * sizeof(*files);
    const size_t heading_bytes = (headings ? headings : 1) * sizeof(*held);
    B_TRY(litryn_allocate(h->allocator, file_bytes, _Alignof(litryn_epub_file), (void **)&files));
    litryn_result r =
        litryn_allocate(h->allocator, heading_bytes, _Alignof(litryn_epub_heading), (void **)&held);
    if (r != LITRYN_OK)
    {
        litryn_deallocate(h->allocator, files, file_bytes, _Alignof(litryn_epub_file));
        return r;
    }
    resolved_headings(h, held);
    const litryn_native_html_file *from = h->files.data;
    for (size_t i = 0; i < count; ++i)
    {
        files[i] = (litryn_epub_file){.path = from[i].path,
                                      .media_type = from[i].media_type,
                                      .bytes = from[i].bytes.data,
                                      .length = from[i].bytes.length,
                                      .properties = !i && h->mathml ? LITRYN_EPUB_MATHML : 0u,
                                      .spine = !i};
    }
    /* The identifier names the content: the same document gives the same one. */
    unsigned char digest[32];
    char identifier[46] = "urn:uuid:";
    r = litryn_resource_digest(from[0].bytes.data, from[0].bytes.length, digest);
    if (r == LITRYN_OK)
    {
        digest[6] = (unsigned char)((digest[6] & 0x0fu) | 0x80u); /* Version 8: made by name. */
        digest[8] = (unsigned char)((digest[8] & 0x3fu) | 0x80u);
        size_t at = 9;
        for (size_t i = 0; i < 16; ++i)
        {
            if (i == 4 || i == 6 || i == 8 || i == 10)
            {
                identifier[at++] = '-';
            }
            identifier[at++] = hex_digits[digest[i] >> 4];
            identifier[at++] = hex_digits[digest[i] & 15u];
        }
        identifier[at] = '\0';
    }
    const char *names = h->names.data;
    char language[64];
    const size_t language_length = h->language_length < sizeof(language) ? h->language_length : 0;
    memcpy(language, names + h->language_at, language_length);
    language[language_length] = '\0';
    const litryn_epub_metadata m = {.title = (const unsigned char *)names + h->identity_at[0],
                                    .title_length = h->identity_length[0],
                                    .author = (const unsigned char *)names + h->identity_at[1],
                                    .author_length = h->identity_length[1],
                                    .description = (const unsigned char *)names + h->identity_at[2],
                                    .description_length = h->identity_length[2],
                                    .language = language,
                                    .identifier = identifier,
                                    .modified = time};
    r = r == LITRYN_OK
            ? litryn_epub_write(h->allocator, &m, held, headings, files, count, limit, out)
            : r;
    litryn_deallocate(h->allocator, held, heading_bytes, _Alignof(litryn_epub_heading));
    litryn_deallocate(h->allocator, files, file_bytes, _Alignof(litryn_epub_file));
    return r;
}

litryn_result litryn_native_html_zip(const litryn_native_html *h, size_t limit, litryn_vector *out)
{
    if (!h || !out || h->files.length < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = h->files.length;
    if (count > SIZE_MAX / sizeof(litryn_zip_entry))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_zip_entry *entries = NULL;
    B_TRY(litryn_allocate(h->allocator, count * sizeof(*entries), _Alignof(litryn_zip_entry),
                          (void **)&entries));
    const litryn_native_html_file *from = h->files.data;
    for (size_t i = 0; i < count; ++i)
    {
        entries[i] = (litryn_zip_entry){i ? from[i].path : "index.html", from[i].bytes.data,
                                        from[i].bytes.length};
    }
    const size_t was = out->length;
    litryn_result r = litryn_zip_store(entries, count, out);
    if (r == LITRYN_OK && out->length - was > limit)
    {
        out->length = was;
        r = LITRYN_ERROR_LIMIT;
    }
    litryn_deallocate(h->allocator, entries, count * sizeof(*entries), _Alignof(litryn_zip_entry));
    return r;
}
