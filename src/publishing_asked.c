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

litryn_result litryn_publish_property_named(collector *c, litryn_authored_handle binding,
                                            char name[LITRYN_PROPERTY_NAME_ROOM])
{
    litryn_authored_name written;
    size_t segments;
    litryn_authored_origin at = {0};
    name[0] = 0;
    TRY(litryn_authored_result_name(c->authored, binding, &written));
    TRY(litryn_authored_result_name_segment_count(c->authored, written, &segments));
    TRY(segments == 1 ? litryn_authored_result_name_segment(c->authored, written, 0, &at)
                      : LITRYN_OK);
    if (at.length && at.length < LITRYN_PROPERTY_NAME_ROOM)
    {
        TRY(litryn_authored_result_copy_origin(c->authored, &at, c->model->id, c->model->source,
                                               name));
        name[at.length] = 0;
    }
    return LITRYN_OK;
}

/* Which of those `binding` is, else LITRYN_PRESENTATION_PROPERTY_COUNT. */
static litryn_result asking_option(collector *c, litryn_authored_handle binding,
                                   litryn_presentation_property *out)
{
    char name[LITRYN_PROPERTY_NAME_ROOM];
    *out = LITRYN_PRESENTATION_PROPERTY_COUNT;
    TRY(litryn_publish_property_named(c, binding, name));
    for (size_t k = 0; name[0] && k < sizeof(asking) / sizeof(*asking); ++k)
    {
        *out =
            strcmp(name, litryn_property_name(LITRYN_PROPERTY_TEXT, asking[k])) ? *out : asking[k];
    }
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

/* The family `word` spells, appended to the value that begins at `begin` in the list's bytes, after
 * those before it, and where it is written to the list's names, unless it is no string, or one no
 * option takes. */
static litryn_result family(collector *c, litryn_authored_handle word, size_t begin, bool listed,
                            asked_list *to)
{
    const unsigned char separator = LITRYN_FONT_FAMILY_SEPARATOR;
    const size_t had = to->bytes.length;
    litryn_authored_node_info n;
    bool valid = false;
    TRY(node(c, word, &n));
    if (n.kind != LITRYN_AUTHORED_STRING_LITERAL || n.flags)
    {
        return LITRYN_OK;
    }
    TRY(had > begin ? litryn_vector_append(&to->bytes, &separator, 1) : LITRYN_OK);
    const size_t at = to->bytes.length;
    size_t copied = 0;
    TRY(litryn_authored_decode_string(c->model->source, c->model->id, c->authored, word, &c->budget,
                                      &to->bytes, &copied, &valid));
    const unsigned char *const bytes = to->bytes.data;
    const size_t length = to->bytes.length - at;
    if (!valid || !length || memchr(bytes + at, 0, length) || memchr(bytes + at, separator, length))
    {
        to->bytes.length = had;
        return LITRYN_OK;
    }
    const litryn_publishing_family_name name = {
        .node = word, .value = to->values.length, .at = at - begin, .length = length};
    return listed ? litryn_vector_append(&to->names, &name, 1) : LITRYN_OK;
}

/* The families `written` names, a string or a list of them. */
static litryn_result families(collector *c, litryn_authored_handle written, bool listed,
                              asked_list *to)
{
    const size_t begin = to->bytes.length;
    litryn_authored_node_info n;
    TRY(node(c, written, &n));
    const bool list = n.kind == LITRYN_AUTHORED_SEQUENCE;
    for (size_t i = 0; i < (list ? n.entry_count : 1); ++i)
    {
        litryn_authored_entry entry = {.target = written};
        TRY(list ? litryn_authored_result_entry(c->authored, written, i, &entry) : LITRYN_OK);
        TRY(litryn_authored_handle_is_valid(entry.target)
                ? family(c, entry.target, begin, listed, to)
                : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The tag a string or a word spells, nothing where that is no language's. */
static litryn_result language(collector *c, litryn_authored_handle written, asked_list *to)
{
    const size_t begin = to->bytes.length;
    litryn_authored_node_info n;
    bool valid = false;
    TRY(node(c, written, &n));
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL && !n.flags)
    {
        size_t copied = 0;
        TRY(litryn_authored_decode_string(c->model->source, c->model->id, c->authored, written,
                                          &c->budget, &to->bytes, &copied, &valid));
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL && !n.flags)
    {
        litryn_authored_name name;
        size_t segments;
        litryn_authored_origin word = {0};
        TRY(litryn_authored_result_name(c->authored, written, &name));
        TRY(litryn_authored_result_name_segment_count(c->authored, name, &segments));
        valid = segments == 1;
        TRY(valid ? litryn_authored_result_name_segment(c->authored, name, 0, &word) : LITRYN_OK);
        TRY(litryn_vector_reserve(&to->bytes, begin + word.length));
        TRY(word.length ? litryn_authored_result_copy_origin(c->authored, &word, c->model->id,
                                                             c->model->source,
                                                             (char *)to->bytes.data + begin)
                        : LITRYN_OK);
        to->bytes.length = begin + word.length;
    }
    if (!valid || to->bytes.length == begin ||
        !litryn_presentation_language((unsigned char *)to->bytes.data + begin,
                                      to->bytes.length - begin))
    {
        to->bytes.length = begin;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_asks(collector *c, litryn_authored_handle binding,
                                  const litryn_authored_node_info *n, asked_list *to)
{
    litryn_authored_entry written;
    asked_value value = {.at = to->bytes.length};
    TRY(asking_option(c, binding, &value.option));
    if (value.option == LITRYN_PRESENTATION_PROPERTY_COUNT)
    {
        return LITRYN_OK;
    }
    if (n->entry_count != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_entry(c->authored, binding, 0, &written));
    TRY(value.option == LITRYN_PRESENTATION_LANGUAGE
            ? language(c, written.target, to)
            : families(c, written.target, value.option == LITRYN_PRESENTATION_FAMILY, to));
    if (to->bytes.length == value.at)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&to->bytes, "", 1));
    return litryn_vector_append(&to->values, &value, 1);
}

litryn_result litryn_publish_asked_init(asked_list *list, litryn_allocator allocator)
{
    TRY(litryn_vector_init(&list->values, allocator, sizeof(asked_value), _Alignof(asked_value)));
    TRY(litryn_vector_init(&list->names, allocator, sizeof(litryn_publishing_family_name),
                           _Alignof(litryn_publishing_family_name)));
    return litryn_vector_init(&list->bytes, allocator, 1, 1);
}

void litryn_publish_asked_destroy(asked_list *list)
{
    litryn_vector_destroy(&list->values);
    litryn_vector_destroy(&list->names);
    litryn_vector_destroy(&list->bytes);
}

asked_values litryn_publish_asked_of(const asked_list *list)
{
    return (asked_values){.values = list->values.data,
                          .names = list->names.data,
                          .bytes = list->bytes.data,
                          .count = list->values.length,
                          .name_count = list->names.length,
                          .length = list->bytes.length};
}

bool litryn_publish_asked_equal(const asked_values *a, const asked_values *b)
{
    bool same = a->count == b->count && a->name_count == b->name_count && a->length == b->length &&
                (!a->length || !memcmp(a->bytes, b->bytes, a->length));
    for (size_t i = 0; same && i < a->count; ++i)
    {
        same = a->values[i].option == b->values[i].option && a->values[i].at == b->values[i].at &&
               a->values[i].texts == b->values[i].texts;
    }
    for (size_t i = 0; same && i < a->name_count; ++i)
    {
        same = litryn_authored_handle_equal(a->names[i].node, b->names[i].node) &&
               a->names[i].value == b->names[i].value && a->names[i].at == b->names[i].at &&
               a->names[i].length == b->names[i].length;
    }
    return same;
}

/* The values [first, end) of `from` among the graph's, each once, and their names, of which
 * `*name` is the next. */
static litryn_result asked_rows(collector *c, const asked_values *from, size_t first, size_t end,
                                size_t *name)
{
    litryn_publishing *m = c->model;
    for (size_t i = first; i < end; ++i)
    {
        const asked_value *v = from->values + i;
        const char *const bytes = from->bytes + v->at;
        litryn_vector *rows = v->option == LITRYN_PRESENTATION_LANGUAGE    ? &m->languages
                              : v->option == LITRYN_PRESENTATION_MATH_FONT ? &m->math_fonts
                                                                           : &m->families;
        size_t row = litryn_publish_cfind(c, rows, bytes);
        if (row == SIZE_MAX)
        {
            const char *held = "";
            TRY(litryn_held_names_hold(&m->asked_names, bytes, strlen(bytes), &held));
            row = rows->length;
            TRY(litryn_vector_append(rows, &held, 1));
        }
        for (; *name < from->name_count && from->names[*name].value == i; ++*name)
        {
            litryn_publishing_family_name listed = from->names[*name];
            listed.value = row;
            TRY(litryn_vector_append(&m->family_names, &listed, 1));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_asked_lists(collector *c)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_text_chunks *texts = m->text_chunks.data;
    const asked_values outside = litryn_publish_asked_of(&m->asked_outside);
    size_t next = 0;
    size_t name = 0;
    m->families.length = m->math_fonts.length = m->family_names.length = m->languages.length = 0;
    litryn_held_names_destroy(&m->asked_names);
    litryn_held_names_init(&m->asked_names, m->allocator);
    for (size_t t = 0; t <= m->text_chunks.length; ++t)
    {
        const size_t first = next;
        while (next < outside.count && outside.values[next].texts <= t)
        {
            ++next;
        }
        TRY(asked_rows(c, &outside, first, next, &name));
        const asked_values *asked;
        for (size_t at = 0; t < m->text_chunks.length &&
                            (asked = litryn_publish_text_asks(texts + t, &at)) != NULL;
             ++at)
        {
            size_t own = 0;
            TRY(asked_rows(c, asked, 0, asked->count, &own));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_asked(collector *c)
{
    litryn_publishing *m = c->model;
    const asked_values outside = litryn_publish_asked_of(&c->builds->asked_outside);
    m->asked_outside.values.length = m->asked_outside.names.length = m->asked_outside.bytes.length =
        0;
    TRY(outside.count
            ? litryn_vector_append(&m->asked_outside.values, outside.values, outside.count)
            : LITRYN_OK);
    TRY(outside.name_count
            ? litryn_vector_append(&m->asked_outside.names, outside.names, outside.name_count)
            : LITRYN_OK);
    TRY(outside.length
            ? litryn_vector_append(&m->asked_outside.bytes, outside.bytes, outside.length)
            : LITRYN_OK);
    m->holds_outside = c->builds->holds_outside;
    m->holds = litryn_publish_holds(m);
    return litryn_publish_asked_lists(c);
}
