/* Expansion: declarations and instances, references, routes and links, expanded pages, the
 * flattened tree and warnings. */
#include "library.h"
#include "litryn/vector.h"
#include "presentation_value.h"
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
    const declared_name *a = left, *b = right;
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
        const size_t from = c->bound.length, values_from = m->values.length;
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
            litryn_publishing_placement *row = placements + p;
            TRY(litryn_publish_area_rows(c, p));
            row = placements + p;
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
            *whole = row->whole;
            return !row->occurrence;
        }
        case 1:
        {
            const litryn_publishing_frame *row = frames + i;
            *id = row->id;
            *whole = row->whole;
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
                c->report.origin = t == 0   ? ((const litryn_publishing_page *)v->data)[i].whole
                                   : t == 1 ? ((const litryn_publishing_story *)v->data)[i].whole
                                   : t == 2 ? ((const litryn_publishing_frame *)v->data)[i].whole
                                   : t == 3
                                       ? ((const litryn_publishing_style *)v->data)[i].whole
                                       : ((const litryn_publishing_sequence *)v->data)[i].whole;
                if (page != SIZE_MAX)
                {
                    /* A paginate and a page of one id: the later in its file. */
                    const litryn_authored_origin seen =
                        ((const litryn_publishing_page *)c->model->pages.data)[page].whole;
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
        size_t at = i, closing = i;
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
            return hinted(c, f[i].whole, LITRYN_PUBLISHING_HINT_FRAME_OWNER);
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
        c->report.origin = f[i].whole;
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
                c->report.origin = f[i].whole;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_FRAME_THREAD);
            }
            if (f[i].grow)
            {
                /* Only its route's last frame fits its text (LANGUAGE §5): an earlier one
                 * passes on what it cannot hold. */
                return hinted(c, f[i].whole, LITRYN_PUBLISHING_HINT_FRAME_GROW);
            }
        }
    }
    for (size_t i = 0; i < c->model->frames.length; ++i)
    {
        if (!incoming[i])
        {
            if (s[f[i].story].first_frame != SIZE_MAX)
            {
                c->report.origin = f[i].whole;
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
                c->report.origin = f[i].whole;
                break;
            }
        }
        return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_FRAME_THREAD);
    }
    return LITRYN_OK;
}

/* The page of a flow's occurrence `occurrence` (one-based). */
static size_t occurrence_page(const litryn_publishing *m, size_t sequence, unsigned occurrence)
{
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + sequence;
    return ((const size_t *)m->occurrence_pages.data)[t->page_map + occurrence - 1];
}

/* What composition found a break to make of flow `sequence`'s occurrence (its marks are ordered,
 * litryn_publishing_occurrences): LITRYN_PUBLISHING_PAGE_OPENED, _BLANK, or zero. */
static unsigned char occurrence_opening(const collector *c, size_t sequence, unsigned occurrence)
{
    const litryn_publishing_occurrences *o = c->occurrences;
    size_t low = 0, high = o && o->marks ? o->mark_count : 0;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const litryn_publishing_page_mark *k = &o->marks[mid];
        if (k->sequence == sequence && k->occurrence == occurrence)
        {
            return (unsigned char)k->kind;
        }
        if (k->sequence < sequence || (k->sequence == sequence && k->occurrence < occurrence))
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return 0;
}

static litryn_result generated_page(collector *c, size_t sequence, const char *stem,
                                    unsigned occurrence)
{
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)c->model->sequences.data + sequence;
    if (c->model->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publishing_page p = {.id = "",
                                .width = t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                                .height = t->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT],
                                .whole = t->whole,
                                .sequence = sequence,
                                .decorated = SIZE_MAX,
                                .call = litryn_authored_handle_null(),
                                .occurrence = occurrence,
                                .opening = occurrence_opening(c, sequence, occurrence),
                                .owner = t->owner};
    memcpy(p.margins, t->lengths + LITRYN_PUBLISHING_MARGIN_TOP, sizeof(p.margins));
    memcpy(p.bleed, t->bleed, sizeof(p.bleed));
    {
        const litryn_publishing_edges *slug[] = {&c->model->document_slug};
        litryn_publish_edges_for(
            slug, 1, c->model->binding ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE,
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}}, p.slug);
    }
    TRY(litryn_publish_held_numbered(c->model, stem, occurrence, &p.id));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&c->model->pages, &p, 1);
}

/* The blank page before root spread `first`'s first page, on its paper: no content and no
 * decorations, never source. */
static litryn_result spread_blank(collector *c, const litryn_publishing_page *first)
{
    litryn_publishing *m = c->model;
    if (m->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_publishing_page p = {.id = "",
                                .width = first->width,
                                .height = first->height,
                                .whole = first->spread,
                                .declaration = first->spread,
                                .sequence = SIZE_MAX,
                                .owner = first->owner,
                                .decorated = SIZE_MAX,
                                .call = litryn_authored_handle_null(),
                                .opening = LITRYN_PUBLISHING_PAGE_BLANK,
                                .bleed_edges = first->bleed_edges,
                                .margin_edges = first->margin_edges};
    memcpy(p.margins, first->margins, sizeof(p.margins));
    memcpy(p.bleed, first->bleed, sizeof(p.bleed));
    memcpy(p.slug, first->slug, sizeof(p.slug));
    size_t blanks = 0;
    const litryn_publishing_page *pages = m->pages.data;
    for (size_t k = 0; k < m->pages.length; ++k)
    {
        blanks += pages[k].sequence == SIZE_MAX && pages[k].opening == LITRYN_PUBLISHING_PAGE_BLANK;
    }
    TRY(litryn_publish_held_numbered(m, "@blank", blanks + 1, &p.id));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&m->pages, &p, 1);
}

/* Resolve occurrence counts, then rebuild page order with every flow's group at
 * its declaration position and append each flow's body frames. */
static litryn_result expand(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_sequence *sequences = m->sequences.data;
    const litryn_publishing_story *stories = m->stories.data;
    const size_t count = m->sequences.length;
    const bool counted = c->occurrences && c->occurrences->counts;
    if (counted && c->occurrences->count != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Marks are ordered by flow and occurrence, each one kind, on a flow of this graph. */
    for (size_t i = 0; c->occurrences && c->occurrences->marks && i < c->occurrences->mark_count;
         ++i)
    {
        const litryn_publishing_page_mark *k = &c->occurrences->marks[i];
        const litryn_publishing_page_mark *before = i ? k - 1 : NULL;
        if (k->sequence >= count || !k->occurrence ||
            (k->kind != LITRYN_PUBLISHING_PAGE_OPENED && k->kind != LITRYN_PUBLISHING_PAGE_BLANK) ||
            (before && (before->sequence > k->sequence ||
                        (before->sequence == k->sequence && before->occurrence >= k->occurrence))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_publishing_sequence *t = sequences + i;
        t->minimum = stories[t->story].first_frame == SIZE_MAX;
        const unsigned floor = t->minimum;
        t->occurrences = floor;
        if (counted)
        {
            if (c->occurrences->counts[i] < floor)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            t->occurrences = c->occurrences->counts[i];
        }
    }
    m->occurrence_pages.length = 0;
    litryn_vector declared = m->pages;
    /* Every page must be numberable: refuse before generating any (DEVELOPMENT "No artificial
     * limits"). */
    size_t total = declared.length;
    for (size_t i = 0; i < count; ++i)
    {
        if (sequences[i].occurrences > LITRYN_PUBLISHING_PAGE_NUMBERS - total)
        {
            return LITRYN_ERROR_LIMIT;
        }
        total += sequences[i].occurrences;
    }
    /* Where each declared page lands among all pages, sized to them (DEVELOPMENT "No artificial
     * limits"). */
    size_t *map = NULL;
    const size_t map_bytes = declared.length * sizeof(size_t);
    if (declared.length > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (map_bytes)
    {
        TRY(litryn_allocate(m->allocator, map_bytes, _Alignof(size_t), (void **)&map));
    }
    litryn_result r = litryn_vector_init(&m->pages, m->allocator, sizeof(litryn_publishing_page),
                                         _Alignof(litryn_publishing_page));
    if (r != LITRYN_OK)
    {
        m->pages = declared;
        if (map)
        {
            litryn_deallocate(m->allocator, map, map_bytes, _Alignof(size_t));
        }
        return r;
    }
    const litryn_publishing_page *written = declared.data;
    size_t slot = 0; /* Declared pages placed so far: a flow's `position` counts these. */
    for (size_t at = 0; r == LITRYN_OK && at <= declared.length; ++at)
    {
        /* A page written inside a paginate's text is placed with that flow, below. */
        if (at < declared.length && written[at].inserted)
        {
            continue;
        }
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            if (sequences[i].position != slot)
            {
                continue;
            }
            sequences[i].first_page = sequences[i].occurrences ? m->pages.length : SIZE_MAX;
            sequences[i].page_map = m->occurrence_pages.length;
            /* Its pages are named `@id/occurrence`. */
            const char *parts[] = {"@", sequences[i].id, "/"};
            const char *stem = NULL;
            r = sequences[i].occurrences ? litryn_publish_held_join(m, parts, 3, &stem) : r;
            /* A spread written in its text waits for a left page with a binding (LANGUAGE §4
             * rule 3): it and what follows it in source then stand after a later occurrence. */
            unsigned wait = 0;
            for (unsigned k = 1; r == LITRYN_OK && k <= sequences[i].occurrences; ++k)
            {
                const size_t page = m->pages.length;
                r = litryn_vector_append(&m->occurrence_pages, &page, 1);
                if (r == LITRYN_OK)
                {
                    r = generated_page(c, i, stem, k);
                }
                /* Then the pages written in its text whose position falls on this occurrence. */
                size_t ordinal = 0;
                for (size_t j = 0; r == LITRYN_OK && j < declared.length; ++j)
                {
                    if (!written[j].inserted)
                    {
                        continue;
                    }
                    const size_t mine = ordinal++;
                    if (written[j].inserted != i + 1)
                    {
                        continue;
                    }
                    unsigned after = c->occurrences && c->occurrences->after &&
                                             mine < c->occurrences->after_count
                                         ? c->occurrences->after[mine]
                                         : 0;
                    if (!after || after > sequences[i].occurrences)
                    {
                        after = sequences[i].occurrences;
                    }
                    after = after < wait ? wait : after;
                    if (after != k)
                    {
                        continue;
                    }
                    if (m->binding && written[j].spread.length &&
                        (m->pages.length % 2 == 0) != m->first_page_left)
                    {
                        if (k < sequences[i].occurrences)
                        {
                            /* Its text fills the next page first. */
                            wait = k + 1;
                            continue;
                        }
                        /* The text ends on a page before a right one: one blank page. */
                        r = spread_blank(c, written + j);
                        if (r != LITRYN_OK)
                        {
                            break;
                        }
                    }
                    if (m->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
                    {
                        r = LITRYN_ERROR_LIMIT;
                        break;
                    }
                    map[j] = m->pages.length;
                    r = litryn_vector_append(&m->pages, written + j, 1);
                }
            }
        }
        if (r == LITRYN_OK && at < declared.length)
        {
            ++slot;
            /* With a binding a root spread starts on a left page: one blank page before it when
             * it would start on a right one (LANGUAGE §4 rule 3). */
            if (m->binding && written[at].spread.length &&
                (m->pages.length % 2 == 0) != m->first_page_left)
            {
                r = spread_blank(c, written + at);
                if (r != LITRYN_OK)
                {
                    break;
                }
            }
            if (m->pages.length >= LITRYN_PUBLISHING_PAGE_NUMBERS)
            {
                r = LITRYN_ERROR_LIMIT;
                break;
            }
            map[at] = m->pages.length;
            r = litryn_vector_append(&m->pages, (const litryn_publishing_page *)declared.data + at,
                                     1);
        }
    }
    litryn_vector_destroy(&declared);
    if (r != LITRYN_OK)
    {
        if (map)
        {
            litryn_deallocate(m->allocator, map, map_bytes, _Alignof(size_t));
        }
        return r;
    }
    litryn_publishing_frame *frames = m->frames.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        frames[i].page = frames[i].sequence != SIZE_MAX
                             ? occurrence_page(m, frames[i].sequence, frames[i].occurrence)
                             : map[frames[i].page];
    }
    litryn_publishing_graphic *graphics = m->graphics.data;
    for (size_t i = 0; i < m->graphics.length; ++i)
    {
        if (litryn_publish_in_artwork(m, graphics[i].node))
        {
            continue;
        }
        graphics[i].page = graphics[i].sequence != SIZE_MAX
                               ? occurrence_page(m, graphics[i].sequence, graphics[i].occurrence)
                               : map[graphics[i].page];
    }
    litryn_publishing_image *images = m->images.data;
    for (size_t i = 0; i < m->images.length; ++i)
    {
        if (litryn_publish_in_artwork(m, images[i].node))
        {
            continue;
        }
        images[i].page = images[i].sequence != SIZE_MAX
                             ? occurrence_page(m, images[i].sequence, images[i].occurrence)
                             : map[images[i].page];
    }
    if (map)
    {
        litryn_deallocate(m->allocator, map, map_bytes, _Alignof(size_t));
    }
    m->source_graphic_count = m->graphics.length;
    m->source_image_count = m->images.length;
    m->source_frame_count = m->frames.length;
    /* With a binding, a page's side follows from its place (LANGUAGE §7), and its margins are
     * those of its side. */
    {
        litryn_publishing_page *all = m->pages.data;
        const litryn_publishing_sequence *flows = m->sequences.data;
        for (size_t k = 0; m->binding && k < m->pages.length; ++k)
        {
            all[k].side = (k % 2 == 0) != m->first_page_left ? LITRYN_PUBLISHING_SIDE_RIGHT
                                                             : LITRYN_PUBLISHING_SIDE_LEFT;
            const size_t flow = all[k].sequence != SIZE_MAX ? all[k].sequence
                                : all[k].inserted           ? all[k].inserted - 1
                                                            : SIZE_MAX;
            const litryn_publishing_edges *levels[] = {
                &m->document_margin, flow != SIZE_MAX ? &flows[flow].margin_edges : NULL,
                all[k].sequence == SIZE_MAX ? &all[k].margin_edges : NULL};
            litryn_publish_margins_for(levels, 3, all[k].side, all[k].width, all[k].height,
                                       all[k].margins);
            /* Its bleed and slug by edge too: inside and outside follow the side. */
            const litryn_publishing_edges *bleeds[] = {
                &m->document_bleed, flow != SIZE_MAX ? &flows[flow].bleed_edges : NULL,
                all[k].sequence == SIZE_MAX ? &all[k].bleed_edges : NULL};
            const litryn_publishing_edges *slug[] = {&m->document_slug};
            const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
            litryn_publish_edges_for(bleeds, 3, all[k].side, zero, all[k].bleed);
            litryn_publish_edges_for(slug, 1, all[k].side, zero, all[k].slug);
            litryn_publish_spine_bleed(all[k].spine, all[k].bleed);
        }
        /* A page's leaf placed by `area:` was read as on a right page: on a left page it takes
         * that box of its own side (LANGUAGE §5, §7). */
        litryn_publishing_frame *placed_frames = m->frames.data;
        for (size_t i = 0; m->binding && i < m->frames.length; ++i)
        {
            litryn_publishing_frame *f = placed_frames + i;
            if (f->area && !f->generated && !litryn_publish_in_artwork(m, f->node) &&
                f->page < m->pages.length && all[f->page].side == LITRYN_PUBLISHING_SIDE_LEFT &&
                !litryn_publish_area_rect(f->area, all[f->page].width, all[f->page].height,
                                          all[f->page].bleed, all[f->page].margins, f->lengths))
            {
                return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            }
        }
        litryn_publishing_graphic *placed_graphics = m->graphics.data;
        for (size_t i = 0; m->binding && i < m->graphics.length; ++i)
        {
            litryn_publishing_graphic *g = placed_graphics + i;
            if (g->area && !litryn_publish_in_artwork(m, g->node) && g->page < m->pages.length &&
                all[g->page].side == LITRYN_PUBLISHING_SIDE_LEFT &&
                !litryn_publish_area_rect(g->area, all[g->page].width, all[g->page].height,
                                          all[g->page].bleed, all[g->page].margins, g->lengths))
            {
                return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            }
        }
    }
    /* Page numbers (LANGUAGE §7): every page counts, in page order, from 1; a producer's
     * `start:` sets the count at its first page; the numbering is the page's own, else its
     * paginate's, else the document's, else arabic. */
    {
        litryn_publishing_page *all = m->pages.data;
        const litryn_publishing_sequence *flows = m->sequences.data;
        unsigned number = 0;
        for (size_t k = 0; k < m->pages.length; ++k)
        {
            litryn_publishing_page *page = all + k;
            const size_t flow = page->sequence != SIZE_MAX ? page->sequence
                                : page->inserted           ? page->inserted - 1
                                                           : SIZE_MAX;
            const litryn_publishing_numbering *own =
                page->sequence == SIZE_MAX ? &page->numbering : NULL;
            const litryn_publishing_numbering *chosen =
                own && own->style                                 ? own
                : flow != SIZE_MAX && flows[flow].numbering.style ? &flows[flow].numbering
                : m->document_numbering.style                     ? &m->document_numbering
                                                                  : NULL;
            const litryn_publishing_numbering arabic = {.style =
                                                            LITRYN_PUBLISHING_NUMBERING_ARABIC};
            const unsigned start = own && own->start ? own->start
                                   : page->sequence != SIZE_MAX && page->occurrence == 1
                                       ? flows[page->sequence].numbering.start
                                       : 0;
            /* A page number holds 4294967295 at most, and numbers nothing past it. */
            number = start ? start : number < UINT_MAX ? number + 1 : number;
            const litryn_publishing_numbering *format = chosen ? chosen : &arabic;
            page->number = number;
            page->label_style = format->style;
            page->label_prefix = format->prefix_length;
            TRY(litryn_publish_page_label(m, format, number, &page->label));
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_publishing_sequence *t = sequences + i;
        if (!t->occurrences)
        {
            continue;
        }
        litryn_quantity_length width = {0};
        litryn_quantity_length height = {0};
        if (!litryn_publish_sequence_body(t, &width, &height))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_story *story = (litryn_publishing_story *)m->stories.data + t->story;
        size_t last = story->first_frame;
        for (size_t at = last; at != SIZE_MAX;
             at = ((litryn_publishing_frame *)m->frames.data)[at].next)
        {
            last = at;
        }
        /* One text area a page: the page minus the flow's margins, in its columns. */
        t->first_frame = m->frames.length;
        for (unsigned k = 1; k <= t->occurrences; ++k)
        {
            const size_t on = occurrence_page(m, i, k);
            /* A blank page a side break inserts carries nothing, column rules included. */
            const bool blank = ((const litryn_publishing_page *)m->pages.data)[on].opening ==
                               LITRYN_PUBLISHING_PAGE_BLANK;
            litryn_publishing_frame g = {.id = "",
                                         .page_id = "",
                                         .story_id = "",
                                         .next_id = "",
                                         .shape_id = "",
                                         .page = on,
                                         .story = t->story,
                                         .next = m->frames.length + 1,
                                         .sequence = i,
                                         .occurrence = k,
                                         .generated = true,
                                         .columns = t->columns,
                                         .column_balance = t->column_balance,
                                         .rule_box = blank ? 0 : t->rule_box,
                                         .node = SIZE_MAX,
                                         .whole = t->whole};
            /* The occurrence's frame is named as its page is, `@id/occurrence`. */
            g.page_id = ((const litryn_publishing_page *)m->pages.data)[g.page].id;
            g.id = g.page_id;
            g.story_id = story->id;
            /* On a left page the side's margins: inside and outside trade places. */
            const bool left = ((const litryn_publishing_page *)m->pages.data)[g.page].side ==
                              LITRYN_PUBLISHING_SIDE_LEFT;
            const litryn_quantity_length *margins =
                left ? t->margins_left : t->lengths + LITRYN_PUBLISHING_MARGIN_TOP;
            litryn_quantity_length measure = width;
            if (left && !(litryn_publish_difference(t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                                                    margins[3], &measure) &&
                          litryn_publish_difference(measure, margins[1], &measure)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            g.lengths[LITRYN_PUBLISHING_X] = margins[3];
            g.lengths[LITRYN_PUBLISHING_Y] = t->lengths[LITRYN_PUBLISHING_MARGIN_TOP];
            g.lengths[LITRYN_PUBLISHING_WIDTH] = measure;
            g.lengths[LITRYN_PUBLISHING_HEIGHT] = height;
            g.lengths[LITRYN_PUBLISHING_INSET] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            g.lengths[LITRYN_PUBLISHING_GUTTER] = t->lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER];
            TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
            TRY(litryn_vector_append(&m->frames, &g, 1));
        }
        if (m->frames.length > t->first_frame)
        {
            ((litryn_publishing_frame *)m->frames.data)[m->frames.length - 1].next = SIZE_MAX;
        }
        litryn_publishing_frame *all = m->frames.data;
        if (last == SIZE_MAX)
        {
            story->first_frame = t->first_frame;
        }
        else
        {
            all[last].next = t->first_frame;
        }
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
            TRY(bind_owner(m, rows + b, frames[i].whole, frames[i].id, SIZE_MAX));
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
            TRY(bind_owner(m, rows + b, pages[i].whole, pages[i].id, SIZE_MAX));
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

litryn_result litryn_publish_warn(collector *c, litryn_publishing_warning_kind kind,
                                  litryn_authored_origin origin)
{
    if (origin.source_entry || !origin.length)
    {
        return LITRYN_OK; /* An included file's or a library's: its own document warns. */
    }
    const litryn_publishing_warning *seen = c->model->warnings.data;
    for (size_t i = 0; i < c->model->warnings.length; ++i)
    {
        if (seen[i].kind == kind && seen[i].origin.start == origin.start)
        {
            return LITRYN_OK; /* A decoration repeats its shape on every page: one warning. */
        }
    }
    const litryn_publishing_warning w = {.kind = kind, .origin = origin};
    return litryn_vector_append(&c->model->warnings, &w, 1);
}

/* A script names a style as a string, `style = 'note'`: a style quoted in the main file's Lua (a
 * \\command's body or a \\lua island) is used, as far as a warning can tell without running
 * anything. Quoted anywhere else (`title: "accent"`) it is text, which applies no style. Read only
 * while some style is not named otherwise. */
static litryn_result quoted_styles(collector *c, unsigned char *used)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_style *styles = m->styles.data;
    const size_t length = litryn_source_length(m->source);
    const size_t main_entry = litryn_authored_result_main_entry(c->authored);
    void *bytes = NULL;
    if (!length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_BYTES, length));
    TRY(litryn_allocate(m->allocator, length, 1, &bytes));
    litryn_result s = litryn_source_copy(m->source, m->revision, 0, length, bytes);
    const unsigned char *text = bytes;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         s == LITRYN_OK && litryn_authored_result_next_node(c->authored, &h);)
    {
        litryn_authored_node_info n;
        s = litryn_authored_result_node(c->authored, h, &n);
        for (size_t k = 0; s == LITRYN_OK && k < n.origin_count; ++k)
        {
            litryn_authored_origin o;
            s = litryn_authored_result_origin(c->authored, h, k, &o);
            if (s != LITRYN_OK || o.role != LITRYN_AUTHORED_ORIGIN_LUA_BODY ||
                o.source_entry != main_entry || o.start > length || o.length > length - o.start)
            {
                continue;
            }
            for (size_t i = 0; i < m->styles.length; ++i)
            {
                const size_t id = strlen(styles[i].id);
                for (size_t at = o.start; !used[i] && id && at + id + 2 <= o.start + o.length; ++at)
                {
                    used[i] = (text[at] == '\'' || text[at] == '"') &&
                              text[at + id + 1] == text[at] &&
                              !memcmp(text + at + 1, styles[i].id, id);
                }
            }
        }
    }
    litryn_deallocate(m->allocator, bytes, length, 1);
    return s;
}

/* In source order, then by kind: few, so an insertion sort. */
void litryn_publish_sort_warnings(litryn_publishing *m)
{
    litryn_publishing_warning *w = m->warnings.data;
    for (size_t i = 1; i < m->warnings.length; ++i)
    {
        const litryn_publishing_warning held = w[i];
        size_t k = i;
        while (k && (w[k - 1].origin.start > held.origin.start ||
                     (w[k - 1].origin.start == held.origin.start && w[k - 1].kind > held.kind)))
        {
            w[k] = w[k - 1];
            --k;
        }
        w[k] = held;
    }
}

/* Whether a < b, both absolute lengths. */
bool litryn_publish_length_before(litryn_quantity_length a, litryn_quantity_length b)
{
    litryn_quantity_order order;
    return litryn_quantity_compare(
               (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
               (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
               &order) == LITRYN_OK &&
           order.outcome == LITRYN_QUANTITY_EVALUATED && order.order < 0;
}

litryn_quantity_length litryn_publish_length_sum(litryn_quantity_length a, litryn_quantity_length b,
                                                 bool subtract, bool *ok)
{
    litryn_quantity out = {0};
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_INVALID_VALUE;
    *ok = litryn_quantity_binary((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 subtract ? LITRYN_AUTHORED_OPERATOR_SUBTRACT
                                          : LITRYN_AUTHORED_OPERATOR_ADD,
                                 &outcome, &out) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED && out.kind == LITRYN_QUANTITY_LENGTH;
    return out.as.length;
}

/* Whether an element reading `classes`, and of the box and object classes only the names in
 * `only` (NULL-terminated; NULL for every one), reads the property `key` of class `kind`. */
static bool reads_property(unsigned classes, const char *const *only, litryn_property_class kind,
                           const char *key)
{
    if (!(classes & (1u << kind)))
    {
        return false;
    }
    if (!only || (kind != LITRYN_PROPERTY_BOX && kind != LITRYN_PROPERTY_OBJECT))
    {
        return true;
    }
    for (; *only; ++only)
    {
        if (!strcmp(*only, key))
        {
            return true;
        }
    }
    return false;
}

/* Whether an object reading its options `names` (`count` of them) reads `key` as an object. */
static bool object_reads(const char *const *names, size_t count, const char *key)
{
    for (size_t n = 0; n < count; ++n)
    {
        if (!strcmp(names[n], key) && litryn_publish_object_property(key))
        {
            return true;
        }
    }
    return false;
}

/* Whether a library's style `t` sets anything its element reads: an element reading `classes`
 * (`only` as for reads_property), or an object reading `names`. Its values hold no handle into
 * this source: it is read by what it sets, as its library read it (text and paragraph
 * properties, its composition, the paragraph box, litryn_publish_style_object's other object
 * properties). */
static bool library_applies(const collector *c, const litryn_publishing_style *t, unsigned classes,
                            const char *const *only, const char *const *names, size_t count)
{
    const litryn_library_style *l = t->library;
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    /* Its other object properties; its inset (a box property) and overprint (a text property)
     * are read with those classes. */
    const unsigned object =
        t->object ? rows[t->object - 1].set & ~((1u << LITRYN_PUBLISHING_OBJECT_INSET) |
                                                (1u << LITRYN_PUBLISHING_OBJECT_OVERPRINT))
                  : 0u;
    if (names)
    {
        for (size_t k = 0; k < l->typed_count; ++k)
        {
            if (l->typed[k].kind == LITRYN_PRESENTATION_OVERPRINT &&
                object_reads(names, count, "overprint"))
            {
                return true;
            }
        }
        for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
        {
            if ((l->box_set & (1u << k)) &&
                object_reads(names, count, litryn_property_name(LITRYN_PROPERTY_BOX, k)))
            {
                return true;
            }
        }
        for (unsigned k = 0; k < LITRYN_PUBLISHING_OBJECT_PARTS; ++k)
        {
            if (((object >> k) & 1u) && object_reads(names, count, object_parts[k]))
            {
                return true;
            }
        }
        return false;
    }
    if ((l->typed_count && (classes & (1u << LITRYN_PROPERTY_TEXT))) ||
        (t->paragraph.specified && (classes & (1u << LITRYN_PROPERTY_PARAGRAPH))) ||
        (litryn_authored_handle_is_valid(l->composition) &&
         (classes & (1u << LITRYN_PROPERTY_COMPOSITION))))
    {
        return true;
    }
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BOX_PROPERTIES; ++k)
    {
        if ((l->box_set & (1u << k)) &&
            reads_property(classes, only, LITRYN_PROPERTY_BOX,
                           litryn_property_name(LITRYN_PROPERTY_BOX, k)))
        {
            return true;
        }
    }
    for (unsigned k = 0; k < LITRYN_PUBLISHING_OBJECT_PARTS; ++k)
    {
        if (((object >> k) & 1u) &&
            reads_property(classes, only, LITRYN_PROPERTY_OBJECT, object_parts[k]))
        {
            return true;
        }
    }
    return false;
}

/* Room in the style reads (collector.style_marks) for every style declared so far: a byte for
 * each option of a document style's own call, and whether a use reaches it. */
litryn_result litryn_publish_style_mark_room(collector *c)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = c->style_offsets.length; i < c->model->styles.length; ++i)
    {
        size_t entries = 0;
        if (!styles[i].library && litryn_authored_handle_is_valid(styles[i].call))
        {
            litryn_authored_node_info call;
            TRY(node(c, styles[i].call, &call));
            entries = call.entry_count;
        }
        const size_t offset = c->style_marks.length;
        if (entries > SIZE_MAX - offset)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_vector_reserve(&c->style_marks, offset + entries));
        if (entries)
        {
            memset((unsigned char *)c->style_marks.data + offset, 0, entries);
        }
        c->style_marks.length = offset + entries;
        TRY(litryn_vector_append(&c->style_offsets, &offset, 1));
        const unsigned char unseen = 0;
        TRY(litryn_vector_append(&c->style_seen, &unseen, 1));
    }
    return LITRYN_OK;
}

/* What one use of the style `at` applies on its element (LANGUAGE §6): an element reading
 * `classes` (of the box and object classes only `only`), or, with `names` (`count` of them), an
 * object reading those options as an object (litryn_publish_object_property), through the style's
 * `base:` chain. *any says whether it applies anything at all, or sets nothing: a style of no
 * property (one whose last was just taken away) applies nothing anywhere, which is no property in
 * the wrong place. Each document style of the chain is seen, and each of its own options the
 * element reads is marked read (style_warnings). */
litryn_result litryn_publish_style_applies(collector *c, size_t at, unsigned classes,
                                           const char *const *only, const char *const *names,
                                           size_t count, bool *any)
{
    *any = false;
    bool sets = false;
    TRY(litryn_publish_style_mark_room(c));
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t steps = 0; at < c->model->styles.length && steps < c->model->styles.length; ++steps)
    {
        const litryn_publishing_style *t = styles + at;
        ((unsigned char *)c->style_seen.data)[at] = 1;
        if (t->library)
        {
            sets = true;
            *any = *any || library_applies(c, t, classes, only, names, count);
        }
        else if (litryn_authored_handle_is_valid(t->call))
        {
            litryn_authored_node_info call;
            TRY(node(c, t->call, &call));
            /* A call with no entries owns no marks, and the store may still be empty (null). */
            unsigned char *marks = call.entry_count
                                       ? (unsigned char *)c->style_marks.data +
                                             ((const size_t *)c->style_offsets.data)[at]
                                       : NULL;
            for (size_t i = 0; i < call.entry_count; ++i)
            {
                litryn_authored_entry e;
                litryn_authored_node_info target;
                TRY(litryn_authored_result_entry(c->authored, t->call, i, &e));
                if (omitted(c, e.target))
                {
                    continue; /* Left out: as if not written. */
                }
                TRY(node(c, e.target, &target));
                if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
                    target.kind != LITRYN_AUTHORED_BINDING)
                {
                    continue;
                }
                const char *key = "";
                TRY(litryn_publish_option_key(c, e.target, &key));
                const litryn_property_class k =
                    litryn_property_class_of((const unsigned char *)key, strlen(key));
                if (k == LITRYN_PROPERTY_UNKNOWN)
                {
                    continue;
                }
                sets = true;
                if (names ? object_reads(names, count, key) : reads_property(classes, only, k, key))
                {
                    /* A wrap option is read where its object wraps (wrap_supplied). */
                    *any = true;
                    marks[i] = marks[i] || !litryn_publish_wrap_family(key);
                }
            }
        }
        at = t->base_id[0] ? find(&c->model->styles, t->base_id) : SIZE_MAX;
    }
    *any = *any || !sets;
    return LITRYN_OK;
}

/* The property classes each styled element reads (LANGUAGE §6 "Option classes"). */
#define TEXT_ONLY (1u << LITRYN_PROPERTY_TEXT)
#define ROW_CLASSES \
    (TEXT_ONLY | (1u << LITRYN_PROPERTY_PARAGRAPH) | (1u << LITRYN_PROPERTY_COMPOSITION) | \
     (1u << LITRYN_PROPERTY_BOX))
#define TABLE_CLASSES (ROW_CLASSES | (1u << LITRYN_PROPERTY_COUNTER))
#define BLOCK_CLASSES TABLE_CLASSES
#define FIGURE_CLASSES ((1u << LITRYN_PROPERTY_COUNTER) | (1u << LITRYN_PROPERTY_OBJECT))
/* Of the box and object classes, what a row, a table, a cell and a figure read. */
static const char *const row_box[] = {"fill", "stroke", NULL};
static const char *const table_box[] = {"fill", "stroke", "corner", NULL};
static const char *const cell_box[] = {"fill", "stroke", "corner", "inset", NULL};
static const char *const figure_object[] = {"wrap", "wrap-gap", "wrap-side", NULL};
/* Every class an object reads by name somewhere (litryn_publish_object_style holds each object's
 * names). */
#define OBJECT_CLASSES ((1u << LITRYN_PROPERTY_BOX) | (1u << LITRYN_PROPERTY_OBJECT))

static const struct
{
    const char *command;
    unsigned classes;
    bool subject;            /* Its subject is its style, as `\\format(name)`'s is. */
    const char *const *only; /* Of the box and object classes, these names alone; NULL: all. */
} styled_elements[] = {
    {"format", TEXT_ONLY, true, NULL},
    {"emph", TEXT_ONLY, false, NULL},
    {"strong", TEXT_ONLY, false, NULL},
    {"link", TEXT_ONLY, false, NULL},
    {"verb", TEXT_ONLY, false, NULL},
    {"block", BLOCK_CLASSES, true, NULL},
    {"heading", BLOCK_CLASSES, false, NULL},
    {"quote", BLOCK_CLASSES, false, NULL},
    {"title", BLOCK_CLASSES, false, NULL},
    {"author", BLOCK_CLASSES, false, NULL},
    {"list", BLOCK_CLASSES, false, NULL},
    {"item", BLOCK_CLASSES, false, NULL},
    {"caption", BLOCK_CLASSES, false, NULL},
    {"verbatim", BLOCK_CLASSES, false, NULL},
    {"footnote", BLOCK_CLASSES, false, NULL},
    {"endnote", BLOCK_CLASSES, false, NULL},
    {"equation", BLOCK_CLASSES, false, NULL},
    {"table", TABLE_CLASSES, false, table_box},
    {"row", ROW_CLASSES, false, row_box},
    {"cell", ROW_CLASSES, false, cell_box},
    {"figure", FIGURE_CLASSES, false, figure_object},
    {"frame", OBJECT_CLASSES, false, NULL},
    {"rectangle", OBJECT_CLASSES, false, NULL},
    {"ellipse", OBJECT_CLASSES, false, NULL},
    {"line", OBJECT_CLASSES, false, NULL},
    {"path", OBJECT_CLASSES, false, NULL},
    {"union", OBJECT_CLASSES, false, NULL},
    {"intersect", OBJECT_CLASSES, false, NULL},
    {"subtract", OBJECT_CLASSES, false, NULL},
    {"group", OBJECT_CLASSES, false, NULL},
    {"image", OBJECT_CLASSES, false, NULL},
};

/* A page's header and footer are options (LANGUAGE §7), named by `for:` alone, not elements. */
static bool margin_text_target(const char *command)
{
    return !strcmp(command, "header") || !strcmp(command, "footer");
}

/* The first object entry, `\\frame`'s: an object's own style is read where its options are
 * (litryn_publish_object_style). */
static size_t object_elements(void)
{
    size_t n = 0;
    while (strcmp(styled_elements[n].command, "frame"))
    {
        ++n;
    }
    return n;
}

#define OBJECT_ELEMENTS object_elements()

/* Options naming a style whose text properties apply (LANGUAGE §4, §8): a first line's, a
 * drop cap's and a note's reference mark's, on an element or in a style. */
static const char *const text_style_options[] = {"first-line-style", "drop-cap-style", "mark-style",
                                                 "label-style"};

/* The style a symbol `h` names, or SIZE_MAX (a name no style has is refused where it is read). */
static litryn_result style_named(collector *c, litryn_authored_handle h, size_t *at)
{
    *at = SIZE_MAX;
    litryn_authored_node_info symbol;
    TRY(node(c, h, &symbol));
    if (symbol.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    const char *id = "";
    const litryn_publishing_report held = c->report;
    if (litryn_publish_qualified_symbol(c, h, &id) != LITRYN_OK)
    {
        c->report = held;
        return LITRYN_OK;
    }
    *at = find(&c->model->styles, id);
    return LITRYN_OK;
}

/* One use of a style in the document's own text (LANGUAGE §6, §12): an element naming a style
 * that applies nothing on it is an error at the style's name in the call (3280), and what it
 * applies is marked read. A `\\format`, a `\\link` and a `\\verb` take text properties alone; a
 * block element (`\\block`, heading, quote, list, item, caption, `\\verbatim`), a note and an
 * equation every class but an object's; a table (its `style`, and its `header-style` read as a
 * row's), a row and a cell text, paragraph, composition and the box properties each reads (a
 * row `fill` and `stroke`, a table `corner` too, a cell `inset` too), and a table its counter;
 * a figure its counter and its wrap; a first line's, a drop cap's and a note mark's style its text
 * properties. An object's style is read with its options (litryn_publish_object_style). */
static litryn_result style_use(collector *c, litryn_authored_handle value, unsigned classes,
                               const char *const *only)
{
    size_t at;
    TRY(style_named(c, value, &at));
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    bool any = false;
    TRY(litryn_publish_style_applies(c, at, classes, only, NULL, 0, &any));
    if (!any)
    {
        litryn_authored_origin o;
        TRY(litryn_publish_whole(c, value, &o));
        return hinted(c, o, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
    }
    return LITRYN_OK;
}

static litryn_result in_text_style(collector *c, litryn_authored_handle option, bool image)
{
    static const char *const use_options[] = {"x",    "y",        "body",      "layer",
                                              "wrap", "wrap-gap", "wrap-side", "style"};
    litryn_authored_entry value;
    TRY(litryn_authored_result_entry(c->authored, option, 0, &value));
    size_t at = SIZE_MAX;
    if (value.kind == LITRYN_AUTHORED_ENTRY_VALUE)
    {
        TRY(style_named(c, value.target, &at));
    }
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    bool any = false;
    TRY(litryn_publish_style_applies(c, at, 0, NULL, image ? image_options : use_options,
                                     image ? 13 : 8, &any));
    if (!any)
    {
        litryn_authored_origin o;
        TRY(litryn_publish_whole(c, value.target, &o));
        return hinted(c, o, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
    }
    return LITRYN_OK;
}

static litryn_result element_style_uses(collector *c)
{
    graph_node_walk walk = graph_nodes_begin(c);
    for (litryn_authored_handle h; graph_nodes_next(c, &walk, &h);)
    {
        if (omitted(c, h))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(c->authored, h, &n));
        if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || n.flags || n.issue_count)
        {
            continue;
        }
        const char *command = "";
        bool simple = false;
        TRY(litryn_publish_simple_name(c, h, &command, &simple));
        if (!simple)
        {
            continue;
        }
        size_t which = 0;
        while (which < OBJECT_ELEMENTS && strcmp(command, styled_elements[which].command))
        {
            ++which;
        }
        for (size_t k = 0; k < n.entry_count; ++k)
        {
            unsigned classes = which < OBJECT_ELEMENTS ? styled_elements[which].classes : 0;
            const char *const *only = which < OBJECT_ELEMENTS ? styled_elements[which].only : NULL;
            litryn_authored_entry e;
            litryn_authored_node_info argument;
            TRY(litryn_authored_result_entry(c->authored, h, k, &e));
            if (omitted(c, e.target))
            {
                continue; /* Left out: as if not written. */
            }
            TRY(node(c, e.target, &argument));
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || argument.entry_count != 1)
            {
                continue;
            }
            if (argument.kind == LITRYN_AUTHORED_BINDING)
            {
                const char *key = "";
                TRY(litryn_publish_option_key(c, e.target, &key));
                bool text = false;
                for (size_t t = 0; t < sizeof(text_style_options) / sizeof(*text_style_options);
                     ++t)
                {
                    text = text || !strcmp(key, text_style_options[t]);
                }
                /* A table's header rows' style is read as a row's. */
                const bool header = !strcmp(command, "table") && !strcmp(key, "header-style");
                if (text)
                {
                    classes = TEXT_ONLY;
                    only = NULL;
                }
                else if (header)
                {
                    classes = ROW_CLASSES;
                    only = row_box;
                }
                else if (!strcmp(key, "style") &&
                         !(h.index < c->object_read.length &&
                           ((const unsigned char *)c->object_read.data)[h.index]) &&
                         (!strcmp(command, "image") ||
                          litryn_publish_artwork_named(c->model, command) != SIZE_MAX))
                {
                    /* An image or an artwork's use written in text, placed by typography: its
                     * style applies what it reads of the object's options, and its wrap wraps
                     * nothing (LANGUAGE §6). */
                    TRY(in_text_style(c, e.target, !strcmp(command, "image")));
                    continue;
                }
                else if (strcmp(key, "style") || which == OBJECT_ELEMENTS)
                {
                    continue;
                }
            }
            else if (argument.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT ||
                     which == OBJECT_ELEMENTS || !styled_elements[which].subject)
            {
                continue;
            }
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(c->authored, e.target, 0, &value));
            if (value.kind == LITRYN_AUTHORED_ENTRY_VALUE)
            {
                TRY(style_use(c, value.target, classes, only));
            }
        }
    }
    return LITRYN_OK;
}

/* A `for:` style of the document's own (LANGUAGE §6) is used by every element it names: one
 * applying nothing to them is an error at its `for:` (3280), and what it applies is marked read.
 * An object's `for:` style is held to the classes some object reads, a shape's `overprint`, the
 * text class's name, its own; a Lua command's (`for: \\note`) reads what its result does and is
 * not checked. */
static litryn_result for_style_uses(collector *c)
{
    for (size_t i = 0; i < c->model->styles.length; ++i)
    {
        const litryn_publishing_style *t =
            (const litryn_publishing_style *)c->model->styles.data + i;
        size_t which = 0;
        while (which < sizeof(styled_elements) / sizeof(*styled_elements) &&
               strcmp(t->for_command, styled_elements[which].command))
        {
            ++which;
        }
        const bool margin_text = margin_text_target(t->for_command);
        if (t->library || !litryn_authored_handle_is_valid(t->call) ||
            (which == sizeof(styled_elements) / sizeof(*styled_elements) && !margin_text))
        {
            continue;
        }
        static const char *const shape_overprint[] = {"overprint"};
        const litryn_authored_origin selector = t->for_origin;
        bool any = false, overprint = false;
        TRY(litryn_publish_style_applies(
            c, i, margin_text ? ROW_CLASSES : styled_elements[which].classes,
            margin_text ? NULL : styled_elements[which].only, NULL, 0, &any));
        if (!margin_text && which >= OBJECT_ELEMENTS)
        {
            TRY(litryn_publish_style_applies(c, i, 0, NULL, shape_overprint, 1, &overprint));
        }
        if (!any && !overprint)
        {
            return hinted(c, selector, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
        }
    }
    return LITRYN_OK;
}

/* A property of a document's style that no use of the style applies (LANGUAGE §6, §12
 * warnings: "a style property no use applies"): warning 4047, once, at the property as written.
 * Its uses are the elements naming it or a style built on it, an object's among them
 * (litryn_publish_object_style), and the elements a `for:` style names. A style no use reaches has
 * the unused style's warning instead, and a style a script may name (quoted, quoted_styles) or a
 * library's is not judged by this document's uses. */
static litryn_result unapplied_property(collector *c, size_t style, size_t k, bool *unapplied,
                                        litryn_authored_handle *binding)
{
    const litryn_publishing_style *t =
        (const litryn_publishing_style *)c->model->styles.data + style;
    *unapplied = false;
    litryn_authored_entry e;
    litryn_authored_node_info target;
    TRY(litryn_authored_result_entry(c->authored, t->call, k, &e));
    TRY(node(c, e.target, &target));
    const unsigned char *marks =
        (const unsigned char *)c->style_marks.data + ((const size_t *)c->style_offsets.data)[style];
    if (marks[k] || e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
        target.kind != LITRYN_AUTHORED_BINDING || omitted(c, e.target))
    {
        return LITRYN_OK; /* A property left out is its problem's alone. */
    }
    const char *key = "";
    TRY(litryn_publish_option_key(c, e.target, &key));
    *unapplied = litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
                 LITRYN_PROPERTY_UNKNOWN;
    *binding = e.target;
    return LITRYN_OK;
}

static litryn_result style_warnings(collector *c)
{
    TRY(litryn_publish_style_mark_room(c));
    const litryn_publishing_style *styles = c->model->styles.data;
    litryn_vector quoted = {0};
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < c->model->styles.length; ++i)
    {
        const litryn_publishing_style *t = styles + i;
        if (t->library || !litryn_authored_handle_is_valid(t->call) ||
            !((const unsigned char *)c->style_seen.data)[i])
        {
            continue;
        }
        litryn_authored_node_info call;
        s = node(c, t->call, &call);
        for (size_t k = 0; s == LITRYN_OK && k < call.entry_count; ++k)
        {
            bool unapplied = false;
            litryn_authored_handle binding;
            s = unapplied_property(c, i, k, &unapplied, &binding);
            if (s != LITRYN_OK || !unapplied)
            {
                continue;
            }
            if (!quoted.data)
            {
                /* Read once, when some property is unapplied. */
                s = litryn_vector_init(&quoted, c->model->allocator, 1, 1);
                s = s == LITRYN_OK ? litryn_vector_reserve(&quoted, c->model->styles.length) : s;
                if (s == LITRYN_OK)
                {
                    memset(quoted.data, 0, c->model->styles.length);
                    quoted.length = c->model->styles.length;
                    s = quoted_styles(c, quoted.data);
                }
            }
            if (s == LITRYN_OK && !((const unsigned char *)quoted.data)[i])
            {
                litryn_authored_origin o = {0};
                s = litryn_publish_whole(c, binding, &o);
                s = s == LITRYN_OK
                        ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_STYLE_PROPERTY, o)
                        : s;
            }
        }
    }
    litryn_vector_destroy(&quoted);
    return s;
}

#undef TEXT_ONLY
#undef ROW_CLASSES
#undef TABLE_CLASSES
#undef BLOCK_CLASSES
#undef FIGURE_CLASSES
#undef OBJECT_CLASSES
#undef OBJECT_ELEMENTS

/* A page's output box in layout units: its paper out to its bleed or its slug by edge, whichever
 * is farther, as left, top, right and bottom; false when it is past what units hold. */
static bool output_box(const litryn_publishing_page *p, int64_t box[4])
{
    int64_t edge[4];
    for (size_t k = 0; k < 4; ++k)
    {
        int64_t bleed, slug;
        if (litryn_publish_signed_units(p->bleed[k], &bleed) != LITRYN_OK ||
            litryn_publish_signed_units(p->slug[k], &slug) != LITRYN_OK)
        {
            return false;
        }
        edge[k] = bleed > slug ? bleed : slug;
    }
    int64_t width, height;
    if (litryn_publish_signed_units(p->width, &width) != LITRYN_OK ||
        litryn_publish_signed_units(p->height, &height) != LITRYN_OK ||
        width > INT64_MAX - edge[1] || height > INT64_MAX - edge[2])
    {
        return false;
    }
    box[0] = -edge[3];
    box[1] = -edge[0];
    box[2] = width + edge[1];
    box[3] = height + edge[2];
    return true;
}

/* Whether two pages have the same paper, bleed and slug, as they are written. */
static bool same_output_box(const litryn_publishing_page *a, const litryn_publishing_page *b)
{
    bool same = litryn_quantity_length_same(a->width, b->width) &&
                litryn_quantity_length_same(a->height, b->height);
    for (size_t i = 0; same && i < sizeof(a->bleed) / sizeof(*a->bleed); ++i)
    {
        same = litryn_quantity_length_same(a->bleed[i], b->bleed[i]) &&
               litryn_quantity_length_same(a->slug[i], b->slug[i]);
    }
    return same;
}

/* Whether node `at`, its coordinates' parent mapped to the page by `map`, may stand on the page's
 * output box: a leaf's box through every map meets it, and a group, a use or a decoration when
 * something it holds does. What has no exact box here (an `area:`, a shaped frame, a box not yet
 * measured, an empty group) counts as on it, so no warning guesses. */
static litryn_result may_stand_on(collector *c, size_t at, const litryn_affine *map,
                                  const int64_t page[4], bool *on)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_node *n = nodes + at;
    *on = true;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
    if (n->kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        bool any = n->end == at + 1;
        for (size_t k = at + 1; k < n->end && !any; k = nodes[k].end)
        {
            TRY(may_stand_on(c, k, map, page, &any));
        }
        *on = any;
        return LITRYN_OK;
    }
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        if (n->object == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_placement *use =
            (const litryn_publishing_placement *)m->placements.data + n->object;
        litryn_affine inner;
        if (use->artwork == SIZE_MAX ||
            litryn_affine_multiply(map, &n->content, &inner) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_owner *artwork =
            (const litryn_publishing_owner *)m->owners.data + use->artwork;
        bool any = artwork->first == artwork->end;
        for (size_t k = artwork->first; k < artwork->end && !any; k = nodes[k].end)
        {
            TRY(may_stand_on(c, k, &inner, page, &any));
        }
        *on = any;
        return LITRYN_OK;
    }
    litryn_quantity_length at_xy[2], size[2];
    int64_t reach = 0, box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    exact_box extent = {0};
    if (n->kind == LITRYN_PUBLISHING_NODE_FRAME)
    {
        const litryn_publishing_frame *f =
            (const litryn_publishing_frame *)m->frames.data + n->object;
        if (f->area || f->shaped || (f->grow && !f->grow_measured))
        {
            return LITRYN_OK;
        }
        memcpy(at_xy, f->lengths + LITRYN_PUBLISHING_X, sizeof(at_xy));
        memcpy(size, f->lengths + LITRYN_PUBLISHING_WIDTH, sizeof(size));
    }
    else if (n->kind == LITRYN_PUBLISHING_NODE_TEXT)
    {
        const litryn_publishing_furniture *f =
            (const litryn_publishing_furniture *)m->furniture.data + n->object;
        if (f->area || f->outline.shaped)
        {
            return LITRYN_OK;
        }
        memcpy(at_xy, f->lengths, sizeof(at_xy));
        memcpy(size, f->lengths + 2, sizeof(size));
    }
    else
    {
        if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            const litryn_publishing_graphic *g =
                (const litryn_publishing_graphic *)m->graphics.data + n->object;
            if (g->area || ((g->paints & LITRYN_PUBLISHING_STROKED) &&
                            !litryn_publish_stroke_reach(m, g, &reach)))
            {
                return LITRYN_OK;
            }
        }
        TRY(litryn_publish_leaf_extent(c, nodes, at, &extent));
        if (!extent.any)
        {
            return LITRYN_OK;
        }
    }
    for (size_t q = 0; q < 4; ++q)
    {
        int64_t v[2];
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const bool far = q >> axis & 1u;
            int64_t extra = 0;
            if (extent.any)
            {
                const litryn_quantity edge = far ? extent.hi[axis] : extent.lo[axis];
                if (litryn_publish_signed_units(edge.as.length, &v[axis]) != LITRYN_OK)
                {
                    return LITRYN_OK;
                }
                extra = far ? reach : -reach;
            }
            else if (litryn_publish_signed_units(at_xy[axis], &v[axis]) != LITRYN_OK ||
                     (far && litryn_publish_signed_units(size[axis], &extra) != LITRYN_OK))
            {
                return LITRYN_OK;
            }
            if (extra > 0 ? v[axis] > INT64_MAX - extra : v[axis] < INT64_MIN - extra)
            {
                return LITRYN_OK;
            }
            v[axis] += extra;
        }
        litryn_affine whole;
        int64_t x, y;
        if (litryn_affine_multiply(map, &n->world, &whole) != LITRYN_OK ||
            litryn_affine_apply(&whole, v[0], v[1], &x, &y) != LITRYN_OK)
        {
            return LITRYN_OK;
        }
        box[0] = x < box[0] ? x : box[0];
        box[1] = y < box[1] ? y : box[1];
        box[2] = x > box[2] ? x : box[2];
        box[3] = y > box[3] ? y : box[3];
    }
    *on = box[0] <= page[2] && box[2] >= page[0] && box[1] <= page[3] && box[3] >= page[1];
    return LITRYN_OK;
}

/* What stands wholly off a page it is on (4005), once at each object: a page's own top-level
 * objects, and each of a decoration artwork's, which another paper can leave below or beside the
 * page. Nothing on a non-printing layer, which may hold notes beside the page, and nothing of a
 * spread's own, which may stand on its other page. `read` holds, for each node, the last page it
 * was read on, plus one: a page of the same output box says the same. */
static litryn_result off_page_warnings(collector *c)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_layer *rows = m->layers.data;
    const litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    if (!m->layers.length || !m->nodes.length)
    {
        return LITRYN_OK;
    }
    litryn_vector read;
    TRY(litryn_vector_init(&read, m->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result s = litryn_vector_reserve(&read, m->nodes.length);
    if (s == LITRYN_OK)
    {
        memset(read.data, 0, m->nodes.length * sizeof(size_t));
        read.length = m->nodes.length;
    }
    const litryn_affine identity = litryn_affine_identity();
    for (size_t i = 0; s == LITRYN_OK && i < m->layers.length; ++i)
    {
        const litryn_publishing_layer *row = rows + i;
        if (row->non_printing || row->depth || row->node >= m->nodes.length)
        {
            continue;
        }
        size_t *last = (size_t *)read.data + row->node;
        const litryn_publishing_page *page = pages + row->page;
        if (*last && *last - 1 != row->page && same_output_box(pages + *last - 1, page))
        {
            continue;
        }
        *last = row->page + 1;
        int64_t box[4];
        if (!output_box(page, box))
        {
            continue;
        }
        const litryn_publishing_node *n = nodes + row->node;
        const litryn_publishing_placement *use =
            n->kind == LITRYN_PUBLISHING_NODE_INSTANCE && n->object != SIZE_MAX
                ? (const litryn_publishing_placement *)m->placements.data + n->object
                : NULL;
        if (use && use->spread)
        {
            continue;
        }
        bool on = true;
        if (!use || use->use)
        {
            s = may_stand_on(c, row->node, &identity, box, &on);
            s = s == LITRYN_OK && !on
                    ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_OFF_PAGE, n->whole)
                    : s;
            continue;
        }
        if (use->artwork == SIZE_MAX)
        {
            continue;
        }
        const litryn_publishing_owner *artwork =
            (const litryn_publishing_owner *)m->owners.data + use->artwork;
        for (size_t k = artwork->first; s == LITRYN_OK && k < artwork->end; k = nodes[k].end)
        {
            if (row->part != LITRYN_PUBLISHING_LAYER_DEFAULT &&
                layer_of(m, nodes[k].layer) != row->part)
            {
                continue;
            }
            s = may_stand_on(c, k, &identity, box, &on);
            s = s == LITRYN_OK && !on
                    ? litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_OFF_PAGE, nodes[k].whole)
                    : s;
        }
    }
    litryn_vector_destroy(&read);
    return s;
}

/* Whether the object written at `origin` is warned of as standing wholly off its page. */
static bool warned_off_page(const litryn_publishing *m, litryn_authored_origin origin)
{
    const litryn_publishing_warning *w = m->warnings.data;
    for (size_t i = 0; i < m->warnings.length; ++i)
    {
        if (w[i].kind == LITRYN_PUBLISHING_WARNING_OFF_PAGE && w[i].origin.start == origin.start)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_publish_collect_warnings(collector *c)
{
    litryn_publishing *m = c->model;
    TRY(off_page_warnings(c));
    const litryn_publishing_graphic *g = m->graphics.data;
    for (size_t i = 0; i < m->graphics.length; ++i)
    {
        /* Its fill and its stroke both given, and both none: a shape given only `stroke: none`
         * is drawn unpainted on purpose, as one that only wraps text is. */
        const bool fill =
            g[i].color_value.length || (g[i].styled_options & LITRYN_PUBLISHING_STYLED_FILL);
        const bool stroke =
            g[i].stroke_value.length || (g[i].styled_options & LITRYN_PUBLISHING_STYLED_STROKE);
        if (g[i].kind != LITRYN_PUBLISHING_LINE && fill && stroke &&
            !(g[i].paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)) &&
            parts_of(m, &g[i]).gradients->fill.count == 0)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_SHAPE_PAINT, g[i].whole));
        }
    }
    const litryn_publishing_frame *f = m->frames.data;
    const litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_story *stories = m->stories.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        if (f[i].instance || f[i].generated || f[i].node >= m->nodes.length)
        {
            continue;
        }
        const size_t story = litryn_publish_cfind(c, &m->stories, f[i].story_id);
        litryn_authored_node_info body = {.child_count = 1};
        if (story != SIZE_MAX && litryn_authored_handle_is_valid(stories[story].body))
        {
            TRY(node(c, stories[story].body, &body));
        }
        if (!body.child_count)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_EMPTY_FRAME, f[i].whole));
        }
        if (f[i].page >= m->pages.length || nodes[f[i].node].depth || f[i].area ||
            (f[i].grow && !f[i].grow_measured) || warned_off_page(m, f[i].whole))
        {
            continue; /* A provisional box is not where its frame stands. */
        }
        const litryn_publishing_page *p = &pages[f[i].page];
        /* The page's output reaches its bleed or its slug by edge, whichever is farther. */
        litryn_quantity_length reach[4];
        for (size_t k = 0; k < 4; ++k)
        {
            reach[k] =
                litryn_publish_length_before(p->bleed[k], p->slug[k]) ? p->slug[k] : p->bleed[k];
        }
        bool ok = true, sum = true;
        const litryn_quantity_length zero = {{0, 1, false}, {0, 1, false}};
        const litryn_quantity_length left = litryn_publish_length_sum(zero, reach[3], true, &ok);
        const litryn_quantity_length top = litryn_publish_length_sum(zero, reach[0], true, &sum);
        ok = ok && sum;
        const litryn_quantity_length right =
            litryn_publish_length_sum(p->width, reach[1], false, &sum);
        ok = ok && sum;
        const litryn_quantity_length bottom =
            litryn_publish_length_sum(p->height, reach[2], false, &sum);
        ok = ok && sum;
        const litryn_quantity_length end = litryn_publish_length_sum(
            f[i].lengths[LITRYN_PUBLISHING_X], f[i].lengths[LITRYN_PUBLISHING_WIDTH], false, &sum);
        ok = ok && sum;
        const litryn_quantity_length foot = litryn_publish_length_sum(
            f[i].lengths[LITRYN_PUBLISHING_Y], f[i].lengths[LITRYN_PUBLISHING_HEIGHT], false, &sum);
        ok = ok && sum;
        if (ok && (litryn_publish_length_before(f[i].lengths[LITRYN_PUBLISHING_X], left) ||
                   litryn_publish_length_before(f[i].lengths[LITRYN_PUBLISHING_Y], top) ||
                   litryn_publish_length_before(right, end) ||
                   litryn_publish_length_before(bottom, foot)))
        {
            TRY(litryn_publish_warn(c,
                                    f[i].grow ? LITRYN_PUBLISHING_WARNING_FRAME_GROWN
                                              : LITRYN_PUBLISHING_WARNING_FRAME_BLEED,
                                    f[i].whole));
        }
    }
    if (m->styles.length)
    {
        TRY(for_style_uses(c));
        TRY(element_style_uses(c));
        TRY(style_warnings(c));
    }
    /* A style is used where its name is written (a symbol: `\\block(name)`, `style:`, `base:`,
     * `numbering:`) or by `for:`; text a script builds may name one too, which this cannot see. */
    litryn_publishing_style *styles = m->styles.data;
    /* Share the symbol walk with the warning. A warning can tolerate an unseen use. Deletion
     * needs positive evidence of the name's own symbol, every other symbol inspected and no
     * dynamic names, library or unexamined file. Count even an unrelated homonym. */
    bool complete = litryn_authored_result_source_count(c->authored) == 1 && !m->uses.length &&
                    (!m->commands || !litryn_command_manifest_count(m->commands));
    size_t unnamed = 0;
    for (size_t i = 0; i < m->styles.length; ++i)
    {
        unnamed += !styles[i].for_command[0] && !styles[i].library;
    }
    if (!unnamed)
    {
        litryn_publish_sort_warnings(m);
        return LITRYN_OK;
    }
    litryn_vector used;
    TRY(litryn_vector_init(&used, m->allocator, 1, 1));
    litryn_result s = litryn_vector_reserve(&used, m->styles.length);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&used);
        return s;
    }
    memset(used.data, 0, m->styles.length);
    used.length = m->styles.length;
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, m->allocator);
    graph_node_walk walk = graph_nodes_begin(c);
    for (litryn_authored_handle h; s == LITRYN_OK && graph_nodes_next(c, &walk, &h);)
    {
        if (omitted(c, h))
        {
            complete = false;
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info n;
        s = litryn_authored_result_node(c->authored, h, &n);
        if (s == LITRYN_OK && (n.flags || n.issue_count || n.kind == LITRYN_AUTHORED_LUA))
        {
            complete = false;
        }
        if (s != LITRYN_OK || n.kind != LITRYN_AUTHORED_SYMBOL || n.flags)
        {
            continue;
        }
        litryn_authored_origin o;
        s = litryn_publish_whole(c, h, &o);
        if (s != LITRYN_OK || !o.length)
        {
            complete = false;
            continue;
        }
        char *at_bytes = NULL;
        litryn_spelling_cut(&spelled, 0);
        s = litryn_spelling_extend(&spelled, o.length, &at_bytes);
        if (s == LITRYN_OK)
        {
            s = litryn_authored_result_copy_origin(c->authored, &o, m->id, m->source, at_bytes);
        }
        const size_t at =
            s == LITRYN_OK ? litryn_publish_cfind(c, &m->styles, spelled.bytes) : SIZE_MAX;
        if (at != SIZE_MAX && complete)
        {
            const litryn_authored_origin name = styles[at].name_origin;
            if (o.source_entry == name.source_entry && o.start == name.start &&
                o.length == name.length)
            {
                styles[at].references_known = true;
            }
            else
            {
                ++styles[at].name_references;
            }
        }
        if (at != SIZE_MAX &&
            (o.source_entry != styles[at].declaration.source_entry ||
             o.start < styles[at].declaration.start ||
             o.start >= styles[at].declaration.start + styles[at].declaration.length))
        {
            ((unsigned char *)used.data)[at] = 1;
        }
    }
    litryn_spelling_destroy(&spelled);
    bool unread = false;
    for (size_t i = 0; s == LITRYN_OK && i < m->styles.length; ++i)
    {
        if (!complete || styles[i].library || styles[i].for_command[0])
        {
            styles[i].references_known = false;
            styles[i].name_references = 0;
        }
        unread |= !((unsigned char *)used.data)[i] && !styles[i].for_command[0] &&
                  !styles[i].library && i != m->document_style;
    }
    if (s == LITRYN_OK && unread)
    {
        s = quoted_styles(c, used.data);
    }
    for (size_t i = 0; s == LITRYN_OK && i < m->styles.length; ++i)
    {
        if (!((unsigned char *)used.data)[i] && !styles[i].for_command[0] && !styles[i].library &&
            i != m->document_style)
        {
            s = litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_UNUSED_STYLE,
                                    styles[i].declaration);
        }
    }
    litryn_vector_destroy(&used);
    litryn_publish_sort_warnings(m);
    return s;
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
    TRY(expand(c));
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
