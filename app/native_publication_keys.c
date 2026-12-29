/* The keys of story results (native_publication_internal.h): every input a retained story's
 * result depends on, compared exactly. */
#include "native_publication_key.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

static litryn_result key_origin(const litryn_native_publication_request *q, litryn_vector *key,
                                litryn_authored_origin range);
static litryn_result file_text(const litryn_native_publication_request *q,
                               litryn_authored_origin range, const litryn_source_text **out);

/* One shared value as its readers see it: the exact result, never its spelling, but for a record
 * or a list, which its readers read in place: its bytes (the values those name are keyed beside
 * it, key_named_values). A library's has no bytes here: its library's digest keys them
 * (litryn_native_publication_shared_key). */
static litryn_result key_value(const litryn_native_publication_request *q, litryn_vector *key,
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
static litryn_result key_named_values(const litryn_native_publication_request *q,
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
 * through litryn_native_publication_story_key. Styles, shapes, artwork and other shared
 * declarations that read it make it an input of everything they are, below, by its value and not by
 * how it is spelled. */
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

/* A visual command's call in text or as a figure's picture (LANGUAGE §9) is placed at its visual's
 * natural size, which its Lua's answer, or the stand-in while untrusted, decides: no source byte
 * states it, so each such artwork's size is an input of every story. */
static litryn_result key_called(const litryn_publishing_view *graph, litryn_vector *key)
{
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        const litryn_publishing_owner *o = &graph->owners[i];
        if (o->called)
        {
            TRY(litryn_vector_append(key, o->drawn, strlen(o->drawn) + 1));
            TRY(key_word(key, o->sized));
            TRY(key_word(key, o->first + 1 == o->end));
            TRY(key_length(key, o->natural[0]));
            TRY(key_length(key, o->natural[1]));
        }
    }
    return LITRYN_OK;
}

static bool blank(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

litryn_result litryn_native_publication_files_key(const litryn_publishing_view *graph,
                                                  litryn_vector *key)
{
    for (size_t i = 0; i < graph->resource_count; ++i)
    {
        TRY(key_file(key, &graph->resources[i]));
    }
    return LITRYN_OK;
}

litryn_result litryn_native_publication_named_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph,
                                                  litryn_vector *key)
{
    TRY(key_word(key, q->document.untrusted));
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

/* Whether what style `at` gives text is told apart from what every story reads
 * (litryn_native_publication_shared_key). */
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
static litryn_result key_files(const litryn_native_publication_request *q, litryn_vector *key,
                               const litryn_vector *all)
{
    const litryn_source *source = q->document.document.source;
    const hole *holes = all->data;
    const litryn_authored_result *authored = q->document.document.authored;
    const size_t files = authored ? litryn_authored_result_source_count(authored) : 1;
    size_t at = 0;
    for (size_t file = 0; file < (files ? files : 1); ++file)
    {
        const litryn_authored_origin whole_file = {.source_entry = (litryn_u32)file};
        const litryn_source *own =
            file ? litryn_authored_result_origin_source(authored, &whole_file,
                                                        q->document.document.source_id, source)
                 : source;
        if (!own)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t length = file ? litryn_source_length(own) : q->document.source_length;
        const litryn_u64 revision = file ? litryn_source_revision(own) : q->document.revision;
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
static litryn_result option_class(const litryn_native_publication_request *q,
                                  litryn_authored_origin binding, litryn_property_class *out)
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
static litryn_result key_style(const litryn_native_publication_request *q,
                               const litryn_publishing_view *graph, size_t at,
                               const style_input *named, size_t count, litryn_vector *key,
                               value_walk *shared, litryn_vector *styles, value_walk *own)
{
    const litryn_authored_result *authored = q->document.document.authored;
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
static litryn_result key_named(const litryn_native_publication_request *q,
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

/* An image's file supplies its natural size, keyed where the declarations a key holds name its path
 * (key_naturals); its pixels are paint alone, and the scene is assembled from the current inventory
 * on every publication, by path, so no story keeps its bytes. */
litryn_result litryn_native_publication_shared_key(const litryn_native_publication_request *q,
                                                   const litryn_publishing_view *graph,
                                                   litryn_vector *key, litryn_vector *styles,
                                                   litryn_vector *ends)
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
    TRY(key_word(key, (litryn_u64)(uintptr_t)q->fonts));
    /* Packs a retry may since have supplied (text_layout.h). */
    TRY(key_word(key, litryn_text_layout_hyphenation_generation(q->hyphenation)));
    const litryn_typography_baseline *b = &q->document.baseline;
    TRY(key_bytes(key, b->font_family, b->font_family_length));
    TRY(key_bytes(key, b->language, b->language_length));
    TRY(key_bytes(key, b->code_family, b->code_family ? strlen(b->code_family) : 0));
    TRY(key_length(key, b->font_size));
    TRY(key_word(key, b->weight));
    TRY(key_word(key, b->style));
    TRY(key_word(key, b->decoration));
    return key_word(key, q->document.registrations);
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
static litryn_result text_range(const litryn_native_publication_request *q,
                                litryn_authored_handle text, litryn_authored_origin *out)
{
    const litryn_authored_result *authored = q->document.document.authored;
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
static litryn_result key_origin(const litryn_native_publication_request *q, litryn_vector *key,
                                litryn_authored_origin range)
{
    if (!range.source_entry)
    {
        return key_source(key, q->document.document.source, q->document.revision, range);
    }
    const litryn_source *own = litryn_authored_result_origin_source(
        q->document.document.authored, &range, q->document.document.source_id,
        q->document.document.source);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(key_word(key, range.source_entry));
    return key_source(key, own, litryn_source_revision(own), range);
}

/* The text of the file a place is in, borrowed. */
static litryn_result file_text(const litryn_native_publication_request *q,
                               litryn_authored_origin range, const litryn_source_text **out)
{
    const litryn_source *own = q->document.document.source;
    if (range.source_entry)
    {
        own = litryn_authored_result_origin_source(q->document.document.authored, &range,
                                                   q->document.document.source_id, own);
    }
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_source_text_of(
        own, range.source_entry ? litryn_source_revision(own) : q->document.revision, out));
    return range.start > (*out)->length || range.length > (*out)->length - range.start
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : LITRYN_OK;
}

/* A story's declaration in its own file, by its place in that file's text. */
static litryn_result key_declaration(const litryn_native_publication_request *q,
                                     litryn_authored_origin range, litryn_story_key *key)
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
    return a->numbered == b->numbered && a->length == b->length &&
           a->words.length == b->words.length &&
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
static litryn_result key_text_of(const litryn_native_publication_request *q, litryn_vector *key,
                                 litryn_authored_handle text)
{
    litryn_authored_origin range;
    TRY(text_range(q, text, &range));
    TRY(key_word(key, range.length != 0));
    return range.length ? key_origin(q, key, range) : LITRYN_OK;
}

/* A text that may show a shared value by its name reads them all, and one that may call a command
 * whether something stands in for what its Lua makes. */
litryn_result litryn_native_publication_settings_key(const litryn_native_publication_request *q,
                                                     const litryn_publishing_view *graph,
                                                     size_t story, litryn_allocator allocator,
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
    return LITRYN_OK;
}

/* One story's own inputs, in graph order: its settings and where it sits. Repeated text reads its
 * use's body and strings too; which copy of it this is and what it asks of its page are none of
 * them (litryn_copies). */
litryn_result litryn_native_publication_story_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph, size_t story,
                                                  const litryn_text_stand *stand,
                                                  litryn_allocator allocator, litryn_story_key *out)
{
    const litryn_publishing_copy copy = litryn_publishing_story_at(graph->order, story).copy;
    litryn_vector *key = &out->words;
    TRY(litryn_native_publication_settings_key(q, graph, story, allocator, out));
    TRY(key_word(key, out->side));
    TRY(key_word(key, copy.text ? SIZE_MAX : story));
    TRY(litryn_native_publication_frames_key(q->document.document.publishing, graph, story, stand,
                                             key));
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
