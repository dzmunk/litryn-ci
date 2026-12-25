/* The keys of story results (native_publication_internal.h): every input a retained story's
 * result depends on, compared exactly. */
#include "native_publication_key.h"
#include <stdint.h>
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
 * decide styles, commands, libraries and document defaults; a change to any of them
 * retains nothing. A shared value is not such an input, but for an outline, which is a
 * declaration of geometry and keyed by its bytes. Where a story's frames or generated
 * pages read one, their resolved geometry is already in that story's key. Its Content reads it
 * through litryn_native_publication_story_key. Styles, shapes, artwork and other shared
 * declarations that read it make it an input of everything they are, below, by its value and not by
 * how it is spelled. */
static bool mentions(const unsigned char *bytes, size_t length, const char *needle);
static bool key_mentions(const litryn_vector *key, size_t from, const litryn_story_key *declared,
                         const char *needle);

/* The natural size (LANGUAGE §5) of each file whose path the key's bytes from `from`, or the
 * declaration a story's key names, mention:
 * an image or a group with no box written in text, or an artwork's image that sizes a use there,
 * takes it. A file only a page names reaches no story: its size is placement and paint. */
static litryn_result key_naturals(const litryn_publishing_view *graph, litryn_vector *key,
                                  size_t from, const litryn_story_key *declared)
{
    const size_t end = key->length;
    for (size_t i = 0; i < graph->resource_count; ++i)
    {
        const litryn_publishing_resource *r = &graph->resources[i];
        if (r->path[0] && key_mentions(&(litryn_vector){.data = key->data, .length = end}, from,
                                       declared, r->path))
        {
            TRY(key_text(key, r->path));
            TRY(key_length(key, r->natural[0]));
            TRY(key_length(key, r->natural[1]));
        }
    }
    /* A visual command's call in text or as a figure's picture (LANGUAGE §9) is placed at its
     * visual's natural size, which its Lua's answer, or the stand-in while untrusted, decides: no
     * source byte states it, so each such artwork's size is an input of every story. */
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

/* holes has room for capacity origins: one per story, owner and value. An image's file supplies
 * its natural size, keyed where the declarations a key holds name its path (key_naturals); its
 * pixels are paint alone, and the scene is assembled from the current inventory on every
 * publication, by path, so no story keeps its bytes. */
static litryn_result shared_key_holes(const litryn_native_publication_request *q,
                                      const litryn_publishing_view *graph, litryn_vector *key,
                                      litryn_authored_origin *holes, size_t capacity)
{
    const litryn_source *source = q->document.document.source;
    const litryn_u64 revision = q->document.revision;
    size_t count = 0;
    /* The text between a document header's or footer's braces belongs to the
     * repeated stories that show it. Their keys include the written value.
     * Keep the option, record keys and delimiters among the shared inputs. */
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_publishing_margin_written *margin = &graph->document_margins[i];
        for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
        {
            if (margin->kinds[k] == LITRYN_PUBLISHING_MARGIN_TEXT)
            {
                if (count == capacity)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                holes[count++] = margin->texts[k];
            }
        }
    }
    for (size_t i = 0; i < graph->story_count; ++i)
    {
        if (!graph->stories[i].instance)
        {
            if (count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            holes[count++] = graph->stories[i].declaration;
        }
    }
    for (size_t i = 0; i < graph->owner_count; ++i)
    {
        if (graph->owners[i].kind != LITRYN_PUBLISHING_OWNER_ARTWORK &&
            graph->owners[i].declaration.length)
        {
            if (count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            holes[count++] = graph->owners[i].declaration;
        }
    }
    for (size_t i = 0; i < graph->value_count; ++i)
    {
        if (graph->values[i].spelled.length &&
            graph->values[i].kind != LITRYN_PUBLISHING_VALUE_OUTLINE)
        {
            if (count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            holes[count++] = graph->values[i].declaration;
        }
    }
    /* By file, then offset: each file's holes cut that file's own bytes (an included file's
     * offsets are never the main file's). */
    for (size_t i = 1; i < count; ++i)
    {
        const litryn_authored_origin hole = holes[i];
        size_t k = i;
        while (k && (holes[k - 1].source_entry > hole.source_entry ||
                     (holes[k - 1].source_entry == hole.source_entry &&
                      holes[k - 1].start > hole.start)))
        {
            holes[k] = holes[k - 1];
            --k;
        }
        holes[k] = hole;
    }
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
        const litryn_u64 own_revision = file ? litryn_source_revision(own) : revision;
        if (file)
        {
            TRY(key_word(key, file)); /* An included file's bytes, apart from the main file's. */
        }
        size_t cursor = 0;
        for (; at <= count; ++at)
        {
            const bool here = at < count && holes[at].source_entry == file;
            const size_t next = here ? holes[at].start : length;
            if (next > cursor)
            {
                TRY(key_beside(key, own, own_revision,
                               (litryn_authored_origin){.start = cursor, .length = next - cursor}));
            }
            if (!here)
            {
                break;
            }
            if (holes[at].start + holes[at].length > cursor)
            {
                cursor = holes[at].start + holes[at].length;
            }
        }
    }
    value_walk walk;
    TRY(value_walk_init(&walk, graph, key->allocator));
    litryn_result walked = LITRYN_OK;
    for (size_t i = 0; i < graph->value_use_count && walked == LITRYN_OK; ++i)
    {
        bool in_hole = false;
        for (size_t h = 0; h < count && !in_hole; ++h)
        {
            in_hole = origin_within(graph->value_uses[i].origin, holes[h]);
        }
        if (!in_hole)
        {
            walked = key_named_values(q, graph, key, &walk, graph->value_uses[i].value);
        }
    }
    for (size_t i = 0; i < graph->lua_reading_count && walked == LITRYN_OK; ++i)
    {
        bool in_hole = false;
        for (size_t h = 0; h < count && !in_hole; ++h)
        {
            in_hole = origin_within(graph->lua_readings[i].call, holes[h]);
        }
        walked = in_hole ? LITRYN_OK : key_reading(key, &graph->lua_readings[i]);
    }
    TRY(key_naturals(graph, key, 0, NULL));
    value_walk_destroy(&walk);
    TRY(walked);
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

/* Excluded ranges, in source order, in storage sized to the graph (DEVELOPMENT "No artificial
 * limits"). */
litryn_result litryn_native_publication_shared_key(const litryn_native_publication_request *q,
                                                   const litryn_publishing_view *graph,
                                                   litryn_vector *key)
{
    size_t total = 0;
    const size_t counts[] = {
        graph->story_count, graph->owner_count, graph->value_count,
        graph->document_margins[0].value.length ? LITRYN_PUBLISHING_MARGIN_SLOTS : 0,
        graph->document_margins[1].value.length ? LITRYN_PUBLISHING_MARGIN_SLOTS : 0};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i)
    {
        if (counts[i] > SIZE_MAX / sizeof(litryn_authored_origin) - total)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        total += counts[i];
    }
    litryn_authored_origin *holes = NULL;
    if (total)
    {
        TRY(litryn_allocate(key->allocator, total * sizeof(*holes),
                            _Alignof(litryn_authored_origin), (void **)&holes));
    }
    const litryn_result r = shared_key_holes(q, graph, key, holes, total);
    if (holes)
    {
        litryn_deallocate(key->allocator, holes, total * sizeof(*holes),
                          _Alignof(litryn_authored_origin));
    }
    return r;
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

static bool key_mentions(const litryn_vector *key, size_t from, const litryn_story_key *declared,
                         const char *needle)
{
    return (declared && declared->text &&
            mentions(declared->text->bytes + declared->start, declared->length, needle)) ||
           (key->length > from &&
            mentions((const unsigned char *)key->data + from, key->length - from, needle));
}

/* Whether a text's bytes mention a reader of the semantic index: `\\ref`, `\\contents` or
 * `\\link`, or `\\body`, whose use's body may hold one; anywhere from its first origin to its
 * last. */
static litryn_result text_mentions(const litryn_native_publication_request *q,
                                   litryn_authored_handle text, litryn_allocator allocator,
                                   bool *out)
{
    *out = false;
    const litryn_authored_result *authored = q->document.document.authored;
    if (!litryn_authored_handle_is_valid(text))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, text, &info));
    size_t start = SIZE_MAX;
    size_t end = 0;
    litryn_u32 entry = 0;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(authored, text, i, &origin));
        if (i && origin.source_entry != entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A text is written in one file. */
        }
        entry = origin.source_entry;
        start = origin.start < start ? origin.start : start;
        end = origin.start + origin.length > end ? origin.start + origin.length : end;
    }
    if (start >= end)
    {
        return LITRYN_OK;
    }
    /* In the text's own file: an included file's text is read in its own bytes. */
    const litryn_authored_origin range = {
        .source_entry = entry, .start = start, .length = end - start};
    const litryn_source *own = litryn_authored_result_origin_source(
        authored, &range, q->document.document.source_id, q->document.document.source);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector bytes = {0};
    TRY(litryn_vector_init(&bytes, allocator, 1, 1));
    litryn_result r =
        key_source(&bytes, own, entry ? litryn_source_revision(own) : q->document.revision,
                   (litryn_authored_origin){.start = start, .length = end - start});
    if (r == LITRYN_OK)
    {
        *out = mentions(bytes.data, bytes.length, "\\ref") ||
               mentions(bytes.data, bytes.length, "\\contents") ||
               mentions(bytes.data, bytes.length, "\\link") ||
               mentions(bytes.data, bytes.length, "\\body");
    }
    litryn_vector_destroy(&bytes);
    return r;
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

/* A story's declaration in its own file, by its place in that file's text. */
static litryn_result key_declaration(const litryn_native_publication_request *q,
                                     litryn_authored_origin range, litryn_story_key *key)
{
    const litryn_source *own = q->document.document.source;
    if (range.source_entry)
    {
        own = litryn_authored_result_origin_source(q->document.document.authored, &range,
                                                   q->document.document.source_id, own);
    }
    const litryn_source_text *text = NULL;
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(key_word(&key->words, range.source_entry));
    TRY(litryn_source_text_of(
        own, range.source_entry ? litryn_source_revision(own) : q->document.revision, &text));
    if (range.start > text->length || range.length > text->length - range.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    key->text = litryn_source_text_hold(text);
    key->start = range.start;
    key->length = range.length;
    return LITRYN_OK;
}

bool litryn_story_key_equal(const litryn_story_key *a, const litryn_story_key *b)
{
    return a->length == b->length && a->words.length == b->words.length &&
           !memcmp(a->words.data, b->words.data, a->words.length) &&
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
    litryn_source_text_drop(key->text);
    *key = (litryn_story_key){0};
}

/* The bytes of a text, from its first origin to its last, in its own file; a word 0 for none. */
static litryn_result key_text_of(const litryn_native_publication_request *q, litryn_vector *key,
                                 litryn_authored_handle text)
{
    const litryn_authored_result *authored = q->document.document.authored;
    litryn_authored_node_info info = {0};
    if (litryn_authored_handle_is_valid(text))
    {
        TRY(litryn_authored_result_node(authored, text, &info));
    }
    TRY(key_word(key, info.origin_count));
    litryn_authored_origin range = {.start = SIZE_MAX};
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        TRY(litryn_authored_result_origin(authored, text, i, &origin));
        if (i && origin.source_entry != range.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A text is written in one file. */
        }
        const size_t end = range.start == SIZE_MAX ? 0 : range.start + range.length;
        range.source_entry = origin.source_entry;
        range.start = origin.start < range.start ? origin.start : range.start;
        range.length =
            (origin.start + origin.length > end ? origin.start + origin.length : end) - range.start;
    }
    return info.origin_count ? key_origin(q, key, range) : LITRYN_OK;
}

/* Whether story `story`'s text may show a value by its name, as `\\edition` does (LANGUAGE §12), or
 * what a command makes (§9): the graph's index met such a name in it, or tells nothing of it, as of
 * repeated text. */
static bool may_show_names(const litryn_semantic_index *authored, size_t story)
{
    const litryn_semantic_story *stories = authored ? authored->stories.data : NULL;
    for (size_t i = 0; stories && i < authored->stories.length; ++i)
    {
        if (stories[i].story == story)
        {
            return stories[i].names;
        }
    }
    return true;
}

/* A text that may show a shared value by its name reads them all, and one that may call a command
 * whether something stands in for what its Lua makes. */
litryn_result litryn_native_publication_settings_key(const litryn_native_publication_request *q,
                                                     const litryn_publishing_view *graph,
                                                     size_t story, litryn_allocator allocator,
                                                     litryn_story_key *out)
{
    const litryn_publishing_story *s = &graph->stories[story];
    litryn_vector *key = &out->words;
    TRY(litryn_vector_init(key, allocator, 1, 1));
    const litryn_authored_origin declared_range = s->instance ? s->whole : s->declaration;
    TRY(key_declaration(q, declared_range, out));
    TRY(key_naturals(graph, key, 0, out));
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
    const bool shows =
        may_show_names(litryn_publishing_semantics(q->document.document.publishing), story);
    for (size_t i = 0; shows && i < graph->value_count && walked == LITRYN_OK; ++i)
    {
        walked = key_named_values(q, graph, key, &walk, i);
    }
    value_walk_destroy(&walk);
    TRY(walked);
    TRY(key_word(key, shows && q->document.untrusted));
    for (size_t i = 0; i < graph->lua_reading_count; ++i)
    {
        if (origin_within(graph->lua_readings[i].call, declared_range))
        {
            TRY(key_reading(key, &graph->lua_readings[i]));
        }
    }
    out->settings = key->length;
    out->disputed = graph->spots_disputed;
    /* A frame's physical side can change when a preceding paginate grows. */
    out->side = litryn_publishing_alignment_side(graph, story);
    return LITRYN_OK;
}

/* What a text that lists or refers to an entry reads of it beside what any story's numbers show:
 * whether it is listed, where the number stands in its label, its kind; and its node, by which the
 * text's chunks name it. Written anew, with whatever words, it has another, and what changes of it
 * later is stated by that one. */
static litryn_result key_read_entry(litryn_vector *key, const litryn_semantic_entry *e)
{
    const size_t read[] = {e->node.index, e->listed, e->number_start, e->number_end};
    TRY(key_bytes(key, read, sizeof(read)));
    return key_text(key, e->figure_kind ? e->figure_kind : "");
}

/* One story's own inputs, in graph order: its settings, where it sits, and what it reads from the
 * semantic index: its own numbers always, the whole index and the document's title once it refers
 * to anything. Repeated text reads its page's label and the last page's, and a running head where
 * each heading was set relative to its page. */
litryn_result litryn_native_publication_story_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph, size_t story,
                                                  const litryn_semantic_placements *placed,
                                                  litryn_allocator allocator, litryn_story_key *out)
{
    const litryn_publishing_story *s = &graph->stories[story];
    litryn_vector *key = &out->words;
    TRY(litryn_native_publication_settings_key(q, graph, story, allocator, out));
    TRY(key_word(key, out->side));
    TRY(key_word(key, story));
    TRY(litryn_native_publication_frames_key(q->document.document.publishing, graph, s->first_frame,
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
    /* Evaluated when any story can generate: a call elsewhere renumbers this story. */
    const litryn_semantic_index *index =
        q->document.document.semantics
            ? q->document.document.semantics
            : litryn_publishing_semantics(q->document.document.publishing);
    /* Repeated text's declaration is its frame's options and its text; a `\\body` there shows its
     * use's body (LANGUAGE §3), whose bytes it reads too, and which may read the index. */
    bool reads_index = key_mentions(key, 0, out, "\\ref") ||
                       key_mentions(key, 0, out, "\\contents") ||
                       key_mentions(key, 0, out, "\\link");
    if (s->instance && !reads_index)
    {
        TRY(text_mentions(q, s->body, key->allocator, &reads_index));
    }
    if (s->instance && s->instance <= graph->instance_count)
    {
        const size_t use = graph->instances[s->instance - 1].placement;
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
    if (s->instance && s->instance <= graph->instance_count && graph->page_count)
    {
        const size_t page = graph->instances[s->instance - 1].page;
        const litryn_publishing_page_view sheet = litryn_publishing_page_at(graph->order, page);
        TRY(key_text(key, sheet.definition ? sheet.label : ""));
        /* Inside and outside alignment read this page's side. */
        TRY(key_word(key, sheet.definition ? sheet.definition->side : 0));
        TRY(key_text(key, litryn_publishing_page_at(graph->order, graph->page_count - 1).label));
        const litryn_semantic_placement *at = placed ? placed->items : NULL;
        for (size_t k = 0; reads_index && placed && k < placed->count; ++k)
        {
            TRY(key_word(key, at[k].entry));
            TRY(key_word(key, at[k].page < page ? 0 : at[k].page == page ? 1 : 2));
        }
    }
    size_t from = 0;
    size_t entries = litryn_semantic_count(index);
    if (!reads_index)
    {
        (void)litryn_semantic_story_entries(index, story, &from, &entries);
    }
    litryn_semantic_cursor at = litryn_semantic_from(index, from, 0);
    for (size_t i = 0; i < entries; ++i)
    {
        const litryn_semantic_entry *e = litryn_semantic_next(&at);
        TRY(key_word(key, e->kind));
        TRY(key_word(key, e->story));
        TRY(key_word(key, e->level));
        TRY(key_word(key, e->numbered));
        TRY(key_word(key, e->reading));
        TRY(key_text(key, e->label));
        TRY(key_text(key, e->number));
        TRY(key_text(key, e->title));
        TRY(reads_index ? key_read_entry(key, e) : LITRYN_OK);
    }
    /* A reference may name a page, frame, story or paginate (LANGUAGE §8): whether an id is
     * one decides what it shows, so a story that refers to anything reads every such id. */
    if (reads_index)
    {
        TRY(key_text(key, index && index->title ? index->title : ""));
        TRY(key_word(key, graph->page_count));
    }
    size_t boundary = 0;
    for (size_t i = 0; reads_index && i < graph->page_count;)
    {
        const litryn_publishing_geometry_range range = litryn_publishing_geometry_at(
            graph->order, LITRYN_PUBLISHING_PAPER_GEOMETRY, i, &boundary);
        if (!range.count || range.count > graph->page_count - i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_publishing_page_view first = litryn_publishing_page_at(graph->order, i);
        TRY(key_word(key, range.count));
        TRY(key_text(key, first.occurrence ? "" : first.id));
        i += range.count;
    }
    for (size_t i = 0; reads_index && i < graph->source_frame_count; ++i)
    {
        TRY(key_text(key, litryn_publishing_frame_at(graph->order, i).id));
    }
    for (size_t i = 0; reads_index && i < graph->source_story_count; ++i)
    {
        TRY(key_text(key, graph->stories[i].id));
    }
    for (size_t i = 0; reads_index && i < graph->sequence_count; ++i)
    {
        TRY(key_text(key, graph->sequences[i].id));
    }
    return LITRYN_OK;
}
