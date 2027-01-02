#include "live_session_internal.h"
#include <stdlib.h>

static litryn_i64 story_shift(const litryn_live_session *s, size_t story)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return story == SIZE_MAX ? 0
                             : litryn_native_publication_story_moved(s->good.complete, story).by;
#else
    (void)s;
    (void)story;
    return 0;
#endif
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* What a search for one position's stops reads in one story. */
typedef struct stop_search
{
    const litryn_native_edit *index;
    litryn_native_edit_view geometry;
    litryn_native_edit_source_reader reader;
    const litryn_native_scene *scene;
    const litryn_text_stand *stand; /* The story's in the scene; NULL without one. */
    litryn_inspection_identity identity;
    size_t story, position;
    litryn_i64 shift;
    litryn_authored_edit_affinity affinity;
} stop_search;

/* The page shown as the publication's that is the story's page `page`. */
static size_t shown_page(const stop_search *q, size_t page)
{
    return q->stand ? litryn_text_stand_page(q->stand, (litryn_text_page){page}) : page;
}

/* The stops of cells [from, to) (of display line `line` alone, SIZE_MAX: of any) whose source is
 * the position with the affinity: *matches counts them, the last in *stop (global). */
static litryn_result search_cells(stop_search *q, size_t from, size_t to, size_t line, size_t *stop,
                                  size_t *matches, size_t *walked)
{
    litryn_native_edit_reader cells = {.index = q->index};
    for (size_t i = from * 2; i < to * 2; ++i)
    {
        ++*walked;
        litryn_native_edit_cell cell;
        litryn_native_edit_stop checked;
        litryn_native_edit_source source;
        litryn_result r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (line != SIZE_MAX && cell.line != line)
        {
            break;
        }
        if (cell.suppressed ||
            litryn_native_edit_stop_get(q->index, q->geometry.identity, i, &checked) != LITRYN_OK)
        {
            continue;
        }
        r = litryn_native_edit_source_read(&q->reader, i, &source);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (source.position == SIZE_MAX || source.position + (size_t)q->shift != q->position ||
            source.affinity != q->affinity)
        {
            continue;
        }
        size_t global = i;
        if (q->scene)
        {
            r = litryn_native_scene_locate_stop(q->scene, q->identity,
                                                (litryn_native_scene_ref){q->story, i}, &global);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        ++*matches;
        *stop = global;
    }
    return LITRYN_OK;
}

/* Whether composition line `k` is all of a paragraph that holds no text, a blank line's or an empty
 * one's: only places no written mapping holds stand on it. One a line ending begins or ends within
 * its paragraph, as an empty line of a listing, holds places of that line ending. */
static bool textless(const litryn_line_compose_view *c, size_t k)
{
    const litryn_line_compose_line line = litryn_line_compose_line_at(c, k);
    return !line.logical_length &&
           (!k || litryn_line_compose_line_at(c, k - 1).paragraph != line.paragraph) &&
           (k + 1 >= c->line_count ||
            litryn_line_compose_line_at(c, k + 1).paragraph != line.paragraph);
}

/* The first composition line whose end reaches logical position `logical`. */
static size_t line_reaching(const litryn_line_compose_view *c, size_t logical, size_t *walked)
{
    size_t lo = 0;
    size_t hi = c->line_count;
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
    return lo;
}

/* The last composition line starting at or before logical position `logical` (0 for none): the
 * one before the first starting past it, which is found by halving, first galloping from line
 * `from` where one is given (SIZE_MAX for none), a line near it. */
static size_t line_starting(const litryn_line_compose_view *c, size_t logical, size_t from,
                            size_t *walked)
{
    size_t lo = 0;
    size_t hi = c->line_count;
    if (from < c->line_count)
    {
        ++*walked;
        const bool past = litryn_line_compose_line_at(c, from).logical_start > logical;
        lo = past ? 0 : from + 1;
        hi = past ? from : hi;
        for (size_t step = 1; lo < hi; step *= 2)
        {
            const size_t k =
                past ? (hi > step ? hi - step : lo) : (lo + step - 1 < hi ? lo + step - 1 : hi - 1);
            ++*walked;
            if ((litryn_line_compose_line_at(c, k).logical_start > logical) != past)
            {
                lo = past ? k + 1 : lo;
                hi = past ? hi : k;
                break;
            }
            lo = past ? lo : k + 1;
            hi = past ? k : hi;
        }
    }
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        ++*walked;
        if (litryn_line_compose_line_at(c, mid).logical_start <= logical)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo ? lo - 1 : 0;
}

/* Display line `line` of `page`: the first of its cells, *from, and the end of the page's, *end.
 * The page's cells follow its lines, so the line's first is found by halving. */
static litryn_result line_cells(const litryn_native_edit *index, size_t page, size_t line,
                                size_t *from, size_t *end, size_t *walked)
{
    size_t first = 0;
    size_t count = 0;
    litryn_native_edit_page_cells(index, page, &first, &count, walked);
    litryn_native_edit_reader cells = {.index = index};
    size_t lo = first;
    size_t hi = first + count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        ++*walked;
        litryn_native_edit_cell cell;
        const litryn_result r = litryn_native_edit_read(&cells, mid, &cell);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (cell.line < line)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    *from = lo;
    *end = first + count;
    return LITRYN_OK;
}

/* The source position of the first stop of `page`'s cells (SIZE_MAX for none). */
static litryn_result page_first_source(stop_search *q, size_t page, size_t *at, size_t *walked)
{
    *at = SIZE_MAX;
    size_t first = 0;
    size_t count = 0;
    litryn_native_edit_page_cells(q->index, page, &first, &count, walked);
    litryn_native_edit_reader cells = {.index = q->index};
    litryn_result r = LITRYN_OK;
    for (size_t i = first * 2; r == LITRYN_OK && *at == SIZE_MAX && i < (first + count) * 2; ++i)
    {
        ++*walked;
        litryn_native_edit_cell cell;
        litryn_native_edit_stop checked;
        litryn_native_edit_source source;
        r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (r != LITRYN_OK || cell.suppressed ||
            litryn_native_edit_stop_get(q->index, q->geometry.identity, i, &checked) != LITRYN_OK)
        {
            continue;
        }
        r = litryn_native_edit_source_read(&q->reader, i, &source);
        *at = r == LITRYN_OK && source.position != SIZE_MAX ? source.position + (size_t)q->shift
                                                            : SIZE_MAX;
    }
    return r;
}

/* Of pages [*from, *to], the last whose first stop is at or before `position`, found by halving:
 * the page a place between the text before it and the text after it stands on, their stops in
 * source order. Left whole where a page halved over is pending. */
static litryn_result page_holding(stop_search *q, const litryn_text_display_view *d,
                                  size_t position, size_t *from, size_t *to, size_t *walked)
{
    size_t lo = *from + 1;
    size_t hi = *to + 1;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        size_t at = SIZE_MAX;
        if (!litryn_text_display_page_exact(d, mid))
        {
            return LITRYN_OK;
        }
        const litryn_result r = page_first_source(q, mid, &at, walked);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (at != SIZE_MAX && at <= position)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    *from = *to = lo - 1;
    return LITRYN_OK;
}

/* The publication shown: its scene (NULL for one story), its stories and the interaction's
 * identity. */
typedef struct shown_stories
{
    const litryn_native_scene *scene;
    size_t stories;
    litryn_inspection_identity identity;
} shown_stories;

static litryn_result shown_stories_get(litryn_live_session *s, shown_stories *w)
{
    *w = (shown_stories){.scene = snapshot_scene(&s->good), .stories = 1};
    if (!w->scene)
    {
        return LITRYN_OK;
    }
    litryn_native_scene_view view;
    litryn_native_edit_view whole;
    litryn_result r = litryn_native_scene_get(w->scene, &view);
    r = r == LITRYN_OK ? litryn_native_edit_get(s->good.info.interaction, &whole) : r;
    w->stories = view.story_count;
    w->identity = whole.identity;
    return r;
}

/* Story `story`'s display, *d, and a search of its stops, *q: *shown false where it has no
 * display. */
static litryn_result story_search(litryn_live_session *s, const shown_stories *w, size_t story,
                                  stop_search *q, litryn_text_display_view *d, bool *shown)
{
    const litryn_native_presentation *owner = &s->good.native;
    litryn_result r = w->scene ? litryn_native_scene_child(w->scene, story, &owner) : LITRYN_OK;
    *shown = r == LITRYN_OK && owner->frame &&
             litryn_text_display_get(litryn_render_frame_display(owner->frame), d) == LITRYN_OK;
    if (!*shown)
    {
        return r;
    }
    *q = (stop_search){.index = owner->interaction.geometry,
                       .reader = {.capture = &owner->interaction},
                       .scene = w->scene,
                       .stand = w->scene ? litryn_native_scene_stand(w->scene, story) : NULL,
                       .identity = w->identity,
                       .story = story,
                       .shift = story_shift(s, w->scene ? story : SIZE_MAX)};
    return litryn_native_edit_get(q->index, &q->geometry);
}
#endif

litryn_result litryn_live_stop_by_source(litryn_live_session *s, size_t position,
                                         litryn_authored_edit_affinity affinity, size_t *stop,
                                         size_t *pending, size_t *matches, bool *known,
                                         size_t *walked, size_t *searched)
{
    *stop = SIZE_MAX;
    *pending = SIZE_MAX;
    *matches = 0;
    *known = false;
#ifdef LITRYN_TEXT_OPTIMIZER
    shown_stories w;
    litryn_result r = shown_stories_get(s, &w);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* A pending page a place no written mapping holds may stand on, when no story holds its stop
     * on a page that is exact. */
    size_t near_pending = SIZE_MAX;
    for (size_t story = 0; story < w.stories; ++story)
    {
        litryn_text_display_view d;
        stop_search q;
        bool shown = false;
        r = story_search(s, &w, story, &q, &d, &shown);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (!shown)
        {
            continue;
        }
        if (!d.chunks || !d.composition)
        {
            return LITRYN_OK;
        }
        q.position = position;
        q.affinity = affinity;
        const size_t at = position - (size_t)q.shift;
        /* Its place in the text where a written mapping holds it, else the places before it and
         * after it. */
        size_t logical = 0;
        size_t near = 0;
        bool held = false, after = false;
        const bool before =
            litryn_text_source_around(d.chunks, at, &logical, &held, &near, &after, walked);
        const bool placed = before && held;
        size_t read = 0;
        if (s->policy.native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY && placed &&
            (!litryn_text_source_position_read_all(d.chunks, at, &read) || read != logical))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_line_compose_view *c = d.composition;
        if (!placed)
        {
            /* An empty paragraph has its own marker even when every line in the story
             * shares one logical position. Other structural stops lie between the written
             * positions on either side. In both cases check the actual cells. */
            size_t pages[2] = {SIZE_MAX, SIZE_MAX};
            size_t lines[2] = {0, 0};
            size_t line = 0;
            const size_t marker = litryn_text_display_marker_line(d.chunks, c, at, walked);
            if (marker != SIZE_MAX &&
                litryn_text_display_composition_page(&d, marker, &pages[0], &line, walked))
            {
                pages[1] = pages[0];
            }
            else
            {
                if (before)
                {
                    lines[0] = line_reaching(c, logical, walked);
                    if (!litryn_text_display_composition_page(&d, lines[0], &pages[0], &line,
                                                              walked))
                    {
                        pages[0] = SIZE_MAX;
                    }
                }
                if (after)
                {
                    lines[1] = line_starting(c, near, before ? lines[0] : SIZE_MAX, walked);
                    if (lines[1] == lines[0] && pages[0] != SIZE_MAX)
                    {
                        pages[1] = pages[0];
                    }
                    else if (!litryn_text_display_composition_page(&d, lines[1], &pages[1], &line,
                                                                   walked))
                    {
                        pages[1] = SIZE_MAX;
                    }
                }
                if (!before && pages[1] == SIZE_MAX && d.page_count)
                {
                    pages[0] = 0;
                }
                /* The text after it overset, it stands on a page from the one before it to the last
                 * page, or is overset itself. */
                if (after && pages[1] == SIZE_MAX && pages[0] != SIZE_MAX)
                {
                    pages[1] = d.page_count - 1;
                }
            }
            /* The pages from the one before it to the one after it, which hold the text's lines in
             * source order: where they are exact, the last whose first stop is at or before it,
             * found by halving. */
            size_t from = pages[0] != SIZE_MAX ? pages[0] : pages[1];
            size_t to = pages[1] != SIZE_MAX && pages[1] >= from ? pages[1] : from;
            if (from != SIZE_MAX)
            {
                r = page_holding(&q, &d, position, &from, &to, walked);
                if (r != LITRYN_OK)
                {
                    return r;
                }
            }
            for (size_t page = from; page != SIZE_MAX && page <= to; ++page)
            {
                if (!litryn_text_display_page_exact(&d, page))
                {
                    near_pending = near_pending == SIZE_MAX ? shown_page(&q, page) : near_pending;
                    continue;
                }
                size_t first = 0;
                size_t count = 0;
                ++*searched;
                litryn_native_edit_page_cells(q.index, page, &first, &count, walked);
                r = search_cells(&q, first, first + count, SIZE_MAX, stop, matches, walked);
                if (r != LITRYN_OK)
                {
                    return r;
                }
            }
            continue;
        }
        /* The composition lines holding it: from the first whose end reaches it. */
        size_t marker = SIZE_MAX;
        bool looked = false;
        for (size_t k = line_reaching(c, logical, walked);
             k < c->line_count && litryn_line_compose_line_at(c, k).logical_start <= logical; ++k)
        {
            ++*walked;
            size_t page = 0;
            size_t line = 0;
            if (textless(c, k))
            {
                /* In a blank body the first mapped space also starts the empty paragraph.
                 * Other empty paragraphs can stand at this logical position too. */
                if (!looked)
                {
                    marker = litryn_text_display_marker_line(d.chunks, c, at, walked);
                    looked = true;
                }
                if (marker != k)
                {
                    continue;
                }
            }
            if (!litryn_text_display_composition_page(&d, k, &page, &line, walked))
            {
                continue; /* Overset. */
            }
            if (!litryn_text_display_page_exact(&d, page))
            {
                *pending = shown_page(&q, page);
                continue;
            }
            size_t from = 0;
            size_t end = 0;
            ++*searched;
            r = line_cells(q.index, page, line, &from, &end, walked);
            r = r == LITRYN_OK ? search_cells(&q, from, end, line, stop, matches, walked) : r;
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
    }
    if (!*matches && *pending == SIZE_MAX)
    {
        *pending = near_pending;
    }
    *known = true;
#else
    (void)s;
    (void)position;
    (void)affinity;
    (void)searched;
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

#ifdef LITRYN_TEXT_OPTIMIZER
/* The stop of display line `line` of `page` nearest source position `bound` on the outside of a
 * match (global): `up`, the first whose source is at or after it (AFTER_PREVIOUS on a tie), else
 * the line's last; else the last at or before it (BEFORE_NEXT on a tie), else the line's first.
 * SIZE_MAX when the line has no stop. */
static litryn_result round_stop(stop_search *q, size_t page, size_t line, size_t bound, bool up,
                                size_t *out, size_t *walked)
{
    *out = SIZE_MAX;
    size_t from = 0;
    size_t end = 0;
    litryn_result r = line_cells(q->index, page, line, &from, &end, walked);
    const litryn_authored_edit_affinity preferred =
        up ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    size_t best = SIZE_MAX;
    size_t best_at = 0;
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
    bool best_preferred = false;
    litryn_native_edit_reader cells = {.index = q->index};
    for (size_t i = from * 2; r == LITRYN_OK && i < end * 2; ++i)
    {
        ++*walked;
        litryn_native_edit_cell cell;
        litryn_native_edit_stop checked;
        litryn_native_edit_source source;
        r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (r != LITRYN_OK || cell.line != line)
        {
            break;
        }
        if (cell.suppressed ||
            litryn_native_edit_stop_get(q->index, q->geometry.identity, i, &checked) != LITRYN_OK)
        {
            continue;
        }
        r = litryn_native_edit_source_read(&q->reader, i, &source);
        if (r != LITRYN_OK || source.position == SIZE_MAX)
        {
            continue;
        }
        first = first == SIZE_MAX ? i : first;
        last = i;
        const size_t at = source.position + (size_t)q->shift;
        const bool is_preferred = source.affinity == preferred;
        if ((up ? at >= bound : at <= bound) &&
            (best == SIZE_MAX || (up ? at < best_at : at > best_at) ||
             (at == best_at && is_preferred && !best_preferred)))
        {
            best = i;
            best_at = at;
            best_preferred = is_preferred;
        }
    }
    const size_t local = best != SIZE_MAX ? best : up ? last : first;
    if (r != LITRYN_OK || local == SIZE_MAX)
    {
        return r;
    }
    *out = local;
    return q->scene ? litryn_native_scene_locate_stop(
                          q->scene, q->identity, (litryn_native_scene_ref){q->story, local}, out)
                    : LITRYN_OK;
}

/* A match [from, to) found by the route in one story whose written text holds both its ends. */
static litryn_result find_in_story(stop_search *q, const litryn_text_display_view *d, size_t from,
                                   size_t to, litryn_live_found *f, size_t *walked,
                                   size_t *searched)
{
    size_t starts = 0;
    size_t ends = 0;
    bool start_held = false, end_held = false;
    if (!litryn_text_source_before(d->chunks, from - (size_t)q->shift, &starts, &start_held,
                                   walked) ||
        !litryn_text_source_before(d->chunks, to - (size_t)q->shift, &ends, &end_held, walked) ||
        !start_held || !end_held || starts >= ends)
    {
        return LITRYN_OK;
    }
    f->counted = true;
    /* The line its start begins on and the one its end ends on. */
    const litryn_line_compose_view *c = d->composition;
    size_t pages[2];
    size_t lines[2];
    if (!litryn_text_display_composition_page(d, line_starting(c, starts, SIZE_MAX, walked),
                                              &pages[0], &lines[0], walked) ||
        !litryn_text_display_composition_page(d, line_reaching(c, ends, walked), &pages[1],
                                              &lines[1], walked))
    {
        return LITRYN_OK; /* Overset: no page shows it. */
    }
    for (size_t side = 0; side < 2; ++side)
    {
        if (!litryn_text_display_page_exact(d, pages[side]))
        {
            f->page = shown_page(q, pages[side]);
            return LITRYN_OK;
        }
    }
    *searched += pages[0] == pages[1] ? 1 : 2;
    litryn_result r = round_stop(q, pages[0], lines[0], from, false, &f->anchor, walked);
    return r == LITRYN_OK ? round_stop(q, pages[1], lines[1], to, true, &f->focus, walked) : r;
}

/* A stop read by the walk: its source position and affinity, and its global index. */
typedef struct walked_stop
{
    size_t at, stop;
    litryn_authored_edit_affinity affinity;
} walked_stop;

static int walked_order(const void *a, const void *b)
{
    const walked_stop *x = a;
    const walked_stop *y = b;
    return x->at != y->at ? (x->at > y->at) - (x->at < y->at)
                          : (x->stop > y->stop) - (x->stop < y->stop);
}

/* Every shown stop's source (the control, and under verify the oracle): *stops sorted by source
 * position, and in *spans each cell's source span, two positions a cell. */
static litryn_result walk_stops(litryn_live_session *s, const shown_stories *w,
                                litryn_vector *stops, litryn_vector *spans, size_t *walked)
{
    const litryn_native_edit *interaction = s->good.info.interaction;
    litryn_native_edit_view geometry;
    litryn_result r = litryn_native_edit_get(interaction, &geometry);
    litryn_native_edit_reader cells = {.index = interaction};
    size_t cell_at[2] = {SIZE_MAX, SIZE_MAX};
    for (size_t i = 0; r == LITRYN_OK && i < geometry.count * 2; ++i)
    {
        ++*walked;
        litryn_native_edit_cell cell;
        litryn_native_edit_stop stop;
        r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (i % 2 == 0)
        {
            cell_at[0] = cell_at[1] = SIZE_MAX;
        }
        if (r != LITRYN_OK || cell.suppressed ||
            litryn_native_edit_stop_get(interaction, geometry.identity, i, &stop) != LITRYN_OK)
        {
            continue;
        }
        const litryn_native_presentation *owner = &s->good.native;
        size_t local = i;
        size_t story = SIZE_MAX;
        if (w->scene)
        {
            litryn_native_scene_ref ref;
            r = litryn_native_scene_stop(w->scene, geometry.identity, i, &ref);
            r = r == LITRYN_OK ? litryn_native_scene_child(w->scene, ref.story, &owner) : r;
            local = ref.local;
            story = ref.story;
        }
        litryn_native_edit_source_reader reader = {.capture = &owner->interaction};
        litryn_native_edit_source source;
        r = r == LITRYN_OK ? litryn_native_edit_source_read(&reader, local, &source) : r;
        if (r != LITRYN_OK || source.position == SIZE_MAX)
        {
            continue;
        }
        const walked_stop entry = {source.position + (size_t)story_shift(s, story), i,
                                   source.affinity};
        cell_at[i % 2] = entry.at;
        r = litryn_vector_append(stops, &entry, 1);
        /* A text cell's source span holds its text: all of it where it is as long as its text,
         * else its edges alone (a footnote's mark stands for its whole command, an atom for its
         * name, whose bytes are no text). */
        if (r == LITRYN_OK && i % 2 && cell_at[0] != SIZE_MAX &&
            cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER)
        {
            const size_t lo = cell_at[0] < cell_at[1] ? cell_at[0] : cell_at[1];
            const size_t hi = cell_at[0] < cell_at[1] ? cell_at[1] : cell_at[0];
            const size_t span[2][2] = {{lo, hi - lo == cell.length ? hi : lo}, {hi, hi}};
            r = litryn_vector_append(spans, span, hi - lo == cell.length ? 1 : 2);
        }
    }
    if (r == LITRYN_OK && stops->length)
    {
        qsort(stops->data, stops->length, sizeof(walked_stop), walked_order);
    }
    return r;
}

/* The spans sorted by start, each end made the furthest end of those up to it, so a position is
 * in a span when it is at most the end of the last span starting at or before it. */
static int span_order(const void *a, const void *b)
{
    const size_t *x = a;
    const size_t *y = b;
    return (x[0] > y[0]) - (x[0] < y[0]);
}

static void spans_reaching(litryn_vector *spans)
{
    size_t (*span)[2] = spans->data;
    if (spans->length)
    {
        qsort(span, spans->length, sizeof(*span), span_order);
    }
    for (size_t k = 1; k < spans->length; ++k)
    {
        span[k][1] = span[k][1] > span[k - 1][1] ? span[k][1] : span[k - 1][1];
    }
}

static bool span_holds(const litryn_vector *spans, size_t at)
{
    const size_t (*span)[2] = spans->data;
    size_t lo = 0;
    size_t hi = spans->length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (span[mid][0] <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo && span[lo - 1][1] >= at;
}

/* The walked stops nearest `bound` outside a match (`up`: the first at or after it, else the last
 * at or before it): [*first, *end) those at that position, *chosen the one taken (the first of the
 * preferred affinity, else the first). *chosen SIZE_MAX for none. */
static void walked_nearest(const litryn_vector *stops, size_t bound, bool up, size_t *first,
                           size_t *end, size_t *chosen)
{
    const walked_stop *x = stops->data;
    size_t lo = 0;
    size_t hi = stops->length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (up ? x[mid].at < bound : x[mid].at <= bound)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    /* up: lo is the first at or after; else lo - 1 the last at or before. */
    *chosen = SIZE_MAX;
    if (up ? lo == stops->length : lo == 0)
    {
        return;
    }
    const size_t at = x[up ? lo : lo - 1].at;
    *first = up ? lo : lo - 1;
    while (*first && x[*first - 1].at == at)
    {
        --*first;
    }
    *end = *first;
    while (*end < stops->length && x[*end].at == at)
    {
        ++*end;
    }
    const litryn_authored_edit_affinity preferred =
        up ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    for (size_t k = *first; k < *end && *chosen == SIZE_MAX; ++k)
    {
        *chosen = x[k].affinity == preferred ? k : SIZE_MAX;
    }
    *chosen = *chosen == SIZE_MAX ? *first : *chosen;
}

/* Whether the walk reads a match as `f` does: counted alike, and where `f` holds stops, each one
 * a stop the walk finds at the same position with the same affinity as the one it takes. */
static bool walked_agrees(const litryn_vector *stops, const litryn_vector *spans, size_t from,
                          size_t to, const litryn_live_found *f)
{
    if (f->counted != (span_holds(spans, from) && span_holds(spans, to)))
    {
        return false;
    }
    const walked_stop *x = stops->data;
    const size_t ends[2] = {f->anchor, f->focus};
    const size_t bounds[2] = {from, to};
    for (size_t side = 0; side < 2 && f->counted && ends[side] != SIZE_MAX; ++side)
    {
        size_t first = 0;
        size_t end = 0;
        size_t chosen = SIZE_MAX;
        walked_nearest(stops, bounds[side], side == 1, &first, &end, &chosen);
        bool found = false;
        for (size_t k = first; chosen != SIZE_MAX && k < end; ++k)
        {
            found |= x[k].stop == ends[side] && x[k].affinity == x[chosen].affinity;
        }
        if (!found)
        {
            return false;
        }
    }
    return true;
}

/* The walk's reading of a match (the control): counted when a cell's source span holds each end,
 * its ends the stops nearest them outside it. */
static void walked_find(const litryn_vector *stops, const litryn_vector *spans, size_t from,
                        size_t to, litryn_live_found *f)
{
    *f = (litryn_live_found){.counted = span_holds(spans, from) && span_holds(spans, to),
                             .page = SIZE_MAX,
                             .anchor = SIZE_MAX,
                             .focus = SIZE_MAX};
    const walked_stop *x = stops->data;
    size_t first = 0;
    size_t end = 0;
    size_t chosen = SIZE_MAX;
    walked_nearest(stops, from, false, &first, &end, &chosen);
    f->anchor = f->counted && chosen != SIZE_MAX ? x[chosen].stop : SIZE_MAX;
    walked_nearest(stops, to, true, &first, &end, &chosen);
    f->focus = f->counted && chosen != SIZE_MAX ? x[chosen].stop : SIZE_MAX;
}
#endif

litryn_result litryn_live_find(litryn_live_session *s, const size_t *ranges, size_t count,
                               litryn_live_found *found, litryn_u64 *publication)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (ranges[2 * k] >= ranges[2 * k + 1] || (k && ranges[2 * k] < ranges[2 * k - 1]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        found[k] = (litryn_live_found){
            .page = SIZE_MAX, .anchor = SIZE_MAX, .focus = SIZE_MAX, .target = SIZE_MAX};
    }
    *publication = s->good.info.publication;
#ifdef LITRYN_TEXT_OPTIMIZER
    size_t walked_records = 0;
    size_t searched_pages = 0;
    size_t *walked = &walked_records;
    size_t *searched = &searched_pages;
    shown_stories w;
    litryn_result r = shown_stories_get(s, &w);
    bool indexed = true;
    for (size_t story = 0; r == LITRYN_OK && indexed && story < w.stories; ++story)
    {
        litryn_text_display_view d;
        stop_search q;
        bool shown = false;
        r = story_search(s, &w, story, &q, &d, &shown);
        if (r != LITRYN_OK || !shown)
        {
            continue;
        }
        indexed = d.chunks && d.composition;
        for (size_t k = 0; r == LITRYN_OK && indexed && k < count; ++k)
        {
            r = found[k].counted ? LITRYN_OK
                                 : find_in_story(&q, &d, ranges[2 * k], ranges[2 * k + 1],
                                                 &found[k], walked, searched);
        }
    }
    if (r == LITRYN_OK &&
        (!indexed || s->policy.native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY))
    {
        /* The control, and under verify the oracle: every stop of the publication read. */
        litryn_vector stops = {0};
        litryn_vector spans = {0};
        r = litryn_vector_init(&stops, s->allocator, sizeof(walked_stop), _Alignof(walked_stop));
        r = r == LITRYN_OK
                ? litryn_vector_init(&spans, s->allocator, 2 * sizeof(size_t), _Alignof(size_t))
                : r;
        r = r == LITRYN_OK ? walk_stops(s, &w, &stops, &spans, walked) : r;
        if (r == LITRYN_OK)
        {
            spans_reaching(&spans);
        }
        for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
        {
            const size_t from = ranges[2 * k];
            const size_t to = ranges[2 * k + 1];
            if (!indexed)
            {
                walked_find(&stops, &spans, from, to, &found[k]);
            }
            /* A match on a page left pending, or overset, has no stops the walk reads. */
            else if (found[k].page == SIZE_MAX &&
                     (!found[k].counted || found[k].anchor != SIZE_MAX) &&
                     !walked_agrees(&stops, &spans, from, to, &found[k]))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_vector_destroy(&stops);
        litryn_vector_destroy(&spans);
    }
    /* Each shown match's target: its anchor's cell's. */
    litryn_native_edit_reader cells = {.index = s->good.info.interaction};
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        litryn_native_edit_cell cell;
        if (found[k].anchor != SIZE_MAX && found[k].focus != SIZE_MAX)
        {
            r = litryn_native_edit_read(&cells, found[k].anchor / 2, &cell);
            found[k].target = r == LITRYN_OK ? cell.target : SIZE_MAX;
        }
        else
        {
            found[k].anchor = found[k].focus = SIZE_MAX;
        }
    }
    if (s->policy.native->work)
    {
        s->policy.native->work->stage[LITRYN_STAGE_REVEAL].walked += walked_records;
        s->policy.native->work->stage[LITRYN_STAGE_REVEAL].compared += searched_pages;
    }
    return r;
#else
    return count ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
#endif
}
