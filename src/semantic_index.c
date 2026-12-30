#include "semantic_index.h"
#include "authored_value.h"
#include "command_names.h"
#include "litryn/source.h"
#include "utf8.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

typedef struct walker
{
    litryn_semantic_gathering *to; /* What is read goes there; names and titles are held there. */
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id source_id;
    const litryn_authored_result *authored;
    unsigned list_depth, open_calls;
    bool numbered_figure; /* Inside a figure or table: its caption is an entry. */
    /* The last figure's picture: a use of an artwork written directly there is no call. */
    litryn_authored_handle picture;
    size_t parent_item; /* The item this content is in, or SIZE_MAX. */
    /* The innermost list, NULL for one another part has, and the value of its next item. */
    const litryn_semantic_list *list;
    unsigned next;
} walker;

litryn_result litryn_semantic_index_hold(litryn_semantic_index *x, const char *bytes, size_t length,
                                         const char **out)
{
    return litryn_held_text_hold(&x->text, bytes, length, out);
}

/* Whether a held name is set: NULL and "" are none. */
static bool named(const char *name)
{
    return name && name[0];
}

litryn_result litryn_semantic_index_init(litryn_semantic_index *x, litryn_allocator allocator)
{
    if (!x || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *x = (litryn_semantic_index){.allocator = allocator, .title = "", .authors = ""};
    litryn_held_text_init(&x->text, allocator);
    TRY(litryn_vector_init(&x->stories, allocator, sizeof(litryn_semantic_story),
                           _Alignof(litryn_semantic_story)));
    return litryn_vector_init(&x->styles, allocator, sizeof(litryn_semantic_style),
                              _Alignof(litryn_semantic_style));
}

void litryn_semantic_index_destroy(litryn_semantic_index *x)
{
    if (x)
    {
        litryn_semantic_numbers_drop(x->numbers);
        x->numbers = NULL;
        litryn_vector_destroy(&x->stories);
        litryn_vector_destroy(&x->styles);
        litryn_held_text_destroy(&x->text);
    }
}

static litryn_result whole(const walker *w, litryn_authored_handle node,
                           litryn_authored_origin *out)
{
    return litryn_authored_result_whole(w->authored, node, out);
}

/* Records what is wrong with `node`. */
static litryn_result add_issue(const walker *w, litryn_authored_handle node,
                               const litryn_semantic_issue *issue)
{
    const litryn_semantic_found found = {.issue = *issue, .node = node};
    return litryn_vector_append(&w->to->issues, &found, 1);
}

static litryn_result option(const walker *w, litryn_authored_handle node, const char *key,
                            litryn_authored_handle *out)
{
    return litryn_semantic_option_value(w->source, w->source_id, w->authored, node, key, out);
}

/* Where a named option's Symbol is written, its one optional qualifier included (a library's
 * generated label is `house.name`): empty when absent or no Symbol. */
static litryn_result symbol_value(const walker *w, litryn_authored_handle value,
                                  litryn_authored_origin *where)
{
    *where = (litryn_authored_origin){0};
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, value, &info));
    if (info.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    litryn_authored_name name;
    size_t segments;
    TRY(litryn_authored_result_name(w->authored, value, &name));
    TRY(litryn_authored_result_name_segment_count(w->authored, name, &segments));
    if (segments != 1 && segments != 2)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin first;
    litryn_authored_origin last;
    TRY(litryn_authored_result_name_segment(w->authored, name, 0, &first));
    TRY(litryn_authored_result_name_segment(w->authored, name, segments - 1, &last));
    *where = first;
    where->length = last.start + last.length - first.start;
    return LITRYN_OK;
}

static litryn_result symbol_at(const walker *w, litryn_authored_handle node, const char *key,
                               litryn_authored_origin *where)
{
    litryn_authored_handle value;
    TRY(option(w, node, key, &value));
    return symbol_value(w, value, where);
}

/* A named option's Symbol, held whole in the index's text: "" when absent. */
static litryn_result hold_symbol(const walker *w, litryn_authored_handle value, const char **out,
                                 litryn_authored_origin *where)
{
    *out = "";
    TRY(symbol_value(w, value, where));
    if (!where->length)
    {
        return LITRYN_OK;
    }
    char *held = NULL;
    TRY(litryn_held_text_make(&w->to->text, where->length, &held));
    TRY(litryn_authored_result_copy_origin(w->authored, where, w->source_id, w->source, held));
    *out = held;
    return LITRYN_OK;
}

static litryn_result symbol_option(const walker *w, litryn_authored_handle node, const char *key,
                                   const char **out, litryn_authored_origin *where)
{
    litryn_authored_handle value;
    TRY(option(w, node, key, &value));
    return hold_symbol(w, value, out, where);
}

/* A keyword option's Symbol (`kind: numbered`, `show: title`, a counter's name) into `word`, ""
 * when absent or longer than any keyword `word` can hold: such a word is none of them. */
static litryn_result word_value(const walker *w, litryn_authored_handle value, char *word,
                                size_t capacity)
{
    litryn_authored_origin where;
    TRY(symbol_value(w, value, &where));
    word[0] = '\0';
    if (where.length && where.length < capacity)
    {
        TRY(litryn_authored_result_copy_origin(w->authored, &where, w->source_id, w->source, word));
        word[where.length] = '\0';
    }
    return LITRYN_OK;
}

/* Whether the Symbol at `where` is spelled `name`, read in pieces however long. */
static litryn_result symbol_spells(const walker *w, litryn_authored_origin where, const char *name,
                                   bool *out)
{
    *out = where.length && where.length == strlen(name);
    char bytes[256];
    for (size_t at = 0; *out && at < where.length; at += sizeof(bytes))
    {
        litryn_authored_origin piece = where;
        piece.start += at;
        piece.length = where.length - at < sizeof(bytes) ? where.length - at : sizeof(bytes);
        TRY(litryn_authored_result_copy_origin(w->authored, &piece, w->source_id, w->source,
                                               bytes));
        *out = !memcmp(bytes, name + at, piece.length);
    }
    return LITRYN_OK;
}

static litryn_result bool_value(const walker *w, litryn_authored_handle value, bool fallback,
                                bool *out)
{
    *out = fallback;
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, value, &info));
    if (info.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        litryn_authored_origin origin;
        TRY(whole(w, value, &origin));
        *out = origin.length == 4;
    }
    return LITRYN_OK;
}

/* Exact small positive integers only; typography owns the located refusal. */
static litryn_result integer_value(const walker *w, litryn_authored_handle value, unsigned fallback,
                                   unsigned *out)
{
    *out = fallback;
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin origin;
    TRY(whole(w, value, &origin));
    char bytes[16];
    if (origin.length == 0 || origin.length >= sizeof(bytes))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(w->authored, &origin, w->source_id, w->source, bytes));
    unsigned parsed = 0;
    for (size_t i = 0; i < origin.length; ++i)
    {
        const unsigned digit = (unsigned)(bytes[i] - '0');
        /* Past the counter's width it is no start: typography refuses it at its place. */
        if (bytes[i] < '0' || bytes[i] > '9' || parsed > (UINT_MAX - digit) / 10)
        {
            return LITRYN_OK;
        }
        parsed = parsed * 10 + digit;
    }
    *out = parsed;
    return LITRYN_OK;
}

/* `node`'s `numbering:` as written: a name, `none`, or a format string. Typography refuses anything
 * else at its place, so here it is simply unset. A format holding a placeholder its element does
 * not take (`takes`, a list's or another's), or a brace opening or closing none, is a problem
 * located at those bytes, and the default label stands in (LANGUAGE §8). */
static litryn_result numbering_value(const walker *w, litryn_authored_handle node,
                                     litryn_authored_handle value, unsigned takes,
                                     litryn_semantic_numbering *out)
{
    *out = (litryn_semantic_numbering){0};
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, value, &info));
    if (info.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(w->authored, value, &sentinel));
        out->style = sentinel == LITRYN_AUTHORED_SENTINEL_NONE ? LITRYN_COUNTER_NONE : 0;
        return LITRYN_OK;
    }
    if (info.kind == LITRYN_AUTHORED_SYMBOL)
    {
        char name[64];
        TRY(word_value(w, value, name, sizeof(name)));
        (void)litryn_semantic_numbering_read(name, strlen(name), false, out);
        return LITRYN_OK;
    }
    if (info.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return LITRYN_OK;
    }
    litryn_vector text = {0};
    TRY(litryn_vector_init(&text, w->allocator, 1, 1));
    bool valid = false;
    size_t read = 0;
    litryn_result r = litryn_authored_decode_string(w->source, w->source_id, w->authored, value,
                                                    NULL, &text, &read, &valid);
    size_t fault = 0;
    const size_t at = r == LITRYN_OK && valid
                          ? litryn_counter_format_fault(text.data, text.length, takes, &fault)
                          : text.length;
    if (at < text.length || (r == LITRYN_OK && valid && !text.length))
    {
        litryn_semantic_issue item = {.kind = LITRYN_SEMANTIC_LABEL_OPTION,
                                      .code = takes & LITRYN_COUNTER_TAKES_PARENT
                                                  ? LITRYN_SEMANTIC_LIST_FORMAT_CODE
                                                  : LITRYN_SEMANTIC_FORMAT_CODE};
        r = litryn_authored_string_span(w->authored, value, at, fault, &item.origin);
        r = r == LITRYN_OK ? litryn_held_text_copy(&w->to->text, NULL, &item.label) : r;
        r = r == LITRYN_OK ? add_issue(w, node, &item) : r;
    }
    /* A format is held whole in the index's text, however long. */
    else if (r == LITRYN_OK && valid &&
             litryn_semantic_numbering_read(text.data, text.length, true, out))
    {
        r = litryn_held_text_hold(&w->to->text, out->format, out->length, &out->format);
        *out = r == LITRYN_OK ? *out : (litryn_semantic_numbering){0};
    }
    litryn_vector_destroy(&text);
    return r;
}

static litryn_result element_options(const walker *w, litryn_authored_handle node, size_t entries,
                                     litryn_semantic_entry *entry)
{
    litryn_authored_handle label;
    litryn_authored_handle style;
    litryn_authored_handle numbering;
    litryn_authored_handle start;
    litryn_authored_handle contents;
    litryn_authored_handle level;
    litryn_authored_handle kind;
    const bool heading = entry->kind == LITRYN_SEMANTIC_HEADING;
    const bool figure = entry->kind == LITRYN_SEMANTIC_FIGURE;
    const bool listed = heading || figure || entry->kind == LITRYN_SEMANTIC_TABLE;
    litryn_semantic_option options[6] = {
        {"style", &style}, {"numbering", &numbering}, {"start", &start}};
    size_t count = 3;
    if (listed)
    {
        options[count++] = (litryn_semantic_option){"contents", &contents};
        options[count++] = (litryn_semantic_option){"level", &level};
    }
    if (figure)
    {
        options[count++] = (litryn_semantic_option){"kind", &kind};
    }
    TRY(litryn_semantic_options_read(w->source, w->source_id, w->authored, node, entries, &label,
                                     options, count));
    litryn_authored_origin where;
    TRY(hold_symbol(w, label, &entry->label, &entry->label_in_item));
    TRY(hold_symbol(w, style, &entry->style, &where));
    TRY(numbering_value(w, node, numbering, LITRYN_COUNTER_TAKES_ELEMENT, &entry->numbering));
    TRY(integer_value(w, start, 0, &entry->start));
    if (listed)
    {
        TRY(bool_value(w, contents, true, &entry->listed));
        TRY(integer_value(w, level, heading ? 1 : 0, &entry->level));
    }
    if (figure)
    {
        TRY(hold_symbol(w, kind, &entry->figure_kind, &where));
    }
    return LITRYN_OK;
}

/* A caption's own `label-separator:` (LANGUAGE §8): one litryn_counter_separator_valid refuses,
 * or no String, is a problem at its value, and the default stands in (typography reads it). */
static litryn_result separator_option(const walker *w, litryn_authored_handle node)
{
    litryn_authored_handle value;
    TRY(option(w, node, "label-separator", &value));
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, value, &info));
    litryn_vector text = {0};
    TRY(litryn_vector_init(&text, w->allocator, 1, 1));
    bool valid = false;
    size_t read = 0;
    litryn_result r = info.kind == LITRYN_AUTHORED_STRING_LITERAL
                          ? litryn_authored_decode_string(w->source, w->source_id, w->authored,
                                                          value, NULL, &text, &read, &valid)
                          : LITRYN_OK;
    valid = r == LITRYN_OK && valid && litryn_counter_separator_valid(text.data, text.length);
    litryn_vector_destroy(&text);
    if (r != LITRYN_OK || valid)
    {
        return r;
    }
    litryn_semantic_issue item = {.kind = LITRYN_SEMANTIC_LABEL_OPTION,
                                  .code = LITRYN_SEMANTIC_SEPARATOR_CODE};
    TRY(whole(w, value, &item.origin));
    TRY(litryn_held_text_copy(&w->to->text, NULL, &item.label));
    return add_issue(w, node, &item);
}

litryn_result litryn_semantic_title_space(litryn_vector *title, litryn_u32 scalar)
{
    if (scalar != ' ' && scalar != '\t' && scalar != '\n')
    {
        unsigned char bytes[4];
        const size_t count = litryn_utf8_encode_scalar(scalar, bytes);
        return litryn_vector_append(title, bytes, count);
    }
    const char *shown = title->data;
    return title->length && shown[title->length - 1] != ' ' ? litryn_vector_append(title, " ", 1)
                                                            : LITRYN_OK;
}

void litryn_semantic_title_trim(litryn_vector *title)
{
    while (title->length && ((const char *)title->data)[title->length - 1] == ' ')
    {
        --title->length;
    }
}

/* Whether a maths notation is text throughout: none of its characters is a control, as a title's
 * marks round it are. */
static bool notation_text(const char *notation, size_t count)
{
    return litryn_utf8_text_length((const unsigned char *)notation, count) == count;
}

litryn_result litryn_semantic_title_append_math(litryn_vector *title, const char *notation,
                                                size_t count)
{
    if (!notation_text(notation, count))
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX - 2 - title->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(title, title->length + count + 2));
    const char open = LITRYN_SEMANTIC_MATH_OPEN;
    const char close = LITRYN_SEMANTIC_MATH_CLOSE;
    TRY(litryn_vector_append(title, &open, 1));
    TRY(litryn_vector_append(title, notation, count));
    return litryn_vector_append(title, &close, 1);
}

/* A title's bytes from `at` on as the text they show, as the heading's own text shows it
 * (LANGUAGE "Problems and their stand-ins"): each run that is no text one U+FFFD, each character
 * that ends a line a word space. */
static litryn_result title_shown(litryn_vector *title, size_t at)
{
    const unsigned char *bytes = (const unsigned char *)title->data;
    const size_t text = at + litryn_utf8_text_length(bytes + at, title->length - at);
    size_t first = at;
    while (first < text && !litryn_utf8_line_end_at(bytes + first, text - first))
    {
        first += litryn_utf8_text_at(bytes + first, text - first);
    }
    if (first == title->length)
    {
        return LITRYN_OK;
    }
    litryn_vector rest;
    TRY(litryn_vector_init(&rest, title->allocator, 1, 1));
    litryn_result r = litryn_vector_append(&rest, bytes + first, title->length - first);
    title->length = first;
    const unsigned char *from = rest.data;
    for (size_t i = 0; r == LITRYN_OK && i < rest.length;)
    {
        const size_t ends_line = litryn_utf8_line_end_at(from + i, rest.length - i);
        const unsigned char *shown;
        size_t count;
        const size_t step = litryn_utf8_shown_at(from + i, rest.length - i, &shown, &count);
        r = ends_line ? litryn_semantic_title_space(title, ' ')
                      : litryn_vector_append(title, shown, count);
        i += step;
    }
    litryn_vector_destroy(&rest);
    return r;
}

litryn_result litryn_semantic_title_append(litryn_vector *title, const char *bytes, size_t count)
{
    const size_t at = title->length;
    TRY(litryn_vector_append(title, bytes, count));
    return title_shown(title, at);
}

/* Appends `origin`'s bytes to a title as the text they show; *blank whether they are space
 * alone, which is not appended. */
static litryn_result title_origin(const walker *w, litryn_authored_origin origin,
                                  litryn_vector *title, bool *blank)
{
    if (origin.length > SIZE_MAX - title->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t at = title->length;
    TRY(litryn_vector_reserve(title, at + origin.length));
    unsigned char *bytes = (unsigned char *)title->data + at;
    TRY(litryn_authored_result_copy_origin(w->authored, &origin, w->source_id, w->source, bytes));
    *blank = true;
    for (size_t i = 0; *blank && i < origin.length;)
    {
        const size_t ends_line = litryn_utf8_line_end_at(bytes + i, origin.length - i);
        *blank = ends_line || bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' ||
                 bytes[i] == '\n';
        i += ends_line ? ends_line : 1;
    }
    if (!*blank)
    {
        title->length = at + origin.length;
        TRY(title_shown(title, at));
    }
    return LITRYN_OK;
}

/* Literal plain text of a body, for generated title references only. It is copied
 * text with no authority over its owner and is never reparsed. */
static litryn_result title_text(const walker *w, litryn_authored_handle node, unsigned depth,
                                litryn_vector *title, litryn_authored_origin *first)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, node, &info));
    if (depth > LITRYN_SEMANTIC_MAX_DEPTH)
    {
        return LITRYN_OK;
    }
    if (info.kind == LITRYN_AUTHORED_TEXT)
    {
        size_t count;
        TRY(litryn_authored_result_text_fragment_count(w->authored, node, &count));
        for (size_t i = 0; i < count; ++i)
        {
            litryn_authored_text_fragment fragment;
            TRY(litryn_authored_result_text_fragment(w->authored, node, i, &fragment));
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
                fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
            {
                bool blank = false;
                TRY(title_origin(w, fragment.origin, title, &blank));
                if (blank)
                {
                    /* Space alone, as between a figure's picture and its caption, is a word space
                     * between words, never a title's first byte nor its source position. */
                    TRY(litryn_semantic_title_space(title, ' '));
                    continue;
                }
                if (!first->length)
                {
                    *first = fragment.origin;
                }
            }
            else if (fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION &&
                     fragment.value != 0x00ad)
            {
                /* A discretionary hyphen (`\\-`) is no part of a title; other escapes are ASCII. */
                const char c = (char)fragment.value;
                TRY(litryn_semantic_title_append(title, &c, 1));
            }
            else if (fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
                     fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                     fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                     fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK)
            {
                TRY(litryn_semantic_title_space(title, fragment.value));
            }
        }
        return LITRYN_OK;
    }
    if (info.kind == LITRYN_AUTHORED_MATH)
    {
        /* Inline maths: its notation, marked, which generated text sets as maths again
         * (litryn_semantic_title_append_math), copied after the title's bytes and marked there. */
        for (size_t i = 0; i < info.origin_count; ++i)
        {
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(w->authored, node, i, &origin));
            if (origin.role != LITRYN_AUTHORED_ORIGIN_PAYLOAD)
            {
                continue;
            }
            if (!first->length)
            {
                *first = origin;
            }
            if (origin.length > SIZE_MAX - 2 - title->length)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            const size_t at = title->length;
            TRY(litryn_vector_reserve(title, at + origin.length + 2));
            char *bytes = (char *)title->data + at;
            TRY(litryn_authored_result_copy_origin(w->authored, &origin, w->source_id, w->source,
                                                   bytes + 1));
            if (!notation_text(bytes + 1, origin.length))
            {
                continue;
            }
            bytes[0] = LITRYN_SEMANTIC_MATH_OPEN;
            bytes[origin.length + 1] = LITRYN_SEMANTIC_MATH_CLOSE;
            title->length = at + origin.length + 2;
        }
        return LITRYN_OK;
    }
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(w->authored, node, &construct));
        /* A figure's picture has no text, a table's title is its caption's (LANGUAGE §8), and a
         * note's body is no part of the title it marks. */
        for (size_t i = 0; construct.core_form != LITRYN_AUTHORED_CORE_FIGURE_VISUAL &&
                           construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED &&
                           construct.core_form != LITRYN_AUTHORED_CORE_ROW &&
                           !litryn_authored_core_note(construct.core_form) && i < info.entry_count;
             ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(w->authored, node, i, &entry));
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                TRY(title_text(w, entry.target, depth + 1, title, first));
            }
        }
        return LITRYN_OK;
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(w->authored, node, i, &child));
        TRY(title_text(w, child, depth + 1, title, first));
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_title(const litryn_source *source, litryn_source_id id,
                                    const litryn_authored_result *authored,
                                    litryn_authored_handle node, litryn_vector *title,
                                    litryn_authored_origin *first)
{
    const walker w = {.source = source, .source_id = id, .authored = authored};
    return title_text(&w, node, 0, title, first);
}

static litryn_result visit(walker *w, litryn_authored_handle node, unsigned depth);

static litryn_result visit_inputs(walker *w, litryn_authored_handle node,
                                  litryn_authored_node_info info, unsigned depth)
{
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(w->authored, node, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(visit(w, entry.target, depth + 1));
        }
    }
    return LITRYN_OK;
}

/* An entry's title, read from its node and held in the index's text: its whole text. */
static litryn_result entry_title(const walker *w, litryn_authored_handle node,
                                 litryn_semantic_entry *entry)
{
    litryn_vector title;
    TRY(litryn_vector_init(&title, w->allocator, 1, 1));
    litryn_result r = title_text(w, node, 0, &title, &entry->text_in_item);
    litryn_semantic_title_trim(&title);
    if (r == LITRYN_OK)
    {
        r = litryn_held_text_hold(&w->to->text, title.data, title.length, &entry->title);
    }
    litryn_vector_destroy(&title);
    return r;
}

static litryn_result add_entry(walker *w, litryn_semantic_entry *entry, litryn_authored_handle node)
{
    entry->node = node;
    if (entry->kind == LITRYN_SEMANTIC_ITEM)
    {
        entry->parent = w->parent_item;
    }
    TRY(whole(w, node, &entry->in_item));
    /* Its title, label and names are held in the index's text already, or it has none. */
    entry->title = entry->title ? entry->title : "";
    entry->number = entry->number ? entry->number : "";
    entry->label = entry->label ? entry->label : "";
    entry->style = entry->style ? entry->style : "";
    entry->figure_kind = entry->figure_kind ? entry->figure_kind : "";
    return litryn_vector_append(&w->to->entries, entry, 1);
}

/* Whether this invocation has the given single name. */
static litryn_result command_named(const walker *w, litryn_authored_handle node, const char *word,
                                   bool *out)
{
    *out = false;
    litryn_authored_name name;
    size_t segments;
    TRY(litryn_authored_result_name(w->authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(w->authored, name, &segments));
    litryn_authored_origin segment = {0};
    if (segments == 1)
    {
        TRY(litryn_authored_result_name_segment(w->authored, name, 0, &segment));
    }
    char bytes[sizeof("heading")];
    const size_t length = strlen(word);
    if (segment.length != length || length > sizeof(bytes))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(w->authored, &segment, w->source_id, w->source, bytes));
    *out = !memcmp(bytes, word, length);
    return LITRYN_OK;
}

/* Whether a call of the block form is a `\\title` or an `\\author`, whose text the index takes. */
static litryn_result named_byline(const walker *w, litryn_authored_handle node,
                                  const litryn_authored_construct_info *construct, bool *title,
                                  bool *author)
{
    *title = *author = false;
    if (construct->closes)
    {
        TRY(command_named(w, node, "title", title));
        TRY(*title ? LITRYN_OK : command_named(w, node, "author", author));
    }
    return LITRYN_OK;
}

/* A \\title's or \\author's plain text, unless it is empty. */
static litryn_result byline(walker *w, litryn_authored_handle node, bool author)
{
    litryn_semantic_entry read = {0};
    TRY(entry_title(w, node, &read));
    const litryn_semantic_byline line = {.text = read.title, .node = node, .author = author};
    return named(read.title) ? litryn_vector_append(&w->to->bylines, &line, 1) : LITRYN_OK;
}

static litryn_result visit_item(walker *w, litryn_authored_handle node,
                                litryn_authored_node_info info, unsigned depth)
{
    /* A numbered item's marker is its list's numbering, given in the finishing pass; any other's
     * is its level's bullet. */
    litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_ITEM,
                                   .level = w->list_depth,
                                   .number = litryn_semantic_list_bullet(w->list_depth)};
    if (w->list)
    {
        litryn_semantic_list_item(w->list, &w->next, &entry);
    }
    /* Its id, a reference's target (LANGUAGE §8 "Numbered elements"). */
    TRY(symbol_option(w, node, "id", &entry.label, &entry.label_in_item));
    TRY(add_entry(w, &entry, node));
    const size_t parent = w->parent_item;
    w->parent_item = w->to->entries.length - 1;
    const litryn_result r = visit_inputs(w, node, info, depth);
    w->parent_item = parent;
    return r;
}

/* What the list `node` gives its items. */
static litryn_result list_read(const walker *w, litryn_authored_handle node,
                               litryn_authored_node_info info, litryn_semantic_list *out)
{
    litryn_authored_handle kind_value;
    litryn_authored_handle start;
    litryn_authored_handle numbering;
    litryn_authored_handle style;
    const litryn_semantic_option options[] = {
        {"kind", &kind_value}, {"start", &start}, {"numbering", &numbering}, {"style", &style}};
    TRY(litryn_semantic_options_read(w->source, w->source_id, w->authored, node, info.entry_count,
                                     NULL, options, sizeof(options) / sizeof(*options)));
    /* `kind: numbered` numbers the items; `bulleted`, the default, marks them. */
    char kind[16];
    TRY(word_value(w, kind_value, kind, sizeof(kind)));
    *out = (litryn_semantic_list){.numbered = !strcmp(kind, "numbered")};
    TRY(integer_value(w, start, 1, &out->start));
    TRY(numbering_value(w, node, numbering, LITRYN_COUNTER_TAKES_LIST, &out->numbering));
    /* Its items' numbering comes from its own style before any `for: \\list` style. */
    litryn_authored_origin style_at;
    return hold_symbol(w, style, &out->style, &style_at);
}

/* A child of a list's body: its items, and calls, which show what they make between them, are
 * found bare and in paragraphs. */
static litryn_result visit_listed(walker *w, litryn_authored_handle child, unsigned depth)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, child, &info));
    const bool paragraph = info.kind == LITRYN_AUTHORED_PARAGRAPH;
    for (size_t k = 0; k < (paragraph ? info.child_count : 1); ++k)
    {
        litryn_authored_handle item = child;
        litryn_authored_node_info item_info = info;
        if (paragraph)
        {
            TRY(litryn_authored_result_child(w->authored, child, k, &item));
            TRY(litryn_authored_result_node(w->authored, item, &item_info));
        }
        if (item_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            continue;
        }
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(w->authored, item, &construct));
        if (construct.core_form == LITRYN_AUTHORED_CORE_ITEM)
        {
            TRY(visit_item(w, item, item_info, depth));
        }
        else if (construct.core_form == LITRYN_AUTHORED_CORE_NONE)
        {
            TRY(visit(w, item, depth));
        }
    }
    return LITRYN_OK;
}

static litryn_result visit_list(walker *w, litryn_authored_handle node,
                                litryn_authored_node_info info, unsigned depth)
{
    if (w->list_depth >= LITRYN_SEMANTIC_MAX_LIST_DEPTH)
    {
        litryn_authored_origin origin;
        TRY(whole(w, node, &origin));
        const litryn_semantic_issue deep = {
            .kind = LITRYN_SEMANTIC_LIST_DEPTH, .origin = origin, .label = ""};
        return add_issue(w, node, &deep);
    }
    litryn_semantic_list list;
    TRY(list_read(w, node, info, &list));
    const litryn_semantic_list *const outer = w->list;
    const unsigned next = w->next;
    w->list = &list;
    w->next = list.start;
    ++w->list_depth;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info body = {0};
        r = litryn_authored_result_entry(w->authored, node, i, &entry);
        if (r == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            r = litryn_authored_result_node(w->authored, entry.target, &body);
        }
        for (size_t c = 0; r == LITRYN_OK && c < body.child_count; ++c)
        {
            litryn_authored_handle child;
            r = litryn_authored_result_child(w->authored, entry.target, c, &child);
            r = r == LITRYN_OK ? visit_listed(w, child, depth + 1) : r;
        }
    }
    --w->list_depth;
    w->list = outer;
    w->next = next;
    return r;
}

static litryn_result read_reference(const walker *w, litryn_authored_handle node, bool link,
                                    bool *present, litryn_semantic_reference *out)
{
    litryn_semantic_reference r = {
        .item = litryn_authored_handle_null(), .node = node, .link = link};
    litryn_authored_handle target;
    litryn_authored_handle show_value;
    const litryn_semantic_option show_option = {"show", &show_value};
    litryn_authored_node_info command;
    TRY(litryn_authored_result_node(w->authored, node, &command));
    TRY(litryn_semantic_options_read(w->source, w->source_id, w->authored, node,
                                     command.entry_count, &target, &show_option, link ? 0 : 1));
    /* A running head reads a page answer. The page comparison already
     * checks that answer, even as unrelated names come and go. */
    bool running = false;
    if (!link && litryn_authored_handle_is_valid(target))
    {
        litryn_authored_node_info subject;
        TRY(litryn_authored_result_node(w->authored, target, &subject));
        if (subject.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(command_named(w, target, "heading", &running));
        }
    }
    w->to->refers = w->to->refers || !running;
    TRY(hold_symbol(w, target, &r.label, &r.target_in_item));
    if (!r.label[0] && r.link)
    {
        /* A link's target written as a string is an address: \\link("https://…"). */
        const litryn_authored_handle url = target;
        if (litryn_authored_handle_is_valid(url))
        {
            litryn_authored_node_info info;
            TRY(litryn_authored_result_node(w->authored, url, &info));
            if (info.kind == LITRYN_AUTHORED_STRING_LITERAL)
            {
                TRY(whole(w, url, &r.target_in_item));
                r.url = true;
            }
        }
    }
    *present = r.label[0] || r.url;
    if (*present && !link)
    {
        /* `show: label`, the default, `number` and `label-title` read the target's number;
         * `title` and `label-title` its title. */
        char show[16];
        TRY(word_value(w, show_value, show, sizeof(show)));
        r.numbered = !show[0] || !strcmp(show, "label") || !strcmp(show, "number") ||
                     !strcmp(show, "label-title");
        r.titled = !strcmp(show, "title") || !strcmp(show, "label-title");
    }
    if (*present)
    {
        TRY(whole(w, node, &r.in_item));
        *out = r;
    }
    return LITRYN_OK;
}

/* A call's name as it is spelled, `cone` or a library's `house.cone`, held; "" for none. */
static litryn_result call_name(walker *w, const litryn_authored_construct_info *call,
                               const char **out)
{
    *out = "";
    size_t segments = 0;
    if (litryn_authored_result_name_segment_count(w->authored, call->name, &segments) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    litryn_vector name;
    TRY(litryn_vector_init(&name, w->allocator, 1, 1));
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < segments; ++k)
    {
        litryn_authored_origin spelled;
        r = litryn_authored_result_name_segment(w->authored, call->name, k, &spelled);
        r = r == LITRYN_OK && k ? litryn_vector_append(&name, ".", 1) : r;
        r = r == LITRYN_OK && spelled.length > SIZE_MAX - name.length ? LITRYN_ERROR_OVERFLOW : r;
        r = r == LITRYN_OK ? litryn_vector_reserve(&name, name.length + spelled.length) : r;
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_copy_origin(w->authored, &spelled, w->source_id, w->source,
                                                   (char *)name.data + name.length);
            name.length += r == LITRYN_OK ? spelled.length : 0;
        }
    }
    r = r == LITRYN_OK ? litryn_held_text_hold(&w->to->text, name.data, name.length, out) : r;
    litryn_vector_destroy(&name);
    return r;
}

/* Records `node`, an inline format with nothing in it, by its whole bytes. */
static litryn_result empty_body(walker *w, litryn_authored_handle node)
{
    litryn_semantic_empty empty = {.node = node};
    TRY(whole(w, node, &empty.in_item));
    return empty.in_item.length ? litryn_vector_append(&w->to->empty_bodies, &empty, 1) : LITRYN_OK;
}

/* Whether the invocation `node` is a `\\link` (`link`), or a `\\format`, `\\color` or `\\nobreak`,
 * written with an empty body: `{}`, nothing in its braces. Whitespace is not empty. */
static litryn_result empty_call(walker *w, litryn_authored_handle node,
                                litryn_authored_node_info info, bool link, bool *out)
{
    *out = false;
    litryn_authored_handle body = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(w->authored, node, i, &entry));
        body = entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ? entry.target : body;
    }
    litryn_authored_node_info content;
    if (!litryn_authored_handle_is_valid(body) ||
        litryn_authored_result_node(w->authored, body, &content) != LITRYN_OK ||
        content.kind != LITRYN_AUTHORED_CONTENT || content.child_count || content.entry_count ||
        content.issue_count)
    {
        return LITRYN_OK;
    }
    if (link)
    {
        *out = true;
        return LITRYN_OK;
    }
    litryn_authored_name name;
    size_t count = 0;
    TRY(litryn_authored_result_name(w->authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(w->authored, name, &count));
    litryn_authored_origin spelled;
    if (count != 1 ||
        litryn_authored_result_name_segment(w->authored, name, 0, &spelled) != LITRYN_OK ||
        spelled.length < 5 || spelled.length > 7)
    {
        return LITRYN_OK;
    }
    char bytes[8] = {0};
    TRY(litryn_authored_result_copy_origin(w->authored, &spelled, w->source_id, w->source, bytes));
    *out = !strcmp(bytes, "format") || !strcmp(bytes, "color") || !strcmp(bytes, "nobreak");
    return LITRYN_OK;
}

static litryn_result visit(walker *w, litryn_authored_handle node, unsigned depth)
{
    if (depth > LITRYN_SEMANTIC_MAX_DEPTH)
    {
        /* Unseen, so it could hold a call. */
        w->to->deep = true;
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, node, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        if (info.kind == LITRYN_AUTHORED_TEXT)
        {
            return LITRYN_OK;
        }
        if ((info.kind == LITRYN_AUTHORED_EMPHASIS || info.kind == LITRYN_AUTHORED_STRONG ||
             info.kind == LITRYN_AUTHORED_STRIKE || info.kind == LITRYN_AUTHORED_UNDERLINE) &&
            !info.child_count && !info.issue_count)
        {
            TRY(empty_body(w, node));
        }
        for (size_t i = 0; i < info.child_count; ++i)
        {
            litryn_authored_handle child;
            TRY(litryn_authored_result_child(w->authored, node, i, &child));
            TRY(visit(w, child, depth + 1));
        }
        return visit_inputs(w, node, info, depth);
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(w->authored, node, &construct));
    w->to->refers = w->to->refers || construct.core_form == LITRYN_AUTHORED_CORE_CONTENTS;
    if ((construct.core_form == LITRYN_AUTHORED_CORE_STYLE ||
         construct.core_form == LITRYN_AUTHORED_CORE_LINK) &&
        construct.complete && !info.issue_count)
    {
        bool empty = false;
        TRY(empty_call(w, node, info, construct.core_form == LITRYN_AUTHORED_CORE_LINK, &empty));
        TRY(empty ? empty_body(w, node) : LITRYN_OK);
    }
    switch (construct.core_form)
    {
        case LITRYN_AUTHORED_CORE_HEADING:
        case LITRYN_AUTHORED_CORE_FIGURE:
        case LITRYN_AUTHORED_CORE_TABLE:
        {
            const bool heading = construct.core_form == LITRYN_AUTHORED_CORE_HEADING;
            litryn_semantic_entry entry = {.kind =
                                               heading ? LITRYN_SEMANTIC_HEADING
                                               : construct.core_form == LITRYN_AUTHORED_CORE_TABLE
                                                   ? LITRYN_SEMANTIC_TABLE
                                                   : LITRYN_SEMANTIC_FIGURE};
            TRY(element_options(w, node, info.entry_count, &entry));
            if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
            {
                TRY(litryn_semantic_figure_visual(w->authored, node, &w->picture));
                entry.pictureless = !litryn_authored_handle_is_valid(w->picture);
                if (!strcmp(entry.figure_kind, "figure"))
                {
                    entry.figure_kind = ""; /* The default kind, written out. */
                }
            }
            if (heading && (entry.level < 1 || entry.level > 6))
            {
                entry.level = 1; /* Typography owns the located refusal. */
            }
            TRY(entry_title(w, node, &entry));
            TRY(add_entry(w, &entry, node));
            if (!heading)
            {
                w->numbered_figure = true;
                TRY(visit_inputs(w, node, info, depth));
                w->numbered_figure = false;
                return LITRYN_OK;
            }
            break;
        }
        case LITRYN_AUTHORED_CORE_EQUATION:
        {
            /* Its number, if numbered, is read where it is set and by \\ref (LANGUAGE §8). */
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_EQUATION};
            TRY(element_options(w, node, info.entry_count, &entry));
            TRY(add_entry(w, &entry, node));
            return LITRYN_OK;
        }
        case LITRYN_AUTHORED_CORE_FOOTNOTE:
        case LITRYN_AUTHORED_CORE_ENDNOTE:
        {
            /* Numbered by its own kind's counter in the finishing pass; its body, set elsewhere,
             * may hold figures and lists, indexed where it is written. */
            const bool footnote = construct.core_form == LITRYN_AUTHORED_CORE_FOOTNOTE;
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_NOTE, .level = footnote ? 1 : 2};
            TRY(element_options(w, node, info.entry_count, &entry));
            TRY(add_entry(w, &entry, node));
            /* Its body is read apart: an index enters an endnote's where \\endnotes collects it, a
             * footnote's at the end of its text. */
            return litryn_semantic_gather_note(w->to, node, w->to->entries.length - 1, footnote);
        }
        case LITRYN_AUTHORED_CORE_ENDNOTES:
        {
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_ENDNOTES};
            TRY(add_entry(w, &entry, node));
            TRY(!w->to->bodies && !w->open_calls ? litryn_semantic_gather_collector(w->to)
                                                 : LITRYN_OK);
            break;
        }
        case LITRYN_AUTHORED_CORE_CAPTION:
            TRY(separator_option(w, node));
            if (w->numbered_figure)
            {
                litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_CAPTION};
                TRY(add_entry(w, &entry, node));
            }
            break;
        case LITRYN_AUTHORED_CORE_LIST:
            return visit_list(w, node, info, depth);
        case LITRYN_AUTHORED_CORE_REF:
        case LITRYN_AUTHORED_CORE_LINK:
        {
            bool present = false;
            litryn_semantic_reference r;
            TRY(read_reference(w, node, construct.core_form == LITRYN_AUTHORED_CORE_LINK, &present,
                               &r));
            if (present)
            {
                TRY(litryn_vector_append(&w->to->references, &r, 1));
            }
            break;
        }
        case LITRYN_AUTHORED_CORE_NONE:
        {
            if (litryn_authored_handle_equal(node, w->picture))
            {
                return LITRYN_OK; /* An artwork's use: no text, and no call. */
            }
            litryn_semantic_call call = {0};
            const size_t at = w->to->calls.length;
            TRY(litryn_semantic_gathered(w->to, &call.first));
            TRY(call_name(w, &construct, &call.name));
            TRY(litryn_vector_append(&w->to->calls, &call, 1));
            ++w->open_calls;
            TRY(visit_inputs(w, node, info, depth));
            --w->open_calls;
            return litryn_semantic_gathered(w->to,
                                            &((litryn_semantic_call *)w->to->calls.data)[at].end);
        }
        case LITRYN_AUTHORED_CORE_FIGURE_VISUAL:
        case LITRYN_AUTHORED_CORE_ANCHORED:
            /* A figure's picture, an anchored object: no text, and an artwork use is no call. */
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_BLOCK:
        {
            bool title, author;
            TRY(named_byline(w, node, &construct, &title, &author));
            TRY(title || author ? byline(w, node, author) : LITRYN_OK);
            break;
        }
        default:
            break;
    }
    return visit_inputs(w, node, info, depth);
}

static void place(litryn_authored_origin *o, litryn_authored_origin item)
{
    *o = litryn_semantic_in_item(*o, item);
}

/* The places gathered, all in the source, as places in the item written at `item`. */
static void records_place(litryn_semantic_gathering *r, litryn_authored_origin item)
{
    litryn_semantic_entry *entries = r->entries.data;
    for (size_t i = 0; i < r->entries.length; ++i)
    {
        place(&entries[i].in_item, item);
        place(&entries[i].label_in_item, item);
        place(&entries[i].text_in_item, item);
    }
    litryn_semantic_found *issues = r->issues.data;
    for (size_t i = 0; i < r->issues.length; ++i)
    {
        place(&issues[i].issue.origin, item);
    }
    litryn_semantic_reference *references = r->references.data;
    for (size_t i = 0; i < r->references.length; ++i)
    {
        place(&references[i].in_item, item);
        place(&references[i].target_in_item, item);
    }
    litryn_semantic_empty *empty = r->empty_bodies.data;
    for (size_t i = 0; i < r->empty_bodies.length; ++i)
    {
        place(&empty[i].in_item, item);
    }
}

/* What stands `at`, without what the bodies of its notes hold. */
static litryn_result place_read(walker *w, const litryn_semantic_unit *at)
{
    litryn_semantic_gathering *g = w->to;
    g->listed = at->listed;
    g->inner = at->inner;
    if (at->listed)
    {
        ++w->list_depth;
        const litryn_result r = visit_listed(w, at->item, at->depth);
        --w->list_depth;
        return r;
    }
    if (!litryn_authored_handle_is_valid(at->inner))
    {
        return visit(w, at->item, at->depth);
    }
    litryn_authored_node_info info;
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_node(w->authored, at->call, &info));
    TRY(litryn_authored_result_construct(w->authored, at->call, &construct));
    g->lists = construct.core_form == LITRYN_AUTHORED_CORE_LIST;
    return g->lists ? list_read(w, at->call, info, &g->list) : LITRYN_OK;
}

static litryn_result item_read(litryn_semantic_gathering *g, const litryn_semantic_reader *from,
                               const litryn_semantic_unit *place)
{
    walker w = {.to = g,
                .allocator = g->allocator,
                .source = from->source,
                .source_id = from->id,
                .authored = from->authored,
                .picture = litryn_authored_handle_null(),
                .parent_item = SIZE_MAX};
    TRY(place_read(&w, place));
    /* What a note's body holds (figures, items) stands apart from the item it is written in. A
     * note in a note is refused; it is an entry all the same. */
    TRY(litryn_semantic_gather_bodies(g));
    for (size_t k = 0; k < g->notes.length; ++k)
    {
        const litryn_authored_handle node = ((const litryn_semantic_note *)g->notes.data)[k].node;
        litryn_semantic_mark first;
        litryn_authored_node_info info;
        TRY(litryn_semantic_gathered(g, &first));
        TRY(litryn_authored_result_node(from->authored, node, &info));
        TRY(visit_inputs(&w, node, info, 1));
        litryn_semantic_note *note = (litryn_semantic_note *)g->notes.data + k;
        note->first = first;
        TRY(litryn_semantic_gathered(g, &note->end));
    }
    litryn_authored_origin at;
    TRY(whole(&w, place->item, &at));
    records_place(g, at);
    return LITRYN_OK;
}

litryn_result litryn_semantic_reads_byline(const litryn_semantic_reader *from,
                                           litryn_authored_handle call, bool *out)
{
    const walker w = {.source = from->source, .source_id = from->id, .authored = from->authored};
    litryn_authored_construct_info construct;
    bool title, author;
    TRY(litryn_authored_result_construct(from->authored, call, &construct));
    TRY(named_byline(&w, call, &construct, &title, &author));
    *out = title || author;
    return LITRYN_OK;
}

litryn_result litryn_semantic_facts_make(litryn_allocator a, const litryn_semantic_reader *from,
                                         const litryn_semantic_unit *at,
                                         const litryn_semantic_facts **out)
{
    *out = NULL;
    litryn_semantic_gathering g;
    litryn_result r = litryn_semantic_gathering_init(&g, a);
    r = r == LITRYN_OK ? item_read(&g, from, at) : r;
    r = r == LITRYN_OK ? litryn_semantic_gathering_seal(&g, false, out) : r;
    litryn_semantic_gathering_destroy(&g);
    return r;
}

/* Whole-tree sweep, independent of story placement and reading order. */
typedef struct rename_scan
{
    walker walk;
    const char *from, *to;
    size_t declared;
    bool clash;
    litryn_vector *edits;
    litryn_vector *entries; /* NULL: every edit must be in entry 0. */
    bool elsewhere;
} rename_scan;

static litryn_result rename_add(rename_scan *r, litryn_authored_origin where)
{
    const litryn_source_edit edit = {where.start, where.length, r->to, strlen(r->to)};
    if (!r->entries)
    {
        r->elsewhere = r->elsewhere || where.source_entry;
        return litryn_vector_append(r->edits, &edit, 1);
    }
    TRY(litryn_vector_reserve(r->entries, r->entries->length + 1));
    TRY(litryn_vector_append(r->edits, &edit, 1));
    return litryn_vector_append(r->entries, &where.source_entry, 1);
}

static litryn_result rename_visit(rename_scan *r, litryn_authored_handle node, unsigned depth)
{
    if (depth > LITRYN_SEMANTIC_MAX_DEPTH * 8)
    {
        return LITRYN_ERROR_LIMIT; /* Never a partial rename. */
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(r->walk.authored, node, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(r->walk.authored, node, &construct));
        const bool declares = construct.core_form == LITRYN_AUTHORED_CORE_HEADING ||
                              construct.core_form == LITRYN_AUTHORED_CORE_FIGURE ||
                              construct.core_form == LITRYN_AUTHORED_CORE_TABLE;
        if (declares || construct.core_form == LITRYN_AUTHORED_CORE_REF ||
            construct.core_form == LITRYN_AUTHORED_CORE_LINK)
        {
            litryn_authored_origin where;
            TRY(symbol_at(&r->walk, node, declares ? "id" : "target", &where));
            bool from = false, clash = false;
            TRY(symbol_spells(&r->walk, where, r->from, &from));
            TRY(symbol_spells(&r->walk, where, r->to, &clash));
            if (from)
            {
                r->declared += declares;
                r->elsewhere = r->elsewhere || (declares && where.source_entry);
                TRY(rename_add(r, where));
            }
            r->clash = r->clash || clash;
        }
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(r->walk.authored, node, i, &child));
        TRY(rename_visit(r, child, depth + 1));
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(r->walk.authored, node, i, &entry));
        TRY(rename_visit(r, entry.target, depth + 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_rename_plan(const litryn_source *source, litryn_source_id id,
                                          const litryn_authored_result *authored, const char *from,
                                          const char *to, litryn_vector *edits,
                                          litryn_vector *entries)
{
    if (!source || !authored || !from || !to || !edits || !from[0] ||
        !litryn_name_valid((const unsigned char *)to, strlen(to), false) || !strcmp(from, to))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    rename_scan scan = {
        .walk = {.source = source, .source_id = id, .authored = authored},
        .from = from,
        .to = to,
        .edits = edits,
        .entries = entries,
    };
    litryn_result r = rename_visit(&scan, litryn_authored_result_root(authored), 0);
    if (r != LITRYN_OK || scan.declared != 1 || scan.clash || scan.elsewhere)
    {
        litryn_vector_clear(edits);
        if (entries)
        {
            litryn_vector_clear(entries);
        }
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Insertion sort by file, then offset: a declaration's Symbol can follow references in its
     * own body, and a book's files are walked in reading order, not file by file. */
    litryn_source_edit *items = edits->data;
    litryn_u32 *files = entries ? entries->data : NULL;
    for (size_t i = 1; i < edits->length; ++i)
    {
        const litryn_source_edit item = items[i];
        const litryn_u32 file = files ? files[i] : 0;
        size_t at = i;
        for (; at && ((files ? files[at - 1] : 0) > file ||
                      ((files ? files[at - 1] : 0) == file && items[at - 1].start > item.start));
             --at)
        {
            items[at] = items[at - 1];
            if (files)
            {
                files[at] = files[at - 1];
            }
        }
        items[at] = item;
        if (files)
        {
            files[at] = file;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_target_label(const litryn_source *source, litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           litryn_authored_handle node, litryn_held_text *holder,
                                           const char **label)
{
    const walker w = {.source = source, .source_id = id, .authored = authored};
    litryn_authored_origin where;
    *label = "";
    TRY(symbol_at(&w, node, "target", &where));
    if (!where.length)
    {
        return LITRYN_OK;
    }
    char *held = NULL;
    TRY(litryn_held_text_make(holder, where.length, &held));
    TRY(litryn_authored_result_copy_origin(w.authored, &where, w.source_id, w.source, held));
    *label = held;
    return LITRYN_OK;
}

litryn_result litryn_semantic_option_origin(const litryn_source *source, litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            litryn_authored_handle node, const char *key,
                                            litryn_authored_origin *out)
{
    const walker w = {.source = source, .source_id = id, .authored = authored};
    litryn_authored_handle value;
    TRY(option(&w, node, key, &value));
    *out = (litryn_authored_origin){0};
    return litryn_authored_handle_is_valid(value) ? whole(&w, value, out) : LITRYN_OK;
}

/* The picture in a figure's body, among its paragraphs. */
static litryn_result visual_in(const litryn_authored_result *authored, litryn_authored_handle node,
                               unsigned depth, litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, node, &info));
    for (size_t i = 0; i < info.child_count && !litryn_authored_handle_is_valid(*out); ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_authored_result_child(authored, node, i, &child));
        TRY(litryn_authored_result_node(authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH && depth == 0)
        {
            TRY(visual_in(authored, child, depth + 1, out));
        }
        else if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            TRY(litryn_authored_result_construct(authored, child, &construct));
            /* A \\group or \\image, or a use of an artwork written directly (anything else
             * there its figure refuses). */
            if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL ||
                construct.core_form == LITRYN_AUTHORED_CORE_NONE)
            {
                *out = child;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_figure_visual(const litryn_authored_result *authored,
                                            litryn_authored_handle figure,
                                            litryn_authored_handle *out)
{
    if (!authored || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, figure, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, figure, &construct));
    for (size_t i = 0; construct.core_form == LITRYN_AUTHORED_CORE_FIGURE && i < info.entry_count &&
                       !litryn_authored_handle_is_valid(*out);
         ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(authored, figure, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(visual_in(authored, entry.target, 0, out));
        }
    }
    return LITRYN_OK;
}

void litryn_semantic_page_entry(const litryn_semantic_entry *e,
                                char key[LITRYN_SEMANTIC_PAGE_ENTRY_BYTES])
{
    if (e->generated)
    {
        snprintf(key, LITRYN_SEMANTIC_PAGE_ENTRY_BYTES, LITRYN_SEMANTIC_PAGE_ENTRY_MADE,
                 e->made.call.index, e->made.mark, e->made.place);
    }
    else
    {
        snprintf(key, LITRYN_SEMANTIC_PAGE_ENTRY_BYTES, LITRYN_SEMANTIC_PAGE_ENTRY, e->node.index);
    }
}

const char *litryn_semantic_page_of(const litryn_semantic_pages *pages, const char *label)
{
    if (!pages || !pages->placed)
    {
        return LITRYN_SEMANTIC_PAGE_ASSUMED;
    }
    const litryn_semantic_page *row = litryn_semantic_page_find(pages, label);
    return row ? row->page : "";
}

const litryn_semantic_page *litryn_semantic_page_find(const litryn_semantic_pages *pages,
                                                      const char *label)
{
    size_t lo = 0;
    size_t hi = pages ? pages->count : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const int order = strcmp(pages->items[mid].label, label);
        if (!order)
        {
            return &pages->items[mid];
        }
        if (order < 0)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return NULL;
}

/* By label, then by place: the first row of a label first. */
static int by_label_then_place(const void *a, const void *b)
{
    const litryn_semantic_page *x = a;
    const litryn_semantic_page *y = b;
    const int order = strcmp(x->label, y->label);
    return order ? order
                 : (x->origin.start > y->origin.start) - (x->origin.start < y->origin.start);
}

void litryn_semantic_pages_order(litryn_semantic_page *rows, size_t count, size_t *kept)
{
    /* Each row's place, held in its origin while sorting: a table row reads none. */
    for (size_t i = 0; i < count; ++i)
    {
        rows[i].origin.start = i;
    }
    if (count > 1)
    {
        qsort(rows, count, sizeof(*rows), by_label_then_place);
    }
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (!n || strcmp(rows[n - 1].label, rows[i].label))
        {
            rows[n++] = rows[i];
        }
    }
    for (size_t i = 0; i < n; ++i)
    {
        rows[i].origin = (litryn_authored_origin){0};
    }
    *kept = n;
}

litryn_result litryn_semantic_page_read(const litryn_semantic_pages *pages, const char *label,
                                        litryn_authored_origin origin, const char **page)
{
    *page = litryn_semantic_page_of(pages, label);
    if (pages && pages->reads)
    {
        litryn_semantic_page read = {.origin = origin};
        if (!pages->names)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_held_text_copy(pages->names, label, &read.label));
        TRY(litryn_held_text_copy(pages->names, *page, &read.page));
        return litryn_vector_append(pages->reads, &read, 1);
    }
    return LITRYN_OK;
}
