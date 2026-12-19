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

/* A figure kind's own counter: its name ("" the default), count and restart. */
typedef struct figure_counter
{
    const char *kind; /* Its first figure's, in the index's text. */
    /* Its label when no numbering gives one, held there too: "Figure {n}", "Listing {n}", or any
     * other kind's name capitalised. */
    const char *fallback;
    unsigned count, reset;
} figure_counter;

typedef struct walker
{
    litryn_semantic_index *index;
    const litryn_source *source;
    litryn_source_id source_id;
    const litryn_authored_result *authored;
    size_t story;
    bool reading, declares, calls, non_printing;
    unsigned list_depth;
    bool numbered_figure; /* Inside a figure of a reading story: its caption is counted. */
    /* The last figure's picture: a use of an artwork written directly there is no call. */
    litryn_authored_handle picture;
    litryn_semantic_artworks artworks; /* A use of one written in text is no call either. */
    size_t parent_item;                /* The item this content is in, or SIZE_MAX. */
    /* This text's endnotes no \\endnotes has collected yet: their bodies are read where one
     * collects them, as they are shown. */
    litryn_vector *endnotes;
    /* This text's footnotes, whose bodies are read at its end, where they are entered. */
    litryn_vector *footnotes;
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

litryn_result litryn_semantic_index_add(litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    litryn_semantic_entry copy = *e;
    TRY(litryn_held_text_copy(&x->text, e->title, &copy.title));
    TRY(litryn_held_text_copy(&x->text, e->number, &copy.number));
    TRY(litryn_held_text_copy(&x->text, e->label, &copy.label));
    TRY(litryn_held_text_copy(&x->text, e->style, &copy.style));
    TRY(litryn_held_text_copy(&x->text, e->figure_kind, &copy.figure_kind));
    TRY(litryn_held_text_hold(&x->text, e->numbering.format, e->numbering.length,
                              &copy.numbering.format));
    return litryn_vector_append(&x->entries, &copy, 1);
}

litryn_result litryn_semantic_index_init(litryn_semantic_index *x, litryn_allocator allocator)
{
    if (!x || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *x = (litryn_semantic_index){.allocator = allocator, .title = "", .authors = ""};
    litryn_held_text_init(&x->text, allocator);
    TRY(litryn_vector_init(&x->entries, allocator, sizeof(litryn_semantic_entry),
                           _Alignof(litryn_semantic_entry)));
    TRY(litryn_vector_init(&x->issues, allocator, sizeof(litryn_semantic_issue),
                           _Alignof(litryn_semantic_issue)));
    TRY(litryn_vector_init(&x->by_node, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->by_label, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->by_occurrence, allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->stories, allocator, sizeof(litryn_semantic_story),
                           _Alignof(litryn_semantic_story)));
    TRY(litryn_vector_init(&x->styles, allocator, sizeof(litryn_semantic_style),
                           _Alignof(litryn_semantic_style)));
    TRY(litryn_vector_init(&x->figure_kinds, allocator, sizeof(figure_counter),
                           _Alignof(figure_counter)));
    TRY(litryn_vector_init(&x->empty_bodies, allocator, sizeof(litryn_authored_origin),
                           _Alignof(litryn_authored_origin)));
    return litryn_vector_init(&x->references, allocator, sizeof(litryn_semantic_reference),
                              _Alignof(litryn_semantic_reference));
}

void litryn_semantic_index_destroy(litryn_semantic_index *x)
{
    if (x)
    {
        litryn_vector_destroy(&x->entries);
        litryn_vector_destroy(&x->issues);
        litryn_vector_destroy(&x->by_node);
        litryn_vector_destroy(&x->by_label);
        litryn_vector_destroy(&x->by_occurrence);
        litryn_vector_destroy(&x->stories);
        litryn_vector_destroy(&x->styles);
        litryn_vector_destroy(&x->figure_kinds);
        litryn_vector_destroy(&x->empty_bodies);
        litryn_vector_destroy(&x->references);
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

static litryn_result issue(litryn_semantic_index *x, litryn_semantic_issue_kind kind,
                           litryn_authored_origin origin, const char *label)
{
    litryn_semantic_issue item = {.kind = kind, .origin = origin};
    TRY(litryn_held_text_copy(&x->text, label, &item.label));
    return litryn_vector_append(&x->issues, &item, 1);
}

/* The Symbol, Boolean or scalar value of a named option; null when absent. `id`, `to` and `file`
 * are subjects (LANGUAGE §2), written first without a name, as in `\\heading(method){…}`,
 * `\\ref(method)` and `\\image("map.png")`; an option spelled with their name is no subject. */
static litryn_result option(const walker *w, litryn_authored_handle node, const char *key,
                            litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(w->authored, node, &info));
    const size_t length = strlen(key);
    const bool subject = !strcmp(key, "id") || !strcmp(key, "target") || !strcmp(key, "file");
    for (size_t i = 0; !subject && i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(w->authored, node, i, &entry));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(w->authored, entry.target, &binding));
        if (binding.kind != LITRYN_AUTHORED_BINDING || binding.entry_count != 1)
        {
            continue;
        }
        litryn_authored_name name;
        size_t segments;
        TRY(litryn_authored_result_name(w->authored, entry.target, &name));
        TRY(litryn_authored_result_name_segment_count(w->authored, name, &segments));
        if (segments != 1)
        {
            continue;
        }
        litryn_authored_origin segment;
        TRY(litryn_authored_result_name_segment(w->authored, name, 0, &segment));
        if (segment.length != length)
        {
            continue;
        }
        char bytes[32];
        if (length >= sizeof(bytes))
        {
            continue;
        }
        TRY(litryn_authored_result_copy_origin(w->authored, &segment, w->source_id, w->source,
                                               bytes));
        if (memcmp(bytes, key, length) == 0)
        {
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(w->authored, entry.target, 0, &value));
            *out = value.target;
            return LITRYN_OK;
        }
    }
    if (!subject)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(w->authored, node, i, &entry));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(w->authored, entry.target, &argument));
        if (argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && argument.entry_count == 1)
        {
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(w->authored, entry.target, 0, &value));
            *out = value.target;
        }
        break; /* Only the first argument is a subject. */
    }
    return LITRYN_OK;
}

/* Where a named option's Symbol is written, its one optional qualifier included (a library's
 * generated label is `house.name`): empty when absent or no Symbol. */
static litryn_result symbol_at(const walker *w, litryn_authored_handle node, const char *key,
                               litryn_authored_origin *where)
{
    *where = (litryn_authored_origin){0};
    litryn_authored_handle value;
    TRY(option(w, node, key, &value));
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

/* A named option's Symbol, held whole in the index's text: "" when absent. */
static litryn_result symbol_option(const walker *w, litryn_authored_handle node, const char *key,
                                   const char **out, litryn_authored_origin *where)
{
    *out = "";
    TRY(symbol_at(w, node, key, where));
    if (!where->length)
    {
        return LITRYN_OK;
    }
    char *held = NULL;
    TRY(litryn_held_text_make(&w->index->text, where->length, &held));
    TRY(litryn_authored_result_copy_origin(w->authored, where, w->source_id, w->source, held));
    *out = held;
    return LITRYN_OK;
}

/* A keyword option's Symbol (`kind: numbered`, `show: title`, a counter's name) into `word`, ""
 * when absent or longer than any keyword `word` can hold: such a word is none of them. */
static litryn_result symbol_word(const walker *w, litryn_authored_handle node, const char *key,
                                 char *word, size_t capacity)
{
    litryn_authored_origin where;
    TRY(symbol_at(w, node, key, &where));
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

static litryn_result bool_option(const walker *w, litryn_authored_handle node, const char *key,
                                 bool fallback, bool *out)
{
    *out = fallback;
    litryn_authored_handle value;
    TRY(option(w, node, key, &value));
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

static litryn_result integer_option(const walker *w, litryn_authored_handle node, const char *key,
                                    unsigned fallback, unsigned *out)
{
    *out = fallback;
    litryn_authored_handle value;
    TRY(option(w, node, key, &value));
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
static litryn_result numbering_option(const walker *w, litryn_authored_handle node, unsigned takes,
                                      litryn_semantic_numbering *out)
{
    *out = (litryn_semantic_numbering){0};
    litryn_authored_handle value;
    TRY(option(w, node, "numbering", &value));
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
        TRY(symbol_word(w, node, "numbering", name, sizeof(name)));
        (void)litryn_semantic_numbering_read(name, strlen(name), false, out);
        return LITRYN_OK;
    }
    if (info.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return LITRYN_OK;
    }
    litryn_vector text = {0};
    TRY(litryn_vector_init(&text, w->index->allocator, 1, 1));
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
        r = r == LITRYN_OK ? litryn_held_text_copy(&w->index->text, NULL, &item.label) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&w->index->issues, &item, 1) : r;
    }
    /* A format is held whole in the index's text, however long. */
    else if (r == LITRYN_OK && valid &&
             litryn_semantic_numbering_read(text.data, text.length, true, out))
    {
        r = litryn_semantic_index_hold(w->index, out->format, out->length, &out->format);
        *out = r == LITRYN_OK ? *out : (litryn_semantic_numbering){0};
    }
    litryn_vector_destroy(&text);
    return r;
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
    TRY(litryn_vector_init(&text, w->index->allocator, 1, 1));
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
    TRY(litryn_held_text_copy(&w->index->text, NULL, &item.label));
    return litryn_vector_append(&w->index->issues, &item, 1);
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
    const char open = LITRYN_SEMANTIC_MATH_OPEN, close = LITRYN_SEMANTIC_MATH_CLOSE;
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
                           construct.core_form != LITRYN_AUTHORED_CORE_NOTE && i < info.entry_count;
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
    TRY(litryn_vector_init(&title, w->index->allocator, 1, 1));
    litryn_result r = title_text(w, node, 0, &title, &entry->text_origin);
    litryn_semantic_title_trim(&title);
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_index_hold(w->index, title.data, title.length, &entry->title);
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
    entry->story = w->story;
    entry->reading = w->reading;
    entry->non_printing = w->non_printing;
    TRY(whole(w, node, &entry->origin));
    /* Its title, label and names are held in the index's text already, or it has none. */
    entry->title = entry->title ? entry->title : "";
    entry->number = entry->number ? entry->number : "";
    entry->label = entry->label ? entry->label : "";
    entry->style = entry->style ? entry->style : "";
    entry->figure_kind = entry->figure_kind ? entry->figure_kind : "";
    return litryn_vector_append(&w->index->entries, entry, 1);
}

litryn_result litryn_semantic_note_footnote(const litryn_source *source, litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            litryn_authored_handle node, bool *footnote)
{
    *footnote = false;
    litryn_authored_name name;
    size_t segments;
    TRY(litryn_authored_result_name(authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &segments));
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin segment;
    TRY(litryn_authored_result_name_segment(authored, name, 0, &segment));
    char bytes[8];
    if (segment.length != sizeof(bytes))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(authored, &segment, id, source, bytes));
    *footnote = !memcmp(bytes, "footnote", sizeof(bytes));
    return LITRYN_OK;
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

/* A \\title's or \\author's plain text: the first title is the document's, and the authors are
 * joined with ", " (LANGUAGE "\\title, \\author"). */
static litryn_result title_text_of(walker *w, litryn_authored_handle node, bool author)
{
    litryn_semantic_entry read = {0};
    TRY(entry_title(w, node, &read));
    const char *now = author ? w->index->authors : w->index->title;
    if (!read.title || !read.title[0] || (!author && now[0]))
    {
        return LITRYN_OK;
    }
    if (!now[0])
    {
        *(author ? &w->index->authors : &w->index->title) = read.title;
        return LITRYN_OK;
    }
    litryn_vector joined;
    TRY(litryn_vector_init(&joined, w->index->allocator, 1, 1));
    litryn_result r = litryn_vector_append(&joined, now, strlen(now));
    r = r == LITRYN_OK ? litryn_vector_append(&joined, ", ", 2) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&joined, read.title, strlen(read.title)) : r;
    r = r == LITRYN_OK
            ? litryn_semantic_index_hold(w->index, joined.data, joined.length, &w->index->authors)
            : r;
    litryn_vector_destroy(&joined);
    return r;
}

typedef struct counters
{
    unsigned headings[6];
    unsigned char styles[6]; /* Each level's style, for `{k}`. */
} counters;

static litryn_result render(const litryn_semantic_numbering *n, const char *fallback,
                            unsigned value, const counters *c, const char *parent,
                            size_t parent_length, litryn_vector *out, size_t span[2]);

/* The built-in look of a list at `level` (LANGUAGE "Built-in looks"), repeating every three: its
 * bullet, "•", "–" and "•", and its numbering, "{n}.", "({n:a})" and "{n:i}.". */
static const char *list_bullet(unsigned level)
{
    return level % 3 == 2 ? "\xE2\x80\x93" : "\xE2\x80\xA2"; /* "–" and "•". */
}

static litryn_semantic_numbering list_numbering(unsigned level)
{
    static const struct
    {
        unsigned char style;
        const char *format;
    } levels[] = {{LITRYN_COUNTER_ROMAN, "{n:i}."},
                  {LITRYN_COUNTER_ARABIC, "{n}."},
                  {LITRYN_COUNTER_ALPHA, "({n:a})"}};

    const char *format = levels[level % 3].format;
    return (litryn_semantic_numbering){
        .style = levels[level % 3].style, .format = format, .length = strlen(format)};
}

litryn_result litryn_semantic_item_marker(bool ordered, unsigned level, size_t number,
                                          const litryn_semantic_numbering *numbering,
                                          const char *parent, size_t parent_length,
                                          litryn_vector *out)
{
    if (!ordered)
    {
        const char *bullet = list_bullet(level);
        return litryn_vector_append(out, bullet, strlen(bullet));
    }
    litryn_semantic_numbering n =
        numbering && (numbering->style || numbering->length) ? *numbering : list_numbering(level);
    n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
    const counters none = {{0}, {0}};
    size_t span[2];
    /* A generated item stands outside the index: no heading's number for it; `{p}` is the
     * enclosing item's label. */
    size_t fault = 0;
    const bool own =
        litryn_counter_format_fault(n.format, n.length,
                                    LITRYN_COUNTER_TAKES_LIST & ~LITRYN_COUNTER_TAKES_HEADINGS,
                                    &fault) == n.length;
    if (!own || n.style == LITRYN_COUNTER_NONE || number > (unsigned)-1)
    {
        return LITRYN_OK;
    }
    return render(&n, n.length ? "" : "{n}.", (unsigned)number, &none, parent, parent_length, out,
                  span);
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
    TRY(symbol_option(w, node, "id", &entry.label, &entry.label_origin));
    /* Its marker until numbering: its level's bullet, or its value and a full stop. */
    char marker[32];
    const int written = ordered ? snprintf(marker, sizeof(marker), "%u.", *counter)
                                : snprintf(marker, sizeof(marker), "%s", list_bullet(entry.level));
    if (written < 0 || (size_t)written >= sizeof(marker))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_semantic_index_hold(w->index, marker, (size_t)written, &entry.number));
    *counter = next_count(*counter);
    TRY(add_entry(w, &entry, node));
    const size_t parent = w->parent_item;
    w->parent_item = w->index->entries.length - 1;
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
        return issue(w->index, LITRYN_SEMANTIC_LIST_DEPTH, origin, NULL);
    }
    /* `kind: numbered` numbers the items; `bulleted`, the default, marks them. */
    char kind[16];
    TRY(symbol_word(w, node, "kind", kind, sizeof(kind)));
    const bool ordered = !strcmp(kind, "numbered");
    unsigned counter;
    TRY(integer_option(w, node, "start", 1, &counter));
    const litryn_semantic_numbering outer = w->list_numbering;
    TRY(numbering_option(w, node, LITRYN_COUNTER_TAKES_LIST, &w->list_numbering));
    /* Its items' numbering comes from its own style before any `for: \\list` style. */
    const char *outer_style = w->list_style;
    litryn_authored_origin style_at;
    TRY(symbol_option(w, node, "style", &w->list_style, &style_at));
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
    litryn_semantic_reference r = {.link = link, .story = w->story};
    TRY(symbol_option(w, node, "target", &r.label, &r.target));
    if (!r.label[0] && r.link)
    {
        /* A link's target written as a string is an address: \\link("https://…"). */
        litryn_authored_handle url;
        TRY(option(w, node, "target", &url));
        litryn_authored_node_info info;
        if (litryn_authored_handle_is_valid(url))
        {
            TRY(litryn_authored_result_node(w->authored, url, &info));
        }
        if (litryn_authored_handle_is_valid(url) && info.kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            TRY(whole(w, url, &r.target));
            r.url = true;
        }
    }
    *present = r.label[0] || r.url;
    if (*present && !link)
    {
        /* `show: label`, the default, `number` and `label-title` read the target's number;
         * `title` and `label-title` its title. */
        char show[16];
        TRY(symbol_word(w, node, "show", show, sizeof(show)));
        r.numbered = !show[0] || !strcmp(show, "label") || !strcmp(show, "number") ||
                     !strcmp(show, "label-title");
        r.titled = !strcmp(show, "title") || !strcmp(show, "label-title");
    }
    if (*present)
    {
        TRY(whole(w, node, &r.origin));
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
    const walker w = {
        .index = holder, .source = source, .source_id = id, .authored = authored, .story = story};
    return read_reference(&w, node, construct.core_form == LITRYN_AUTHORED_CORE_LINK, present, out);
}

/* Whether this construct names a declared artwork: its name, its segments joined by dots, as
 * content assembly reads it. */
static litryn_result artwork_use(const walker *w, const litryn_authored_construct_info *call,
                                 bool *out)
{
    *out = false;
    size_t segments;
    if (!w->artworks.declared ||
        litryn_authored_result_name_segment_count(w->authored, call->name, &segments) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    litryn_vector name;
    TRY(litryn_vector_init(&name, w->index->allocator, 1, 1));
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < segments; ++k)
    {
        litryn_authored_origin spelled;
        r = litryn_authored_result_name_segment(w->authored, call->name, k, &spelled);
        if (r == LITRYN_OK && k)
        {
            r = litryn_vector_append(&name, ".", 1);
        }
        if (r == LITRYN_OK && spelled.length > SIZE_MAX - name.length)
        {
            r = LITRYN_ERROR_OVERFLOW;
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_reserve(&name, name.length + spelled.length);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_copy_origin(w->authored, &spelled, w->source_id, w->source,
                                                   (char *)name.data + name.length);
            name.length += r == LITRYN_OK ? spelled.length : 0;
        }
    }
    const size_t used = name.length;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&name, "", 1);
    }
    *out = r == LITRYN_OK && used && w->artworks.declared(w->artworks.context, name.data);
    litryn_vector_destroy(&name);
    return r;
}

/* Records `node`, an inline format with nothing in it, by its whole bytes. */
static litryn_result empty_body(walker *w, litryn_authored_handle node)
{
    litryn_authored_origin o;
    TRY(whole(w, node, &o));
    return o.length ? litryn_vector_append(&w->index->empty_bodies, &o, 1) : LITRYN_OK;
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
        w->calls = true;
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
            if (!w->declares)
            {
                break;
            }
            litryn_semantic_entry entry = {.kind =
                                               heading ? LITRYN_SEMANTIC_HEADING
                                               : construct.core_form == LITRYN_AUTHORED_CORE_TABLE
                                                   ? LITRYN_SEMANTIC_TABLE
                                                   : LITRYN_SEMANTIC_FIGURE};
            TRY(symbol_option(w, node, "id", &entry.label, &entry.label_origin));
            litryn_authored_origin style_at;
            TRY(symbol_option(w, node, "style", &entry.style, &style_at));
            TRY(numbering_option(w, node, LITRYN_COUNTER_TAKES_ELEMENT, &entry.numbering));
            TRY(integer_option(w, node, "start", 0, &entry.start));
            /* Headings, tables and figures are listed by `\\contents` unless `contents: false`
             * (LANGUAGE §8 "Numbered elements"). */
            TRY(bool_option(w, node, "contents", true, &entry.listed));
            if (construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
            {
                TRY(litryn_semantic_figure_visual(w->authored, node, &w->picture));
                entry.pictureless = !litryn_authored_handle_is_valid(w->picture);
                litryn_authored_origin kind_at;
                TRY(symbol_option(w, node, "kind", &entry.figure_kind, &kind_at));
                if (!strcmp(entry.figure_kind, "figure"))
                {
                    entry.figure_kind = ""; /* The default kind, written out. */
                }
            }
            TRY(integer_option(w, node, "level", heading ? 1 : 0, &entry.level));
            if (heading && (entry.level < 1 || entry.level > 6))
            {
                entry.level = 1; /* Typography owns the located refusal. */
            }
            TRY(entry_title(w, node, &entry));
            TRY(add_entry(w, &entry, node));
            if (!heading && w->reading)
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
            if (!w->declares)
            {
                break;
            }
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_EQUATION};
            TRY(symbol_option(w, node, "id", &entry.label, &entry.label_origin));
            litryn_authored_origin style_at;
            TRY(symbol_option(w, node, "style", &entry.style, &style_at));
            TRY(numbering_option(w, node, LITRYN_COUNTER_TAKES_ELEMENT, &entry.numbering));
            TRY(integer_option(w, node, "start", 0, &entry.start));
            TRY(add_entry(w, &entry, node));
            return LITRYN_OK;
        }
        case LITRYN_AUTHORED_CORE_NOTE:
        {
            if (!w->declares)
            {
                break;
            }
            /* Numbered by its own kind's counter in the finishing pass; its body, set elsewhere,
             * may hold figures and lists, indexed where it is written. */
            bool footnote = false;
            TRY(litryn_semantic_note_footnote(w->source, w->source_id, w->authored, node,
                                              &footnote));
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_NOTE, .level = footnote ? 1 : 2};
            TRY(symbol_option(w, node, "id", &entry.label, &entry.label_origin));
            litryn_authored_origin style_at;
            TRY(symbol_option(w, node, "style", &entry.style, &style_at));
            TRY(numbering_option(w, node, LITRYN_COUNTER_TAKES_ELEMENT, &entry.numbering));
            TRY(integer_option(w, node, "start", 0, &entry.start));
            TRY(add_entry(w, &entry, node));
            /* A body is read where it is entered: an endnote's where \\endnotes collects it, a
             * footnote's at the end of its text. */
            return litryn_vector_append(footnote ? w->footnotes : w->endnotes, &node, 1);
        }
        case LITRYN_AUTHORED_CORE_ENDNOTES:
        {
            if (!w->declares)
            {
                break;
            }
            litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_ENDNOTES};
            TRY(add_entry(w, &entry, node));
            /* Each collected body in turn; a note in one is refused, so none is added here. */
            const size_t count = w->endnotes->length;
            for (size_t k = 0; k < count; ++k)
            {
                const litryn_authored_handle note =
                    ((const litryn_authored_handle *)w->endnotes->data)[k];
                litryn_authored_node_info note_info;
                TRY(litryn_authored_result_node(w->authored, note, &note_info));
                TRY(visit_inputs(w, note, note_info, depth));
            }
            w->endnotes->length = 0;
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
                TRY(litryn_vector_append(&w->index->references, &r, 1));
            }
            break;
        }
        case LITRYN_AUTHORED_CORE_NONE:
        {
            if (litryn_authored_handle_equal(node, w->picture))
            {
                return LITRYN_OK; /* An artwork's use: no text, and no call. */
            }
            /* An artwork's use written in text: one object of its line, a leaf as assembly
             * takes it, with no text and no call. */
            bool use = false;
            TRY(artwork_use(w, &construct, &use));
            if (use)
            {
                return LITRYN_OK;
            }
            w->calls = true;
            break;
        }
        case LITRYN_AUTHORED_CORE_FIGURE_VISUAL:
        case LITRYN_AUTHORED_CORE_ANCHORED:
            /* A figure's picture, an anchored object: no text, and an artwork use is no call. */
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_BLOCK:
        {
            bool title = false, author = false;
            if (w->declares && w->reading && !w->non_printing && construct.complete)
            {
                TRY(title_block(w, node, false, &title));
                TRY(title ? LITRYN_OK : title_block(w, node, true, &author));
            }
            TRY(title || author ? title_text_of(w, node, author) : LITRYN_OK);
            break;
        }
        default:
            break;
    }
    return visit_inputs(w, node, info, depth);
}

typedef enum index_order
{
    ORDER_NODE,
    ORDER_LABEL,
    ORDER_OCCURRENCE
} index_order;

static bool index_before(const litryn_semantic_entry *entries, size_t a, size_t b,
                         index_order order)
{
    if (order == ORDER_LABEL)
    {
        const int compare = strcmp(entries[a].label, entries[b].label);
        return compare ? compare < 0 : a < b;
    }
    if (order == ORDER_OCCURRENCE)
    {
        return entries[a].story != entries[b].story ? entries[a].story < entries[b].story
                                                    : entries[a].occurrence < entries[b].occurrence;
    }
    return entries[a].node.index < entries[b].node.index;
}

/* In-place heapsort: comparisons stay bounded for adversarial label lists. */
static void sort_indices(const litryn_semantic_entry *entries, size_t *items, size_t count,
                         index_order label)
{
    for (size_t start = count / 2, end = count; end > 1;)
    {
        if (start)
        {
            --start;
        }
        else
        {
            --end;
            const size_t top = items[end];
            items[end] = items[0];
            items[0] = top;
        }
        size_t root = start;
        for (;;)
        {
            size_t child = root * 2 + 1;
            if (child >= end)
            {
                break;
            }
            if (child + 1 < end && index_before(entries, items[child], items[child + 1], label))
            {
                ++child;
            }
            if (!index_before(entries, items[root], items[child], label))
            {
                break;
            }
            const size_t swap = items[root];
            items[root] = items[child];
            items[child] = swap;
            root = child;
        }
    }
}

static litryn_result build_stories(walker *w, litryn_semantic_index *x,
                                   const litryn_semantic_story *stories, size_t count,
                                   const litryn_semantic_visit *visits);

litryn_result litryn_semantic_index_build(litryn_semantic_index *x, const litryn_source *source,
                                          litryn_source_id id,
                                          const litryn_authored_result *authored,
                                          const litryn_semantic_story *stories, size_t count,
                                          const litryn_semantic_visit *visits,
                                          litryn_semantic_artworks artworks,
                                          litryn_semantic_elements elements)
{
    if (!x || !source || !authored || (count && !stories))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector endnotes = {0}, footnotes = {0};
    TRY(litryn_vector_init(&endnotes, x->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result made = litryn_vector_init(
        &footnotes, x->allocator, sizeof(litryn_authored_handle), _Alignof(litryn_authored_handle));
    if (made != LITRYN_OK)
    {
        litryn_vector_destroy(&endnotes);
        return made;
    }
    walker w = {.index = x,
                .source = source,
                .source_id = id,
                .authored = authored,
                .parent_item = SIZE_MAX,
                .list_style = "",
                .endnotes = &endnotes,
                .footnotes = &footnotes,
                .picture = litryn_authored_handle_null(),
                .artworks = artworks};
    const litryn_result r = build_stories(&w, x, stories, count, visits);
    litryn_vector_destroy(&endnotes);
    litryn_vector_destroy(&footnotes);
    TRY(r);
    return litryn_semantic_index_finish(x, x->calls, elements);
}

static litryn_result build_stories(walker *w, litryn_semantic_index *x,
                                   const litryn_semantic_story *stories, size_t count,
                                   const litryn_semantic_visit *visits)
{
    const litryn_authored_result *authored = w->authored;
    for (size_t s = 0; s < count; ++s)
    {
        litryn_semantic_story story = stories[s];
        w->story = story.story;
        w->reading = story.reading;
        w->non_printing = story.non_printing;
        w->declares = true;
        w->calls = false;
        /* Each text's own notes: footnotes entered after it, as assembly enters them, whatever
         * \\endnotes it holds. */
        w->endnotes->length = w->footnotes->length = 0;
        const litryn_semantic_visit all = {.all = true};
        const litryn_semantic_visit *read = visits ? visits + s : &all;
        litryn_authored_node_info info = {0};
        if (read->all)
        {
            TRY(litryn_authored_result_node(authored, story.body, &info));
        }
        const size_t children = read->all ? info.child_count : read->count;
        for (size_t i = 0; i < children; ++i)
        {
            litryn_authored_handle child;
            TRY(litryn_authored_result_child(authored, story.body,
                                             read->all ? i : read->children[i], &child));
            TRY(visit(w, child, 1));
        }
        /* Footnote bodies are entered after their text (the assembly's order): what they hold
         * (figures, items) is read there. */
        for (size_t k = 0; k < w->footnotes->length; ++k)
        {
            const litryn_authored_handle note =
                ((const litryn_authored_handle *)w->footnotes->data)[k];
            litryn_authored_node_info note_info;
            TRY(litryn_authored_result_node(authored, note, &note_info));
            TRY(visit_inputs(w, note, note_info, 1));
        }
        story.calls = w->calls;
        x->calls = x->calls || w->calls;
        TRY(litryn_vector_append(&x->stories, &story, 1));
    }
    return LITRYN_OK;
}

/* The numbering that applies: its own, else its named style's through `base`, else the `for:`
 * style of its kind (an exact level before any level), else a list's built-in one, else unset. */
static litryn_semantic_numbering numbering_of(const litryn_semantic_index *x,
                                              const litryn_semantic_entry *e, unsigned char command)
{
    if (e->numbering.style)
    {
        return e->numbering;
    }
    const litryn_semantic_style *styles = x->styles.data;
    size_t at = SIZE_MAX;
    for (size_t i = 0; named(e->style) && i < x->styles.length && at == SIZE_MAX; ++i)
    {
        at = same_name(styles[i].id, e->style) ? i : SIZE_MAX;
    }
    for (size_t steps = 0; at < x->styles.length && steps <= x->styles.length; ++steps)
    {
        if (styles[at].numbering.style)
        {
            return styles[at].numbering;
        }
        at = styles[at].base;
    }
    for (int exact = 1; exact >= 0; --exact)
    {
        for (size_t i = 0; i < x->styles.length; ++i)
        {
            const litryn_semantic_style *t = styles + i;
            /* A figure's kind selects as a heading's level does. */
            const bool selected =
                command == 2 ? (exact ? named(t->kind) && same_name(t->kind, e->figure_kind)
                                      : !named(t->kind))
                             : (exact ? t->level == e->level : !t->level);
            if (t->command == command && t->numbering.style && (command != 3 || t->numbered) &&
                selected)
            {
                return t->numbering;
            }
        }
    }
    return command == 3 ? list_numbering(e->level) : (litryn_semantic_numbering){0};
}

litryn_semantic_numbering litryn_semantic_item_numbering(const litryn_semantic_index *x,
                                                         litryn_semantic_numbering own,
                                                         unsigned level)
{
    const litryn_semantic_entry e = {
        .kind = LITRYN_SEMANTIC_ITEM, .level = level, .numbered = true, .numbering = own};
    return numbering_of(x, &e, 3);
}

/* The `reset-at:` that applies (LANGUAGE §8), found as numbering_of finds the numbering but
 * from the styles that set a reset: zero when none does. */
static unsigned char reset_of(const litryn_semantic_index *x, const litryn_semantic_entry *e,
                              unsigned char command)
{
    const litryn_semantic_style *styles = x->styles.data;
    for (int exact = 1; exact >= 0; --exact)
    {
        for (size_t i = 0; i < x->styles.length; ++i)
        {
            const litryn_semantic_style *t = styles + i;
            const bool selected =
                command == 2 ? (exact ? named(t->kind) && same_name(t->kind, e->figure_kind)
                                      : !named(t->kind))
                             : (exact ? t->level == e->level : !t->level);
            if (t->command == command && t->numbering.reset && selected)
            {
                return t->numbering.reset;
            }
        }
    }
    return 0;
}

static unsigned reset_level(const litryn_semantic_numbering *n);

/* Where a counter restarts (LANGUAGE §8): at headings of `reset`'s level or lower when it is
 * set, never for `none`, else at the lowest heading level its format reads. */
static unsigned restart_level(unsigned char reset, const litryn_semantic_numbering *n)
{
    return reset == LITRYN_SEMANTIC_RESET_NONE ? 0 : reset ? reset : reset_level(n);
}

/* The counter of a figure's kind, made on its first figure (x->figure_kinds). */
static litryn_result figure_kind(litryn_semantic_index *x, const litryn_semantic_entry *e,
                                 figure_counter **out)
{
    figure_counter *kinds = x->figure_kinds.data;
    for (size_t k = 0; k < x->figure_kinds.length; ++k)
    {
        if (same_name(kinds[k].kind, e->figure_kind))
        {
            *out = kinds + k;
            return LITRYN_OK;
        }
    }
    figure_counter made = {.kind = e->figure_kind ? e->figure_kind : ""};
    const char *name = made.kind[0] ? made.kind : "figure";
    const size_t length = strlen(name);
    char *fallback = NULL;
    TRY(litryn_held_text_make(&x->text, length + 4, &fallback));
    memcpy(fallback, name, length);
    memcpy(fallback + length, " {n}", 4);
    if (fallback[0] >= 'a' && fallback[0] <= 'z')
    {
        fallback[0] = (char)(fallback[0] - 'a' + 'A');
    }
    made.fallback = fallback;
    const litryn_semantic_entry plain = {.kind = LITRYN_SEMANTIC_FIGURE, .figure_kind = made.kind};
    const litryn_semantic_numbering style = numbering_of(x, &plain, 2);
    made.reset = restart_level(reset_of(x, &plain, 2), &style);
    TRY(litryn_vector_append(&x->figure_kinds, &made, 1));
    *out = (figure_counter *)x->figure_kinds.data + x->figure_kinds.length - 1;
    return LITRYN_OK;
}

/* A counter's text appended to out: as many bytes as its style spells the value with. False
 * when the style has no text for it (zero letters). */
static litryn_result counter_append(unsigned style, unsigned value, litryn_vector *out, bool *made)
{
    const size_t capacity = litryn_counter_capacity(style, value);
    if (out->length > SIZE_MAX - capacity)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(out, out->length + capacity));
    char *at = (char *)out->data + out->length;
    *made = litryn_counter_text(style, value, at, capacity);
    out->length += *made ? strlen(at) : 0;
    return LITRYN_OK;
}

/* A label from a format (or `fallback` without one) appended to out: `value` for `{n}`, the
 * heading numbers for `{k}` and the `parent_length` bytes of `parent` for `{p}`. span is where the
 * number stands in what it appended: from its first placeholder to the end of its last. A counter
 * with no text for its value leaves out as it was. */
static litryn_result render(const litryn_semantic_numbering *n, const char *fallback,
                            unsigned value, const counters *c, const char *parent,
                            size_t parent_length, litryn_vector *out, size_t span[2])
{
    const char *format = n->length ? n->format : fallback;
    const size_t length = n->length ? n->length : strlen(fallback);
    const size_t start = out->length;
    bool placed = false;
    span[0] = span[1] = 0;
    for (size_t at = 0; at < length;)
    {
        char what = 0;
        unsigned char style = 0;
        const size_t taken = litryn_counter_placeholder(format, length, at, &what, &style);
        const size_t before = out->length;
        if (!taken || what == '{' || what == '}' || what == 't')
        {
            /* Text, a literal brace, or `{tab}`'s tab, which the label's text sets at its
             * element's next tab stop (LANGUAGE §8). */
            TRY(litryn_vector_append(out, !taken ? format + at : what == 't' ? "\t" : &what, 1));
            at += taken ? taken : 1;
            continue;
        }
        at += taken;
        const unsigned level = what >= '1' && what <= '6' ? (unsigned)(what - '1') : 6;
        bool made = true;
        if (what == 'p')
        {
            TRY(parent_length ? litryn_vector_append(out, parent, parent_length) : LITRYN_OK);
        }
        else
        {
            TRY(counter_append(what == 'n' ? (n->length ? style : n->style) : c->styles[level],
                               what == 'n' ? value : c->headings[level], out, &made));
        }
        if (!made)
        {
            out->length = start;
            span[0] = span[1] = 0;
            return LITRYN_OK;
        }
        span[0] = placed ? span[0] : before - start;
        span[1] = out->length - start;
        placed = true;
    }
    return LITRYN_OK;
}

/* A heading's default label appended to out: the numbers of its level and those above it, joined
 * by dots, from the first level with a number ("{1}.{2}.{n}"). Nothing when a number has no
 * text. */
static litryn_result heading_label(const counters *c, unsigned level, litryn_vector *out)
{
    const size_t start = out->length;
    bool started = false;
    for (unsigned i = 0; i < level; ++i)
    {
        if (!started && !c->headings[i])
        {
            continue;
        }
        bool made = true;
        TRY(started ? litryn_vector_append(out, ".", 1) : LITRYN_OK);
        TRY(counter_append(c->styles[i], c->headings[i], out, &made));
        if (!made)
        {
            out->length = start;
            return LITRYN_OK;
        }
        started = true;
    }
    return LITRYN_OK;
}

/* Hold what label holds from `from` as an entry's label, NUL-ended in the index's text. */
static litryn_result label_hold(litryn_semantic_index *x, const litryn_vector *label, size_t from,
                                const char **out)
{
    return litryn_semantic_index_hold(x, (const char *)label->data + from, label->length - from,
                                      out);
}

/* The lowest heading level a format reads, `{k}`, which restarts its counter; zero for none. */
static unsigned reset_level(const litryn_semantic_numbering *n)
{
    unsigned level = 0;
    for (size_t at = 0; at + 2 < n->length; ++at)
    {
        if (n->format[at] == '{' && n->format[at + 1] >= '1' && n->format[at + 1] <= '6' &&
            n->format[at + 2] == '}')
        {
            const unsigned k = (unsigned)(n->format[at + 1] - '0');
            level = !level || k < level ? k : level;
        }
    }
    return level;
}

static litryn_result finish(litryn_semantic_index *x, bool defer_missing,
                            litryn_semantic_elements elements, litryn_vector *label)
{
    counters c = {.styles = {LITRYN_COUNTER_ARABIC, LITRYN_COUNTER_ARABIC, LITRYN_COUNTER_ARABIC,
                             LITRYN_COUNTER_ARABIC, LITRYN_COUNTER_ARABIC, LITRYN_COUNTER_ARABIC}};
    unsigned tables = 0, equations = 0;
    bool numbered_figure = false;
    /* The last numbered figure's or table's label, which its caption takes. */
    const char *figure_label = "";
    size_t figure_span[2] = {0, 0}, item_span[2] = {0, 0};
    /* Each figure kind counts apart and restarts at its `reset-at:`, else at the headings its
     * `for:` style's format reads (LANGUAGE §8); so do tables and equations. */
    x->figure_kinds.length = 0;
    const litryn_semantic_entry plain_table = {.kind = LITRYN_SEMANTIC_TABLE};
    const litryn_semantic_numbering table_style = numbering_of(x, &plain_table, 4);
    const unsigned table_reset = restart_level(reset_of(x, &plain_table, 4), &table_style);
    const litryn_semantic_entry plain_equation = {.kind = LITRYN_SEMANTIC_EQUATION};
    const litryn_semantic_numbering equation_style = numbering_of(x, &plain_equation, 7);
    const unsigned equation_reset = restart_level(reset_of(x, &plain_equation, 7), &equation_style);
    /* Footnotes and endnotes count apart, each restarting where its `for:` format reads `{k}`. */
    unsigned notes[2] = {0, 0}, note_reset[2];
    for (unsigned k = 0; k < 2; ++k)
    {
        const litryn_semantic_entry plain_note = {.kind = LITRYN_SEMANTIC_NOTE, .level = k + 1};
        const litryn_semantic_numbering style =
            numbering_of(x, &plain_note, (unsigned char)(5 + k));
        note_reset[k] = restart_level(reset_of(x, &plain_note, (unsigned char)(5 + k)), &style);
    }
    /* A heading level's counter restarts at any heading of a lower level, or at its `reset-at:`
     * (`none`: never). */
    unsigned char heading_reset[6];
    for (unsigned k = 0; k < 6; ++k)
    {
        const litryn_semantic_entry plain_heading = {.kind = LITRYN_SEMANTIC_HEADING,
                                                     .level = k + 1};
        heading_reset[k] = reset_of(x, &plain_heading, 1);
    }
    litryn_semantic_entry *entries = x->entries.data;
    x->pictureless = false;
    x->by_node.length = x->by_label.length = x->by_occurrence.length = 0;
    /* An endnote is set where an \\endnotes after it in its own text stands (a text's entries are
     * one stretch, in its order): the first one none collects is an issue. */
    litryn_authored_origin uncollected = {0};
    for (size_t i = 0; i <= x->entries.length; ++i)
    {
        if (uncollected.length &&
            (i == x->entries.length || entries[i].story != entries[i - 1].story))
        {
            TRY(issue(x, LITRYN_SEMANTIC_ENDNOTE_UNCOLLECTED, uncollected, NULL));
            uncollected = (litryn_authored_origin){0};
        }
        if (i == x->entries.length)
        {
            break;
        }
        const litryn_semantic_entry *e = &entries[i];
        if (e->kind == LITRYN_SEMANTIC_NOTE && e->level == 2 && !uncollected.length)
        {
            uncollected = e->origin;
        }
        else if (e->kind == LITRYN_SEMANTIC_ENDNOTES)
        {
            uncollected = (litryn_authored_origin){0};
        }
    }
    for (size_t i = 0; i < x->entries.length; ++i)
    {
        litryn_semantic_entry *e = &entries[i];
        if (e->kind != LITRYN_SEMANTIC_ITEM || !e->number)
        {
            e->number = "";
            e->number_start = e->number_end = 0;
        }
        label->length = 0;
        if (e->kind == LITRYN_SEMANTIC_HEADING)
        {
            /* Headings are unnumbered unless a numbering says otherwise. */
            const litryn_semantic_numbering n = numbering_of(x, e, 1);
            e->numbered = n.style && n.style != LITRYN_COUNTER_NONE;
            if (e->numbered && e->reading && e->level >= 1 && e->level <= 6)
            {
                const unsigned level = e->level;
                c.headings[level - 1] = e->start ? e->start : next_count(c.headings[level - 1]);
                c.styles[level - 1] = n.style;
                for (unsigned k = level; k < 6; ++k)
                {
                    const unsigned char r = heading_reset[k];
                    if (r != LITRYN_SEMANTIC_RESET_NONE && (!r || level <= r))
                    {
                        c.headings[k] = 0;
                    }
                }
                figure_counter *kinds = x->figure_kinds.data;
                for (size_t k = 0; k < x->figure_kinds.length; ++k)
                {
                    kinds[k].count = kinds[k].reset && level <= kinds[k].reset ? 0 : kinds[k].count;
                }
                tables = table_reset && level <= table_reset ? 0 : tables;
                equations = equation_reset && level <= equation_reset ? 0 : equations;
                for (unsigned k = 0; k < 2; ++k)
                {
                    notes[k] = note_reset[k] && level <= note_reset[k] ? 0 : notes[k];
                }
                size_t span[2] = {0, 0};
                TRY(n.length ? render(&n, "", c.headings[level - 1], &c, NULL, 0, label, span)
                             : heading_label(&c, level, label));
                TRY(label_hold(x, label, 0, &e->number));
                /* The default label is numbers and dots only: all of it is the number. */
                e->number_start = n.length ? span[0] : 0;
                e->number_end = n.length ? span[1] : label->length;
            }
        }
        else if (e->kind == LITRYN_SEMANTIC_FIGURE)
        {
            x->pictureless |= e->pictureless;
            /* Figures are numbered unless `numbering: none`: "Figure {n}". */
            litryn_semantic_numbering n = numbering_of(x, e, 2);
            n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
            e->numbered = n.style != LITRYN_COUNTER_NONE;
            numbered_figure = e->numbered && e->reading;
            if (numbered_figure)
            {
                figure_counter *counter;
                TRY(figure_kind(x, e, &counter));
                counter->count = e->start ? e->start : next_count(counter->count);
                TRY(render(&n, counter->fallback, counter->count, &c, NULL, 0, label, figure_span));
                TRY(label_hold(x, label, 0, &figure_label));
                e->number = figure_label;
                e->number_start = figure_span[0];
                e->number_end = figure_span[1];
            }
        }
        else if (e->kind == LITRYN_SEMANTIC_EQUATION)
        {
            /* Equations are numbered only when asked (LANGUAGE §8): "({n})". */
            litryn_semantic_numbering n = numbering_of(x, e, 7);
            n.style = n.style ? n.style : LITRYN_COUNTER_NONE;
            e->numbered = n.style != LITRYN_COUNTER_NONE;
            if (e->numbered && e->reading)
            {
                equations = e->start ? e->start : next_count(equations);
                size_t span[2] = {0, 0};
                TRY(render(&n, "({n})", equations, &c, NULL, 0, label, span));
                TRY(label_hold(x, label, 0, &e->number));
                e->number_start = span[0];
                e->number_end = span[1];
            }
        }
        else if (e->kind == LITRYN_SEMANTIC_TABLE)
        {
            /* Tables are numbered by themselves unless `numbering: none`: "Table {n}"; their
             * caption takes the label as a figure's does (LANGUAGE §8). */
            litryn_semantic_numbering n = numbering_of(x, e, 4);
            n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
            e->numbered = n.style != LITRYN_COUNTER_NONE;
            numbered_figure = e->numbered && e->reading;
            if (numbered_figure)
            {
                tables = e->start ? e->start : next_count(tables);
                TRY(render(&n, "Table {n}", tables, &c, NULL, 0, label, figure_span));
                TRY(label_hold(x, label, 0, &figure_label));
                e->number = figure_label;
                e->number_start = figure_span[0];
                e->number_end = figure_span[1];
            }
        }
        else if (e->kind == LITRYN_SEMANTIC_NOTE && (e->level == 1 || e->level == 2))
        {
            /* Notes are numbered unless `numbering: none`: "{n}" (LANGUAGE §8). A footnote is
             * always: one with `numbering: none` is a problem, numbered as by default. */
            const unsigned k = e->level - 1;
            litryn_semantic_numbering n = numbering_of(x, e, (unsigned char)(5 + k));
            if (!k && n.style == LITRYN_COUNTER_NONE)
            {
                if (!defer_missing && e->reading)
                {
                    TRY(issue(x, LITRYN_SEMANTIC_UNNUMBERED_FOOTNOTE, e->origin, NULL));
                }
                n = (litryn_semantic_numbering){0};
            }
            n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
            e->numbered = n.style != LITRYN_COUNTER_NONE;
            if (e->numbered && e->reading)
            {
                notes[k] = e->start ? e->start : next_count(notes[k]);
                size_t span[2] = {0, 0};
                TRY(render(&n, "{n}", notes[k], &c, NULL, 0, label, span));
                TRY(label_hold(x, label, 0, &e->number));
                e->number_start = e->number[0] ? span[0] : 0;
                e->number_end = e->number[0] ? span[1] : 0;
            }
        }
        else if (e->kind == LITRYN_SEMANTIC_CAPTION && numbered_figure)
        {
            /* "Figure 3", which its separator follows (LANGUAGE §8). */
            e->number = figure_label;
        }
        else if (e->kind == LITRYN_SEMANTIC_ITEM && e->numbered)
        {
            /* A numbered item: its list's numbering, its level's by default; `{p}` its parent's. */
            litryn_semantic_numbering n = numbering_of(x, e, 3);
            n.style = n.style ? n.style : LITRYN_COUNTER_ARABIC;
            const char *parent = e->parent < i ? entries[e->parent].number : "";
            item_span[0] = item_span[1] = 0;
            if (n.style != LITRYN_COUNTER_NONE)
            {
                TRY(render(&n, n.length ? "" : "{n}.", e->value, &c, parent, strlen(parent), label,
                           item_span));
            }
            TRY(label_hold(x, label, 0, &e->number));
            e->number_start = e->number[0] ? item_span[0] : 0;
            e->number_end = e->number[0] ? item_span[1] : 0;
        }
        TRY(litryn_vector_append(e->generated ? &x->by_occurrence : &x->by_node, &i, 1));
        if (named(e->label))
        {
            TRY(litryn_vector_append(&x->by_label, &i, 1));
        }
    }
    size_t *by_node = x->by_node.data;
    size_t *by_label = x->by_label.data;
    sort_indices(entries, by_node, x->by_node.length, ORDER_NODE);
    sort_indices(entries, x->by_occurrence.data, x->by_occurrence.length, ORDER_OCCURRENCE);
    sort_indices(entries, by_label, x->by_label.length, ORDER_LABEL);
    for (size_t i = 0; i < x->by_label.length; ++i)
    {
        const litryn_semantic_entry *e = &entries[by_label[i]];
        if ((i && !strcmp(entries[by_label[i - 1]].label, e->label)) ||
            (elements.declared && elements.declared(elements.context, e->label)))
        {
            TRY(issue(x, LITRYN_SEMANTIC_DUPLICATE_LABEL, e->origin, e->label));
        }
    }
    const litryn_semantic_reference *refs = x->references.data;
    for (size_t i = 0; !defer_missing && i < x->references.length; ++i)
    {
        const litryn_semantic_entry *target =
            refs[i].url ? NULL : litryn_semantic_find_label(x, refs[i].label);
        /* A `\\ref` or `\\link` may name a page, frame, story or paginate too: a reference reads
         * its page, and a link leads there (LANGUAGE §12). */
        if (!refs[i].url && !target && elements.declared &&
            elements.declared(elements.context, refs[i].label))
        {
            continue;
        }
        if (!refs[i].url && !target)
        {
            TRY(issue(x, LITRYN_SEMANTIC_MISSING_TARGET, refs[i].origin, refs[i].label));
        }
        else if (target && target->non_printing)
        {
            /* Not output, so nothing to lead to or number from (LANGUAGE §12). */
            TRY(issue(x, LITRYN_SEMANTIC_NON_PRINTING_TARGET, refs[i].origin, refs[i].label));
        }
        else if (target && refs[i].numbered && !target->number[0])
        {
            /* It asks for a number its target does not have (LANGUAGE §8 "\ref"): never its title
             * in a number's place, never nothing. */
            TRY(issue(x, LITRYN_SEMANTIC_UNNUMBERED_TARGET, refs[i].origin, refs[i].label));
        }
        else if (target && refs[i].titled && !target->title[0])
        {
            /* It asks for a title its target does not have: an equation, a figure or table with
             * no caption (LANGUAGE §8 "\ref"). */
            TRY(issue(x, LITRYN_SEMANTIC_UNTITLED_TARGET, refs[i].origin, refs[i].label));
        }
    }
    return LITRYN_OK;
}

const litryn_semantic_entry *litryn_semantic_find_generated(const litryn_semantic_index *x,
                                                            size_t story, size_t occurrence)
{
    const litryn_semantic_entry *entries = x->entries.data;
    const size_t *order = x->by_occurrence.data;
    size_t low = 0;
    size_t high = x->by_occurrence.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const litryn_semantic_entry *e = &entries[order[mid]];
        if (e->story == story && e->occurrence == occurrence)
        {
            return e;
        }
        if (e->story < story || (e->story == story && e->occurrence < occurrence))
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return NULL;
}

static litryn_result put_bytes(litryn_vector *out, const void *bytes, size_t length)
{
    return litryn_vector_append(out, bytes, length);
}

static litryn_result put_word(litryn_vector *out, litryn_u64 word)
{
    return put_bytes(out, &word, sizeof(word));
}

static litryn_result put_text(litryn_vector *out, const char *text)
{
    text = text ? text : "";
    return put_bytes(out, text, strlen(text) + 1);
}

/* What a reader reads of entry `i`: all but where it is written, its place among the entries
 * included. */
static litryn_result entry_reading(const litryn_semantic_index *x, size_t i, litryn_vector *out)
{
    const litryn_semantic_entry *e = (const litryn_semantic_entry *)x->entries.data + i;
    const litryn_u64 words[] = {i,
                                e->kind,
                                e->story,
                                e->level,
                                (litryn_u64)e->numbered | (litryn_u64)e->reading << 1 |
                                    (litryn_u64)e->listed << 2 | (litryn_u64)e->non_printing << 3 |
                                    (litryn_u64)e->pictureless << 4,
                                e->number_start,
                                e->number_end,
                                e->start,
                                e->value,
                                e->parent,
                                e->numbering.style,
                                e->numbering.reset,
                                e->numbering.length};
    for (size_t k = 0; k < sizeof(words) / sizeof(words[0]); ++k)
    {
        TRY(put_word(out, words[k]));
    }
    TRY(put_bytes(out, e->numbering.format ? e->numbering.format : "", e->numbering.length));
    TRY(put_text(out, e->label));
    TRY(put_text(out, e->number));
    TRY(put_text(out, e->style));
    TRY(put_text(out, e->title));
    return put_text(out, e->figure_kind);
}

/* Of each kind's entries in order, what a listing reads: which nodes, their levels, flags and
 * whether they have a number and a title, and a figure's kind. */
static litryn_result listing_reading(const litryn_semantic_index *x, unsigned kind,
                                     litryn_vector *out)
{
    const litryn_semantic_entry *e = x->entries.data;
    for (size_t i = 0; i < x->entries.length; ++i)
    {
        if (e[i].kind != kind)
        {
            continue;
        }
        TRY(put_word(out, e[i].node.index));
        TRY(put_word(out, (litryn_u64)e[i].level << 8 | (litryn_u64)e[i].reading |
                              (litryn_u64)e[i].listed << 1 | (litryn_u64)e[i].numbered << 2 |
                              (litryn_u64)(e[i].number[0] != 0) << 3 |
                              (litryn_u64)(e[i].title[0] != 0) << 4));
        TRY(put_text(out, e[i].figure_kind));
    }
    return LITRYN_OK;
}

static bool any_generated(const litryn_semantic_index *x)
{
    const litryn_semantic_entry *e = x->entries.data;
    for (size_t i = 0; i < x->entries.length; ++i)
    {
        if (e[i].generated)
        {
            return true;
        }
    }
    return false;
}

/* A reading: a word counting its records, then each entry's by node, its node, its length and
 * its bytes, then each kind's listing, its length and its bytes. */
litryn_result litryn_semantic_index_reading(const litryn_semantic_index *x, litryn_vector *out)
{
    if (x->calls || any_generated(x))
    {
        return LITRYN_OK;
    }
    const litryn_semantic_entry *e = x->entries.data;
    const size_t *by_node = x->by_node.data;
    TRY(put_word(out, x->by_node.length));
    for (size_t k = 0; k < x->by_node.length; ++k)
    {
        TRY(put_word(out, e[by_node[k]].node.index));
        const size_t at = out->length;
        TRY(put_word(out, 0));
        TRY(entry_reading(x, by_node[k], out));
        const litryn_u64 length = out->length - at - sizeof(litryn_u64);
        memcpy((unsigned char *)out->data + at, &length, sizeof(length));
    }
    for (unsigned kind = 0; kind <= LITRYN_SEMANTIC_EQUATION; ++kind)
    {
        const size_t at = out->length;
        TRY(put_word(out, 0));
        TRY(listing_reading(x, kind, out));
        const litryn_u64 length = out->length - at - sizeof(litryn_u64);
        memcpy((unsigned char *)out->data + at, &length, sizeof(length));
    }
    return LITRYN_OK;
}

/* A reading's next word and the record it opens, moving `at` past them; false past its end. */
static bool reading_take(const unsigned char *bytes, size_t length, size_t *at, litryn_u64 *word)
{
    if (length - *at < sizeof(*word))
    {
        return false;
    }
    memcpy(word, bytes + *at, sizeof(*word));
    *at += sizeof(*word);
    return true;
}

typedef struct reading_record
{
    litryn_u64 node;
    const unsigned char *bytes;
    size_t length;
} reading_record;

static bool reading_record_take(const unsigned char *bytes, size_t length, size_t *at,
                                reading_record *out)
{
    litryn_u64 size = 0;
    if (!reading_take(bytes, length, at, &out->node) || !reading_take(bytes, length, at, &size) ||
        size > length - *at)
    {
        return false;
    }
    out->bytes = bytes + *at;
    out->length = (size_t)size;
    *at += (size_t)size;
    return true;
}

litryn_result litryn_semantic_changes_init(litryn_semantic_changes *x, litryn_allocator allocator)
{
    *x = (litryn_semantic_changes){0};
    return litryn_vector_init(&x->changed, allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
}

void litryn_semantic_changes_destroy(litryn_semantic_changes *x)
{
    if (x)
    {
        litryn_vector_destroy(&x->changed);
        *x = (litryn_semantic_changes){0};
    }
}

litryn_result litryn_semantic_changes_state(litryn_semantic_changes *x,
                                            const litryn_semantic_index *index,
                                            const unsigned char *last, size_t length,
                                            litryn_u64 since)
{
    x->stated = false;
    x->listings = 0;
    litryn_vector_clear(&x->changed);
    litryn_vector now;
    TRY(litryn_vector_init(&now, x->changed.allocator, 1, 1));
    litryn_result r = litryn_semantic_index_reading(index, &now);
    const unsigned char *a = now.data;
    size_t i = 0;
    size_t j = 0;
    litryn_u64 m = 0;
    litryn_u64 n = 0;
    bool readable = r == LITRYN_OK && now.length && length && reading_take(a, now.length, &i, &m) &&
                    reading_take(last, length, &j, &n);
    /* Both by node: each node either has, with what is read of it. */
    reading_record p = {0};
    reading_record q = {0};
    bool have_p = readable && m && reading_record_take(a, now.length, &i, &p);
    bool have_q = readable && n && reading_record_take(last, length, &j, &q);
    while (r == LITRYN_OK && readable && (have_p || have_q))
    {
        const bool both = have_p && have_q && p.node == q.node;
        const bool here = !both && have_p && (!have_q || p.node < q.node);
        const litryn_u32 node = (litryn_u32)(both || here ? p.node : q.node);
        if (!both || p.length != q.length || memcmp(p.bytes, q.bytes, p.length))
        {
            r = litryn_vector_append(&x->changed, &node, 1);
        }
        if (both || here)
        {
            have_p = --m && reading_record_take(a, now.length, &i, &p);
            readable = readable && (have_p || !m);
        }
        if (both || !here)
        {
            have_q = --n && reading_record_take(last, length, &j, &q);
            readable = readable && (have_q || !n);
        }
    }
    for (unsigned kind = 0; r == LITRYN_OK && readable && kind <= LITRYN_SEMANTIC_EQUATION; ++kind)
    {
        litryn_u64 sp = 0;
        litryn_u64 sq = 0;
        readable = reading_take(a, now.length, &i, &sp) && sp <= now.length - i &&
                   reading_take(last, length, &j, &sq) && sq <= length - j;
        if (readable && (sp != sq || memcmp(a + i, last + j, (size_t)sp)))
        {
            x->listings |= 1u << kind;
        }
        i += readable ? (size_t)sp : 0;
        j += readable ? (size_t)sq : 0;
    }
    readable = readable && i == now.length && j == length;
    litryn_vector_destroy(&now);
    TRY(r);
    if (!readable)
    {
        x->listings = 0;
        litryn_vector_clear(&x->changed);
        return LITRYN_OK;
    }
    x->stated = true;
    x->since = since;
    return LITRYN_OK;
}

const litryn_semantic_entry *litryn_semantic_find_node(const litryn_semantic_index *x,
                                                       litryn_authored_handle node)
{
    const litryn_semantic_entry *entries = x->entries.data;
    const size_t *order = x->by_node.data;
    size_t low = 0;
    size_t high = x->by_node.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const litryn_u32 at = entries[order[mid]].node.index;
        if (at == node.index)
        {
            return &entries[order[mid]];
        }
        if (at < node.index)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return NULL;
}

const litryn_semantic_entry *litryn_semantic_find_label(const litryn_semantic_index *x,
                                                        const char *label)
{
    const litryn_semantic_entry *entries = x->entries.data;
    const size_t *order = x->by_label.data;
    size_t low = 0;
    size_t high = x->by_label.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const int compare = strcmp(entries[order[mid]].label, label);
        if (compare < 0)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low < x->by_label.length && !strcmp(entries[order[low]].label, label)
               ? &entries[order[low]]
               : NULL;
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

litryn_result litryn_semantic_option_value(const litryn_source *source, litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           litryn_authored_handle node, const char *key,
                                           litryn_authored_handle *out)
{
    const walker w = {.source = source, .source_id = id, .authored = authored};
    return option(&w, node, key, out);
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
    litryn_authored_origin head = figure->origin;
    if (!own)
    {
        TRY(litryn_semantic_figure_visual(authored, figure->node, &owner));
        if (!litryn_authored_handle_is_valid(owner))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const walker w = {.source = source, .source_id = id, .authored = authored};
        TRY(whole(&w, owner, &head));
    }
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

litryn_result litryn_semantic_index_finish(litryn_semantic_index *x, bool defer_missing,
                                           litryn_semantic_elements elements)
{
    /* Each label is made here, then held in the index's text. */
    litryn_vector label;
    TRY(litryn_vector_init(&label, x->allocator, 1, 1));
    const litryn_result r = finish(x, defer_missing, elements, &label);
    litryn_vector_destroy(&label);
    return r;
}
