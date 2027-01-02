#include "story_inputs.h"
#include "evaluated_view.h"
#include "story_key_words.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define TRY(x) \
    do \
    { \
        const litryn_result r_ = (x); \
        if (r_ != LITRYN_OK) \
        { \
            return r_; \
        } \
    } while (0)

static litryn_result key_bytes(litryn_vector *key, const void *bytes, size_t length)
{
    TRY(key_word(key, length));
    return length ? litryn_vector_append(key, bytes, length) : LITRYN_OK;
}

static litryn_result key_text(litryn_vector *key, const char *text)
{
    return key_bytes(key, text, strlen(text));
}

static litryn_result key_source(litryn_vector *key, const litryn_source *source,
                                litryn_u64 revision, litryn_authored_origin range)
{
    TRY(key_word(key, range.length));
    const size_t at = key->length;
    TRY(litryn_vector_reserve(key, at + range.length));
    TRY(litryn_source_copy(source, revision, range.start, range.length,
                           (unsigned char *)key->data + at));
    key->length = at + range.length;
    return LITRYN_OK;
}

static litryn_result key_rational(litryn_vector *key, litryn_quantity_rational q)
{
    TRY(key_word(key, q.numerator));
    TRY(key_word(key, q.denominator));
    return key_word(key, q.negative);
}

/* An ink whole, a spot ink by its content (litryn_ink.spot). */
static litryn_result key_ink(litryn_vector *key, const litryn_ink *ink)
{
    TRY(key_word(key, (litryn_u64)ink->space | (litryn_u64)ink->flags << 8));
    TRY(key_word(key, ink->spot));
    for (size_t c = 0; c < 4; ++c)
    {
        TRY(key_word(key, ink->value[c]));
    }
    return LITRYN_OK;
}

static litryn_result key_origin(const litryn_document_request *q, litryn_vector *key,
                                litryn_authored_origin range);
static litryn_result file_text(const litryn_document_request *q, litryn_authored_origin range,
                               const litryn_source_text **out);

/* One shared value as its readers see it: the exact result, never its spelling, but for a record
 * or a list, which its readers read in place: its bytes (the values those name are keyed beside
 * it, key_named_values). A library's has no bytes here: its library's digest keys them
 * (shared_key). */
static litryn_result key_value(const litryn_document_request *q, litryn_vector *key,
                               const litryn_publishing_view *graph,
                               const litryn_publishing_value *v)
{
    TRY(key_text(key, v->id));
    if (v->kind == LITRYN_PUBLISHING_VALUE_STRING)
    {
        TRY(key_word(key, UINT64_C(3) << 32));
        TRY(key_text(key, graph->strings + v->string));
        return v->spelled.length ? key_origin(q, key, v->spelled) : LITRYN_OK;
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_RECORD || v->kind == LITRYN_PUBLISHING_VALUE_LIST)
    {
        TRY(key_word(key, (UINT64_C(4) + (v->kind == LITRYN_PUBLISHING_VALUE_LIST)) << 32));
        return v->spelled.length ? key_origin(q, key, v->spelled) : LITRYN_OK;
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_LINE)
    {
        /* A line, as text lines read it: every part it writes (LANGUAGE §5). */
        const litryn_line_value *l = &v->line;
        TRY(key_word(key, UINT64_C(1) << 32 | l->written));
        TRY(key_word(key, (litryn_u64)l->painted << 32 | l->rgb));
        TRY(key_length(key, l->width));
        TRY(key_length(key, l->offset));
        TRY(key_word(key, (litryn_u64)l->cap | (litryn_u64)l->join << 8 |
                              (litryn_u64)l->align << 16 | (litryn_u64)l->start << 24 |
                              (litryn_u64)l->end << 32));
        TRY(key_word(key, l->dash_count));
        const litryn_quantity_length *dash = NULL;
        size_t n = 0;
        TRY(litryn_stop_table_dash(graph->stops, l->dash, &dash, &n) && n == l->dash_count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT);
        for (size_t k = 0; k < n; ++k)
        {
            TRY(key_length(key, dash[k]));
        }
        /* A gradient paint (LANGUAGE §5): its form and each stop, after the rest, so a line in
         * one colour keys as before. */
        TRY(key_ink(key, &l->ink));
        const litryn_gradient_stop *stop = NULL;
        TRY(litryn_stop_table_gradient(graph->stops, l->gradient.stops, &stop, &n) &&
                    n == l->gradient.count
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT);
        for (size_t k = 0; k < n; ++k)
        {
            if (!k)
            {
                TRY(key_word(key, UINT64_C(5) << 32 | n));
                TRY(key_word(key, l->gradient.radial));
                TRY(key_rational(key, l->gradient.angle));
            }
            TRY(key_word(key, stop[k].rgb));
            TRY(key_ink(key, &stop[k].ink));
            TRY(key_rational(key, stop[k].at));
        }
        return LITRYN_OK;
    }
    if (v->kind == LITRYN_PUBLISHING_VALUE_COLOR || v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
    {
        /* A colour, as paint reads it: its preview and its ink; a gradient, its form and each
         * stop (LANGUAGE §5). Text in a renamed or redefined one is painted again. */
        const bool shaded = v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT;
        const litryn_gradient_stop *stop = NULL;
        size_t count = 1;
        if (shaded &&
            (!litryn_stop_table_gradient(graph->stops, v->gradient.stops, &stop, &count) ||
             count != v->gradient.count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(key_word(key, UINT64_C(2) << 32 | (litryn_u64)shaded << 31 | count));
        if (shaded)
        {
            TRY(key_word(key, v->gradient.radial));
            TRY(key_rational(key, v->gradient.angle));
        }
        for (size_t k = 0; k < count; ++k)
        {
            TRY(key_word(key, shaded ? stop[k].rgb : v->rgb));
            TRY(key_ink(key, shaded ? &stop[k].ink : &v->ink));
            if (shaded)
            {
                TRY(key_rational(key, stop[k].at));
            }
        }
        return LITRYN_OK;
    }
    TRY(key_word(key, v->value.kind));
    TRY(key_word(key, v->contextual));
    switch (v->value.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            return key_rational(key, v->value.as.scalar);
        case LITRYN_QUANTITY_RATIO:
            return key_rational(key, v->value.as.ratio);
        case LITRYN_QUANTITY_ANGLE:
            return key_rational(key, v->value.as.angle);
        case LITRYN_QUANTITY_LENGTH:
            return key_length(key, v->value.as.length);
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool origin_within(litryn_authored_origin inner, litryn_authored_origin outer)
{
    return inner.source_entry == outer.source_entry && inner.start >= outer.start &&
           inner.start + inner.length <= outer.start + outer.length;
}

/* A Lua-valued call's value read after the graph: no source byte states it, and trust or the
 * Lua's bytes change it under unchanged text. */
static litryn_result key_reading(litryn_vector *key, const litryn_publishing_lua_reading *reading)
{
    const litryn_quantity *v = &reading->value;
    TRY(key_word(key, v->kind));
    TRY(key_word(key, reading->contextual));
    return v->kind == LITRYN_QUANTITY_LENGTH ? key_length(key, v->as.length)
                                             : key_rational(key, v->as.scalar);
}

/* The values a key build has keyed, so each is keyed once however often it is read, and the
 * values a record's bytes name are followed without recursion. */
typedef struct value_walk
{
    litryn_vector seen;  /* One byte per value of the graph. */
    litryn_vector stack; /* size_t value indexes still to key. */
} value_walk;

static litryn_result value_walk_init(value_walk *w, const litryn_publishing_view *graph,
                                     litryn_allocator allocator)
{
    *w = (value_walk){0};
    TRY(litryn_vector_init(&w->seen, allocator, 1, 1));
    litryn_result r = litryn_vector_init(&w->stack, allocator, sizeof(size_t), _Alignof(size_t));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&w->seen, graph->value_count);
    }
    if (r == LITRYN_OK)
    {
        if (graph->value_count)
        {
            memset(w->seen.data, 0, graph->value_count);
        }
        w->seen.length = graph->value_count;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&w->stack);
        litryn_vector_destroy(&w->seen);
    }
    return r;
}

static void value_walk_destroy(value_walk *w)
{
    litryn_vector_destroy(&w->stack);
    litryn_vector_destroy(&w->seen);
}

/* The value `first` and, unless already keyed in this build, every value a record's or a list's
 * bytes name on the way, each once (a record may name itself or one value twice), in a fixed
 * order: the key changes exactly when what its readers read does. */
static litryn_result key_named_values(const litryn_document_request *q,
                                      const litryn_publishing_view *graph, litryn_vector *key,
                                      value_walk *w, size_t first)
{
    unsigned char *seen = w->seen.data;
    if (first >= graph->value_count || seen[first])
    {
        return first < graph->value_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->stack.length = 0;
    TRY(litryn_vector_append(&w->stack, &first, 1));
    seen[first] = 1;
    while (w->stack.length)
    {
        const size_t at = ((const size_t *)w->stack.data)[--w->stack.length];
        const litryn_publishing_value *v = &graph->values[at];
        TRY(key_value(q, key, graph, v));
        if ((v->kind != LITRYN_PUBLISHING_VALUE_RECORD &&
             v->kind != LITRYN_PUBLISHING_VALUE_LIST) ||
            !v->spelled.length)
        {
            continue;
        }
        for (size_t i = 0; i < graph->value_use_count; ++i)
        {
            const size_t named = graph->value_uses[i].value;
            if (named < graph->value_count && !seen[named] &&
                origin_within(graph->value_uses[i].origin, v->spelled))
            {
                seen[named] = 1;
                TRY(litryn_vector_append(&w->stack, &named, 1));
            }
        }
    }
    return LITRYN_OK;
}

/* Inputs every story shares. Root declarations other than stories, placed pages and shared values
 * decide commands, libraries, document defaults and which styles there are; a change to any of them
 * retains nothing. What a style gives text is told apart (key_style), and only the text made from
 * it reads it. A shared value is not such an input, but for an outline, which is a
 * declaration of geometry and keyed by its bytes. Where a story's frames or generated
 * pages read one, their resolved geometry is already in that story's key. Its Content reads it
 * through litryn_story_key_make. Styles, shapes, artwork and other shared declarations that read it
 * make it an input of everything they are, below, by its value and not by how it is spelled. */
static bool mentions(const unsigned char *bytes, size_t length, const char *needle);

static litryn_result key_file(litryn_vector *key, const litryn_publishing_resource *r)
{
    TRY(key_text(key, r->path));
    TRY(key_length(key, r->natural[0]));
    return key_length(key, r->natural[1]);
}

/* The natural size (LANGUAGE §5) of each file whose path the bytes mention, a story's declaration
 * or, with none, the key's own so far: an image or a group with no box written in text, or an
 * artwork's image that sizes a use there, takes it. A file only a page names reaches no story: its
 * size is placement and paint. */
static litryn_result key_naturals(const litryn_publishing_view *graph, litryn_vector *key,
                                  const litryn_story_key *declared)
{
    const size_t end = declared ? declared->length : key->length;
    for (size_t i = 0; i < graph->resource_count; ++i)
    {
        /* The key's bytes move as it grows. */
        const unsigned char *bytes = declared ? declared->text->bytes + declared->start : key->data;
        const litryn_publishing_resource *r = &graph->resources[i];
        TRY(end && r->path[0] && mentions(bytes, end, r->path) ? key_file(key, r) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* Which visual commands' calls in text or as a figure's picture (LANGUAGE §9) have a visual, which
 * their Lua's answers decide: no source byte states it, so it is an input of every story. */
static litryn_result key_called(const litryn_publishing_view *graph, litryn_vector *key)
{
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        const litryn_publishing_owner *o = &graph->owners[i];
        if (o->called)
        {
            TRY(litryn_vector_append(key, o->drawn, strlen(o->drawn) + 1));
            TRY(key_word(key, o->first + 1 == o->end));
        }
    }
    return LITRYN_OK;
}

static bool blank(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* A row of litryn_story_inputs.drawn: the name, whether it has a size, and that. */
enum
{
    DRAWN_ROW = 14 * sizeof(litryn_u64)
};

static litryn_u64 drawn_name(const unsigned char *row)
{
    litryn_u64 name;
    memcpy(&name, row, sizeof(name));
    return name;
}

static int drawn_order(const void *a, const void *b)
{
    const litryn_u64 x = drawn_name(a);
    const litryn_u64 y = drawn_name(b);
    return x != y ? (x > y) - (x < y) : memcmp(a, b, DRAWN_ROW);
}

static litryn_result drawn_key(const litryn_publishing_view *graph, litryn_vector *key)
{
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        const litryn_publishing_owner *o = &graph->owners[i];
        const char *name = o->drawn[0] ? o->drawn : o->id;
        if (o->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !o->instance && name[0])
        {
            litryn_quantity_length size[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                              {.absolute = {0, 1, false}, .em = {0, 1, false}}};
            const bool sized = litryn_publishing_artwork_size(graph, o, size);
            TRY(key_word(key, litryn_content_drawn_name(name)));
            TRY(key_word(key, sized));
            TRY(key_length(key, size[0]));
            TRY(key_length(key, size[1]));
        }
    }
    if (key->length)
    {
        qsort(key->data, key->length / DRAWN_ROW, DRAWN_ROW, drawn_order);
    }
    return LITRYN_OK;
}

/* The names of the rows that are in one of both only, or not the same, in order. */
static litryn_result drawn_renewed(const litryn_vector *was, const litryn_vector *now,
                                   litryn_vector *out)
{
    const unsigned char *x = was->data;
    const unsigned char *y = now->data;
    size_t i = 0;
    size_t k = 0;
    while (i < was->length || k < now->length)
    {
        const int order = i == was->length ? 1 : k == now->length ? -1 : drawn_order(x + i, y + k);
        const litryn_u64 name = drawn_name(order > 0 ? y + k : x + i);
        TRY(order ? litryn_vector_append(out, &name, 1) : LITRYN_OK);
        i += order <= 0 ? DRAWN_ROW : 0;
        k += order >= 0 ? DRAWN_ROW : 0;
    }
    return LITRYN_OK;
}

static litryn_result files_key(const litryn_publishing_view *graph, litryn_vector *key)
{
    for (size_t i = 0; i < graph->resource_count; ++i)
    {
        TRY(key_file(key, &graph->resources[i]));
    }
    return LITRYN_OK;
}

static litryn_result named_key(const litryn_document_request *q,
                               const litryn_publishing_view *graph, litryn_vector *key)
{
    TRY(key_word(key, q->untrusted));
    value_walk walk;
    TRY(value_walk_init(&walk, graph, key->allocator));
    litryn_result walked = LITRYN_OK;
    for (size_t i = 0; i < graph->value_count && walked == LITRYN_OK; ++i)
    {
        walked = key_named_values(q, graph, key, &walk, i);
    }
    value_walk_destroy(&walk);
    return walked;
}

/* What stands beside the holes of a file: without the blanks at its ends, which say nothing there,
 * so that a declaration written or taken away with its line leaves the key as it was. */
static litryn_result key_beside(litryn_vector *key, const litryn_source *source,
                                litryn_u64 revision, litryn_authored_origin range)
{
    const size_t from = key->length;
    TRY(key_source(key, source, revision, range));
    const unsigned char *bytes = (const unsigned char *)key->data + key->length - range.length;
    while (range.length && blank(bytes[range.length - 1]))
    {
        --range.length;
    }
    while (range.length && blank(*bytes))
    {
        ++bytes;
        ++range.start;
        --range.length;
    }
    key->length = from;
    return range.length ? key_source(key, source, revision, range) : LITRYN_OK;
}

/* A part of the source that is no input as written of every story: a story's, an owner's or a
 * value's declaration, keyed where it is read, or, with `style` its place, a declared style's,
 * keyed by its options (key_style); SIZE_MAX for none. */
typedef struct hole
{
    litryn_authored_origin at;
    size_t style;
} hole;

/* By file, then offset: each file's holes cut that file's own bytes (an included file's offsets are
 * never the main file's), one that holds another before it. */
static int hole_order(const void *a, const void *b)
{
    const litryn_authored_origin *x = &((const hole *)a)->at;
    const litryn_authored_origin *y = &((const hole *)b)->at;
    return x->source_entry != y->source_entry ? (x->source_entry > y->source_entry ? 1 : -1)
           : x->start != y->start             ? (x->start > y->start ? 1 : -1)
                                              : (x->length < y->length) - (x->length > y->length);
}

/* The hole `origin` is written in, SIZE_MAX for none: of holes none of which holds another. */
static size_t hole_of(const litryn_vector *holes, litryn_authored_origin origin)
{
    const hole *h = holes->data;
    size_t low = 0;
    size_t high = holes->length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const bool past = h[mid].at.source_entry != origin.source_entry
                              ? h[mid].at.source_entry > origin.source_entry
                              : h[mid].at.start > origin.start;
        low = past ? low : mid + 1;
        high = past ? mid : high;
    }
    return low && origin_within(origin, h[low - 1].at) ? low - 1 : SIZE_MAX;
}

/* Whether what style `at` gives text is told apart from what every story reads (shared_key). */
static bool style_apart(const litryn_publishing_view *graph, size_t at)
{
    const litryn_publishing_style *s = &graph->styles[at];
    bool apart = !s->library && !s->beyond_text && s->declaration.length &&
                 litryn_authored_handle_is_valid(s->call);
    for (size_t i = graph->document_style; apart && i != SIZE_MAX; i = graph->styles[i].base)
    {
        apart = i != at;
    }
    return apart;
}

static litryn_result holes_of(const litryn_publishing_view *graph, litryn_vector *holes)
{
    /* A repeated story leaves its placement, including the frame's
     * dimensions and the option delimiters, among the shared inputs. */
    for (size_t i = 0; i < graph->written_story_count; ++i)
    {
        const litryn_publishing_story *s = graph->stories + i;
        hole own = {s->declaration, SIZE_MAX};
        if (s->repeated && s->text.length >= 2)
        {
            own.at = s->text;
            ++own.at.start;
            own.at.length -= 2;
        }
        TRY(litryn_vector_append(holes, &own, 1));
    }
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        const hole own = {graph->owners[i].declaration, SIZE_MAX};
        TRY(graph->owners[i].kind != LITRYN_PUBLISHING_OWNER_ARTWORK && own.at.length
                ? litryn_vector_append(holes, &own, 1)
                : LITRYN_OK);
    }
    for (size_t i = 0; i < graph->value_count; ++i)
    {
        const hole own = {graph->values[i].declaration, SIZE_MAX};
        TRY(graph->values[i].spelled.length &&
                    graph->values[i].kind != LITRYN_PUBLISHING_VALUE_OUTLINE
                ? litryn_vector_append(holes, &own, 1)
                : LITRYN_OK);
    }
    for (size_t i = 0; i < graph->style_count; ++i)
    {
        const hole own = {graph->styles[i].declaration, i};
        TRY(style_apart(graph, i) ? litryn_vector_append(holes, &own, 1) : LITRYN_OK);
    }
    if (holes->length > 1)
    {
        qsort(holes->data, holes->length, sizeof(hole), hole_order);
    }
    hole *h = holes->data;
    size_t kept = 0;
    for (size_t i = 0; i < holes->length; ++i)
    {
        if (!kept || !origin_within(h[i].at, h[kept - 1].at))
        {
            h[kept++] = h[i];
        }
    }
    holes->length = kept;
    return LITRYN_OK;
}

/* What stands beside the holes, file by file. */
static litryn_result key_files(const litryn_document_request *q, litryn_vector *key,
                               const litryn_vector *all)
{
    const litryn_source *source = q->document.source;
    const hole *holes = all->data;
    const litryn_authored_result *authored = q->document.authored;
    const size_t files = authored ? litryn_authored_result_source_count(authored) : 1;
    size_t at = 0;
    for (size_t file = 0; file < (files ? files : 1); ++file)
    {
        const litryn_authored_origin whole_file = {.source_entry = (litryn_u32)file};
        const litryn_source *own = file ? litryn_authored_result_origin_source(
                                              authored, &whole_file, q->document.source_id, source)
                                        : source;
        if (!own)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t length = file ? litryn_source_length(own) : q->source_length;
        const litryn_u64 revision = file ? litryn_source_revision(own) : q->revision;
        if (file)
        {
            TRY(key_word(key, file)); /* An included file's bytes, apart from the main file's. */
        }
        size_t cursor = 0;
        for (; at <= all->length; ++at)
        {
            const bool here = at < all->length && holes[at].at.source_entry == file;
            const size_t next = here ? holes[at].at.start : length;
            if (next > cursor)
            {
                TRY(key_beside(key, own, revision,
                               (litryn_authored_origin){.start = cursor, .length = next - cursor}));
            }
            if (!here)
            {
                break;
            }
            if (holes[at].at.start + holes[at].at.length > cursor)
            {
                cursor = holes[at].at.start + holes[at].at.length;
            }
        }
    }
    return LITRYN_OK;
}

/* A value named, or Lua read, in a style told apart: by `style`, and the one of the graph's. */
typedef struct style_input
{
    size_t style, at;
    bool lua;
} style_input;

/* The class of the option spelled at `binding`, by the name its bytes begin with. */
static litryn_result option_class(const litryn_document_request *q, litryn_authored_origin binding,
                                  litryn_property_class *out)
{
    const litryn_source_text *text = NULL;
    TRY(file_text(q, binding, &text));
    const unsigned char *name = text->bytes + binding.start;
    size_t length = 0;
    while (length < binding.length &&
           ((name[length] >= 'a' && name[length] <= 'z') ||
            (name[length] >= '0' && name[length] <= '9') || name[length] == '-'))
    {
        ++length;
    }
    *out = litryn_property_class_of(name, length);
    return LITRYN_OK;
}

/* Style `at`, told apart: each option text alone reads into `styles`, all else its declaration
 * says into `key`, each with what it names, of the `count` inputs there are of the style's. */
static litryn_result key_style(const litryn_document_request *q,
                               const litryn_publishing_view *graph, size_t at,
                               const style_input *named, size_t count, litryn_vector *key,
                               value_walk *shared, litryn_vector *styles, value_walk *own)
{
    const litryn_authored_result *authored = q->document.authored;
    const litryn_authored_handle call = graph->styles[at].call;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, call, &info));
    if (count && graph->value_count)
    {
        memset(own->seen.data, 0, graph->value_count);
    }
    size_t kept = 0;
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        litryn_authored_origin written;
        litryn_property_class kind = LITRYN_PROPERTY_UNKNOWN;
        TRY(litryn_authored_result_entry(authored, call, i, &entry));
        TRY(litryn_authored_result_node(authored, entry.target, &target));
        TRY(litryn_authored_result_whole(authored, entry.target, &written));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && target.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(option_class(q, written, &kind));
        }
        const bool text = kind == LITRYN_PROPERTY_TEXT || kind == LITRYN_PROPERTY_PARAGRAPH ||
                          kind == LITRYN_PROPERTY_COMPOSITION || kind == LITRYN_PROPERTY_BOX;
        litryn_vector *into = text ? styles : key;
        kept += !text;
        TRY(key_origin(q, into, written));
        for (size_t k = 0; k < count; ++k)
        {
            const size_t of = named[k].at;
            if (!named[k].lua && origin_within(graph->value_uses[of].origin, written))
            {
                TRY(key_named_values(q, graph, into, text ? own : shared,
                                     graph->value_uses[of].value));
            }
            if (named[k].lua && origin_within(graph->lua_readings[of].call, written))
            {
                TRY(key_reading(into, &graph->lua_readings[of]));
            }
        }
    }
    return key_word(key, kept);
}

static int input_order(const void *a, const void *b)
{
    const style_input *x = a;
    const style_input *y = b;
    return x->style != y->style ? (x->style > y->style ? 1 : -1)
           : x->lua != y->lua   ? (x->lua ? 1 : -1)
                                : (x->at > y->at) - (x->at < y->at);
}

/* The styles told apart, and what is named outside every hole. */
static litryn_result key_named(const litryn_document_request *q,
                               const litryn_publishing_view *graph, const litryn_vector *holes,
                               litryn_vector *inputs, value_walk *shared, value_walk *own,
                               litryn_vector *key, litryn_vector *styles, litryn_vector *ends)
{
    const hole *h = holes->data;
    for (size_t i = 0; i < graph->value_use_count; ++i)
    {
        const size_t in = hole_of(holes, graph->value_uses[i].origin);
        const style_input named = {in == SIZE_MAX ? SIZE_MAX : h[in].style, i, false};
        TRY(in == SIZE_MAX ? key_named_values(q, graph, key, shared, graph->value_uses[i].value)
            : named.style != SIZE_MAX ? litryn_vector_append(inputs, &named, 1)
                                      : LITRYN_OK);
    }
    for (size_t i = 0; i < graph->lua_reading_count; ++i)
    {
        const size_t in = hole_of(holes, graph->lua_readings[i].call);
        const style_input named = {in == SIZE_MAX ? SIZE_MAX : h[in].style, i, true};
        TRY(in == SIZE_MAX            ? key_reading(key, &graph->lua_readings[i])
            : named.style != SIZE_MAX ? litryn_vector_append(inputs, &named, 1)
                                      : LITRYN_OK);
    }
    if (inputs->length > 1)
    {
        qsort(inputs->data, inputs->length, sizeof(style_input), input_order);
    }
    const style_input *named = inputs->data;
    size_t from = 0;
    TRY(key_word(key, graph->style_count));
    for (size_t i = 0; i < graph->style_count; ++i)
    {
        size_t to = from;
        while (to < inputs->length && named[to].style == i)
        {
            ++to;
        }
        const bool apart = style_apart(graph, i);
        TRY(key_word(key, apart));
        TRY(apart ? key_style(q, graph, i, to > from ? named + from : NULL, to - from, key, shared,
                              styles, own)
                  : LITRYN_OK);
        TRY(litryn_vector_append(ends, &styles->length, 1));
        from = to;
    }
    return LITRYN_OK;
}

/* What every story reads, and what each style gives the text made from it. An image's file supplies
 * its natural size, keyed where the declarations a key holds name its path (key_naturals); its
 * pixels are paint alone, and the scene is assembled from the current inventory on every
 * publication, by path, so no story keeps its bytes. */
static litryn_result shared_key(const litryn_document_request *q,
                                const litryn_publishing_view *graph, litryn_vector *key,
                                litryn_vector *styles, litryn_vector *ends)
{
    litryn_vector holes = {0};
    litryn_vector inputs = {0};
    value_walk shared = {0};
    value_walk own = {0};
    const litryn_allocator a = key->allocator;
    litryn_result r = litryn_vector_init(&holes, a, sizeof(hole), _Alignof(hole));
    r = r == LITRYN_OK ? litryn_vector_init(&inputs, a, sizeof(style_input), _Alignof(style_input))
                       : r;
    r = r == LITRYN_OK ? value_walk_init(&shared, graph, a) : r;
    r = r == LITRYN_OK ? value_walk_init(&own, graph, a) : r;
    r = r == LITRYN_OK ? holes_of(graph, &holes) : r;
    r = r == LITRYN_OK ? key_files(q, key, &holes) : r;
    r = r == LITRYN_OK ? key_named(q, graph, &holes, &inputs, &shared, &own, key, styles, ends) : r;
    value_walk_destroy(&own);
    value_walk_destroy(&shared);
    litryn_vector_destroy(&inputs);
    litryn_vector_destroy(&holes);
    TRY(r);
    TRY(key_naturals(graph, key, NULL));
    TRY(key_called(graph, key));
    /* A library's bytes can change under an unchanged \\use. */
    TRY(key_word(key, graph->use_count));
    for (size_t i = 0; i < graph->use_count; ++i)
    {
        TRY(key_bytes(key, graph->uses[i].digest, sizeof(graph->uses[i].digest)));
    }
    const litryn_typography_baseline *b = &q->baseline;
    TRY(key_bytes(key, b->font_family, b->font_family_length));
    TRY(key_bytes(key, b->language, b->language_length));
    TRY(key_bytes(key, b->code_family, b->code_family ? strlen(b->code_family) : 0));
    TRY(key_length(key, b->font_size));
    TRY(key_word(key, b->weight));
    TRY(key_word(key, b->style));
    return key_word(key, b->decoration);
}

/* Goes from one occurrence of the needle's first byte to the next: a command's `\\` is rare in
 * text, which is most of a key. */
static bool mentions(const unsigned char *bytes, size_t length, const char *needle)
{
    const size_t n = strlen(needle);
    for (size_t i = 0; i < length && n <= length - i; ++i)
    {
        const unsigned char *at = memchr(bytes + i, needle[0], length - n + 1 - i);
        if (!at)
        {
            return false;
        }
        i = (size_t)(at - bytes);
        if (!memcmp(at, needle, n))
        {
            return true;
        }
    }
    return false;
}

/* The place of a text, from its first origin to its last, in the one file it is written in; empty
 * for none. */
static litryn_result text_range(const litryn_document_request *q, litryn_authored_handle text,
                                litryn_authored_origin *out)
{
    const litryn_authored_result *authored = q->document.authored;
    litryn_authored_node_info info = {0};
    *out = (litryn_authored_origin){0};
    if (litryn_authored_handle_is_valid(text))
    {
        TRY(litryn_authored_result_node(authored, text, &info));
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(authored, text, i, &origin));
        if (!i)
        {
            *out = (litryn_authored_origin){.source_entry = origin.source_entry,
                                            .start = origin.start,
                                            .length = origin.length};
            continue;
        }
        if (origin.source_entry != out->source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t end = out->start + out->length;
        const size_t own = origin.start + origin.length;
        out->start = origin.start < out->start ? origin.start : out->start;
        out->length = (own > end ? own : end) - out->start;
    }
    return LITRYN_OK;
}

/* An origin's bytes in its own file: an included file's (with its entry, apart from the main
 * file's) are never read at the main file's offsets. */
static litryn_result key_origin(const litryn_document_request *q, litryn_vector *key,
                                litryn_authored_origin range)
{
    if (!range.source_entry)
    {
        return key_source(key, q->document.source, q->revision, range);
    }
    const litryn_source *own = litryn_authored_result_origin_source(
        q->document.authored, &range, q->document.source_id, q->document.source);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(key_word(key, range.source_entry));
    return key_source(key, own, litryn_source_revision(own), range);
}

/* The text of the file a place is in, borrowed. */
static litryn_result file_text(const litryn_document_request *q, litryn_authored_origin range,
                               const litryn_source_text **out)
{
    const litryn_source *own = q->document.source;
    if (range.source_entry)
    {
        own = litryn_authored_result_origin_source(q->document.authored, &range,
                                                   q->document.source_id, own);
    }
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_source_text_of(own, range.source_entry ? litryn_source_revision(own) : q->revision,
                              out));
    return range.start > (*out)->length || range.length > (*out)->length - range.start
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : LITRYN_OK;
}

/* A story's declaration in its own file, by its place in that file's text. */
static litryn_result key_declaration(const litryn_document_request *q, litryn_authored_origin range,
                                     litryn_story_key *key)
{
    const litryn_source_text *text = NULL;
    TRY(file_text(q, range, &text));
    TRY(key_word(&key->words, range.source_entry));
    key->text = litryn_source_text_hold(text);
    key->start = range.start;
    key->length = range.length;
    return LITRYN_OK;
}

static bool limits_equal(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length &&
           (!a->length || !memcmp(a->data, b->data, a->length * sizeof(litryn_story_range)));
}

bool litryn_story_key_equal(const litryn_story_key *a, const litryn_story_key *b)
{
    return a->numbered == b->numbered && a->side == b->side && a->fitted == b->fitted &&
           a->length == b->length && a->words.length == b->words.length &&
           !memcmp(a->words.data, b->words.data, a->words.length) &&
           limits_equal(&a->limits, &b->limits) &&
           ((a->text == b->text && a->start == b->start) ||
            !memcmp(a->text->bytes + a->start, b->text->bytes + b->start, a->length));
}

void litryn_story_key_follow(litryn_story_key *key, const litryn_story_key *current)
{
    const litryn_source_text *was = key->text;
    key->text = litryn_source_text_hold(current->text);
    key->left = 0;
    key->start = current->start;
    litryn_source_text_drop(was);
}

litryn_result litryn_story_key_settle(litryn_story_key *key, litryn_u64 revision,
                                      litryn_allocator allocator)
{
    if (!key->text || !key->text->superseded || key->length == key->text->length)
    {
        return LITRYN_OK;
    }
    if (!key->left || key->left == revision)
    {
        key->left = revision;
        return LITRYN_OK;
    }
    litryn_source_text *own = NULL;
    TRY(litryn_source_text_make(allocator, key->length, key->text->revision, &own));
    memcpy(own->bytes, key->text->bytes + key->start, key->length);
    litryn_source_text_drop(key->text);
    key->text = own;
    key->start = 0;
    return LITRYN_OK;
}

void litryn_story_key_destroy(litryn_story_key *key)
{
    litryn_vector_destroy(&key->words);
    litryn_vector_destroy(&key->limits);
    litryn_vector_destroy(&key->styles);
    litryn_source_text_drop(key->text);
    *key = (litryn_story_key){0};
}

litryn_result litryn_story_key_read(litryn_story_key *key, const litryn_story_key *made)
{
    const size_t *styles = made->styles.data;
    key->reads |= made->reads;
    for (size_t i = 0; i < made->styles.length; ++i)
    {
        const size_t *known = key->styles.data;
        size_t k = 0;
        while (k < key->styles.length && known[k] != styles[i])
        {
            ++k;
        }
        TRY(k == key->styles.length ? litryn_vector_append(&key->styles, &styles[i], 1)
                                    : LITRYN_OK);
    }
    return LITRYN_OK;
}

static int limit_order(const void *a, const void *b)
{
    const size_t x = ((const litryn_story_range *)a)->start;
    const size_t y = ((const litryn_story_range *)b)->start;
    return (x > y) - (x < y);
}

/* The story's calls a limit leaves without a value (SCRIPTING "Limits of one call"). */
static litryn_result key_limits(const litryn_publishing_view *graph, litryn_authored_origin story,
                                litryn_vector *limits)
{
    for (size_t i = 0; i < graph->problem_count; ++i)
    {
        const litryn_publishing_problem *p = &graph->problems[i];
        if (p->hint == LITRYN_PUBLISHING_HINT_LUA_LIMIT && origin_within(p->origin, story))
        {
            const litryn_story_range at = {p->origin.start - story.start, p->origin.length};
            TRY(litryn_vector_append(limits, &at, 1));
        }
    }
    if (limits->length > 1)
    {
        qsort(limits->data, limits->length, sizeof(litryn_story_range), limit_order);
    }
    return LITRYN_OK;
}

/* The bytes of a text (text_range), after whether there are any. */
static litryn_result key_text_of(const litryn_document_request *q, litryn_vector *key,
                                 litryn_authored_handle text)
{
    litryn_authored_origin range;
    TRY(text_range(q, text, &range));
    TRY(key_word(key, range.length != 0));
    return range.length ? key_origin(q, key, range) : LITRYN_OK;
}

/* A text that may show a shared value by its name reads them all, and one that may call a command
 * whether something stands in for what its Lua makes. */
static litryn_result key_settings(litryn_allocator allocator, const litryn_document_request *q,
                                  const litryn_publishing_view *graph, size_t story,
                                  litryn_story_key *out)
{
    const litryn_publishing_story_view at = litryn_publishing_story_at(graph->order, story);
    const litryn_publishing_story *s = at.definition;
    litryn_vector *key = &out->words;
    TRY(litryn_vector_init(key, allocator, 1, 1));
    TRY(litryn_vector_init(&out->limits, allocator, sizeof(litryn_story_range),
                           _Alignof(litryn_story_range)));
    TRY(litryn_vector_init(&out->styles, allocator, sizeof(size_t), _Alignof(size_t)));
    const litryn_authored_origin declared_range = s->declaration;
    TRY(key_limits(graph, declared_range, &out->limits));
    TRY(key_declaration(q, declared_range, out));
    TRY(key_naturals(graph, key, out));
    value_walk walk;
    TRY(value_walk_init(&walk, graph, key->allocator));
    litryn_result walked = LITRYN_OK;
    for (size_t i = 0; i < graph->value_use_count && walked == LITRYN_OK; ++i)
    {
        if (origin_within(graph->value_uses[i].origin, declared_range))
        {
            walked = key_named_values(q, graph, key, &walk, graph->value_uses[i].value);
        }
    }
    value_walk_destroy(&walk);
    TRY(walked);
    for (size_t i = 0; i < graph->lua_reading_count; ++i)
    {
        if (origin_within(graph->lua_readings[i].call, declared_range))
        {
            TRY(key_reading(key, &graph->lua_readings[i]));
        }
    }
    const litryn_semantic_story *told =
        litryn_semantic_story_of(litryn_publishing_semantics(graph->order), at.written);
    /* A story with no entries reads no numbers of its own. Its row can
     * move when a different story is inserted or removed. */
    out->numbered = told && told->entries ? at.written : SIZE_MAX;
    out->settings = key->length;
    out->reads = (!told || told->names ? LITRYN_STORY_READS_NAMED : 0) |
                 (told && told->refers ? LITRYN_STORY_READS_INDEX : 0);
    out->disputed = graph->spots_disputed;
    /* A frame's physical side can change when a preceding paginate grows. */
    out->side = litryn_publishing_alignment_side(graph, story);
    out->fitted = litryn_publishing_story_fitted(graph, story);
    return LITRYN_OK;
}

litryn_result litryn_story_key_make(litryn_allocator allocator, const litryn_document_request *q,
                                    const litryn_publishing_view *graph, size_t story,
                                    litryn_story_key *out)
{
    const litryn_publishing_copy copy = litryn_publishing_story_at(graph->order, story).copy;
    litryn_vector *key = &out->words;
    TRY(key_settings(allocator, q, graph, story, out));
    /* Where two records dispute a spot ink, whether this story's own stand or refuse is decided by
     * which the document reads first. */
    for (size_t i = 0; graph->spots_disputed && i < graph->spot_count; ++i)
    {
        TRY(key_text(key, graph->spots[i].name));
        for (size_t c = 0; c < 4; ++c)
        {
            TRY(key_word(key, graph->spots[i].fallback[c]));
        }
    }
    if (copy.text)
    {
        const size_t use = copy.text->placement;
        const litryn_authored_handle shown = use < graph->placement_count
                                                 ? graph->placements[use].body
                                                 : litryn_authored_handle_null();
        TRY(key_text_of(q, key, shown));
        /* And the strings it gives its artwork's string inputs, which its text may show. */
        for (size_t k = 0; k < graph->input_string_count; ++k)
        {
            if (graph->input_strings[k].placement == use)
            {
                TRY(key_word(key, graph->input_strings[k].input));
                TRY(key_text(key, graph->strings + graph->input_strings[k].string));
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_story_key_evaluated(litryn_story_key *key,
                                         const litryn_document_result *document)
{
    const litryn_content_realization *realized = litryn_document_realization(document);
    const litryn_driver_sequence *chunks = litryn_content_realization_chunks(realized);
    const litryn_text_sequence *text =
        litryn_text_itemization_chunks(litryn_content_realization_items(realized));
    key->reads |=
        !chunks || litryn_content_reads_every_style(chunks) ? LITRYN_STORY_READS_STYLES : 0;
    key->reads |= !chunks || litryn_content_reads_drawn(chunks) ? LITRYN_STORY_READS_DRAWN : 0;
    TRY(chunks ? litryn_content_styles_read(chunks, &key->styles) : LITRYN_OK);
    key->reads |= litryn_document_shows_calls(document)
                      ? LITRYN_STORY_READS_FILES | LITRYN_STORY_READS_INDEX
                      : 0;
    key->reads |=
        litryn_text_sequence_called(text, LITRYN_TEXT_CALLS) ? LITRYN_STORY_READS_STOPPED : 0;
    return LITRYN_OK;
}

/* ---- The inputs of all texts. ---- */

static litryn_result inputs_make(litryn_allocator a, litryn_story_inputs **out)
{
    litryn_story_inputs *x = NULL;
    TRY(litryn_allocate(a, sizeof(*x), _Alignof(litryn_story_inputs), (void **)&x));
    *x = (litryn_story_inputs){.allocator = a, .references = 1};
    litryn_vector *own[] = {&x->shared, &x->named, &x->files, &x->styles, &x->drawn, &x->ids};
    litryn_result r = litryn_vector_init(&x->style_ends, a, sizeof(size_t), _Alignof(size_t));
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(own) / sizeof(*own); ++i)
    {
        r = litryn_vector_init(own[i], a, 1, 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_story_inputs_release(x);
        return r;
    }
    *out = x;
    return LITRYN_OK;
}

litryn_result litryn_story_inputs_create(litryn_allocator allocator,
                                         const litryn_document_request *q,
                                         const litryn_publishing_view *graph,
                                         litryn_story_inputs **out)
{
    litryn_story_inputs *x = NULL;
    TRY(inputs_make(allocator, &x));
    litryn_result r = shared_key(q, graph, &x->shared, &x->styles, &x->style_ends);
    r = r == LITRYN_OK ? named_key(q, graph, &x->named) : r;
    r = r == LITRYN_OK ? drawn_key(graph, &x->drawn) : r;
    r = r == LITRYN_OK ? files_key(graph, &x->files) : r;
    if (r != LITRYN_OK)
    {
        litryn_story_inputs_release(x);
        return r;
    }
    const litryn_content_stand_ins *stopped = q->document.stand_ins;
    x->stopped = stopped ? stopped->since : 0;
    *out = x;
    return LITRYN_OK;
}

litryn_result litryn_story_inputs_index(litryn_story_inputs *x,
                                        const litryn_content_document_context *document)
{
    TRY(litryn_publishing_element_names(document->publishing, &x->ids));
    /* Evaluated when any story can generate: a call elsewhere renumbers the others. */
    const litryn_semantic_index *index = document->semantics
                                             ? document->semantics
                                             : litryn_publishing_semantics(document->publishing);
    x->numbers = index ? index->numbers : NULL;
    litryn_semantic_numbers_hold(x->numbers);
    return LITRYN_OK;
}

litryn_story_inputs *litryn_story_inputs_hold(litryn_story_inputs *x)
{
    ++x->references;
    return x;
}

void litryn_story_inputs_release(litryn_story_inputs *x)
{
    if (x && !--x->references)
    {
        litryn_vector *own[] = {&x->shared,     &x->named, &x->files, &x->styles,
                                &x->style_ends, &x->drawn, &x->ids};
        for (size_t i = 0; i < sizeof(own) / sizeof(*own); ++i)
        {
            litryn_vector_destroy(own[i]);
        }
        litryn_semantic_numbers_drop(x->numbers);
        litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(litryn_story_inputs));
    }
}

static bool same_bytes(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length && (!a->length || !memcmp(a->data, b->data, a->length));
}

/* What style `at` gives text, *length bytes. */
static const unsigned char *style_bytes(const litryn_story_inputs *x, size_t at, size_t *length)
{
    const size_t *ends = x->style_ends.data;
    const size_t start = at ? ends[at - 1] : 0;
    *length = ends[at] - start;
    return *length ? (const unsigned char *)x->styles.data + start : NULL;
}

/* Whether style `at` gives text the same in both, which share their inputs. */
static bool style_same(const litryn_story_inputs *x, const litryn_story_inputs *y, size_t at)
{
    size_t length;
    size_t other;
    const unsigned char *a = style_bytes(x, at, &length);
    const unsigned char *b = style_bytes(y, at, &other);
    return length == other && (!length || (a && b && !memcmp(a, b, length)));
}

static bool styles_same(const litryn_story_inputs *x, const litryn_story_inputs *y)
{
    bool same = true;
    for (size_t i = 0; same && i < x->style_ends.length; ++i)
    {
        same = style_same(x, y, i);
    }
    return same;
}

/* Which of the values, the files, the calls not run, the pictures' sizes and the styles are the
 * same in both, which share their inputs. */
static unsigned settled_same(const litryn_story_inputs *x, const litryn_story_inputs *y)
{
    return (styles_same(x, y) ? LITRYN_STORY_READS_STYLES : 0) |
           (same_bytes(&x->named, &y->named) ? LITRYN_STORY_READS_NAMED : 0) |
           (same_bytes(&x->files, &y->files) ? LITRYN_STORY_READS_FILES : 0) |
           (same_bytes(&x->drawn, &y->drawn) ? LITRYN_STORY_READS_DRAWN : 0) |
           (x->stopped == y->stopped ? LITRYN_STORY_READS_STOPPED : 0);
}

bool litryn_story_inputs_same(const litryn_story_inputs *x, const litryn_story_inputs *y,
                              unsigned *same)
{
    *same = 0;
    if (!x || !y || x == y)
    {
        *same = x && y ? LITRYN_STORY_READS_ALL : 0;
        return x && y;
    }
    if (!same_bytes(&x->shared, &y->shared))
    {
        return false;
    }
    *same = settled_same(x, y) |
            (same_bytes(&x->ids, &y->ids) &&
                     litryn_semantic_numbers_read_same(x->numbers, y->numbers, SIZE_MAX)
                 ? LITRYN_STORY_READS_INDEX
                 : 0);
    return true;
}

litryn_result litryn_story_inputs_settled(const litryn_story_inputs *x,
                                          const litryn_story_inputs *y, bool *shared,
                                          unsigned *settled, litryn_vector *renewed)
{
    *shared = x && y && (x == y || same_bytes(&x->shared, &y->shared));
    *settled = *shared ? settled_same(x, y) : 0;
    for (size_t i = 0; *shared && i < x->style_ends.length; ++i)
    {
        const litryn_u64 name = litryn_content_style_name(i);
        TRY(style_same(x, y, i) ? LITRYN_OK : litryn_vector_append(renewed, &name, 1));
    }
    return *shared ? drawn_renewed(&y->drawn, &x->drawn, renewed) : LITRYN_OK;
}

/* ---- What stands of an evaluation, and what the next takes. ---- */

bool litryn_story_reads_stand(const litryn_story_key *kept, const litryn_story_inputs *was,
                              const litryn_story_inputs *now, unsigned same)
{
    const size_t *styles = kept->styles.data;
    bool stands = !(kept->reads & ~same);
    for (size_t i = 0; stands && !(same & LITRYN_STORY_READS_STYLES) && i < kept->styles.length;
         ++i)
    {
        stands = style_same(was, now, styles[i]);
    }
    return stands;
}

bool litryn_story_stands(const litryn_story_key *kept, const litryn_story_inputs *was,
                         const litryn_story_inputs *now, unsigned same, const litryn_story_key *key)
{
    return litryn_story_reads_stand(kept, was, now, same) && litryn_story_key_equal(kept, key) &&
           (key->numbered == SIZE_MAX || (same & LITRYN_STORY_READS_INDEX) ||
            litryn_semantic_numbers_read_same(was->numbers, now->numbers, key->numbered));
}

litryn_result litryn_story_evaluation_keep(litryn_story_evaluation *e,
                                           const litryn_document_result *document,
                                           const litryn_authored_result *authored)
{
    e->chunks = litryn_text_itemization_chunks(
        litryn_content_realization_items(litryn_document_realization(document)));
    litryn_text_sequence_hold(e->chunks);
    return litryn_authored_result_has_locators(authored)
               ? litryn_authored_reuse_share(authored, &e->authored)
               : LITRYN_OK;
}

void litryn_story_evaluation_destroy(litryn_story_evaluation *e)
{
    litryn_story_key_destroy(&e->key);
    litryn_text_sequence_drop(e->chunks);
    litryn_authored_result_destroy(e->authored);
    *e = (litryn_story_evaluation){0};
}

bool litryn_story_follows(const litryn_story_evaluation *e, const litryn_authored_result *authored)
{
    return e && litryn_authored_reuse_related(e->authored, authored);
}

/* A Text's locator token in the authored result the evaluation reads (litryn_text_locate_fn). */
static bool locate_text(void *user, litryn_authored_handle text, litryn_u64 *token)
{
    const litryn_authored_result *authored = user;
    litryn_authored_locator locator;
    if (!authored || !litryn_authored_result_has_locators(authored) ||
        litryn_authored_locator_from_handle(authored, text, &locator) != LITRYN_OK)
    {
        return false;
    }
    *token = locator.token;
    return true;
}

/* Whether everything a story's evaluation read outside its text, but the numbers and pages, is what
 * the same story's reads now: `was`, of which the result's text began `before` bytes in and is
 * `length` long, and `now`, with its text at `text`. */
static bool settings_same(const litryn_story_key *was, size_t before, size_t length,
                          const litryn_story_key *now, litryn_authored_origin text)
{
    if (was->settings != now->settings || before > was->length || length > was->length - before ||
        text.start < now->start || text.start - now->start != before ||
        text.length > now->length - before ||
        now->length - before - text.length != was->length - before - length)
    {
        return false;
    }
    const unsigned char *x = was->text->bytes + was->start;
    const unsigned char *y = now->text->bytes + now->start;
    return !memcmp(was->words.data, now->words.data, now->settings) && !memcmp(x, y, before) &&
           !memcmp(x + before + length, y + before + text.length,
                   now->length - before - text.length);
}

/* Whether the calls of the text's options that the edits left as they were have, or lack for a
 * limit met (litryn_story_key.limits), the values they did; `begun` is where the story began. */
static bool limits_same(const litryn_story_key *was, size_t begun, const litryn_story_key *now,
                        const litryn_edit_range *touched, size_t count)
{
    const litryn_story_range *x = was->limits.data;
    const litryn_story_range *y = now->limits.data;
    const litryn_edit_index edits = {.range = touched, .count = count};
    litryn_edit_walk walk = litryn_edit_walk_of(touched, count);
    size_t i = 0;
    size_t k = 0;
    for (;; ++i, ++k)
    {
        size_t at = SIZE_MAX;
        for (; i < was->limits.length; ++i)
        {
            at = begun + x[i].start;
            if (!litryn_edit_index_splits(&edits, litryn_edit_index_begun(&edits, at), at,
                                          x[i].length))
            {
                break;
            }
        }
        size_t then = SIZE_MAX;
        while (k < now->limits.length &&
               (then = litryn_edit_walk_from(&walk, begun + y[k].start)) == SIZE_MAX)
        {
            ++k; /* An edit wrote it. */
        }
        if (i == was->limits.length || k == now->limits.length)
        {
            return i == was->limits.length && k == now->limits.length;
        }
        if (at != then)
        {
            return false;
        }
    }
}

/* The chunks are taken whatever changed: each names what it was made from. What changed is asked of
 * the text's Content alone where the story's settings are what they were: whatever else changed,
 * elsewhere, is in the numbers and pages its chunks read by name. Where they are not, as when an
 * edit writes the first use of a value, it is asked of the whole document, and stated when all of
 * it lies in this text: then every setting the rest of the text reads stands.
 * None is stated for a text whose page has turned to the other side, or whose frame has become as
 * wide as it or no longer is, which its alignment reads, nor where a record gives a spot ink's name
 * another fallback (litryn_publishing_view.spots_disputed), now or when the last was made: which of
 * them stands in for a problem then, text the change does not name may decide; nor where other
 * calls than then are not run for a limit met before them, by the graph (limits_same) or by the
 * evaluation (LITRYN_STORY_READS_STOPPED). */
litryn_result litryn_story_take(litryn_document_request *request,
                                const litryn_publishing_view *graph, const litryn_story_key *key,
                                const litryn_story_from *from, litryn_allocator chunks,
                                litryn_authored_changes *changes)
{
    const litryn_story_evaluation *last = from->evaluation;
    const litryn_evaluated_view *view = from->view;
    const litryn_authored_result *now = request->document.authored;
    const bool follows = litryn_story_follows(last, now);
    request->text = (litryn_text_reuse){.previous = follows ? last->chunks : NULL,
                                        .locate = locate_text,
                                        .locate_user = (void *)(uintptr_t)now,
                                        .chunks = chunks};
    request->change = (litryn_story_change){0};
    request->last = NULL;
    const litryn_publishing_story_view located =
        litryn_publishing_story_at(graph->order, request->document.story);
    const litryn_authored_handle text = located.definition->body;
    if (!follows || !view || key->disputed || last->key.disputed || located.copy.text ||
        (last->key.reads & LITRYN_STORY_READS_STOPPED & ~from->settled) ||
        last->key.side != key->side || last->key.fitted != key->fitted ||
        !litryn_authored_handle_is_valid(text))
    {
        return LITRYN_OK;
    }
    litryn_evaluated_snapshot v;
    litryn_content_realized was;
    litryn_authored_origin body;
    TRY(litryn_evaluated_get(view, &v));
    TRY(litryn_evaluated_realized(view, &was));
    TRY(litryn_content_text_extent(now, text, &body));
    if (!was.chunks || !litryn_authored_handle_equal(text, v.story_content))
    {
        return LITRYN_OK;
    }
    const size_t length = litryn_content_realized_length(&was);
    const unsigned settled = LITRYN_STORY_READS_NAMED | LITRYN_STORY_READS_FILES;
    const bool same = !(last->key.reads & settled & ~from->settled) &&
                      settings_same(&last->key, was.text_start - last->start, length, key, body);
    litryn_authored_handle then_in = text;
    litryn_authored_handle now_in = text;
    if (!same)
    {
        TRY(litryn_authored_result_root_content(last->authored, &then_in));
        TRY(litryn_authored_result_root_content(now, &now_in));
    }
    TRY(litryn_authored_reuse_changes(last->authored, then_in, now, now_in, text, changes));
    const litryn_edit_range *touched = changes->touched.data;
    const size_t count = changes->touched.length;
    /* The bytes touched are the edited file's: none is in a text of a book's other file. */
    if (!changes->stated ||
        (count && (body.source_entry || touched[0].start < was.text_start ||
                   touched[count - 1].end > was.text_start + length)) ||
        !limits_same(&last->key, last->start, key, touched, count))
    {
        return LITRYN_OK;
    }
    request->change =
        (litryn_story_change){.stated = true,
                              .numbered = request->document.semantic_last &&
                                          from->revision == request->document.semantic_revision,
                              .touched = touched,
                              .touched_count = count,
                              .renewed = from->renewed ? from->renewed->data : NULL,
                              .renewed_count = from->renewed ? from->renewed->length : 0};
    request->last = view;
    return LITRYN_OK;
}
