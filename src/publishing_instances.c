/* The texts artworks repeat: a row for each on the pages alike that show it, the numbers of its
 * copies there, and the row's story and frame. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One text row for each text frame of the artwork placement `p` places on this page: on the page
 * itself (`place` SIZE_MAX), or written in text at kept place `place` (litryn_publish_text_places).
 */
static litryn_result placement_rows(collector *c, size_t page, size_t p, size_t place)
{
    litryn_publishing *model = c->model;
    const litryn_publishing_placement *row =
        (const litryn_publishing_placement *)model->placements.data + p;
    const litryn_publishing_node *nodes = model->nodes.data;
    const litryn_publishing_owner *art =
        (const litryn_publishing_owner *)model->owners.data + row->artwork;
    const litryn_publishing_placement_override *locals = model->placement_overrides.data;
    const litryn_publishing_text_place *places = model->places.data;
    for (size_t at = art->first; at < art->end; ++at)
    {
        if (nodes[at].kind != LITRYN_PUBLISHING_NODE_TEXT)
        {
            continue;
        }
        litryn_publishing_instance instance = {
            .page = page,
            .item = nodes[at].object,
            .placement = p,
            .resolved =
                ((const litryn_publishing_furniture *)model->furniture.data)[nodes[at].object],
            .host = SIZE_MAX,
            .matrix = litryn_affine_identity()};
        if (place != SIZE_MAX)
        {
            instance.in_text = true;
            instance.host = places[place].frame;
            instance.matrix = places[place].matrix;
        }
        for (size_t k = row->first_override; k < row->first_override + row->override_count; ++k)
        {
            if (locals[k].target != at ||
                !litryn_publishing_override_on(&locals[k], litryn_publish_page_side(model, page)))
            {
                continue;
            }
            for (size_t field = 0; field < 4; ++field)
            {
                if (locals[k].specified & (1u << field))
                {
                    instance.resolved.lengths[field] = locals[k].lengths[field];
                }
            }
        }
        c->report.origin = instance.resolved.whole;
        if (!litryn_publish_furniture_geometry(&instance.resolved))
        {
            return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
        }
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&model->instances, &instance, 1));
    }
    return LITRYN_OK;
}

/* A kept place's order among a page's text rows (litryn_publish_page_instances): by page, placement
 * and place. */
typedef struct place_key
{
    size_t page, placement, place;
} place_key;

static int place_key_order(const void *a, const void *b)
{
    const place_key *x = a;
    const place_key *y = b;
    if (x->page != y->page)
    {
        return x->page < y->page ? -1 : 1;
    }
    if (x->placement != y->placement)
    {
        return x->placement < y->placement ? -1 : 1;
    }
    return x->place < y->place ? -1 : x->place > y->place;
}

/* One text row for each text frame of each artwork placed on this page, and of each use written in
 * text with a place on it (`keys` from *next on, sorted by place_key_order), in placement order, so
 * a use's rows are found by page, placement and frame (artwork_frame in the scene); a use's
 * places in the order kept. */
static litryn_result placement_instances(collector *c, size_t page, const place_key *keys,
                                         size_t key_count, size_t *next)
{
    litryn_publishing *model = c->model;
    const litryn_publishing_placement *placements = model->placements.data;
    c->report.work.walked = litryn_stage_sum(c->report.work.walked, model->placements.length);
    for (size_t p = 0; p < model->placements.length; ++p)
    {
        if (litryn_publishing_node_on_page(model, placements[p].node, page))
        {
            TRY(placement_rows(c, page, p, SIZE_MAX));
        }
        for (; *next < key_count && keys[*next].page == page && keys[*next].placement == p; ++*next)
        {
            TRY(placement_rows(c, page, p, keys[*next].place));
        }
    }
    return LITRYN_OK;
}

/* The pages that differ from those beside them, in page order: the uses written in text that stand
 * on one (`keys`), and the objects written in text whose wrap reaches the text an artwork repeats
 * (`wraps`, none where every such text is a header's or a footer's, which no wrap reaches). */
typedef struct page_events
{
    const place_key *keys;
    const litryn_publishing_anchor_entry *wraps;
    size_t key_count, key, wrap_count, wrap;
} page_events;

/* The first such page from `page` on, SIZE_MAX for none. */
static size_t next_event(page_events *e, size_t page)
{
    while (e->wrap < e->wrap_count && e->wraps[e->wrap].page < page)
    {
        ++e->wrap;
    }
    const size_t key = e->key < e->key_count ? e->keys[e->key].page : SIZE_MAX;
    const size_t wrap = e->wrap < e->wrap_count ? e->wraps[e->wrap].page : SIZE_MAX;
    return key < wrap ? key : wrap;
}

/* Whether two pages' rows are the same text, set alike. */
static bool same_text(const litryn_publishing_instance *a, const litryn_publishing_instance *b)
{
    bool same = a->item == b->item && a->placement == b->placement && !a->in_text && !b->in_text;
    for (size_t field = 0; same && field < 4; ++field)
    {
        same = same_length(a->resolved.lengths[field], b->resolved.lengths[field]);
    }
    return same;
}

/* The rows a page would have, which must be its sample's. */
static litryn_result check_texts(collector *c, size_t page,
                                 const litryn_publishing_page_binding *sample, page_events *events)
{
    litryn_vector *rows = &c->model->instances;
    const size_t first = rows->length;
    TRY(placement_instances(c, page, events->keys, events->key_count, &events->key));
    const litryn_publishing_instance *made = rows->data;
    bool same = rows->length - first == sample->instance_count;
    for (size_t k = 0; same && k < sample->instance_count; ++k)
    {
        same = same_text(made + first + k, made + sample->first_instance + k);
    }
    rows->length = first;
    return same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The texts artworks repeat on the pages of `span`: a row for each on its first page of each side,
 * and those pages' copies, numbered on from the last span's. */
static litryn_result span_texts(collector *c, size_t period, litryn_publishing_layer_run *span,
                                page_events *events)
{
    litryn_publishing *m = c->model;
    const size_t samples = span->count < period ? span->count : period;
    const size_t first = m->instances.length;
    for (size_t n = 0; n < samples; ++n)
    {
        litryn_publishing_page_binding *b = span->binding + n;
        b->first_instance = m->instances.length;
        b->first_copy = m->copy_count + (m->instances.length - first);
        TRY(placement_instances(c, span->first + n, events->keys, events->key_count, &events->key));
        b->instance_count = m->instances.length - b->first_instance;
    }
    for (size_t n = samples; c->derive && c->derive->verify && n < span->count; ++n)
    {
        TRY(check_texts(c, span->first + n, span->binding + n % samples, events));
    }
    span->copies = m->instances.length - first;
    if (!span->copies)
    {
        return LITRYN_OK;
    }
    const size_t cycles = span->count / samples;
    const size_t rest = span->count % samples ? span->binding[0].instance_count : 0;
    if (cycles > (SIZE_MAX - rest) / span->copies)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_publishing_copy_run run = {.copy = m->copy_count,
                                            .count = cycles * span->copies + rest,
                                            .page = span->first,
                                            .period = samples,
                                            .instance = first,
                                            .instances = span->copies};
    /* Each has a story and a frame of its own number. */
    if (run.count > SIZE_MAX - litryn_publish_frame_count(m) ||
        run.count > SIZE_MAX - litryn_publish_story_count(m))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_append(&m->copy_runs, &run, 1));
    m->copy_count += run.count;
    return LITRYN_OK;
}

/* The pages of each run in spans of pages alike (litryn_publishing_layer_run). The first belongs to
 * the page definition; only a first-page selector or an event can interrupt its cycle. */
static litryn_result page_spans(collector *c, page_events *events)
{
    litryn_publishing *m = c->model;
    litryn_publishing_page *pages = m->pages.data;
    for (size_t i = 0; i < m->pages.length; i += pages[i].run.period)
    {
        litryn_publishing_page_run *r = &pages[i].run;
        r->further = m->layer_runs.length;
        for (size_t k = 0; k < r->count;)
        {
            litryn_publishing_layer_run *span = &r->layers;
            if (k)
            {
                const litryn_publishing_layer_run next = {.first = r->first + k,
                                                          .count = r->count - k};
                TRY(litryn_vector_append(&m->layer_runs, &next, 1));
                span = (litryn_publishing_layer_run *)m->layer_runs.data + m->layer_runs.length - 1;
                ++r->further_count;
            }
            const size_t event = next_event(events, span->first);
            if (event < span->first)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            span->count = litryn_publish_page_cycle(m, r, span->first, event);
            TRY(span_texts(c, r->period, span, events));
            k += span->count;
        }
    }
    return events->key == events->key_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The texts of artworks used on each page, by a use or a decoration, or written in text and placed
 * there, in page order: a row for each on pages alike, and how many copies those pages hold. */
litryn_result litryn_publish_page_instances(collector *c)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_text_place *places = m->places.data;
    place_key *keys = NULL;
    const size_t count = m->placements.length ? m->places.length : 0;
    if (count > SIZE_MAX / sizeof(*keys))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_allocate(m->allocator, count * sizeof(*keys), _Alignof(place_key),
                            (void **)&keys));
        for (size_t k = 0; k < count; ++k)
        {
            keys[k] = (place_key){places[k].page, places[k].placement, k};
        }
        qsort(keys, count, sizeof(*keys), place_key_order);
    }
    page_events events = {.keys = keys, .key_count = count, .wraps = m->anchor_pages.data};
    const litryn_publishing_furniture *items = m->furniture.data;
    for (size_t k = 0; k < m->furniture.length && !events.wrap_count; ++k)
    {
        events.wrap_count = items[k].margin_text ? 0 : m->anchor_pages.length;
    }
    const litryn_result r = page_spans(c, &events);
    if (keys)
    {
        litryn_deallocate(m->allocator, keys, count * sizeof(*keys), _Alignof(place_key));
    }
    return r;
}

/* The story and the frame of repeated text `i`, whose first copy is number `copy`. */
static litryn_result instance_row(collector *c, size_t i, size_t copy)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_instance *instances = m->instances.data;
    const litryn_publishing_placement *placements = m->placements.data;
    const litryn_publishing_instance *instance = instances + i;
    const litryn_publishing_furniture *item = &instance->resolved;
    litryn_publishing_story story = {.id = "",
                                     .text_style = "",
                                     .wrapper_style = "",
                                     .body = item->body,
                                     .whole = item->whole,
                                     .instance = i + 1,
                                     .sequence = SIZE_MAX,
                                     .first_frame =
                                         m->source_frame_count + m->generated_frame_count + copy};
    story.composition = litryn_authored_handle_null();
    story.text_wrapper = litryn_authored_handle_null();
    story.text_style_node = item->text_style;
    story.margin_text = item->margin_text;
    story.notes = m->document_notes;
    /* A decoration's text is `@page/artwork/item`; a use, which has no id, is the k-th use of
     * its artwork on its page, `@page/artwork:k/item`: those in its tree first, then each
     * place of one written in text there, in row order. */
    const litryn_publishing_placement *placed = placements + instance->placement;
    size_t ordinal = 0;
    for (size_t k = 0;
         placed->use && k < m->placements.length && (instance->in_text || k <= instance->placement);
         ++k)
    {
        ordinal += placements[k].use && !strcmp(placements[k].artwork_id, placed->artwork_id) &&
                   litryn_publishing_node_on_page(m, placements[k].node, instance->page);
    }
    /* The same frame of the artwork, whichever instance of it a use's inputs draw. */
    for (size_t k = 0; instance->in_text && k <= i; ++k)
    {
        ordinal += instances[k].in_text && instances[k].page == instance->page &&
                   !strcmp(instances[k].resolved.id, item->id) &&
                   !strcmp(placements[instances[k].placement].artwork_id, placed->artwork_id);
    }
    char digits[24] = "";
    if (placed->use)
    {
        snprintf(digits, sizeof(digits), ":%zu", ordinal);
    }
    const char *parts[] = {"/", placed->artwork_id, digits, "/", item->id};
    TRY(litryn_publish_held_join(m, parts, 5, &story.id));
    /* Written in text, its place is the use's in its line, not a node of the page: no wrap
     * reaches it, as none reaches the object it stands in. None reaches a header or footer
     * either, which stands where its page's margins put it. */
    litryn_publishing_frame frame = {.own_id = "",
                                     .own_page_id = "",
                                     .story_id = "",
                                     .next_id = "",
                                     .shape_id = "",
                                     .own_page = instance->page,
                                     .story = m->stories.length,
                                     .own_next = SIZE_MAX,
                                     .columns = 1,
                                     .node = instance->placement == SIZE_MAX || instance->in_text
                                                 ? SIZE_MAX
                                                 : placements[instance->placement].node,
                                     .instance = i + 1,
                                     .wrap_ignore = instance->in_text || item->margin_text,
                                     .vertical_align = item->vertical_align,
                                     .align_value = item->align_value,
                                     .own_origin = item->whole};
    frame.own_id = frame.story_id = story.id;
    for (size_t field = 0; field < LITRYN_PUBLISHING_FRAME_LENGTHS; ++field)
    {
        frame.lengths[field] =
            field < 4 ? item->lengths[field]
                      : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
    if (item->outline.shaped)
    {
        litryn_publish_outline_to(&item->outline, &frame); /* Its shape or path. */
    }
    TRY(litryn_vector_append(&m->stories, &story, 1));
    return litryn_vector_append(&m->frames, &frame, 1);
}

/* The rows of the repeated texts follow the written stories and frames in the same order. */
litryn_result litryn_publish_instance_rows(collector *c)
{
    const litryn_publishing_copy_run *runs = c->model->copy_runs.data;
    for (size_t i = 0; i < c->model->copy_runs.length; ++i)
    {
        for (size_t k = 0; k < runs[i].instances; ++k)
        {
            TRY(instance_row(c, runs[i].instance + k, runs[i].copy + k));
        }
    }
    return LITRYN_OK;
}
