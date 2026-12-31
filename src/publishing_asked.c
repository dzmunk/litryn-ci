/* What a document asks its host for, read from its nodes (PUBLISHING "What the host is asked for"):
 * the families and the languages it names, and whether it sets maths, holds Lua or has code. */
#include "authored_value.h"
#include "litryn/vector.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include <string.h>

/* The options that name what the host has: a font, and a language, for its hyphenation. */
static const litryn_presentation_property asking[] = {
    LITRYN_PRESENTATION_FAMILY, LITRYN_PRESENTATION_MATH_FONT, LITRYN_PRESENTATION_LANGUAGE};

/* Which of those `binding` is, else LITRYN_PRESENTATION_PROPERTY_COUNT. It is asked of every
 * option in a text, so a name is read only where it is as long as one of theirs, and not kept. */
static litryn_result asking_option(collector *c, litryn_authored_handle binding,
                                   litryn_presentation_property *out)
{
    litryn_authored_name name;
    size_t segments;
    *out = LITRYN_PRESENTATION_PROPERTY_COUNT;
    TRY(litryn_authored_result_name(c->authored, binding, &name));
    TRY(litryn_authored_result_name_segment_count(c->authored, name, &segments));
    litryn_authored_origin at = {0};
    TRY(segments == 1 ? litryn_authored_result_name_segment(c->authored, name, 0, &at) : LITRYN_OK);
    for (size_t k = 0; k < sizeof(asking) / sizeof(*asking); ++k)
    {
        const char *spelled = litryn_property_name(LITRYN_PROPERTY_TEXT, asking[k]);
        char bytes[sizeof("font-family") - 1]; /* The longest of them. */
        if (strlen(spelled) != at.length || at.length > sizeof(bytes))
        {
            continue;
        }
        TRY(litryn_authored_result_copy_origin(c->authored, &at, c->model->id, c->model->source,
                                               bytes));
        if (!memcmp(spelled, bytes, at.length))
        {
            *out = asking[k];
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_asks(collector *c, litryn_authored_handle binding, bool *out)
{
    litryn_presentation_property option;
    TRY(asking_option(c, binding, &option));
    *out = option != LITRYN_PRESENTATION_PROPERTY_COUNT;
    return LITRYN_OK;
}

/* Whether the bytes of a Lua body have `verb`. */
static litryn_result writes_verb(collector *c, litryn_authored_origin body, bool *out)
{
    static const char word[] = "verb";
    const size_t length = sizeof(word) - 1;
    char *bytes = NULL;
    *out = false;
    if (body.length < length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(c->model->allocator, body.length, 1, (void **)&bytes));
    const litryn_result r = litryn_authored_result_copy_origin(c->authored, &body, c->model->id,
                                                               c->model->source, bytes);
    for (size_t i = 0; r == LITRYN_OK && !*out && i <= body.length - length; ++i)
    {
        *out = !memcmp(bytes + i, word, length);
    }
    litryn_deallocate(c->model->allocator, bytes, body.length, 1);
    return r;
}

litryn_result litryn_publish_node_holds(collector *c, litryn_authored_handle h,
                                        const litryn_authored_node_info *n,
                                        litryn_authored_core_form form, unsigned *out)
{
    const bool call = n->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    const bool code = form == LITRYN_AUTHORED_CORE_CODE || form == LITRYN_AUTHORED_CORE_LISTING;
    *out = (n->kind == LITRYN_AUTHORED_MATH || form == LITRYN_AUTHORED_CORE_EQUATION
                ? LITRYN_PUBLISHING_HOLDS_MATHS
                : 0) |
           (n->kind == LITRYN_AUTHORED_LUA ? LITRYN_PUBLISHING_HOLDS_LUA : 0) |
           (code && n->entry_count ? LITRYN_PUBLISHING_HOLDS_CODE : 0);
    /* A `\\command`'s Lua is a body of its call, which has no native form. */
    const bool body = n->kind == LITRYN_AUTHORED_LUA || (call && form == LITRYN_AUTHORED_CORE_NONE);
    for (size_t i = 0; body && i < n->origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(c->authored, h, i, &at));
        if (at.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY)
        {
            bool verb;
            TRY(writes_verb(c, at, &verb));
            *out |= LITRYN_PUBLISHING_HOLDS_LUA | (verb ? LITRYN_PUBLISHING_HOLDS_CODE : 0);
        }
    }
    return LITRYN_OK;
}

/* The family `word` spells, appended to `value` after those before it: *length of its bytes, none
 * where it is no string, or one no option takes. */
static litryn_result family(collector *c, litryn_authored_handle word, litryn_vector *value,
                            size_t *length)
{
    const unsigned char separator = LITRYN_FONT_FAMILY_SEPARATOR;
    const size_t had = value->length;
    litryn_authored_node_info n;
    bool valid = false;
    *length = 0;
    TRY(node(c, word, &n));
    if (n.kind != LITRYN_AUTHORED_STRING_LITERAL || n.flags)
    {
        return LITRYN_OK;
    }
    TRY(had ? litryn_vector_append(value, &separator, 1) : LITRYN_OK);
    const size_t at = value->length;
    size_t copied = 0;
    TRY(litryn_authored_decode_string(c->model->source, c->model->id, c->authored, word, &c->budget,
                                      value, &copied, &valid));
    const unsigned char *const bytes = value->data;
    *length = value->length - at;
    if (!valid || !*length || memchr(bytes + at, 0, *length) ||
        memchr(bytes + at, separator, *length))
    {
        *length = 0;
        value->length = had;
    }
    return LITRYN_OK;
}

/* The row of `values` that is `value`'s bytes, made where there is none; SIZE_MAX for none. */
static litryn_result value_row(collector *c, const litryn_vector *value, litryn_vector *values,
                               size_t *row)
{
    const char *held = "";
    *row = SIZE_MAX;
    if (!value->length)
    {
        return LITRYN_OK;
    }
    TRY(held_name(c->model, value->data, value->length, &held));
    *row = litryn_publish_cfind(c, values, held);
    if (*row == SIZE_MAX)
    {
        *row = values->length;
        TRY(litryn_vector_append(values, &held, 1));
    }
    return LITRYN_OK;
}

/* The language `written` names, among the graph's: the tag a string or a word spells, none where
 * that is no tag. */
static litryn_result language_value(collector *c, litryn_authored_handle written,
                                    litryn_vector *value)
{
    litryn_authored_node_info n;
    bool valid = false;
    size_t row;
    TRY(node(c, written, &n));
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL && !n.flags)
    {
        size_t copied = 0;
        TRY(litryn_authored_decode_string(c->model->source, c->model->id, c->authored, written,
                                          &c->budget, value, &copied, &valid));
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL && !n.flags)
    {
        litryn_authored_name name;
        size_t segments;
        const char *word = "";
        TRY(litryn_authored_result_name(c->authored, written, &name));
        TRY(litryn_authored_result_name_segment_count(c->authored, name, &segments));
        valid = segments == 1;
        TRY(valid ? litryn_publish_held_segments(c, name, 1, &word) : LITRYN_OK);
        TRY(litryn_vector_append(value, word, strlen(word)));
    }
    return valid && litryn_presentation_language(value->data, value->length)
               ? value_row(c, value, &c->model->languages, &row)
               : LITRYN_OK;
}

/* The families `written` names, a string or a list of them, into `value` and, of a `font-family`,
 * among the graph's; and the value among those of its option. */
static litryn_result font_value(collector *c, litryn_authored_handle written, bool maths,
                                litryn_vector *value)
{
    litryn_publishing *m = c->model;
    litryn_vector *values = maths ? &m->math_fonts : &m->families;
    const size_t first = m->family_names.length;
    litryn_authored_node_info n;
    TRY(node(c, written, &n));
    const bool list = n.kind == LITRYN_AUTHORED_SEQUENCE;
    for (size_t i = 0; i < (list ? n.entry_count : 1); ++i)
    {
        litryn_publishing_family_name name = {.node = written};
        if (list)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(c->authored, written, i, &entry));
            name.node = entry.target;
        }
        TRY(litryn_authored_handle_is_valid(name.node) ? family(c, name.node, value, &name.length)
                                                       : LITRYN_OK);
        name.at = value->length - name.length;
        TRY(name.length && !maths ? litryn_vector_append(&m->family_names, &name, 1) : LITRYN_OK);
    }
    size_t at;
    TRY(value_row(c, value, values, &at));
    litryn_publishing_family_name *names = m->family_names.data;
    for (size_t i = first; i < m->family_names.length; ++i)
    {
        names[i].value = at;
    }
    return LITRYN_OK;
}

/* What those options name, in the order they are written. `value` is scratch. */
static litryn_result asked_values(collector *c, litryn_vector *value)
{
    const litryn_authored_handle *sites = c->asking_sites.data;
    for (size_t i = 0; i < c->asking_sites.length; ++i)
    {
        litryn_authored_node_info n;
        litryn_presentation_property option;
        litryn_authored_entry written;
        TRY(node(c, sites[i], &n));
        if (n.entry_count != 1)
        {
            continue;
        }
        TRY(asking_option(c, sites[i], &option));
        if (option == LITRYN_PRESENTATION_PROPERTY_COUNT)
        {
            continue; /* Another option, read for what is wrong with it. */
        }
        TRY(litryn_authored_result_entry(c->authored, sites[i], 0, &written));
        value->length = 0;
        TRY(option == LITRYN_PRESENTATION_LANGUAGE
                ? language_value(c, written.target, value)
                : font_value(c, written.target, option == LITRYN_PRESENTATION_MATH_FONT, value));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_asked(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_vector value;
    TRY(litryn_vector_init(&value, m->allocator, 1, 1));
    const litryn_result r = asked_values(c, &value);
    litryn_vector_destroy(&value);
    m->holds_outside = c->builds->holds_outside;
    m->holds = litryn_publish_holds(m);
    return r;
}
