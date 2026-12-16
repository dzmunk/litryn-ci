/* The keys of story results (native_publication_internal.h): every input a retained story's
 * result depends on, compared exactly. */
#include "native_publication_internal.h"
#include <stdint.h>
#include <string.h>

static litryn_result key_word(litryn_vector *key, litryn_u64 word)
{
    return litryn_vector_append(key, &word, sizeof(word));
}

static litryn_result key_bytes(litryn_vector *key, const void *bytes, size_t length)
{
    TRY(key_word(key, length));
    return length ? litryn_vector_append(key, bytes, length) : LITRYN_OK;
}

static litryn_result key_text(litryn_vector *key, const char *text)
{
    return key_bytes(key, text, strlen(text));
}

static litryn_result key_length(litryn_vector *key, litryn_quantity_length q)
{
    TRY(key_word(key, q.absolute.numerator));
    TRY(key_word(key, q.absolute.denominator));
    TRY(key_word(key, q.absolute.negative));
    TRY(key_word(key, q.em.numerator));
    TRY(key_word(key, q.em.denominator));
    return key_word(key, q.em.negative);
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
        TRY(key_word(key, (litryn_u64)l->ink.space | (litryn_u64)l->ink.flags << 8 |
                              (litryn_u64)l->ink.spot << 16));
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
            const litryn_ink *ink = &stop[k].ink;
            TRY(key_word(key, stop[k].rgb));
            TRY(key_word(key, (litryn_u64)ink->space | (litryn_u64)ink->flags << 8 |
                                  (litryn_u64)ink->spot << 16));
            for (size_t c = 0; c < 4; ++c)
            {
                TRY(key_word(key, ink->value[c]));
            }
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
            const litryn_u32 rgb = shaded ? stop[k].rgb : v->rgb;
            const litryn_ink *ink = shaded ? &stop[k].ink : &v->ink;
            TRY(key_word(key, rgb));
            TRY(key_word(key, (litryn_u64)ink->space | (litryn_u64)ink->flags << 8 |
                                  (litryn_u64)ink->spot << 16));
            for (size_t c = 0; c < 4; ++c)
            {
                TRY(key_word(key, ink->value[c]));
            }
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
static bool mentions(const litryn_vector *key, size_t from, const char *needle);

/* The natural size (LANGUAGE §5) of each file whose path the key's bytes from `from` mention:
 * an image or a group with no box written in text, or an artwork's image that sizes a use there,
 * takes it. A file only a page names reaches no story: its size is placement and paint. */
static litryn_result key_naturals(const litryn_publishing_view *graph, litryn_vector *key,
                                  size_t from)
{
    const size_t end = key->length;
    for (size_t i = 0; i < graph->resource_count; ++i)
    {
        const litryn_publishing_resource *r = &graph->resources[i];
        if (r->path[0] &&
            mentions(&(litryn_vector){.data = key->data, .length = end}, from, r->path))
        {
            TRY(key_word(key, i));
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
                TRY(key_source(key, own, own_revision,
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
    TRY(key_naturals(graph, key, 0));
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

/* The pages and the number of stories, apart from the rest of the shared key: an edit that adds
 * or removes a page changes them (a page's furniture is a story of its own), and the stories' last
 * results, found by id, stay a source of proven pages and lines. */
litryn_result litryn_native_publication_pages_key(const litryn_publishing_view *graph,
                                                  litryn_vector *key)
{
    TRY(key_word(key, graph->story_count));
    TRY(key_word(key, graph->page_count));
    for (size_t i = 0; i < graph->page_count; ++i)
    {
        TRY(key_length(key, graph->pages[i].width));
        TRY(key_length(key, graph->pages[i].height));
        for (size_t k = 0; k < 4; ++k)
        {
            TRY(key_length(key, graph->pages[i].bleed[k]));
            TRY(key_length(key, graph->pages[i].slug[k]));
        }
    }
    return LITRYN_OK;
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
static bool mentions(const litryn_vector *key, size_t from, const char *needle)
{
    const size_t n = strlen(needle);
    const unsigned char *bytes = key->data;
    for (size_t i = from; i < key->length && n <= key->length - i; ++i)
    {
        const unsigned char *at = memchr(bytes + i, needle[0], key->length - n + 1 - i);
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
    size_t start = SIZE_MAX, end = 0;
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
        *out = mentions(&bytes, 0, "\\ref") || mentions(&bytes, 0, "\\contents") ||
               mentions(&bytes, 0, "\\link") || mentions(&bytes, 0, "\\body");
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

/* One story's own inputs, in graph order: its declaration, where it sits, and what it reads from
 * the semantic index: its own numbers always, the whole index once it refers to anything. Repeated
 * text reads its page's label and the last page's, and a running head where each heading was set
 * relative to its page. */
litryn_result litryn_native_publication_story_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph, size_t story,
                                                  const litryn_semantic_placements *placed,
                                                  litryn_vector *key)
{
    const litryn_publishing_story *s = &graph->stories[story];
    TRY(key_word(key, story));
    const size_t body = key->length;
    const litryn_authored_origin declared_range = s->instance ? s->whole : s->declaration;
    TRY(key_origin(q, key, declared_range));
    TRY(key_naturals(graph, key, body));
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
    for (size_t at = s->first_frame; at != SIZE_MAX; at = graph->frames[at].next)
    {
        const litryn_publishing_frame *f = &graph->frames[at];
        TRY(key_word(key, at));
        TRY(key_word(key, f->page));
        TRY(key_word(key, f->occurrence));
        TRY(key_word(key, f->columns));
        TRY(key_word(key, f->column_balance));
        TRY(key_word(key, f->vertical_align)); /* Its lines' place. */
        TRY(key_word(key, f->first_baseline));
        TRY(key_length(key, f->first_baseline_length));
        for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
        {
            TRY(key_length(key, f->lengths[i]));
        }
        /* A shaped frame's outline: its segments and bounds; a path
         * frame's reach, side, alignment and effect too. */
        TRY(key_word(key, f->shaped));
        TRY(key_word(key, f->along));
        if (f->along)
        {
            TRY(key_word(key, f->path_bottom));
            TRY(key_word(key, f->path_align));
            TRY(key_word(key, f->path_effect));
            const int64_t reach[3] = {f->along_start, f->along_end, f->along_length};
            for (size_t j = 0; j < 3; ++j)
            {
                /* Each in two halves, whatever a size's width. */
                TRY(key_word(key, (size_t)((litryn_u64)reach[j] >> 32)));
                TRY(key_word(key, (size_t)((litryn_u64)reach[j] & 0xffffffffu)));
            }
        }
        if (f->shaped && f->shape < graph->shape_count)
        {
            const litryn_publishing_shape *outline = &graph->shapes[f->shape];
            TRY(key_word(key, outline->segment_count));
            for (size_t k = 0; k < outline->segment_count; ++k)
            {
                const litryn_path_segment *g = &graph->path_segments[outline->segments + k];
                TRY(key_word(key, g->verb));
                for (size_t j = 0; j < 3; ++j)
                {
                    TRY(key_word(key, (size_t)g->x[j]));
                    TRY(key_word(key, (size_t)g->y[j]));
                }
            }
            for (size_t j = 0; j < 4; ++j)
            {
                TRY(key_word(key, (size_t)f->shape_box[j]));
            }
        }
        /* The text wraps reaching its columns: a shape moved on its page
         * recomposes the stories it wraps. */
        for (size_t column = 0; column < f->columns; ++column)
        {
            /* Every one, however many: up to 16 read in place, as most columns are, more
             * counted and then read whole. */
            litryn_publishing_wrap_block small[16], *blocks = small;
            size_t count = 0;
            TRY(litryn_publishing_wraps(q->document.document.publishing, at, column, small,
                                        sizeof(small) / sizeof(*small), &count));
            TRY(key_word(key, count));
            litryn_result read = LITRYN_OK;
            if (count > sizeof(small) / sizeof(*small))
            {
                if (count > SIZE_MAX / sizeof(*blocks))
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                blocks = NULL;
                read = litryn_allocate(key->allocator, count * sizeof(*blocks),
                                       _Alignof(litryn_publishing_wrap_block), (void **)&blocks);
                size_t written = 0;
                read = read == LITRYN_OK
                           ? litryn_publishing_wraps(q->document.document.publishing, at, column,
                                                     blocks, count, &written)
                           : read;
                read = read == LITRYN_OK && written != count ? LITRYN_ERROR_INVALID_ARGUMENT : read;
            }
            for (size_t k = 0; read == LITRYN_OK && k < count; ++k)
            {
                read = key_word(key, (size_t)blocks[k].top);
                read = read == LITRYN_OK ? key_word(key, (size_t)blocks[k].bottom) : read;
                read = read == LITRYN_OK ? key_word(key, (size_t)blocks[k].left) : read;
                read = read == LITRYN_OK ? key_word(key, (size_t)blocks[k].right) : read;
                read = read == LITRYN_OK ? key_word(key, blocks[k].column) : read;
            }
            if (blocks && blocks != small)
            {
                litryn_deallocate(key->allocator, blocks, count * sizeof(*blocks),
                                  _Alignof(litryn_publishing_wrap_block));
            }
            TRY(read);
            /* Its outline wraps: their rings in the frame's coordinates, gaps and sides. */
            litryn_vector rings, outlines;
            TRY(litryn_vector_init(&rings, key->allocator, sizeof(litryn_path_segment),
                                   _Alignof(litryn_path_segment)));
            litryn_result r = litryn_vector_init(&outlines, key->allocator,
                                                 sizeof(litryn_publishing_wrap_outline),
                                                 _Alignof(litryn_publishing_wrap_outline));
            r = r == LITRYN_OK ? litryn_publishing_wrap_outlines(q->document.document.publishing,
                                                                 at, column, &rings, &outlines)
                               : r;
            r = r == LITRYN_OK ? key_word(key, outlines.length) : r;
            const litryn_publishing_wrap_outline *o = outlines.data;
            for (size_t k = 0; r == LITRYN_OK && k < outlines.length; ++k)
            {
                r = key_word(key, o[k].keep);
                for (size_t g = 0; r == LITRYN_OK && g < 4; ++g)
                {
                    r = key_word(key, (size_t)o[k].gap[g]);
                }
                r = r == LITRYN_OK ? key_word(key, o[k].count) : r;
            }
            const litryn_path_segment *seg = rings.data;
            for (size_t k = 0; r == LITRYN_OK && k < rings.length; ++k)
            {
                r = key_word(key, (size_t)seg[k].verb);
                r = r == LITRYN_OK ? key_word(key, (size_t)seg[k].x[0]) : r;
                r = r == LITRYN_OK ? key_word(key, (size_t)seg[k].y[0]) : r;
            }
            litryn_vector_destroy(&rings);
            litryn_vector_destroy(&outlines);
            TRY(r);
        }
    }
    /* Evaluated when any story can generate: a call elsewhere renumbers this story. */
    const litryn_semantic_index *index =
        q->document.document.semantics
            ? q->document.document.semantics
            : litryn_publishing_semantics(q->document.document.publishing);
    const litryn_semantic_entry *entries = index->entries.data;
    /* Repeated text's declaration is its frame's options and its text; a `\\body` there shows its
     * use's body (LANGUAGE §3), whose bytes it reads too, and which may read the index. */
    bool reads_index = mentions(key, body, "\\ref") || mentions(key, body, "\\contents") ||
                       mentions(key, body, "\\link");
    if (s->instance && !reads_index)
    {
        TRY(text_mentions(q, s->body, key->allocator, &reads_index));
    }
    if (!s->instance && !s->paginated)
    {
        /* A frame's physical side can change when a preceding paginate grows. */
        TRY(key_word(key, litryn_publishing_alignment_side(graph, story)));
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
        TRY(key_text(key, page < graph->page_count ? graph->pages[page].label : ""));
        /* `align: outside` and `inside` read its side. */
        TRY(key_word(key, page < graph->page_count ? graph->pages[page].side : 0));
        TRY(key_text(key, graph->pages[graph->page_count - 1].label));
        const litryn_semantic_placement *at = placed ? placed->items : NULL;
        for (size_t k = 0; reads_index && placed && k < placed->count; ++k)
        {
            TRY(key_word(key, at[k].entry));
            TRY(key_word(key, at[k].page < page ? 0 : at[k].page == page ? 1 : 2));
        }
    }
    for (size_t i = 0; i < index->entries.length; ++i)
    {
        if (!reads_index && entries[i].story != story)
        {
            continue;
        }
        TRY(key_word(key, entries[i].kind));
        TRY(key_word(key, entries[i].story));
        TRY(key_word(key, entries[i].level));
        TRY(key_word(key, entries[i].numbered));
        TRY(key_word(key, entries[i].reading));
        TRY(key_text(key, entries[i].label));
        TRY(key_text(key, entries[i].number));
        TRY(key_text(key, entries[i].title));
    }
    /* A reference may name a page, frame, story or paginate (LANGUAGE §8): whether an id is
     * one decides what it shows, so a story that refers to anything reads every such id. */
    for (size_t i = 0; reads_index && i < graph->page_count; ++i)
    {
        TRY(key_text(key, graph->pages[i].occurrence ? "" : graph->pages[i].id));
    }
    for (size_t i = 0; reads_index && i < graph->source_frame_count; ++i)
    {
        TRY(key_text(key, graph->frames[i].id));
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
