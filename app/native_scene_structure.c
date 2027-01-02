/* The one structure a reader reads, from each story's semantic lists in reading order. */
#include "native_scene_structure.h"
#include "math_mathml.h"
#include <stdlib.h>
#include <string.h>

typedef litryn_native_scene_structure structure;

/* An element boxed on a line: on which page, and which line of which story that is. */
typedef struct boxed_tag
{
    size_t tag, page, story, local;
} boxed_tag;

/* Where a name leads: to.page, and there to line `local` of story `story`, or (SIZE_MAX) to the
 * page's point or all of it. */
typedef struct named_place
{
    litryn_text_svg_destination to;
    size_t story, local;
} named_place;

/* A page's line by where it reads: its story's place among those read, then its own there. */
typedef struct read_line
{
    size_t story, row, line;
} read_line;

#define VECTORS(X) \
    X(tags, litryn_text_svg_tag) \
    X(boxes, boxed_tag) \
    X(destinations, named_place) \
    X(named, size_t) \
    X(mathml, unsigned char) \
    X(links, litryn_text_svg_link) \
    X(formulas, litryn_text_svg_formula) \
    X(spans, litryn_text_svg_span) \
    X(logical, size_t) \
    X(line_tags, size_t) \
    X(places, litryn_text_svg_destination)

void litryn_native_scene_structure_release(structure *t)
{
    if (litryn_allocator_is_valid(t->allocator))
    {
#define DESTROY(field, T) litryn_vector_destroy(&t->field);
        VECTORS(DESTROY)
#undef DESTROY
        litryn_deallocate(t->allocator, t->tag_base,
                          t->tag_base ? t->children * 2 * sizeof(size_t) : 0, _Alignof(size_t));
    }
    *t = (structure){0};
}

size_t litryn_native_scene_structure_bytes(const structure *t)
{
    size_t bytes = t->children * 2 * sizeof(size_t);
#define BYTES(field, T) bytes += t->field.capacity * sizeof(T);
    VECTORS(BYTES)
#undef BYTES
    return bytes;
}

/* Room for `count` more records of `v`, one of t's lists, within its storage. */
static litryn_result more(const structure *t, litryn_vector *v, size_t count, size_t room)
{
    const size_t held = litryn_native_scene_structure_bytes(t);
    if (count > SIZE_MAX - v->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t wanted = v->length + count;
    if (wanted <= v->capacity)
    {
        return LITRYN_OK;
    }
    if (held >= room || wanted - v->capacity > (room - held - 1) / v->element_size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_vector_reserve_exact(v, wanted);
}

/* The story read r-th: the document's texts in their reading order, then the pages' furniture. */
static size_t story_read(const litryn_native_scene *s, size_t r)
{
    return r < s->single_story_count ? s->reading[r] : r;
}

/* The page that story `story`'s line `local` is printed on, SIZE_MAX for none: output has no place
 * on a non-printing layer to lead to. A page not built says of its lines only where they stand. */
static size_t printed_page(const litryn_native_scene *s, const litryn_publishing *graph,
                           size_t story, size_t local, size_t *hint)
{
    const child *c = (const child *)s->children.data + story;
    if (local >= c->placed_lines)
    {
        return SIZE_MAX;
    }
    const size_t page = litryn_native_line_page(&c->display, c->stand, local);
    const size_t line = litryn_native_scene_shown_line(s, story, local);
    const bool prints =
        line != SIZE_MAX
            ? !litryn_native_scene_run_at(s->runs.data, s->runs.length, line, hint)->non_printing
            : graph && !litryn_text_display_line_exact(&c->display, local) &&
                  !litryn_publishing_frame_at(
                       graph, litryn_native_line_frame(&c->display, c->stand, local))
                       .non_printing;
    return prints ? page : SIZE_MAX;
}

/* The first story that shows the repeated text of copy `story`, whose names all its copies hold. */
static size_t first_copy(const litryn_native_scene *s, const litryn_publishing *graph, size_t story)
{
    const litryn_publishing_instance *text =
        graph ? litryn_publishing_story_at(graph, story).copy.text : NULL;
    size_t first = text ? s->single_story_count : story;
    while (first < story && litryn_publishing_story_at(graph, first).copy.text != text)
    {
        ++first;
    }
    return first;
}

/* Places by their names, those of one name as they stand in their list. */
static int by_name(const void *x, const void *y)
{
    const named_place *const *a = x;
    const named_place *const *b = y;
    const int order = strcmp((*a)->to.name, (*b)->to.name);
    return order ? order : (*a > *b) - (*a < *b);
}

/* The name of the place called `label`, as the list of them holds it; NULL for none. */
static const char *place_called(const structure *t, const char *label)
{
    const named_place *places = t->destinations.data;
    const size_t *named = t->named.data;
    size_t low = 0;
    for (size_t high = t->named.length; low < high;)
    {
        const size_t middle = low + (high - low) / 2;
        const int order = strcmp(places[named[middle]].to.name, label);
        if (!order)
        {
            return places[named[middle]].to.name;
        }
        low = order < 0 ? middle + 1 : low;
        high = order < 0 ? high : middle;
    }
    return NULL;
}

/* The places in the order of their names, the first of each name its only one. */
static litryn_result names_sort(structure *t, size_t room)
{
    named_place *places = t->destinations.data;
    const size_t count = t->destinations.length;
    const size_t bytes = count * sizeof(const named_place *);
    if (!count)
    {
        return LITRYN_OK;
    }
    TRY(more(t, &t->named, count, room));
    const named_place **sorted = NULL;
    TRY(litryn_allocate(t->allocator, bytes, _Alignof(const named_place *),
                        (void **)(void *)&sorted));
    for (size_t k = 0; k < count; ++k)
    {
        sorted[k] = &places[k];
    }
    qsort((void *)sorted, count, sizeof(*sorted), by_name);
    litryn_result r = LITRYN_OK;
    const char *last = NULL;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        const size_t at = (size_t)(sorted[k] - places);
        const bool first = !last || strcmp(last, places[at].to.name) != 0;
        last = places[at].to.name;
        places[at].to.page = first ? places[at].to.page : SIZE_MAX;
        r = first ? litryn_vector_append(&t->named, &at, 1) : r;
    }
    litryn_deallocate(t->allocator, (void *)sorted, bytes, _Alignof(const named_place *));
    return r;
}

/* Labels are document-wide, and copies repeat them: the first placed in reading order is where
 * they lead. Then each page, frame, story and paginate a link names: a story's first line, if it
 * has a printing one; a frame's page and point; a page whole. Every one of them, equal names too.
 */
static litryn_result destinations_read(structure *t, const litryn_native_scene *s,
                                       const litryn_publishing *graph, size_t room)
{
    const child *children = s->children.data;
    size_t count = s->places.length;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        count += children[i].owner->placed.length;
    }
    TRY(more(t, &t->destinations, count, room));
    size_t at_run = 0;
    for (size_t r = 0; r < s->children.length; ++r)
    {
        const size_t story = story_read(s, r);
        const litryn_native_place *placed = children[story].owner->placed.data;
        const size_t labels = children[story].owner->placed.length;
        const size_t shows =
            labels && story >= s->single_story_count ? first_copy(s, graph, story) : story;
        for (size_t k = 0; k < labels; ++k)
        {
            const size_t page = placed[k].label[0]
                                    ? printed_page(s, graph, story, placed[k].line, &at_run)
                                    : SIZE_MAX;
            if (page != SIZE_MAX)
            {
                /* A copy has its one page. */
                const named_place d = {
                    .to = {.name = placed[k].label,
                           .role = (litryn_text_svg_role)placed[k].role,
                           .line = SIZE_MAX,
                           .page = shows == story ? page
                                                  : litryn_text_stand_page(children[shows].stand,
                                                                           (litryn_text_page){0})},
                    .story = shows,
                    .local = placed[k].line};
                TRY(litryn_vector_append(&t->destinations, &d, 1));
            }
        }
    }
    const scene_place *places = s->places.data;
    for (size_t k = 0; k < s->places.length; ++k)
    {
        const size_t row = places[k].row;
        const bool story = places[k].kind == LITRYN_PUBLISHING_ELEMENT_STORY;
        const size_t page = !story                     ? row
                            : row < s->children.length ? printed_page(s, graph, row, 0, &at_run)
                                                       : SIZE_MAX;
        const named_place d = {.to = {.name = places[k].label,
                                      .role = LITRYN_TEXT_SVG_ROLE_COUNT,
                                      .line = SIZE_MAX,
                                      .page = page,
                                      .left = places[k].at[0],
                                      .top = places[k].at[1],
                                      .fit = places[k].kind == LITRYN_PUBLISHING_ELEMENT_PAGE},
                               .story = row,
                               .local = story ? 0 : SIZE_MAX};
        if (page < s->page_labels.length)
        {
            TRY(litryn_vector_append(&t->destinations, &d, 1));
        }
    }
    return names_sort(t, room);
}

/* The elements of the document's texts in reading order. */
static litryn_result tags_read(structure *t, const litryn_native_scene *s, size_t room,
                               const litryn_native_semantic_lists *semantic)
{
    size_t count = 0;
    for (size_t i = 0; i < s->single_story_count; ++i)
    {
        count += semantic[i].tags.length;
    }
    TRY(more(t, &t->tags, count, room));
    const unsigned char *language = NULL;
    size_t language_length = 0;
    for (size_t r = 0; r < s->single_story_count; ++r)
    {
        const size_t story = s->reading[r];
        const litryn_native_semantic_lists *lists = &semantic[story];
        const unsigned char *text = lists->bytes.data;
        if (!language && lists->language_length)
        {
            REQUIRE(text && lists->language < lists->bytes.length &&
                    lists->language_length <= lists->bytes.length - lists->language);
            language = text + lists->language;
            language_length = lists->language_length;
        }
        const size_t base = t->tags.length;
        t->tag_base[story] = base;
        const litryn_native_tag *from = lists->tags.data;
        for (size_t k = 0; k < lists->tags.length; ++k)
        {
            /* A Span's language is its paragraph's other one, whatever the document's. */
            const bool own_language = from[k].language_length &&
                                      (from[k].role == LITRYN_TEXT_SVG_ROLE_SPAN ||
                                       from[k].language_length != language_length ||
                                       memcmp(text + from[k].language, language, language_length));
            litryn_text_svg_tag tag = {
                .role = (litryn_text_svg_role)from[k].role,
                .level = from[k].level,
                .parent = from[k].parent == SIZE_MAX ? SIZE_MAX : from[k].parent + base,
                .key = from[k].key,
                .alt = from[k].has_alt ? text + from[k].alt : NULL,
                .alt_length = from[k].alt_length,
                .language = own_language ? text + from[k].language : NULL,
                .language_length = own_language ? from[k].language_length : 0,
                .line = SIZE_MAX,
                .row_span = from[k].row_span,
                .column_span = from[k].column_span,
                .continues = from[k].continues,
                .title = from[k].title_length ? text + from[k].title : NULL,
                .title_length = from[k].title_length};
            TRY(litryn_vector_append(&t->tags, &tag, 1));
        }
    }
    t->document_tags = t->tags.length;
    t->structure.language = language;
    t->structure.language_length = language_length;
    return LITRYN_OK;
}

/* The boxes of the figures' elements in the texts painted (`part`, NULL for every one), whose lists
 * hold them as the scene places them; no other element has one. */
static litryn_result boxes_read(structure *t, const litryn_native_scene *s, size_t room,
                                const litryn_native_semantic_lists *semantic, const size_t *part)
{
    const child *children = s->children.data;
    litryn_text_svg_tag *tags = t->tags.data;
    for (size_t k = 0; k < t->document_tags; ++k)
    {
        tags[k].boxed = tags[k].page_box = false;
        tags[k].line = SIZE_MAX;
    }
    size_t boxed = 0;
    for (size_t i = 0; i < s->single_story_count; ++i)
    {
        const litryn_native_tag *from = semantic[i].tags.data;
        const size_t count = !part || part[i] != SIZE_MAX ? semantic[i].tags.length : 0;
        for (size_t k = 0; k < count; ++k)
        {
            boxed += from[k].boxed && !from[k].page_box;
        }
    }
    litryn_vector_clear(&t->boxes);
    TRY(more(t, &t->boxes, boxed, room));
    for (size_t i = 0; i < s->single_story_count; ++i)
    {
        const litryn_native_tag *from = semantic[i].tags.data;
        const size_t count = !part || part[i] != SIZE_MAX ? semantic[i].tags.length : 0;
        for (size_t k = 0; k < count; ++k)
        {
            if (!from[k].boxed)
            {
                continue;
            }
            litryn_text_svg_tag *tag = &tags[t->tag_base[i] + k];
            tag->boxed = true;
            tag->page_box = from[k].page_box;
            memcpy(tag->box, from[k].box, sizeof(tag->box));
            if (from[k].page_box)
            {
                tag->line =
                    litryn_text_stand_page(children[i].stand, (litryn_text_page){from[k].line});
                continue;
            }
            const bool stands = from[k].line < children[i].placed_lines;
            const boxed_tag box = {t->tag_base[i] + k,
                                   stands ? litryn_native_line_page(&children[i].display,
                                                                    children[i].stand, from[k].line)
                                          : SIZE_MAX,
                                   i, from[k].line};
            TRY(litryn_vector_append(&t->boxes, &box, 1));
        }
    }
    return LITRYN_OK;
}

/* Each Formula's MathML (LANGUAGE §12), its associated file, from its TeX: parsed again here, where
 * only output is written, never while a page is set. Furniture's maths is in no element. */
static litryn_result mathml_make(structure *t, const litryn_native_scene *s,
                                 const litryn_native_semantic_lists *semantic)
{
    litryn_text_svg_tag *tags = t->tags.data;
    for (size_t i = 0; i < s->single_story_count; ++i)
    {
        const litryn_native_formula *from = semantic[i].formulas.data;
        for (size_t k = 0; k < semantic[i].formulas.length; ++k)
        {
            const unsigned char *notation =
                (const unsigned char *)semantic[i].bytes.data + from[k].text;
            litryn_math_tree tree = {0};
            litryn_math_parse_report report;
            litryn_result r = litryn_math_parse(t->allocator, notation, from[k].text_length,
                                                from[k].display, &tree, &report);
            const size_t at = t->mathml.length;
            if (r == LITRYN_OK && report.problem == LITRYN_MATH_PARSED)
            {
                r = litryn_math_mathml(&tree, notation, from[k].text_length, from[k].display,
                                       &t->mathml);
            }
            litryn_math_tree_destroy(&tree);
            TRY(r);
            tags[from[k].tag + t->tag_base[i]].mathml_length = t->mathml.length - at;
        }
    }
    size_t at = 0;
    for (size_t i = 0; i < s->single_story_count; ++i)
    {
        const litryn_native_formula *from = semantic[i].formulas.data;
        for (size_t k = 0; k < semantic[i].formulas.length; ++k)
        {
            litryn_text_svg_tag *tag = &tags[from[k].tag + t->tag_base[i]];
            tag->mathml = tag->mathml_length ? (const unsigned char *)t->mathml.data + at : NULL;
            at += tag->mathml_length;
        }
    }
    return LITRYN_OK;
}

/* What child i's text holds: its links to somewhere (one whose target has no place, an overset one,
 * stays plain text), its maths, and its spans. Furniture's reads the same, in no element. */
static litryn_result runs_read(structure *t, const litryn_native_scene *s, size_t i, size_t display,
                               const litryn_native_semantic_lists *lists)
{
    const bool furniture = i >= s->single_story_count;
    const unsigned char *bytes = lists->bytes.data;
    const litryn_native_link *links = lists->links.data;
    for (size_t k = 0; k < lists->links.length; ++k)
    {
        const char *destination = links[k].label[0] ? place_called(t, links[k].label) : NULL;
        if (destination || links[k].uri_length)
        {
            const litryn_text_svg_link link = {
                display,
                links[k].logical_start,
                links[k].logical_length,
                furniture || links[k].tag == SIZE_MAX ? SIZE_MAX : links[k].tag + t->tag_base[i],
                bytes + links[k].uri,
                links[k].uri_length,
                destination};
            TRY(litryn_vector_append(&t->links, &link, 1));
        }
    }
    const litryn_native_formula *formulas = lists->formulas.data;
    for (size_t k = 0; k < lists->formulas.length; ++k)
    {
        const litryn_text_svg_formula formula = {display,
                                                 formulas[k].logical_start,
                                                 formulas[k].logical_length,
                                                 furniture ? SIZE_MAX
                                                           : formulas[k].tag + t->tag_base[i],
                                                 bytes + formulas[k].text,
                                                 formulas[k].text_length};
        TRY(litryn_vector_append(&t->formulas, &formula, 1));
    }
    const litryn_native_span *spans = lists->spans.data;
    for (size_t k = 0; !furniture && k < lists->spans.length; ++k)
    {
        const litryn_text_svg_span span = {display, spans[k].logical_start, spans[k].logical_length,
                                           spans[k].tag + t->tag_base[i]};
        TRY(litryn_vector_append(&t->spans, &span, 1));
    }
    return LITRYN_OK;
}

/* Each text's that is painted. */
static litryn_result texts_read(structure *t, const litryn_native_scene *s, size_t room,
                                const litryn_native_semantic_lists *semantic, const size_t *part)
{
    size_t links = 0;
    size_t formulas = 0;
    size_t spans = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const bool painted = !part || part[i] != SIZE_MAX;
        links += painted ? semantic[i].links.length : 0;
        formulas += painted ? semantic[i].formulas.length : 0;
        spans += painted && i < s->single_story_count ? semantic[i].spans.length : 0;
    }
    litryn_vector_clear(&t->links);
    litryn_vector_clear(&t->formulas);
    litryn_vector_clear(&t->spans);
    TRY(more(t, &t->links, links, room));
    TRY(more(t, &t->formulas, formulas, room));
    TRY(more(t, &t->spans, spans, room));
    for (size_t i = 0; i < s->children.length; ++i)
    {
        if (!part || part[i] != SIZE_MAX)
        {
            TRY(runs_read(t, s, i, part ? part[i] : i, &semantic[i]));
        }
    }
    return LITRYN_OK;
}

/* What the document's structure is, its lists empty until now. */
static litryn_result scene_read(structure *t, const litryn_native_scene *s,
                                const litryn_publishing *graph, size_t room,
                                const litryn_native_semantic_lists *semantic)
{
    for (size_t i = 0; i < 4; ++i)
    {
        t->structure.identity[i] =
            (const unsigned char *)s->document_identity.data + s->identity_at[i];
        t->structure.identity_length[i] = s->identity_length[i];
    }
    t->structure.page_labels = s->page_labels.data;
    t->structure.page_label_count = s->page_labels.length;
    const child *children = s->children.data;
    size_t placed = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        placed += children[i].placed_lines;
    }
    if (!placed)
    {
        return LITRYN_OK;
    }
    for (size_t r = 0; r < s->children.length; ++r)
    {
        t->rank[story_read(s, r)] = r;
    }
    TRY(tags_read(t, s, room, semantic));
    TRY(mathml_make(t, s, semantic));
    return destinations_read(t, s, graph, room);
}

litryn_result litryn_native_scene_structure_make(const litryn_native_scene *s,
                                                 const litryn_publishing *graph,
                                                 litryn_allocator allocator, size_t room,
                                                 const litryn_native_semantic_lists *semantic,
                                                 structure *out)
{
    REQUIRE(s && out && litryn_allocator_is_valid(allocator));
    REQUIRE(!s->children.length || semantic);
    *out = (structure){.allocator = allocator};
    litryn_result r = LITRYN_OK;
#define INIT(field, T) \
    r = r == LITRYN_OK ? litryn_vector_init(&out->field, allocator, sizeof(T), _Alignof(T)) : r;
    VECTORS(INIT)
#undef INIT
    const size_t children = s->children.length;
    if (r == LITRYN_OK && children >= room / (2 * sizeof(size_t)))
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK && children)
    {
        r = litryn_allocate(allocator, children * 2 * sizeof(size_t), _Alignof(size_t),
                            (void **)&out->tag_base);
    }
    if (r == LITRYN_OK && children)
    {
        memset(out->tag_base, 0, children * 2 * sizeof(size_t));
        out->children = children;
        out->rank = out->tag_base + children;
    }
    r = r == LITRYN_OK ? scene_read(out, s, graph, room, semantic) : r;
    if (r == LITRYN_OK && litryn_native_scene_structure_bytes(out) >= room)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r != LITRYN_OK)
    {
        litryn_native_scene_structure_release(out);
    }
    return r;
}

static int by_reading(const void *x, const void *y)
{
    const read_line *a = x;
    const read_line *b = y;
    return a->story != b->story ? (a->story > b->story) - (a->story < b->story)
                                : (a->row > b->row) - (a->row < b->row);
}

/* The element line `local` of story `story` is read in. */
static size_t local_tag(const structure *t, const litryn_native_scene *s,
                        const litryn_native_semantic_lists *semantic, size_t story, size_t local)
{
    const litryn_vector *own = &semantic[story].line_tags;
    const size_t tag = story >= s->single_story_count || local >= own->length
                           ? SIZE_MAX
                           : ((const size_t *)own->data)[local];
    return tag == SIZE_MAX ? SIZE_MAX : tag + t->tag_base[story];
}

size_t litryn_native_scene_structure_figure(const structure *t, const litryn_native_scene *s,
                                            const litryn_native_semantic_lists *semantic,
                                            const size_t *part, const litryn_text_svg_graphic *g)
{
    if (!g->figure || g->figure_line == SIZE_MAX || g->figure_text >= s->children.length)
    {
        return SIZE_MAX;
    }
    const size_t tag = local_tag(t, s, semantic, g->figure_text, g->figure_line);
    if (!g->in_text || tag == SIZE_MAX)
    {
        return tag;
    }
    const size_t display = part ? part[g->figure_text] : g->figure_text;
    const litryn_text_svg_span *spans = t->spans.data;
    size_t low = 0;
    for (size_t high = t->spans.length; low < high;)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_text_svg_span *x = &spans[middle];
        const bool before = x->display < display ||
                            (x->display == display && x->logical_start < g->in_text_logical);
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    return low < t->spans.length && spans[low].display == display &&
                   spans[low].logical_start == g->in_text_logical &&
                   ((const litryn_text_svg_tag *)t->tags.data)[spans[low].tag].role ==
                       LITRYN_TEXT_SVG_ROLE_FIGURE
               ? spans[low].tag
               : tag;
}

/* Page `page`'s lines: each one's element, and all of them in reading order. Generated continuation
 * changes neither: it is the same story. */
static litryn_result page_read(structure *t, const litryn_native_scene *s,
                               const litryn_native_semantic_lists *semantic,
                               const litryn_page_rows *rows, const litryn_native_scene_pages *w,
                               size_t page, litryn_vector *reads)
{
    const litryn_native_scene_run *runs = s->runs.data;
    const child *children = s->children.data;
    const litryn_page_lines *on = &rows->pages[page];
    litryn_vector_clear(reads);
    for (size_t h = 0; h < on->run_count; ++h)
    {
        const litryn_native_scene_run *run = &runs[(size_t)(on->runs - rows->runs) + h];
        const size_t story = run->owner.story;
        for (size_t i = 0; i < run->count; ++i)
        {
            const size_t local = run->owner.local + i;
            const read_line line = {
                t->rank[story],
                litryn_text_display_line_composition_line(&children[story].display, local),
                litryn_native_scene_line_here(w, rows, page, run->first_line + i)};
            REQUIRE(line.line < t->line_tags.length);
            ((size_t *)t->line_tags.data)[line.line] = local_tag(t, s, semantic, story, local);
            TRY(litryn_vector_push(reads, &line, sizeof(line)));
        }
    }
    read_line *lines = reads->data;
    if (reads->length)
    {
        qsort(lines, reads->length, sizeof(*lines), by_reading);
    }
    for (size_t i = 0; i < reads->length; ++i)
    {
        TRY(litryn_vector_append(&t->logical, &lines[i].line, 1));
    }
    return LITRYN_OK;
}

/* Where line `local` of story `story`, which stands on page `page`, is among those of the pages:
 * SIZE_MAX for elsewhere, or painted nowhere. */
static size_t line_among(const litryn_native_scene *s, const litryn_page_rows *rows,
                         const litryn_native_scene_pages *w, size_t page, size_t story,
                         size_t local)
{
    const size_t line = page < rows->page_count && w->slot[page]
                            ? litryn_native_scene_shown_line(s, story, local)
                            : SIZE_MAX;
    return line == SIZE_MAX ? SIZE_MAX : litryn_native_scene_line_here(w, rows, page, line);
}

/* The pages' pictures, the elements after the texts', and the boxes and places on them. */
static litryn_result places_read(structure *t, const litryn_native_scene *s, size_t room,
                                 const litryn_page_rows *rows, const litryn_native_scene_pages *w)
{
    const litryn_text_svg_tag *pictures = s->page_pictures.data;
    const size_t picture_count = s->page_pictures.length;
    size_t from = 0; /* They stand in the order of their pages. */
    while (from < picture_count && (!w->count || pictures[from].line < w->pages[0]))
    {
        ++from;
    }
    size_t end = from;
    while (end < picture_count && w->count && pictures[end].line <= w->pages[w->count - 1])
    {
        ++end;
    }
    t->pictures_before = from;
    TRY(more(t, &t->tags, end - from, room));
    TRY(end > from ? litryn_vector_append(&t->tags, pictures + from, end - from) : LITRYN_OK);
    litryn_text_svg_tag *tags = t->tags.data;
    const boxed_tag *boxes = t->boxes.data;
    for (size_t k = 0; k < t->boxes.length; ++k)
    {
        tags[boxes[k].tag].line =
            line_among(s, rows, w, boxes[k].page, boxes[k].story, boxes[k].local);
    }
    const named_place *all = t->destinations.data;
    TRY(more(t, &t->places, t->destinations.length, room));
    for (size_t k = 0; k < t->destinations.length; ++k)
    {
        litryn_text_svg_destination d = all[k].to;
        const bool point = all[k].local == SIZE_MAX;
        d.line = point ? SIZE_MAX : line_among(s, rows, w, d.page, all[k].story, all[k].local);
        if (point ? d.page < rows->page_count && w->slot[d.page] : d.line != SIZE_MAX)
        {
            TRY(litryn_vector_append(&t->places, &d, 1));
        }
    }
    return LITRYN_OK;
}

/* The writer's view of the lists, wherever they stand now. */
static void structure_set(structure *t)
{
    t->structure.logical = t->logical.data;
    t->structure.line_tags = t->line_tags.data;
    t->structure.links = t->links.data;
    t->structure.link_count = t->links.length;
    t->structure.formulas = t->formulas.data;
    t->structure.formula_count = t->formulas.length;
    t->structure.spans = t->spans.data;
    t->structure.span_count = t->spans.length;
    t->structure.destinations = t->places.data;
    t->structure.destination_count = t->places.length;
    t->structure.tags = t->tags.data;
    t->structure.tag_count = t->tags.length;
    t->structure.page_pictures = t->tags.length - t->document_tags;
}

litryn_result litryn_native_scene_structure_pages(structure *t, const litryn_native_scene *s,
                                                  size_t room,
                                                  const litryn_native_semantic_lists *semantic,
                                                  const size_t *part, const litryn_page_rows *rows,
                                                  const litryn_native_scene_pages *w)
{
    REQUIRE(t && s && rows && w && (!s->children.length || semantic) &&
            t->children == s->children.length);
    t->tags.length = t->document_tags;
    litryn_vector_clear(&t->logical);
    litryn_vector_clear(&t->line_tags);
    litryn_vector_clear(&t->places);
    TRY(texts_read(t, s, room, semantic, part));
    TRY(boxes_read(t, s, room, semantic, part));
    TRY(more(t, &t->logical, w->lines, room));
    TRY(more(t, &t->line_tags, w->lines, room));
    const size_t none = SIZE_MAX;
    for (size_t i = 0; i < w->lines; ++i)
    {
        TRY(litryn_vector_append(&t->line_tags, &none, 1));
    }
    litryn_vector reads;
    TRY(litryn_vector_init(&reads, t->allocator, sizeof(read_line), _Alignof(read_line)));
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < w->count; ++k)
    {
        r = page_read(t, s, semantic, rows, w, w->pages[k], &reads);
    }
    litryn_vector_destroy(&reads);
    TRY(r);
    REQUIRE(t->logical.length == w->lines);
    TRY(places_read(t, s, room, rows, w));
    structure_set(t);
    return LITRYN_OK;
}

litryn_result litryn_native_scene_structure_texts(structure *t, const litryn_native_scene *s,
                                                  size_t room,
                                                  const litryn_native_semantic_lists *semantic)
{
    REQUIRE(t && s && (!s->children.length || semantic) && t->children == s->children.length);
    t->tags.length = t->document_tags;
    litryn_vector_clear(&t->logical);
    litryn_vector_clear(&t->line_tags);
    litryn_vector_clear(&t->places);
    TRY(texts_read(t, s, room, semantic, NULL));
    const named_place *all = t->destinations.data;
    TRY(more(t, &t->places, t->destinations.length, room));
    TRY(more(t, &t->line_tags, t->destinations.length, room));
    for (size_t k = 0; k < t->destinations.length; ++k)
    {
        if (all[k].to.page == SIZE_MAX)
        {
            continue;
        }
        const size_t story = all[k].story;
        const size_t lines = all[k].local != SIZE_MAX && story < s->single_story_count
                                 ? semantic[story].line_tags.length
                                 : 0;
        size_t tag = SIZE_MAX;
        for (size_t local = all[k].local; tag == SIZE_MAX && local < lines; ++local)
        {
            tag = local_tag(t, s, semantic, story, local);
        }
        litryn_text_svg_destination d = all[k].to;
        d.line = t->places.length;
        TRY(litryn_vector_append(&t->places, &d, 1));
        TRY(litryn_vector_append(&t->line_tags, &tag, 1));
    }
    structure_set(t);
    return LITRYN_OK;
}

litryn_result litryn_native_scene_structure_renumber(structure *t, size_t room,
                                                     const size_t *line_map, size_t total)
{
    const size_t lines = t->line_tags.length;
    REQUIRE(line_map && total >= lines && t->logical.length == lines);
    TRY(more(t, &t->logical, total - lines, room));
    TRY(more(t, &t->line_tags, total - lines, room));
    size_t *logical = t->logical.data;
    for (size_t i = 0; i < lines; ++i)
    {
        logical[i] = line_map[logical[i]];
    }
    const size_t none = SIZE_MAX;
    for (size_t i = lines; i < total; ++i)
    {
        TRY(litryn_vector_append(&t->line_tags, &none, 1));
    }
    size_t *tags = t->line_tags.data;
    for (size_t i = lines; i-- > 0;)
    {
        tags[line_map[i]] = tags[i];
    }
    size_t at = 0;
    for (size_t k = 0; k < total; ++k)
    {
        if (at < lines && line_map[at] == k)
        {
            ++at;
            continue;
        }
        tags[k] = SIZE_MAX;
        TRY(litryn_vector_append(&t->logical, &k, 1));
    }
    REQUIRE(t->logical.length == total);
    litryn_text_svg_tag *elements = t->tags.data;
    const boxed_tag *boxes = t->boxes.data;
    for (size_t k = 0; k < t->boxes.length; ++k)
    {
        size_t *line = &elements[boxes[k].tag].line;
        *line = *line == SIZE_MAX ? SIZE_MAX : line_map[*line];
    }
    litryn_text_svg_destination *places = t->places.data;
    for (size_t k = 0; k < t->places.length; ++k)
    {
        places[k].line = places[k].line == SIZE_MAX ? SIZE_MAX : line_map[places[k].line];
    }
    structure_set(t);
    return LITRYN_OK;
}
