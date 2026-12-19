#include "live_session_internal.h"

static litryn_i64 story_shift(const litryn_live_session *s, size_t story)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return story == SIZE_MAX ? 0 : litryn_native_publication_story_shift(s->good.complete, story);
#else
    (void)s;
    (void)story;
    return 0;
#endif
}

litryn_result litryn_live_stop_by_source(litryn_live_session *s, size_t position,
                                         litryn_authored_edit_affinity affinity, size_t *stop,
                                         size_t *pending, size_t *matches, bool *known,
                                         size_t *walked)
{
    *stop = SIZE_MAX;
    *pending = SIZE_MAX;
    *matches = 0;
    *known = false;
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_result r = LITRYN_OK;
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    size_t stories = 1;
    litryn_inspection_identity identity = {0};
    if (scene)
    {
        litryn_native_scene_view view;
        litryn_native_edit_view whole;
        r = litryn_native_scene_get(scene, &view);
        if (r != LITRYN_OK)
        {
            return r;
        }
        r = litryn_native_edit_get(s->good.info.interaction, &whole);
        if (r != LITRYN_OK)
        {
            return r;
        }
        stories = view.story_count;
        identity = whole.identity;
    }
    for (size_t story = 0; story < stories; ++story)
    {
        const litryn_native_presentation *owner = &s->good.native;
        if (scene)
        {
            r = litryn_native_scene_child(scene, story, &owner);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        litryn_text_display_view d;
        if (!owner->frame ||
            litryn_text_display_get(litryn_render_frame_display(owner->frame), &d) != LITRYN_OK)
        {
            continue;
        }
        if (!d.source_index || !d.composition)
        {
            return LITRYN_OK;
        }
        const litryn_text_itemization_view items = litryn_text_source_index_view(d.source_index);
        const litryn_i64 shift = story_shift(s, scene ? story : SIZE_MAX);
        size_t logical = 0;
        const bool placed =
            litryn_text_source_position(&items, position - (size_t)shift, &logical, walked);
        size_t read = 0;
        if (s->policy.native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY &&
            (litryn_text_source_position_read_all(&items, position - (size_t)shift, &read) !=
                 placed ||
             (placed && read != logical)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!placed)
        {
            /* A place no written mapping holds (an empty field's): read every stop. */
            return LITRYN_OK;
        }
        /* The composition lines holding it: from the first whose end reaches it. */
        const litryn_line_compose_view *c = d.composition;
        size_t lo = 0, hi = c->line_count;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            ++*walked;
            const litryn_line_compose_line m = litryn_line_compose_line_at(c, mid);
            if (m.logical_start + m.logical_length < logical)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        const litryn_native_edit *index = owner->interaction.geometry;
        litryn_native_edit_view geometry;
        r = litryn_native_edit_get(index, &geometry);
        if (r != LITRYN_OK)
        {
            return r;
        }
        litryn_native_edit_source_reader reader = {.capture = &owner->interaction};
        for (size_t k = lo;
             k < c->line_count && litryn_line_compose_line_at(c, k).logical_start <= logical; ++k)
        {
            ++*walked;
            size_t page = 0, line = 0;
            if (!litryn_text_display_composition_page(&d, LITRYN_PAGE_FLOW_TEXT, k, &page, &line,
                                                      walked) &&
                !litryn_text_display_composition_page(&d, LITRYN_PAGE_FLOW_NOTES, k, &page, &line,
                                                      walked))
            {
                continue; /* Overset. */
            }
            if (!litryn_text_display_page_exact(&d, page))
            {
                *pending = page;
                continue;
            }
            /* Its display line's cells: the page's cells follow its lines, so the first of the
             * line's is found by halving. */
            size_t first = 0, count = 0;
            litryn_native_edit_page_cells(index, page, &first, &count, walked);
            litryn_native_edit_reader cells = {.index = index};
            litryn_native_edit_cell cell;
            size_t from = first, to = first + count;
            while (from < to)
            {
                const size_t mid = from + (to - from) / 2;
                ++*walked;
                r = litryn_native_edit_read(&cells, mid, &cell);
                if (r != LITRYN_OK)
                {
                    return r;
                }
                if (cell.line < line)
                {
                    from = mid + 1;
                }
                else
                {
                    to = mid;
                }
            }
            for (size_t i = from * 2; i < (first + count) * 2; ++i)
            {
                ++*walked;
                litryn_native_edit_stop checked;
                litryn_native_edit_source source;
                r = litryn_native_edit_read(&cells, i / 2, &cell);
                if (r != LITRYN_OK)
                {
                    return r;
                }
                if (cell.line != line)
                {
                    break;
                }
                if (cell.suppressed ||
                    litryn_native_edit_stop_get(index, geometry.identity, i, &checked) != LITRYN_OK)
                {
                    continue;
                }
                r = litryn_native_edit_source_read(&reader, i, &source);
                if (r != LITRYN_OK)
                {
                    return r;
                }
                if (source.position == SIZE_MAX || source.position + (size_t)shift != position ||
                    source.affinity != affinity)
                {
                    continue;
                }
                size_t global = i;
                if (scene)
                {
                    r = litryn_native_scene_locate_stop(
                        scene, identity, (litryn_native_scene_ref){story, i}, &global);
                    if (r != LITRYN_OK)
                    {
                        return r;
                    }
                }
                ++*matches;
                *stop = global;
            }
        }
    }
    *known = true;
#else
    (void)s;
    (void)position;
    (void)affinity;
#endif
    return LITRYN_OK;
}

litryn_result litryn_live_stops_by_walk(litryn_live_session *s, const litryn_native_scene *scene,
                                        const litryn_native_edit *interaction,
                                        const litryn_native_edit_view *view,
                                        const size_t positions[2],
                                        const litryn_authored_edit_affinity affinities[2],
                                        size_t matches[2], size_t stops[2])
{
    const litryn_native_edit_view geometry = *view;
    litryn_result r = LITRYN_OK;
    litryn_native_edit_reader cells = {.index = interaction};
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (cell.suppressed)
        {
            continue;
        }
        const litryn_native_presentation *owner = &s->good.native;
        size_t local = i;
        size_t scene_story = SIZE_MAX;
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(interaction, geometry.identity, i, &stop) != LITRYN_OK)
        {
            continue;
        }
        if (scene)
        {
            litryn_native_scene_ref ref;
            r = litryn_native_scene_stop(scene, geometry.identity, i, &ref);
            if (r == LITRYN_OK)
            {
                r = litryn_native_scene_child(scene, ref.story, &owner);
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            local = ref.local;
            scene_story = ref.story;
        }
        litryn_native_edit_source_reader reader = {.capture = &owner->interaction};
        litryn_native_edit_source source;
        r = litryn_native_edit_source_read(&reader, local, &source);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (source.position == SIZE_MAX)
        {
            continue;
        }
        /* A retained story's stops are where its bytes were; only the distance moved. */
        const size_t position = source.position + (size_t)story_shift(s, scene_story);
        for (size_t side = 0; side < 2; ++side)
        {
            if (position == positions[side] && source.affinity == affinities[side])
            {
                ++matches[side];
                stops[side] = i;
            }
        }
    }
    return LITRYN_OK;
}
