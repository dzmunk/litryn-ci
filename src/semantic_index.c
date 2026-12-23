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
    litryn_semantic_facts *facts;  /* What is read goes there, */
    litryn_semantic_records *into; /* the item's own records or its notes' bodies'. */
    litryn_allocator allocator;
    litryn_held_text *text; /* Where names and titles are held: the facts'. */
    const litryn_source *source;
    litryn_source_id source_id;
    const litryn_authored_result *authored;
    unsigned list_depth, open_calls;
    bool numbered_figure; /* Inside a figure or table: its caption is an entry. */
    /* The last figure's picture: a use of an artwork written directly there is no call. */
    litryn_authored_handle picture;
    size_t parent_item;                       /* The item this content is in, or SIZE_MAX. */
    litryn_semantic_numbering list_numbering; /* The innermost list's own `numbering:`. */
    const char *list_style;                   /* Its `style:`, "" without one. */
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

/* Two held names compared, NULL as "". */
static bool same_name(const char *a, const char *b)
{
    return !strcmp(a ? a : "", b ? b : "");
}

/* An entry's or a reference's names, or an issue's, held in `text`. */
static litryn_result hold_names(litryn_held_text *text, const char **names[], size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        TRY(litryn_held_text_copy(text, *names[i], names[i]));
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_index_add(litryn_semantic_index *x, const litryn_semantic_index *from,
                                        const litryn_semantic_entry *e)
{
    litryn_semantic_entry copy = *e;
    if (from)
    {
        copy.in_item = litryn_semantic_written(from, e->item, e->in_item);
        copy.label_in_item = litryn_semantic_written(from, e->item, e->label_in_item);
        copy.text_in_item = litryn_semantic_written(from, e->item, e->text_in_item);
    }
    copy.item = litryn_authored_handle_null();
    const char **names[] = {&copy.title, &copy.number, &copy.label, &copy.style, &copy.figure_kind};
    TRY(hold_names(&x->text, names, sizeof(names) / sizeof(*names)));
    TRY(litryn_held_text_hold(&x->text, e->numbering.format, e->numbering.length,
                              &copy.numbering.format));
    return litryn_vector_append(&x->collected.entries, &copy, 1);
}

litryn_result litryn_semantic_index_add_reference(litryn_semantic_index *x,
                                                  const litryn_semantic_index *from,
                                                  const litryn_semantic_reference *r)
{
    litryn_semantic_reference copy = *r;
    if (from)
    {
        copy.in_item = litryn_semantic_written(from, r->item, r->in_item);
        copy.target_in_item = litryn_semantic_written(from, r->item, r->target_in_item);
    }
    copy.item = litryn_authored_handle_null();
    TRY(litryn_held_text_copy(&x->text, r->label, &copy.label));
    return litryn_vector_append(&x->collected.references, &copy, 1);
}

litryn_result litryn_semantic_index_add_issue(litryn_semantic_index *x,
                                              const litryn_semantic_issue *issue)
{
    litryn_semantic_issue copy = *issue;
    TRY(litryn_held_text_copy(&x->text, issue->label, &copy.label));
    return litryn_vector_append(&x->collected.issues, &copy, 1);
}

static litryn_result records_init(litryn_semantic_records *r, litryn_allocator a);
static void records_destroy(litryn_semantic_records *r);

litryn_result litryn_semantic_index_init(litryn_semantic_index *x, litryn_allocator allocator)
{
    if (!x || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *x = (litryn_semantic_index){.allocator = allocator, .title = "", .authors = ""};
    litryn_held_text_init(&x->text, allocator);
    TRY(records_init(&x->collected, allocator));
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
        records_destroy(&x->collected);
        litryn_vector_destroy(&x->stories);
        litryn_vector_destroy(&x->styles);
        litryn_held_text_destroy(&x->text);
    }
}

static litryn_result whole(const walker *w, litryn_authored_handle node,
                           litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, node, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(w->authored, node, i, &origin));
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
            return LITRYN_OK;
        }
    }
    *out = (litryn_authored_origin){0};
    return LITRYN_OK;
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
    TRY(litryn_held_text_make(w->text, where->length, &held));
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
/* A count's next value: a counter holds 4294967295 at most, and numbers nothing past it. */
static unsigned next_count(unsigned n)
{
    return n < UINT_MAX ? n + 1 : n;
}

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

/* `numbering:` as written: a name, `none`, or a format string. Typography refuses anything else
 * at its place, so here it is simply unset. A format holding a placeholder its element does not
 * take (`takes`, a list's or another's), or a brace opening or closing none, is a problem located
 * at those bytes, and the default label stands in (LANGUAGE §8). */
static litryn_result numbering_value(const walker *w, litryn_authored_handle value, unsigned takes,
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
        r = r == LITRYN_OK ? litryn_held_text_copy(w->text, NULL, &item.label) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&w->into->issues, &item, 1) : r;
    }
    /* A format is held whole in the index's text, however long. */
    else if (r == LITRYN_OK && valid &&
             litryn_semantic_numbering_read(text.data, text.length, true, out))
    {
        r = litryn_held_text_hold(w->text, out->format, out->length, &out->format);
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
    TRY(numbering_value(w, numbering, LITRYN_COUNTER_TAKES_ELEMENT, &entry->numbering));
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
    TRY(litryn_held_text_copy(w->text, NULL, &item.label));
    return litryn_vector_append(&w->into->issues, &item, 1);
}

litryn_result litryn_semantic_title_append(litryn_vector *title, const char *bytes, size_t count)
{
    TRY(litryn_vector_reserve(title, title->length + count));
    for (size_t i = 0; i < count; ++i)
    {
        /* The maths marks are never literal title bytes: those stay control text, which generated
         * text refuses as it always did. */
        const char c =
            bytes[i] == LITRYN_SEMANTIC_MATH_OPEN || bytes[i] == LITRYN_SEMANTIC_MATH_CLOSE
                ? '\x7f'
                : bytes[i];
        TRY(litryn_vector_append(title, &c, 1));
    }
    return LITRYN_OK;
}

void litryn_semantic_title_trim(litryn_vector *title)
{
    while (title->length && ((const char *)title->data)[title->length - 1] == ' ')
    {
        --title->length;
    }
}

litryn_result litryn_semantic_title_append_math(litryn_vector *title, const char *notation,
                                                size_t count)
{
    if (memchr(notation, LITRYN_SEMANTIC_MATH_OPEN, count) ||
        memchr(notation, LITRYN_SEMANTIC_MATH_CLOSE, count))
    {
        return LITRYN_OK; /* A notation holding the marks is no maths a title can mark. */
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

/* A title's last byte, or 0 for none. */
static char title_last(const litryn_vector *title)
{
    return title->length ? ((const char *)title->data)[title->length - 1] : '\0';
}

/* A title's bytes from `at` on as the text they show: each run no UTF-8 holds one U+FFFD, as the
 * heading's own text shows it (LANGUAGE "Problems and their stand-ins"). */
static litryn_result title_shown(litryn_vector *title, size_t at)
{
    const unsigned char *bytes = (const unsigned char *)title->data;
    size_t first = at;
    while (first < title->length && litryn_utf8_scalar_at(bytes + first, title->length - first))
    {
        first += litryn_utf8_scalar_at(bytes + first, title->length - first);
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
        const size_t scalar = litryn_utf8_scalar_at(from + i, rest.length - i);
        static const unsigned char replacement[3] = {0xefu, 0xbfu, 0xbdu};
        r = scalar ? litryn_vector_append(title, from + i, scalar)
                   : litryn_vector_append(title, replacement, sizeof(replacement));
        i += scalar ? scalar : litryn_utf8_malformed_at(from + i, rest.length - i);
    }
    litryn_vector_destroy(&rest);
    return r;
}

/* Appends `origin`'s bytes to a title, any maths mark among them made control text as
 * litryn_semantic_title_append makes it; *blank whether they are space alone, which is not
 * appended. */
static litryn_result title_origin(const walker *w, litryn_authored_origin origin,
                                  litryn_vector *title, bool *blank)
{
    if (origin.length > SIZE_MAX - title->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t at = title->length;
    TRY(litryn_vector_reserve(title, at + origin.length));
    char *bytes = (char *)title->data + at;
    TRY(litryn_authored_result_copy_origin(w->authored, &origin, w->source_id, w->source, bytes));
    *blank = true;
    for (size_t i = 0; i < origin.length; ++i)
    {
        *blank =
            *blank && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n');
        if (bytes[i] == LITRYN_SEMANTIC_MATH_OPEN || bytes[i] == LITRYN_SEMANTIC_MATH_CLOSE)
        {
            bytes[i] = '\x7f';
        }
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
                    if (title->length && title_last(title) != ' ')
                    {
                        TRY(litryn_vector_append(title, " ", 1));
                    }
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
            else if (fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE &&
                     fragment.value != ' ' && fragment.value != '\t')
            {
                /* A fixed-width `\\space(kind)` keeps its character in the title. */
                const char c[3] = {(char)(0xe0u | (fragment.value >> 12)),
                                   (char)(0x80u | ((fragment.value >> 6) & 0x3fu)),
                                   (char)(0x80u | (fragment.value & 0x3fu))};
                TRY(litryn_semantic_title_append(title, c, 3));
            }
            else if (fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
                     fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                     fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE)
            {
                if (title->length && title_last(title) != ' ')
                {
                    TRY(litryn_vector_append(title, " ", 1));
                }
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
            if (memchr(bytes + 1, LITRYN_SEMANTIC_MATH_OPEN, origin.length) ||
                memchr(bytes + 1, LITRYN_SEMANTIC_MATH_CLOSE, origin.length))
            {
                continue; /* A notation holding the marks is no maths a title can mark. */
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

litryn_semantic_mark litryn_semantic_mark_of(const litryn_semantic_records *r)
{
    return (litryn_semantic_mark){.entries = r->entries.length,
                                  .issues = r->issues.length,
                                  .references = r->references.length,
                                  .empty_bodies = r->empty_bodies.length,
                                  .bylines = r->bylines.length,
                                  .calls = r->calls.length};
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
        r = litryn_held_text_hold(w->text, title.data, title.length, &entry->title);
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
    return litryn_vector_append(&w->into->entries, entry, 1);
}

/* Whether the block `node` is a \\title, or an \\author when `author`. */
static litryn_result title_block(const walker *w, litryn_authored_handle node, bool author,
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
    char bytes[6];
    const size_t length = author ? 6 : 5;
    if (segment.length != length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(w->authored, &segment, w->source_id, w->source, bytes));
    *out = !memcmp(bytes, author ? "author" : "title", length);
    return LITRYN_OK;
}

/* A \\title's or \\author's plain text, unless it is empty. */
static litryn_result byline(walker *w, litryn_authored_handle node, bool author)
{
    litryn_semantic_entry read = {0};
    TRY(entry_title(w, node, &read));
    const litryn_semantic_byline line = {.text = read.title, .author = author};
    return named(read.title) ? litryn_vector_append(&w->into->bylines, &line, 1) : LITRYN_OK;
}

static litryn_result visit_item(walker *w, litryn_authored_handle node,
                                litryn_authored_node_info info, bool ordered, unsigned *counter,
                                unsigned depth)
{
    /* A numbered item's marker is its list's numbering, given in the finishing pass. */
    litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_ITEM,
                                   .level = w->list_depth,
                                   .numbered = ordered,
                                   .value = *counter,
                                   .numbering = w->list_numbering};
    entry.style = w->list_style;
    /* Its id, a reference's target (LANGUAGE §8 "Numbered elements"). */
    TRY(symbol_option(w, node, "id", &entry.label, &entry.label_in_item));
    /* Its marker until numbering: its level's bullet, or its value and a full stop. */
    char marker[32];
    const int written =
        ordered ? snprintf(marker, sizeof(marker), "%u.", *counter)
                : snprintf(marker, sizeof(marker), "%s", litryn_semantic_list_bullet(entry.level));
    if (written < 0 || (size_t)written >= sizeof(marker))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_held_text_hold(w->text, marker, (size_t)written, &entry.number));
    *counter = next_count(*counter);
    TRY(add_entry(w, &entry, node));
    const size_t parent = w->parent_item;
    w->parent_item = w->into->entries.length - 1;
    const litryn_result r = visit_inputs(w, node, info, depth);
    w->parent_item = parent;
    return r;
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
        return litryn_vector_append(&w->into->issues, &deep, 1);
    }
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
    const bool ordered = !strcmp(kind, "numbered");
    unsigned counter;
    TRY(integer_value(w, start, 1, &counter));
    const litryn_semantic_numbering outer = w->list_numbering;
    TRY(numbering_value(w, numbering, LITRYN_COUNTER_TAKES_LIST, &w->list_numbering));
    /* Its items' numbering comes from its own style before any `for: \\list` style. */
    const char *outer_style = w->list_style;
    litryn_authored_origin style_at;
    TRY(hold_symbol(w, style, &w->list_style, &style_at));
    ++w->list_depth;
    /* Items are found through the single body's paragraphs and bare constructs. */
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(w->authored, node, i, &entry));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info body;
        TRY(litryn_authored_result_node(w->authored, entry.target, &body));
        for (size_t c = 0; c < body.child_count; ++c)
        {
            litryn_authored_handle child;
            litryn_authored_node_info child_info;
            TRY(litryn_authored_result_child(w->authored, entry.target, c, &child));
            TRY(litryn_authored_result_node(w->authored, child, &child_info));
            const size_t inner =
                child_info.kind == LITRYN_AUTHORED_PARAGRAPH ? child_info.child_count : 1;
            for (size_t k = 0; k < inner; ++k)
            {
                litryn_authored_handle item = child;
                litryn_authored_node_info item_info = child_info;
                if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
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
                    TRY(visit_item(w, item, item_info, ordered, &counter, depth + 1));
                }
            }
        }
    }
    --w->list_depth;
    w->list_numbering = outer;
    w->list_style = outer_style;
    return LITRYN_OK;
}

static litryn_result read_reference(const walker *w, litryn_authored_handle node, bool link,
                                    bool *present, litryn_semantic_reference *out)
{
    litryn_semantic_reference r = {.item = litryn_authored_handle_null(), .link = link};
    litryn_authored_handle target;
    litryn_authored_handle show_value;
    const litryn_semantic_option show_option = {"show", &show_value};
    litryn_authored_node_info command;
    TRY(litryn_authored_result_node(w->authored, node, &command));
    TRY(litryn_semantic_options_read(w->source, w->source_id, w->authored, node,
                                     command.entry_count, &target, &show_option, link ? 0 : 1));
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

litryn_result litryn_semantic_read_reference(litryn_semantic_index *holder,
                                             const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             litryn_authored_handle node, size_t story,
                                             bool *present, litryn_semantic_reference *out)
{
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, node, &construct));
    const walker w = {.allocator = holder->allocator,
                      .text = &holder->text,
                      .source = source,
                      .source_id = id,
                      .authored = authored};
    TRY(read_reference(&w, node, construct.core_form == LITRYN_AUTHORED_CORE_LINK, present, out));
    out->story = *present ? story : out->story;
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
    r = r == LITRYN_OK ? litryn_held_text_hold(w->text, name.data, name.length, out) : r;
    litryn_vector_destroy(&name);
    return r;
}

/* Records `node`, an inline format with nothing in it, by its whole bytes. */
static litryn_result empty_body(walker *w, litryn_authored_handle node)
{
    litryn_authored_origin o;
    TRY(whole(w, node, &o));
    return o.length ? litryn_vector_append(&w->into->empty_bodies, &o, 1) : LITRYN_OK;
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
        w->facts->deep = true;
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
            const litryn_semantic_note note = {.node = node,
                                               .entry = w->into->entries.length - 1,
                                               .footnote = footnote,
                                               .nested = w->into == &w->facts->bodies};
            return litryn_vector_append(&w->facts->notes, &note, 1);
        }
        case LITRYN_AUTHORED_CORE_ENDNOTES:
        {
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_ENDNOTES};
            TRY(add_entry(w, &entry, node));
            if (w->into == &w->facts->item && !w->open_calls)
            {
                const litryn_semantic_mark at = litryn_semantic_mark_of(w->into);
                TRY(litryn_vector_append(&w->facts->collects, &at, 1));
            }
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
                TRY(litryn_vector_append(&w->into->references, &r, 1));
            }
            break;
        }
        case LITRYN_AUTHORED_CORE_NONE:
        {
            if (litryn_authored_handle_equal(node, w->picture))
            {
                return LITRYN_OK; /* An artwork's use: no text, and no call. */
            }
            litryn_semantic_call call = {.first = litryn_semantic_mark_of(w->into)};
            const size_t at = w->into->calls.length;
            TRY(call_name(w, &construct, &call.name));
            TRY(litryn_vector_append(&w->into->calls, &call, 1));
            ++w->open_calls;
            TRY(visit_inputs(w, node, info, depth));
            --w->open_calls;
            ((litryn_semantic_call *)w->into->calls.data)[at].end =
                litryn_semantic_mark_of(w->into);
            return LITRYN_OK;
        }
        case LITRYN_AUTHORED_CORE_FIGURE_VISUAL:
        case LITRYN_AUTHORED_CORE_ANCHORED:
            /* A figure's picture, an anchored object: no text, and an artwork use is no call. */
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_BLOCK:
        {
            bool title = false, author = false;
            if (construct.complete)
            {
                TRY(title_block(w, node, false, &title));
                TRY(title ? LITRYN_OK : title_block(w, node, true, &author));
            }
            TRY(title || author ? byline(w, node, author) : LITRYN_OK);
            break;
        }
        default:
            break;
    }
    return visit_inputs(w, node, info, depth);
}

static litryn_result records_init(litryn_semantic_records *r, litryn_allocator a)
{
    TRY(litryn_vector_init(&r->entries, a, sizeof(litryn_semantic_entry),
                           _Alignof(litryn_semantic_entry)));
    TRY(litryn_vector_init(&r->issues, a, sizeof(litryn_semantic_issue),
                           _Alignof(litryn_semantic_issue)));
    TRY(litryn_vector_init(&r->references, a, sizeof(litryn_semantic_reference),
                           _Alignof(litryn_semantic_reference)));
    TRY(litryn_vector_init(&r->empty_bodies, a, sizeof(litryn_authored_origin),
                           _Alignof(litryn_authored_origin)));
    TRY(litryn_vector_init(&r->bylines, a, sizeof(litryn_semantic_byline),
                           _Alignof(litryn_semantic_byline)));
    return litryn_vector_init(&r->calls, a, sizeof(litryn_semantic_call),
                              _Alignof(litryn_semantic_call));
}

static void records_destroy(litryn_semantic_records *r)
{
    litryn_vector_destroy(&r->entries);
    litryn_vector_destroy(&r->issues);
    litryn_vector_destroy(&r->references);
    litryn_vector_destroy(&r->empty_bodies);
    litryn_vector_destroy(&r->bylines);
    litryn_vector_destroy(&r->calls);
}

/* An origin in the item at `item`, taken from its place: see litryn_semantic_facts. */
static void place(litryn_authored_origin *o, litryn_authored_origin item)
{
    o->start = o->start || o->length ? o->start - item.start + 1 : 0;
}

static void records_place(litryn_semantic_records *r, litryn_authored_origin item)
{
    litryn_semantic_entry *entries = r->entries.data;
    for (size_t i = 0; i < r->entries.length; ++i)
    {
        place(&entries[i].in_item, item);
        place(&entries[i].label_in_item, item);
        place(&entries[i].text_in_item, item);
    }
    litryn_semantic_issue *issues = r->issues.data;
    for (size_t i = 0; i < r->issues.length; ++i)
    {
        place(&issues[i].origin, item);
    }
    litryn_semantic_reference *references = r->references.data;
    for (size_t i = 0; i < r->references.length; ++i)
    {
        place(&references[i].in_item, item);
        place(&references[i].target_in_item, item);
    }
    litryn_authored_origin *empty = r->empty_bodies.data;
    for (size_t i = 0; i < r->empty_bodies.length; ++i)
    {
        place(&empty[i], item);
    }
}

static litryn_result facts_read(litryn_semantic_facts *f, litryn_allocator a,
                                const litryn_semantic_reader *from, litryn_authored_handle item)
{
    *f = (litryn_semantic_facts){.allocator = a, .holders = 1};
    litryn_held_text_init(&f->text, a);
    TRY(records_init(&f->item, a));
    TRY(records_init(&f->bodies, a));
    TRY(litryn_vector_init(&f->notes, a, sizeof(litryn_semantic_note),
                           _Alignof(litryn_semantic_note)));
    TRY(litryn_vector_init(&f->collects, a, sizeof(litryn_semantic_mark),
                           _Alignof(litryn_semantic_mark)));
    walker w = {.facts = f,
                .into = &f->item,
                .allocator = a,
                .text = &f->text,
                .source = from->source,
                .source_id = from->id,
                .authored = from->authored,
                .picture = litryn_authored_handle_null(),
                .parent_item = SIZE_MAX,
                .list_style = ""};
    TRY(visit(&w, item, 1));
    /* What a note's body holds (figures, items) stands apart from the item it is written in. A
     * note in a note is refused; it is an entry all the same. */
    w.into = &f->bodies;
    for (size_t k = 0; k < f->notes.length; ++k)
    {
        const litryn_authored_handle node = ((const litryn_semantic_note *)f->notes.data)[k].node;
        const litryn_semantic_mark first = litryn_semantic_mark_of(w.into);
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(from->authored, node, &info));
        TRY(visit_inputs(&w, node, info, 1));
        litryn_semantic_note *note = (litryn_semantic_note *)f->notes.data + k;
        note->first = first;
        note->end = litryn_semantic_mark_of(w.into);
    }
    litryn_authored_origin at;
    TRY(whole(&w, item, &at));
    records_place(&f->item, at);
    records_place(&f->bodies, at);
    return LITRYN_OK;
}

static void facts_destroy(litryn_semantic_facts *f)
{
    records_destroy(&f->item);
    records_destroy(&f->bodies);
    litryn_vector_destroy(&f->notes);
    litryn_vector_destroy(&f->collects);
    litryn_held_text_destroy(&f->text);
}

litryn_result litryn_semantic_facts_make(litryn_allocator a, const litryn_semantic_reader *from,
                                         litryn_authored_handle item,
                                         const litryn_semantic_facts **out)
{
    *out = NULL;
    void *memory = NULL;
    TRY(litryn_allocate(a, sizeof(litryn_semantic_facts), _Alignof(litryn_semantic_facts),
                        &memory));
    litryn_semantic_facts *f = memory;
    const litryn_result r = facts_read(f, a, from, item);
    if (r != LITRYN_OK)
    {
        litryn_semantic_facts_drop(f);
        return r;
    }
    *out = f;
    return LITRYN_OK;
}

void litryn_semantic_facts_hold(const litryn_semantic_facts *f)
{
    ++((litryn_semantic_facts *)f)->holders;
}

void litryn_semantic_facts_drop(const litryn_semantic_facts *f)
{
    litryn_semantic_facts *held = (litryn_semantic_facts *)f;
    if (held && !--held->holders)
    {
        const litryn_allocator a = held->allocator;
        facts_destroy(held);
        litryn_deallocate(a, held, sizeof(*held), _Alignof(litryn_semantic_facts));
    }
}

static bool origin_same(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length &&
           a.role == b.role && a.occurrence == b.occurrence;
}

static bool numbering_same(const litryn_semantic_numbering *a, const litryn_semantic_numbering *b)
{
    return a->style == b->style && a->reset == b->reset && a->length == b->length &&
           (!a->length || !memcmp(a->format, b->format, a->length));
}

static bool entry_same(const litryn_semantic_entry *a, const litryn_semantic_entry *b)
{
    return a->kind == b->kind && litryn_authored_handle_equal(a->node, b->node) &&
           origin_same(a->in_item, b->in_item) && origin_same(a->label_in_item, b->label_in_item) &&
           origin_same(a->text_in_item, b->text_in_item) && a->level == b->level &&
           a->numbered == b->numbered && a->listed == b->listed &&
           a->pictureless == b->pictureless && a->start == b->start && a->value == b->value &&
           a->parent == b->parent && numbering_same(&a->numbering, &b->numbering) &&
           same_name(a->label, b->label) && same_name(a->number, b->number) &&
           same_name(a->style, b->style) && same_name(a->title, b->title) &&
           same_name(a->figure_kind, b->figure_kind);
}

static bool mark_same(litryn_semantic_mark a, litryn_semantic_mark b)
{
    return a.entries == b.entries && a.issues == b.issues && a.references == b.references &&
           a.empty_bodies == b.empty_bodies && a.bylines == b.bylines && a.calls == b.calls;
}

static bool records_same(const litryn_semantic_records *a, const litryn_semantic_records *b)
{
    bool same = mark_same(litryn_semantic_mark_of(a), litryn_semantic_mark_of(b));
    for (size_t i = 0; same && i < a->entries.length; ++i)
    {
        same = entry_same((const litryn_semantic_entry *)a->entries.data + i,
                          (const litryn_semantic_entry *)b->entries.data + i);
    }
    for (size_t i = 0; same && i < a->issues.length; ++i)
    {
        const litryn_semantic_issue *x = (const litryn_semantic_issue *)a->issues.data + i;
        const litryn_semantic_issue *y = (const litryn_semantic_issue *)b->issues.data + i;
        same = x->kind == y->kind && x->code == y->code && origin_same(x->origin, y->origin) &&
               same_name(x->label, y->label);
    }
    for (size_t i = 0; same && i < a->references.length; ++i)
    {
        const litryn_semantic_reference *x =
            (const litryn_semantic_reference *)a->references.data + i;
        const litryn_semantic_reference *y =
            (const litryn_semantic_reference *)b->references.data + i;
        same = origin_same(x->in_item, y->in_item) &&
               origin_same(x->target_in_item, y->target_in_item) && x->link == y->link &&
               x->url == y->url && x->numbered == y->numbered && x->titled == y->titled &&
               same_name(x->label, y->label);
    }
    for (size_t i = 0; same && i < a->empty_bodies.length; ++i)
    {
        same = origin_same(((const litryn_authored_origin *)a->empty_bodies.data)[i],
                           ((const litryn_authored_origin *)b->empty_bodies.data)[i]);
    }
    for (size_t i = 0; same && i < a->bylines.length; ++i)
    {
        const litryn_semantic_byline *x = (const litryn_semantic_byline *)a->bylines.data + i;
        const litryn_semantic_byline *y = (const litryn_semantic_byline *)b->bylines.data + i;
        same = x->author == y->author && same_name(x->text, y->text);
    }
    for (size_t i = 0; same && i < a->calls.length; ++i)
    {
        const litryn_semantic_call *x = (const litryn_semantic_call *)a->calls.data + i;
        const litryn_semantic_call *y = (const litryn_semantic_call *)b->calls.data + i;
        same = same_name(x->name, y->name) && mark_same(x->first, y->first) &&
               mark_same(x->end, y->end);
    }
    return same;
}

bool litryn_semantic_facts_equal(const litryn_semantic_facts *a, const litryn_semantic_facts *b)
{
    if (!a || !b)
    {
        return a == b;
    }
    bool same = a->deep == b->deep && a->notes.length == b->notes.length &&
                a->collects.length == b->collects.length && records_same(&a->item, &b->item) &&
                records_same(&a->bodies, &b->bodies);
    for (size_t i = 0; same && i < a->notes.length; ++i)
    {
        const litryn_semantic_note *x = (const litryn_semantic_note *)a->notes.data + i;
        const litryn_semantic_note *y = (const litryn_semantic_note *)b->notes.data + i;
        same = litryn_authored_handle_equal(x->node, y->node) && x->entry == y->entry &&
               x->footnote == y->footnote && x->nested == y->nested &&
               mark_same(x->first, y->first) && mark_same(x->end, y->end);
    }
    for (size_t i = 0; same && i < a->collects.length; ++i)
    {
        same = mark_same(((const litryn_semantic_mark *)a->collects.data)[i],
                         ((const litryn_semantic_mark *)b->collects.data)[i]);
    }
    return same;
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

static bool exact_length_literal(const char *value, size_t length)
{
    static const char *const units[] = {"in", "pt", "mm", "cm", "pc"};
    size_t at = 0;
    bool nonzero = false, point = false;
    for (; at < length && ((value[at] >= '0' && value[at] <= '9') || value[at] == '.'); ++at)
    {
        if (value[at] == '.' && (point || !at))
        {
            return false;
        }
        point = point || value[at] == '.';
        nonzero = nonzero || (value[at] != '.' && value[at] != '0');
    }
    if (!nonzero || !at || value[at - 1] == '.' || length - at != 2)
    {
        return false;
    }
    for (size_t u = 0; u < sizeof(units) / sizeof(units[0]); ++u)
    {
        if (!memcmp(value + at, units[u], 2))
        {
            return true;
        }
    }
    return false;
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

/* An option as inserted: `before`, `key:` unless none, the value, `after`. */
static litryn_result written_option(litryn_vector *bytes, const char *before, const char *key,
                                    const char *value, size_t length, const char *after)
{
    TRY(litryn_vector_append(bytes, before, strlen(before)));
    if (key)
    {
        TRY(litryn_vector_append(bytes, key, strlen(key)));
        TRY(litryn_vector_append(bytes, ":", 1));
    }
    TRY(litryn_vector_append(bytes, value, length));
    return litryn_vector_append(bytes, after, strlen(after));
}

/* litryn_semantic_figure_plan's work: `alt` holds an alt text's spelling and `old` the option's
 * current bytes, each however long. */
static litryn_result figure_plan(const litryn_source *source, litryn_source_id id,
                                 const litryn_authored_result *authored,
                                 const litryn_semantic_entry *figure,
                                 litryn_semantic_figure_field field, const char *value,
                                 size_t length, litryn_vector *bytes, litryn_vector *alt,
                                 litryn_vector *old, litryn_source_edit *out)
{
    static const char *const keys[] = {"width", "height", "alt", "id", "anchor", "align", "span"};
    if (!source || !authored || !figure || figure->kind != LITRYN_SEMANTIC_FIGURE || !out ||
        field > LITRYN_SEMANTIC_FIGURE_SPAN || (length && !value) || !bytes ||
        bytes->element_size != 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_clear(bytes);
    /* The figure's own options (its id, anchor and align), else its picture's. */
    const bool own = field == LITRYN_SEMANTIC_FIGURE_ID || field == LITRYN_SEMANTIC_FIGURE_ANCHOR ||
                     field == LITRYN_SEMANTIC_FIGURE_ALIGN || field == LITRYN_SEMANTIC_FIGURE_SPAN;
    char written[768];
    const char *spelled = written;
    size_t spelled_length = 0;
    if (field == LITRYN_SEMANTIC_FIGURE_SPAN)
    {
        /* `all`, or a whole number of columns from 2, as written: any count an unsigned 32-bit
         * word holds but its last (LANGUAGE §12 "Limits"). */
        const bool all = length == 3 && !memcmp(value, "all", 3);
        unsigned long long columns = 0;
        bool number = length && length <= 10 && value[0] != '0';
        for (size_t k = 0; number && k < length; ++k)
        {
            number = value[k] >= '0' && value[k] <= '9';
            columns = columns * 10u + (unsigned)(value[k] - '0');
        }
        number = number && columns >= 2 && columns < 0xffffffffull;
        if (!all && !number)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(written, value, length);
        spelled_length = length;
    }
    else if (field == LITRYN_SEMANTIC_FIGURE_ANCHOR || field == LITRYN_SEMANTIC_FIGURE_ALIGN)
    {
        /* One word the figure takes: an anchor placed (`above`, `top`, `bottom`), or an
         * alignment. */
        static const char *const anchors[] = {"above", "top", "bottom", "outside", "inside", NULL};
        static const char *const aligns[] = {"start", "center", "end", NULL};
        const char *const *words = field == LITRYN_SEMANTIC_FIGURE_ANCHOR ? anchors : aligns;
        bool known = false;
        for (size_t k = 0; words[k] && !known; ++k)
        {
            known = strlen(words[k]) == length && !memcmp(words[k], value, length);
        }
        if (!known)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(written, value, length);
        spelled_length = length;
    }
    else if (field == LITRYN_SEMANTIC_FIGURE_ALT)
    {
        /* Quoted and escaped, however long. */
        TRY(length > (SIZE_MAX - 2) / 2 ? LITRYN_ERROR_OVERFLOW
                                        : litryn_vector_reserve(alt, 2 * length + 2));
        TRY(litryn_vector_append(alt, "\"", 1));
        for (size_t i = 0; i < length; ++i)
        {
            if ((unsigned char)value[i] < 0x20)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (value[i] == '"' || value[i] == '\\')
            {
                TRY(litryn_vector_append(alt, "\\", 1));
            }
            TRY(litryn_vector_append(alt, &value[i], 1));
        }
        TRY(litryn_vector_append(alt, "\"", 1));
        spelled = alt->data;
        spelled_length = alt->length;
    }
    else if (field == LITRYN_SEMANTIC_FIGURE_ID)
    {
        if (named(figure->label) || !litryn_name_valid((const unsigned char *)value, length, false))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        spelled = value; /* A name, written as it is, however long. */
        spelled_length = length;
    }
    else
    {
        if (length >= 64 || !exact_length_literal(value, length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(written, value, length);
        spelled_length = length;
    }
    /* The id, anchor and align are the figure's; size and alternative text are its picture's. */
    litryn_authored_handle owner = figure->node;
    if (!own)
    {
        TRY(litryn_semantic_figure_visual(authored, figure->node, &owner));
        if (!litryn_authored_handle_is_valid(owner))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const walker w = {.source = source, .source_id = id, .authored = authored};
    litryn_authored_origin head;
    TRY(whole(&w, owner, &head));
    /* A picture written directly, a bare \\image or a use of an artwork, takes one length, which
     * the other follows (LANGUAGE §5 "Placed pictures size alike"). */
    bool use = false;
    if (!own)
    {
        litryn_authored_construct_info picture;
        TRY(litryn_authored_result_construct(authored, owner, &picture));
        use = picture.core_form == LITRYN_AUTHORED_CORE_NONE;
        litryn_authored_origin other = {0};
        char word[7] = {0};
        if (!use && field != LITRYN_SEMANTIC_FIGURE_ALT && head.length >= 6)
        {
            const litryn_authored_origin command = {.start = head.start, .length = 6};
            TRY(litryn_authored_result_copy_origin(authored, &command, id, source, word));
        }
        if ((use || !strcmp(word, "\\image")) && field != LITRYN_SEMANTIC_FIGURE_ALT)
        {
            TRY(litryn_semantic_option_origin(
                source, id, authored, owner,
                keys[field == LITRYN_SEMANTIC_FIGURE_WIDTH ? LITRYN_SEMANTIC_FIGURE_HEIGHT
                                                           : LITRYN_SEMANTIC_FIGURE_WIDTH],
                &other));
            if (other.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_authored_origin current;
    TRY(litryn_semantic_option_origin(source, id, authored, owner, keys[field], &current));
    if (current.length)
    {
        /* The option's current bytes, however long. */
        TRY(current.length == SIZE_MAX ? LITRYN_ERROR_OVERFLOW
                                       : litryn_vector_reserve(old, current.length + 1));
        char *held = old->data;
        TRY(litryn_authored_result_copy_origin(authored, &current, id, source, held));
        for (size_t i = 0; field != LITRYN_SEMANTIC_FIGURE_ALT && i < current.length; ++i)
        {
            if (held[i] == '\n' || held[i] == '\r')
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A spread value may hold comments. */
            }
        }
        TRY(litryn_vector_append(bytes, spelled, spelled_length));
        const bool same =
            current.length == spelled_length && !memcmp(held, spelled, spelled_length);
        *out =
            same ? (litryn_source_edit){0}
                 : (litryn_source_edit){current.start, current.length, bytes->data, spelled_length};
        return LITRYN_OK;
    }
    /* A new field goes first, after the name's exact spelling: `\\figure` takes its id as the
     * subject, written first without its name; a picture's option is written with its name. */
    char at[8];
    const size_t name_length = own ? 7 : 6;
    if (use)
    {
        /* After the use's name, `\\name(alt: …)`, or first in the options it writes. */
        litryn_authored_origin named = {0};
        litryn_authored_node_info picture;
        TRY(litryn_authored_result_node(authored, owner, &picture));
        for (size_t i = 0; i < picture.origin_count; ++i)
        {
            litryn_authored_origin origin;
            TRY(litryn_authored_result_origin(authored, owner, i, &origin));
            if (origin.role == LITRYN_AUTHORED_ORIGIN_NAME &&
                origin.start + origin.length > named.start + named.length)
            {
                named = origin; /* Its last segment's, `\\house.name`'s too. */
            }
        }
        if (!named.length || named.source_entry || named.start < head.start ||
            named.start + named.length > head.start + head.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t insert = named.start + named.length;
        char next[2] = {0};
        if (insert < head.start + head.length)
        {
            const litryn_authored_origin after = {.start = insert, .length = 1};
            TRY(litryn_authored_result_copy_origin(authored, &after, id, source, next));
        }
        const bool open = next[0] == '(';
        TRY(written_option(bytes, open ? "" : "(", keys[field], spelled, spelled_length,
                           open ? "," : ")"));
        *out = (litryn_source_edit){insert + open, 0, bytes->data, bytes->length};
        return LITRYN_OK;
    }
    if (head.length < name_length + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    head.length = name_length + 1;
    TRY(litryn_authored_result_copy_origin(authored, &head, id, source, at));
    const bool spelled_as =
        own ? !memcmp(at, "\\figure", 7) : !memcmp(at, "\\image", 6) || !memcmp(at, "\\group", 6);
    if (!spelled_as || (at[name_length] != '(' && at[name_length] != '{'))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool open = at[name_length] == '(';
    size_t insert = head.start + name_length + open;
    /* An image's file is its subject and stays first: the new option follows it. */
    litryn_authored_origin file = {0};
    if (!own && open && !memcmp(at, "\\image", 6))
    {
        TRY(litryn_semantic_option_origin(source, id, authored, owner, "file", &file));
    }
    /* A figure's id is its subject and stays first: its anchor or align follows it. */
    if (own && field != LITRYN_SEMANTIC_FIGURE_ID && open && named(figure->label))
    {
        TRY(litryn_semantic_option_origin(source, id, authored, owner, "id", &file));
    }
    if (file.length)
    {
        insert = file.start + file.length;
    }
    if (field == LITRYN_SEMANTIC_FIGURE_ID)
    {
        TRY(written_option(bytes, open ? "" : "(", NULL, spelled, spelled_length,
                           open ? "," : ")"));
    }
    else if (file.length)
    {
        TRY(written_option(bytes, ",", keys[field], spelled, spelled_length, ""));
    }
    else
    {
        TRY(written_option(bytes, open ? "" : "(", keys[field], spelled, spelled_length,
                           open ? "," : ")"));
    }
    *out = (litryn_source_edit){insert, 0, bytes->data, bytes->length};
    return LITRYN_OK;
}

litryn_result litryn_semantic_figure_plan(const litryn_source *source, litryn_source_id id,
                                          const litryn_authored_result *authored,
                                          const litryn_semantic_entry *figure,
                                          litryn_semantic_figure_field field, const char *value,
                                          size_t length, litryn_vector *bytes,
                                          litryn_source_edit *out)
{
    if (!bytes || bytes->element_size != 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector alt;
    litryn_vector old;
    TRY(litryn_vector_init(&alt, bytes->allocator, 1, 1));
    litryn_result r = litryn_vector_init(&old, bytes->allocator, 1, 1);
    r = r == LITRYN_OK ? figure_plan(source, id, authored, figure, field, value, length, bytes,
                                     &alt, &old, out)
                       : r;
    litryn_vector_destroy(&alt);
    litryn_vector_destroy(&old);
    return r;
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
