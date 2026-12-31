#include "native_page_targets.h"

#include "content_occurrences.h"
#include "hash_slot.h"
#include "native_semantics.h"
#include "text_svg.h"
#include <stdlib.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

litryn_result litryn_native_enclosing(const litryn_typography_result *typography,
                                      const litryn_authored_result *authored, litryn_u64 forms,
                                      litryn_typography_semantic generated_first,
                                      litryn_typography_semantic generated_second,
                                      const litryn_native_enclosed *round,
                                      litryn_native_enclosed *out)
{
    const litryn_typography_store *store = litryn_typography_store_of(typography);
    litryn_typography_cursor at = {0};
    size_t context = out->context;
    out->node = litryn_authored_handle_null();
    out->generated = SIZE_MAX;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        if (round && context == round->context)
        {
            out->node = round->node;
            out->generated = round->generated;
            return LITRYN_OK;
        }
        const litryn_typography_context *c = litryn_typography_context_in(store, &at, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == generated_first || c->semantic == generated_second)
        {
            out->generated = context;
            return LITRYN_OK;
        }
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_node_info info;
            TRY(litryn_authored_result_node(authored, c->owner, &info));
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                litryn_authored_construct_info construct;
                TRY(litryn_authored_result_construct(authored, c->owner, &construct));
                if (forms & litryn_native_form(construct.core_form))
                {
                    out->node = c->owner;
                    return LITRYN_OK;
                }
            }
        }
        context = litryn_typography_cursor_parent(store, &at, c, context);
    }
    return LITRYN_OK;
}

/* An element of the story's index (litryn_semantic_entry) where its text begins it: its construct,
 * null for one a call made, which `made` then names, and the first paragraph it holds, on whose
 * first line it stands; or with `offset` the paragraph whose margin object it holds, on that
 * object's line, `offset` its place among the paragraph's logical bytes (SIZE_MAX for none). */
typedef struct placed_item
{
    litryn_authored_handle node;
    litryn_semantic_made made;
    size_t paragraph, offset;
} placed_item;

/* A capture's places being made (litryn_native_places). */
typedef struct places
{
    litryn_native_presentation *p;
    const litryn_text_itemization_view *items;
    const litryn_text_display_view *display;
    const litryn_semantic_index *index; /* The one the text read. */
    size_t story;
    size_t first, entries; /* The story's entries in it: none where it is another's copy. */
    /* The items of what the paragraph before stands in and of what this one does: an element is
     * placed where it begins. */
    litryn_vector before, here;
    litryn_content_cursor read_at;
    litryn_stage_count *counted;
} places;

size_t litryn_native_paragraph_line(const litryn_text_display_view *d, size_t paragraph)
{
    const litryn_line_compose_view *c = d->composition;
    if (paragraph >= c->paragraph_count)
    {
        return SIZE_MAX;
    }
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(c, paragraph);
    return p.input_paragraph == paragraph && p.line_count
               ? litryn_text_display_source_line(d, p.first_line)
               : SIZE_MAX;
}

size_t litryn_native_logical_line(const litryn_text_display_view *d, size_t paragraph, size_t at)
{
    const litryn_line_compose_view *c = d->composition;
    if (paragraph >= c->paragraph_count)
    {
        return SIZE_MAX;
    }
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(c, paragraph);
    size_t lo = p.first_line;
    size_t hi = p.input_paragraph == paragraph ? p.first_line + p.line_count : p.first_line;
    while (lo < hi) /* The first line starting past it. */
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_line_compose_line_at(c, mid).logical_start <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == p.first_line)
    {
        return SIZE_MAX;
    }
    const litryn_line_compose_line l = litryn_line_compose_line_at(c, lo - 1);
    return at - l.logical_start < l.logical_length ? litryn_text_display_source_line(d, lo - 1)
                                                   : SIZE_MAX;
}

static const litryn_semantic_entry *entry_of(const litryn_semantic_index *x, const placed_item *i)
{
    return litryn_authored_handle_is_valid(i->node) ? litryn_semantic_find_node(x, i->node)
                                                    : litryn_semantic_find_generated(x, i->made);
}

static bool same_element(const placed_item *a, const placed_item *b)
{
    return litryn_authored_handle_equal(a->node, b->node) &&
           litryn_authored_handle_equal(a->made.call, b->made.call) &&
           a->made.mark == b->made.mark && a->made.place == b->made.place;
}

static bool among(const litryn_vector *items, const placed_item *x)
{
    const placed_item *all = items->data;
    size_t i = 0;
    while (i < items->length && !same_element(&all[i], x))
    {
        ++i;
    }
    return i < items->length;
}

/* Whether a reader goes to an element of the index. */
static bool led_to(const litryn_semantic_entry *e)
{
    return e->label[0] || litryn_semantic_kind_listed(e->kind);
}

/* The elements round `context` in paragraph `paragraph`, of which those the paragraph before does
 * not stand in begin here, the outermost first. Contexts are the tree realization made, so this
 * reads what the text really sits in, written or made by a call. */
static litryn_result place_round(places *pl, size_t context, size_t paragraph, size_t offset)
{
    const litryn_typography_result *typography = pl->items->typography;
    litryn_vector *out = &pl->p->placed_items;
    size_t first = out->length;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_typography_context *c = litryn_typography_context_at(typography, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        placed_item item = {.node = litryn_authored_handle_null(),
                            .made = litryn_semantic_unmade(),
                            .paragraph = paragraph,
                            .offset = offset};
        if (c->identity.domain == LITRYN_FLOW_AUTHORED)
        {
            item.node = c->owner;
        }
        else if (c->identity.domain == LITRYN_FLOW_GENERATED)
        {
            litryn_typography_context made; /* Its occurrence the text's. */
            TRY(litryn_typography_get_context(typography, context, &made));
            item.made = litryn_content_occurrence_at(pl->items->chunks, &pl->read_at,
                                                     made.identity.occurrence.held)
                            .made;
            item.made = item.made.place ? item.made : litryn_semantic_made_note(item.made);
        }
        const litryn_semantic_entry *entry = entry_of(pl->index, &item);
        if (entry && led_to(entry) && !among(&pl->here, &item))
        {
            TRY(among(&pl->before, &item) ? LITRYN_OK : litryn_vector_append(out, &item, 1));
            TRY(litryn_vector_append(&pl->here, &item, 1));
        }
        context = litryn_typography_parent(litryn_typography_store_of(typography), c, context);
    }
    placed_item *begun = out->data;
    for (size_t last = out->length; first + 1 < last; ++first)
    {
        const placed_item inner = begun[first];
        begun[first] = begun[--last];
        begun[last] = inner;
    }
    return LITRYN_OK;
}

/* The context of the mapping starting at logical position `at` of paragraph `q`; none without. */
static size_t mapping_context(const litryn_text_itemization_view *items, litryn_text_paragraph q,
                              size_t at)
{
    litryn_text_cursor mapping_at = {0};
    for (size_t j = q.first_mapping; j < q.first_mapping + q.mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        if (m.logical_start == at && m.logical_length)
        {
            return m.context;
        }
    }
    return LITRYN_TYPOGRAPHY_NONE;
}

/* The items of paragraphs [from, to), as many as there are: *end is where reading stopped. An
 * element going on from before `from` is given an item again: the list keeps its first. */
static litryn_result read_items(places *pl, size_t from, size_t to, size_t *end)
{
    const litryn_text_itemization_view *items = pl->items;
    const size_t count = items->paragraph_count;
    litryn_text_cursor read_at = {0};
    litryn_text_object_cursor object = litryn_text_sequence_object(
        from < count ? items->chunks : NULL,
        from < count ? litryn_text_paragraph_at(items, &read_at, from).logical_start : 0);
    pl->before.length = 0;
    size_t i = from;
    for (; i < count && i < to; ++i)
    {
        ++pl->counted->made;
        const litryn_text_paragraph q = litryn_text_paragraph_at(items, &read_at, i);
        pl->here.length = 0;
        TRY(place_round(pl, q.context, i, SIZE_MAX));
        for (; object.object && object.chunk.at.paragraph <= i; litryn_text_object_next(&object))
        {
            TRY(object.object->margin
                    ? place_round(pl, mapping_context(items, q, object.logical_start), i,
                                  object.logical_start - q.logical_start)
                    : LITRYN_OK);
        }
        const litryn_vector before = pl->before;
        pl->before = pl->here;
        pl->here = before;
    }
    *end = i;
    return LITRYN_OK;
}

/* The items of `was` for the paragraphs outside those the semantic lists read again (`remade`), at
 * the numbers they have now, and those of these read. */
static litryn_result take_items(places *pl, const litryn_native_presentation *was,
                                const litryn_vector *remade)
{
    const placed_item *held = was->placed_items.data;
    const size_t count = was->placed_items.length;
    const litryn_evaluated_run *runs = remade->data;
    size_t h = 0;
    size_t at = 0;    /* The first paragraph not yet read or taken. */
    size_t shift = 0; /* Modular: a paragraph's number less its number then. */
    for (size_t r = 0; r <= remade->length; ++r)
    {
        const size_t until = r < remade->length ? runs[r].was_first : SIZE_MAX;
        for (; h < count && held[h].paragraph < until; ++h)
        {
            placed_item x = held[h];
            x.paragraph += shift;
            if (x.paragraph >= at)
            {
                ++pl->counted->copied;
                TRY(litryn_vector_append(&pl->p->placed_items, &x, 1));
            }
        }
        if (r == remade->length)
        {
            break;
        }
        const size_t was_end = runs[r].was_first + runs[r].was_count;
        const size_t begun = h;
        while (h < count && held[h].paragraph < was_end)
        {
            ++h;
        }
        const size_t to = runs[r].first + runs[r].count;
        shift = to - was_end;
        const size_t from = runs[r].first > at ? runs[r].first : at;
        /* What began in the run may go on after it and have lost its first paragraph: the next one
         * is read too. */
        const size_t end = to + (h > begun);
        if (from < end)
        {
            TRY(read_items(pl, from, end, &at));
        }
    }
    return LITRYN_OK;
}

/* Whether one of `items` that `seen` holds, each as its number plus one, is of the element of `x`;
 * when none is, it is added as item `number`. */
static bool element_seen(const placed_item *items, const placed_item *x, size_t number,
                         size_t *seen, size_t mask)
{
    const litryn_u64 named = (litryn_u64)x->node.index << 32 ^
                             ((litryn_u64)x->made.call.index << 24) ^
                             ((litryn_u64)x->made.mark << 16) ^ x->made.place;
    size_t slot = litryn_hash_slot(named, mask);
    for (; seen[slot]; slot = (slot + 1) & mask)
    {
        if (same_element(&items[seen[slot] - 1], x))
        {
            return true;
        }
    }
    seen[slot] = number + 1;
    return false;
}

/* What an element is in the tagged output: an endnote an item of the list its \\endnotes sets, an
 * equation no element of its own. */
static litryn_text_svg_role role_of(const litryn_semantic_entry *e)
{
    switch (e->kind)
    {
        case LITRYN_SEMANTIC_HEADING:
            return LITRYN_TEXT_SVG_ROLE_H;
        case LITRYN_SEMANTIC_FIGURE:
            return LITRYN_TEXT_SVG_ROLE_FIGURE;
        case LITRYN_SEMANTIC_TABLE:
            return LITRYN_TEXT_SVG_ROLE_TABLE;
        case LITRYN_SEMANTIC_ITEM:
            return LITRYN_TEXT_SVG_ROLE_LI;
        case LITRYN_SEMANTIC_NOTE:
            return e->level == 1 ? LITRYN_TEXT_SVG_ROLE_NOTE : LITRYN_TEXT_SVG_ROLE_LI;
        default:
            return LITRYN_TEXT_SVG_ROLE_COUNT;
    }
}

static int by_rank(const void *a, const void *b)
{
    const litryn_native_place *x = a;
    const litryn_native_place *y = b;
    const int rank = (x->rank > y->rank) - (x->rank < y->rank);
    const int line = (x->line > y->line) - (x->line < y->line);
    return rank ? rank : line ? line : strcmp(x->label, y->label);
}

/* The places put together from the items: each element's once, on the line its first item gives,
 * which alone is kept. */
static litryn_result join_places(places *pl, litryn_allocator a)
{
    litryn_native_presentation *p = pl->p;
    placed_item *items = p->placed_items.data;
    const size_t count = p->placed_items.length;
    if (!count)
    {
        return LITRYN_OK;
    }
    size_t slots = 4;
    while (slots / 2 < count)
    {
        slots *= 2;
    }
    size_t *seen = NULL;
    TRY(litryn_allocate(a, slots * sizeof(*seen), _Alignof(size_t), (void **)&seen));
    memset(seen, 0, slots * sizeof(*seen));
    litryn_result s = LITRYN_OK;
    bool ordered = true;
    size_t kept = 0;
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        const placed_item item = items[i];
        const litryn_semantic_entry *entry = entry_of(pl->index, &item);
        if (!entry || !led_to(entry) || element_seen(items, &item, kept, seen, slots - 1))
        {
            continue;
        }
        items[kept++] = item;
        const size_t paragraph = item.paragraph;
        litryn_native_place placed = {.rank = SIZE_MAX, .role = (int)role_of(entry), .label = ""};
        placed.line =
            item.offset == SIZE_MAX
                ? litryn_native_paragraph_line(pl->display, paragraph)
                : litryn_native_logical_line(
                      pl->display, paragraph,
                      litryn_text_paragraph_get(pl->items, paragraph).logical_start + item.offset);
        if (placed.line == SIZE_MAX)
        {
            continue;
        }
        if (entry->story == pl->story && pl->entries)
        {
            const size_t rank = litryn_semantic_place(pl->index, entry) - pl->first;
            placed.rank = rank < pl->entries ? rank : SIZE_MAX;
        }
        const litryn_native_place *last = p->placed.data;
        ordered = ordered && (!p->placed.length || last[p->placed.length - 1].rank <= placed.rank);
        s = entry->label[0] ? litryn_held_text_copy(&p->names, entry->label, &placed.label)
                            : LITRYN_OK;
        s = s == LITRYN_OK ? litryn_vector_append(&p->placed, &placed, 1) : s;
    }
    p->placed_items.length = kept;
    litryn_deallocate(a, seen, slots * sizeof(*seen), _Alignof(size_t));
    if (s == LITRYN_OK && !ordered)
    {
        qsort(p->placed.data, p->placed.length, sizeof(litryn_native_place), by_rank);
    }
    return s;
}

/* The oracle of where paragraphs stand: every display line read in turn gives each paragraph the
 * first line the composition does, and each object the same line. */
static litryn_result lines_checked(const places *pl, litryn_allocator a)
{
    const litryn_text_display_view *d = pl->display;
    const size_t count = pl->items->paragraph_count;
    if (!count)
    {
        return LITRYN_OK;
    }
    size_t *first = NULL;
    TRY(litryn_allocate(a, count * sizeof(*first), _Alignof(size_t), (void **)&first));
    for (size_t i = 0; i < count; ++i)
    {
        first[i] = SIZE_MAX;
    }
    for (size_t li = 0; li < d->line_count; ++li)
    {
        const size_t i = litryn_text_display_line_paragraph(d, li);
        if (i < count &&
            (first[i] == SIZE_MAX || litryn_text_display_line_composition_line(d, li) <
                                         litryn_text_display_line_composition_line(d, first[i])))
        {
            first[i] = li;
        }
    }
    bool same = true;
    for (size_t i = 0; i < count; ++i)
    {
        same &= first[i] == litryn_native_paragraph_line(d, i);
    }
    litryn_deallocate(a, first, count * sizeof(*first), _Alignof(size_t));
    const placed_item *items = pl->p->placed_items.data;
    for (size_t i = 0; i < pl->p->placed_items.length; ++i)
    {
        if (items[i].offset == SIZE_MAX)
        {
            continue;
        }
        const size_t at = litryn_text_paragraph_get(pl->items, items[i].paragraph).logical_start +
                          items[i].offset;
        size_t holding = SIZE_MAX;
        for (size_t li = 0; li < d->line_count && holding == SIZE_MAX; ++li)
        {
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, li);
            holding = l.paragraph == items[i].paragraph && at >= l.logical_start &&
                              at - l.logical_start < l.logical_length
                          ? li
                          : SIZE_MAX;
        }
        same &= holding == litryn_native_logical_line(d, items[i].paragraph, at);
    }
    return same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_native_places_init(litryn_native_presentation *p, litryn_allocator a)
{
    return litryn_vector_init(&p->placed_items, a, sizeof(placed_item), _Alignof(placed_item));
}

litryn_result litryn_native_places(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_text_itemization_view *items,
                                   const litryn_text_display_view *display,
                                   const litryn_live_native_policy *policy,
                                   const litryn_native_presentation *was,
                                   const litryn_vector *remade, bool verify,
                                   litryn_stage_count *counted)
{
    places pl = {.p = p,
                 .items = items,
                 .display = display,
                 .index = policy->semantics ? policy->semantics
                                            : litryn_publishing_semantics(policy->publishing),
                 .story = policy->story,
                 .counted = counted};
    /* The physical number of a copy is no story of the index. */
    if (!litryn_publishing_story_at(policy->publishing, policy->story).copy.text)
    {
        (void)litryn_semantic_story_entries(pl.index, policy->story, &pl.first, &pl.entries);
    }
    litryn_result s = litryn_vector_init(&pl.before, a, sizeof(placed_item), _Alignof(placed_item));
    s = s == LITRYN_OK ? litryn_vector_init(&pl.here, a, sizeof(placed_item), _Alignof(placed_item))
                       : s;
    size_t end = 0;
    s = s != LITRYN_OK  ? s
        : was && remade ? take_items(&pl, was, remade)
                        : read_items(&pl, 0, items->paragraph_count, &end);
    s = s == LITRYN_OK ? join_places(&pl, a) : s;
    s = s == LITRYN_OK && verify ? lines_checked(&pl, a) : s;
    litryn_vector_destroy(&pl.here);
    litryn_vector_destroy(&pl.before);
    return s;
}
