/* Expansion: declarations and instances, references, routes and links, graph assembly. */
#include "library.h"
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
    litryn_result r = collect_names(m, names, &count);
    if (r == LITRYN_OK && count > 1)
    {
        qsort(names, count, sizeof(*names), declared_name_order);
    }
    /* The first of a name that stands: a \\let goes out with every value it holds. */
    const declared_name *first = names;
    for (size_t i = 1; r == LITRYN_OK && i < count; ++i)
    {
        bool out =
            first->length != names[i].length || memcmp(first->id, names[i].id, names[i].length);
        if (!out)
        {
            r = litryn_publish_left_out_at(c, first->whole, &out);
        }
        if (out)
        {
            first = names + i;
        }
        else if (r == LITRYN_OK)
        {
            c->report.origin = names[i].whole;
            r = litryn_publish_past(
                c, refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_DECLARATION_NAME));
        }
    }
    litryn_deallocate(m->allocator, names, total * sizeof(*names), _Alignof(declared_name));
    return r;
}

/* The use of placement `p`, made by a Lua visual's spelling; NULL for a written one's. They are in
 * the order they were placed. */
static const generated_use *generated_use_at(const collector *c, size_t p)
{
    const generated_use *uses = c->generated_uses.data;
    size_t low = 0;
    size_t high = c->generated_uses.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        low = uses[middle].placement < p ? middle + 1 : low;
        high = uses[middle].placement < p ? high : middle;
    }
    return low < c->generated_uses.length && uses[low].placement == p ? uses + low : NULL;
}

/* Placement `p`'s artwork, and the instance of it drawn with the inputs its use gives. */
static litryn_result drawn_use(collector *c, litryn_authored_handle none, size_t p)
{
    (void)none;
    litryn_publishing *m = c->model;
    litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
    if (row->artwork == SIZE_MAX)
    {
        /* A use an instance holds, placed while it was read. */
        row->artwork = litryn_publish_artwork_named(m, row->artwork_id);
        if (row->artwork == SIZE_MAX)
        {
            return row->use ? hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_TREE_CHILD)
                            : LITRYN_OK;
        }
    }
    const generated_use *made = generated_use_at(c, p);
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
    else if (made)
    {
        TRY(litryn_publish_generated_use_inputs(c, p, *made));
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
        return LITRYN_OK;
    }
    return litryn_publish_use_instance(c, p, from, values_from);
}

/* Refuses artwork `i` where it reaches itself. Out, it holds nothing another could reach itself
 * through, and what names it finds the next of its name. */
static litryn_result artwork_cycle(collector *c, size_t i)
{
    litryn_publishing *m = c->model;
    litryn_publishing_owner *owners = m->owners.data;
    if (!litryn_publish_artwork_reaches(m, i, i, 0))
    {
        return LITRYN_OK;
    }
    c->report.origin = owners[i].whole;
    TRY(litryn_publish_past(
        c, refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_ARTWORK_CYCLE)));
    owners[i].end = owners[i].first;
    size_t next = i + 1;
    while (next < m->owners.length && (owners[next].kind != LITRYN_PUBLISHING_OWNER_ARTWORK ||
                                       strcmp(owners[next].id, owners[i].id)))
    {
        ++next;
    }
    litryn_publishing_placement *uses = m->placements.data;
    for (size_t p = 0; next < m->owners.length && p < m->placements.length; ++p)
    {
        uses[p].artwork = uses[p].artwork == i ? next : uses[p].artwork;
    }
    litryn_publishing_effect *effects = m->effects.data;
    for (size_t e = 0; next < m->owners.length && e < m->effects.length; ++e)
    {
        effects[e].mask = effects[e].mask == i ? next : effects[e].mask;
    }
    return LITRYN_OK;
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
        row->artwork = litryn_publish_placed_artwork(m, row);
        if (row->artwork == SIZE_MAX && row->use)
        {
            /* A name in a page tree that is no command of it and no declared artwork. */
            TRY(litryn_publish_past(
                c, hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_TREE_CHILD)));
        }
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        if (((const litryn_publishing_owner *)m->owners.data)[i].kind ==
            LITRYN_PUBLISHING_OWNER_ARTWORK)
        {
            TRY(artwork_cycle(c, i));
        }
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    for (size_t p = 0; p < m->placements.length; ++p)
    {
        const litryn_publishing_placement *row =
            (const litryn_publishing_placement *)m->placements.data + p;
        litryn_authored_origin at = row->artwork_origin;
        /* A decoration stands here for every page and paginate taking it: told once. */
        bool out = false;
        TRY(litryn_publish_left_out_at(c, at, &out));
        if (litryn_authored_handle_is_valid(row->call))
        {
            TRY(litryn_publish_whole(c, row->call, &at));
        }
        TRY(out ? LITRYN_OK
                : litryn_publish_unit(c, at, drawn_use, litryn_authored_handle_null(), p));
    }
    return LITRYN_OK;
}

/* A node's clip, of a shape by its name. The neutral effect names no clip or mask. */
static litryn_result node_clip(collector *c, litryn_publishing_effect *e)
{
    e->clip = litryn_publish_shape_named(c->model, e->clip_id);
    if (e->clip != SIZE_MAX)
    {
        return LITRYN_OK;
    }
    c->report.origin = e->clip_origin;
    return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN);
}

/* Its mask, of an artwork by its name. */
static litryn_result node_mask(collector *c, litryn_publishing_effect *e)
{
    const litryn_publishing *m = c->model;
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
    return LITRYN_OK;
}

/* What placement `p` shows where it stands, once every object is placed: its `area:` boxes, its
 * layers, and what its options were refused for while its artwork was not known. */
static litryn_result placement_shown(collector *c, size_t p)
{
    litryn_publishing *m = c->model;
    TRY(litryn_publish_area_rows(c, p));
    TRY(litryn_publish_decoration_layer(c, p));
    const litryn_publishing_placement *row =
        (const litryn_publishing_placement *)m->placements.data + p;
    if (row->refused && !row->options_read)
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
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_owner *art = owners + row->artwork;
    const litryn_publishing_owner *on = owners + nodes[row->node].owner;
    bool text = false;
    for (size_t at = art->first; at < art->end; ++at)
    {
        text = text || nodes[at].kind == LITRYN_PUBLISHING_NODE_TEXT;
    }
    /* A use in text shows its artwork's shapes and images there (litryn_publish_text_uses). */
    return text && on->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !on->used
               ? hinted(c, nodes[row->node].whole, LITRYN_PUBLISHING_HINT_NESTED_TEXT)
               : LITRYN_OK;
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
            TRY(litryn_publish_past(
                c, refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_ELEMENT_ID)));
        }
    }
    TRY(litryn_publish_stage(c, instantiate(c)));
    /* An artwork's groups with `area:` take their box before any outline or matrix is made. */
    TRY(litryn_publish_stage(c, litryn_publish_group_areas(c)));
    TRY(litryn_publish_stage(c, litryn_publish_resolve_shapes(c)));
    /* An artwork and an outline are both used by writing the name as a command; every declaration
     * shares their namespace. */
    TRY(litryn_publish_stage(c, declaration_names(c)));
    TRY(litryn_publish_stage(c, litryn_publish_use_scales(c)));
    const litryn_publishing_owner *owners = m->owners.data;
    litryn_publishing_node *nodes = m->nodes.data;
    for (size_t i = 0; i < m->nodes.length;)
    {
        const size_t noted = c->builds->noted;
        litryn_publishing_effect *e = litryn_publish_effect_mut(m, i);
        if (e && e->clip_id[0])
        {
            TRY(litryn_publish_past(c, node_clip(c, e)));
        }
        if (e && e->mask_id[0])
        {
            TRY(litryn_publish_past(c, node_mask(c, e)));
        }
        c->report.origin = nodes[i].whole;
        TRY(litryn_publish_past(c, litryn_publish_node_matrix(c, nodes, i)));
        TRY(litryn_publish_behind(c, noted, i, &i));
    }
    TRY(litryn_publish_stage(c, litryn_publish_frame_shapes(c)));
    for (size_t i = 0; i < m->nodes.length;)
    {
        const size_t noted = c->builds->noted;
        if (litryn_publish_effect_of(m, &nodes[i])->clip_outline)
        {
            TRY(litryn_publish_past(c, litryn_publish_group_outline(c, nodes, i)));
        }
        TRY(litryn_publish_behind(c, noted, i, &i));
    }
    TRY(litryn_publish_stage(c, litryn_publish_line_ends(c)));
    TRY(litryn_publish_stage(c, litryn_publish_object_wraps(c)));
    for (size_t p = 0; p < m->placements.length; ++p)
    {
        TRY(litryn_publish_past(c, placement_shown(c, p)));
    }
    /* Measured once every instance is drawn: a use inside an artwork, or in text, sizes it as
     * its instance (child_extent). */
    TRY(litryn_publish_stage(c, litryn_publish_artwork_naturals(c)));
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        if (owners[i].kind != LITRYN_PUBLISHING_OWNER_ARTWORK || owners[i].instance)
        {
            continue;
        }
        TRY(artwork_cycle(c, i)); /* Through masks too, which are known by now. */
    }
    return LITRYN_OK;
}

static litryn_result route_frames(collector *c);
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
            *id = row->own_id;
            *whole = row->own_origin;
            return row->sequence == SIZE_MAX;
        }
        case 1:
        {
            const litryn_publishing_frame *row = frames + i;
            *id = row->own_id;
            *whole = row->own_origin;
            return !row->generated && !row->instance && !row->own_occurrence &&
                   !litryn_publish_in_artwork(m, row->node);
        }
        case 2:
        {
            const litryn_publishing_story *row =
                (const litryn_publishing_story *)m->stories.data + i;
            *id = row->id;
            *whole = row->whole;
            return !row->paginated && !row->own && !row->repeated &&
                   (row->first_frame == SIZE_MAX || row->first_frame >= m->frames.length ||
                    !litryn_publish_in_artwork(m, frames[row->first_frame].node));
        }
        case 3:
        {
            const litryn_publishing_sequence *row =
                (const litryn_publishing_sequence *)m->sequences.data + i;
            *id = row->id;
            *whole = row->whole;
            return true;
        }
        default:
        {
            const litryn_publishing_node *row = (const litryn_publishing_node *)m->nodes.data + i;
            *id = row->id;
            *whole = row->whole;
            return row->id[0] && row->kind != LITRYN_PUBLISHING_NODE_FRAME && !row->generated &&
                   !litryn_publish_in_artwork(m, i);
        }
    }
}

static size_t element_rows(const litryn_publishing *m, size_t kind)
{
    return kind == 0   ? m->pages.length
           : kind == 1 ? m->frames.length
           : kind == 2 ? m->stories.length
           : kind == 3 ? m->sequences.length
                       : m->nodes.length;
}

static const litryn_publishing_element element_kinds[] = {
    LITRYN_PUBLISHING_ELEMENT_PAGE, LITRYN_PUBLISHING_ELEMENT_FRAME,
    LITRYN_PUBLISHING_ELEMENT_STORY, LITRYN_PUBLISHING_ELEMENT_STORY,
    LITRYN_PUBLISHING_ELEMENT_OBJECT};

const char *litryn_publishing_element_next(const litryn_publishing *m, size_t *at,
                                           litryn_publishing_element *kind)
{
    size_t before = 0;
    for (size_t k = 0; m && k < 5; ++k)
    {
        const size_t rows = element_rows(m, k);
        while (*at < before + rows)
        {
            const char *named;
            litryn_authored_origin whole;
            if (element_row(m, k, (*at)++ - before, &named, &whole) && named && named[0])
            {
                *kind = element_kinds[k];
                return named;
            }
        }
        before += rows;
    }
    return NULL;
}

bool litryn_publishing_element_declared(const void *graph, const char *id)
{
    size_t at = 0;
    litryn_publishing_element kind;
    const char *named = NULL;
    while (id && id[0] && (named = litryn_publishing_element_next(graph, &at, &kind)) &&
           strcmp(named, id))
    {
    }
    return named != NULL;
}

litryn_result litryn_publishing_element_names(const void *graph, litryn_vector *out)
{
    size_t at = 0;
    litryn_publishing_element kind;
    for (const char *named; (named = litryn_publishing_element_next(graph, &at, &kind));)
    {
        TRY(litryn_vector_append(out, named, strlen(named) + 1));
    }
    return LITRYN_OK;
}

bool litryn_publishing_command_named(const litryn_publishing *m, const char *library,
                                     const char *name, litryn_command_manifest_entry *entry,
                                     size_t *use)
{
    const char *dot = strchr(name, '.');
    const char *of = dot ? name : library;
    const size_t length = dot ? (size_t)(dot - name) : of ? strlen(of) : 0;
    const litryn_command_manifest *manifest = of ? NULL : m->commands;
    const litryn_publishing_use *uses = m->uses.data;
    *use = SIZE_MAX;
    for (size_t i = 0; of && *use == SIZE_MAX && i < m->uses.length; ++i)
    {
        if (strlen(uses[i].library) == length && !memcmp(uses[i].library, of, length))
        {
            *use = i;
            manifest = litryn_library_module_view(uses[i].module).manifest;
        }
    }
    const char *own = dot ? dot + 1 : name;
    const size_t at =
        manifest ? litryn_command_manifest_find(
                       manifest, (litryn_command_bytes){(const unsigned char *)own, strlen(own)})
                 : SIZE_MAX;
    return at != SIZE_MAX && litryn_command_manifest_entry_at(manifest, at, entry) == LITRYN_OK;
}

/* Whether a command's call is text or blocks where it stands: not a value an option reads, nor a
 * visual the graph draws, nor bytes standing in for what untrusted Lua would make. */
static bool makes_text(const litryn_publishing *m, const litryn_command_manifest_entry *entry)
{
    return !m->outside.lua_stands_in && entry->has_body &&
           entry->returns != LITRYN_COMMAND_RETURNS_VALUE &&
           entry->returns != LITRYN_COMMAND_RETURNS_VISUAL;
}

bool litryn_publishing_makes_text(const litryn_publishing *m)
{
    bool any = false;
    for (size_t k = 0; !any && k <= m->uses.length; ++k)
    {
        const litryn_command_manifest *manifest = litryn_publishing_commands(m, k);
        const size_t count = manifest ? litryn_command_manifest_count(manifest) : 0;
        for (size_t i = 0; !any && i < count; ++i)
        {
            litryn_command_manifest_entry entry;
            any = litryn_command_manifest_entry_at(manifest, i, &entry) == LITRYN_OK &&
                  makes_text(m, &entry);
        }
    }
    return any;
}

litryn_semantic_name litryn_publishing_name_read(const void *graph, size_t story, const char *name)
{
    const litryn_publishing *m = graph;
    const litryn_publishing_story *stories = m->stories.data;
    litryn_command_manifest_entry entry;
    size_t use;
    if (litryn_publish_artwork_named(m, name) != SIZE_MAX)
    {
        return LITRYN_SEMANTIC_NAME_DRAWN;
    }
    const litryn_authored_origin text =
        story < m->stories.length ? stories[story].text : (litryn_authored_origin){0};
    return litryn_publishing_command_named(m, litryn_publishing_library_at(m, text), name, &entry,
                                           &use) &&
                   makes_text(m, &entry)
               ? LITRYN_SEMANTIC_NAME_TEXT
               : LITRYN_SEMANTIC_NAME_SHOWN;
}

litryn_result litryn_publishing_names_all(const void *graph, litryn_vector *out)
{
    const litryn_publishing *m = graph;
    const litryn_publishing_use *uses = m->uses.data;
    for (size_t k = 0; k <= m->uses.length; ++k)
    {
        const litryn_publishing_use *of = k ? &uses[k - 1] : NULL;
        const litryn_command_manifest *manifest = litryn_publishing_commands(m, k);
        if (of)
        {
            /* A library's, and which entry of the source its artworks' stories stand in. */
            TRY(litryn_vector_append(out, "\1", 1));
            TRY(litryn_vector_append(out, of->library, strlen(of->library) + 1));
            TRY(litryn_vector_append(out, &of->artworks, sizeof(of->artworks)));
        }
        const size_t count = manifest ? litryn_command_manifest_count(manifest) : 0;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_command_manifest_entry entry;
            TRY(litryn_command_manifest_entry_at(manifest, i, &entry));
            if (makes_text(m, &entry))
            {
                TRY(litryn_vector_append(out, entry.id.data, entry.id.length));
                TRY(litryn_vector_append(out, "", 1));
            }
        }
    }
    TRY(litryn_vector_append(out, "\2", 1));
    const litryn_publishing_owner *owners = m->owners.data;
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        /* A shape drawn where it is written has no name, and an instance its artwork's. */
        if (owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && owners[i].id[0] &&
            !owners[i].instance)
        {
            TRY(litryn_vector_append(out, owners[i].id, strlen(owners[i].id) + 1));
        }
    }
    return LITRYN_OK;
}

litryn_publishing_element litryn_publishing_element_find(const litryn_publishing *m, const char *id,
                                                         size_t *row)
{
    for (size_t k = 0; m && id && id[0] && k < 5; ++k)
    {
        for (size_t i = 0; i < element_rows(m, k); ++i)
        {
            const char *named;
            litryn_authored_origin at;
            if (!element_row(m, k, i, &named, &at) || strcmp(named, id))
            {
                continue;
            }
            const litryn_publishing_page *pages = m->pages.data;
            if (k == 0)
            {
                *row = pages[i].run.first;
                return LITRYN_PUBLISHING_ELEMENT_PAGE;
            }
            if (k == 4)
            {
                size_t on = 0;
                while (on < m->pages.length &&
                       pages[on].owner != ((const litryn_publishing_node *)m->nodes.data)[i].owner)
                {
                    ++on;
                }
                *row = on < m->pages.length ? pages[on].run.first : SIZE_MAX;
                return LITRYN_PUBLISHING_ELEMENT_PAGE;
            }
            if (k != 3)
            {
                *row = i;
                return element_kinds[k];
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

/* Takes its id off row `i` of `v`, whose element stands without it once that is left out. */
static void id_off(litryn_vector *v, size_t i)
{
    const char *none = "";
    memcpy((unsigned char *)v->data + i * v->element_size, &none, sizeof(const char *));
}

static int object_name_order(const void *left, const void *right)
{
    const object_name *a = left;
    const object_name *b = right;
    const int names = strcmp(a->id, b->id);
    return a->space != b->space ? (a->space < b->space ? -1 : 1)
           : names              ? names
                                : (a->node > b->node) - (a->node < b->node);
}

size_t litryn_publish_name_space(const litryn_publishing *m, size_t i)
{
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owner =
        (const litryn_publishing_owner *)m->owners.data + nodes[i].owner;
    if (nodes[i].generated)
    {
        size_t made = i;
        while (nodes[made].parent != SIZE_MAX && nodes[nodes[made].parent].generated)
        {
            made = nodes[made].parent;
        }
        return m->owners.length + made;
    }
    return owner->kind == LITRYN_PUBLISHING_OWNER_ARTWORK ? nodes[i].owner : SIZE_MAX;
}

litryn_result litryn_publish_object_names(const litryn_publishing *m, litryn_vector *out)
{
    const litryn_publishing_node *nodes = m->nodes.data;
    for (size_t i = 0; i < m->nodes.length; ++i)
    {
        const object_name row = {.id = nodes[i].id, .node = i};
        if (row.id[0])
        {
            TRY(litryn_vector_append(out, &row, 1));
            ((object_name *)out->data)[out->length - 1].space = litryn_publish_name_space(m, i);
        }
    }
    if (out->length > 1)
    {
        qsort(out->data, out->length, sizeof(object_name), object_name_order);
    }
    return LITRYN_OK;
}

size_t litryn_publish_object_named(const object_name *rows, size_t count, size_t space,
                                   const char *id)
{
    const object_name wanted = {.id = id, .space = space, .node = 0};
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const bool before = object_name_order(&rows[middle], &wanted) < 0;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    return low < count && rows[low].space == space && !strcmp(rows[low].id, id) ? low : SIZE_MAX;
}

/* An object's name is one object's among those it is one of (LANGUAGE "Names"): the later of two is
 * in error, and on a page the one that is named as another element is. An artwork's instances are
 * read as the artwork is, and a page's frames are among the elements themselves. */
static litryn_result object_names(collector *c)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    litryn_vector named = {0};
    TRY(litryn_vector_init(&named, m->allocator, sizeof(object_name), _Alignof(object_name)));
    litryn_result r = litryn_publish_object_names(m, &named);
    const object_name *rows = named.data;
    litryn_vector *const elements[] = {&m->pages, &m->frames, &m->stories, &m->sequences};
    for (size_t i = 0; r == LITRYN_OK && i < named.length; ++i)
    {
        const litryn_publishing_node *n = nodes + rows[i].node;
        if (owners[n->owner].instance ||
            (rows[i].space == SIZE_MAX && n->kind == LITRYN_PUBLISHING_NODE_FRAME))
        {
            continue;
        }
        bool taken = i && rows[i - 1].space == rows[i].space && !strcmp(rows[i - 1].id, rows[i].id);
        for (size_t k = 0; !taken && rows[i].space == SIZE_MAX && k < 4; ++k)
        {
            const char *id;
            litryn_authored_origin at;
            const size_t j = litryn_publish_cfind(c, elements[k], rows[i].id);
            taken = j != SIZE_MAX && element_row(m, k, j, &id, &at);
        }
        if (taken)
        {
            c->report.origin = n->id_origin.length ? n->id_origin : n->whole;
            r = litryn_publish_past(
                c, refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_ELEMENT_ID));
        }
    }
    litryn_vector_destroy(&named);
    return r;
}

/* No two pages have one id, nor two stories, frames, styles or paginates, nor a page, a frame, a
 * story and a paginate, which share a namespace (LANGUAGE §12 "Names"). Two elements' one id is the
 * later's problem, by where they stand in their file. */
static litryn_result element_ids(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_vector *tables[] = {&m->pages, &m->stories, &m->frames, &m->styles, &m->sequences};
    for (size_t t = 0; t < 5; ++t)
    {
        litryn_vector *v = tables[t];
        for (size_t i = 0; i < v->length;)
        {
            const char *id = row_id(v, i);
            const size_t page = t == 4 ? litryn_publish_cfind(c, &m->pages, id) : SIZE_MAX;
            if (page == SIZE_MAX && litryn_publish_cfind(c, v, id) == i)
            {
                ++i;
                continue;
            }
            c->report.origin = t == 0   ? ((const litryn_publishing_page *)v->data)[i].own_origin
                               : t == 1 ? ((const litryn_publishing_story *)v->data)[i].whole
                               : t == 2 ? ((const litryn_publishing_frame *)v->data)[i].own_origin
                               : t == 3 ? ((const litryn_publishing_style *)v->data)[i].whole
                                        : ((const litryn_publishing_sequence *)v->data)[i].whole;
            /* A paginate and a page of one id: the later in its file. */
            const litryn_authored_origin seen =
                page == SIZE_MAX ? c->report.origin
                                 : ((const litryn_publishing_page *)m->pages.data)[page].own_origin;
            const bool before = seen.source_entry == c->report.origin.source_entry &&
                                seen.start > c->report.origin.start;
            c->report.origin = before ? seen : c->report.origin;
            TRY(litryn_publish_past(c, refuse(c, LITRYN_PUBLISHING_DUPLICATE,
                                              t == 3 ? LITRYN_PUBLISHING_HINT_DECLARATION_NAME
                                                     : LITRYN_PUBLISHING_HINT_ELEMENT_ID)));
            id_off(before ? &m->pages : v, before ? page : i);
            i += !before;
        }
    }
    /* Across kinds, in reading order of the kinds (element_row). */
    litryn_vector *kinds[] = {&m->pages, &m->frames, &m->stories, &m->sequences};
    for (size_t k = 1; k < 4; ++k)
    {
        for (size_t i = 0; i < element_rows(m, k); ++i)
        {
            const char *id;
            litryn_authored_origin at;
            const bool declared = element_row(m, k, i, &id, &at);
            for (size_t before = 0; declared && before < k; ++before)
            {
                const size_t j = id[0] ? litryn_publish_cfind(c, kinds[before], id) : SIZE_MAX;
                const char *other;
                litryn_authored_origin seen;
                if (j == SIZE_MAX || !element_row(m, before, j, &other, &seen))
                {
                    continue;
                }
                /* The later in its file; across files, this kind's. */
                const bool earlier = at.source_entry == seen.source_entry && at.start < seen.start;
                c->report.origin = earlier ? seen : at;
                TRY(litryn_publish_past(
                    c, refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_ELEMENT_ID)));
                id_off(earlier ? kinds[before] : kinds[k], earlier ? j : i);
                id = earlier ? id : "";
            }
        }
    }
    return object_names(c);
}

/* Refuses paragraph option `field` of style `s` where it is written, a library's at `whole`, its
 * \\use. */
static litryn_result style_option_refused(collector *c, const litryn_publishing_style *s,
                                          litryn_authored_origin whole,
                                          litryn_publishing_paragraph_field field,
                                          litryn_publishing_hint hint)
{
    if (!s->library)
    {
        return hinted(c, s->paragraph_values[field], hint);
    }
    c->report.origin = whole;
    return refuse(c,
                  hint == LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN ? LITRYN_PUBLISHING_REFERENCE
                                                               : LITRYN_PUBLISHING_UNSUPPORTED,
                  hint);
}

/* The styles style `i` names: its base, its drop cap's, a note's mark's, a label's and its first
 * line's (LANGUAGE §4, §8), each declared; and a side break needs pages with sides (LANGUAGE §4
 * rule 7). */
static litryn_result style_names(collector *c, size_t i)
{
    const litryn_vector *styles = &c->model->styles;
    litryn_publishing_style *s = (litryn_publishing_style *)c->model->styles.data + i;
    const litryn_authored_origin whole = strcmp(s->id, LITRYN_PUBLISHING_DOCUMENT_STYLE)
                                             ? s->whole
                                             : c->model->document_style_origin;
    c->report.origin = whole;
    if (s->base_id[0])
    {
        s->base = litryn_publish_cfind(c, styles, s->base_id);
        if (s->base == SIZE_MAX)
        {
            /* Its `base:` is left out, the style standing on its own (LANGUAGE "Problems and their
             * stand-ins"). */
            TRY(litryn_publish_past(
                c, s->library ? refuse(c, LITRYN_PUBLISHING_REFERENCE,
                                       LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN)
                              : hinted(c, s->base_origin, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN)));
        }
    }
    const litryn_publishing_paragraph *p = &s->paragraph;
    if ((p->specified & (1u << LITRYN_PUBLISHING_BREAK_BEFORE)) && p->break_before >= 4 &&
        !c->model->binding)
    {
        TRY(litryn_publish_past(c, style_option_refused(c, s, whole, LITRYN_PUBLISHING_BREAK_BEFORE,
                                                        LITRYN_PUBLISHING_HINT_SIDE_BREAK)));
    }
    if ((p->specified & (1u << LITRYN_PUBLISHING_DROP_CAP_STYLE)) &&
        (!p->drop_cap_style || litryn_publish_cfind(c, styles, p->drop_cap_style) == SIZE_MAX))
    {
        TRY(litryn_publish_past(c,
                                style_option_refused(c, s, whole, LITRYN_PUBLISHING_DROP_CAP_STYLE,
                                                     LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN)));
    }
    const char *const named[] = {s->mark_style, s->label_style};
    const litryn_authored_origin written[] = {s->mark_style_origin, s->label_style_origin};
    for (size_t k = 0; k < 2; ++k)
    {
        if (named[k][0] && litryn_publish_cfind(c, styles, named[k]) == SIZE_MAX)
        {
            c->report.origin = written[k];
            TRY(litryn_publish_past(
                c, refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN)));
        }
    }
    if ((p->specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)) &&
        (!p->first_line_style || litryn_publish_cfind(c, styles, p->first_line_style) == SIZE_MAX))
    {
        TRY(litryn_publish_past(c, style_option_refused(c, s, whole,
                                                        LITRYN_PUBLISHING_FIRST_LINE_STYLE,
                                                        LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN)));
    }
    return LITRYN_OK;
}

/* A story's `text-style:` names a style too, left out where none has its
 * name (LANGUAGE §6). */
static litryn_result text_styles(collector *c)
{
    const litryn_vector *styles = &c->model->styles;
    const litryn_publishing_story *stories = c->model->stories.data;
    for (size_t i = 0; i < c->model->stories.length; ++i)
    {
        if (stories[i].text_style[0] &&
            litryn_publish_cfind(c, styles, stories[i].text_style) == SIZE_MAX)
        {
            TRY(litryn_publish_past(
                c, hinted(c, stories[i].text_style_value, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN)));
        }
    }
    return LITRYN_OK;
}

/* The first line of text that no element of its own sets takes the document's style, under its
 * story's `text-style:`: a `first-indent` that hangs it past the start edge there is left out where
 * the style giving it has it (LANGUAGE §4). */
static litryn_result first_hangs(collector *c, size_t text_style)
{
    litryn_publishing_style *styles = c->model->styles.data;
    const size_t heads[] = {text_style, c->model->document_style};
    litryn_publishing_paragraph p = {0};
    size_t from = SIZE_MAX;
    for (size_t k = 0; k < 2; ++k)
    {
        for (size_t at = heads[k]; at != SIZE_MAX; at = styles[at].base)
        {
            if (from == SIZE_MAX &&
                (styles[at].paragraph.specified & (1u << LITRYN_PUBLISHING_FIRST_INDENT)))
            {
                from = at;
            }
            litryn_publish_inherit_paragraph(&p, &styles[at].paragraph);
        }
    }
    litryn_publishing_hang hang;
    TRY(litryn_publishing_first_hangs(&p, &hang));
    if (!hang.past)
    {
        return LITRYN_OK;
    }
    const litryn_authored_origin whole = strcmp(styles[from].id, LITRYN_PUBLISHING_DOCUMENT_STYLE)
                                             ? styles[from].whole
                                             : c->model->document_style_origin;
    return litryn_publish_past(c, style_option_refused(c, styles + from, whole,
                                                       LITRYN_PUBLISHING_FIRST_INDENT,
                                                       LITRYN_PUBLISHING_HINT_INDENT_EDGE));
}

/* Whether the texts' first lines hang within their start edges: the document's, then each
 * `text-style:`'s. */
static litryn_result root_indents(collector *c)
{
    TRY(first_hangs(c, SIZE_MAX));
    const litryn_publishing_story *stories = c->model->stories.data;
    for (size_t i = 0; i < c->model->stories.length; ++i)
    {
        if (stories[i].text_style[0])
        {
            TRY(first_hangs(c, litryn_publish_cfind(c, &c->model->styles, stories[i].text_style)));
        }
    }
    return LITRYN_OK;
}

/* A chain of any length; a style met again on its own walk is a cycle. Each style is walked once:
 * `walk` marks it with the walk that reached it first (0 for none yet). */
static litryn_result style_cycles(collector *c, size_t *walk)
{
    litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = 0; i < c->model->styles.length; ++i)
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
            TRY(litryn_publish_past(
                c, refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_STYLE_CYCLE)));
        }
    }
    return LITRYN_OK;
}

/* Place the stories laid out once before those laid out by their copies.
 * This is before ids are linked. The only existing links to story rows
 * are from the artwork frames. Margin slots join the end later. */
static litryn_result story_order(litryn_publishing *m)
{
    const size_t count = m->stories.length;
    litryn_publishing_story *stories = m->stories.data;
    size_t singles = 0;
    while (singles < count && !stories[singles].repeated)
    {
        ++singles;
    }
    const size_t first = singles;
    for (size_t i = first; i < count; ++i)
    {
        singles += !stories[i].repeated;
    }
    m->single_story_count = singles;
    if (singles == first)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve_exact(&m->story_places, count));
    size_t *places = m->story_places.data;
    m->story_places.length = count;
    for (size_t i = 0; i < first; ++i)
    {
        places[i] = i;
    }
    /* Permute only the interleaved suffix, preserving source order in
     * each part. The temporary permutation holds positions, never texts. */
    const size_t bytes = (count - first) * sizeof(size_t);
    size_t *dest = NULL;
    TRY(litryn_allocate(m->allocator, bytes, _Alignof(size_t), (void **)&dest));
    size_t single = first;
    size_t repeated = singles;
    for (size_t i = first; i < count; ++i)
    {
        places[i] = dest[i - first] = stories[i].repeated ? repeated++ : single++;
    }
    litryn_publishing_furniture *frames = m->furniture.data;
    for (size_t i = 0; i < m->furniture.length; ++i)
    {
        if (frames[i].story < first || frames[i].story >= count)
        {
            litryn_deallocate(m->allocator, dest, bytes, _Alignof(size_t));
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        frames[i].story = dest[frames[i].story - first];
    }
    for (size_t i = first; i < count; ++i)
    {
        while (dest[i - first] != i)
        {
            const size_t at = dest[i - first];
            const litryn_publishing_story held = stories[at];
            stories[at] = stories[i];
            stories[i] = held;
            dest[i - first] = dest[at - first];
            dest[at - first] = at;
        }
    }
    litryn_deallocate(m->allocator, dest, bytes, _Alignof(size_t));
    return LITRYN_OK;
}

static litryn_result references(collector *c)
{
    c->indexing = true;
    TRY(litryn_publish_stage(c, element_ids(c)));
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
    TRY(litryn_publish_stage(c, litryn_publish_inline_masks(c)));
    TRY(litryn_publish_stage(c, litryn_publish_drawn_pictures(c)));
    TRY(litryn_publish_stage(c, litryn_publish_text_uses(c)));
    TRY(litryn_publish_stage(c, litryn_publish_generated_pictures(c, false)));
    TRY(litryn_publish_stage(c, composition_references(c)));
    litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = 0; i < c->model->styles.length; ++i)
    {
        TRY(style_names(c, i));
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    /* A first line's style sets text the line can take (LANGUAGE §4). */
    for (size_t i = 0; i < c->model->styles.length; ++i)
    {
        const litryn_publishing_paragraph *p = &styles[i].paragraph;
        if ((p->specified & (1u << LITRYN_PUBLISHING_FIRST_LINE_STYLE)) &&
            !litryn_publish_first_line_admits(
                styles, c->model->styles.length,
                litryn_publish_cfind(c, &c->model->styles, p->first_line_style)))
        {
            TRY(litryn_publish_past(c,
                                    style_option_refused(c, styles + i, styles[i].whole,
                                                         LITRYN_PUBLISHING_FIRST_LINE_STYLE,
                                                         LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE)));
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
    TRY(litryn_publish_stage(c, text_styles(c)));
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
        const litryn_result circles = style_cycles(c, walk);
        litryn_deallocate(c->model->allocator, walk, style_count * sizeof(*walk), _Alignof(size_t));
        TRY(litryn_publish_stage(c, circles));
        TRY(litryn_publish_stage(c, root_indents(c)));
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
    /* Resolve every through list even in a document without declared frames.
     * A nonempty list there still reports the missing frame at its name. */
    TRY(litryn_publish_stage(c, route_frames(c)));
    const size_t count = c->model->frames.length;
    if (!count)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    /* One incoming count per frame, for this fixed set of declarations. */
    size_t *incoming = NULL;
    const size_t bytes = count * sizeof(*incoming);
    TRY(litryn_allocate(c->model->allocator, bytes, _Alignof(size_t), (void **)&incoming));
    memset(incoming, 0, bytes);
    const litryn_result linked = link_frames(c, incoming);
    litryn_deallocate(c->model->allocator, incoming, bytes, _Alignof(size_t));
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
                TRY(litryn_publish_past(c, refuse(c, LITRYN_PUBLISHING_REFERENCE,
                                                  LITRYN_PUBLISHING_HINT_FRAME_UNKNOWN)));
                continue;
            }
            if (f[at].story_id[0] || f[at].story != SIZE_MAX || f[at].instance || f[at].generated)
            {
                /* Listed already, this listing is left out; else the frame has text of its own. */
                TRY(litryn_publish_past(c, hinted(c, listed,
                                                  f[at].listed.length
                                                      ? LITRYN_PUBLISHING_HINT_FRAME_THREAD
                                                      : LITRYN_PUBLISHING_HINT_FRAME_OWNER)));
                continue;
            }
            f[at].story = i;
            f[at].listed = listed;
            if (previous != SIZE_MAX)
            {
                f[previous].own_next = at;
            }
            previous = at;
        }
    }
    for (size_t i = 0; i < c->model->frames.length; ++i)
    {
        if (!f[i].story_id[0] && f[i].story == SIZE_MAX)
        {
            TRY(litryn_publish_past(
                c, hinted(c, f[i].own_origin, LITRYN_PUBLISHING_HINT_FRAME_OWNER)));
        }
    }
    return LITRYN_OK;
}

static litryn_result link_frames(collector *c, size_t *incoming)
{
    litryn_publishing_frame *f = c->model->frames.data;
    litryn_publishing_story *s = c->model->stories.data;
    for (size_t i = 0; i < c->model->frames.length; ++i)
    {
        c->report.origin = f[i].own_origin;
        TRY(litryn_publish_page_reference(c, f[i].own_page_id, &f[i].own_page, &f[i].sequence));
        if (f[i].story == SIZE_MAX)
        {
            f[i].story = litryn_publish_cfind(c, &c->model->stories, f[i].story_id);
        }
        if (f[i].story == SIZE_MAX)
        {
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_STORY_UNKNOWN);
        }
        if (f[i].own_next != SIZE_MAX)
        {
            ++incoming[f[i].own_next];
            if (f[i].fit.grow)
            {
                /* Only its route's last frame fits its text (LANGUAGE §5): an earlier one
                 * passes on what it cannot hold. */
                TRY(litryn_publish_past(
                    c, hinted(c, f[i].own_origin, LITRYN_PUBLISHING_HINT_FRAME_GROW)));
            }
        }
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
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
            at = f[at].own_next;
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
                     at = f[at].own_next, ++steps)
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

/* Which object each relationship belongs to, for the inspector's explanation: its id, or `#N`
 * for node N of this revision when it has none. */
static litryn_result bind_owner(litryn_publishing *m, litryn_publishing_value_binding *b,
                                const litryn_authored_origin whole, const char *id, size_t node)
{
    if (!b->owner[0] && litryn_authored_origin_holds(whole, b->origin))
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
            TRY(bind_owner(m, rows + b, frames[i].own_origin, frames[i].own_id, SIZE_MAX));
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
                TRY(bind_owner(m, rows + b, pages[i].own_origin, pages[i].own_id, SIZE_MAX));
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
    TRY(story_order(c->model));
    TRY(references(c));
    TRY(litryn_publish_expand_pages(c));
    TRY(litryn_publish_text_places(c));
    TRY(litryn_publish_anchor_wraps(c));
    if (!c->occurrences || !c->occurrences->omit_furniture)
    {
        TRY(litryn_publish_page_instances(c));
        TRY(litryn_publish_instance_rows(c));
        TRY(litryn_publish_layers(c));
    }
    TRY(litryn_publish_shade_rows(c));
    if (c->model->graphics.length > SIZE_MAX - litryn_publish_frame_count(c->model) ||
        c->model->images.length >
            SIZE_MAX - litryn_publish_frame_count(c->model) - c->model->graphics.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return LITRYN_OK;
}
