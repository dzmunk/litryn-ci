/* A scene built from the graph and its texts' own pages, run by run, with its indexes and links,
 * and its lifetime. */
#include "glyph_geometry.h"
#include "library.h"
#include "native_scene_internal.h"
#include "native_semantics.h"
#include "page_geometry.h"
#include <string.h>

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_native_scene *s = user;
    if (size > s->limits.storage_bytes - s->live)
    {
        s->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(s->caller, size, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    s->live += size;
    if (s->live > s->peak)
    {
        s->peak = s->live;
    }
    return p;
}

static void release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_native_scene *s = user;
    if (memory)
    {
        s->live -= size;
        litryn_deallocate(s->caller, memory, size, alignment);
    }
}

/* One of a text's runs where it stands, while the scene's are put in order. */
typedef struct placed_run
{
    litryn_native_scene_run run;
    const litryn_line_run *own;
    size_t page;              /* Its page as its text numbers it. */
    size_t cluster, clusters; /* Its lines' clusters in its text, which follow one another. */
} placed_run;

/* The paint order of two runs of one page; two texts never share a place in it. */
static bool run_less(const placed_run *a, const placed_run *b)
{
    return a->run.paint != b->run.paint ? a->run.paint < b->run.paint
                                        : a->run.owner.local < b->run.owner.local;
}

static litryn_result sift(litryn_native_scene *s, placed_run *runs, size_t root, size_t count)
{
    while (root < count / 2)
    {
        TRY(charge(s, 2));
        size_t at = 2 * root + 1;
        if (at + 1 < count && run_less(&runs[at], &runs[at + 1]))
        {
            ++at;
        }
        if (!run_less(&runs[root], &runs[at]))
        {
            break;
        }
        const placed_run swap = runs[root];
        runs[root] = runs[at];
        runs[at] = swap;
        root = at;
    }
    return LITRYN_OK;
}

/* A page's runs in paint order; they mostly are already. */
static litryn_result sort_runs(litryn_native_scene *s, placed_run *runs, size_t count)
{
    bool sorted = true;
    for (size_t i = 1; sorted && i < count; ++i)
    {
        sorted = run_less(&runs[i - 1], &runs[i]);
    }
    for (size_t i = count / 2; !sorted && i; --i)
    {
        TRY(sift(s, runs, i - 1, count));
    }
    for (size_t i = count; !sorted && i > 1; --i)
    {
        const placed_run swap = runs[0];
        runs[0] = runs[i - 1];
        runs[i - 1] = swap;
        TRY(sift(s, runs, 0, i - 1));
    }
    return LITRYN_OK;
}

/* The scene's indexes in the making: its texts' segments, each moved to where its lines stand, and
 * the segment of a text's index each is or is a range of. */
typedef struct scene_parts
{
    litryn_vector segments, sources, from;              /* The editing index's. */
    litryn_vector regions, region_sources, region_from; /* The inspection's. */
    size_t cells, region_count, contributor_count, clusters;
} scene_parts;

static litryn_result parts_init(scene_parts *q, litryn_allocator a)
{
    *q = (scene_parts){0};
    TRY(litryn_vector_init(&q->segments, a, sizeof(litryn_native_edit_segment),
                           _Alignof(litryn_native_edit_segment)));
    TRY(litryn_vector_init(&q->sources, a, sizeof(const litryn_native_edit *),
                           _Alignof(const litryn_native_edit *)));
    TRY(litryn_vector_init(&q->from, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&q->regions, a, sizeof(litryn_inspection_segment),
                           _Alignof(litryn_inspection_segment)));
    TRY(litryn_vector_init(&q->region_sources, a, sizeof(const litryn_native_inspection *),
                           _Alignof(const litryn_native_inspection *)));
    return litryn_vector_init(&q->region_from, a, sizeof(size_t), _Alignof(size_t));
}

static void parts_destroy(scene_parts *q)
{
    litryn_vector_destroy(&q->region_from);
    litryn_vector_destroy(&q->region_sources);
    litryn_vector_destroy(&q->regions);
    litryn_vector_destroy(&q->from);
    litryn_vector_destroy(&q->sources);
    litryn_vector_destroy(&q->segments);
}

/* The cells of its text's lines from run `at`'s first up to line `end`, all on its page, which the
 * scene shows one after another from there: the text's own segments of them, a whole one unread. */
static litryn_result take_cells(litryn_native_scene *s, child *c, const placed_run *at, size_t end,
                                scene_parts *q)
{
    const litryn_native_edit *index = c->owner->interaction.geometry;
    const size_t first = at->run.owner.local;
    for (size_t k = c->segment; k < c->edit.segment_count; ++k)
    {
        litryn_native_edit_segment g;
        TRY(charge(s, 1));
        TRY(litryn_native_edit_segment_get(index, k, &g));
        if (g.page != at->page)
        {
            if (g.page > at->page)
            {
                break;
            }
            c->segment = k + 1;
            continue;
        }
        const size_t from = litryn_native_edit_segment_before(&g, 0, first);
        const size_t to = litryn_native_edit_segment_before(&g, from, end);
        if (from == to)
        {
            continue;
        }
        const scene_cells cells = {q->cells, {at->run.owner.story, g.first_cell + from}};
        g = to - from == g.count ? g : litryn_native_edit_segment_range(&g, from, to);
        /* Unsigned arithmetic: each placed base is a number the scene's cells hold. */
        g.page = at->run.page;
        g.first_cell = q->cells;
        g.line = g.line - first + at->run.first_line;
        g.cluster = g.extent.has_clusters ? g.cluster - at->cluster + at->run.first_cluster : 0;
        g.target += c->targets;
        g.navigation_group += c->groups;
        q->cells += g.count;
        ++s->counted.copied;
        TRY(litryn_vector_append(&s->cells, &cells, 1));
        TRY(litryn_vector_append(&q->segments, &g, 1));
        TRY(litryn_vector_append(&q->sources, &index, 1));
        TRY(litryn_vector_append(&q->from, &k, 1));
    }
    return LITRYN_OK;
}

/* Their inspection regions, likewise. */
static litryn_result take_regions(litryn_native_scene *s, child *c, const placed_run *at,
                                  size_t end, scene_parts *q)
{
    const litryn_native_inspection *index = c->owner->inspection;
    const size_t first = at->run.owner.local;
    for (size_t k = c->inspection_segment; k < c->inspection.segment_count; ++k)
    {
        litryn_inspection_segment g;
        TRY(charge(s, 1));
        TRY(litryn_native_inspection_segment(index, k, &g));
        if (g.page != at->page)
        {
            if (g.page > at->page)
            {
                break;
            }
            c->inspection_segment = k + 1;
            continue;
        }
        const size_t from = litryn_inspection_segment_before(&g, 0, first);
        const size_t to = litryn_inspection_segment_before(&g, from, end);
        if (from == to)
        {
            continue;
        }
        g = to - from == g.region_count ? g : litryn_inspection_segment_range(&g, from, to);
        g.page = at->run.page;
        g.first_region = q->region_count;
        g.first_contributor = q->contributor_count;
        g.line = g.line - first + at->run.first_line;
        g.cluster = g.cluster - at->cluster + at->run.first_cluster;
        g.component += c->components;
        g.target += c->targets;
        q->region_count += g.region_count;
        q->contributor_count += g.contributor_count;
        ++s->counted.copied;
        TRY(litryn_vector_append(&q->regions, &g, 1));
        TRY(litryn_vector_append(&q->region_sources, &index, 1));
        TRY(litryn_vector_append(&q->region_from, &k, 1));
    }
    return LITRYN_OK;
}

/* Text `story`'s runs, each put into its page's part of `all`, where next[page] says. */
static litryn_result place_text(litryn_native_scene *s, const litryn_publishing *publishing,
                                size_t story, size_t *next, placed_run *all)
{
    const child *c = (const child *)s->children.data + story;
    const litryn_text_display_view *d = &c->display;
    for (size_t p = 0; p < c->inspection.pages; ++p)
    {
        const litryn_page_lines *lines = &c->inspection.rows->pages[p];
        const litryn_glyph_geometry_page held = litryn_text_display_page_at(d, p);
        if (!lines->run_count)
        {
            continue;
        }
        REQUIRE(held.first_line == lines->first_line && held.line_count == lines->count);
        const size_t page = litryn_text_stand_page(c->stand, (litryn_text_page){p});
        size_t cluster = held.first_cluster;
        for (size_t k = 0; k < lines->run_count; ++k)
        {
            TRY(charge(s, 1));
            const litryn_line_run *own = &lines->runs[k];
            const size_t frame = litryn_text_stand_frame(c->stand, (litryn_text_frame){own->frame});
            const litryn_publishing_frame_view at = litryn_publishing_frame_at(publishing, frame);
            const int64_t *box = litryn_publishing_frame_bounds(publishing, frame);
            REQUIRE(at.definition && at.story == story && at.page == page && box);
            /* The clusters up to the next run's, or the page's last. */
            const size_t local = lines->first_line + own->first;
            const size_t after =
                k + 1 < lines->run_count
                    ? litryn_text_display_page_line(d, p, local + own->count).first_cluster
                    : held.first_cluster + held.cluster_count;
            REQUIRE(after >= cluster);
            placed_run placed = {.run = {.owner = {story, local},
                                         .count = own->count,
                                         .frame = frame,
                                         .page = page,
                                         .paint = at.paint,
                                         .non_printing = at.non_printing},
                                 .own = own,
                                 .page = p,
                                 .cluster = cluster,
                                 .clusters = after - cluster};
            memcpy(placed.run.box, box, sizeof(placed.run.box));
            all[next[page]++] = placed;
            cluster = after;
        }
    }
    return LITRYN_OK;
}

/* A page's runs, in paint order, as the scene's next: numbered on, given to its rows, and the cells
 * and regions of their lines taken, those of runs that follow one another in one text together. */
static litryn_result take_page(litryn_native_scene *s, placed_run *runs, size_t count,
                               litryn_page_rows *rows, scene_parts *q)
{
    child *children = s->children.data;
    for (size_t i = 0; i < count; ++i)
    {
        placed_run *at = &runs[i];
        at->run.first_line = rows->line_count;
        at->run.first_cluster = q->clusters;
        q->clusters += at->clusters;
        TRY(litryn_page_rows_add(rows, at->run.page, at->own, at->run.owner.story,
                                 at->own->order + children[at->run.owner.story].reading,
                                 at->run.frame));
        TRY(litryn_vector_append(&s->runs, &at->run, 1));
        ++s->counted.made;
    }
    for (size_t i = 0, next = 0; i < count; i = next)
    {
        const size_t story = runs[i].run.owner.story;
        size_t end = runs[i].run.owner.local + runs[i].run.count;
        for (next = i + 1; next < count && runs[next].run.owner.story == story &&
                           runs[next].run.owner.local == end;
             ++next)
        {
            end += runs[next].run.count;
        }
        TRY(take_cells(s, &children[story], &runs[i], end, q));
        TRY(take_regions(s, &children[story], &runs[i], end, q));
    }
    return LITRYN_OK;
}

/* The scene's runs, its rows of them, and its indexes' segments. `next` holds one number a page,
 * zero; `all` has room for every run. */
static litryn_result place_runs(litryn_native_scene *s, const litryn_publishing *publishing,
                                size_t *next, placed_run *all, litryn_page_rows *rows,
                                scene_parts *q)
{
    REQUIRE(!rows->page_count || next);
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const child *c = &children[i];
        s->counted.walked += c->inspection.pages;
        for (size_t p = 0; p < c->inspection.pages; ++p)
        {
            const size_t runs = c->inspection.rows->pages[p].run_count;
            const size_t page = litryn_text_stand_page(c->stand, (litryn_text_page){p});
            REQUIRE(page < rows->page_count);
            next[page] += runs;
        }
    }
    size_t start = 0;
    for (size_t p = 0; p < rows->page_count; ++p)
    {
        const size_t runs = next[p];
        next[p] = start;
        start += runs;
    }
    REQUIRE(start == rows->run_capacity && (!start || all));
    for (size_t i = 0; i < s->children.length; ++i)
    {
        TRY(place_text(s, publishing, i, next, all));
    }
    start = 0;
    for (size_t p = 0; p < rows->page_count; ++p) /* Each page's end now. */
    {
        if (next[p] != start)
        {
            TRY(sort_runs(s, all + start, next[p] - start));
            TRY(take_page(s, all + start, next[p] - start, rows, q));
        }
        start = next[p];
    }
    return litryn_page_rows_end(rows);
}

/* Each page, frame, story and paginate a link of the text names (LANGUAGE §12), once: where
 * output leads it. A label a heading, figure, table or equation holds is one of theirs instead
 * (ids are one namespace), and an id nothing has stays a missing target. */
typedef struct link_placing
{
    litryn_native_scene *s;
    const litryn_publishing *publishing;
    const litryn_publishing_view *model;
} link_placing;

static litryn_result link_place(void *user, const char *label)
{
    const link_placing *at = user;
    litryn_native_scene *s = at->s;
    const scene_place *seen = s->places.data;
    bool known = !label[0];
    for (size_t j = 0; j < s->places.length && !known; ++j)
    {
        known = !strcmp(seen[j].label, label);
    }
    size_t row = 0;
    const litryn_publishing_element kind =
        known ? LITRYN_PUBLISHING_ELEMENT_NONE
              : litryn_publishing_element_find(at->publishing, label, &row);
    scene_place place = {.kind = kind, .row = row};
    if (kind == LITRYN_PUBLISHING_ELEMENT_FRAME)
    {
        if (row >= at->model->frame_count)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_frame_view frame_position =
            litryn_publishing_frame_at(at->model->order, row);
        const litryn_publishing_frame *frame = frame_position.definition;
        place.row = frame_position.page;
        TRY(litryn_native_scene_frame_unit(frame->lengths[LITRYN_PUBLISHING_X], &place.at[0]));
        TRY(litryn_native_scene_frame_unit(frame->lengths[LITRYN_PUBLISHING_Y], &place.at[1]));
    }
    if (kind != LITRYN_PUBLISHING_ELEMENT_NONE)
    {
        place.label = label;
        TRY(litryn_vector_append(&s->places, &place, 1));
    }
    return LITRYN_OK;
}

static litryn_result link_places(litryn_native_scene *s, const litryn_publishing *publishing,
                                 const litryn_publishing_view *model,
                                 const litryn_native_scene_text *texts, size_t count)
{
    link_placing at = {s, publishing, model};
    for (size_t i = 0; i < count; ++i)
    {
        TRY(texts[i].native ? litryn_native_semantics_link_labels(texts[i].native, link_place, &at)
                            : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The scene's editing index, of its texts' segments. Its points and movement, where the host asks
 * them of the scene and not of its texts, are worked out from the whole index. */
static litryn_result index_edits(litryn_native_scene *s, const litryn_native_edit_descriptors *edit,
                                 const scene_parts *q)
{
    litryn_native_edit_limits limits = s->limits.edit;
    limits.without_points = limits.without_movement = true;
    if (limits.construction_visits > s->limits.visits - s->visits)
    {
        limits.construction_visits = s->limits.visits - s->visits;
    }
    if (!limits.construction_visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_native_edit_assemble_pages(s->allocator, edit, q->segments.data, q->sources.data,
                                          q->from.data, q->segments.length, limits,
                                          &s->interaction));
    TRY(litryn_native_edit_prepare(s->interaction, !s->limits.edit.without_points,
                                   !s->limits.edit.without_movement));
    return charge(s, litryn_native_edit_construction(s->interaction));
}

/* The scene's runs and its two indexes, put together from its texts' own segments: only runs and
 * segments are read, never a line, a cell or a region of theirs. */
static litryn_result index_scene(litryn_native_scene *s, const litryn_publishing *publishing,
                                 litryn_inspection_descriptors inspection,
                                 litryn_native_edit_descriptors edit)
{
    const child *children = s->children.data;
    size_t runs = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        TRY(records(s, children[i].inspection.rows->run_count, &runs));
    }
    const size_t pages = edit.pages;
    REQUIRE(pages <= SIZE_MAX / sizeof(size_t) && runs <= SIZE_MAX / sizeof(placed_run));
    size_t *next = NULL;
    placed_run *all = NULL;
    litryn_page_rows *rows = NULL;
    scene_parts q;
    litryn_result r = parts_init(&q, s->allocator);
    r = r == LITRYN_OK && pages
            ? litryn_allocate(s->allocator, pages * sizeof(*next), _Alignof(size_t), (void **)&next)
            : r;
    r = r == LITRYN_OK && runs ? litryn_allocate(s->allocator, runs * sizeof(*all),
                                                 _Alignof(placed_run), (void **)&all)
                               : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->runs, runs) : r;
    r = r == LITRYN_OK ? litryn_page_rows_create(s->allocator, pages, runs, &rows) : r;
    if (r == LITRYN_OK)
    {
        if (next)
        {
            memset(next, 0, pages * sizeof(*next));
        }
        r = place_runs(s, publishing, next, all, rows, &q);
    }
    if (r == LITRYN_OK && (rows->line_count != edit.lines || q.clusters != edit.clusters ||
                           q.cells != edit.count || q.region_count != inspection.region_count ||
                           q.contributor_count != inspection.contributor_count))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->line_count = edit.lines;
    inspection.rows = edit.rows = rows;
    r = r == LITRYN_OK ? litryn_native_inspection_assemble(s->allocator, &inspection,
                                                           q.regions.data, q.region_sources.data,
                                                           q.region_from.data, q.regions.length,
                                                           s->limits.inspection, &s->inspection)
                       : r;
    if (r == LITRYN_OK)
    {
        litryn_inspection_view made;
        litryn_inspection_work work;
        r = litryn_native_inspection_get(s->inspection, &made, &work);
        r = r == LITRYN_OK ? charge(s, work.visits) : r;
    }
    r = r == LITRYN_OK && scene_asked(s) ? index_edits(s, &edit, &q) : r;
    litryn_page_rows_drop(rows);
    litryn_deallocate(s->allocator, all, runs * sizeof(*all), _Alignof(placed_run));
    litryn_deallocate(s->allocator, next, pages * sizeof(*next), _Alignof(size_t));
    parts_destroy(&q);
    return r;
}

/* A text not composed yet: it has no lines. */
static const litryn_page_rows no_rows;
static const litryn_native_presentation not_composed;

/* Marks a page that shows less than its texts hold. */
static litryn_result page_pending(litryn_native_scene *s, size_t page, size_t page_count)
{
    REQUIRE(page < page_count);
    if (!s->pending.length)
    {
        TRY(litryn_vector_reserve(&s->pending, page_count));
        memset(s->pending.data, 0, page_count * sizeof(bool));
        s->pending.length = page_count;
    }
    ((bool *)s->pending.data)[page] = true;
    return LITRYN_OK;
}

static litryn_result assemble(litryn_native_scene *s, const litryn_source *source,
                              const litryn_authored_result *authored,
                              const litryn_publishing *publishing, litryn_u64 publication,
                              const litryn_native_scene_text *texts, size_t count,
                              litryn_raster_image *const *resources, size_t resource_count,
                              litryn_vector *components, litryn_vector *pages,
                              litryn_vector *inspected)
{
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    REQUIRE(count == model.story_count);
    REQUIRE(!s->reading && model.single_story_count <= count &&
            model.single_story_count <= SIZE_MAX / sizeof(size_t));
    TRY(link_places(s, publishing, &model, texts, count));
    if (model.single_story_count)
    {
        const litryn_vector *semantic = &litryn_publishing_semantics(publishing)->stories;
        const litryn_semantic_story *declared = semantic->data;
        REQUIRE(semantic->length == model.written_story_count);
        TRY(litryn_allocate(s->allocator, model.single_story_count * sizeof(size_t),
                            _Alignof(size_t), (void **)&s->reading));
        s->single_story_count = model.single_story_count;
        for (size_t i = 0; i < s->single_story_count; ++i)
        {
            REQUIRE(declared[i].story < s->single_story_count);
            s->reading[i] = declared[i].story;
        }
    }
    size_t component_count = 0;
    size_t target_count = 0;
    size_t group_count = 0;
    size_t line_count = 0;
    size_t cluster_count = 0;
    size_t cell_count = 0;
    size_t region_count = 0;
    size_t contributor_count = 0;
    size_t child_count = 0;
    size_t page_count = 0;
    TRY(records(s, count, &child_count));
    TRY(records(s, model.page_count, &page_count));
    TRY(litryn_vector_reserve(&s->children, count));
    TRY(litryn_vector_reserve(inspected, count));
    size_t composed = SIZE_MAX; /* The first text that is. */
    for (size_t i = 0; i < count; ++i)
    {
        TRY(charge(s, 1));
        child c = {
            .owner = &not_composed, .stand = &texts[i].stand, .inspection = {.rows = &no_rows}};
        TRY(texts[i].native
                ? litryn_native_scene_child_check(source, authored, publishing, &model, i,
                                                  publication, texts[i].native, &texts[i].stand,
                                                  texts[i].retained, scene_asked(s), &c)
                : LITRYN_OK);
        c.components = component_count;
        c.targets = target_count;
        c.groups = group_count;
        c.reading = line_count;
        composed = composed == SIZE_MAX && texts[i].native ? i : composed;
        if (texts[i].native && composed < i)
        {
            const child *first = (const child *)s->children.data + composed;
            REQUIRE(c.display.resources == first->display.resources &&
                    c.display.resource_namespace == first->display.resource_namespace &&
                    c.owner->fonts == first->owner->fonts);
        }
        TRY(records(s, c.inspection.component_count, &component_count));
        TRY(records(s, c.inspection.edit_target_count, &target_count));
        TRY(records(s, litryn_forward_group_count(&c.owner->edits), &group_count));
        TRY(records(s, c.inspection.rows->held, &line_count));
        TRY(records(s, c.edit.count, &cell_count));
        TRY(records(s, c.inspection.region_count, &region_count));
        TRY(records(s, c.inspection.contributor_count, &contributor_count));
        const litryn_inspection_text text = {
            .lines = c.inspection.rows->held,
            .targets = c.inspection.edit_target_count,
            .groups = litryn_forward_group_count(&c.owner->edits),
            .components = c.inspection.component_count,
            /* A copy of a repeated text is one page's. */
            .page = i < model.single_story_count
                        ? SIZE_MAX
                        : litryn_text_stand_page(c.stand, (litryn_text_page){0})};
        TRY(litryn_vector_append(inspected, &text, 1));
        TRY(litryn_vector_append(&s->children, &c, 1));
    }
    REQUIRE(cell_count <= SIZE_MAX / 2);
    s->paper_set = model.paper_set;
    s->paper_rgb = model.paper_rgb;
    s->identity = (litryn_inspection_identity){
        publication,
        /* A publication that composed no text holds no font resource. */
        composed < count ? ((const child *)s->children.data)[composed].display.resource_namespace
                         : publication,
        publication, model.source_id.value, model.revision, litryn_source_length(source)};
    /* The components and pages below are written into storage reserved here. */
    REQUIRE(!components->length && !pages->length);
    TRY(litryn_vector_reserve(components, component_count));
    TRY(litryn_vector_reserve(pages, page_count));
    litryn_vector_clear(&s->bleed);
    s->bleed_status = LITRYN_OK;
    TRY(litryn_vector_reserve(&s->bleed, page_count));
    bool spread_pages = false;
    for (size_t p = 0; p < page_count; ++p)
    {
        TRY(charge(s, 1));
        litryn_page_box box;
        const litryn_publishing_page *sheet = litryn_publishing_page_definition_at(model.order, p);
        TRY(litryn_publishing_page_materialize(sheet, &box));
        litryn_text_svg_page_extent units = {{0}, {0}};
        const litryn_publishing_paper *paper = sheet->paper;
        if (s->bleed_status == LITRYN_OK)
        {
            s->bleed_status = paper->extent_status;
        }
        if (s->bleed_status == LITRYN_OK)
        {
            for (size_t k = 0; k < 4; ++k)
            {
                units.bleed[k] = paper->bleed_units[k];
                units.media[k] = paper->media_units[k];
            }
        }
        ((litryn_text_svg_page_extent *)s->bleed.data)[s->bleed.length++] = units;
        if (sheet->in_spread)
        {
            spread_pages = true;
        }
        box.consumed_flow_extent = box.body_bottom - box.body_top;
        box.blank = true;
        ((litryn_page_box *)pages->data)[pages->length++] = box;
    }
    litryn_vector_clear(&s->spreads);
    if (spread_pages)
    {
        TRY(litryn_native_scene_spread_places(s, &model));
    }
    const child *children = s->children.data;
    for (size_t i = 0; i < count; ++i)
    {
        const child *c = &children[i];
        for (size_t p = 0; p < c->display.page_count; ++p)
        {
            TRY(charge(s, 1));
            const size_t page = litryn_text_stand_page(c->stand, (litryn_text_page){p});
            REQUIRE(page < page_count);
            litryn_page_box *box = &((litryn_page_box *)pages->data)[page];
            REQUIRE(litryn_page_box_same_layout(*box, c->inspection.page_boxes[p]) &&
                    (!c->edit.pages ||
                     litryn_page_box_equal(c->inspection.page_boxes[p], c->edit.page_boxes[p])) &&
                    litryn_page_box_equal(c->inspection.page_boxes[p], c->display.page_boxes[p]));
            box->blank &= c->inspection.page_boxes[p].blank;
            box->overfull |= c->inspection.page_boxes[p].overfull;
            /* A pending page's lines and clusters are not the scene's. */
            TRY(litryn_text_display_page_exact(&c->display, p)
                    ? records(s, litryn_text_display_page_at(&c->display, p).cluster_count,
                              &cluster_count)
                    : page_pending(s, page, page_count));
        }
        for (size_t p = 0; !texts[i].native && p < c->stand->pages.count; ++p)
        {
            TRY(page_pending(s, litryn_text_stand_page(c->stand, (litryn_text_page){p}),
                             page_count));
        }
        for (size_t k = 0; k < c->inspection.component_count; ++k)
        {
            TRY(charge(s, 1));
            litryn_inspection_component entry = c->inspection.components[k];
            if (entry.parent != SIZE_MAX)
            {
                entry.parent += c->components;
            }
            entry.end += c->components;
            ((litryn_inspection_component *)components->data)[components->length++] = entry;
        }
    }
    REQUIRE(components->length == component_count);
    TRY(index_scene(s, publishing,
                    (litryn_inspection_descriptors){.identity = s->identity,
                                                    .pages = page_count,
                                                    .lines = line_count,
                                                    .clusters = cluster_count,
                                                    .components = components->data,
                                                    .component_count = component_count,
                                                    .region_count = region_count,
                                                    .contributor_count = contributor_count,
                                                    .edit_target_count = target_count,
                                                    .page_boxes = pages->data,
                                                    .framed = true,
                                                    .texts = inspected->data,
                                                    .text_count = inspected->length},
                    (litryn_native_edit_descriptors){.identity = s->identity,
                                                     .targets = target_count,
                                                     .pages = page_count,
                                                     .lines = line_count,
                                                     .clusters = cluster_count,
                                                     .count = cell_count,
                                                     .page_boxes = pages->data,
                                                     .framed = true}));
    return litryn_native_scene_collect_graphics(s, publishing, &model, resources, resource_count);
}

void litryn_native_scene_destroy(litryn_native_scene *s)
{
    if (!s)
    {
        return;
    }
    litryn_native_edit_destroy(s->interaction);
    litryn_native_inspection_destroy(s->inspection);
#if LITRYN_NATIVE_RASTER
    litryn_raster_image *const *images = s->images.data;
    for (size_t i = 0; i < s->images.length; ++i)
    {
        litryn_raster_image_destroy(images[i]);
    }
#endif
    litryn_vector_destroy(&s->images);
    litryn_vector_destroy(&s->paths);
    if (s->faces)
    {
        litryn_text_svg_outlines_close(s->faces);
    }
    litryn_path_segment *const *blocks = s->windows.data;
    for (size_t i = 0; i < s->windows.length; ++i)
    {
        litryn_deallocate(s->allocator, blocks[i], sizeof(litryn_path_segment) * WINDOW_BLOCK * 5,
                          _Alignof(litryn_path_segment));
    }
    litryn_vector_destroy(&s->windows);
    litryn_vector *outlines = s->outlines.data;
    for (size_t i = 0; i < s->outlines.length; ++i)
    {
        litryn_vector_destroy(&outlines[i]);
    }
    litryn_vector_destroy(&s->outlines);
    litryn_vector *held = s->held.data;
    for (size_t i = 0; i < s->held.length; ++i)
    {
        litryn_vector_destroy(&held[i]);
    }
    litryn_vector_destroy(&s->held);
    effect_block *const *effects = s->effects.data;
    for (size_t i = 0; i < s->effects.length; ++i)
    {
        litryn_native_scene_block_release(effects[i]);
    }
    litryn_vector_destroy(&s->effects);
    litryn_vector_destroy(&s->pending);
    litryn_vector_destroy(&s->bleed);
    litryn_vector_destroy(&s->spreads);
    litryn_vector_destroy(&s->document_identity);
    litryn_vector_destroy(&s->page_labels);
    litryn_vector_destroy(&s->page_pictures);
    litryn_held_text_destroy(&s->labels);
    litryn_vector_destroy(&s->places);
    litryn_vector_destroy(&s->text_places);
    litryn_vector_destroy(&s->anchor_wraps);
    litryn_vector_destroy(&s->spots);
    litryn_vector_destroy(&s->cmyk_profile);
    if (s->reading)
    {
        litryn_deallocate(s->allocator, s->reading, s->single_story_count * sizeof(size_t),
                          _Alignof(size_t));
    }
    litryn_vector_destroy(&s->graphics);
    litryn_vector_destroy(&s->cells);
    litryn_vector_destroy(&s->runs);
    litryn_vector_destroy(&s->children);
    litryn_deallocate(s->caller, s, sizeof(*s), _Alignof(litryn_native_scene));
}

litryn_result litryn_native_scene_create(
    litryn_allocator allocator, const litryn_source *source, const litryn_authored_result *authored,
    const litryn_publishing *publishing, litryn_u64 publication,
    const litryn_native_scene_text *texts, size_t count, litryn_raster_image *const *resources,
    size_t resource_count, litryn_native_scene_limits limits,
    const litryn_native_scene_effects *effects, litryn_native_scene **out)
{
    REQUIRE(litryn_allocator_is_valid(allocator) && source && authored && publishing &&
            publication && (texts || !count) && out && limits.records && limits.visits &&
            limits.storage_bytes && ((resources == NULL) == (resource_count == 0)));
    if (limits.storage_bytes < sizeof(litryn_native_scene))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publication_queries_limit(limits.queries, &limits.inspection, &limits.edit);
    litryn_native_scene *s = NULL;
    TRY(litryn_allocate(allocator, sizeof(*s), _Alignof(litryn_native_scene), (void **)&s));
    *s = (litryn_native_scene){.caller = allocator,
                               .allocator = {s, allocate, release},
                               .limits = limits,
                               .live = sizeof(*s),
                               .peak = sizeof(*s),
                               .effect_cache = effects ? effects->cache : NULL,
                               .effect_verify = effects && effects->verify,
                               .refusal = effects ? effects->refusal : NULL,
                               .fonts = effects ? effects->fonts : NULL};
    litryn_held_text_init(&s->labels, s->allocator);
    litryn_native_scene_cache_begin(s->effect_cache);
    litryn_vector components = {0};
    litryn_vector pages = {0};
    litryn_vector inspected = {0};
    litryn_result result = LITRYN_OK;
#define INIT(v, T) \
    if (result == LITRYN_OK) \
    { \
        result = litryn_vector_init(v, s->allocator, sizeof(T), _Alignof(T)); \
    }
    INIT(&s->graphics, litryn_text_svg_graphic);
    INIT(&s->paths, litryn_path_segment);
    INIT(&s->windows, litryn_path_segment *);
    INIT(&s->effects, effect_block *);
    INIT(&s->outlines, litryn_vector);
    INIT(&s->held, litryn_vector);
    INIT(&s->pending, bool);
    INIT(&s->bleed, litryn_text_svg_page_extent);
    INIT(&s->spreads, litryn_text_svg_spread_page);
    INIT(&s->document_identity, unsigned char);
    INIT(&s->page_labels, litryn_text_svg_page_label);
    INIT(&s->page_pictures, litryn_text_svg_tag);
    INIT(&s->places, scene_place);
    INIT(&s->text_places, litryn_publishing_text_place);
    INIT(&s->anchor_wraps, litryn_publishing_anchor_wrap);
    INIT(&s->spots, litryn_spot_ink);
    INIT(&s->cmyk_profile, unsigned char);
    INIT(&s->images, litryn_raster_image *);
    INIT(&s->children, child);
    INIT(&s->runs, litryn_native_scene_run);
    INIT(&s->cells, scene_cells);
    INIT(&components, litryn_inspection_component);
    INIT(&pages, litryn_page_box);
    INIT(&inspected, litryn_inspection_text);
#undef INIT
    if (result == LITRYN_OK)
    {
        litryn_publishing_view graph;
        result = litryn_publishing_get(publishing, &graph);
        /* A title and an author \\document leaves out are the text's first \\title and its
         * \\author ones (LANGUAGE "\\title, \\author"). */
        const litryn_semantic_index *read =
            result == LITRYN_OK ? litryn_publishing_semantics(publishing) : NULL;
        s->problem = read && litryn_semantic_issue_count(read);
        for (size_t i = 0; result == LITRYN_OK && i < 4; ++i)
        {
            const char *text = graph.identity[i];
            size_t length = graph.identity_length[i];
            if (!length && i < 2 && read)
            {
                text = i ? read->authors : read->title;
                length = strlen(text);
            }
            s->identity_at[i] = s->document_identity.length;
            s->identity_length[i] = length;
            result = length ? litryn_vector_append(&s->document_identity, text, length) : LITRYN_OK;
        }
        /* Each page's label, by its numbering's PDF style. */
        static const char styles[] = {'D', 'D', 'r', 'R', 'a', 'A', 'P', 0};
        for (size_t i = 0; result == LITRYN_OK && i < graph.page_count; ++i)
        {
            const litryn_publishing_page_view page_place =
                litryn_publishing_page_at(graph.order, i);
            const litryn_publishing_page *page = page_place.definition;
            litryn_text_svg_page_label label = {
                .style = page->label_style < sizeof(styles) ? styles[page->label_style] : 'D',
                .number = page_place.number,
                .length = strlen(page_place.label),
                .prefix_length = page->label_prefix};
            result =
                litryn_held_text_hold(&s->labels, page_place.label, label.length, &label.label);
            result =
                result == LITRYN_OK ? litryn_vector_append(&s->page_labels, &label, 1) : result;
        }
        if (result == LITRYN_OK && graph.spot_count)
        {
            result = litryn_vector_append(&s->spots, graph.spots, graph.spot_count);
        }
        litryn_library_asset profile;
        if (result == LITRYN_OK && graph.cmyk_profile[0])
        {
            /* The graph located it in this bank, which must still hold those bytes. */
            result = litryn_library_bank_asset(graph.libraries, graph.cmyk_profile, &profile) &&
                             !memcmp(profile.digest, graph.cmyk_profile_digest, 32)
                         ? litryn_vector_append(&s->cmyk_profile, profile.bytes, profile.length)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (result == LITRYN_OK)
    {
        result = assemble(s, source, authored, publishing, publication, texts, count, resources,
                          resource_count, &components, &pages, &inspected);
    }
    litryn_vector_destroy(&inspected);
    litryn_vector_destroy(&pages);
    litryn_vector_destroy(&components);
    if (result != LITRYN_OK)
    {
        if (s->limited)
        {
            result = LITRYN_ERROR_LIMIT;
        }
        litryn_native_scene_destroy(s);
        return result;
    }
    litryn_native_scene_cache_sweep(s->effect_cache);
    s->effect_cache = NULL; /* Borrowed for the build only. */
    s->refusal = NULL;
    *out = s;
    return LITRYN_OK;
}
