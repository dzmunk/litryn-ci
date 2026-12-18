#include "native_semantics.h"
#include "authored_value.h"
#include "chunk_driver.h"
#include "native_page_targets.h"
#include "text_svg.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

typedef litryn_native_paragraph_edit paragraph_edit;

/* An object in its line's alternative text, appended to `bytes`: its own `alt:` when it is a
 * group, an image or an artwork's use, its picture's in a margin figure, a visual Lua made's;
 * nothing when it has none. Its mapping's context is its own. */
static litryn_result in_text_alt(const litryn_source *source, litryn_source_id id,
                                 const litryn_authored_result *authored,
                                 const litryn_typography_result *typography, size_t context,
                                 litryn_vector *bytes)
{
    const litryn_typography_context *c = litryn_typography_context_at(typography, context);
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT ||
        c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE)
    {
        return c->semantic_text_length
                   ? litryn_vector_append(bytes, litryn_typography_semantic_text(typography, c),
                                          c->semantic_text_length)
                   : LITRYN_OK;
    }
    if (c->identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(c->owner))
    {
        return LITRYN_OK;
    }
    /* Its context is its own construct: a group, an image or an artwork's use holds its `alt:`,
     * a figure in a margin its picture. */
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, c->owner, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, c->owner, &construct));
    litryn_authored_handle visual = c->owner;
    if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
    {
        TRY(litryn_semantic_figure_visual(authored, c->owner, &visual));
    }
    litryn_authored_handle alt = litryn_authored_handle_null();
    if (litryn_authored_handle_is_valid(visual))
    {
        TRY(litryn_semantic_option_value(source, id, authored, visual, "alt", &alt));
    }
    if (!litryn_authored_handle_is_valid(alt))
    {
        return LITRYN_OK;
    }
    const size_t at = bytes->length;
    size_t read = 0;
    bool valid = false;
    TRY(litryn_authored_decode_string(source, id, authored, alt, NULL, bytes, &read, &valid));
    bytes->length = valid ? bytes->length : at;
    return LITRYN_OK;
}

/* A generated footnote's key in a story path and its Note, never a context's index (one of those
 * names the Note of a generated element otherwise), from its context's `note`; SIZE_MAX for an
 * authored one's. */
static size_t note_key(const litryn_typography_context *c)
{
    return c->note ? SIZE_MAX - 1 - c->note : SIZE_MAX;
}

/* The list and item constructs a paragraph sits in, outermost first, and its figure and caption. */
#define STORY_PATH (2 * LITRYN_SEMANTIC_MAX_LIST_DEPTH + 14)

typedef struct story_path
{
    /* Lists and items, the \\quote blocks around them and the table a paragraph is in (its table,
     * section, row and cell), outermost first. */
    litryn_authored_handle nodes[STORY_PATH];
    /* Its context, when built by a call; a table level's identity (table_level). */
    size_t generated[STORY_PATH];
    bool items[STORY_PATH];
    bool quotes[STORY_PATH];
    size_t contexts[STORY_PATH];     /* Each level's own context, while the path is built. */
    unsigned char roles[STORY_PATH]; /* A table level's litryn_text_svg_role, else zero. */
    unsigned row_spans[STORY_PATH];  /* A cell's rows and columns spanned. */
    unsigned column_spans[STORY_PATH];
    size_t depth;
    litryn_authored_handle figure;
    size_t generated_figure;
    bool caption;
} story_path;

/* A table level's identity in a path, apart from every context index: its kind (0 table, 1 its
 * header, body or footer rows, 2 a row, 3 a cell) and what names it in the typography result. */
static size_t table_level(unsigned kind, size_t id)
{
    return SIZE_MAX / 2 + id * 4 + kind;
}

static litryn_result path_levels(const litryn_typography_result *typography,
                                 const litryn_authored_result *authored, size_t context,
                                 story_path *out)
{
    *out = (story_path){.figure = litryn_authored_handle_null(), .generated_figure = SIZE_MAX};
    const size_t capacity = sizeof(out->nodes) / sizeof(out->nodes[0]) - 4;
    const size_t paragraph = context;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_typography_context *c = litryn_typography_context_at(typography, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if ((c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_LIST ||
             c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_ITEM) &&
            out->depth < capacity)
        {
            out->nodes[out->depth] = litryn_authored_handle_null();
            out->generated[out->depth] = context;
            out->quotes[out->depth] = false;
            out->contexts[out->depth] = context;
            out->items[out->depth++] = c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_ITEM;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_QUOTE && out->depth < capacity)
        {
            const bool made = c->identity.domain != LITRYN_FLOW_AUTHORED;
            out->nodes[out->depth] = made ? litryn_authored_handle_null() : c->owner;
            out->generated[out->depth] = made ? context : SIZE_MAX;
            out->items[out->depth] = false;
            out->contexts[out->depth] = context;
            out->quotes[out->depth++] = true;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE && out->depth < capacity)
        {
            /* A footnote's paragraphs read in its Note (LANGUAGE §7: tags from structure); a
             * generated one's by its mark's key, as its mark's Note was made (note_key). */
            const bool made = c->identity.domain != LITRYN_FLOW_AUTHORED;
            out->nodes[out->depth] = made ? litryn_authored_handle_null() : c->owner;
            out->generated[out->depth] = !made ? SIZE_MAX : c->note ? note_key(c) : context;
            out->items[out->depth] = out->quotes[out->depth] = false;
            out->contexts[out->depth] = context;
            out->roles[out->depth++] = LITRYN_TEXT_SVG_ROLE_NOTE;
        }
        out->caption |= c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE ||
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT)
        {
            out->generated_figure = context;
        }
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_node_info info;
            TRY(litryn_authored_result_node(authored, c->owner, &info));
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                litryn_authored_construct_info construct;
                TRY(litryn_authored_result_construct(authored, c->owner, &construct));
                const litryn_authored_core_form form = construct.core_form;
                if ((form == LITRYN_AUTHORED_CORE_LIST || form == LITRYN_AUTHORED_CORE_ITEM) &&
                    out->depth < capacity)
                {
                    out->nodes[out->depth] = c->owner;
                    out->generated[out->depth] = SIZE_MAX;
                    out->quotes[out->depth] = false;
                    out->contexts[out->depth] = context;
                    out->items[out->depth++] = form == LITRYN_AUTHORED_CORE_ITEM;
                }
                out->caption |= form == LITRYN_AUTHORED_CORE_CAPTION;
                if (form == LITRYN_AUTHORED_CORE_FIGURE)
                {
                    out->figure = c->owner;
                }
            }
        }
        context = c->parent;
    }
    for (size_t i = 0; i < out->depth / 2; ++i)
    {
        const litryn_authored_handle node = out->nodes[i];
        const bool item = out->items[i];
        const bool quote = out->quotes[i];
        const size_t generated = out->generated[i];
        out->nodes[i] = out->nodes[out->depth - 1 - i];
        out->items[i] = out->items[out->depth - 1 - i];
        out->quotes[i] = out->quotes[out->depth - 1 - i];
        out->quotes[out->depth - 1 - i] = quote;
        out->generated[i] = out->generated[out->depth - 1 - i];
        out->generated[out->depth - 1 - i] = generated;
        out->nodes[out->depth - 1 - i] = node;
        out->items[out->depth - 1 - i] = item;
        const size_t own = out->contexts[i];
        out->contexts[i] = out->contexts[out->depth - 1 - i];
        out->contexts[out->depth - 1 - i] = own;
        const unsigned char role = out->roles[i];
        out->roles[i] = out->roles[out->depth - 1 - i];
        out->roles[out->depth - 1 - i] = role;
    }
    /* A table's levels (LANGUAGE §8) stand inside the levels around the table and around
     * those inside its cell: the table, then for a cell's paragraph its header, body or footer
     * rows, its row and its cell, a cell taking its spans; a caption's only the table. */
    const litryn_typography_table_place place = litryn_typography_context_table(
        typography, litryn_typography_context_at(typography, paragraph));
    if (!place.table)
    {
        return LITRYN_OK;
    }
    const litryn_table *table = litryn_typography_table_at(typography, place.table - 1);
    const litryn_table_part *row =
        place.row ? litryn_typography_table_part_at(typography, place.row) : NULL;
    const litryn_table_part *cell =
        place.cell ? litryn_typography_table_part_at(typography, place.cell) : NULL;
    if (!table || (place.row && (!row || place.ordinal >= row->cells)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t at = 0;
    while (at < out->depth &&
           !litryn_typography_context_table(
                typography, litryn_typography_context_at(typography, out->contexts[at]))
                .table)
    {
        ++at;
    }
    const size_t levels = place.row ? 4 : 1;
    for (size_t k = out->depth; k-- > at;)
    {
        out->nodes[k + levels] = out->nodes[k];
        out->generated[k + levels] = out->generated[k];
        out->items[k + levels] = out->items[k];
        out->quotes[k + levels] = out->quotes[k];
        out->contexts[k + levels] = out->contexts[k];
        out->roles[k + levels] = out->roles[k];
    }
    const unsigned section = row && row->header ? 0 : row && row->footer ? 2 : 1;

    const struct
    {
        unsigned char role;
        size_t identity;
    } inserted[4] = {
        {LITRYN_TEXT_SVG_ROLE_TABLE, table_level(0, place.table)},
        {(unsigned char)(LITRYN_TEXT_SVG_ROLE_THEAD + section),
         table_level(1, place.table * 3 + section)},
        {LITRYN_TEXT_SVG_ROLE_TR, table_level(2, place.row)},
        {(unsigned char)(row && row->header ? LITRYN_TEXT_SVG_ROLE_TH : LITRYN_TEXT_SVG_ROLE_TD),
         table_level(3, row ? row->first_cell + place.ordinal : 0)},
    };

    for (size_t k = 0; k < levels; ++k)
    {
        out->nodes[at + k] = litryn_authored_handle_null();
        out->generated[at + k] = inserted[k].identity;
        out->items[at + k] = out->quotes[at + k] = false;
        out->contexts[at + k] = paragraph;
        out->roles[at + k] = inserted[k].role;
        out->row_spans[at + k] = k == 3 && cell ? cell->row_span : 0;
        out->column_spans[at + k] =
            k == 3 ? litryn_typography_row_cells(typography, row)[place.ordinal].span : 0;
    }
    out->depth += levels;
    return LITRYN_OK;
}

/* The levels a paragraph reads in. A footnote's paragraphs read in its Note, wherever the note was
 * written: the lists, quotes, table and figure around its \\footnote are its mark's paragraph's. */
static litryn_result paragraph_path(const litryn_typography_result *typography,
                                    const litryn_authored_result *authored, size_t context,
                                    story_path *out)
{
    TRY(path_levels(typography, authored, context, out));
    size_t note = SIZE_MAX;
    for (size_t k = 0; k < out->depth; ++k)
    {
        note = out->roles[k] == LITRYN_TEXT_SVG_ROLE_NOTE ? k : note;
    }
    if (note == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    for (size_t k = note; k < out->depth; ++k)
    {
        out->nodes[k - note] = out->nodes[k];
        out->generated[k - note] = out->generated[k];
        out->items[k - note] = out->items[k];
        out->quotes[k - note] = out->quotes[k];
        out->contexts[k - note] = out->contexts[k];
        out->roles[k - note] = out->roles[k];
        out->row_spans[k - note] = out->row_spans[k];
        out->column_spans[k - note] = out->column_spans[k];
    }
    out->depth -= note;
    out->figure = litryn_authored_handle_null();
    out->generated_figure = SIZE_MAX;
    out->caption = false;
    return LITRYN_OK;
}

static litryn_result add_tag(litryn_native_presentation *p, litryn_text_svg_role role,
                             unsigned level, size_t parent, size_t *out)
{
    const litryn_native_tag tag = {
        .role = (unsigned char)role, .level = (unsigned char)level, .parent = parent};
    *out = p->tags.length;
    return litryn_vector_append(&p->tags, &tag, 1);
}

/* A heading's plain text, its bookmark's title (LANGUAGE §7; §12 "Scripts in prose": bookmarks
 * read the plain characters), appended to semantic_bytes: its paragraph's logical text, its number
 * too, with each maths object as the TeX it is written in, any other object and a note's mark left
 * out, soft hyphens and invisible joiners dropped, and each run of white space one space, trimmed.
 * An empty heading, its number alone, has none (LANGUAGE "Empty blocks"). */
static litryn_result heading_title(litryn_native_presentation *p,
                                   const litryn_text_itemization_view *items,
                                   const litryn_authored_result *authored, size_t paragraph,
                                   size_t *offset, size_t *length)
{
    const litryn_text_paragraph *q = &items->paragraphs[paragraph];
    *offset = p->semantic_bytes.length;
    *length = 0;
    if (q->transient)
    {
        return LITRYN_OK;
    }
    bool space = true; /* White space before any text is dropped. */
    size_t mapping_at = paragraph;
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        litryn_authored_handle note;
        size_t note_generated;
        TRY(litryn_native_enclosing(
            items->typography, authored, m.context, LITRYN_AUTHORED_CORE_NOTE,
            LITRYN_AUTHORED_CORE_NOTE, LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK,
            LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK, &note, &note_generated));
        if (!m.logical_length || litryn_authored_handle_is_valid(note) ||
            note_generated != SIZE_MAX || m.logical_start + m.logical_length > items->utf8_length)
        {
            continue;
        }
        const size_t end = m.logical_start + m.logical_length;
        size_t o = litryn_text_object_from(items, m.logical_start);
        for (size_t at = m.logical_start; at < end;)
        {
            if (o < items->object_count && items->objects[o].logical_start == at)
            {
                const litryn_text_object *object = &items->objects[o++];
                if (object->math && object->math_length)
                {
                    TRY(litryn_vector_append(&p->semantic_bytes,
                                             items->math_bytes + object->math_start,
                                             object->math_length));
                    space = false;
                }
                at += litryn_text_object_length(object);
                continue;
            }
            const unsigned char *b = items->utf8 + at;
            const size_t left = end - at;
            static const char *const invisible[] = {"\xc2\xad", "\xe2\x80\x8b", "\xe2\x81\xa0",
                                                    "\xef\xbb\xbf"};
            size_t skip = 0;
            for (size_t k = 0; k < sizeof(invisible) / sizeof(invisible[0]) && !skip; ++k)
            {
                const size_t n = strlen(invisible[k]);
                skip = left >= n && !memcmp(b, invisible[k], n) ? n : 0;
            }
            const bool separator =
                left >= 3 && b[0] == 0xe2 && b[1] == 0x80 && (b[2] == 0xa8 || b[2] == 0xa9);
            if (skip)
            {
                at += skip;
            }
            else if (*b <= 0x20 || *b == 0x7f || separator)
            {
                if (!space)
                {
                    TRY(litryn_vector_append(&p->semantic_bytes, " ", 1));
                }
                space = true;
                at += separator ? 3 : 1;
            }
            else
            {
                TRY(litryn_vector_append(&p->semantic_bytes, b, 1));
                space = false;
                ++at;
            }
        }
    }
    *length = p->semantic_bytes.length - *offset;
    if (*length && space)
    {
        --*length; /* The space after its last word. */
        --p->semantic_bytes.length;
    }
    return LITRYN_OK;
}

/* The language a context resolved, kept once per run of equal values. */
static litryn_result keep_language(litryn_native_presentation *p,
                                   const litryn_typography_result *typography,
                                   const litryn_typography_context *context, size_t *offset,
                                   size_t *length)
{
    const char *text = NULL;
    TRY(litryn_typography_get_text(typography, context->values->language, &text));
    const size_t size = context->values->language.length;
    if (*length == size && size &&
        !memcmp((const unsigned char *)p->semantic_bytes.data + *offset, text, size))
    {
        return LITRYN_OK;
    }
    *offset = p->semantic_bytes.length;
    *length = size;
    return litryn_vector_append(&p->semantic_bytes, text, size);
}

/* A footnote's Note, made where its mark is read (collect_semantics), in mark order. */
typedef struct note_place
{
    litryn_authored_handle owner;
    size_t generated;
    size_t tag, label;
} note_place;

/* A structure a paragraph reads in (collect_semantics): its node, its tag and, for a list item,
 * its body's tag once one is made; a footnote's Note. */
typedef struct semantic_level
{
    size_t generated, tag, body;
    litryn_authored_handle node;
    bool item, note;
} semantic_level;

/* The levels and language bytes one paragraph's semantic lists hand the next at most
 * (semantic_handed): a paragraph reading in more, or in a longer language tag, is never made
 * alone. */
#define SEMANTIC_LEVELS 6u
#define SEMANTIC_LANGUAGE 48u

/* What one paragraph's semantic lists hand the next, the chunk driver's prefix value: the
 * structure left open, the figure being read, the language a tag reads (its offset, and its bytes,
 * which an earlier paragraph wrote) and the next note whose body is read. Written over zeros, so
 * two equal ones are equal byte for byte. */
typedef struct semantic_handed
{
    semantic_level open[SEMANTIC_LEVELS];
    size_t depth; /* SIZE_MAX: more than it holds. */
    size_t generated_figure, figure_tag;
    size_t language, language_length;
    size_t next_note;
    litryn_authored_handle figure;
    bool figure_by_caption;
    unsigned char language_bytes[SEMANTIC_LANGUAGE];
} semantic_handed;

/* The numbered spaces of the semantic lists' chunks (litryn_driver_chunk.count). Tags, bytes and
 * notes are numbered absolutely, as later paragraphs name them by number. */
enum
{
    SEMANTIC_TAGS,
    SEMANTIC_LINKS,
    SEMANTIC_SPANS,
    SEMANTIC_FORMULAS,
    SEMANTIC_BYTES,
    SEMANTIC_NOTES
};

/* collect_semantics as it reads a story's paragraphs in turn. */
typedef struct semantic_walk
{
    litryn_native_presentation *p;
    const litryn_text_itemization_view *items;
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id source_id;
    const litryn_semantic_index *index;
    semantic_level open[STORY_PATH];
    size_t depth;
    litryn_authored_handle figure;
    size_t generated_figure, figure_tag;
    bool figure_by_caption;
    size_t language, language_length;
    size_t next_note;
    /* The link the context last asked is in. */
    litryn_authored_handle held;
    size_t held_generated, held_context;
    /* Links and spans before these are another paragraph's: `crossed` when this one lengthens
     * one of them. */
    size_t first_link, first_span;
    bool crossed;
} semantic_walk;

/* Where a block at the walk's depth goes: the innermost item's body, made at first use, or the
 * innermost level; SIZE_MAX at the top. */
static litryn_result container(semantic_walk *w, size_t *out)
{
    *out = SIZE_MAX;
    if (!w->depth)
    {
        return LITRYN_OK;
    }
    semantic_level *in = &w->open[w->depth - 1];
    if (in->item && in->body == SIZE_MAX)
    {
        TRY(add_tag(w->p, LITRYN_TEXT_SVG_ROLE_LBODY, 0, in->tag, &in->body));
    }
    *out = in->item ? in->body : in->tag;
    return LITRYN_OK;
}

/* The label a paragraph's heading or figure (pass 0) or its list item or note (pass 1) carries,
 * each a numbered element a reference can name (LANGUAGE §8 "Numbered elements"), held in the
 * presentation's names: "" for none. */
static litryn_result paragraph_label(semantic_walk *w, const litryn_text_paragraph *q,
                                     unsigned pass, const char **out)
{
    const litryn_typography_result *typography = w->items->typography;
    litryn_authored_handle owner;
    size_t generated;
    TRY(litryn_native_enclosing(typography, w->authored, q->context,
                                pass ? LITRYN_AUTHORED_CORE_ITEM : LITRYN_AUTHORED_CORE_HEADING,
                                pass ? LITRYN_AUTHORED_CORE_NOTE : LITRYN_AUTHORED_CORE_FIGURE,
                                LITRYN_TYPOGRAPHY_SEMANTIC_HEADING,
                                LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE, &owner, &generated));
    const litryn_semantic_entry *entry = litryn_authored_handle_is_valid(owner) && w->index
                                             ? litryn_semantic_find_node(w->index, owner)
                                             : NULL;
    const char *named = entry ? entry->label : "";
    size_t length = strlen(named);
    if (!entry && generated != SIZE_MAX)
    {
        litryn_typography_context made;
        TRY(litryn_typography_get_context(typography, generated, &made));
        named = litryn_typography_semantic_label(typography, &made, &length);
    }
    return litryn_held_text_hold(&w->p->names, named, length, out);
}

/* Paragraph i's semantic lists (collect_semantics): its tags, links, spans, formulas and bytes,
 * the Notes its marks make, its own tag in paragraph_tags and its labels in paragraph_labels. */
static litryn_result semantic_paragraph(semantic_walk *w, size_t i)
{
    litryn_native_presentation *p = w->p;
    const litryn_text_itemization_view *items = w->items;
    const litryn_authored_result *authored = w->authored;
    const litryn_text_paragraph *q = &items->paragraphs[i];
    const litryn_typography_context *context =
        litryn_typography_context_at(items->typography, q->context);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    story_path path;
    TRY(paragraph_path(items->typography, authored, q->context, &path));
    if (!i)
    {
        /* The story's language: its outermost context below the baseline. */
        litryn_typography_context top = *context;
        while (top.parent != LITRYN_TYPOGRAPHY_NONE)
        {
            litryn_typography_context up;
            TRY(litryn_typography_get_context(items->typography, top.parent, &up));
            if (up.parent == LITRYN_TYPOGRAPHY_NONE)
            {
                break;
            }
            top = up;
        }
        TRY(keep_language(p, items->typography, &top, &p->language, &p->language_length));
    }
    size_t common = 0;
    while (common < w->depth && common < path.depth &&
           litryn_authored_handle_equal(w->open[common].node, path.nodes[common]) &&
           w->open[common].generated == path.generated[common])
    {
        ++common;
    }
    w->depth = common;
    for (size_t k = common; k < path.depth; ++k)
    {
        if (path.roles[k] == LITRYN_TEXT_SVG_ROLE_NOTE)
        {
            size_t note = SIZE_MAX;
            const note_place *made = p->semantic_notes.data;
            /* Bodies come in their marks' order: the next one first, else any. */
            if (w->next_note < p->semantic_notes.length &&
                litryn_authored_handle_equal(made[w->next_note].owner, path.nodes[k]) &&
                made[w->next_note].generated == path.generated[k])
            {
                note = made[w->next_note++].tag;
            }
            for (size_t n = p->semantic_notes.length; n-- > 0 && note == SIZE_MAX;)
            {
                if (litryn_authored_handle_equal(made[n].owner, path.nodes[k]) &&
                    made[n].generated == path.generated[k])
                {
                    note = made[n].tag;
                    w->next_note = n + 1 > w->next_note ? n + 1 : w->next_note;
                }
            }
            if (note == SIZE_MAX)
            {
                size_t parent = SIZE_MAX; /* No mark read: the note reads where it is set. */
                TRY(container(w, &parent));
                TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_NOTE, 0, parent, &note));
            }
            w->open[w->depth].node = path.nodes[k];
            w->open[w->depth].generated = path.generated[k];
            w->open[w->depth].tag = note;
            w->open[w->depth].body = SIZE_MAX;
            w->open[w->depth].item = false;
            w->open[w->depth++].note = true;
            continue;
        }
        size_t parent = SIZE_MAX;
        const bool table_part = path.roles[k] && path.roles[k] != LITRYN_TEXT_SVG_ROLE_TABLE;
        if (path.items[k] || table_part)
        {
            parent = w->depth ? w->open[w->depth - 1].tag : SIZE_MAX;
        }
        else
        {
            TRY(container(w, &parent));
        }
        size_t tag = SIZE_MAX;
        TRY(add_tag(p,
                    path.roles[k]    ? (litryn_text_svg_role)path.roles[k]
                    : path.items[k]  ? LITRYN_TEXT_SVG_ROLE_LI
                    : path.quotes[k] ? LITRYN_TEXT_SVG_ROLE_BLOCKQUOTE
                                     : LITRYN_TEXT_SVG_ROLE_L,
                    0, parent, &tag));
        litryn_native_tag *opened = (litryn_native_tag *)p->tags.data + tag;
        opened->row_span = path.row_spans[k];
        opened->column_span = path.column_spans[k];
        w->open[w->depth].node = path.nodes[k];
        w->open[w->depth].generated = path.generated[k];
        w->open[w->depth].tag = tag;
        w->open[w->depth].body = SIZE_MAX;
        w->open[w->depth].note = false;
        w->open[w->depth++].item = path.items[k];
    }
    size_t tag = SIZE_MAX;
    const bool text = q->kind == LITRYN_TEXT_PARAGRAPH_TEXT;
    /* A figure's tag opens at its first paragraph: its picture, or its caption when that is
     * written first, and the picture then shares it. */
    /* An authored figure is its node; a generated one (doc.figure) its context. */
    const bool figured =
        litryn_authored_handle_is_valid(path.figure) || path.generated_figure != SIZE_MAX;
    const bool same_figure = figured && litryn_authored_handle_equal(w->figure, path.figure) &&
                             w->generated_figure == path.generated_figure;
    const bool caption_first = text && path.caption && !q->object && figured && !same_figure;
    if ((q->object && !(same_figure && w->figure_by_caption)) || caption_first)
    {
        /* A figure whose alternative text is written as empty is decoration, as in HTML. Its
         * picture, the \\image or \\group in its body, holds it. */
        const litryn_authored_handle owner = q->object ? q->owner : path.figure;
        litryn_authored_handle alt = litryn_authored_handle_null();
        /* An object anchored in text with no \\figure (LANGUAGE §5) is its own picture:
         * a Figure when its alternative text says what it shows, else decoration. */
        bool anchored = false;
        if (litryn_authored_handle_is_valid(owner))
        {
            litryn_authored_handle visual = litryn_authored_handle_null();
            litryn_authored_node_info owner_node;
            TRY(litryn_authored_result_node(authored, owner, &owner_node));
            if (owner_node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                litryn_authored_construct_info construct;
                TRY(litryn_authored_result_construct(authored, owner, &construct));
                anchored = construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED;
            }
            if (anchored)
            {
                visual = owner;
            }
            else
            {
                TRY(litryn_semantic_figure_visual(authored, owner, &visual));
            }
            if (litryn_authored_handle_is_valid(visual))
            {
                TRY(litryn_semantic_option_value(w->source, w->source_id, authored, visual, "alt",
                                                 &alt));
            }
        }
        const size_t alt_start = p->semantic_bytes.length;
        bool has_alt = false;
        bool alt_stated = litryn_authored_handle_is_valid(alt);
        if (alt_stated)
        {
            size_t read = 0;
            TRY(litryn_authored_decode_string(w->source, w->source_id, authored, alt, NULL,
                                              &p->semantic_bytes, &read, &has_alt));
        }
        else if (path.generated_figure != SIZE_MAX)
        {
            litryn_typography_context made;
            TRY(litryn_typography_get_context(items->typography, path.generated_figure, &made));
            /* A visual Lua set in text is its own picture, as one written there is. */
            anchored = made.semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT;
            alt_stated = made.semantic_has_text;
            has_alt = made.semantic_has_text;
            if (made.semantic_text_length)
            {
                TRY(litryn_vector_append(&p->semantic_bytes,
                                         litryn_typography_semantic_text(items->typography, &made),
                                         made.semantic_text_length));
            }
        }
        const size_t alt_length = has_alt ? p->semantic_bytes.length - alt_start : 0;
        w->figure_tag = SIZE_MAX;
        w->figure = path.figure;
        w->generated_figure = path.generated_figure;
        w->figure_by_caption = caption_first;
        if ((!alt_stated && !anchored) || alt_length)
        {
            size_t parent = SIZE_MAX;
            TRY(container(w, &parent));
            size_t made = SIZE_MAX;
            TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_FIGURE, 0, parent, &made));
            litryn_native_tag *added = (litryn_native_tag *)p->tags.data + made;
            added->alt = alt_start;
            added->alt_length = alt_length;
            added->has_alt = alt_length != 0;
            /* Its picture reads after a caption written first, else before its caption
             * (litryn_text_svg_tag.key). */
            added->key = caption_first ? 1 : 0;
            w->figure_tag = made;
        }
    }
    if (q->object)
    {
        tag = w->figure_tag;
    }
    else if (text && q->list_marker && w->depth && w->open[w->depth - 1].note)
    {
        /* A footnote's number where it is set repeats its mark, which is its Note's Lbl. */
    }
    else if (text && q->list_marker && w->depth)
    {
        TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_LBL, 0, w->open[w->depth - 1].tag, &tag));
    }
    else if (text && path.caption)
    {
        size_t parent = SIZE_MAX;
        const bool in_figure = w->figure_tag != SIZE_MAX &&
                               litryn_authored_handle_equal(w->figure, path.figure) &&
                               w->generated_figure == path.generated_figure;
        if (in_figure)
        {
            parent = w->figure_tag;
        }
        else
        {
            TRY(container(w, &parent));
        }
        TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_CAPTION, 0, parent, &tag));
        if (in_figure)
        {
            /* Read where it is written: before its figure's picture or after it. */
            ((litryn_native_tag *)p->tags.data)[tag].key = w->figure_by_caption ? 0 : SIZE_MAX / 2;
        }
    }
    else if (text)
    {
        size_t parent = SIZE_MAX;
        TRY(container(w, &parent));
        TRY(add_tag(p,
                    q->heading_level ? LITRYN_TEXT_SVG_ROLE_H
                    : context->literal == LITRYN_TYPOGRAPHY_LITERAL_LISTING
                        ? LITRYN_TEXT_SVG_ROLE_CODE
                        : LITRYN_TEXT_SVG_ROLE_P,
                    q->heading_level, parent, &tag));
        /* The text after a block inside its paragraph (LANGUAGE §12). */
        ((litryn_native_tag *)p->tags.data)[tag].continues = q->continues && q->continues_lead;
        if (q->heading_level && !q->continues)
        {
            size_t title = 0;
            size_t title_length = 0;
            TRY(heading_title(p, items, authored, i, &title, &title_length));
            ((litryn_native_tag *)p->tags.data)[tag].title = title;
            ((litryn_native_tag *)p->tags.data)[tag].title_length = title_length;
        }
    }
    if (tag != SIZE_MAX)
    {
        TRY(keep_language(p, items->typography, context, &w->language, &w->language_length));
        litryn_native_tag *added = (litryn_native_tag *)p->tags.data + tag;
        added->language = w->language;
        added->language_length = w->language_length;
    }
    size_t mapping_at = i; /* Paragraph i's records are chunk i's. */
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        if (!m.logical_length)
        {
            continue;
        }
        if (m.context != w->held_context)
        {
            TRY(litryn_native_enclosing(
                items->typography, authored, m.context, LITRYN_AUTHORED_CORE_LINK,
                LITRYN_AUTHORED_CORE_REF, LITRYN_TYPOGRAPHY_SEMANTIC_LINK,
                LITRYN_TYPOGRAPHY_SEMANTIC_LINK, &w->held, &w->held_generated));
            w->held_context = m.context;
        }
        if (!litryn_authored_handle_is_valid(w->held) && w->held_generated == SIZE_MAX)
        {
            continue;
        }
        litryn_native_link *last =
            p->links.length ? (litryn_native_link *)p->links.data + p->links.length - 1 : NULL;
        const char *label = "";
        litryn_authored_handle url = litryn_authored_handle_null();
        const size_t uri = p->semantic_bytes.length;
        if (w->held_generated != SIZE_MAX)
        {
            litryn_typography_context made;
            TRY(litryn_typography_get_context(items->typography, w->held_generated, &made));
            size_t length = 0;
            const char *named = litryn_typography_semantic_label(items->typography, &made, &length);
            TRY(litryn_held_text_hold(&p->names, named, length, &label));
            if (!label[0] && made.semantic_text_length)
            {
                TRY(litryn_vector_append(&p->semantic_bytes,
                                         litryn_typography_semantic_text(items->typography, &made),
                                         made.semantic_text_length));
            }
        }
        else
        {
            TRY(litryn_semantic_target_label(w->source, w->source_id, authored, w->held, &p->names,
                                             &label));
            /* A target written as a string is the address. */
            TRY(litryn_semantic_option_value(w->source, w->source_id, authored, w->held, "target",
                                             &url));
        }
        if (!label[0] && litryn_authored_handle_is_valid(url))
        {
            litryn_authored_node_info target;
            TRY(litryn_authored_result_node(authored, url, &target));
            if (target.kind != LITRYN_AUTHORED_STRING_LITERAL)
            {
                p->semantic_bytes.length = uri;
                continue; /* A running head's heading kind: it leads nowhere. */
            }
            bool valid = false;
            size_t read = 0;
            TRY(litryn_authored_decode_string(w->source, w->source_id, authored, url, NULL,
                                              &p->semantic_bytes, &read, &valid));
            if (!valid)
            {
                p->semantic_bytes.length = uri;
                continue;
            }
        }
        const size_t uri_length = p->semantic_bytes.length - uri;
        /* The same target directly after is the same link, across styled runs and spaces. */
        const bool same =
            last && last->logical_start + last->logical_length == m.logical_start &&
            !strcmp(last->label, label) && last->uri_length == uri_length &&
            (!uri_length ||
             !memcmp((const unsigned char *)p->semantic_bytes.data + last->uri,
                     (const unsigned char *)p->semantic_bytes.data + uri, uri_length));
        if (same)
        {
            w->crossed |= p->links.length - 1 < w->first_link;
            last->logical_length += m.logical_length;
            p->semantic_bytes.length = uri;
            continue;
        }
        size_t link_tag = SIZE_MAX;
        if (tag != SIZE_MAX)
        {
            TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_LINK, 0, tag, &link_tag));
            ((litryn_native_tag *)p->tags.data)[link_tag].key = m.logical_start;
        }
        litryn_native_link link = {.tag = link_tag,
                                   .logical_start = m.logical_start,
                                   .logical_length = m.logical_length,
                                   .uri = uri,
                                   .uri_length = uri_length};
        link.label = label;
        TRY(litryn_vector_append(&p->links, &link, 1));
    }
    /* Within its text (LANGUAGE §7: tags from structure, in reading order): a footnote's
     * mark is its Note's Lbl, the Note read there with its paragraphs, and a run in another
     * language than its paragraph's is a Span with its /Lang, each inside the link it is
     * written in. */
    mapping_at = i;
    for (size_t j = q->first_mapping; tag != SIZE_MAX && j < q->first_mapping + q->mapping_count;
         ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        const litryn_typography_context *c =
            litryn_typography_context_at(items->typography, m.context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!m.logical_length)
        {
            continue;
        }
        size_t parent = tag;
        const litryn_native_link *made = p->links.data;
        for (size_t k = p->links.length; k-- > 0 && made[k].logical_start >= q->logical_start;)
        {
            if (made[k].tag != SIZE_MAX && made[k].logical_start <= m.logical_start &&
                m.logical_start < made[k].logical_start + made[k].logical_length)
            {
                parent = made[k].tag;
                break;
            }
        }
        litryn_native_span *last =
            p->spans.length ? (litryn_native_span *)p->spans.data + p->spans.length - 1 : NULL;
        const bool after = last && last->logical_start + last->logical_length == m.logical_start;
        /* An object in its line with alternative text (LANGUAGE §5) is a Figure read where
         * it stands, its picture and its U+FFFC its marked content; with none, or an empty
         * one, it is its paragraph's content. */
        const litryn_text_object *in_text = litryn_text_object_at(items, m.logical_start);
        if (in_text && !in_text->math)
        {
            const size_t alt_start = p->semantic_bytes.length;
            TRY(in_text_alt(w->source, w->source_id, authored, items->typography, m.context,
                            &p->semantic_bytes));
            const size_t alt_length = p->semantic_bytes.length - alt_start;
            if (alt_length)
            {
                size_t picture_tag = SIZE_MAX;
                TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_FIGURE, 0, parent, &picture_tag));
                litryn_native_tag *added = (litryn_native_tag *)p->tags.data + picture_tag;
                added->key = m.logical_start;
                added->alt = alt_start;
                added->alt_length = alt_length;
                added->has_alt = true;
                const litryn_native_span picture = {picture_tag, m.logical_start,
                                                    litryn_text_object_length(in_text)};
                TRY(litryn_vector_append(&p->spans, &picture, 1));
                continue;
            }
        }
        litryn_native_tag *tags = p->tags.data;
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK)
        {
            const note_place *placed =
                p->semantic_notes.length
                    ? (const note_place *)p->semantic_notes.data + p->semantic_notes.length - 1
                    : NULL;
            if (placed && after && last->tag == placed->label &&
                litryn_authored_handle_equal(placed->owner, c->owner) &&
                placed->generated == note_key(c))
            {
                w->crossed |= p->spans.length - 1 < w->first_span;
                last->logical_length += m.logical_length; /* One mark of several runs. */
                continue;
            }
            note_place note = {c->owner, note_key(c), SIZE_MAX, SIZE_MAX};
            TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_NOTE, 0, parent, &note.tag));
            ((litryn_native_tag *)p->tags.data)[note.tag].key = m.logical_start;
            TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_LBL, 0, note.tag, &note.label));
            TRY(litryn_vector_append(&p->semantic_notes, &note, 1));
            const litryn_native_span mark = {note.label, m.logical_start, m.logical_length};
            TRY(litryn_vector_append(&p->spans, &mark, 1));
            continue;
        }
        const char *own = NULL;
        TRY(litryn_typography_get_text(items->typography, c->values->language, &own));
        const size_t own_length = c->values->language.length;
        const unsigned char *bytes = p->semantic_bytes.data;
        if (!own_length ||
            (own_length == w->language_length && !memcmp(bytes + w->language, own, own_length)))
        {
            continue;
        }
        if (after && tags[last->tag].role == LITRYN_TEXT_SVG_ROLE_SPAN &&
            tags[last->tag].parent == parent && tags[last->tag].language_length == own_length &&
            !memcmp(bytes + tags[last->tag].language, own, own_length))
        {
            w->crossed |= p->spans.length - 1 < w->first_span;
            last->logical_length += m.logical_length;
            continue;
        }
        size_t span = SIZE_MAX;
        TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_SPAN, 0, parent, &span));
        const size_t at = p->semantic_bytes.length;
        TRY(litryn_vector_append(&p->semantic_bytes, own, own_length));
        litryn_native_tag *added = (litryn_native_tag *)p->tags.data + span;
        added->key = m.logical_start;
        added->language = at;
        added->language_length = own_length;
        const litryn_native_span run = {span, m.logical_start, m.logical_length};
        TRY(litryn_vector_append(&p->spans, &run, 1));
    }
    /* Maths (LANGUAGE §12): each object a Formula among its paragraph's text, inside the
     * link it is written in, its TeX source its alternative text and what it reads as. */
    for (size_t o = litryn_text_object_from(items, q->logical_start);
         tag != SIZE_MAX && o < items->object_count &&
         items->objects[o].logical_start < q->logical_start + q->logical_length;
         ++o)
    {
        const litryn_text_object *object = &items->objects[o];
        if (!object->math)
        {
            continue;
        }
        size_t parent = tag;
        const litryn_native_link *made = p->links.data;
        for (size_t k = p->links.length; k-- > 0 && made[k].logical_start >= q->logical_start;)
        {
            if (made[k].tag != SIZE_MAX && made[k].logical_start <= object->logical_start &&
                object->logical_start < made[k].logical_start + made[k].logical_length)
            {
                parent = made[k].tag;
                break;
            }
        }
        /* A Span is inside its link: a formula in one reads inside it. */
        const litryn_native_span *runs = p->spans.data;
        for (size_t k = p->spans.length; k-- > 0 && runs[k].logical_start >= q->logical_start;)
        {
            if (((const litryn_native_tag *)p->tags.data)[runs[k].tag].role ==
                    LITRYN_TEXT_SVG_ROLE_SPAN &&
                runs[k].logical_start <= object->logical_start &&
                object->logical_start < runs[k].logical_start + runs[k].logical_length)
            {
                parent = runs[k].tag;
                break;
            }
        }
        size_t formula_tag = SIZE_MAX;
        TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_FORMULA, 0, parent, &formula_tag));
        const size_t notation = p->semantic_bytes.length;
        if (object->math_length)
        {
            TRY(litryn_vector_append(&p->semantic_bytes, items->math_bytes + object->math_start,
                                     object->math_length));
        }
        litryn_native_tag *added = (litryn_native_tag *)p->tags.data + formula_tag;
        added->key = object->logical_start;
        added->alt = notation;
        added->alt_length = object->math_length;
        added->has_alt = true;
        const litryn_native_formula formula = {.tag = formula_tag,
                                               .logical_start = object->logical_start,
                                               .logical_length = litryn_text_object_length(object),
                                               .text = notation,
                                               .text_length = object->math_length,
                                               .display = object->display};
        TRY(litryn_vector_append(&p->formulas, &formula, 1));
    }
    TRY(litryn_vector_append(&p->paragraph_tags, &tag, 1));
    const char *labels[2] = {"", ""};
    TRY(paragraph_label(w, q, 0, &labels[0]));
    TRY(paragraph_label(w, q, 1, &labels[1]));
    TRY(litryn_vector_append(&p->paragraph_labels, labels, 2));
    ++p->semantic_paragraphs;
    return LITRYN_OK;
}

/* What the walk hands the next paragraph. */
static void semantic_hand(const semantic_walk *w, semantic_handed *out)
{
    memset(out, 0, sizeof(*out));
    const bool held = w->depth <= SEMANTIC_LEVELS && w->language_length <= SEMANTIC_LANGUAGE;
    out->depth = held ? w->depth : SIZE_MAX;
    for (size_t k = 0; held && k < w->depth; ++k)
    {
        out->open[k].generated = w->open[k].generated;
        out->open[k].tag = w->open[k].tag;
        out->open[k].body = w->open[k].body;
        out->open[k].node = w->open[k].node;
        out->open[k].item = w->open[k].item;
        out->open[k].note = w->open[k].note;
    }
    out->generated_figure = w->generated_figure;
    out->figure_tag = w->figure_tag;
    out->language = w->language;
    out->language_length = w->language_length;
    out->next_note = w->next_note;
    out->figure = w->figure;
    out->figure_by_caption = w->figure_by_caption;
    if (held && w->language_length)
    {
        memcpy(out->language_bytes, (const unsigned char *)w->p->semantic_bytes.data + w->language,
               w->language_length);
    }
}

/* The walk as `prefix` (a semantic_handed, as the driver holds it: unaligned) hands it on, over
 * the lists made so far: false when it holds less than was handed. */
static bool semantic_resume(semantic_walk *w, const void *prefix)
{
    semantic_handed handed;
    memcpy(&handed, prefix, sizeof(handed));
    const semantic_handed *in = &handed;
    if (in->depth == SIZE_MAX || in->language > w->p->semantic_bytes.length ||
        in->language_length > w->p->semantic_bytes.length - in->language ||
        (in->language_length &&
         memcmp((const unsigned char *)w->p->semantic_bytes.data + in->language, in->language_bytes,
                in->language_length)))
    {
        return false;
    }
    for (size_t k = 0; k < in->depth; ++k)
    {
        w->open[k] = in->open[k];
    }
    w->depth = in->depth;
    w->generated_figure = in->generated_figure;
    w->figure_tag = in->figure_tag;
    w->language = in->language;
    w->language_length = in->language_length;
    w->next_note = in->next_note;
    w->figure = in->figure;
    w->figure_by_caption = in->figure_by_caption;
    return true;
}

/* The lists' lengths in each space. */
static void semantic_lengths(const litryn_native_presentation *p, size_t out[LITRYN_DRIVER_SPACES])
{
    out[SEMANTIC_TAGS] = p->tags.length;
    out[SEMANTIC_LINKS] = p->links.length;
    out[SEMANTIC_SPANS] = p->spans.length;
    out[SEMANTIC_FORMULAS] = p->formulas.length;
    out[SEMANTIC_BYTES] = p->semantic_bytes.length;
    out[SEMANTIC_NOTES] = p->semantic_notes.length;
}

/* A chunk of the lists as built, known by realization chunk `c`'s identities. */
static litryn_result semantic_chunk(litryn_driver_build *build, const litryn_driver_chunk *c,
                                    const size_t count[LITRYN_DRIVER_SPACES], const void *handed)
{
    if (!c->identity_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_driver_build_chunk(build, c->identity, count, handed));
    for (size_t k = 1; k < c->identity_count; ++k)
    {
        TRY(litryn_driver_build_identity(build, c->identities[k - 1]));
    }
    return LITRYN_OK;
}

/* The story's semantic lists read from its first paragraph, each paragraph a chunk of
 * `realized`'s identities, the sequence made in `a` (none when NULL, or `a` none). */
static litryn_result semantics_whole(semantic_walk *w, litryn_allocator a,
                                     const litryn_driver_sequence *realized)
{
    litryn_native_presentation *p = w->p;
    const size_t paragraphs = w->items->paragraph_count;
    const size_t chunks = realized ? litryn_driver_sequence_count(realized) : 0;
    const bool chunked = realized && a.allocate && chunks == paragraphs + 1;
    TRY(litryn_vector_reserve(&p->paragraph_tags, paragraphs));
    TRY(litryn_vector_reserve(&p->paragraph_labels, 2 * paragraphs));
    semantic_handed handed;
    semantic_hand(w, &handed);
    litryn_driver_build build = {0};
    litryn_driver_cursor at = {0};
    if (chunked)
    {
        TRY(litryn_driver_cursor_begin(realized, 0, &at));
        TRY(litryn_driver_build_init(&build, a, sizeof(handed), &handed));
    }
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < (chunked ? chunks : paragraphs); ++i)
    {
        size_t before[LITRYN_DRIVER_SPACES] = {0};
        semantic_lengths(p, before);
        s = i < paragraphs ? semantic_paragraph(w, i) : LITRYN_OK;
        if (s != LITRYN_OK || !chunked)
        {
            continue;
        }
        size_t count[LITRYN_DRIVER_SPACES] = {0};
        semantic_lengths(p, count);
        for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
        {
            count[k] -= before[k];
        }
        semantic_hand(w, &handed);
        litryn_driver_chunk c;
        s = litryn_driver_cursor_chunk(&at, &c) ? semantic_chunk(&build, &c, count, &handed)
                                                : LITRYN_ERROR_INVALID_ARGUMENT;
        litryn_driver_cursor_next(&at);
    }
    if (s == LITRYN_OK && chunked)
    {
        litryn_driver_sequence *made = NULL;
        s = litryn_driver_build_commit(&build, &made);
        p->semantic_chunks = made;
    }
    litryn_driver_build_destroy(&build);
    return s;
}

/* The last capture's lists as a later capture's are made from them (semantics_driven,
 * semantics_range), and what the new lists hold so far. */
typedef struct semantic_stage
{
    semantic_walk *w;
    const litryn_native_presentation *was;
    const litryn_driver_sequence *last; /* The last lists' chunks, last_count of them. */
    size_t last_count;
    /* The realization's chunks, whose identities the chunks made again are known by (as many). */
    const litryn_driver_sequence *realized;
    semantic_handed initial; /* What the first chunk is handed. */
    const litryn_text_paragraph *was_paragraphs;
    size_t done; /* Chunks the new lists hold. */
    bool first;  /* The first paragraph read again: the story's language with it. */
    /* Paragraphs read again in place of others (semantics_range): their Notes paired as a whole
     * once they are read, and the last result's handles in what is taken not this one's. */
    bool ranged;
    /* What the paragraph read last (semantic_again) hands on, and its counts. */
    semantic_handed handed;
    size_t count[LITRYN_DRIVER_SPACES];
} semantic_stage;

/* Elements [first, end) of `from` appended to `to`: none taken from a list that holds no array. */
static litryn_result append_range(litryn_vector *to, const litryn_vector *from, size_t first,
                                  size_t end)
{
    if (first == end)
    {
        return LITRYN_OK;
    }
    return litryn_vector_append(to, (const unsigned char *)from->data + first * from->element_size,
                                end - first);
}

/* The bases of the last lists' chunk i (their totals past the last). */
static litryn_result last_bases(const semantic_stage *st, size_t i,
                                size_t out[LITRYN_DRIVER_SPACES])
{
    if (i == st->last_count)
    {
        litryn_driver_sequence_totals(st->last, out);
        return LITRYN_OK;
    }
    litryn_driver_chunk c;
    TRY(litryn_driver_sequence_chunk(st->last, i, &c));
    memcpy(out, c.base, sizeof(c.base));
    return LITRYN_OK;
}

/* What the last lists handed into their chunk i. */
static litryn_result last_handed(const semantic_stage *st, size_t i, semantic_handed *out)
{
    if (!i)
    {
        *out = st->initial;
        return LITRYN_OK;
    }
    litryn_driver_chunk c;
    TRY(litryn_driver_sequence_chunk(st->last, i - 1, &c));
    memcpy(out, c.prefix, sizeof(*out));
    return LITRYN_OK;
}

/* How the last lists' tags and bytes are numbered past paragraphs read again in place of others
 * (semantics_range): those of the last lists' tags [tags_from, tags_to) and bytes [bytes_from,
 * bytes_to) became the new lists' [tags_from, tags_to + tags_grown) and so on; past them each
 * moved, before them each is the same. Of the replaced ones only the Notes and their Lbls the
 * paragraphs made (note_count of them from first_note on, in order, in the last lists and in
 * `notes`, the new lists' as they grow) and the language read past them (was_language, now
 * language) are named past them. */
typedef struct semantic_moved
{
    size_t tags_from, tags_to, tags_grown;
    size_t bytes_from, bytes_to, bytes_grown;
    size_t was_language, was_language_length, language;
    const note_place *was_notes;
    const litryn_vector *notes;
    size_t first_note, note_count;
} semantic_moved;

/* A tag of the last lists' as the new lists number it (semantic_moved): false when it was a
 * replaced one they do not name. */
static bool moved_tag(const semantic_moved *m, size_t *tag)
{
    if (!m || *tag == SIZE_MAX || *tag < m->tags_from)
    {
        return true;
    }
    if (*tag >= m->tags_to)
    {
        *tag += m->tags_grown; /* Modular: exact either way. */
        return true;
    }
    const note_place *now =
        m->note_count ? (const note_place *)m->notes->data + m->first_note : NULL;
    const note_place *was = m->note_count ? m->was_notes + m->first_note : NULL;
    for (size_t k = 0; k < m->note_count; ++k)
    {
        if (*tag == was[k].tag || *tag == was[k].label)
        {
            *tag = *tag == was[k].tag ? now[k].tag : now[k].label;
            return true;
        }
    }
    return false;
}

/* A byte run of the last lists' as the new lists place it (semantic_moved). A run of no bytes,
 * which names where the bytes ended as it was written, moves only past the range. */
static bool moved_bytes(const semantic_moved *m, size_t *offset, size_t length)
{
    if (!m || *offset < m->bytes_from || (!length && *offset < m->bytes_to))
    {
        return true;
    }
    if (*offset >= m->bytes_to)
    {
        *offset += m->bytes_grown; /* Modular: exact either way. */
        return true;
    }
    if (*offset == m->was_language && length == m->was_language_length)
    {
        *offset = m->language;
        return true;
    }
    return false;
}

/* Whether what a paragraph hands on names nothing of its result's own (authored handles, context
 * numbers): no structure left open and no figure being read. Only such a value compares with
 * another result's. */
static bool semantic_plain(const semantic_handed *h)
{
    return !h->depth && !litryn_authored_handle_is_valid(h->figure) &&
           h->generated_figure == SIZE_MAX;
}

/* Note `n`, made by new paragraph i's mark whose Lbl is spans [from, to)'s, owned as this capture's
 * contexts name it: false when no mark is there. */
static bool note_refreshed(const semantic_walk *w, size_t i, size_t from, size_t to, note_place *n)
{
    const litryn_native_span *spans = w->p->spans.data;
    size_t at = SIZE_MAX;
    for (size_t k = from; k < to && at == SIZE_MAX; ++k)
    {
        at = spans[k].tag == n->label ? spans[k].logical_start : SIZE_MAX;
    }
    const litryn_text_paragraph *q = &w->items->paragraphs[i];
    size_t mapping_at = i;
    for (size_t j = q->first_mapping; at != SIZE_MAX && j < q->first_mapping + q->mapping_count;
         ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(w->items, &mapping_at, j);
        const litryn_typography_context *c =
            litryn_typography_context_at(w->items->typography, m.context);
        if (m.logical_length && m.logical_start <= at && at < m.logical_start + m.logical_length)
        {
            if (!c || c->semantic != LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK)
            {
                return false;
            }
            n->owner = c->owner;
            n->generated = note_key(c);
            return true;
        }
    }
    return false;
}

/* Tag `tag`'s key, where a run of the text it names starts, moved by `moved` when the tag is one
 * of those taken from `first` on: false when it is not. */
static bool key_moved(litryn_native_presentation *p, size_t first, size_t tag, size_t moved)
{
    if (tag < first || tag >= p->tags.length)
    {
        return false;
    }
    ((litryn_native_tag *)p->tags.data)[tag].key += moved; /* Modular: exact either way. */
    return true;
}

/* Chunks [from, to) of the last capture's lists as the new lists' next ones: their records at the
 * numbers `m` gives them in the absolute spaces (NULL: the same), the rest appended, each logical
 * position moved by its paragraph's, and their tags' boxes unset (collect_semantics sets them from
 * the lines). False in *kept, with the lists in part taken, when one names what `m` does not. */
static litryn_result semantic_take(semantic_stage *st, size_t from, size_t to,
                                   const semantic_moved *m, bool *kept)
{
    semantic_walk *w = st->w;
    litryn_native_presentation *p = w->p;
    const litryn_native_presentation *was = st->was;
    *kept = true;
    if (from >= to)
    {
        return LITRYN_OK;
    }
    size_t lb[LITRYN_DRIVER_SPACES];
    size_t le[LITRYN_DRIVER_SPACES];
    TRY(last_bases(st, from, lb));
    TRY(last_bases(st, to, le));
    size_t tags_at = lb[SEMANTIC_TAGS];
    size_t bytes_at = lb[SEMANTIC_BYTES];
    if (m && (tags_at < m->tags_to || bytes_at < m->bytes_to))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Moved only past what was replaced. */
    }
    (void)moved_tag(m, &tags_at);
    (void)moved_bytes(m, &bytes_at, 1);
    if (p->tags.length != tags_at || p->semantic_bytes.length != bytes_at ||
        p->semantic_notes.length != lb[SEMANTIC_NOTES])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Taken only where the numbers are the last's. */
    }
    const size_t first_tag = p->tags.length;
    const size_t first_note = p->semantic_notes.length;
    const size_t first_link = p->links.length;
    const size_t first_span = p->spans.length;
    const size_t first_formula = p->formulas.length;
    TRY(append_range(&p->tags, &was->tags, lb[SEMANTIC_TAGS], le[SEMANTIC_TAGS]));
    TRY(append_range(&p->links, &was->links, lb[SEMANTIC_LINKS], le[SEMANTIC_LINKS]));
    TRY(append_range(&p->spans, &was->spans, lb[SEMANTIC_SPANS], le[SEMANTIC_SPANS]));
    TRY(append_range(&p->formulas, &was->formulas, lb[SEMANTIC_FORMULAS], le[SEMANTIC_FORMULAS]));
    TRY(append_range(&p->semantic_bytes, &was->semantic_bytes, lb[SEMANTIC_BYTES],
                     le[SEMANTIC_BYTES]));
    TRY(append_range(&p->semantic_notes, &was->semantic_notes, lb[SEMANTIC_NOTES],
                     le[SEMANTIC_NOTES]));
    /* Its paragraphs: the last chunk past the last paragraph holds none. */
    const size_t was_paragraphs = was->paragraph_tags.length;
    const size_t end = to < was_paragraphs ? to : was_paragraphs;
    const size_t first_paragraph = p->paragraph_tags.length;
    if (from < end)
    {
        TRY(append_range(&p->paragraph_tags, &was->paragraph_tags, from, end));
        const size_t first_label = p->paragraph_labels.length;
        TRY(append_range(&p->paragraph_labels, &was->paragraph_labels, 2 * from, 2 * end));
        const char **labels = p->paragraph_labels.data;
        for (size_t k = first_label; k < p->paragraph_labels.length; ++k)
        {
            if (labels[k][0])
            {
                TRY(litryn_held_text_hold(&p->names, labels[k], strlen(labels[k]), &labels[k]));
            }
        }
    }
    litryn_native_tag *tags = p->tags.data;
    bool named = true;
    for (size_t k = first_tag; k < p->tags.length; ++k)
    {
        litryn_native_tag *g = &tags[k];
        g->boxed = false;
        g->line = 0;
        memset(g->box, 0, sizeof(g->box));
        named = named && moved_tag(m, &g->parent) && moved_bytes(m, &g->alt, g->alt_length) &&
                moved_bytes(m, &g->language, g->language_length) &&
                moved_bytes(m, &g->title, g->title_length);
    }
    litryn_native_link *links = p->links.data;
    for (size_t k = first_link; k < p->links.length; ++k)
    {
        TRY(litryn_held_text_hold(&p->names, links[k].label, strlen(links[k].label),
                                  &links[k].label));
        named = named && moved_tag(m, &links[k].tag) &&
                moved_bytes(m, &links[k].uri, links[k].uri_length);
    }
    for (size_t k = first_span; k < p->spans.length; ++k)
    {
        named = named && moved_tag(m, &((litryn_native_span *)p->spans.data)[k].tag);
    }
    for (size_t k = first_formula; k < p->formulas.length; ++k)
    {
        litryn_native_formula *f = &((litryn_native_formula *)p->formulas.data)[k];
        named = named && moved_tag(m, &f->tag) && moved_bytes(m, &f->text, f->text_length);
    }
    for (size_t k = first_note; k < p->semantic_notes.length; ++k)
    {
        note_place *n = &((note_place *)p->semantic_notes.data)[k];
        named = named && moved_tag(m, &n->tag) && moved_tag(m, &n->label);
    }
    for (size_t k = first_paragraph; k < p->paragraph_tags.length; ++k)
    {
        named = named && moved_tag(m, &((size_t *)p->paragraph_tags.data)[k]);
    }
    if (!named)
    {
        *kept = false;
        return LITRYN_OK;
    }
    /* Logical positions, a paragraph's records at a time: a link's, span's or formula's, and its
     * tag's key (a mark's Lbl has none; its Note's is the mark's start). */
    litryn_native_span *spans = p->spans.data;
    litryn_native_formula *formulas = p->formulas.data;
    const size_t paragraphs = w->items->paragraph_count;
    litryn_driver_cursor at;
    TRY(litryn_driver_cursor_begin(st->last, from, &at));
    for (size_t j = from; j < end; ++j, litryn_driver_cursor_next(&at))
    {
        const size_t i = st->done + j - from;
        litryn_driver_chunk c;
        if (i >= paragraphs || !litryn_driver_cursor_chunk(&at, &c))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t moved = w->items->paragraphs[i].logical_start -
                             st->was_paragraphs[j].logical_start; /* Modular: exact either way. */
        const size_t *b = c.base;
        size_t n[LITRYN_DRIVER_SPACES];
        for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
        {
            n[k] = c.base[k] + c.count[k];
        }
        for (size_t k = b[SEMANTIC_LINKS]; moved && k < n[SEMANTIC_LINKS]; ++k)
        {
            litryn_native_link *l = &links[first_link + k - lb[SEMANTIC_LINKS]];
            l->logical_start += moved;
            named = named && (l->tag == SIZE_MAX || key_moved(p, first_tag, l->tag, moved));
        }
        for (size_t k = b[SEMANTIC_SPANS]; moved && k < n[SEMANTIC_SPANS]; ++k)
        {
            litryn_native_span *r = &spans[first_span + k - lb[SEMANTIC_SPANS]];
            r->logical_start += moved;
            const bool label = r->tag >= first_tag && r->tag < p->tags.length &&
                               tags[r->tag].role == LITRYN_TEXT_SVG_ROLE_LBL;
            named = named && key_moved(p, first_tag, label ? tags[r->tag].parent : r->tag, moved);
        }
        for (size_t k = b[SEMANTIC_FORMULAS]; moved && k < n[SEMANTIC_FORMULAS]; ++k)
        {
            litryn_native_formula *f = &formulas[first_formula + k - lb[SEMANTIC_FORMULAS]];
            f->logical_start += moved;
            named = named && key_moved(p, first_tag, f->tag, moved);
        }
        /* Past paragraphs read again in place of others, a mark's note owned anew where its mark
         * now is: the last result's handles are not this one's. */
        for (size_t k = b[SEMANTIC_NOTES]; st->ranged && k < n[SEMANTIC_NOTES]; ++k)
        {
            note_place *note = (note_place *)p->semantic_notes.data + k;
            named =
                named && note_refreshed(w, i, first_span + b[SEMANTIC_SPANS] - lb[SEMANTIC_SPANS],
                                        first_span + n[SEMANTIC_SPANS] - lb[SEMANTIC_SPANS], note);
        }
    }
    *kept = named;
    st->done += to - from;
    return LITRYN_OK;
}

/* Whether a paragraph's last link or span ends where `next` starts or past it, so the next
 * paragraph could lengthen it. */
static bool semantic_reaches(const litryn_native_link *links, size_t link_from, size_t link_to,
                             const litryn_native_span *spans, size_t span_from, size_t span_to,
                             size_t next)
{
    return (link_to > link_from &&
            links[link_to - 1].logical_start + links[link_to - 1].logical_length >= next) ||
           (span_to > span_from &&
            spans[span_to - 1].logical_start + spans[span_to - 1].logical_length >= next);
}

/* Whether notes [from, from + count) of the new lists are the last lists' from `then` on: made
 * for the same marks, with the same tags. */
static bool notes_kept(const semantic_stage *st, size_t from, size_t count, size_t then)
{
    if (!count)
    {
        return true; /* The lists may hold no array. */
    }
    const note_place *now = (const note_place *)st->w->p->semantic_notes.data + from;
    const note_place *was = (const note_place *)st->was->semantic_notes.data + then;
    for (size_t k = 0; k < count; ++k)
    {
        if (!litryn_authored_handle_equal(now[k].owner, was[k].owner) ||
            now[k].generated != was[k].generated || now[k].tag != was[k].tag ||
            now[k].label != was[k].label)
        {
            return false;
        }
    }
    return true;
}

/* Whether the last lists' paragraph j's last link or span reaches the start of their next. */
static bool last_reaches(const semantic_stage *st, size_t j)
{
    litryn_driver_chunk c;
    if (j + 1 >= st->was->paragraph_tags.length)
    {
        return false;
    }
    if (litryn_driver_sequence_chunk(st->last, j, &c) != LITRYN_OK)
    {
        return true; /* Unknown: as if it did. */
    }
    const size_t *b = c.base;
    return semantic_reaches(st->was->links.data, b[SEMANTIC_LINKS],
                            b[SEMANTIC_LINKS] + c.count[SEMANTIC_LINKS], st->was->spans.data,
                            b[SEMANTIC_SPANS], b[SEMANTIC_SPANS] + c.count[SEMANTIC_SPANS],
                            st->was_paragraphs[j + 1].logical_start);
}

/* The new lists' chunk `at` (the paragraph, or none past the last) read again as `prefix` hands
 * it on, in place of the last lists' chunk `then` (SIZE_MAX: none alone), its counts and what it
 * hands on in st->count and st->handed. False in *made when it cannot be made alone: it lengthens
 * another paragraph's link or span, or the next could lengthen its last one, now or in the last
 * lists, where the last lists' paragraph before `then` could too; its Notes are not the ones `then`
 * made, at the same numbers (a later body names them), unless they are paired as a whole
 * (st->ranged); or what it is handed or hands on holds more than a prefix value does. */
static litryn_result semantic_again(semantic_stage *st, size_t at, size_t then, const void *prefix,
                                    bool *made)
{
    semantic_walk *w = st->w;
    litryn_native_presentation *p = w->p;
    *made = false;
    size_t before[LITRYN_DRIVER_SPACES] = {0};
    semantic_lengths(p, before);
    if (!semantic_resume(w, prefix))
    {
        return LITRYN_OK;
    }
    st->first |= at == 0;
    const size_t paragraphs = w->items->paragraph_count;
    size_t then_base[LITRYN_DRIVER_SPACES];
    size_t then_end[LITRYN_DRIVER_SPACES];
    if (then != SIZE_MAX)
    {
        TRY(last_bases(st, then, then_base));
        TRY(last_bases(st, then + 1, then_end));
    }
    const size_t *lb = then != SIZE_MAX ? then_base : NULL;
    const size_t *le = lb ? then_end : NULL;
    if (at < paragraphs)
    {
        w->first_link = p->links.length;
        w->first_span = p->spans.length;
        w->crossed = false;
        TRY(semantic_paragraph(w, at));
        if (w->crossed ||
            (at + 1 < paragraphs &&
             semantic_reaches(p->links.data, before[SEMANTIC_LINKS], p->links.length, p->spans.data,
                              before[SEMANTIC_SPANS], p->spans.length,
                              w->items->paragraphs[at + 1].logical_start)) ||
            (lb && (last_reaches(st, then) || (then && last_reaches(st, then - 1)))))
        {
            return LITRYN_OK;
        }
    }
    const size_t notes = p->semantic_notes.length - before[SEMANTIC_NOTES];
    if (lb && !st->ranged &&
        (notes != le[SEMANTIC_NOTES] - lb[SEMANTIC_NOTES] ||
         !notes_kept(st, before[SEMANTIC_NOTES], notes, lb[SEMANTIC_NOTES])))
    {
        return LITRYN_OK;
    }
    semantic_hand(w, &st->handed);
    if (st->handed.depth == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    semantic_lengths(p, st->count);
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        st->count[k] -= before[k];
    }
    ++st->done;
    *made = true;
    return LITRYN_OK;
}

static litryn_result semantic_read(void *user, litryn_u64 name, const unsigned char **value,
                                   size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false; /* The lists read nothing by name. */
    return LITRYN_OK;
}

/* The driver's chunk `at` made again: the chunks before it the driver took, then its paragraph
 * (semantic_again). */
static litryn_result semantic_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                   unsigned why, const void *prefix, const size_t *bases,
                                   bool *made)
{
    const size_t end = *to;
    (void)why;
    semantic_stage *st = user;
    *made = false;
    bool kept = false;
    TRY(semantic_take(st, st->done, at, NULL, &kept));
    if (!kept)
    {
        return LITRYN_OK;
    }
    size_t before[LITRYN_DRIVER_SPACES] = {0};
    semantic_lengths(st->w->p, before);
    if (memcmp(bases, before, sizeof(before)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each in its place: the view the lists follow took as many paragraphs as there were. */
    *made = true;
    for (size_t i = at; *made && i < end; ++i)
    {
        litryn_driver_chunk c;
        TRY(litryn_driver_sequence_chunk(st->realized, i, &c));
        TRY(semantic_again(st, i, i, i == at ? prefix : (const void *)&st->handed, made));
        if (*made)
        {
            TRY(semantic_chunk(build, &c, st->count, &st->handed));
        }
    }
    return LITRYN_OK;
}

/* The last capture's lists, and the identities of every chunk its view's realization declares:
 * NULL in *out when the last lists cannot be read so. */
static litryn_result semantic_last(semantic_walk *w, const litryn_native_presentation *was,
                                   semantic_stage *out, bool *read)
{
    *read = false;
    litryn_evaluated_snapshot then;
    if (!was || !was->semantic_chunks || !was->frame ||
        litryn_evaluated_get(litryn_render_frame_semantics(was->frame), &then) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    *out = (semantic_stage){.w = w,
                            .was = was,
                            .last = was->semantic_chunks,
                            .last_count = litryn_driver_sequence_count(was->semantic_chunks),
                            .was_paragraphs = then.paragraphs};
    semantic_hand(w, &out->initial); /* The walk as it starts. */
    *read = out->last_count == then.paragraph_count + 1 &&
            was->paragraph_tags.length == then.paragraph_count &&
            was->paragraph_labels.length == 2 * then.paragraph_count;
    return LITRYN_OK;
}

/* The lists made by the driver from the last capture's (`was`), when this capture's view took
 * that capture's but for the chunks it made again (litryn_evaluated_taken_from): those chunks'
 * paragraphs read again, each later one too while what it is handed differs from what the last
 * lists handed it, and every other paragraph's records the last ones'. *driven false, with the
 * lists as they were, when the driver makes them whole. */
static litryn_result semantics_driven(semantic_walk *w, litryn_allocator a,
                                      const litryn_native_presentation *was,
                                      const litryn_driver_sequence *realized, bool *driven)
{
    *driven = false;
    litryn_native_presentation *p = w->p;
    litryn_evaluated_taken taken;
    semantic_stage st;
    bool read = false;
    TRY(semantic_last(w, was, &st, &read));
    if (!read || st.last_count != w->items->paragraph_count + 1 ||
        litryn_driver_sequence_count(realized) != st.last_count ||
        !litryn_evaluated_taken_from(litryn_render_frame_semantics(p->frame),
                                     litryn_render_frame_semantics(was->frame), &taken) ||
        taken.moved)
    {
        return LITRYN_OK;
    }
    st.realized = realized;
    const size_t *made = taken.made;
    const size_t made_count = taken.made_count;
    /* What the view made again, named by the identities its chunks had. */
    size_t named = 0;
    for (size_t k = 0; k < made_count; ++k)
    {
        litryn_driver_chunk c;
        if (made[k] >= st.last_count)
        {
            return LITRYN_OK;
        }
        TRY(litryn_driver_sequence_chunk(st.last, made[k], &c));
        named += c.identity_count;
    }
    litryn_u64 *identities = NULL;
    if (named > SIZE_MAX / sizeof(*identities))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (named)
    {
        TRY(litryn_allocate(a, named * sizeof(*identities), _Alignof(litryn_u64),
                            (void **)&identities));
    }
    const size_t room = named;
    named = 0;
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < made_count; ++k)
    {
        litryn_driver_chunk c;
        s = litryn_driver_sequence_chunk(st.last, made[k], &c);
        for (size_t i = 0; s == LITRYN_OK && i < c.identity_count; ++i)
        {
            identities[named++] = i ? c.identities[i - 1] : c.identity;
        }
    }
    const litryn_driver_change change = {.identities = identities, .count = named};
    const litryn_driver_stage stage = {.user = &st,
                                       .absolute = 1u << SEMANTIC_TAGS | 1u << SEMANTIC_BYTES |
                                                   1u << SEMANTIC_NOTES,
                                       .read = semantic_read,
                                       .make = semantic_make};
    litryn_driver_report report;
    litryn_driver_sequence *out = NULL;
    s = s == LITRYN_OK ? litryn_driver_walk(a, was->semantic_chunks, &change, &stage, &report, &out)
                       : s;
    if (identities)
    {
        litryn_deallocate(a, identities, room * sizeof(*identities), _Alignof(litryn_u64));
    }
    bool kept = false;
    if (s == LITRYN_OK && out)
    {
        s = semantic_take(&st, st.done, st.last_count, NULL, &kept);
    }
    if (s != LITRYN_OK || !out || !kept)
    {
        litryn_driver_sequence_drop(out);
        return s;
    }
    p->semantic_chunks = out;
    if (!st.first)
    {
        p->language = was->language;
        p->language_length = was->language_length;
    }
    *driven = true;
    return LITRYN_OK;
}

/* What the last lists hand on (`handed`) as the new lists number it (semantic_moved): false when
 * it names what they do not. */
static bool semantic_moved_handed(const semantic_moved *m, semantic_handed *handed)
{
    for (size_t k = 0; k < handed->depth && k < SEMANTIC_LEVELS; ++k)
    {
        if (!moved_tag(m, &handed->open[k].tag) || !moved_tag(m, &handed->open[k].body))
        {
            return false;
        }
    }
    return handed->depth != SIZE_MAX && moved_tag(m, &handed->figure_tag) &&
           moved_bytes(m, &handed->language, handed->language_length);
}

/* What paragraph i of the new lists hands on (`h`, taken from the last lists), its structure and
 * figure named as this capture names them: those the paragraph reads in, as reading it leaves them
 * open (semantic_paragraph). False in *owned when its figure is one the paragraph is not in. */
static litryn_result semantic_owned(const semantic_walk *w, size_t i, semantic_handed *h,
                                    bool *owned)
{
    *owned = false;
    story_path path;
    TRY(paragraph_path(w->items->typography, w->authored, w->items->paragraphs[i].context, &path));
    const bool figured =
        litryn_authored_handle_is_valid(h->figure) || h->generated_figure != SIZE_MAX;
    const bool in_figure =
        litryn_authored_handle_is_valid(path.figure) || path.generated_figure != SIZE_MAX;
    if (path.depth != h->depth || (figured && !in_figure))
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < path.depth; ++k)
    {
        h->open[k].node = path.nodes[k];
        h->open[k].generated = path.generated[k];
    }
    if (figured)
    {
        h->figure = path.figure;
        h->generated_figure = path.generated_figure;
    }
    *owned = true;
    return LITRYN_OK;
}

/* Last chunks [from, to) taken as the build's next ones, numbered as `m` gives (semantic_take),
 * and their descriptors. */
static litryn_result semantic_carry(semantic_stage *st, litryn_driver_build *build,
                                    const litryn_driver_sequence *realized, size_t from, size_t to,
                                    const semantic_moved *m, bool *kept)
{
    const size_t at = st->done;
    TRY(semantic_take(st, from, to, m, kept));
    if (!*kept || from >= to)
    {
        return LITRYN_OK;
    }
    litryn_driver_cursor last;
    litryn_driver_cursor now;
    TRY(litryn_driver_cursor_begin(st->last, from, &last));
    TRY(litryn_driver_cursor_begin(realized, at, &now));
    for (size_t j = from; *kept && j < to;
         ++j, litryn_driver_cursor_next(&last), litryn_driver_cursor_next(&now))
    {
        litryn_driver_chunk was;
        litryn_driver_chunk made;
        if (!litryn_driver_cursor_chunk(&last, &was) || !litryn_driver_cursor_chunk(&now, &made))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        semantic_handed handed;
        memcpy(&handed, was.prefix, sizeof(handed));
        *kept = semantic_moved_handed(m, &handed);
        if (st->ranged && !semantic_plain(&handed))
        {
            /* It names the last result's nodes: those its paragraph now reads in, else none, and
             * no walk resumes from it. */
            const size_t paragraphs = st->w->items->paragraph_count;
            const size_t i = at + j - from;
            bool owned = false;
            if (*kept && paragraphs)
            {
                TRY(semantic_owned(st->w, i < paragraphs ? i : paragraphs - 1, &handed, &owned));
            }
            if (!owned)
            {
                memset(&handed, 0, sizeof(handed));
                handed.depth = SIZE_MAX;
            }
            *kept = true;
        }
        if (*kept)
        {
            TRY(semantic_chunk(build, &made, was.count, &handed));
        }
    }
    return LITRYN_OK;
}

/* The lists made from the last capture's for an edit the driver does not walk, one adding,
 * splitting or joining paragraphs, as the records' proof states it (litryn_native_edit_records):
 * paragraphs [P, P + M) of the last capture became [P, P + N), every other one's records moved.
 * Those are read again, each later one too while what it is handed differs from what the last
 * lists handed the paragraph it was, and every other paragraph's records are the last ones', their
 * tags and bytes numbered past the ones read again (semantic_moved). *made false, with the lists as
 * they were, when it cannot. */
static litryn_result semantics_range(semantic_walk *w, litryn_allocator chunks,
                                     const litryn_native_presentation *was,
                                     const paragraph_edit *edit,
                                     const litryn_driver_sequence *realized, bool *made)
{
    *made = false;
    litryn_native_presentation *p = w->p;
    semantic_stage st;
    bool read = false;
    TRY(semantic_last(w, was, &st, &read));
    const size_t chunk_count = litryn_driver_sequence_count(realized);
    const size_t P = edit->paragraph;
    const size_t M = edit->was_count;
    const size_t N = edit->count;
    const size_t paragraphs = w->items->paragraph_count;
    const size_t was_paragraphs = was ? was->paragraph_tags.length : 0;
    if (!read || chunk_count != paragraphs + 1 || P > was_paragraphs || M > was_paragraphs - P ||
        P > paragraphs || N > paragraphs - P || was_paragraphs - M != paragraphs - N ||
        (P && last_reaches(&st, P - 1)) || (M && last_reaches(&st, P + M - 1)))
    {
        return LITRYN_OK;
    }
    semantic_handed into;
    size_t lb[LITRYN_DRIVER_SPACES];
    TRY(last_handed(&st, P, &into));
    TRY(last_bases(&st, P, lb));
    if (!semantic_plain(&into))
    {
        return LITRYN_OK; /* What P is handed names the last result's nodes. */
    }
    st.ranged = true;
    litryn_driver_build build = {0};
    TRY(litryn_driver_build_init(&build, chunks, sizeof(semantic_handed), &st.initial));
    bool again = true;
    litryn_result s = semantic_carry(&st, &build, realized, 0, P, NULL, &again);
    const void *handed = &into;
    litryn_driver_chunk c;
    for (size_t i = P; s == LITRYN_OK && again && i < P + N; ++i)
    {
        s = semantic_again(&st, i, SIZE_MAX, handed, &again);
        s = s == LITRYN_OK && again ? litryn_driver_sequence_chunk(realized, i, &c) : s;
        s = s == LITRYN_OK && again ? semantic_chunk(&build, &c, st.count, &st.handed) : s;
        handed = &st.handed;
    }
    /* Later paragraphs read again until what they are handed is what the last lists handed them,
     * numbered past the ones read again. */
    size_t j = P + M;
    semantic_moved m = {0};
    while (s == LITRYN_OK && again && j < st.last_count)
    {
        size_t lj[LITRYN_DRIVER_SPACES];
        size_t now[LITRYN_DRIVER_SPACES] = {0};
        semantic_lengths(p, now);
        semantic_handed then;
        s = last_bases(&st, j, lj);
        s = s == LITRYN_OK ? last_handed(&st, j, &then) : s;
        if (s != LITRYN_OK)
        {
            break;
        }
        m = (semantic_moved){.tags_from = lb[SEMANTIC_TAGS],
                             .tags_to = lj[SEMANTIC_TAGS],
                             .tags_grown = now[SEMANTIC_TAGS] - lj[SEMANTIC_TAGS],
                             .bytes_from = lb[SEMANTIC_BYTES],
                             .bytes_to = lj[SEMANTIC_BYTES],
                             .bytes_grown = now[SEMANTIC_BYTES] - lj[SEMANTIC_BYTES],
                             .was_language = then.language,
                             .was_language_length = then.language_length,
                             .language = w->language};
        if (now[SEMANTIC_NOTES] == lj[SEMANTIC_NOTES] && semantic_moved_handed(&m, &then) &&
            semantic_plain(&then) && !memcmp(&then, handed, sizeof(then)))
        {
            break;
        }
        const size_t i = st.done;
        s = semantic_again(&st, i, j, handed, &again);
        s = s == LITRYN_OK && again ? litryn_driver_sequence_chunk(realized, i, &c) : s;
        s = s == LITRYN_OK && again ? semantic_chunk(&build, &c, st.count, &st.handed) : s;
        handed = &st.handed;
        ++j;
    }
    /* Their Notes the last ones' in order, as many as they were: the paragraphs past them are as
     * they were (the records' proof), a note's body among them, and a later body names its Note by
     * the one the last lists made. */
    m.was_notes = was->semantic_notes.data;
    m.notes = &p->semantic_notes;
    m.first_note = lb[SEMANTIC_NOTES];
    m.note_count = p->semantic_notes.length - m.first_note;
    s = s == LITRYN_OK && again
            ? semantic_carry(&st, &build, realized, j, st.last_count, &m, &again)
            : s;
    if (s == LITRYN_OK && again && st.done == chunk_count)
    {
        litryn_driver_sequence *out = NULL;
        s = litryn_driver_build_commit(&build, &out);
        p->semantic_chunks = out;
        *made = s == LITRYN_OK;
        if (*made && !st.first)
        {
            p->language = was->language;
            p->language_length = was->language_length;
        }
    }
    litryn_driver_build_destroy(&build);
    return s;
}

/* The lists as they were before a route that could not make them. */
static void semantics_reset(litryn_native_presentation *p)
{
    p->tags.length = p->links.length = p->spans.length = p->formulas.length = 0;
    p->semantic_bytes.length = p->semantic_notes.length = p->paragraph_tags.length = 0;
    p->paragraph_labels.length = 0;
    p->semantic_paragraphs = 0;
    p->language = p->language_length = 0;
}

/* What the story's text is and where it goes when followed. Plain data out of the authored tree,
 * resolved here because only this operation has it; the PDF is written long after, from these
 * records. Structure comes from the constructs the text really sits in, never from paint. Each
 * paragraph's records are a chunk of the realization's (semantic_chunks). With the story's last
 * capture `was` they are made from its lists (*taken): by the driver where this capture's view took
 * its view but for the chunks it made again (semantics_driven), else by the records' proof `edit`
 * (semantics_range); otherwise they are read whole. */
litryn_result litryn_native_semantics_collect(litryn_allocator a, litryn_native_presentation *p,
                                              const litryn_document_result *document,
                                              const litryn_source *source,
                                              const litryn_authored_result *authored,
                                              const litryn_live_native_policy *policy,
                                              const litryn_native_presentation *was,
                                              const litryn_native_paragraph_edit *edit, bool *taken)
{
    TRY(litryn_vector_init(&p->links, a, sizeof(litryn_native_link), _Alignof(litryn_native_link)));
    TRY(litryn_vector_init(&p->formulas, a, sizeof(litryn_native_formula),
                           _Alignof(litryn_native_formula)));
    TRY(litryn_vector_init(&p->spans, a, sizeof(litryn_native_span), _Alignof(litryn_native_span)));
    TRY(litryn_vector_init(&p->labels, a, sizeof(litryn_native_label),
                           _Alignof(litryn_native_label)));
    TRY(litryn_vector_init(&p->headings, a, sizeof(litryn_native_heading),
                           _Alignof(litryn_native_heading)));
    TRY(litryn_vector_init(&p->placed_tables, a, sizeof(litryn_native_heading),
                           _Alignof(litryn_native_heading)));
    TRY(litryn_vector_init(&p->placed_figures, a, sizeof(litryn_native_heading),
                           _Alignof(litryn_native_heading)));
    TRY(litryn_vector_init(&p->semantic_bytes, a, 1, 1));
    TRY(litryn_vector_init(&p->tags, a, sizeof(litryn_native_tag), _Alignof(litryn_native_tag)));
    TRY(litryn_vector_init(&p->line_tags, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&p->paragraph_tags, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&p->semantic_notes, a, sizeof(note_place), _Alignof(note_place)));
    TRY(litryn_vector_init(&p->paragraph_labels, a, sizeof(const char *), _Alignof(const char *)));
    *taken = false;
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    litryn_text_display_reader display_read = litryn_text_display_read(&display);
    if (!display.framed || !policy->publishing || !items.typography || !authored || !source)
    {
        return LITRYN_OK; /* Only a publication's story is ever written to a PDF. */
    }
    const litryn_semantic_index *index = litryn_publishing_semantics(policy->publishing);
    litryn_publishing_view model;
    TRY(litryn_publishing_get(policy->publishing, &model));
    const semantic_walk start = {.p = p,
                                 .items = &items,
                                 .source = source,
                                 .authored = authored,
                                 .source_id = model.source_id,
                                 .index = index,
                                 .figure = litryn_authored_handle_null(),
                                 .generated_figure = SIZE_MAX,
                                 .figure_tag = SIZE_MAX,
                                 .held = litryn_authored_handle_null(),
                                 .held_generated = SIZE_MAX,
                                 .held_context = LITRYN_TYPOGRAPHY_NONE};
    semantic_walk w = start;
    p->language = p->language_length = 0;
    const litryn_driver_sequence *realized =
        litryn_content_realization_chunks(litryn_document_realization(document));
    /* Shared by the captures that take them: made where the records they share are
     * (litryn_live_native_policy.records_allocator), and none without one. */
    const litryn_allocator chunks = policy->records_allocator;
    const bool shared = realized && chunks.allocate && was &&
                        was->records.allocate == chunks.allocate &&
                        was->records.user == chunks.user;
    if (shared)
    {
        TRY(semantics_driven(&w, a, was, realized, taken));
    }
    /* A view that took the last one's chunks but for a range made again, numbering what follows
     * anew, states the range, as the records' proof does. */
    litryn_evaluated_taken viewed;
    paragraph_edit ranged = {0};
    if (shared && !*taken && was && was->frame &&
        litryn_evaluated_taken_from(litryn_render_frame_semantics(p->frame),
                                    litryn_render_frame_semantics(was->frame), &viewed) &&
        viewed.moved)
    {
        /* From its first chunk made again to its last. */
        size_t first = viewed.first;
        size_t end = viewed.first + viewed.count;
        if (viewed.made_count)
        {
            first = viewed.made[0] < first ? viewed.made[0] : first;
            const size_t last = viewed.made[viewed.made_count - 1];
            end = last >= end && last < w.items->paragraph_count ? last + 1 : end;
        }
        ranged = (paragraph_edit){.paragraph = first,
                                  .count = end - first,
                                  .was_count = viewed.was_count + (end - first) - viewed.count};
        edit = &ranged;
    }
    if (shared && !*taken && edit)
    {
        semantics_reset(p);
        w = start;
        TRY(semantics_range(&w, chunks, was, edit, realized, taken));
    }
    if (!*taken)
    {
        semantics_reset(p);
        w = start;
        TRY(semantics_whole(&w, chunks, realized));
    }
    const size_t *paragraph_tags = p->paragraph_tags.data;
    TRY(litryn_vector_reserve_exact(&p->line_tags, display.line_count));
    p->line_tags.length = display.line_count;
    size_t *line_tags = p->line_tags.data;
    for (size_t l = 0; l < display.line_count; ++l)
    {
        const size_t paragraph = litryn_text_display_read_paragraph(&display_read, l);
        if (paragraph >= p->paragraph_tags.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line_tags[l] = paragraph_tags[paragraph];
    }
    /* A figure's box: the line layout gave it, as wide as authored. */
    for (size_t k = 0; k < display.line_count; ++k)
    {
        const size_t line = litryn_text_display_source_line(&display, k);
        const litryn_text_paragraph *q =
            &items.paragraphs[litryn_text_display_read_paragraph(&display_read, line)];
        const size_t tag = ((const size_t *)p->line_tags.data)[line];
        if (!q->object || tag == SIZE_MAX || ((litryn_native_tag *)p->tags.data)[tag].boxed)
        {
            continue;
        }
        litryn_layout_unit width = 0;
        TRY(litryn_layout_from_length(q->object_width, &width));
        const litryn_glyph_geometry_line l = litryn_text_display_read_line(&display_read, line);
        litryn_native_tag *t = (litryn_native_tag *)p->tags.data + tag;
        t->boxed = true;
        t->line = line;
        t->box[0] = l.inline_origin;
        t->box[1] = l.block_start;
        t->box[2] = l.inline_origin + width;
        t->box[3] = l.block_end;
    }
    /* One with a wrap, of no extent, where its box stands (stand_place). */
    for (size_t f = 0; f < p->figures.length; ++f)
    {
        const litryn_native_figure *object = (const litryn_native_figure *)p->figures.data + f;
        if (!object->stands || object->line >= p->line_tags.length)
        {
            continue;
        }
        const size_t tag = ((const size_t *)p->line_tags.data)[object->line];
        if (tag == SIZE_MAX)
        {
            continue;
        }
        litryn_layout_unit width = 0;
        litryn_layout_unit height = 0;
        TRY(litryn_layout_from_length(object->width, &width));
        TRY(litryn_layout_from_length(object->height, &height));
        litryn_native_tag *t = (litryn_native_tag *)p->tags.data + tag;
        t->box[0] = object->stand_x + object->nudge[0];
        t->box[1] = object->stand_y + object->nudge[1];
        t->box[2] = t->box[0] + width;
        t->box[3] = t->box[1] + height;
    }
    /* An object in its line's Figure: its picture's box, where it paints (collect_figures), in its
     * line's coordinates; turned in a turned cell, it has none. */
    const litryn_native_figure *placed_figures = p->figures.data;
    for (size_t f = 0; f < p->figures.length; ++f)
    {
        const litryn_native_figure *object = &placed_figures[f];
        const bool turned =
            object->axes[0] || object->axes[1] || object->axes[2] || object->axes[3];
        if (!object->in_text || turned)
        {
            continue;
        }
        const litryn_native_span *runs = p->spans.data;
        size_t tag = SIZE_MAX;
        for (size_t k = 0; k < p->spans.length && tag == SIZE_MAX; ++k)
        {
            tag = runs[k].logical_start == object->logical &&
                          ((const litryn_native_tag *)p->tags.data)[runs[k].tag].role ==
                              LITRYN_TEXT_SVG_ROLE_FIGURE
                      ? runs[k].tag
                      : SIZE_MAX;
        }
        if (tag == SIZE_MAX || object->line >= display.line_count)
        {
            continue;
        }
        litryn_layout_unit width = 0;
        litryn_layout_unit height = 0;
        TRY(litryn_layout_from_length(object->width, &width));
        TRY(litryn_layout_from_length(object->height, &height));
        const litryn_glyph_geometry_line l =
            litryn_text_display_read_line(&display_read, object->line);
        const litryn_layout_unit left =
            (object->margin ? object->margin_x : object->inline_start) + object->nudge[0];
        const litryn_layout_unit top =
            (object->margin ? object->margin_y : l.baseline - height) + object->nudge[1];
        litryn_native_tag *t = (litryn_native_tag *)p->tags.data + tag;
        t->boxed = true;
        t->line = object->line;
        t->box[0] = left;
        t->box[1] = top;
        t->box[2] = left + width;
        t->box[3] = top + height;
    }
    /* Each label's first placed line, in the story's source order. */
    for (size_t k = 0; k < display.line_count; ++k)
    {
        const size_t line = litryn_text_display_source_line(&display, k);
        const size_t paragraph = litryn_text_display_read_paragraph(&display_read, line);
        const size_t before = !k ? SIZE_MAX : litryn_text_display_source_line(&display, k - 1);
        if (paragraph >= items.paragraph_count ||
            (before != SIZE_MAX &&
             litryn_text_display_read_paragraph(&display_read, before) == paragraph))
        {
            continue;
        }
        /* Its heading or figure, then its list item or note (paragraph_label). */
        for (unsigned pass = 0; pass < 2; ++pass)
        {
            const char *label =
                ((const char *const *)p->paragraph_labels.data)[2 * paragraph + pass];
            const litryn_native_label *seen = p->labels.data;
            bool known = !label[0];
            for (size_t i = 0; !known && i < p->labels.length; ++i)
            {
                known = !strcmp(seen[i].label, label);
            }
            if (!known)
            {
                const litryn_native_label added = {.line = line, .label = label};
                TRY(litryn_vector_append(&p->labels, &added, 1));
            }
        }
    }
    TRY(litryn_native_margin_labels(p, &items, &display, authored, index));
    TRY(litryn_native_placed_entries(&p->headings, LITRYN_AUTHORED_CORE_HEADING, &items, &display,
                                     authored, policy));
    TRY(litryn_native_placed_entries(&p->placed_figures, LITRYN_AUTHORED_CORE_FIGURE, &items,
                                     &display, authored, policy));
    return litryn_native_placed_entries(&p->placed_tables, LITRYN_AUTHORED_CORE_TABLE, &items,
                                        &display, authored, policy);
}

/* Whether the semantic lists' chunks `x` (taken) are `y`'s (made whole): the same identities and
 * counts, and what each hands on the same, but where `x` holds that it names nothing alone (what
 * semantics_range took, naming the last result's nodes). */
static bool semantic_chunks_equal(const litryn_driver_sequence *x, const litryn_driver_sequence *y)
{
    if (!x || !y)
    {
        return x == y;
    }
    const size_t count = litryn_driver_sequence_count(x);
    litryn_driver_cursor a;
    litryn_driver_cursor b;
    if (count != litryn_driver_sequence_count(y) ||
        litryn_driver_cursor_begin(x, 0, &a) != LITRYN_OK ||
        litryn_driver_cursor_begin(y, 0, &b) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i, litryn_driver_cursor_next(&a), litryn_driver_cursor_next(&b))
    {
        litryn_driver_chunk c;
        litryn_driver_chunk d;
        if (!litryn_driver_cursor_chunk(&a, &c) || !litryn_driver_cursor_chunk(&b, &d) ||
            c.identity != d.identity || c.identity_count != d.identity_count || c.read_count ||
            d.read_count || memcmp(c.count, d.count, sizeof(c.count)) ||
            (c.identity_count > 1 &&
             memcmp(c.identities, d.identities, (c.identity_count - 1) * sizeof(*c.identities))))
        {
            return false;
        }
        semantic_handed h;
        memcpy(&h, c.prefix, sizeof(h));
        if (h.depth != SIZE_MAX && memcmp(&h, d.prefix, sizeof(h)))
        {
            return false;
        }
    }
    return true;
}

bool litryn_native_semantics_equal(const litryn_native_presentation *x,
                                   const litryn_native_presentation *y)
{
#define SAME(name) \
    do \
    { \
        if (x->name.length != y->name.length || \
            (x->name.length && \
             memcmp(x->name.data, y->name.data, x->name.length * x->name.element_size))) \
        { \
            return false; \
        } \
    } while (0)
    /* Links, labels and formulas field by field: labels are each presentation's own, and a
     * formula's padding is never written alike. */
#define SAME_EXCEPT(name) \
    do \
    { \
        if (&x->name != &x->links && &x->name != &x->labels && &x->name != &x->formulas) \
        { \
            SAME(name); \
        } \
        else if (x->name.length != y->name.length) \
        { \
            return false; \
        } \
    } while (0)
    LITRYN_NATIVE_SEMANTIC_VECTORS(SAME_EXCEPT);
#undef SAME_EXCEPT
#undef SAME
    const litryn_native_link *lx = x->links.data;
    const litryn_native_link *ly = y->links.data;
    for (size_t i = 0; i < x->links.length; ++i)
    {
        if (lx[i].tag != ly[i].tag || lx[i].logical_start != ly[i].logical_start ||
            lx[i].logical_length != ly[i].logical_length || lx[i].uri != ly[i].uri ||
            lx[i].uri_length != ly[i].uri_length || strcmp(lx[i].label, ly[i].label))
        {
            return false;
        }
    }
    const litryn_native_label *bx = x->labels.data;
    const litryn_native_label *by = y->labels.data;
    for (size_t i = 0; i < x->labels.length; ++i)
    {
        if (bx[i].line != by[i].line || strcmp(bx[i].label, by[i].label))
        {
            return false;
        }
    }
    const litryn_native_formula *fx = x->formulas.data;
    const litryn_native_formula *fy = y->formulas.data;
    for (size_t i = 0; i < x->formulas.length; ++i)
    {
        if (fx[i].tag != fy[i].tag || fx[i].logical_start != fy[i].logical_start ||
            fx[i].logical_length != fy[i].logical_length || fx[i].text != fy[i].text ||
            fx[i].text_length != fy[i].text_length || fx[i].display != fy[i].display)
        {
            return false;
        }
    }
    if (x->tags.length != y->tags.length)
    {
        return false;
    }
    /* Tags field by field: their padding is never written alike. */
    const litryn_native_tag *a = x->tags.data;
    const litryn_native_tag *b = y->tags.data;
    for (size_t i = 0; i < x->tags.length; ++i)
    {
        if (a[i].role != b[i].role || a[i].level != b[i].level || a[i].parent != b[i].parent ||
            a[i].key != b[i].key || a[i].alt != b[i].alt || a[i].alt_length != b[i].alt_length ||
            a[i].has_alt != b[i].has_alt || a[i].language != b[i].language ||
            a[i].language_length != b[i].language_length || a[i].boxed != b[i].boxed ||
            a[i].line != b[i].line || memcmp(a[i].box, b[i].box, sizeof(a[i].box)) ||
            a[i].row_span != b[i].row_span || a[i].column_span != b[i].column_span ||
            a[i].continues != b[i].continues || a[i].title != b[i].title ||
            a[i].title_length != b[i].title_length)
        {
            return false;
        }
    }
    if (x->semantic_notes.length != y->semantic_notes.length ||
        !semantic_chunks_equal(x->semantic_chunks, y->semantic_chunks))
    {
        return false;
    }
    if (x->paragraph_labels.length != y->paragraph_labels.length)
    {
        return false;
    }
    const char *const *ax = x->paragraph_labels.data;
    const char *const *ay = y->paragraph_labels.data;
    for (size_t i = 0; i < x->paragraph_labels.length; ++i)
    {
        if (strcmp(ax[i], ay[i]))
        {
            return false;
        }
    }
    /* Notes field by field: their padding is never written alike. */
    const note_place *nx = x->semantic_notes.data;
    const note_place *ny = y->semantic_notes.data;
    for (size_t i = 0; i < x->semantic_notes.length; ++i)
    {
        if (!litryn_authored_handle_equal(nx[i].owner, ny[i].owner) ||
            nx[i].generated != ny[i].generated || nx[i].tag != ny[i].tag ||
            nx[i].label != ny[i].label)
        {
            return false;
        }
    }
    return x->language == y->language && x->language_length == y->language_length;
}
