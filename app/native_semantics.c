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
 * names the Note of a generated element otherwise), from context `at`'s `note`; SIZE_MAX for an
 * authored one's. */
static size_t note_key(const litryn_typography_result *typography, size_t at)
{
    litryn_typography_cursor c = {0};
    const size_t note = litryn_typography_note_of(litryn_typography_store_of(typography), &c, at);
    return note ? SIZE_MAX - 1 - note : SIZE_MAX;
}

/* The list and item constructs a paragraph sits in, outermost first, and its figure and caption. */
#define STORY_PATH (2 * LITRYN_SEMANTIC_MAX_LIST_DEPTH + 14)

typedef struct story_path
{
    /* Lists and items, the \\quote blocks around them and the table a paragraph is in (its table,
     * section, row and cell), outermost first. */
    litryn_authored_handle nodes[STORY_PATH];
    /* Its context, when built by a call, or the list or an item of an \\endnotes, whose node is
     * what made it; a table level's identity (table_level). */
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
    size_t figure_context; /* The figure's own context: its language is the Figure tag's. */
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
    *out = (story_path){.figure = litryn_authored_handle_null(),
                        .generated_figure = SIZE_MAX,
                        .figure_context = LITRYN_TYPOGRAPHY_NONE};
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
            const bool made = c->identity.domain != LITRYN_FLOW_AUTHORED;
            out->nodes[out->depth] = made ? litryn_authored_handle_null() : c->owner;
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
            out->generated[out->depth] = !made          ? SIZE_MAX
                                         : c->note.held ? note_key(typography, context)
                                                        : context;
            out->items[out->depth] = out->quotes[out->depth] = false;
            out->contexts[out->depth] = context;
            out->roles[out->depth++] = LITRYN_TEXT_SVG_ROLE_NOTE;
        }
        out->caption |= c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_CAPTION;
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE ||
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT)
        {
            out->generated_figure = context;
            out->figure_context = context;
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
                    out->figure_context = context;
                }
            }
        }
        context = litryn_typography_parent(litryn_typography_store_of(typography), c, context);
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
    out->figure_context = LITRYN_TYPOGRAPHY_NONE;
    out->caption = false;
    return LITRYN_OK;
}

/* A tag appended, and its number in `p`'s. */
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
    const litryn_text_paragraph q_at = litryn_text_paragraph_get(items, paragraph);
    const litryn_text_paragraph *q = &q_at;
    *offset = p->semantic_bytes.length;
    *length = 0;
    if (q->record->transient)
    {
        return LITRYN_OK;
    }
    bool space = true; /* White space before any text is dropped. */
    litryn_text_cursor mapping_at = {0};
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        litryn_authored_handle note;
        size_t note_generated;
        TRY(litryn_native_enclosing(items->typography, authored, m.context,
                                    litryn_native_form(LITRYN_AUTHORED_CORE_FOOTNOTE) |
                                        litryn_native_form(LITRYN_AUTHORED_CORE_ENDNOTE),
                                    LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK,
                                    LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK, &note,
                                    &note_generated));
        if (!m.logical_length || litryn_authored_handle_is_valid(note) ||
            note_generated != SIZE_MAX || m.logical_start + m.logical_length > items->utf8_length)
        {
            continue;
        }
        const size_t end = m.logical_start + m.logical_length;
        litryn_text_cursor held = {0};
        const unsigned char *text =
            litryn_text_bytes_at(items, &held, m.logical_start, m.logical_length);
        if (!text)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_text_object_cursor o = litryn_text_sequence_object(items->chunks, m.logical_start);
        for (size_t at = m.logical_start; at < end;)
        {
            if (o.object && o.logical_start == at)
            {
                if (o.object->math && o.object->math_length)
                {
                    TRY(litryn_vector_append(&p->semantic_bytes, o.object->notation,
                                             o.object->math_length));
                    space = false;
                }
                at += litryn_text_object_length(o.object);
                litryn_text_object_next(&o);
                continue;
            }
            const unsigned char *b = text + (at - m.logical_start);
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

/* The language a context resolved, kept once per run of equal values: its bytes appended to the
 * semantic bytes at *offset, and held in p's names at *kept, unless they are *kept already. */
static litryn_result keep_language(litryn_native_presentation *p,
                                   const litryn_typography_result *typography,
                                   const litryn_typography_context *context, size_t first,
                                   size_t *offset, size_t *length, const char **kept)
{
    const char *text = NULL;
    TRY(litryn_typography_get_text(typography, context->values->language, &text));
    const size_t size = context->values->language.length;
    /* Kept only where this paragraph wrote it (from `first` on): its chunk holds its own bytes. */
    if (*length == size && size && *kept && !memcmp(*kept, text, size) &&
        *offset - first < p->semantic_bytes.length - first) /* Modular: before `first` is past. */
    {
        return LITRYN_OK;
    }
    *offset = p->semantic_bytes.length;
    *length = size;
    TRY(litryn_held_text_hold(&p->names, text, size, kept));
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
 * its body's tag once one is made; a footnote's Note, and its number among the notes when a mark
 * made it (else SIZE_MAX). */
typedef struct semantic_level
{
    size_t generated, tag, body, number;
    litryn_authored_handle node;
    bool item, note;
} semantic_level;

/* A tag's number, as the walk counts the window's tags from the first and a chunk's records its
 * own; or what a chunk calls one made before it by, that no tag added or removed between them
 * moves: a level open where it starts, by its place (REF_OPEN and twice it, one more for its
 * item's body), the figure read there (REF_FIGURE), or a Note a mark made, by its number among the
 * notes (REF_NOTE and it). SIZE_MAX is none. */
#define REF_OPEN (SIZE_MAX / 4 + 1)
#define REF_FIGURE (REF_OPEN + 2 * STORY_PATH)
#define REF_NOTE (SIZE_MAX / 2 + 1)

/* The levels and language bytes one paragraph's semantic lists hand the next at most
 * (semantic_handed): a paragraph reading in more, or in a longer language tag, is never made
 * alone. */
#define SEMANTIC_LEVELS 6u
#define SEMANTIC_LANGUAGE 48u

/* A level handed on (semantic_level): whether its item's body is made, neither tag, which its
 * place names (REF_OPEN), and whether a context tells it apart (story_path.generated), not which.
 */
typedef struct handed_level
{
    size_t number;
    litryn_authored_handle node;
    bool item, note, body, generated;
} handed_level;

/* What one paragraph's semantic lists hand the next, the chunk driver's prefix value: the
 * structure left open, the figure it is in, the language a tag reads (its bytes, which an
 * earlier paragraph wrote) and the next note whose body is read. It names no tag and no context, so
 * a chunk hands on what it did however many stand before it: the contexts are those of the
 * paragraph before the next (semantic_resume). Written over zeros, so two equal ones are equal byte
 * for byte. */
typedef struct semantic_handed
{
    handed_level open[SEMANTIC_LEVELS];
    size_t depth; /* SIZE_MAX: more than it holds. */
    size_t language_length, next_note;
    litryn_authored_handle figure;
    bool figure_generated, figure_tagged, figure_by_caption;
    unsigned char language_bytes[SEMANTIC_LANGUAGE];
} semantic_handed;

/* The numbered spaces of the semantic lists' chunks (litryn_driver_chunk.count). Records name
 * tags, bytes and notes by number, later paragraphs' records those of earlier ones. */
enum
{
    SEMANTIC_TAGS,
    SEMANTIC_LINKS,
    SEMANTIC_SPANS,
    SEMANTIC_FORMULAS,
    SEMANTIC_BYTES,
    SEMANTIC_NOTES
};

/* A Note of the story's, by its number among its notes: its mark's node and key, and its tag, as
 * the walk names it. */
typedef struct story_note
{
    litryn_authored_handle owner;
    size_t generated, tag;
} story_note;

/* A level's tags: its own and its item's body's, and for a Note its number (semantic_level). */
typedef struct level_tags
{
    size_t tag, body, number;
} level_tags;

/* A paragraph of the window (semantic_walk): where its records start in each of the window's
 * lists, the tags open there, and what it hands the next (semantic_hand). */
typedef struct window_paragraph
{
    size_t paragraph; /* SIZE_MAX: the chunk past the last, which holds no records. */
    size_t first[LITRYN_DRIVER_SPACES];
    size_t level, depth; /* The levels', in the window's (semantic_walk.levels). */
    size_t figure;
    semantic_handed handed;
} window_paragraph;

struct semantic_stage;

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
    size_t language, language_length;
    size_t next_note;
    /* The link the context last asked is in. */
    litryn_authored_handle held;
    size_t held_generated, held_context;
    /* Links and spans before these are another paragraph's: `crossed` when this one lengthens
     * one of them. */
    size_t first_link, first_span;
    litryn_stage_count *counted; /* Paragraphs read and taken, lines walked. */
    /* The window: the records not yet sealed in chunks (semantic_seal), in p's lists, numbered
     * from the window's first; a tag an earlier window made is named by what it is there (REF_OPEN)
     * and a note by its number in the story, `notes_before` of them made before the window.
     * Without `sealing` the window holds the whole story: the flat lists, the oracle of the
     * chunks' records. */
    size_t notes_before;
    litryn_vector window; /* window_paragraph, one per paragraph it holds. */
    litryn_vector levels; /* level_tags, those open where each of them starts. */
    /* The language's bytes, held in p's names, which `language` numbers in the window. */
    const char *language_text;
    /* Read whole: the Notes of the windows sealed so far (story_note). Made by the driver: none,
     * the stage finds them, and a body read out of its marks' order cannot be made alone
     * (`refused`). */
    litryn_vector notes;
    struct semantic_stage *stage;
    bool figure_by_caption;
    bool crossed;
    bool sealing;
    bool refused;
} semantic_walk;

/* Tag `tag` of the window. */
static litryn_native_tag *tag_at(const semantic_walk *w, size_t tag)
{
    return (litryn_native_tag *)w->p->tags.data + tag;
}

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
                                pass ? litryn_native_form(LITRYN_AUTHORED_CORE_ITEM) |
                                           litryn_native_form(LITRYN_AUTHORED_CORE_FOOTNOTE) |
                                           litryn_native_form(LITRYN_AUTHORED_CORE_ENDNOTE)
                                     : litryn_native_form(LITRYN_AUTHORED_CORE_HEADING) |
                                           litryn_native_form(LITRYN_AUTHORED_CORE_FIGURE),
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

static litryn_result stage_note(const struct semantic_stage *st, size_t number, story_note *out,
                                bool *found);

/* The story's Note `number`: *found false past the notes made so far. */
static litryn_result note_number(semantic_walk *w, size_t number, story_note *out, bool *found)
{
    *found = false;
    const size_t base = w->notes_before;
    const litryn_native_presentation *p = w->p;
    if (number - base < p->semantic_notes.length) /* Modular: below the base is past the count. */
    {
        const note_place *n = (const note_place *)p->semantic_notes.data + (number - base);
        *out = (story_note){n->owner, n->generated, n->tag};
        *found = true;
        return LITRYN_OK;
    }
    if (number >= base)
    {
        return LITRYN_OK;
    }
    if (w->notes.element_size)
    {
        *found = number < w->notes.length;
        *out = *found ? ((const story_note *)w->notes.data)[number] : (story_note){0};
    }
    else if (w->stage)
    {
        TRY(stage_note(w->stage, number, out, found));
    }
    return LITRYN_OK;
}

/* A body read out of its marks' order: the last Note made for its node, as note_number numbers
 * it, *note SIZE_MAX for none. Made by the driver, the notes before the window are not searched:
 * the paragraph is then refused alone. */
static litryn_result note_any(semantic_walk *w, litryn_authored_handle owner, size_t generated,
                              size_t *number, size_t *note)
{
    const litryn_native_presentation *p = w->p;
    const size_t base = w->notes_before;
    const size_t count = base + p->semantic_notes.length;
    const bool whole = w->notes.element_size != 0;
    for (size_t n = count; n-- > (whole ? 0 : base) && *note == SIZE_MAX;)
    {
        story_note made;
        bool found = false;
        TRY(note_number(w, n, &made, &found));
        if (found && litryn_authored_handle_equal(made.owner, owner) && made.generated == generated)
        {
            *number = n;
            *note = made.tag;
            w->next_note = n + 1 > w->next_note ? n + 1 : w->next_note;
        }
    }
    w->refused |= *note == SIZE_MAX && !whole && base;
    return LITRYN_OK;
}

/* Paragraph i's semantic lists (collect_semantics): its tags, links, spans, formulas and bytes,
 * the Notes its marks make, its own tag in paragraph_tags and its labels in paragraph_labels. */
static litryn_result semantic_paragraph(semantic_walk *w, size_t i)
{
    ++w->counted->made;
    litryn_native_presentation *p = w->p;
    const litryn_text_itemization_view *items = w->items;
    const litryn_authored_result *authored = w->authored;
    const litryn_text_paragraph q_at = litryn_text_paragraph_get(items, i);
    const litryn_text_paragraph *q = &q_at;
    const litryn_typography_context *context = litryn_text_context_at(items, q->context);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    story_path path;
    TRY(paragraph_path(items->typography, authored, q->context, &path));
    if (!i)
    {
        /* The story's language: its outermost context below the baseline. */
        litryn_typography_context top;
        TRY(litryn_typography_get_context(items->typography, q->context, &top));
        while (top.parent.held != LITRYN_TYPOGRAPHY_NONE)
        {
            litryn_typography_context up;
            TRY(litryn_typography_get_context(items->typography, top.parent.held, &up));
            if (up.parent.held == LITRYN_TYPOGRAPHY_NONE)
            {
                break;
            }
            top = up;
        }
        size_t language = 0;
        const char *kept = NULL;
        p->language_length = 0;
        TRY(keep_language(p, items->typography, &top, 0, &language, &p->language_length, &kept));
        p->language = language; /* The story's first bytes. */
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
            size_t number = SIZE_MAX;
            /* Bodies come in their marks' order: the next one first, else any. */
            story_note next;
            bool found = false;
            TRY(note_number(w, w->next_note, &next, &found));
            if (found && litryn_authored_handle_equal(next.owner, path.nodes[k]) &&
                next.generated == path.generated[k])
            {
                number = w->next_note++;
                note = next.tag;
            }
            if (note == SIZE_MAX)
            {
                TRY(note_any(w, path.nodes[k], path.generated[k], &number, &note));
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
            w->open[w->depth].number = number;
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
        litryn_native_tag *opened = tag_at(w, tag);
        opened->row_span = path.row_spans[k];
        opened->column_span = path.column_spans[k];
        w->open[w->depth].node = path.nodes[k];
        w->open[w->depth].generated = path.generated[k];
        w->open[w->depth].tag = tag;
        w->open[w->depth].number = SIZE_MAX;
        w->open[w->depth].body = SIZE_MAX;
        w->open[w->depth].note = false;
        w->open[w->depth++].item = path.items[k];
    }
    size_t tag = SIZE_MAX;
    const size_t made_from = p->tags.length; /* This paragraph's tags. */
    const bool text = q->record->kind == LITRYN_TEXT_PARAGRAPH_TEXT;
    /* A figure's tag opens at its first paragraph: its picture, or its caption when that is
     * written first, and the picture then shares it. */
    /* An authored figure is its node; a generated one (doc.figure) its context. */
    const bool figured =
        litryn_authored_handle_is_valid(path.figure) || path.generated_figure != SIZE_MAX;
    const bool same_figure = figured && litryn_authored_handle_equal(w->figure, path.figure) &&
                             w->generated_figure == path.generated_figure;
    if (!same_figure)
    {
        /* A figure's paragraphs stand together: the last one's is read. */
        w->figure = litryn_authored_handle_null();
        w->generated_figure = w->figure_tag = SIZE_MAX;
        w->figure_by_caption = false;
    }
    const bool caption_first =
        text && path.caption && !q->record->object && figured && !same_figure;
    if ((q->record->object && !(same_figure && w->figure_by_caption)) || caption_first)
    {
        /* A figure whose alternative text is written as empty is decoration, as in HTML. Its
         * picture, the \\image or \\group in its body, holds it. */
        const litryn_authored_handle owner = q->record->object ? q->owner : path.figure;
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
        w->figure = path.figure;
        w->generated_figure = path.generated_figure;
        w->figure_by_caption = caption_first;
        if ((!alt_stated && !anchored) || alt_length)
        {
            size_t parent = SIZE_MAX;
            TRY(container(w, &parent));
            size_t made = SIZE_MAX;
            TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_FIGURE, 0, parent, &made));
            litryn_native_tag *added = tag_at(w, made);
            added->alt = alt_start;
            added->alt_length = alt_length;
            added->has_alt = alt_length != 0;
            /* Its picture reads after a caption written first, else before its caption
             * (litryn_text_svg_tag.key). */
            added->key = caption_first ? 1 : 0;
            w->figure_tag = made;
            /* In the figure's own language, whichever of its paragraphs opens it. */
            const litryn_typography_context *own =
                litryn_text_context_at(items, path.figure_context);
            if (own)
            {
                TRY(keep_language(p, items->typography, own,
                                  ((const window_paragraph *)w->window.data)[w->window.length - 1]
                                      .first[SEMANTIC_BYTES],
                                  &w->language, &w->language_length, &w->language_text));
                tag_at(w, made)->language = w->language;
                tag_at(w, made)->language_length = w->language_length;
            }
        }
    }
    if (q->record->object)
    {
        tag = w->figure_tag;
    }
    else if (text && q->record->list_marker && w->depth && w->open[w->depth - 1].note)
    {
        /* A footnote's number where it is set repeats its mark, which is its Note's Lbl. */
    }
    else if (text && q->record->list_marker && w->depth)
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
            tag_at(w, tag)->key = w->figure_by_caption ? 0 : SIZE_MAX / 2;
        }
    }
    else if (text)
    {
        size_t parent = SIZE_MAX;
        TRY(container(w, &parent));
        TRY(add_tag(p,
                    q->record->heading_level ? LITRYN_TEXT_SVG_ROLE_H
                    : context->literal == LITRYN_TYPOGRAPHY_LITERAL_LISTING
                        ? LITRYN_TEXT_SVG_ROLE_CODE
                        : LITRYN_TEXT_SVG_ROLE_P,
                    q->record->heading_level, parent, &tag));
        /* The text after a block inside its paragraph (LANGUAGE §12). */
        tag_at(w, tag)->continues = q->record->continues && q->record->continues_lead;
        if (q->record->heading_level && !q->record->continues)
        {
            size_t title = 0;
            size_t title_length = 0;
            TRY(heading_title(p, items, authored, i, &title, &title_length));
            tag_at(w, tag)->title = title;
            tag_at(w, tag)->title_length = title_length;
        }
    }
    /* A tag takes the language of the paragraph that made it, a Figure its figure's (above): a
     * picture sharing the figure tag its caption made (another paragraph's, perhaps another
     * chunk's) leaves it as it is. */
    if (tag < REF_OPEN && tag >= made_from && tag != w->figure_tag)
    {
        TRY(keep_language(
            p, items->typography, context,
            ((const window_paragraph *)w->window.data)[w->window.length - 1].first[SEMANTIC_BYTES],
            &w->language, &w->language_length, &w->language_text));
        litryn_native_tag *added = tag_at(w, tag);
        added->language = w->language;
        added->language_length = w->language_length;
    }
    litryn_text_cursor mapping_at = {0};
    for (size_t j = q->first_mapping; j < q->first_mapping + q->mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        if (!m.logical_length)
        {
            continue;
        }
        if (m.context != w->held_context)
        {
            TRY(litryn_native_enclosing(items->typography, authored, m.context,
                                        litryn_native_form(LITRYN_AUTHORED_CORE_LINK) |
                                            litryn_native_form(LITRYN_AUTHORED_CORE_REF),
                                        LITRYN_TYPOGRAPHY_SEMANTIC_LINK,
                                        LITRYN_TYPOGRAPHY_SEMANTIC_LINK, &w->held,
                                        &w->held_generated));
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
            tag_at(w, link_tag)->key = m.logical_start;
            tag_at(w, link_tag)->logical_key = true;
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
    for (size_t j = q->first_mapping; tag != SIZE_MAX && j < q->first_mapping + q->mapping_count;
         ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        const litryn_typography_context *c = litryn_text_context_at(items, m.context);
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
                litryn_native_tag *added = tag_at(w, picture_tag);
                added->key = m.logical_start;
                added->logical_key = true;
                added->alt = alt_start;
                added->alt_length = alt_length;
                added->has_alt = true;
                const litryn_native_span picture = {picture_tag, m.logical_start,
                                                    litryn_text_object_length(in_text)};
                TRY(litryn_vector_append(&p->spans, &picture, 1));
                continue;
            }
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK)
        {
            const note_place *placed =
                p->semantic_notes.length
                    ? (const note_place *)p->semantic_notes.data + p->semantic_notes.length - 1
                    : NULL;
            if (placed && after && last->tag == placed->label &&
                litryn_authored_handle_equal(placed->owner, c->owner) &&
                placed->generated == note_key(items->typography, m.context))
            {
                w->crossed |= p->spans.length - 1 < w->first_span;
                last->logical_length += m.logical_length; /* One mark of several runs. */
                continue;
            }
            note_place note = {c->owner, note_key(items->typography, m.context), SIZE_MAX,
                               SIZE_MAX};
            TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_NOTE, 0, parent, &note.tag));
            tag_at(w, note.tag)->key = m.logical_start;
            tag_at(w, note.tag)->logical_key = true;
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
            (own_length == w->language_length && !memcmp(w->language_text, own, own_length)))
        {
            continue;
        }
        const litryn_native_tag *before = after ? tag_at(w, last->tag) : NULL;
        if (before && before->role == LITRYN_TEXT_SVG_ROLE_SPAN && before->parent == parent &&
            before->language_length == own_length &&
            !memcmp(bytes + before->language, own, own_length))
        {
            w->crossed |= p->spans.length - 1 < w->first_span;
            last->logical_length += m.logical_length;
            continue;
        }
        size_t span = SIZE_MAX;
        TRY(add_tag(p, LITRYN_TEXT_SVG_ROLE_SPAN, 0, parent, &span));
        const size_t at = p->semantic_bytes.length;
        TRY(litryn_vector_append(&p->semantic_bytes, own, own_length));
        litryn_native_tag *added = tag_at(w, span);
        added->key = m.logical_start;
        added->logical_key = true;
        added->language = at;
        added->language_length = own_length;
        const litryn_native_span run = {span, m.logical_start, m.logical_length};
        TRY(litryn_vector_append(&p->spans, &run, 1));
    }
    /* Maths (LANGUAGE §12): each object a Formula among its paragraph's text, inside the
     * link it is written in, its TeX source its alternative text and what it reads as. */
    for (litryn_text_object_cursor o = litryn_text_sequence_object(items->chunks, q->logical_start);
         tag != SIZE_MAX && o.object && o.logical_start < q->logical_start + q->logical_length;
         litryn_text_object_next(&o))
    {
        const litryn_text_object *object = o.object;
        if (!object->math)
        {
            continue;
        }
        size_t parent = tag;
        const litryn_native_link *made = p->links.data;
        for (size_t k = p->links.length; k-- > 0 && made[k].logical_start >= q->logical_start;)
        {
            if (made[k].tag != SIZE_MAX && made[k].logical_start <= o.logical_start &&
                o.logical_start < made[k].logical_start + made[k].logical_length)
            {
                parent = made[k].tag;
                break;
            }
        }
        /* A Span is inside its link: a formula in one reads inside it. */
        const litryn_native_span *runs = p->spans.data;
        for (size_t k = p->spans.length; k-- > 0 && runs[k].logical_start >= q->logical_start;)
        {
            if (tag_at(w, runs[k].tag)->role == LITRYN_TEXT_SVG_ROLE_SPAN &&
                runs[k].logical_start <= o.logical_start &&
                o.logical_start < runs[k].logical_start + runs[k].logical_length)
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
            TRY(litryn_vector_append(&p->semantic_bytes, object->notation, object->math_length));
        }
        litryn_native_tag *added = tag_at(w, formula_tag);
        added->key = o.logical_start;
        added->logical_key = true;
        added->alt = notation;
        added->alt_length = object->math_length;
        added->has_alt = true;
        const litryn_native_formula formula = {.tag = formula_tag,
                                               .logical_start = o.logical_start,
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
        out->open[k].generated = w->open[k].generated != SIZE_MAX;
        out->open[k].number = w->open[k].number;
        out->open[k].node = w->open[k].node;
        out->open[k].item = w->open[k].item;
        out->open[k].note = w->open[k].note;
        out->open[k].body = w->open[k].body != SIZE_MAX;
    }
    out->figure_generated = w->generated_figure != SIZE_MAX;
    out->figure_tagged = w->figure_tag != SIZE_MAX;
    out->language_length = w->language_length;
    out->next_note = w->next_note;
    out->figure = w->figure;
    out->figure_by_caption = w->figure_by_caption;
    if (held && w->language_length)
    {
        memcpy(out->language_bytes, w->language_text, w->language_length);
    }
}

/* The tag of open level k and, if `body`, of its item's body, as a window past the one that made
 * them names them (REF_OPEN, a mark's Note by its number). */
static void level_named(semantic_level *level, size_t k, bool body)
{
    level->tag = level->number != SIZE_MAX ? REF_NOTE + level->number : REF_OPEN + 2 * k;
    level->body = body ? REF_OPEN + 2 * k + 1 : SIZE_MAX;
}

/* The walk as `prefix` (a semantic_handed, as the driver holds it: unaligned) hands it on to
 * paragraph `next`, the contexts it is told apart by those of the one before: *held false when it
 * holds less than was handed. */
static litryn_result semantic_resume(semantic_walk *w, const void *prefix, size_t next, bool *held)
{
    semantic_handed handed;
    memcpy(&handed, prefix, sizeof(handed));
    const semantic_handed *in = &handed;
    *held = in->depth != SIZE_MAX;
    if (!*held)
    {
        return LITRYN_OK;
    }
    TRY(litryn_held_text_hold(&w->p->names, (const char *)in->language_bytes, in->language_length,
                              &w->language_text));
    bool generated = in->figure_generated;
    for (size_t k = 0; k < in->depth; ++k)
    {
        generated |= in->open[k].generated;
    }
    story_path path = {.generated_figure = SIZE_MAX};
    if (generated)
    {
        const litryn_text_paragraph before =
            litryn_text_paragraph_get(w->items, next - 1); /* Something was handed. */
        TRY(paragraph_path(w->items->typography, w->authored, before.context, &path));
        if (path.depth != in->depth)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t k = 0; k < in->depth; ++k)
    {
        const handed_level *l = &in->open[k];
        w->open[k] = (semantic_level){.generated = l->generated ? path.generated[k] : SIZE_MAX,
                                      .number = l->number,
                                      .node = l->node,
                                      .item = l->item,
                                      .note = l->note};
        level_named(&w->open[k], k, l->body);
    }
    w->depth = in->depth;
    w->generated_figure = in->figure_generated ? path.generated_figure : SIZE_MAX;
    w->figure_tag = in->figure_tagged ? REF_FIGURE : SIZE_MAX;
    w->language = SIZE_MAX; /* No byte of the window's. */
    w->language_length = in->language_length;
    w->next_note = in->next_note;
    w->figure = in->figure;
    w->figure_by_caption = in->figure_by_caption;
    return LITRYN_OK;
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

/* Tag number `tag` of the window as the chunk of paragraph `wp` holds it (REF_OPEN); `wp + 1` is
 * where it ends. False when it is no tag of its own, nor one open where it starts, nor the Note of
 * a mark before it that it reads in. */
static bool held_ref(const semantic_walk *w, const window_paragraph *wp, size_t tag, size_t *out)
{
    const size_t first = wp->first[SEMANTIC_TAGS];
    if (tag >= REF_OPEN || tag >= first)
    {
        *out = tag >= REF_OPEN ? tag : tag - first; /* Another window's, or none: named already. */
        return true;
    }
    for (size_t end = 0; end < 2; ++end)
    {
        const level_tags *open = (const level_tags *)w->levels.data + wp[end].level;
        for (size_t k = 0; k < wp[end].depth; ++k)
        {
            const bool numbered = open[k].tag == tag && open[k].number != SIZE_MAX;
            if (numbered || (end == 0 && (open[k].tag == tag || open[k].body == tag)))
            {
                *out = numbered             ? REF_NOTE + open[k].number
                       : open[k].tag == tag ? REF_OPEN + 2 * k
                                            : REF_OPEN + 2 * k + 1;
                return true;
            }
        }
    }
    *out = REF_FIGURE;
    return wp->figure == tag;
}

/* A chunk's records as the driver holds them (litryn_driver_build_record): one allocation, counted
 * holds and the length of the bytes after it, freed by the last holder in the allocator it was
 * made in, which outlives every sequence holding it. */
typedef struct semantic_record
{
    size_t holds, length;
    litryn_allocator allocator;
} semantic_record;

/* The bytes start past the head, aligned for any record in them. */
#define RECORD_HEAD \
    ((sizeof(semantic_record) + _Alignof(max_align_t) - 1) / _Alignof(max_align_t) * \
     _Alignof(max_align_t))

static void record_hold(void *user, const void *record)
{
    (void)user;
    ++((semantic_record *)(void *)record)->holds;
}

static void record_drop(void *user, const void *record)
{
    (void)user;
    semantic_record *r = (semantic_record *)(void *)record;
    if (!--r->holds)
    {
        litryn_deallocate(r->allocator, r, RECORD_HEAD + r->length, _Alignof(max_align_t));
    }
}

static const litryn_driver_records semantic_records = {.hold = record_hold, .drop = record_drop};

/* A chunk's record bytes, NULL for none, and their length. */
static const unsigned char *blob(const litryn_driver_chunk *c)
{
    return c->record ? (const unsigned char *)c->record + RECORD_HEAD : NULL;
}

static size_t blob_length(const litryn_driver_chunk *c)
{
    return c->record ? ((const semantic_record *)c->record)->length : 0;
}

/* `length` bytes as the record of the chunk `build` added last. */
static litryn_result build_blob(litryn_driver_build *build, const void *bytes, size_t length)
{
    if (length > SIZE_MAX - RECORD_HEAD)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *made = NULL;
    TRY(litryn_allocate(build->allocator, RECORD_HEAD + length, _Alignof(max_align_t), &made));
    semantic_record *r = made;
    *r = (semantic_record){.holds = 1, .length = length, .allocator = build->allocator};
    memcpy((unsigned char *)made + RECORD_HEAD, bytes, length);
    const litryn_result s = litryn_driver_build_record(build, r);
    record_drop(NULL, r); /* The build holds it now, or it is gone. */
    return s;
}

/* The driver's backdating and verify hooks: chunks of equal records share a shape, and records
 * are equal byte for byte. */
static void semantic_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = blob_length(chunk);
}

static litryn_result semantic_equal(void *user, const litryn_driver_chunk *made,
                                    const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    *equal = blob_length(made) == blob_length(candidate) &&
             (!blob_length(made) || !memcmp(blob(made), blob(candidate), blob_length(made)));
    return LITRYN_OK;
}

/* A chunk's records (semantic_records): its paragraph's own tag (a reference) and its two labels
 * (offsets into its strings, SIZE_MAX for ""), the tag of the figure read where it ends and those
 * of the levels open there, from the first it did not leave as it was; then its tags, links,
 * spans, formulas and notes, its bytes and its strings, every number relative: tags as held_ref
 * holds them, bytes from the chunk's first, logical positions from its paragraph's start, a key so
 * only when it is a logical position. Written over zeros, so two chunks of equal records are equal
 * byte for byte. */
typedef struct held_header
{
    size_t tag;
    size_t labels[2];
    size_t figure;
    unsigned level, level_count;
} held_header;

typedef struct held_level
{
    size_t tag, body;
} held_level;

typedef struct held_link
{
    size_t tag, logical_start, logical_length, uri, uri_length;
    size_t label; /* An offset into the strings, SIZE_MAX for "". */
} held_link;

typedef struct held_layout
{
    size_t tags, links, spans, formulas, notes, bytes, strings, total;
} held_layout;

/* Where each part of a chunk's records stands after its header, for `levels` of those it leaves
 * open, `count` records and `strings` bytes of strings; false past the address space. */
static bool held_place(size_t levels, const size_t count[LITRYN_DRIVER_SPACES], size_t strings,
                       held_layout *out)
{
#define PART(space, type) \
    { \
        (space), sizeof(type), _Alignof(type) \
    }
    const size_t parts[5][3] = {
        PART(SEMANTIC_TAGS, litryn_native_tag), PART(SEMANTIC_LINKS, held_link),
        PART(SEMANTIC_SPANS, litryn_native_span), PART(SEMANTIC_FORMULAS, litryn_native_formula),
        PART(SEMANTIC_NOTES, note_place)};
#undef PART
    size_t at[5];
    size_t total = sizeof(held_header) + levels * sizeof(held_level);
    for (size_t k = 0; k < 5; ++k)
    {
        const size_t records = count[parts[k][0]];
        total = (total + parts[k][2] - 1) / parts[k][2] * parts[k][2];
        if (records > (SIZE_MAX / 4 - total) / parts[k][1])
        {
            return false;
        }
        at[k] = total;
        total += records * parts[k][1];
    }
    if (count[SEMANTIC_BYTES] > SIZE_MAX / 4 - total || strings > SIZE_MAX / 4)
    {
        return false;
    }
    *out = (held_layout){.tags = at[0],
                         .links = at[1],
                         .spans = at[2],
                         .formulas = at[3],
                         .notes = at[4],
                         .bytes = total,
                         .strings = total + count[SEMANTIC_BYTES],
                         .total = total + count[SEMANTIC_BYTES] + strings};
    return true;
}

/* The layout of the records chunk `c` holds: false for none, or bytes that are no such records. */
static bool held_read(const litryn_driver_chunk *c, held_layout *out)
{
    const held_header *header = (const held_header *)(const void *)blob(c);
    return header && blob_length(c) >= sizeof(*header) &&
           held_place(header->level_count, c->count, 0, out) && out->strings <= blob_length(c);
}

/* Window paragraph k's records, those up to `end` (each space's), as its chunk holds them, the
 * first `*bytes` of `out` (of max_align_t, so that every record is aligned). */
static litryn_result held_records(semantic_walk *w, size_t k,
                                  const size_t end[LITRYN_DRIVER_SPACES], litryn_vector *out,
                                  size_t *bytes)
{
    const litryn_native_presentation *p = w->p;
    const window_paragraph *wp = (const window_paragraph *)w->window.data + k;
    const size_t *f = wp->first;
    size_t n[LITRYN_DRIVER_SPACES];
    for (size_t i = 0; i < LITRYN_DRIVER_SPACES; ++i)
    {
        n[i] = end[i] - f[i];
    }
    const size_t logical = litryn_text_paragraph_get(w->items, wp->paragraph).logical_start;
    const level_tags *start = (const level_tags *)w->levels.data + wp[0].level;
    const level_tags *left = (const level_tags *)w->levels.data + wp[1].level;
    size_t level = 0;
    while (level < wp[0].depth && level < wp[1].depth && start[level].tag == left[level].tag &&
           start[level].body == left[level].body)
    {
        ++level;
    }
    const size_t levels = wp[1].depth - level;
    const litryn_native_link *links = (const litryn_native_link *)p->links.data + f[SEMANTIC_LINKS];
    const char *const *labels = (const char *const *)p->paragraph_labels.data + 2 * k;
    size_t strings = strlen(labels[0]) + 1 + strlen(labels[1]) + 1;
    for (size_t i = 0; i < n[SEMANTIC_LINKS]; ++i)
    {
        const size_t length = strlen(links[i].label);
        if (length > SIZE_MAX / 4 - strings)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        strings += length + 1;
    }
    held_layout at;
    if (!held_place(levels, n, strings, &at))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t units = at.total / sizeof(max_align_t) + 1;
    litryn_vector_clear(out);
    TRY(litryn_vector_reserve(out, units));
    unsigned char *b = out->data;
    memset(b, 0, units * sizeof(max_align_t));
    out->length = units;
    *bytes = at.total;
    unsigned char *text = b + at.strings;
    size_t written = 0;
#define STRING(value, into) \
    do \
    { \
        const size_t length_ = strlen(value); \
        (into) = length_ ? written : SIZE_MAX; \
        memcpy(text + written, (value), length_); \
        written += length_ ? length_ + 1 : 0; \
    } while (0)
    bool fits = true;
    held_header *header = (held_header *)(void *)b;
    fits &= held_ref(w, wp, ((const size_t *)p->paragraph_tags.data)[k], &header->tag);
    STRING(labels[0], header->labels[0]);
    STRING(labels[1], header->labels[1]);
    fits &= held_ref(w, wp, wp[1].figure, &header->figure);
    header->level = (unsigned)level;
    header->level_count = (unsigned)levels;
    held_level *open = (held_level *)(void *)(header + 1);
    for (size_t i = 0; i < levels; ++i)
    {
        fits &= held_ref(w, wp, left[level + i].tag, &open[i].tag);
        fits &= held_ref(w, wp, left[level + i].body, &open[i].body);
    }
    const litryn_native_tag *tags = (const litryn_native_tag *)p->tags.data + f[SEMANTIC_TAGS];
    litryn_native_tag *t = (litryn_native_tag *)(void *)(b + at.tags);
    for (size_t i = 0; i < n[SEMANTIC_TAGS]; ++i)
    {
        t[i].role = tags[i].role;
        t[i].level = tags[i].level;
        fits &= held_ref(w, wp, tags[i].parent, &t[i].parent);
        t[i].logical_key = tags[i].logical_key;
        t[i].key = tags[i].logical_key ? tags[i].key - logical : tags[i].key;
        /* An empty string's offset means nothing: zero, so equal records are equal bytes. */
        t[i].alt = tags[i].alt_length ? tags[i].alt - f[SEMANTIC_BYTES] : 0;
        t[i].alt_length = tags[i].alt_length;
        t[i].has_alt = tags[i].has_alt;
        t[i].language = tags[i].language_length ? tags[i].language - f[SEMANTIC_BYTES] : 0;
        t[i].language_length = tags[i].language_length;
        t[i].row_span = tags[i].row_span;
        t[i].column_span = tags[i].column_span;
        t[i].continues = tags[i].continues;
        t[i].title = tags[i].title_length ? tags[i].title - f[SEMANTIC_BYTES] : 0;
        t[i].title_length = tags[i].title_length;
    }
    held_link *l = (held_link *)(void *)(b + at.links);
    for (size_t i = 0; i < n[SEMANTIC_LINKS]; ++i)
    {
        fits &= held_ref(w, wp, links[i].tag, &l[i].tag);
        l[i].logical_start = links[i].logical_start - logical;
        l[i].logical_length = links[i].logical_length;
        l[i].uri = links[i].uri_length ? links[i].uri - f[SEMANTIC_BYTES] : 0;
        l[i].uri_length = links[i].uri_length;
        STRING(links[i].label, l[i].label);
    }
    const litryn_native_span *spans = (const litryn_native_span *)p->spans.data + f[SEMANTIC_SPANS];
    litryn_native_span *r = (litryn_native_span *)(void *)(b + at.spans);
    for (size_t i = 0; i < n[SEMANTIC_SPANS]; ++i)
    {
        fits &= held_ref(w, wp, spans[i].tag, &r[i].tag);
        r[i].logical_start = spans[i].logical_start - logical;
        r[i].logical_length = spans[i].logical_length;
    }
    const litryn_native_formula *formulas =
        (const litryn_native_formula *)p->formulas.data + f[SEMANTIC_FORMULAS];
    litryn_native_formula *m = (litryn_native_formula *)(void *)(b + at.formulas);
    for (size_t i = 0; i < n[SEMANTIC_FORMULAS]; ++i)
    {
        fits &= held_ref(w, wp, formulas[i].tag, &m[i].tag);
        m[i].logical_start = formulas[i].logical_start - logical;
        m[i].logical_length = formulas[i].logical_length;
        m[i].text = formulas[i].text_length ? formulas[i].text - f[SEMANTIC_BYTES] : 0;
        m[i].text_length = formulas[i].text_length;
        m[i].display = formulas[i].display;
    }
    const note_place *notes = (const note_place *)p->semantic_notes.data + f[SEMANTIC_NOTES];
    note_place *o = (note_place *)(void *)(b + at.notes);
    for (size_t i = 0; i < n[SEMANTIC_NOTES]; ++i)
    {
        o[i].owner = notes[i].owner;
        o[i].generated = notes[i].generated;
        fits &= held_ref(w, wp, notes[i].tag, &o[i].tag);
        fits &= held_ref(w, wp, notes[i].label, &o[i].label);
    }
#undef STRING
    if (n[SEMANTIC_BYTES])
    {
        memcpy(b + at.bytes, (const unsigned char *)p->semantic_bytes.data + f[SEMANTIC_BYTES],
               n[SEMANTIC_BYTES]);
    }
    return fits ? LITRYN_OK : LITRYN_ERROR_OVERFLOW;
}

static litryn_result window_init(semantic_walk *w, litryn_allocator a)
{
    TRY(litryn_vector_init(&w->window, a, sizeof(window_paragraph), _Alignof(window_paragraph)));
    return litryn_vector_init(&w->levels, a, sizeof(level_tags), _Alignof(level_tags));
}

static void window_drop(semantic_walk *w)
{
    litryn_vector_destroy(&w->window);
    litryn_vector_destroy(&w->levels);
}

/* A paragraph (paragraph SIZE_MAX: the chunk past the last, or, to seal the window, where its last
 * one ends) opened in the window. */
static litryn_result window_open(semantic_walk *w, size_t paragraph)
{
    window_paragraph wp = {.paragraph = paragraph,
                           .level = w->levels.length,
                           .depth = w->depth,
                           .figure = w->figure_tag};
    semantic_lengths(w->p, wp.first);
    for (size_t k = 0; w->sealing && k < w->depth; ++k)
    {
        const level_tags open = {w->open[k].tag, w->open[k].body, w->open[k].number};
        TRY(litryn_vector_append(&w->levels, &open, 1));
    }
    return litryn_vector_append(&w->window, &wp, 1);
}

/* The window's last paragraph closed: what it hands on. */
static void window_close(semantic_walk *w)
{
    semantic_hand(w, &((window_paragraph *)w->window.data)[w->window.length - 1].handed);
}

/* The window emptied, its tags named from now on by what they are where the next starts. */
static void window_empty(semantic_walk *w)
{
    litryn_native_presentation *p = w->p;
    for (size_t k = 0; k < w->depth; ++k)
    {
        level_named(&w->open[k], k, w->open[k].body != SIZE_MAX);
    }
    w->figure_tag = w->figure_tag == SIZE_MAX ? SIZE_MAX : REF_FIGURE;
    w->language = SIZE_MAX;
    w->notes_before += p->semantic_notes.length;
    p->tags.length = p->links.length = p->spans.length = p->formulas.length = 0;
    p->semantic_bytes.length = p->semantic_notes.length = 0;
    p->paragraph_tags.length = p->paragraph_labels.length = 0;
    w->window.length = w->levels.length = 0;
}

/* The window's paragraphs sealed in chunks of `build`, of the nodes of the realization's chunks
 * from `at` on, each with its records (held_records); the window emptied. */
static litryn_result semantic_seal(semantic_walk *w, litryn_driver_build *build,
                                   litryn_driver_cursor *at, litryn_vector *scratch)
{
    const size_t paragraphs = w->window.length;
    TRY(window_open(w, SIZE_MAX)); /* Where the last one ends. */
    const window_paragraph *wp = w->window.data;
    for (size_t k = 0; k < paragraphs; ++k, litryn_driver_cursor_next(at))
    {
        size_t count[LITRYN_DRIVER_SPACES];
        for (size_t i = 0; i < LITRYN_DRIVER_SPACES; ++i)
        {
            count[i] = wp[k + 1].first[i] - wp[k].first[i];
        }
        litryn_driver_chunk c;
        if (!litryn_driver_cursor_chunk(at, &c))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_driver_build_chunk(build, c.identity, count, &wp[k].handed));
        if (wp[k].paragraph != SIZE_MAX)
        {
            size_t bytes = 0;
            TRY(held_records(w, k, wp[k + 1].first, scratch, &bytes));
            TRY(build_blob(build, scratch->data, bytes));
        }
    }
    const note_place *notes = w->p->semantic_notes.data;
    for (size_t n = 0; w->notes.element_size && n < w->p->semantic_notes.length; ++n)
    {
        const story_note made = {notes[n].owner, notes[n].generated,
                                 REF_NOTE + w->notes_before + n};
        TRY(litryn_vector_append(&w->notes, &made, 1));
    }
    window_empty(w);
    return LITRYN_OK;
}

/* Whether the window's last link or span reaches `next`, so that the next paragraph could
 * lengthen it. */
static bool window_reaches(const semantic_walk *w, size_t next);

/* The story's semantic lists read from its first paragraph, each paragraph a chunk holding its
 * records, of the node of its chunk of `realized`, the sequence made in `a`; with no allocator, or
 * none of `realized`, the window is never sealed and p's lists hold the story's whole. */
static litryn_result semantics_whole(semantic_walk *w, litryn_allocator a,
                                     const litryn_driver_sequence *realized,
                                     litryn_driver_sequence **out)
{
    litryn_native_presentation *p = w->p;
    const size_t paragraphs = w->items->paragraph_count;
    const size_t chunks = realized ? litryn_driver_sequence_count(realized) : 0;
    const bool chunked = realized && a.allocate && chunks == paragraphs + 1;
    semantic_handed handed;
    semantic_hand(w, &handed);
    litryn_driver_build build = {0};
    litryn_driver_cursor at = {0};
    litryn_vector scratch = {0};
    w->sealing = chunked;
    TRY(litryn_vector_init(&scratch, a.allocate ? a : p->names.allocator, sizeof(max_align_t),
                           _Alignof(max_align_t)));
    litryn_result s =
        litryn_vector_init(&w->notes, p->names.allocator, sizeof(story_note), _Alignof(story_note));
    if (s == LITRYN_OK && chunked)
    {
        s = litryn_driver_cursor_begin(realized, 0, &at);
        s = s == LITRYN_OK ? litryn_driver_build_init_records(&build, a, sizeof(handed), &handed,
                                                              &semantic_records, NULL)
                           : s;
    }
    for (size_t i = 0; s == LITRYN_OK && i < (chunked ? chunks : paragraphs); ++i)
    {
        s = window_open(w, i < paragraphs ? i : SIZE_MAX);
        s = s == LITRYN_OK && i < paragraphs ? semantic_paragraph(w, i) : s;
        if (s == LITRYN_OK)
        {
            window_close(w);
        }
        if (s == LITRYN_OK && chunked &&
            (i + 1 >= paragraphs ||
             !window_reaches(w, litryn_text_paragraph_get(w->items, i + 1).logical_start)))
        {
            s = semantic_seal(w, &build, &at, &scratch);
        }
    }
    if (s == LITRYN_OK && chunked)
    {
        s = litryn_driver_build_commit(&build, out);
    }
    litryn_driver_build_destroy(&build);
    litryn_vector_destroy(&scratch);
    litryn_vector_destroy(&w->notes);
    return s;
}

/* A run of the last lists' chunks the view made again in place of others: last chunks [first,
 * end) became `made` chunks, the first of them at `now`. */
typedef struct semantic_range
{
    size_t first, end, made, now;
} semantic_range;

/* The last capture's lists as a later capture's are made from them (semantics_driven). */
typedef struct semantic_stage
{
    semantic_walk *w;
    const litryn_driver_sequence *last; /* The last lists' chunks, last_count of them. */
    size_t last_count;
    /* The realization's chunks: the lists hold one for each. */
    const litryn_driver_sequence *realized;
    litryn_text_itemization_view was; /* What they were read from. */
    size_t shift;   /* The new lists' chunks less the last ones', past the runs made so far. */
    bool first;     /* The first paragraph read again: the story's language with it. */
    bool verifying; /* Reading a chunk only for the driver's oracle (LITRYN_DRIVER_VERIFY). */
    const semantic_walk
        *start; /* A walk before it read anything: the cold one's (semantic_cold). */
    /* The runs the view made again in place of the last one's (semantic_range), ascending and
     * apart: none where it moved nothing. */
    litryn_vector ranges;
    litryn_vector notes; /* story_note, the Notes the runs made, ascending by number. */
    litryn_vector scratch;
    litryn_vector *remade; /* litryn_native_remade, each run made in the walk, ascending. */
} semantic_stage;

/* The first run that ends past last chunk `at` (semantic_range): ends ascend. */
static size_t range_reaching(const semantic_stage *st, size_t at)
{
    const semantic_range *r = st->ranges.data;
    size_t lo = 0;
    size_t hi = st->ranges.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (r[mid].end <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* Last chunk j's records and their layout; none past the last paragraph. */
static litryn_result last_records(const semantic_stage *st, size_t j, litryn_driver_chunk *c,
                                  held_layout *at)
{
    TRY(litryn_driver_sequence_chunk(st->last, j, c));
    *at = (held_layout){0};
    const bool none = !c->count[SEMANTIC_TAGS] && !c->count[SEMANTIC_LINKS] &&
                      !c->count[SEMANTIC_SPANS] && !c->count[SEMANTIC_NOTES];
    return (none && !blob(c)) || held_read(c, at) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result stage_note(const semantic_stage *st, size_t number, story_note *out,
                                bool *found)
{
    *found = false;
    const story_note *made = st->notes.data;
    size_t lo = 0;
    size_t hi = st->notes.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (made[mid].tag < REF_NOTE + number)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo < st->notes.length && made[lo].tag == REF_NOTE + number)
    {
        *out = made[lo];
        *found = true;
        return LITRYN_OK;
    }
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(st->last, totals);
    if (number >= totals[SEMANTIC_NOTES])
    {
        return LITRYN_OK;
    }
    const size_t j = litryn_driver_sequence_find(st->last, SEMANTIC_NOTES, number);
    litryn_driver_chunk c;
    held_layout at;
    TRY(last_records(st, j, &c, &at));
    if (number - c.base[SEMANTIC_NOTES] >= c.count[SEMANTIC_NOTES] || !blob(&c))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const note_place *n =
        (const note_place *)(const void *)(blob(&c) + at.notes) + (number - c.base[SEMANTIC_NOTES]);
    *out = (story_note){n->owner, n->generated, REF_NOTE + number};
    *found = true;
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

/* Whether the window's last link or span reaches `next`. */
static bool window_reaches(const semantic_walk *w, size_t next)
{
    const litryn_native_presentation *p = w->p;
    return semantic_reaches(p->links.data, 0, p->links.length, p->spans.data, 0, p->spans.length,
                            next);
}

/* Whether the last lists' paragraph j's last link or span reaches the start of their next. */
static litryn_result last_reaches(const semantic_stage *st, size_t j, bool *reaches)
{
    *reaches = false;
    if (j + 2 >= st->last_count)
    {
        return LITRYN_OK;
    }
    litryn_driver_chunk c;
    held_layout at;
    TRY(last_records(st, j, &c, &at));
    litryn_text_cursor placed = {0};
    const size_t logical = litryn_text_paragraph_at(&st->was, &placed, j).logical_start;
    const size_t next = litryn_text_paragraph_at(&st->was, &placed, j + 1).logical_start;
    if (c.count[SEMANTIC_LINKS])
    {
        const held_link *l =
            (const held_link *)(const void *)(blob(&c) + at.links) + c.count[SEMANTIC_LINKS] - 1;
        *reaches |= logical + l->logical_start + l->logical_length >= next;
    }
    if (c.count[SEMANTIC_SPANS])
    {
        const litryn_native_span *r =
            (const litryn_native_span *)(const void *)(blob(&c) + at.spans) +
            c.count[SEMANTIC_SPANS] - 1;
        *reaches |= logical + r->logical_start + r->logical_length >= next;
    }
    return LITRYN_OK;
}

/* Whether the window's Notes are those last chunk `then` made, mark for mark: later bodies name
 * them by number. */
static litryn_result notes_kept(const semantic_stage *st, size_t then, bool *kept)
{
    const litryn_native_presentation *p = st->w->p;
    litryn_driver_chunk c;
    held_layout at;
    TRY(last_records(st, then, &c, &at));
    *kept = c.count[SEMANTIC_NOTES] == p->semantic_notes.length;
    const note_place *now = p->semantic_notes.data;
    if (!*kept || !p->semantic_notes.length)
    {
        return LITRYN_OK;
    }
    /* last_records requires a record for any nonempty list of notes. */
    const note_place *was = (const note_place *)(const void *)(blob(&c) + at.notes);
    for (size_t k = 0; *kept && k < p->semantic_notes.length; ++k)
    {
        *kept = litryn_authored_handle_equal(now[k].owner, was[k].owner) &&
                now[k].generated == was[k].generated;
    }
    return LITRYN_OK;
}

/* The new lists' chunk `at` (the paragraph, or none past the last) read again in the window, in
 * place of the last lists' chunk `then` (SIZE_MAX: none alone), the walk as the chunk before it
 * left it. False in *made when it cannot be made alone: it lengthens another paragraph's link or
 * span, or the next could lengthen its last one, now or in the last lists, where the last lists'
 * paragraph before `then` could too; a body read out of its marks' order; its Notes are not the
 * ones `then` made (a later body names them by number); or what it hands on holds more than a
 * prefix value does. */
static litryn_result semantic_again(semantic_stage *st, size_t at, size_t then, bool *made)
{
    semantic_walk *w = st->w;
    *made = false;
    st->first |= at == 0 && !st->verifying;
    const size_t paragraphs = w->items->paragraph_count;
    TRY(window_open(w, at < paragraphs ? at : SIZE_MAX));
    if (at < paragraphs)
    {
        w->first_link = 0;
        w->first_span = 0;
        w->crossed = false;
        w->refused = false;
        TRY(semantic_paragraph(w, at));
        bool reached = false;
        bool before = false;
        if (then != SIZE_MAX)
        {
            TRY(last_reaches(st, then, &reached));
            TRY(then ? last_reaches(st, then - 1, &before) : LITRYN_OK);
        }
        if (w->crossed || w->refused || reached || before ||
            (at + 1 < paragraphs &&
             window_reaches(w, litryn_text_paragraph_get(w->items, at + 1).logical_start)))
        {
            return LITRYN_OK;
        }
    }
    bool kept = true;
    if (then != SIZE_MAX)
    {
        TRY(notes_kept(st, then, &kept));
    }
    window_close(w);
    *made = kept && ((const window_paragraph *)w->window.data)[w->window.length - 1].handed.depth !=
                        SIZE_MAX;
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

/* Last chunks [at, *to) made again in place, from what `prefix` hands into the first: their
 * paragraphs read again (semantic_again), as many as they were but where they hold runs the view
 * made again, as many as those made, each sealed with its records. The driver takes every other
 * chunk by reference. */
static litryn_result semantic_made(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                   unsigned why, const void *prefix, const size_t *bases,
                                   bool *made)
{
    const size_t end = *to;
    semantic_stage *st = user;
    semantic_walk *w = st->w;
    *made = false;
    /* The runs it holds, each whole: part of one alone is never made so. */
    const semantic_range *ranges = st->ranges.data;
    size_t k = range_reaching(st, at);
    bool range = false;
    size_t count = end - at;
    for (; k < st->ranges.length && ranges[k].first < end; ++k)
    {
        if (ranges[k].first < at || ranges[k].end > end)
        {
            return LITRYN_OK;
        }
        range = true;
        count += ranges[k].made - (ranges[k].end - ranges[k].first); /* Modular: exact. */
    }
    /* Verify's chunk is made to be compared and dropped: the walk's state is left as it was. */
    const bool kept = !st->verifying;
    (void)why;
    window_empty(w);
    w->notes_before = bases[SEMANTIC_NOTES];
    const size_t first = at + st->shift; /* Modular: exact. */
    bool held = false;
    TRY(semantic_resume(w, prefix, first, &held));
    if (!held)
    {
        return LITRYN_OK;
    }
    litryn_driver_cursor cursor;
    TRY(litryn_driver_cursor_begin(st->realized, first, &cursor));
    *made = true;
    for (size_t j = 0; *made && j < count; ++j)
    {
        TRY(semantic_again(st, first + j, range ? SIZE_MAX : at + j, made));
        const note_place *notes = w->p->semantic_notes.data;
        for (size_t n = 0; kept && *made && n < w->p->semantic_notes.length; ++n)
        {
            const story_note note = {notes[n].owner, notes[n].generated,
                                     REF_NOTE + w->notes_before + n};
            TRY(litryn_vector_append(&st->notes, &note, 1));
        }
        TRY(*made ? semantic_seal(w, build, &cursor, &st->scratch) : LITRYN_OK);
    }
    if (!*made || !kept)
    {
        return LITRYN_OK;
    }
    const litryn_native_remade run = {at, end, first, count};
    TRY(litryn_vector_append(st->remade, &run, 1));
    st->shift += count - (end - at);
    return LITRYN_OK;
}

/* semantic_made, a chunk made for the driver's oracle (LITRYN_DRIVER_VERIFY) leaving the walk, and
 * what the capture reports it read, as it found them: the real walk goes on from the chunks it
 * made. */
static litryn_result semantic_make(void *user, litryn_driver_build *build, size_t at, size_t *to,
                                   unsigned why, const void *prefix, const size_t *bases,
                                   bool *made)
{
    semantic_stage *st = user;
    if (!(why & LITRYN_DRIVER_VERIFY))
    {
        return semantic_made(user, build, at, to, why, prefix, bases, made);
    }
    semantic_walk *w = st->w;
    const semantic_walk walk = *w;
    const size_t kept[3] = {w->p->language, w->p->language_length, w->p->semantic_paragraphs};
    const litryn_stage_count counted = *w->counted;
    st->verifying = true;
    const litryn_result s = semantic_made(user, build, at, to, why, prefix, bases, made);
    st->verifying = false;
    /* The window's vectors as they are now, holding nothing. */
    const litryn_vector window = w->window;
    const litryn_vector levels = w->levels;
    w->p->semantic_notes.length = 0;
    *w = walk;
    w->window = window;
    w->levels = levels;
    window_empty(w);
    w->p->language = kept[0];
    w->p->language_length = kept[1];
    w->p->semantic_paragraphs = kept[2]; /* What the capture reports it read. */
    *w->counted = counted;
    return s;
}

/* The driver's cold oracle (litryn_driver_stage.cold): the lists made whole from a walk before it
 * read anything, leaving the walk, and what the capture reports it read, as they were. */
static litryn_result semantic_cold(void *user, litryn_allocator allocator,
                                   litryn_driver_sequence **cold)
{
    semantic_stage *st = user;
    litryn_native_presentation *p = st->w->p;
    const size_t kept[3] = {p->language, p->language_length, p->semantic_paragraphs};
    const litryn_stage_count counted = *st->w->counted;
    semantic_walk w = *st->start;
    litryn_result s = window_init(&w, allocator);
    s = s == LITRYN_OK ? semantics_whole(&w, allocator, st->realized, cold) : s;
    window_empty(&w); /* p's lists of it with it. */
    window_drop(&w);
    p->language = kept[0];
    p->language_length = kept[1];
    p->semantic_paragraphs = kept[2];
    *st->w->counted = counted;
    return s;
}

/* The last capture's lists, a chunk for each its view's realization declares: false in *read when
 * the last lists cannot be read so. */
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
                            .last = was->semantic_chunks,
                            .last_count = litryn_driver_sequence_count(was->semantic_chunks),
                            .was = then.records};
    *read = out->last_count == then.paragraph_count + 1;
    return LITRYN_OK;
}

/* The last chunk a chunk the view made again stood in place of: SIZE_MAX inside a run. */
static size_t last_chunk(const semantic_stage *st, size_t made)
{
    const semantic_range *r = st->ranges.data;
    /* The runs standing at or before it now: [0, lo). */
    size_t lo = 0;
    size_t hi = st->ranges.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (r[mid].now <= made)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return made;
    }
    const size_t past = r[lo - 1].now + r[lo - 1].made;
    return made < past ? SIZE_MAX : made - past + r[lo - 1].end;
}

/* The chunks the driver makes again, by their numbers in the last lists, ascending: those of the
 * runs and those the view made again in place of another. */
static litryn_result made_positions(const semantic_stage *st, const litryn_evaluated_taken *taken,
                                    litryn_vector *out)
{
    const semantic_range *ranges = st->ranges.data;
    size_t k = 0;
    for (size_t i = 0; i <= taken->made_count; ++i)
    {
        const bool past = i == taken->made_count;
        const size_t j = past ? st->last_count : last_chunk(st, taken->made[i]);
        if (j == SIZE_MAX)
        {
            continue; /* One a run made. */
        }
        for (; k < st->ranges.length && ranges[k].first < j; ++k)
        {
            for (size_t r = ranges[k].first; r < ranges[k].end; ++r)
            {
                TRY(litryn_vector_append(out, &r, 1));
            }
        }
        if (!past && j >= st->last_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(past ? LITRYN_OK : litryn_vector_append(out, &j, 1));
    }
    return LITRYN_OK;
}

/* The runs the view made again in place of the last one's, as the last lists' chunks
 * (semantic_range): a run of no paragraph stands before the chunk past it, made again with it.
 * False in *ranged when they do not fit the last lists or the `count` chunks the realization
 * holds. */
static litryn_result semantic_ranges(semantic_stage *st, litryn_allocator a,
                                     const litryn_evaluated_taken *taken, size_t count,
                                     bool *ranged)
{
    *ranged = false;
    TRY(litryn_vector_init(&st->ranges, a, sizeof(semantic_range), _Alignof(semantic_range)));
    const size_t runs = taken->moved ? taken->run_count : 0;
    TRY(litryn_vector_reserve_exact(&st->ranges, runs));
    size_t total = st->last_count; /* Modular: exact. */
    size_t last_end = 0;
    for (size_t k = 0; k < runs; ++k)
    {
        const litryn_evaluated_run *r = &taken->runs[k];
        const bool none = !r->was_count;
        if (r->was_first < last_end || r->was_first > st->last_count ||
            r->was_count > st->last_count - r->was_first ||
            (none && r->was_first == st->last_count))
        {
            return LITRYN_OK;
        }
        const semantic_range range = {.first = r->was_first,
                                      .end = r->was_first + r->was_count + none,
                                      .made = r->count + none,
                                      .now = r->first};
        if (k && range.now < ((const semantic_range *)st->ranges.data)[k - 1].now +
                                 ((const semantic_range *)st->ranges.data)[k - 1].made)
        {
            return LITRYN_OK;
        }
        (void)litryn_vector_append(&st->ranges, &range, 1); /* Reserved. */
        total += range.made - (range.end - range.first);
        last_end = range.end;
    }
    *ranged = total == count;
    return LITRYN_OK;
}

/* The lists made by the driver from the last capture's (`was`), when this capture's view took
 * that capture's but for the chunks it made again (litryn_evaluated_taken_from), and, where it
 * moved what follows them, but for the runs it made again in place of the last one's: those
 * paragraphs read again, each later one too while what it is handed differs from what the last
 * lists handed it, and every other chunk, its records relative, the last one's by reference.
 * *driven false, with no lists, when the driver makes them whole. */
static litryn_result semantics_driven(semantic_walk *w, const semantic_walk *start,
                                      litryn_allocator a, bool verify,
                                      const litryn_native_presentation *was,
                                      const litryn_driver_sequence *realized, litryn_vector *remade,
                                      bool *driven)
{
    *driven = false;
    litryn_native_presentation *p = w->p;
    litryn_evaluated_taken taken;
    semantic_stage st;
    bool read = false;
    TRY(semantic_last(w, was, &st, &read));
    st.start = start;
    st.remade = remade;
    const size_t count = litryn_driver_sequence_count(realized);
    if (!read || count != w->items->paragraph_count + 1 ||
        !litryn_evaluated_taken_from(litryn_render_frame_semantics(p->frame),
                                     litryn_render_frame_semantics(was->frame), &taken))
    {
        return LITRYN_OK;
    }
    st.realized = realized;
    bool ranged = false;
    litryn_result s = semantic_ranges(&st, a, &taken, count, &ranged);
    s = s == LITRYN_OK ? litryn_vector_init(&st.notes, a, sizeof(story_note), _Alignof(story_note))
                       : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&st.scratch, a, sizeof(max_align_t), _Alignof(max_align_t))
            : s;
    litryn_vector positions = {0};
    s = s == LITRYN_OK ? litryn_vector_init(&positions, a, sizeof(size_t), _Alignof(size_t)) : s;
    s = s == LITRYN_OK && ranged ? made_positions(&st, &taken, &positions) : s;
    const litryn_driver_change change = {.positions = positions.data,
                                         .position_count = positions.length};
    /* Notes keep their numbers: a later body's Note is found among those before it. */
    const litryn_driver_stage stage = {.user = &st,
                                       .absolute = 1u << SEMANTIC_NOTES,
                                       .read = semantic_read,
                                       .make = semantic_make,
                                       .shape = semantic_shape,
                                       .equal = semantic_equal,
                                       .verify = verify,
                                       .cold = semantic_cold};
    litryn_driver_report report;
    litryn_driver_sequence *out = NULL;
    w->stage = &st;
    w->sealing = true;
    s = s == LITRYN_OK && ranged
            ? litryn_driver_walk(a, was->semantic_chunks, &change, &stage, &report, &out)
            : s;
    w->stage = NULL;
    litryn_vector_destroy(&positions);
    litryn_vector_destroy(&st.notes);
    litryn_vector_destroy(&st.scratch);
    litryn_vector_destroy(&st.ranges);
    if (s != LITRYN_OK || !out || litryn_driver_sequence_count(out) != count)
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

/* The lists as they were before a route that could not make them. */
static void semantics_reset(litryn_native_presentation *p)
{
    p->tags.length = p->links.length = p->spans.length = p->formulas.length = 0;
    p->semantic_bytes.length = p->semantic_notes.length = p->paragraph_tags.length = 0;
    p->paragraph_labels.length = 0;
    p->semantic_paragraphs = 0;
    p->language = p->language_length = 0;
    litryn_driver_sequence_drop(p->semantic_chunks);
    p->semantic_chunks = NULL;
}

litryn_result litryn_native_semantics_paragraph_labels(const litryn_native_presentation *p,
                                                       size_t paragraph,
                                                       litryn_native_label_reader *reader,
                                                       const char *out[2])
{
    if (!p->semantic_chunks)
    {
        if (2 * paragraph + 1 >= p->paragraph_labels.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(out, (const char *const *)p->paragraph_labels.data + 2 * paragraph,
               2 * sizeof(*out));
        return LITRYN_OK;
    }
    /* A kept page or a paragraph with no placed line can leave a gap. Seek across
     * it directly, even when the next label lies ahead of the cursor. */
    litryn_driver_cursor *at = &reader->cursor;
    if (at->sequence != p->semantic_chunks || paragraph < at->index || paragraph - at->index > 1)
    {
        TRY(litryn_driver_cursor_begin(p->semantic_chunks, paragraph, at));
        ++reader->seeks;
    }
    else if (at->index < paragraph)
    {
        litryn_driver_cursor_next(at);
    }
    litryn_driver_chunk c;
    if (!litryn_driver_cursor_chunk(at, &c))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    held_layout place;
    if (!held_read(&c, &place))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const held_header *header = (const held_header *)(const void *)blob(&c);
    const char *strings = (const char *)blob(&c) + place.strings;
    for (size_t k = 0; k < 2; ++k)
    {
        out[k] = header->labels[k] == SIZE_MAX ? "" : strings + header->labels[k];
    }
    return LITRYN_OK;
}

/* What the story's text is and where it goes when followed. Plain data out of the authored tree,
 * resolved here because only this operation has it; the PDF is written long after, from these
 * records. Structure comes from the constructs the text really sits in, never from paint. Each
 * paragraph's records are a chunk of the realization's (semantic_chunks), sealed there numbered
 * relative to it. With the story's last capture `was` they are made from its lists (*taken) by the
 * driver where this capture's view took its view but for the chunks it made again
 * (semantics_driven); otherwise they are read whole. */
litryn_result litryn_native_semantics_collect(litryn_allocator a, litryn_native_presentation *p,
                                              const litryn_document_result *document,
                                              const litryn_source *source,
                                              const litryn_authored_result *authored,
                                              const litryn_live_native_policy *policy,
                                              const litryn_native_presentation *was, bool *taken,
                                              litryn_stage_count *counted)
{
#define INIT(name, type) TRY(litryn_vector_init(&p->name, a, sizeof(type), _Alignof(type)))
    INIT(links, litryn_native_link);
    INIT(formulas, litryn_native_formula);
    INIT(spans, litryn_native_span);
    INIT(labels, litryn_native_label);
    INIT(headings, litryn_native_heading);
    INIT(placed_tables, litryn_native_heading);
    INIT(placed_figures, litryn_native_heading);
    INIT(tags, litryn_native_tag);
    INIT(paragraph_tags, size_t);
    INIT(semantic_notes, note_place);
    INIT(paragraph_labels, const char *);
#undef INIT
    TRY(litryn_vector_init(&p->semantic_bytes, a, 1, 1));
    TRY(litryn_native_places_init(p, a));
    *taken = false;
    litryn_text_itemization_view items;
    litryn_text_display_view display;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &items));
    litryn_text_near near = {0};
    items.near = &near;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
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
                                 .held_context = LITRYN_TYPOGRAPHY_NONE,
                                 .counted = counted};
    semantic_walk w = start;
    TRY(window_init(&w, a));
    p->language = p->language_length = 0;
    const litryn_driver_sequence *realized =
        litryn_content_realization_chunks(litryn_document_realization(document));
    /* Shared by the captures that take them: made where the records they share are
     * (litryn_live_native_policy.records_allocator), and none without one. */
    const litryn_allocator chunks = policy->records_allocator;
    const bool shared = realized && chunks.allocate && was &&
                        was->records.allocate == chunks.allocate &&
                        was->records.user == chunks.user;
    const litryn_stage_count edited = *counted;
    litryn_vector remade = {0};
    litryn_result s = litryn_vector_init(&remade, a, sizeof(litryn_native_remade),
                                         _Alignof(litryn_native_remade));
    if (s != LITRYN_OK)
    {
        window_drop(&w);
        return s;
    }
    s = shared
            ? semantics_driven(&w, &start, a, policy->verify_pages, was, realized, &remade, taken)
            : LITRYN_OK;
    if (s == LITRYN_OK && !*taken)
    {
        semantics_reset(p);
        *counted = edited;
        const litryn_vector window = w.window;
        const litryn_vector levels = w.levels;
        w = start;
        w.window = window;
        w.levels = levels;
        window_empty(&w);
        s = semantics_whole(&w, chunks, realized, &p->semantic_chunks);
    }
    window_drop(&w);
    /* Labels and placed entries, those of the paragraphs the lists took from the last capture. */
    s = s == LITRYN_OK
            ? litryn_native_places(a, p, &items, &display, authored, policy, was,
                                   *taken ? &remade : NULL, policy->verify_pages, counted)
            : s;
    litryn_vector_destroy(&remade);
    return s;
}

/* The tags open where a chunk starts, as the story numbers them, for reading the chunks from the
 * first: the levels' and the figure's. */
typedef struct story_open
{
    held_level level[STORY_PATH];
    size_t figure;
} story_open;

/* A chunk's tag reference (held_ref) as the story numbers it: `base` the chunk's first tag,
 * `open` the tags open there, and `notes` the story's Notes before it. */
static bool story_ref(size_t ref, size_t base, const story_open *open, const litryn_vector *notes,
                      size_t *out)
{
    *out = ref;
    if (ref == SIZE_MAX)
    {
        return true;
    }
    if (ref >= REF_NOTE)
    {
        const bool made = ref - REF_NOTE < notes->length;
        *out = made ? ((const note_place *)notes->data)[ref - REF_NOTE].tag : SIZE_MAX;
        return made;
    }
    if (ref >= REF_FIGURE)
    {
        *out = open->figure;
        return ref == REF_FIGURE;
    }
    const held_level *level = &open->level[ref >= REF_OPEN ? (ref - REF_OPEN) / 2 : 0];
    *out = ref < REF_OPEN ? base + ref : (ref - REF_OPEN) % 2 ? level->body : level->tag;
    return true;
}

/* The chunks' records as the story numbers them, appended to `out`'s lists. */
static litryn_result lists_of_chunks(const litryn_driver_sequence *chunks,
                                     const litryn_text_itemization_view *items,
                                     litryn_native_semantic_lists *out)
{
    litryn_driver_cursor at;
    TRY(litryn_driver_cursor_begin(chunks, 0, &at));
    litryn_driver_chunk c;
    litryn_text_cursor placed = {0};
    story_open open = {.figure = SIZE_MAX};
    for (size_t i = 0; litryn_driver_cursor_chunk(&at, &c); ++i, litryn_driver_cursor_next(&at))
    {
        if (i >= items->paragraph_count)
        {
            continue; /* Past the last paragraph: no records. */
        }
        held_layout lay;
        if (!held_read(&c, &lay))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t *b = c.base;
        const size_t logical = litryn_text_paragraph_at(items, &placed, i).logical_start;
        const char *strings = (const char *)blob(&c) + lay.strings;
        bool fits = true;
        const held_header *header = (const held_header *)(const void *)blob(&c);
        size_t own = SIZE_MAX;
        fits &= story_ref(header->tag, b[SEMANTIC_TAGS], &open, &out->notes, &own);
        TRY(litryn_vector_append(&out->paragraph_tags, &own, 1));
        for (size_t k = 0; k < 2; ++k)
        {
            const char *label = header->labels[k] == SIZE_MAX ? "" : strings + header->labels[k];
            TRY(litryn_vector_append(&out->paragraph_labels, &label, 1));
        }
        /* Notes first: a later record of the chunk may name them. */
        const note_place *notes = (const note_place *)(const void *)(blob(&c) + lay.notes);
        for (size_t k = 0; k < c.count[SEMANTIC_NOTES]; ++k)
        {
            note_place n = notes[k];
            fits &= story_ref(notes[k].tag, b[SEMANTIC_TAGS], &open, &out->notes, &n.tag);
            fits &= story_ref(notes[k].label, b[SEMANTIC_TAGS], &open, &out->notes, &n.label);
            TRY(litryn_vector_append(&out->notes, &n, 1));
        }
        const litryn_native_tag *tags =
            (const litryn_native_tag *)(const void *)(blob(&c) + lay.tags);
        for (size_t k = 0; k < c.count[SEMANTIC_TAGS]; ++k)
        {
            litryn_native_tag t = tags[k];
            fits &= story_ref(tags[k].parent, b[SEMANTIC_TAGS], &open, &out->notes, &t.parent);
            t.key = t.logical_key ? logical + t.key : t.key;
            t.alt += t.alt_length ? b[SEMANTIC_BYTES] : 0;
            t.language += t.language_length ? b[SEMANTIC_BYTES] : 0;
            t.title += t.title_length ? b[SEMANTIC_BYTES] : 0;
            TRY(litryn_vector_append(&out->tags, &t, 1));
        }
        const held_link *links = (const held_link *)(const void *)(blob(&c) + lay.links);
        for (size_t k = 0; k < c.count[SEMANTIC_LINKS]; ++k)
        {
            litryn_native_link l = {
                .logical_start = logical + links[k].logical_start,
                .logical_length = links[k].logical_length,
                .uri = links[k].uri_length ? b[SEMANTIC_BYTES] + links[k].uri : 0,
                .uri_length = links[k].uri_length,
                .label = links[k].label == SIZE_MAX ? "" : strings + links[k].label};
            fits &= story_ref(links[k].tag, b[SEMANTIC_TAGS], &open, &out->notes, &l.tag);
            TRY(litryn_vector_append(&out->links, &l, 1));
        }
        const litryn_native_span *spans =
            (const litryn_native_span *)(const void *)(blob(&c) + lay.spans);
        for (size_t k = 0; k < c.count[SEMANTIC_SPANS]; ++k)
        {
            litryn_native_span r = {.logical_start = logical + spans[k].logical_start,
                                    .logical_length = spans[k].logical_length};
            fits &= story_ref(spans[k].tag, b[SEMANTIC_TAGS], &open, &out->notes, &r.tag);
            TRY(litryn_vector_append(&out->spans, &r, 1));
        }
        const litryn_native_formula *formulas =
            (const litryn_native_formula *)(const void *)(blob(&c) + lay.formulas);
        for (size_t k = 0; k < c.count[SEMANTIC_FORMULAS]; ++k)
        {
            litryn_native_formula f = formulas[k];
            fits &= story_ref(formulas[k].tag, b[SEMANTIC_TAGS], &open, &out->notes, &f.tag);
            f.logical_start += logical;
            f.text += f.text_length ? b[SEMANTIC_BYTES] : 0;
            TRY(litryn_vector_append(&out->formulas, &f, 1));
        }
        TRY(litryn_vector_append(&out->bytes, blob(&c) + lay.bytes, c.count[SEMANTIC_BYTES]));
        /* What it leaves open, each named by what was open where it starts. */
        story_open left = open;
        const held_level *levels = (const held_level *)(const void *)(header + 1);
        fits &= story_ref(header->figure, b[SEMANTIC_TAGS], &open, &out->notes, &left.figure);
        fits &= header->level <= STORY_PATH && header->level_count <= STORY_PATH - header->level;
        for (size_t k = 0; fits && k < header->level_count; ++k)
        {
            held_level *level = &left.level[header->level + k];
            fits &= story_ref(levels[k].tag, b[SEMANTIC_TAGS], &open, &out->notes, &level->tag);
            fits &= story_ref(levels[k].body, b[SEMANTIC_TAGS], &open, &out->notes, &level->body);
        }
        if (!fits)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        open = left;
    }
    return LITRYN_OK;
}

/* The Figure an object in its line's text is read in (its `alt:`): the span starting at its byte;
 * SIZE_MAX for none, or in a turned cell, where its box is not upright. */
static size_t inline_figure_tag(const litryn_native_semantic_lists *lists,
                                const litryn_native_figure *f)
{
    const litryn_native_span *runs = lists->spans.data;
    const litryn_native_tag *tags = lists->tags.data;
    const bool turned = f->axes[0] || f->axes[1] || f->axes[2] || f->axes[3];
    for (size_t k = 0; !turned && k < lists->spans.length; ++k)
    {
        if (runs[k].logical_start == f->logical &&
            tags[runs[k].tag].role == LITRYN_TEXT_SVG_ROLE_FIGURE)
        {
            return runs[k].tag;
        }
    }
    return SIZE_MAX;
}

/* A figure's element's box: where it paints (litryn_native_collect_figures), its nudge in it, in
 * its line's coordinates, or as its page shows it where it stands in another frame than its
 * line. `line` its line. */
static litryn_result figure_box(const litryn_native_figure *f,
                                const litryn_glyph_geometry_line *line, litryn_native_tag *t)
{
    litryn_layout_unit width = 0;
    litryn_layout_unit height = 0;
    TRY(litryn_layout_from_length(f->width, &width));
    TRY(litryn_layout_from_length(f->height, &height));
    t->boxed = true;
    t->page_box = f->displaced;
    t->line = f->displaced ? f->page : f->line;
    if (f->displaced)
    {
        memcpy(t->box, f->page_box, sizeof(t->box));
        return LITRYN_OK;
    }
    t->box[0] = f->apart     ? f->left
                : f->in_line ? f->inline_start + f->nudge[0]
                             : line->inline_origin + f->nudge[0];
    t->box[1] = f->apart     ? f->top
                : f->in_line ? line->baseline - height + f->nudge[1]
                             : line->block_start + f->nudge[1];
    t->box[2] = t->box[0] + width;
    t->box[3] = t->box[1] + height;
    return LITRYN_OK;
}

/* Each display line's tag (its paragraph's), and the boxes of the figures' tags. */
static litryn_result lists_lines(const litryn_native_presentation *p,
                                 const litryn_text_itemization_view *items,
                                 litryn_native_semantic_lists *out)
{
    litryn_text_display_view display;
    TRY(litryn_text_display_get(litryn_render_frame_display(p->frame), &display));
    litryn_text_display_reader display_read = litryn_text_display_read(&display);
    const size_t *paragraph_tags = out->paragraph_tags.data;
    TRY(litryn_vector_reserve_exact(&out->line_tags, display.line_count));
    out->line_tags.length = display.line_count;
    size_t *line_tags = out->line_tags.data;
    for (size_t l = 0; l < display.line_count; ++l)
    {
        const size_t paragraph = litryn_text_display_read_paragraph(&display_read, l);
        if (paragraph >= out->paragraph_tags.length || paragraph >= items->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line_tags[l] = paragraph_tags[paragraph];
    }
    /* A figure's box: the line layout gave it, as wide as authored; the first of several. */
    for (size_t k = 0; k < display.line_count; ++k)
    {
        const size_t line = litryn_text_display_source_line(&display, k);
        const litryn_text_paragraph_record *q = litryn_text_paragraph_of(
            items, litryn_text_display_read_paragraph(&display_read, line));
        const size_t tag = ((const size_t *)out->line_tags.data)[line];
        if (!q->object || tag == SIZE_MAX || ((litryn_native_tag *)out->tags.data)[tag].boxed)
        {
            continue;
        }
        litryn_layout_unit width = 0;
        TRY(litryn_layout_from_length(q->object_width, &width));
        const litryn_glyph_geometry_line l = litryn_text_display_read_line(&display_read, line);
        litryn_native_tag *t = (litryn_native_tag *)out->tags.data + tag;
        t->boxed = true;
        t->line = line;
        t->box[0] = l.inline_origin;
        t->box[1] = l.block_start;
        t->box[2] = l.inline_origin + width;
        t->box[3] = l.block_end;
    }
    /* Then where each picture paints: that figure's own, or its object's in its line of text. One
     * whose line is on no page is read nowhere. */
    const litryn_native_figure *placed = p->figures.data;
    for (size_t f = 0; f < p->figures.length && placed[f].line < display.line_count; ++f)
    {
        const size_t tag = placed[f].in_text
                               ? inline_figure_tag(out, &placed[f])
                               : ((const size_t *)out->line_tags.data)[placed[f].line];
        litryn_native_tag *t = tag == SIZE_MAX ? NULL : (litryn_native_tag *)out->tags.data + tag;
        if (!t || (!placed[f].in_text && (t->page_box || t->line != placed[f].line)))
        {
            continue;
        }
        const litryn_glyph_geometry_line line =
            litryn_text_display_read_line(&display_read, placed[f].line);
        TRY(figure_box(&placed[f], &line, t));
    }
    return LITRYN_OK;
}

litryn_result litryn_native_semantic_lists_init(litryn_native_semantic_lists *out,
                                                litryn_allocator a)
{
    *out = (litryn_native_semantic_lists){0};
#define INIT(name, type) TRY(litryn_vector_init(&out->name, a, sizeof(type), _Alignof(type)))
    INIT(tags, litryn_native_tag);
    INIT(links, litryn_native_link);
    INIT(spans, litryn_native_span);
    INIT(formulas, litryn_native_formula);
    INIT(notes, note_place);
    INIT(paragraph_tags, size_t);
    INIT(paragraph_labels, const char *);
    INIT(line_tags, size_t);
#undef INIT
    return litryn_vector_init(&out->bytes, a, 1, 1);
}

void litryn_native_semantic_lists_destroy(litryn_native_semantic_lists *l)
{
    litryn_vector_destroy(&l->tags);
    litryn_vector_destroy(&l->links);
    litryn_vector_destroy(&l->spans);
    litryn_vector_destroy(&l->formulas);
    litryn_vector_destroy(&l->notes);
    litryn_vector_destroy(&l->paragraph_tags);
    litryn_vector_destroy(&l->paragraph_labels);
    litryn_vector_destroy(&l->line_tags);
    litryn_vector_destroy(&l->bytes);
}

litryn_result litryn_native_semantics_lists(litryn_allocator a, const litryn_native_presentation *p,
                                            litryn_native_semantic_lists *out)
{
    TRY(litryn_native_semantic_lists_init(out, a));
    out->language = p->language;
    out->language_length = p->language_length;
    litryn_evaluated_snapshot view = {0};
    if (!p->frame ||
        litryn_evaluated_get(litryn_render_frame_semantics(p->frame), &view) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    litryn_result s = LITRYN_OK;
    if (p->semantic_chunks)
    {
        s = lists_of_chunks(p->semantic_chunks, &view.records, out);
    }
    else if (p->paragraph_tags.length)
    {
        /* No chunks: the walk's window held the story whole. */
#define COPY(to, from) \
    s = s == LITRYN_OK && p->from.length \
            ? litryn_vector_append(&out->to, p->from.data, p->from.length) \
            : s
        COPY(tags, tags);
        COPY(links, links);
        COPY(spans, spans);
        COPY(formulas, formulas);
        COPY(notes, semantic_notes);
        COPY(paragraph_tags, paragraph_tags);
        COPY(paragraph_labels, paragraph_labels);
        COPY(bytes, semantic_bytes);
#undef COPY
    }
    s = s == LITRYN_OK && out->paragraph_tags.length ? lists_lines(p, &view.records, out) : s;
    if (s != LITRYN_OK)
    {
        litryn_native_semantic_lists_destroy(out);
    }
    return s;
}

litryn_result litryn_native_semantics_flat(litryn_allocator a, litryn_native_presentation *p,
                                           const litryn_document_result *document,
                                           const litryn_source *source,
                                           const litryn_authored_result *authored,
                                           const litryn_live_native_policy *policy,
                                           litryn_native_semantic_lists *out)
{
    litryn_live_native_policy flat = *policy;
    flat.records_allocator = (litryn_allocator){0};
    bool taken = false;
    litryn_stage_count counted = {0};
    TRY(litryn_native_semantics_collect(a, p, document, source, authored, &flat, NULL, &taken,
                                        &counted));
    return litryn_native_semantics_lists(a, p, out);
}

/* Two lists field by field: their padding is never written alike. */
bool litryn_native_semantic_lists_equal(const litryn_native_semantic_lists *x,
                                        const litryn_native_semantic_lists *y)
{
    if (x->tags.length != y->tags.length || x->links.length != y->links.length ||
        x->spans.length != y->spans.length || x->formulas.length != y->formulas.length ||
        x->notes.length != y->notes.length || x->bytes.length != y->bytes.length ||
        x->paragraph_tags.length != y->paragraph_tags.length ||
        x->paragraph_labels.length != y->paragraph_labels.length ||
        x->line_tags.length != y->line_tags.length || x->language != y->language ||
        x->language_length != y->language_length ||
        (x->bytes.length && memcmp(x->bytes.data, y->bytes.data, x->bytes.length)) ||
        (x->paragraph_tags.length && memcmp(x->paragraph_tags.data, y->paragraph_tags.data,
                                            x->paragraph_tags.length * sizeof(size_t))) ||
        (x->line_tags.length &&
         memcmp(x->line_tags.data, y->line_tags.data, x->line_tags.length * sizeof(size_t))))
    {
        return false;
    }
    const litryn_native_link *lx = x->links.data;
    const litryn_native_link *ly = y->links.data;
    for (size_t i = 0; i < x->links.length; ++i)
    {
        if (lx[i].tag != ly[i].tag || lx[i].logical_start != ly[i].logical_start ||
            lx[i].logical_length != ly[i].logical_length ||
            (lx[i].uri_length && lx[i].uri != ly[i].uri) || lx[i].uri_length != ly[i].uri_length ||
            strcmp(lx[i].label, ly[i].label))
        {
            return false;
        }
    }
    const litryn_native_span *rx = x->spans.data;
    const litryn_native_span *ry = y->spans.data;
    for (size_t i = 0; i < x->spans.length; ++i)
    {
        if (rx[i].tag != ry[i].tag || rx[i].logical_start != ry[i].logical_start ||
            rx[i].logical_length != ry[i].logical_length)
        {
            return false;
        }
    }
    const litryn_native_formula *fx = x->formulas.data;
    const litryn_native_formula *fy = y->formulas.data;
    for (size_t i = 0; i < x->formulas.length; ++i)
    {
        if (fx[i].tag != fy[i].tag || fx[i].logical_start != fy[i].logical_start ||
            fx[i].logical_length != fy[i].logical_length ||
            (fx[i].text_length && fx[i].text != fy[i].text) ||
            fx[i].text_length != fy[i].text_length || fx[i].display != fy[i].display)
        {
            return false;
        }
    }
    const litryn_native_tag *a = x->tags.data;
    const litryn_native_tag *b = y->tags.data;
    for (size_t i = 0; i < x->tags.length; ++i)
    {
        if (a[i].role != b[i].role || a[i].level != b[i].level || a[i].parent != b[i].parent ||
            a[i].key != b[i].key || (a[i].alt_length && a[i].alt != b[i].alt) ||
            a[i].alt_length != b[i].alt_length || a[i].has_alt != b[i].has_alt ||
            (a[i].language_length && a[i].language != b[i].language) ||
            a[i].language_length != b[i].language_length || a[i].boxed != b[i].boxed ||
            a[i].page_box != b[i].page_box || a[i].line != b[i].line ||
            memcmp(a[i].box, b[i].box, sizeof(a[i].box)) || a[i].row_span != b[i].row_span ||
            a[i].column_span != b[i].column_span || a[i].continues != b[i].continues ||
            (a[i].title_length && a[i].title != b[i].title) ||
            a[i].title_length != b[i].title_length || a[i].logical_key != b[i].logical_key)
        {
            return false;
        }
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
    const note_place *nx = x->notes.data;
    const note_place *ny = y->notes.data;
    for (size_t i = 0; i < x->notes.length; ++i)
    {
        if (!litryn_authored_handle_equal(nx[i].owner, ny[i].owner) ||
            nx[i].generated != ny[i].generated || nx[i].tag != ny[i].tag ||
            nx[i].label != ny[i].label)
        {
            return false;
        }
    }
    return true;
}

/* Two sequences of the lists' chunks equal (litryn_driver_sequence_equal), each chunk's records as
 * the driver compares them (semantic_equal). */
static bool semantic_chunks_equal(const litryn_driver_sequence *x, const litryn_driver_sequence *y)
{
    if (!litryn_driver_sequence_equal(x, y))
    {
        return false;
    }
    litryn_driver_cursor a;
    litryn_driver_cursor b;
    if (x && (litryn_driver_cursor_begin(x, 0, &a) != LITRYN_OK ||
              litryn_driver_cursor_begin(y, 0, &b) != LITRYN_OK))
    {
        return false;
    }
    litryn_driver_chunk p;
    litryn_driver_chunk q;
    while (x && litryn_driver_cursor_chunk(&a, &p) && litryn_driver_cursor_chunk(&b, &q))
    {
        bool equal = false;
        if (semantic_equal(NULL, &p, &q, &equal) != LITRYN_OK || !equal)
        {
            return false;
        }
        litryn_driver_cursor_next(&a);
        litryn_driver_cursor_next(&b);
    }
    return true;
}

bool litryn_native_semantics_equal(const litryn_native_presentation *x,
                                   const litryn_native_presentation *y)
{
#define SAME_PLACED(name) \
    do \
    { \
        if (x->name.length != y->name.length || \
            (x->name.length && \
             memcmp(x->name.data, y->name.data, x->name.length * x->name.element_size))) \
        { \
            return false; \
        } \
    } while (0)
    SAME_PLACED(headings);
    SAME_PLACED(placed_tables);
    SAME_PLACED(placed_figures);
#undef SAME_PLACED
    if (x->labels.length != y->labels.length)
    {
        return false;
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
    return semantic_chunks_equal(x->semantic_chunks, y->semantic_chunks) &&
           x->language == y->language && x->language_length == y->language_length;
}

litryn_result litryn_native_semantics_link_labels(const litryn_native_presentation *p,
                                                  litryn_native_label_visit visit, void *user)
{
    if (!p->semantic_chunks)
    {
        const litryn_native_link *links = p->links.data;
        for (size_t k = 0; k < p->links.length; ++k)
        {
            TRY(visit(user, links[k].label));
        }
        return LITRYN_OK;
    }
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(p->semantic_chunks, totals);
    const size_t total = totals[SEMANTIC_LINKS];
    for (size_t n = 0; n < total;)
    {
        litryn_driver_chunk c;
        TRY(litryn_driver_sequence_chunk(
            p->semantic_chunks, litryn_driver_sequence_find(p->semantic_chunks, SEMANTIC_LINKS, n),
            &c));
        held_layout at;
        if (!c.count[SEMANTIC_LINKS] || n != c.base[SEMANTIC_LINKS] || !held_read(&c, &at))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const held_link *links = (const held_link *)(const void *)(blob(&c) + at.links);
        const char *strings = (const char *)blob(&c) + at.strings;
        for (size_t k = 0; k < c.count[SEMANTIC_LINKS]; ++k)
        {
            TRY(visit(user, links[k].label == SIZE_MAX ? "" : strings + links[k].label));
        }
        n += c.count[SEMANTIC_LINKS];
    }
    return LITRYN_OK;
}
