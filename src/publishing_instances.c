/* Resolve page instances of artwork text and build their stories and frames. */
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

/* Only a text place can change the placement inputs within a selector
 * cycle. Probe one cycle. If it produced any text, emit the remaining
 * instances in page order, each with its own host and resolved geometry.
 * Verification visits every page even after an empty cycle. */
static litryn_result instance_runs(collector *c, const place_key *keys, size_t count)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_page *pages = m->pages.data;
    const bool verify = c->derive && c->derive->verify;
    size_t next = 0;
    for (size_t i = 0; i < m->pages.length; i += pages[i].run.period)
    {
        const litryn_publishing_page_run *r = &pages[i].run;
        const size_t end = r->first + r->count;
        for (size_t first = r->first; first < end;)
        {
            const size_t event = next < count ? keys[next].page : SIZE_MAX;
            if (event < first)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t length = litryn_publish_page_cycle(m, r, first, event);
            const size_t before = m->instances.length;
            for (size_t n = 0; n < length; ++n)
            {
                if (n == r->period && !verify && m->instances.length == before)
                {
                    break;
                }
                TRY(placement_instances(c, first + n, keys, count, &next));
            }
            first += length;
        }
    }
    return next == count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* One text row for each text frame of each artwork used on each page, by a use or a decoration,
 * or written in text and placed there, in page order. */
litryn_result litryn_publish_page_instances(collector *c)
{
    litryn_publishing *m = c->model;
    if (!m->placements.length)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_text_place *places = m->places.data;
    place_key *keys = NULL;
    const size_t count = m->places.length;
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
    const litryn_result r = instance_runs(c, keys, count);
    if (keys)
    {
        litryn_deallocate(m->allocator, keys, count * sizeof(*keys), _Alignof(place_key));
    }
    return r;
}

/* Native child rows share the source-derived graph and existing composition owner.
 * Instance association is explicit; source-object mutation APIs refuse these rows.
 * Their display IDs contain a separator that cannot occur in an authored ID. */
litryn_result litryn_publish_instance_rows(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_instance *instances = m->instances.data;
    const litryn_publishing_placement *placements = m->placements.data;
    for (size_t i = 0; i < m->instances.length; ++i)
    {
        litryn_publishing_instance *instance = instances + i;
        const litryn_publishing_furniture *item = &instance->resolved;
        litryn_publishing_story story = {.id = "",
                                         .text_style = "",
                                         .wrapper_style = "",
                                         .body = item->body,
                                         .whole = item->whole,
                                         .instance = i + 1,
                                         .sequence = SIZE_MAX,
                                         .first_frame = litryn_publish_frame_count(m)};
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
        for (size_t k = 0; placed->use && k < m->placements.length &&
                           (instance->in_text || k <= instance->placement);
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
        const char *parts[] = {"@",     litryn_publishing_page_at(m, instance->page).id,
                               "/",     placed->artwork_id,
                               digits,  "/",
                               item->id};
        TRY(litryn_publish_held_join(m, parts, 7, &story.id));
        /* Written in text, its place is the use's in its line, not a node of the page: no wrap
         * reaches it, as none reaches the object it stands in. */
        litryn_publishing_frame frame = {.own_id = "",
                                         .own_page_id = "",
                                         .story_id = "",
                                         .next_id = "",
                                         .shape_id = "",
                                         .own_page = instance->page,
                                         .story = m->stories.length,
                                         .own_next = SIZE_MAX,
                                         .columns = 1,
                                         .node =
                                             instance->placement == SIZE_MAX || instance->in_text
                                                 ? SIZE_MAX
                                                 : placements[instance->placement].node,
                                         .instance = i + 1,
                                         .wrap_ignore = instance->in_text,
                                         .vertical_align = item->vertical_align,
                                         .align_value = item->align_value,
                                         .own_origin = item->whole};
        frame.own_id = frame.story_id = story.id;
        frame.own_page_id = litryn_publishing_page_at(m, instance->page).id;
        for (size_t field = 0; field < LITRYN_PUBLISHING_FRAME_LENGTHS; ++field)
        {
            frame.lengths[field] = field < 4 ? item->lengths[field]
                                             : (litryn_quantity_length){.absolute = {0, 1, false},
                                                                        .em = {0, 1, false}};
        }
        if (item->outline.shaped)
        {
            litryn_publish_outline_to(&item->outline, &frame); /* Its shape or path. */
        }
        instance->story = m->stories.length;
        if (litryn_publish_frame_count(m) == SIZE_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        instance->frame = litryn_publish_frame_count(m);
        TRY(litryn_vector_append(&m->stories, &story, 1));
        TRY(litryn_vector_append(&m->frames, &frame, 1));
    }
    return LITRYN_OK;
}
