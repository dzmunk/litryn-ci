/* Expansion: declarations and instances, references, routes and links, the
 * flattened tree and graph assembly. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* One declared name (declaration_names). */
typedef struct declared_name
{
    const char *id;
    size_t length;
    litryn_authored_origin whole;
} declared_name;

static bool declared_before(const declared_name *a, const declared_name *b)
{
    return a->whole.source_entry != b->whole.source_entry
               ? a->whole.source_entry < b->whole.source_entry
               : a->whole.start < b->whole.start;
}

static int declared_name_order(const void *left, const void *right)
{
    const declared_name *a = left;
    const declared_name *b = right;
    const size_t shorter = a->length < b->length ? a->length : b->length;
    const int bytes = memcmp(a->id, b->id, shorter);
    if (bytes || a->length != b->length)
    {
        return bytes ? bytes : a->length < b->length ? -1 : 1;
    }
    return declared_before(a, b) ? -1 : declared_before(b, a) ? 1 : 0;
}

static size_t declaration_capacity(const litryn_publishing *m)
{
    const size_t commands = m->commands ? litryn_command_manifest_count(m->commands) : 0;
    return m->values.length + m->styles.length + m->owners.length + m->uses.length + commands;
}

static litryn_result collect_names(const litryn_publishing *m, declared_name *names,
                                   size_t *written)
{
    const size_t commands = m->commands ? litryn_command_manifest_count(m->commands) : 0;
    size_t count = 0;
    const litryn_publishing_value *values = m->values.data;
    for (size_t i = 0; i < m->values.length; ++i)
    {
        /* A hidden value (`#N`, an input's binding) has no name to meet. */
        if (litryn_authored_handle_is_valid(values[i].expression) && values[i].id[0] != '#')
        {
            names[count++] =
                (declared_name){values[i].id, strlen(values[i].id), values[i].declaration};
        }
    }
    const litryn_publishing_style *styles = m->styles.data;
    for (size_t i = 0; i < m->styles.length; ++i)
    {
        if (!styles[i].library && styles[i].id[0] != '#')
        {
            names[count++] =
                (declared_name){styles[i].id, strlen(styles[i].id), styles[i].declaration};
        }
    }
    const litryn_publishing_owner *owners = m->owners.data;
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        if (owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && owners[i].id[0] &&
            !owners[i].instance)
        {
            names[count++] =
                (declared_name){owners[i].id, strlen(owners[i].id), owners[i].declaration};
        }
    }
    const litryn_publishing_use *uses = m->uses.data;
    for (size_t i = 0; i < m->uses.length; ++i)
    {
        /* Identical \\use declarations are one (§12): each library's name counts once. */
        size_t first = 0;
        while (strcmp(uses[first].library, uses[i].library))
        {
            ++first;
        }
        if (first == i && uses[i].library[0])
        {
            names[count++] =
                (declared_name){uses[i].library, strlen(uses[i].library), uses[i].declaration};
        }
    }
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < commands; ++i)
    {
        litryn_command_manifest_entry entry;
        r = litryn_command_manifest_entry_at(m->commands, i, &entry);
        if (r == LITRYN_OK)
        {
            names[count++] =
                (declared_name){(const char *)entry.id.data, entry.id.length, entry.whole};
        }
    }
    *written = count;
    return r;
}

/* Among N declarations at least one of the N+1 suffixes 2 through N+2 is free. Only
 * canonical decimal spellings occupy a slot. Command manifest names need not end in NUL. */
static void mark_suffix(const declared_name *name, const char *base, size_t length,
                        unsigned char *used, size_t last)
{
    if (name->length <= length + 1 || name->id[length] != '-' || name->id[length + 1] == '0' ||
        memcmp(name->id, base, length))
    {
        return;
    }
    size_t value = 0;
    for (size_t i = length + 1; i < name->length; ++i)
    {
        const unsigned digit = (unsigned char)name->id[i] - (unsigned)'0';
        if (digit > 9 || value > last / 10 || value * 10 + digit > last)
        {
            return;
        }
        value = value * 10 + digit;
    }
    if (value >= 2)
    {
        used[value - 2] = 1;
    }
}

litryn_result litryn_publish_style_copy_number(const litryn_publishing *m, const char *base,
                                               size_t *number)
{
    const size_t total = declaration_capacity(m);
    if (total > (SIZE_MAX - 1) / (sizeof(declared_name) + 1))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t room = total * sizeof(declared_name) + total + 1;
    declared_name *names = NULL;
    TRY(litryn_allocate(m->allocator, room, _Alignof(declared_name), (void **)&names));
    size_t count = 0;
    const litryn_result r = collect_names(m, names, &count);
    if (r == LITRYN_OK)
    {
        unsigned char *used = (unsigned char *)(names + total);
        memset(used, 0, count + 1);
        const size_t length = strlen(base);
        for (size_t i = 0; i < count; ++i)
        {
            mark_suffix(&names[i], base, length, used, count + 2);
        }
        size_t free_slot = 0;
        while (used[free_slot])
        {
            ++free_slot;
        }
        *number = free_slot + 2;
    }
    litryn_deallocate(m->allocator, names, room, _Alignof(declared_name));
    return r;
}

/* LANGUAGE §12 "Names": `\\let` values (outlines among them), named styles, artworks and
 * commands share one namespace, and a `\\use` may not take a declared name. A name declared twice
 * is refused at its later declaration; a library's are qualified by its name and never meet the
 * document's. */
static litryn_result declaration_names(collector *c)
{
    litryn_publishing *m = c->model;
    const size_t total = declaration_capacity(m);
    if (total < 2)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, total));
    declared_name *names = NULL;
    TRY(litryn_allocate(m->allocator, total * sizeof(*names), _Alignof(declared_name),
                        (void **)&names));
    size_t count = 0;
    const litryn_result r = collect_names(m, names, &count);
    if (r == LITRYN_OK && count > 1)
    {
        qsort(names, count, sizeof(*names), declared_name_order);
        for (size_t i = 1; i < count; ++i)
        {
            if (names[i].length == names[i - 1].length &&
                !memcmp(names[i].id, names[i - 1].id, names[i].length))
            {
                const litryn_authored_origin later = names[i].whole;
                litryn_deallocate(m->allocator, names, total * sizeof(*names),
                                  _Alignof(declared_name));
                c->report.outcome = LITRYN_PUBLISHING_DUPLICATE;
                c->report.origin = later;
                c->report.hint = LITRYN_PUBLISHING_HINT_DECLARATION_NAME;
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_deallocate(m->allocator, names, total * sizeof(*names), _Alignof(declared_name));
    return r;
}

/* Every use's artwork, and the instance of it drawn with the inputs the use gives (LANGUAGE §12
 * "Inputs"), in placement order: the uses an instance holds are placed after it, and reached by
 * this same loop. An artwork reaching itself through its uses is refused first, as its instances
 * would not end (through masks, once they are known, composition_references). */
static litryn_result instantiate(collector *c)
{
    litryn_publishing *m = c->model;
    for (size_t p = 0; p < m->placements.length; ++p)
    {
        litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
        row->artwork = litryn_publish_artwork_named(m, row->artwork_id);
        if (row->artwork == SIZE_MAX && row->use)
        {
            /* A name in a page tree that is no command of it and no declared artwork. */
            return hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_TREE_CHILD);
        }
    }
    const litryn_publishing_owner *owners = m->owners.data;
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        if (owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
            litryn_publish_artwork_reaches(m, i, i, 0))
        {
            c->report.origin = owners[i].whole;
            return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE);
        }
    }
    size_t made_at = 0;
    for (size_t p = 0; p < m->placements.length; ++p)
    {
        litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
        if (row->artwork == SIZE_MAX)
        {
            /* A use an instance holds, placed while it was read. */
            row->artwork = litryn_publish_artwork_named(m, row->artwork_id);
            if (row->artwork == SIZE_MAX && row->use)
            {
                return hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_TREE_CHILD);
            }
        }
        if (row->artwork == SIZE_MAX)
        {
            continue;
        }
        const generated_use *made = c->generated_uses.data;
        while (made_at < c->generated_uses.length && made[made_at].placement < p)
        {
            ++made_at;
        }
        const size_t from = c->bound.length;
        const size_t values_from = m->values.length;
        if (litryn_authored_handle_is_valid(row->call))
        {
            const litryn_publishing_node *nodes = m->nodes.data;
            c->scope = row->node < m->nodes.length
                           ? litryn_publish_owner_scope(c, nodes[row->node].owner)
                           : SIZE_MAX;
            const litryn_result read = litryn_publish_use_inputs(c, p);
            c->scope = SIZE_MAX;
            TRY(read);
        }
        else if (made_at < c->generated_uses.length && made[made_at].placement == p)
        {
            TRY(litryn_publish_generated_use_inputs(c, p, made[made_at]));
        }
        else
        {
            /* A decoration named bare gives no input: none may be required. */
            const litryn_publishing_input *inputs = m->inputs.data;
            for (size_t k = 0; k < m->inputs.length; ++k)
            {
                if (inputs[k].owner == row->artwork && inputs[k].required)
                {
                    return hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_INPUT_REQUIRED);
                }
            }
            continue;
        }
        TRY(litryn_publish_use_instance(c, p, from, values_from));
    }
    return LITRYN_OK;
}

static litryn_result composition_references(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_shape *shapes = m->shapes.data;
    for (size_t i = 0; i < m->shapes.length; ++i)
    {
        if (shapes[i].id[0] && litryn_publish_shape_named(m, shapes[i].id) != i)
        {
            c->report.origin = shapes[i].whole;
            return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_ELEMENT_ID);
        }
    }
    TRY(instantiate(c));
    /* An artwork's groups with `area:` take their box before any outline or matrix is made. */
    TRY(litryn_publish_group_areas(c));
    /* Any number of shapes (DEVELOPMENT "No artificial limits"): flags sized to them, and boolean
     * work bounded per shape rather than shared by the whole document. */
    if (m->shapes.length)
    {
        bool *flags = NULL;
        TRY(litryn_allocate(m->allocator, 2 * m->shapes.length, 1, (void **)&flags));
        memset(flags, 0, 2 * m->shapes.length);
        litryn_result r = LITRYN_OK;
        for (size_t i = 0; r == LITRYN_OK && i < m->shapes.length; ++i)
        {
            c->shape_work = LITRYN_PUBLISHING_SHAPE_WORK;
            r = litryn_publish_resolve_shape(c, i, 0, flags, flags + m->shapes.length);
        }
        litryn_deallocate(m->allocator, flags, 2 * m->shapes.length, 1);
        TRY(r);
    }
    /* An artwork and an outline are both used by writing the name as a command; every declaration
     * shares their namespace. */
    TRY(declaration_names(c));
    TRY(litryn_publish_use_scales(c));
    const litryn_publishing_owner *owners = m->owners.data;
    litryn_publishing_node *nodes = m->nodes.data;
    for (size_t i = 0; i < m->nodes.length; ++i)
    {
        /* The neutral effect names no clip or mask. */
        litryn_publishing_effect *e = litryn_publish_effect_mut(m, i);
        c->report.origin = nodes[i].whole;
        if (e && e->clip_id[0])
        {
            e->clip = litryn_publish_shape_named(m, e->clip_id);
            if (e->clip == SIZE_MAX)
            {
                c->report.origin = e->clip_origin;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN);
            }
        }
        if (e && e->mask_id[0])
        {
            e->mask = litryn_publish_artwork_named(m, e->mask_id);
            if (e->mask == SIZE_MAX)
            {
                c->report.origin = e->mask_origin;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN);
            }
            /* A mask paints its artwork's defaults: no use gives a required input there. */
            const litryn_publishing_input *inputs = m->inputs.data;
            for (size_t k = 0; k < m->inputs.length; ++k)
            {
                if (inputs[k].owner == e->mask && inputs[k].required)
                {
                    return hinted(c, e->mask_origin, LITRYN_PUBLISHING_HINT_INPUT_REQUIRED);
                }
            }
        }
        TRY(litryn_publish_node_matrix(c, nodes, i));
    }
    for (size_t i = 0; i < m->nodes.length; ++i)
    {
        if (litryn_publish_effect_of(m, &nodes[i])->clip_outline)
        {
            TRY(litryn_publish_group_outline(c, nodes, i));
        }
    }
    TRY(litryn_publish_frame_shapes(c));
    TRY(litryn_publish_outline_wraps(c));
    {
        litryn_publishing_placement *placements = m->placements.data;
        const litryn_publishing_node *rows = m->nodes.data;
        const litryn_publishing_owner *all = m->owners.data;
        for (size_t p = 0; p < m->placements.length; ++p)
        {
            TRY(litryn_publish_area_rows(c, p));
            litryn_publishing_placement *row = placements + p;
            TRY(litryn_publish_decoration_layer(c, p));
            if (row->refused)
            {
                c->report.outcome = row->refused_outcome;
                c->report.hint = row->refused_hint;
                c->report.origin = row->refused_origin;
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (row->artwork == SIZE_MAX)
            {
                return hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_ARTWORK_UNKNOWN);
            }
            const litryn_publishing_owner *art = all + row->artwork;
            bool text = false;
            for (size_t at = art->first; at < art->end; ++at)
            {
                text = text || rows[at].kind == LITRYN_PUBLISHING_NODE_TEXT;
            }
            /* A use in text shows its artwork's shapes and images there (litryn_publish_text_uses).
             */
            if (text && all[rows[row->node].owner].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                !all[rows[row->node].owner].used)
            {
                return hinted(c, rows[row->node].whole, LITRYN_PUBLISHING_HINT_NESTED_TEXT);
            }
        }
    }
    /* Measured once every instance is drawn: a use inside an artwork, or in text, sizes it as
     * its instance (child_extent). */
    TRY(litryn_publish_artwork_naturals(c));
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        /* An override names an artwork's text by id: one id, one text. */
        for (size_t at = owners[i].first;
             owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && at < owners[i].end; ++at)
        {
            for (size_t k = owners[i].first;
                 nodes[at].kind == LITRYN_PUBLISHING_NODE_TEXT && k < at; ++k)
            {
                if (nodes[k].kind == LITRYN_PUBLISHING_NODE_TEXT &&
                    !strcmp(nodes[k].id, nodes[at].id))
                {
                    c->report.origin = nodes[at].whole;
                    return refuse(c, LITRYN_PUBLISHING_DUPLICATE,
                                  LITRYN_PUBLISHING_HINT_ELEMENT_ID);
                }
            }
        }
        /* Through masks too, which are known by now. */
        if (owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !owners[i].instance &&
            litryn_publish_artwork_reaches(m, i, i, 0))
        {
            c->report.origin = owners[i].whole;
            return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE);
        }
    }
    return LITRYN_OK;
}

static litryn_result link_frames(collector *c, size_t *incoming);

/* The element ids of the graph's own namespace (LANGUAGE §12 "Names"): a declared page, frame,
 * story or paginate outside artworks (an artwork's ids are private to it), each kind its index in
 * `kinds` (0 page, 1 frame, 2 story, 3 paginate). A paginate's own story shares its paginate's id,
 * and a frame's own text story is `@f`: neither is an element of its own. */
static bool element_row(const litryn_publishing *m, size_t kind, size_t i, const char **id,
                        litryn_authored_origin *whole)
{
    const litryn_publishing_frame *frames = m->frames.data;
    switch (kind)
    {
        case 0:
        {
            const litryn_publishing_page *row = (const litryn_publishing_page *)m->pages.data + i;
            *id = row->id;
            *whole = row->own_origin;
            return !row->occurrence;
        }
        case 1:
        {
            const litryn_publishing_frame *row = frames + i;
            *id = row->id;
            *whole = row->own_origin;
            return !row->generated && !row->instance && !row->occurrence &&
                   !litryn_publish_in_artwork(m, row->node);
        }
        case 2:
        {
            const litryn_publishing_story *row =
                (const litryn_publishing_story *)m->stories.data + i;
            *id = row->id;
            *whole = row->whole;
            return !row->paginated && !row->own && !row->instance &&
                   (row->first_frame == SIZE_MAX || row->first_frame >= m->frames.length ||
                    !litryn_publish_in_artwork(m, frames[row->first_frame].node));
        }
        default:
        {
            const litryn_publishing_sequence *row =
                (const litryn_publishing_sequence *)m->sequences.data + i;
            *id = row->id;
            *whole = row->whole;
            return true;
        }
    }
}

static size_t element_rows(const litryn_publishing *m, size_t kind)
{
    return kind == 0   ? m->pages.length
           : kind == 1 ? m->frames.length
           : kind == 2 ? m->stories.length
                       : m->sequences.length;
}

bool litryn_publishing_element_declared(const void *graph, const char *id)
{
    const litryn_publishing *m = graph;
    for (size_t k = 0; m && id && id[0] && k < 4; ++k)
    {
        for (size_t i = 0; i < element_rows(m, k); ++i)
        {
            const char *named;
            litryn_authored_origin at;
            if (element_row(m, k, i, &named, &at) && !strcmp(named, id))
            {
                return true;
            }
        }
    }
    return false;
}

litryn_publishing_element litryn_publishing_element_find(const litryn_publishing *m, const char *id,
                                                         size_t *row)
{
    for (size_t k = 0; m && id && id[0] && k < 4; ++k)
    {
        for (size_t i = 0; i < element_rows(m, k); ++i)
        {
            const char *named;
            litryn_authored_origin at;
            if (!element_row(m, k, i, &named, &at) || strcmp(named, id))
            {
                continue;
            }
            if (k < 3)
            {
                *row = i;
                return (litryn_publishing_element)(k + 1);
            }
            /* A paginate's text is its own story, named by its story_id. */
            const litryn_publishing_sequence *flow =
                (const litryn_publishing_sequence *)m->sequences.data + i;
            const litryn_publishing_story *stories = m->stories.data;
            for (size_t j = 0; j < m->stories.length; ++j)
            {
                if (stories[j].paginated && !strcmp(stories[j].id, flow->story_id))
                {
                    *row = j;
                    return LITRYN_PUBLISHING_ELEMENT_STORY;
                }
            }
            return LITRYN_PUBLISHING_ELEMENT_NONE;
        }
    }
    return LITRYN_PUBLISHING_ELEMENT_NONE;
}

static litryn_result references(collector *c)
{
    c->indexing = true;
    litryn_vector *tables[] = {&c->model->pages, &c->model->stories, &c->model->frames,
                               &c->model->styles, &c->model->sequences};
    for (size_t t = 0; t < 5; ++t)
    {
        litryn_vector *v = tables[t];
        for (size_t i = 0; i < v->length; ++i)
        {
            const char *id = row_id(v, i);
            const size_t page = t == 4 ? litryn_publish_cfind(c, &c->model->pages, id) : SIZE_MAX;
            if (find(v, id) != i || page != SIZE_MAX)
            {
                c->report.origin =
                    t == 0   ? ((const litryn_publishing_page *)v->data)[i].own_origin
                    : t == 1 ? ((const litryn_publishing_story *)v->data)[i].whole
                    : t == 2 ? ((const litryn_publishing_frame *)v->data)[i].own_origin
                    : t == 3 ? ((const litryn_publishing_style *)v->data)[i].whole
                             : ((const litryn_publishing_sequence *)v->data)[i].whole;
                if (page != SIZE_MAX)
                {
                    /* A paginate and a page of one id: the later in its file. */
                    const litryn_authored_origin seen =
                        ((const litryn_publishing_page *)c->model->pages.data)[page].own_origin;
                    c->report.origin = seen.source_entry == c->report.origin.source_entry &&
                                               seen.start > c->report.origin.start
                                           ? seen
                                           : c->report.origin;
                }
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE,
                              t == 3 ? LITRYN_PUBLISHING_HINT_DECLARATION_NAME
                                     : LITRYN_PUBLISHING_HINT_ELEMENT_ID);
            }
        }
    }
    /* One element-id namespace (LANGUAGE §12): a page, frame, story or paginate named like an
     * element of another kind is a duplicate, at the later declaration in reading order of the
     * kinds (pages, frames, stories, paginates). The paginate beside a page of its id is above. */
    for (size_t k = 1; k < 4; ++k)
    {
        for (size_t i = 0; i < element_rows(c->model, k); ++i)
        {
            const char *id;
            litryn_authored_origin at;
            if (!element_row(c->model, k, i, &id, &at) || !id[0])
            {
                continue;
            }
            for (size_t before = 0; before < k; ++before)
            {
                for (size_t j = 0; j < element_rows(c->model, before); ++j)
                {
                    const char *other;
                    litryn_authored_origin seen;
                    if (element_row(c->model, before, j, &other, &seen) && !strcmp(other, id))
                    {
                        /* The later in its file; across files, this kind's. */
                        c->report.origin =
                            at.source_entry == seen.source_entry && at.start < seen.start ? seen
                                                                                          : at;
                        return refuse(c, LITRYN_PUBLISHING_DUPLICATE,
                                      LITRYN_PUBLISHING_HINT_ELEMENT_ID);
                    }
                }
            }
        }
    }
    litryn_publishing_graphic *graphics = c->model->graphics.data;
    for (size_t i = 0; i < c->model->graphics.length; ++i)
    {
        c->report.origin = graphics[i].whole;
        if (litryn_publish_in_artwork(c->model, graphics[i].node))
        {
            continue;
        }
        TRY(litryn_publish_page_reference(c, graphics[i].page_id, &graphics[i].page,
                                          &graphics[i].sequence));
    }
    litryn_publishing_image *images = c->model->images.data;
    for (size_t i = 0; i < c->model->images.length; ++i)
    {
        c->report.origin = images[i].whole;
        if (litryn_publish_in_artwork(c->model, images[i].node))
        {
            continue;
        }
        TRY(litryn_publish_page_reference(c, images[i].page_id, &images[i].page,
                                          &images[i].sequence));
    }
    TRY(litryn_publish_margin_texts(c));
    TRY(litryn_publish_inline_masks(c));
    TRY(litryn_publish_drawn_pictures(c));
    TRY(litryn_publish_text_uses(c));
    TRY(litryn_publish_generated_pictures(c, false));
    TRY(composition_references(c));
    litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = 0; i < c->model->styles.length; ++i)
    {
        c->report.origin = strcmp(styles[i].id, LITRYN_PUBLISHING_DOCUMENT_STYLE)
                               ? styles[i].whole
                               : c->model->document_style_origin;
        if (styles[i].base_id[0])
        {
            styles[i].base = litryn_publish_cfind(c, &c->model->styles, styles[i].base_id);
            if (styles[i].base == SIZE_MAX && !styles[i].library)
            {
                /* Its `base:` is left out, the style standing on its own (LANGUAGE "Problems and
                 * their stand-ins"). */
                return hinted(c, styles[i].base_origin, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
            }
            if (styles[i].base == SIZE_MAX)
            {
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
            }
        }
        /* A side break needs pages with sides (LANGUAGE §4 rule 7). */
        if ((styles[i].paragraph.specified & (1u << LITRYN_PUBLISHING_BREAK_BEFORE)) &&
            styles[i].paragraph.break_before >= 4 && !c->model->binding)
        {
            return hinted(c,
                          styles[i].library
                              ? styles[i].whole
                              : styles[i].paragraph_values[LITRYN_PUBLISHING_BREAK_BEFORE],
                          LITRYN_PUBLISHING_HINT_SIDE_BREAK);
        }
        /* A drop cap's style names a declared style (LANGUAGE §4). */
        if ((styles[i].paragraph.specified & (1u << LITRYN_PUBLISHING_DROP_CAP_STYLE)) &&
            (!styles[i].paragraph.drop_cap_style ||
             litryn_publish_cfind(c, &c->model->styles, styles[i].paragraph.drop_cap_style) ==
                 SIZE_MAX))
        {
            if (!styles[i].library)
            {
                return hinted(c, styles[i].paragraph_values[LITRYN_PUBLISHING_DROP_CAP_STYLE],
                              LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
            }
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
        /* So does a note's mark style (LANGUAGE §8). */
        if (styles[i].mark_style[0] &&
            litryn_publish_cfind(c, &c->model->styles, styles[i].mark_style) == SIZE_MAX)
        {
            c->report.origin = styles[i].mark_style_origin;
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
        /* So does a label's (LANGUAGE §8). */
        if (styles[i].label_style[0] &&
            litryn_publish_cfind(c, &c->model->styles, styles[i].label_style) == SIZE_MAX)
        {
            c->report.origin = styles[i].label_style_origin;
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
        /* So does a first line's (LANGUAGE §4). */
        if ((styles[i].paragraph.specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)) &&
            (!styles[i].paragraph.first_line_style ||
             litryn_publish_cfind(c, &c->model->styles, styles[i].paragraph.first_line_style) ==
                 SIZE_MAX))
        {
            if (!styles[i].library)
            {
                return hinted(c, styles[i].paragraph_values[LITRYN_PUBLISHING_FIRST_LINE_STYLE],
                              LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
            }
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
    }
    /* A first line's style sets text the line can take (LANGUAGE §4). */
    for (size_t i = 0; i < c->model->styles.length; ++i)
    {
        if ((styles[i].paragraph.specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)) &&
            !litryn_publish_first_line_admits(
                styles, c->model->styles.length,
                litryn_publish_cfind(c, &c->model->styles, styles[i].paragraph.first_line_style)))
        {
            return hinted(c,
                          styles[i].library
                              ? styles[i].whole
                              : styles[i].paragraph_values[LITRYN_PUBLISHING_FIRST_LINE_STYLE],
                          LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE);
        }
    }
    if (c->model->document_style_id[0])
    {
        c->report.origin = c->model->document_style_origin;
        c->model->document_style =
            litryn_publish_cfind(c, &c->model->styles, c->model->document_style_id);
        if (c->model->document_style == SIZE_MAX)
        {
            return hinted(c, c->model->document_style_origin, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
    }
    /* A text owner's or an artwork frame's `text-style:` names a style too, left out where none
     * has its name. */
    const litryn_publishing_story *owners = c->model->stories.data;
    for (size_t i = 0; i < c->model->stories.length; ++i)
    {
        if (owners[i].text_style[0] &&
            litryn_publish_cfind(c, &c->model->styles, owners[i].text_style) == SIZE_MAX)
        {
            return hinted(c, owners[i].text_style_value, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
    }
    const litryn_publishing_furniture *items = c->model->furniture.data;
    for (size_t i = 0; i < c->model->furniture.length; ++i)
    {
        if (!litryn_authored_handle_is_valid(items[i].text_style))
        {
            continue;
        }
        const char *style = "";
        TRY(litryn_publish_qualified_symbol(c, items[i].text_style, &style));
        if (litryn_publish_cfind(c, &c->model->styles, style) == SIZE_MAX)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, items[i].text_style, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
    }
    /* A chain of any length; a style met again on its own walk is a cycle. Each style is walked
     * once: `walk` marks it with the walk that reached it first (0 for none yet). */
    const size_t style_count = c->model->styles.length;
    size_t *walk = NULL;
    if (style_count)
    {
        if (style_count > SIZE_MAX / sizeof(*walk))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_allocate(c->model->allocator, style_count * sizeof(*walk), _Alignof(size_t),
                            (void **)&walk));
        memset(walk, 0, style_count * sizeof(*walk));
    }
    for (size_t i = 0; i < style_count; ++i)
    {
        size_t at = i;
        size_t closing = i;
        while (at != SIZE_MAX && !walk[at])
        {
            walk[at] = i + 1;
            closing = at;
            at = styles[at].base;
        }
        if (at != SIZE_MAX && walk[at] == i + 1)
        {
            /* At the `base:` that closes the circle, which leaving out breaks it. */
            c->report.origin =
                styles[closing].base_origin.length ? styles[closing].base_origin : styles[at].whole;
            litryn_deallocate(c->model->allocator, walk, style_count * sizeof(*walk),
                              _Alignof(size_t));
            return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_STYLE_CYCLE);
        }
    }
    if (walk)
    {
        litryn_deallocate(c->model->allocator, walk, style_count * sizeof(*walk), _Alignof(size_t));
    }
    litryn_publishing_story *s = c->model->stories.data;
    litryn_publishing_sequence *sequences = c->model->sequences.data;
    for (size_t i = 0; i < c->model->stories.length; ++i)
    {
        /* The document's style is the root of every story's paragraph properties:
         * a text owner takes no style of its own (LANGUAGE §6). */
        for (size_t at = c->model->document_style; at != SIZE_MAX; at = styles[at].base)
        {
            litryn_publish_inherit_paragraph(&s[i].paragraph, &styles[at].paragraph);
        }
    }
    for (size_t i = 0; i < c->model->sequences.length; ++i)
    {
        /* One flow per story: story.sequence is derived from this scan. */
        c->report.origin = sequences[i].story_origin;
        const size_t owner = litryn_publish_cfind(c, &c->model->stories, sequences[i].story_id);
        if (owner == SIZE_MAX)
        {
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STORY_UNKNOWN);
        }
        if (s[owner].sequence != SIZE_MAX)
        {
            /* A paginate's story is its own: ids are one each (3271 leaves a later one out). */
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        s[owner].sequence = i;
        sequences[i].story = owner;
    }
    /* How many frames name each as next, sized to the frames (DEVELOPMENT "No artificial limits").
     */
    size_t *incoming = NULL;
    if (c->model->frames.length)
    {
        if (c->model->frames.length > SIZE_MAX / sizeof(size_t))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_allocate(c->model->allocator, c->model->frames.length * sizeof(size_t),
                            _Alignof(size_t), (void **)&incoming));
        memset(incoming, 0, c->model->frames.length * sizeof(size_t));
    }
    const litryn_result linked = link_frames(c, incoming);
    if (incoming)
    {
        litryn_deallocate(c->model->allocator, incoming, c->model->frames.length * sizeof(size_t),
                          _Alignof(size_t));
    }
    return linked;
}

/* Each story's `through:` names its frames in order: every listed frame takes that story and the
 * next one in the list (LANGUAGE §4). A frame is in exactly one list. */
static litryn_result route_frames(collector *c)
{
    litryn_publishing_frame *f = c->model->frames.data;
    litryn_publishing_story *s = c->model->stories.data;
    for (size_t i = 0; i < c->model->stories.length; ++i)
    {
        if (!litryn_authored_handle_is_valid(s[i].route))
        {
            continue;
        }
        litryn_authored_list through;
        TRY(litryn_authored_list_read(c->authored, s[i].route, &through));
        size_t previous = SIZE_MAX;
        for (size_t k = 0; k < through.count; ++k)
        {
            litryn_authored_entry e = {0};
            const char *id = "";
            litryn_authored_origin listed;
            TRY(litryn_authored_list_item(c->authored, &through, k, &e.target));
            if (omitted(c, e.target))
            {
                continue; /* Left out: as if not written. */
            }
            TRY(litryn_publish_symbol(c, e.target, &id));
            TRY(litryn_publish_whole(c, e.target, &listed));
            const size_t at = litryn_publish_cfind(c, &c->model->frames, id);
            if (at == SIZE_MAX)
            {
                c->report.origin = listed;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_FRAME_UNKNOWN);
            }
            if (f[at].story_id[0] || f[at].instance || f[at].generated)
            {
                /* Listed already, this listing is left out; else the frame has text of its own. */
                return hinted(c, listed,
                              f[at].listed.length ? LITRYN_PUBLISHING_HINT_FRAME_THREAD
                                                  : LITRYN_PUBLISHING_HINT_FRAME_OWNER);
            }
            f[at].story_id = s[i].id;
            f[at].listed = listed;
            if (previous != SIZE_MAX)
            {
                f[previous].next_id = f[at].id;
            }
            previous = at;
        }
        s[i].route = litryn_authored_handle_null();
    }
    for (size_t i = 0; i < c->model->frames.length; ++i)
    {
        if (!f[i].story_id[0])
        {
            return hinted(c, f[i].own_origin, LITRYN_PUBLISHING_HINT_FRAME_OWNER);
        }
    }
    return LITRYN_OK;
}

static litryn_result link_frames(collector *c, size_t *incoming)
{
    litryn_publishing_frame *f = c->model->frames.data;
    litryn_publishing_story *s = c->model->stories.data;
    TRY(route_frames(c));
    for (size_t i = 0; i < c->model->frames.length; ++i)
    {
        c->report.origin = f[i].own_origin;
        TRY(litryn_publish_page_reference(c, f[i].page_id, &f[i].page, &f[i].sequence));
        f[i].story = litryn_publish_cfind(c, &c->model->stories, f[i].story_id);
        if (f[i].story == SIZE_MAX)
        {
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STORY_UNKNOWN);
        }
        if (f[i].next_id[0])
        {
            f[i].next = litryn_publish_cfind(c, &c->model->frames, f[i].next_id);
            if (f[i].next == SIZE_MAX || strcmp(f[f[i].next].story_id, f[i].story_id) ||
                ++incoming[f[i].next] > 1)
            {
                c->report.origin = f[i].own_origin;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_FRAME_THREAD);
            }
            if (f[i].grow)
            {
                /* Only its route's last frame fits its text (LANGUAGE §5): an earlier one
                 * passes on what it cannot hold. */
                return hinted(c, f[i].own_origin, LITRYN_PUBLISHING_HINT_FRAME_GROW);
            }
        }
    }
    for (size_t i = 0; i < c->model->frames.length; ++i)
    {
        if (!incoming[i])
        {
            if (s[f[i].story].first_frame != SIZE_MAX)
            {
                c->report.origin = f[i].own_origin;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_FRAME_THREAD);
            }
            s[f[i].story].first_frame = i;
        }
    }
    size_t visited = 0;
    for (size_t i = 0; i < c->model->stories.length; ++i)
    {
        size_t at = s[i].first_frame;
        for (size_t steps = 0; at != SIZE_MAX; ++steps)
        {
            if (steps >= c->model->frames.length)
            {
                c->report.origin = s[i].whole;
                return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_FRAME_THREAD);
            }
            ++visited;
            at = f[at].next;
        }
    }
    if (visited != c->model->frames.length)
    {
        /* A frame no thread from its story's first reaches: the first such. */
        for (size_t i = 0; i < c->model->frames.length; ++i)
        {
            bool reached = false;
            for (size_t k = 0; k < c->model->stories.length && !reached; ++k)
            {
                for (size_t at = s[k].first_frame, steps = 0;
                     at != SIZE_MAX && steps < c->model->frames.length && !reached;
                     at = f[at].next, ++steps)
                {
                    reached = at == i;
                }
            }
            if (!reached)
            {
                c->report.origin = f[i].own_origin;
                break;
            }
        }
        return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_FRAME_THREAD);
    }
    return LITRYN_OK;
}

/* One resolved page being flattened: `paint` counts its leaves from the back. */
typedef struct flatten
{
    collector *c;
    size_t page, owner;
    size_t instance, instances; /* This page's parent items. */
    unsigned paint;
    bool non_printing; /* The document layer being flattened is non-printing. */
    /* The layer of an artwork painting on several that this pass paints, else the default
     * marker (litryn_publishing_layer.part). */
    unsigned part;
} flatten;

static litryn_result layer_row(flatten *f, size_t owner, size_t row_node, size_t object,
                               litryn_publishing_layer_kind layer_kind, unsigned depth,
                               unsigned paint)
{
    TRY(litryn_flow_charge(&f->c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    const litryn_publishing_layer row = {.page = f->page,
                                         .owner = owner,
                                         .node = row_node,
                                         .object = object,
                                         .kind = layer_kind,
                                         .depth = depth,
                                         .paint = paint,
                                         .non_printing = f->non_printing,
                                         .part = f->part};
    if (layer_kind == LITRYN_PUBLISHING_LAYER_REGION || layer_kind == LITRYN_PUBLISHING_LAYER_FRAME)
    {
        ((litryn_publishing_frame *)f->c->model->frames.data)[object].non_printing =
            f->non_printing;
    }
    else if (layer_kind == LITRYN_PUBLISHING_LAYER_ITEM)
    {
        const litryn_publishing_instance *item =
            (const litryn_publishing_instance *)f->c->model->instances.data + object;
        ((litryn_publishing_frame *)f->c->model->frames.data)[item->frame].non_printing =
            f->non_printing;
    }
    return litryn_vector_append(&f->c->model->layers, &row, 1);
}

/* The text of each use of an artwork holding text written in text whose line stands in `frame` on
 * this page, just after that frame's own row and at its depth: it paints over that frame's text,
 * inside the scopes its parent opens (litryn_publishing_instance.in_text). */
static litryn_result hosted_items(flatten *f, size_t owner, size_t frame, unsigned depth)
{
    litryn_publishing *m = f->c->model;
    litryn_publishing_frame *frames = m->frames.data;
    const litryn_publishing_instance *rows = m->instances.data;
    for (size_t i = f->instance; i < f->instance + f->instances; ++i)
    {
        if (rows[i].in_text && rows[i].host == frame)
        {
            frames[rows[i].frame].paint = f->paint;
            TRY(layer_row(f, owner, SIZE_MAX, i, LITRYN_PUBLISHING_LAYER_ITEM, depth, f->paint));
            ++f->paint;
        }
    }
    return LITRYN_OK;
}

/* An occurrence's text: its one generated frame, the body text row. */
static litryn_result flatten_text(flatten *f, size_t owner)
{
    litryn_publishing *m = f->c->model;
    const litryn_publishing_page *page = (const litryn_publishing_page *)m->pages.data + f->page;
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + page->sequence;
    /* The flow's frames are one an occurrence, in order from its first. */
    litryn_publishing_frame *frames = m->frames.data;
    const size_t frame = t->first_frame + (page->occurrence - 1);
    if (!page->occurrence || t->first_frame >= m->frames.length ||
        page->occurrence - 1 >= m->frames.length - t->first_frame || !frames[frame].generated ||
        frames[frame].sequence != page->sequence || frames[frame].occurrence != page->occurrence)
    {
        return LITRYN_OK;
    }
    frames[frame].paint = f->paint;
    TRY(layer_row(f, owner, SIZE_MAX, frame, LITRYN_PUBLISHING_LAYER_REGION, 0, f->paint));
    ++f->paint;
    return hosted_items(f, owner, frame, 0);
}

/* Pre-order is paint order, so one linear pass makes each group contiguous. */
static litryn_result flatten_node(flatten *f, size_t owner, size_t at)
{
    litryn_publishing *m = f->c->model;
    const litryn_publishing_node *row = (const litryn_publishing_node *)m->nodes.data + at;
    switch (row->kind)
    {
        case LITRYN_PUBLISHING_NODE_GROUP:
            return layer_row(f, owner, at, SIZE_MAX, LITRYN_PUBLISHING_LAYER_GROUP, row->depth, 0);
        case LITRYN_PUBLISHING_NODE_TEXT:
            return LITRYN_OK;
        case LITRYN_PUBLISHING_NODE_INSTANCE:
        {
            litryn_publishing_frame *frames = m->frames.data;
            const litryn_publishing_instance *rows = m->instances.data;
            TRY(layer_row(f, owner, at, row->object, LITRYN_PUBLISHING_LAYER_INSTANCE, row->depth,
                          f->paint));
            ++f->paint;
            const litryn_publishing_node *nodes = m->nodes.data;
            for (size_t i = f->instance; i < f->instance + f->instances; ++i)
            {
                /* In one layer's part, the text of that layer's top-level children only. */
                const size_t text = rows[i].resolved.node;
                const size_t layer =
                    text >= m->nodes.length ? m->default_layer : layer_of(m, nodes[text].layer);
                if (rows[i].placement == row->object &&
                    (f->part == LITRYN_PUBLISHING_LAYER_DEFAULT || layer == f->part))
                {
                    frames[rows[i].frame].paint = f->paint;
                    TRY(layer_row(f, owner, SIZE_MAX, i, LITRYN_PUBLISHING_LAYER_ITEM,
                                  row->depth + 1, f->paint));
                    ++f->paint;
                }
            }
            return LITRYN_OK;
        }
        case LITRYN_PUBLISHING_NODE_FRAME:
        {
            ((litryn_publishing_frame *)m->frames.data)[row->object].paint = f->paint;
            TRY(layer_row(f, owner, at, row->object, LITRYN_PUBLISHING_LAYER_FRAME, row->depth,
                          f->paint));
            ++f->paint;
            return hosted_items(f, owner, row->object, row->depth);
        }
        case LITRYN_PUBLISHING_NODE_GRAPHIC:
        {
            litryn_publishing_graphic *rows = m->graphics.data;
            const size_t object = row->object;
            rows[object].paint = f->paint;
            TRY(layer_row(f, owner, at, object, LITRYN_PUBLISHING_LAYER_GRAPHIC, row->depth,
                          f->paint));
            break;
        }
        case LITRYN_PUBLISHING_NODE_IMAGE:
        {
            litryn_publishing_image *rows = m->images.data;
            const size_t object = row->object;
            rows[object].paint = f->paint;
            TRY(layer_row(f, owner, at, object, LITRYN_PUBLISHING_LAYER_IMAGE, row->depth,
                          f->paint));
            break;
        }
    }
    ++f->paint;
    return LITRYN_OK;
}

/* One top-level node's part of a page's paint (flatten_tree): its document layer, the pass that
 * paints it (0 the decorations of the page a page written in a paginate's text takes them from,
 * 1 the page's own decorations, 2 its body or a generated page's text), its owner and the node
 * (SIZE_MAX for the text), and whether it is one layer's part of an artwork painting on several. */
typedef struct paint_part
{
    size_t layer;
    unsigned pass;
    bool split;
    size_t owner, node;
} paint_part;

static int paint_part_order(const void *a, const void *b)
{
    const paint_part *x = a;
    const paint_part *y = b;
    if (x->layer != y->layer)
    {
        return x->layer < y->layer ? -1 : 1;
    }
    if (x->pass != y->pass)
    {
        return x->pass < y->pass ? -1 : 1;
    }
    return x->node < y->node ? -1 : x->node > y->node;
}

/* One owner's top-level nodes for a page, its decorations or the rest, as parts: without
 * document layers one each; with them one in each layer it paints on, a decoration, or a spread's
 * own children, in each its artwork's top-level children are on, any other in its own. */
static litryn_result paint_parts(const litryn_publishing *m, size_t page_index, size_t owner,
                                 bool decorations, unsigned pass, litryn_vector *parts)
{
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_page *page = (const litryn_publishing_page *)m->pages.data + page_index;
    const litryn_publishing_owner *row = (const litryn_publishing_owner *)m->owners.data + owner;
    const litryn_publishing_placement *placements = m->placements.data;
    const unsigned *listed = m->placement_layers.data;
    for (size_t at = row->first; at < row->end; at = nodes[at].end)
    {
        const litryn_publishing_node *n = nodes + at;
        const bool instance = n->kind == LITRYN_PUBLISHING_NODE_INSTANCE && n->object != SIZE_MAX;
        const bool decoration = instance && !placements[n->object].use && n->depth == 0 &&
                                row->kind != LITRYN_PUBLISHING_OWNER_ARTWORK && !n->id[0];
        if (decoration != decorations ||
            (decoration && (!litryn_publish_decoration_on(n, page) || (!pass && n->margin_text))))
        {
            continue;
        }
        paint_part part = {.pass = pass, .owner = owner, .node = at};
        const size_t count = instance ? placements[n->object].layer_count : 0;
        if (!m->document_layers.length || !count)
        {
            part.layer = m->document_layers.length ? layer_of(m, n->layer) : 0;
            TRY(litryn_vector_append(parts, &part, 1));
            continue;
        }
        part.split = count > 1;
        for (size_t k = 0; k < count; ++k)
        {
            part.layer = listed[placements[n->object].first_layer + k];
            TRY(litryn_vector_append(parts, &part, 1));
        }
    }
    return LITRYN_OK;
}

/* Derive every leaf's paint position from the tree, page by page. Without document layers: its
 * decorations first (on a page written in a paginate's text without its own, the paginate's),
 * then a generated page's text or a page's body in source order. With them, the same, layer by
 * layer from the bottom (LANGUAGE §7): each page's parts sorted by layer, the layers its nodes
 * paint on alone visited, however many the document declares. Nothing else orders paint. */
static litryn_result flatten_tree(collector *c)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_instance *instances = m->instances.data;
    const bool *non_printing = m->non_printing.data;
    size_t next_instance = 0;
    litryn_vector parts;
    litryn_result r =
        litryn_vector_init(&parts, m->allocator, sizeof(paint_part), _Alignof(paint_part));
    for (size_t p = 0; r == LITRYN_OK && p < m->pages.length; ++p)
    {
        flatten f = {
            .c = c, .page = p, .owner = pages[p].owner, .part = LITRYN_PUBLISHING_LAYER_DEFAULT};
        while (next_instance < m->instances.length && instances[next_instance].page < p)
        {
            ++next_instance;
        }
        f.instance = next_instance;
        while (f.instance + f.instances < m->instances.length &&
               instances[f.instance + f.instances].page == p)
        {
            ++f.instances;
        }
        litryn_vector_clear(&parts);
        if (pages[p].decorated != SIZE_MAX)
        {
            r = paint_parts(m, p, pages[p].decorated, true, 0, &parts);
        }
        r = r == LITRYN_OK ? paint_parts(m, p, pages[p].owner, true, 1, &parts) : r;
        if (r == LITRYN_OK && pages[p].sequence != SIZE_MAX)
        {
            const litryn_publishing_sequence *t =
                (const litryn_publishing_sequence *)m->sequences.data + pages[p].sequence;
            const paint_part text = {.layer =
                                         m->document_layers.length ? layer_of(m, t->text_layer) : 0,
                                     .pass = 2,
                                     .owner = pages[p].owner,
                                     .node = SIZE_MAX};
            r = litryn_vector_append(&parts, &text, 1);
        }
        else if (r == LITRYN_OK && pages[p].opening != LITRYN_PUBLISHING_PAGE_BLANK)
        {
            /* The blank page before a spread borrows its first page's owner and paints none of
             * it. */
            r = paint_parts(m, p, pages[p].owner, false, 2, &parts);
        }
        if (r == LITRYN_OK && m->document_layers.length && parts.length > 1)
        {
            qsort(parts.data, parts.length, sizeof(paint_part), paint_part_order);
        }
        const paint_part *part = parts.data;
        for (size_t i = 0; r == LITRYN_OK && i < parts.length; ++i)
        {
            f.non_printing = m->document_layers.length && non_printing[part[i].layer];
            if (part[i].node == SIZE_MAX)
            {
                r = flatten_text(&f, part[i].owner);
                continue;
            }
            f.part = part[i].split ? (unsigned)part[i].layer : LITRYN_PUBLISHING_LAYER_DEFAULT;
            const size_t end = ((const litryn_publishing_node *)m->nodes.data)[part[i].node].end;
            for (size_t k = part[i].node; r == LITRYN_OK && k < end; ++k)
            {
                r = flatten_node(&f, part[i].owner, k);
            }
            f.part = LITRYN_PUBLISHING_LAYER_DEFAULT;
        }
    }
    litryn_vector_destroy(&parts);
    return r;
}

/* Which object each relationship belongs to, for the inspector's explanation: its id, or `#N`
 * for node N of this revision when it has none. */
static litryn_result bind_owner(litryn_publishing *m, litryn_publishing_value_binding *b,
                                const litryn_authored_origin whole, const char *id, size_t node)
{
    if (!b->owner[0] && b->origin.start >= whole.start &&
        b->origin.start + b->origin.length <= whole.start + whole.length)
    {
        if (id[0] || node == SIZE_MAX)
        {
            b->owner = id;
        }
        else
        {
            TRY(litryn_publish_held_numbered(m, "#", node, &b->owner));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_bind_owners(litryn_publishing *m)
{
    litryn_publishing_value_binding *rows = m->value_bindings.data;
    const litryn_publishing_frame *frames = m->frames.data;
    const litryn_publishing_graphic *graphics = m->graphics.data;
    const litryn_publishing_image *images = m->images.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_sequence *flows = m->sequences.data;
    const litryn_publishing_page *pages = m->pages.data;
    for (size_t b = 0; b < m->value_bindings.length; ++b)
    {
        for (size_t i = 0; i < m->source_frame_count; ++i)
        {
            TRY(bind_owner(m, rows + b, frames[i].own_origin, frames[i].id, SIZE_MAX));
        }
        for (size_t i = 0; i < m->source_graphic_count; ++i)
        {
            TRY(bind_owner(m, rows + b, graphics[i].whole, graphics[i].id, graphics[i].node));
        }
        for (size_t i = 0; i < m->source_image_count; ++i)
        {
            TRY(bind_owner(m, rows + b, images[i].whole, "", images[i].node));
        }
        for (size_t i = 0; i < m->nodes.length; ++i)
        {
            if (nodes[i].kind == LITRYN_PUBLISHING_NODE_GROUP)
            {
                TRY(bind_owner(m, rows + b, nodes[i].whole, "", i));
            }
        }
        for (size_t i = 0; i < m->sequences.length; ++i)
        {
            TRY(bind_owner(m, rows + b, flows[i].whole, flows[i].id, SIZE_MAX));
        }
        for (size_t i = 0; i < m->pages.length; ++i)
        {
            /* Flow bindings already have their owner above. */
            if (pages[i].sequence == SIZE_MAX)
            {
                TRY(bind_owner(m, rows + b, pages[i].own_origin, pages[i].id, SIZE_MAX));
            }
        }
    }
    return LITRYN_OK;
}

/* Whether a resource row's file is drawn from pixels: a PNG or a JPEG, not a PDF page or an SVG. */
bool litryn_publish_resource_pixels(const litryn_publishing_resource *row)
{
    const size_t n = strlen(row->path);
    return !(n > 4 && (!strcmp(row->path + n - 4, ".pdf") || !strcmp(row->path + n - 4, ".svg")));
}

/* A placed SVG: its drawing paints as native records. */
bool litryn_publish_resource_drawing(const litryn_publishing_resource *row)
{
    const size_t n = strlen(row->path);
    return n > 4 && !strcmp(row->path + n - 4, ".svg");
}

/* How far a stroke may paint beyond its outline, in its own units: five widths, past a miter at
 * limit 4 (two), a square cap, an outside stroke drawn twice as wide (four) and an arrowhead (4.5);
 * false for a width that is not a number of units, and a reach of 0 for one that rounds to none
 * (the language's widths are positive). A box stroked by edge takes its widest painted edge. */
bool litryn_publish_stroke_reach(const litryn_publishing *m, const litryn_publishing_graphic *g,
                                 int64_t *reach)
{
    int64_t widest = INT64_MAX;
    if (g->edges)
    {
        const litryn_publishing_stroke_edges *e =
            (const litryn_publishing_stroke_edges *)m->box_edges.data + g->edges - 1;
        widest = LITRYN_AFFINE_ONE / 1200; /* No edge painted: the fill alone. */
        bool painted = false;
        for (size_t k = 0; k < 4; ++k)
        {
            int64_t w;
            if (!(e->written >> k & 1u) || !e->edge[k].line.painted)
            {
                continue;
            }
            if (litryn_publish_signed_units(e->edge[k].line.width, &w) != LITRYN_OK || w <= 0)
            {
                *reach = 0;
                return true;
            }
            widest = painted && widest > w ? widest : w;
            painted = true;
        }
    }
    else if (litryn_publish_signed_units(g->lengths[4], &widest) != LITRYN_OK)
    {
        return false;
    }
    if (widest <= 0 || widest > (INT64_C(1) << 40))
    {
        *reach = 0;
        return widest <= 0;
    }
    *reach = 5 * widest;
    return true;
}

litryn_result litryn_publish_finish_graph(collector *c)
{
    if (litryn_authored_handle_is_valid(c->model->configuration))
    {
        /* The `\\document` call is the document's style (LANGUAGE §6), after every declared
         * one, so the styles a host lists keep their places without it. */
        TRY(litryn_publish_style_row(c, c->model->configuration, true, c->document_base));
        c->model->document_style_id = LITRYN_PUBLISHING_DOCUMENT_STYLE;
    }
    TRY(references(c));
    TRY(litryn_publish_expand_pages(c));
    c->model->source_story_count = c->model->stories.length;
    TRY(litryn_publish_text_places(c));
    TRY(litryn_publish_anchor_wraps(c));
    if (!c->occurrences || !c->occurrences->omit_furniture)
    {
        TRY(litryn_publish_page_instances(c));
        TRY(litryn_publish_instance_rows(c));
        TRY(flatten_tree(c));
    }
    TRY(litryn_publish_shade_rows(c));
    if (c->model->graphics.length > SIZE_MAX - c->model->frames.length ||
        c->model->images.length > SIZE_MAX - c->model->frames.length - c->model->graphics.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return LITRYN_OK;
}
