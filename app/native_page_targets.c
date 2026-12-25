#include "native_page_targets.h"

#include "content_occurrences.h"
#include "hash_slot.h"
#include "native_semantics.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

litryn_result litryn_native_enclosing(const litryn_typography_result *typography,
                                      const litryn_authored_result *authored, size_t context,
                                      litryn_u64 forms, litryn_typography_semantic generated_first,
                                      litryn_typography_semantic generated_second,
                                      litryn_authored_handle *out, size_t *out_generated)
{
    *out = litryn_authored_handle_null();
    *out_generated = SIZE_MAX;
    while (context != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_typography_context *c = litryn_typography_context_at(typography, context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == generated_first || c->semantic == generated_second)
        {
            *out_generated = context;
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
                    *out = c->owner;
                    return LITRYN_OK;
                }
            }
        }
        context = litryn_typography_parent(litryn_typography_store_of(typography), c, context);
    }
    return LITRYN_OK;
}

/* The id a placed heading, figure or table carries, its index entry's or, generated, its
 * typography context's, as where references to it go: its first line, held once in `p`'s names. */
static litryn_result label_name(const litryn_typography_result *typography,
                                const litryn_semantic_entry *entry, size_t generated,
                                const char **named, size_t *length)
{
    *named = entry ? entry->label : "";
    *length = strlen(*named);
    if (!entry && generated != SIZE_MAX)
    {
        litryn_typography_context made;
        TRY(litryn_typography_get_context(typography, generated, &made));
        *named = litryn_typography_semantic_label(typography, &made, length);
    }
    return LITRYN_OK;
}

/* What a paragraph places (placed_item.kind): a label of its own, a margin figure's, and a
 * heading's, figure's or table's first line (PLACED_FORM plus its form's number). */
enum
{
    PLACED_LABEL,
    PLACED_MARGIN,
    PLACED_FORM
};

#define PLACED_FORMS 3u

static const litryn_authored_core_form placed_forms[PLACED_FORMS] = {
    LITRYN_AUTHORED_CORE_HEADING, LITRYN_AUTHORED_CORE_FIGURE, LITRYN_AUTHORED_CORE_TABLE};
static const litryn_typography_semantic placed_made_by[PLACED_FORMS] = {
    LITRYN_TYPOGRAPHY_SEMANTIC_HEADING, LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
    LITRYN_TYPOGRAPHY_SEMANTIC_TABLE};
static const litryn_semantic_kind placed_kinds[PLACED_FORMS] = {
    LITRYN_SEMANTIC_HEADING, LITRYN_SEMANTIC_FIGURE, LITRYN_SEMANTIC_TABLE};

/* One thing paragraph `paragraph` places: on its first line or, a margin figure, on the line
 * holding its object, which is at logical offset `offset` of the paragraph. A paragraph's label is
 * in the story's semantic chunk of that paragraph. Constructs are found again from the paragraph
 * each time the lists are put together: a context's number is its capture's. */
typedef struct placed_item
{
    unsigned kind;
    size_t paragraph, offset;
    const char *label;
} placed_item;

/* A capture's places being made (litryn_native_places). */
typedef struct places
{
    litryn_native_presentation *p;
    const litryn_text_itemization_view *items;
    const litryn_text_display_view *display;
    const litryn_authored_result *authored;
    const litryn_live_native_policy *policy;
    const litryn_semantic_index *margins; /* The index margin figures' labels are found in. */
    const litryn_semantic_index *ranked;  /* The one headings, figures and tables are ranked in. */
    size_t first, entries;                /* The story's entries in `ranked`. */
    unsigned forms;                       /* Bit f: the story has an entry of placed_forms[f]. */
    litryn_native_label_reader labels_at;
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

static litryn_result place(places *pl, unsigned kind, size_t paragraph, size_t offset,
                           const char *label)
{
    const placed_item item = {
        .kind = kind, .paragraph = paragraph, .offset = offset, .label = label};
    return litryn_vector_append(&pl->p->placed_items, &item, 1);
}

/* The construct of form placed_forms[f] paragraph `paragraph` sits in, authored or generated (its
 * context). */
static litryn_result form_owner(const places *pl, unsigned f, size_t paragraph,
                                litryn_authored_handle *owner, size_t *generated)
{
    return litryn_native_enclosing(pl->items->typography, pl->authored,
                                   litryn_text_paragraph_get(pl->items, paragraph).context,
                                   litryn_native_form(placed_forms[f]), placed_made_by[f],
                                   placed_made_by[f], owner, generated);
}

/* The figure a margin object at logical position `at` of paragraph `paragraph` stands in, from the
 * mapping starting there: *found false when none does. */
static litryn_result margin_owner(const places *pl, size_t paragraph, size_t at,
                                  litryn_authored_handle *owner, size_t *generated, bool *found)
{
    const litryn_text_itemization_view *items = pl->items;
    const litryn_text_paragraph q = litryn_text_paragraph_get(items, paragraph);
    *found = false;
    litryn_text_cursor mapping_at = {0};
    for (size_t j = q.first_mapping; j < q.first_mapping + q.mapping_count; ++j)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(items, &mapping_at, j);
        if (m.logical_start != at || !m.logical_length)
        {
            continue;
        }
        *found = true;
        return litryn_native_enclosing(items->typography, pl->authored, m.context,
                                       litryn_native_form(LITRYN_AUTHORED_CORE_FIGURE),
                                       LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE,
                                       LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE, owner, generated);
    }
    return LITRYN_OK;
}

/* The items of paragraphs [from, to), then of those after them while a construct that goes on
 * there may have lost its first paragraph, which held its item: *end is where reading stopped. A
 * construct going on from before `from` may be given an item again: the lists keep its first. */
static litryn_result read_items(places *pl, size_t from, size_t to, size_t *end)
{
    const litryn_text_itemization_view *items = pl->items;
    const size_t count = items->paragraph_count;
    litryn_authored_handle previous[PLACED_FORMS];
    size_t previous_generated[PLACED_FORMS];
    for (unsigned f = 0; f < PLACED_FORMS; ++f)
    {
        previous[f] = litryn_authored_handle_null();
        previous_generated[f] = SIZE_MAX;
    }
    unsigned open = pl->forms; /* The forms still to be asked past `to`. */
    litryn_text_cursor read_at = {0};
    litryn_text_object_cursor object = litryn_text_sequence_object(
        pl->margins && from < count ? items->chunks : NULL,
        from < count ? litryn_text_paragraph_at(items, &read_at, from).logical_start : 0);
    size_t i = from;
    for (; i < count && (i < to || open); ++i)
    {
        ++pl->counted->made;
        const litryn_text_paragraph q = litryn_text_paragraph_at(items, &read_at, i);
        const char *labels[2];
        TRY(litryn_native_semantics_paragraph_labels(pl->p, i, &pl->labels_at, labels));
        for (unsigned pass = 0; pass < 2; ++pass)
        {
            TRY(labels[pass][0] ? place(pl, PLACED_LABEL, i, 0, labels[pass]) : LITRYN_OK);
        }
        for (; object.object && object.chunk.at.index <= i; litryn_text_object_next(&object))
        {
            TRY(object.object->margin
                    ? place(pl, PLACED_MARGIN, i, object.logical_start - q.logical_start, NULL)
                    : LITRYN_OK);
        }
        for (unsigned f = 0; f < PLACED_FORMS; ++f)
        {
            const unsigned bit = 1u << f;
            const bool read =
                q.record->kind == LITRYN_TEXT_PARAGRAPH_TEXT && (f || q.record->heading_level);
            if (!(pl->forms & bit) || (!read && (i < to || !(open & bit))))
            {
                continue;
            }
            litryn_authored_handle owner;
            size_t generated;
            TRY(form_owner(pl, f, i, &owner, &generated));
            const bool authored_owner = litryn_authored_handle_is_valid(owner);
            const bool owned = authored_owner || generated != SIZE_MAX;
            open &= i >= to && (read || !owned) ? ~bit : ~0u;
            if (!read || !owned ||
                (authored_owner && litryn_authored_handle_equal(owner, previous[f])) ||
                (generated != SIZE_MAX && generated == previous_generated[f]))
            {
                continue; /* None, or the same construct's next paragraph. */
            }
            previous[f] = owner;
            previous_generated[f] = generated;
            TRY(place(pl, PLACED_FORM + f, i, 0, NULL));
        }
    }
    *end = i;
    return LITRYN_OK;
}

/* The items of `was` for the paragraphs the semantic lists took from it, at the numbers they have
 * now, and those of the runs made again (`remade`, ascending) read. */
static litryn_result take_items(places *pl, const litryn_native_presentation *was,
                                const litryn_vector *remade)
{
    const placed_item *held = was->placed_items.data;
    const size_t count = was->placed_items.length;
    const litryn_native_remade *runs = remade->data;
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
        while (h < count && held[h].paragraph < runs[r].was_end)
        {
            ++h;
        }
        const size_t to = runs[r].first + runs[r].count;
        shift = to - runs[r].was_end;
        const size_t from = runs[r].first > at ? runs[r].first : at;
        if (from <= to)
        {
            TRY(read_items(pl, from, to, &at));
        }
    }
    return LITRYN_OK;
}

/* A label's bytes hashed (FNV-1a), for the set the labels are put together with. */
static litryn_u64 label_hash(const char *label, size_t length)
{
    litryn_u64 h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < length; ++i)
    {
        h = (h ^ (unsigned char)label[i]) * UINT64_C(0x100000001b3);
    }
    return h;
}

/* Whether `label` (length bytes) is already among p's labels, the set `seen` holding each one's
 * number plus one; when not, it is added to the set as label number `adding`. */
static bool label_seen(const litryn_native_presentation *p, size_t *seen, size_t mask,
                       const char *label, size_t length, size_t adding)
{
    const litryn_native_label *labels = p->labels.data;
    size_t slot = litryn_hash_slot(label_hash(label, length), mask);
    for (; seen[slot]; slot = (slot + 1) & mask)
    {
        const char *at = labels[seen[slot] - 1].label;
        if (!strncmp(at, label, length) && !at[length])
        {
            return true;
        }
    }
    seen[slot] = adding + 1;
    return false;
}

/* The labels put together from the items: the paragraphs', then the margin figures', each label
 * once, at its first placed line. */
static litryn_result join_labels(places *pl, litryn_allocator a)
{
    litryn_native_presentation *p = pl->p;
    const placed_item *items = p->placed_items.data;
    size_t labelled = 0;
    for (size_t i = 0; i < p->placed_items.length; ++i)
    {
        labelled += items[i].kind < PLACED_FORM;
    }
    if (!labelled)
    {
        return LITRYN_OK;
    }
    size_t slots = 4;
    while (slots / 2 < labelled)
    {
        slots *= 2;
    }
    size_t *seen = NULL;
    TRY(litryn_allocate(a, slots * sizeof(*seen), _Alignof(size_t), (void **)&seen));
    memset(seen, 0, slots * sizeof(*seen));
    litryn_result s = LITRYN_OK;
    for (unsigned kind = PLACED_LABEL; kind <= PLACED_MARGIN; ++kind)
    {
        for (size_t i = 0; s == LITRYN_OK && i < p->placed_items.length; ++i)
        {
            if (items[i].kind != kind)
            {
                continue;
            }
            const char *named = items[i].label ? items[i].label : "";
            size_t length = strlen(named);
            const size_t paragraph = items[i].paragraph;
            const size_t at =
                litryn_text_paragraph_get(pl->items, paragraph).logical_start + items[i].offset;
            const size_t line = kind == PLACED_LABEL
                                    ? litryn_native_paragraph_line(pl->display, paragraph)
                                    : litryn_native_logical_line(pl->display, paragraph, at);
            if (line == SIZE_MAX)
            {
                continue;
            }
            if (kind == PLACED_MARGIN)
            {
                litryn_authored_handle owner;
                size_t generated = SIZE_MAX;
                bool found = false;
                s = margin_owner(pl, paragraph, at, &owner, &generated, &found);
                const litryn_semantic_entry *entry =
                    s == LITRYN_OK && found && litryn_authored_handle_is_valid(owner)
                        ? litryn_semantic_find_node(pl->margins, owner)
                        : NULL;
                s = s == LITRYN_OK && found
                        ? label_name(pl->items->typography, entry, generated, &named, &length)
                        : s;
            }
            if (s != LITRYN_OK || !length ||
                label_seen(p, seen, slots - 1, named, length, p->labels.length))
            {
                continue;
            }
            litryn_native_label label = {.line = line, .label = named};
            s = kind == PLACED_MARGIN
                    ? litryn_held_text_hold(&p->names, named, length, &label.label)
                    : s;
            s = s == LITRYN_OK ? litryn_vector_append(&p->labels, &label, 1) : s;
        }
    }
    litryn_deallocate(a, seen, slots * sizeof(*seen), _Alignof(size_t));
    return s;
}

/* The entry of the construct of form f paragraph `paragraph` sits in, NULL for one the story's
 * index does not rank. */
static litryn_result form_entry(const places *pl, unsigned f, size_t paragraph,
                                const litryn_semantic_entry **out)
{
    *out = NULL;
    litryn_authored_handle owner;
    size_t generated;
    TRY(form_owner(pl, f, paragraph, &owner, &generated));
    const litryn_semantic_entry *entry = NULL;
    if (litryn_authored_handle_is_valid(owner))
    {
        entry = litryn_semantic_find_node(pl->ranked, owner);
    }
    else if (generated != SIZE_MAX)
    {
        litryn_typography_context made;
        litryn_content_cursor at = {0};
        TRY(litryn_typography_get_context(pl->items->typography, generated, &made));
        entry = litryn_semantic_find_generated(
            pl->ranked,
            litryn_content_occurrence_at(pl->items->chunks, &at, made.identity.occurrence.held)
                .made);
    }
    if (entry && entry->story == pl->policy->story && entry->kind == placed_kinds[f] &&
        litryn_semantic_place(pl->ranked, entry) - pl->first < pl->entries)
    {
        *out = entry;
    }
    return LITRYN_OK;
}

/* Each form's constructs put together from the items in paragraph order, each once, on its first
 * paragraph's first line: found by the construct the paragraph sits in, as labels are, and named
 * by its rank among the story's entries of the index its text read. A table's first line is its
 * caption's when written above its rows. */
static litryn_result join_forms(places *pl, litryn_allocator a)
{
    litryn_native_presentation *p = pl->p;
    const placed_item *items = p->placed_items.data;
    litryn_vector *out[PLACED_FORMS] = {&p->headings, &p->placed_figures, &p->placed_tables};
    if (!pl->forms)
    {
        return LITRYN_OK;
    }
    bool *seen = NULL;
    TRY(litryn_allocate(a, pl->entries * sizeof(*seen), _Alignof(bool), (void **)&seen));
    memset(seen, 0, pl->entries * sizeof(*seen));
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < p->placed_items.length; ++i)
    {
        if (items[i].kind < PLACED_FORM)
        {
            continue;
        }
        const unsigned f = items[i].kind - PLACED_FORM;
        const litryn_semantic_entry *entry = NULL;
        s = form_entry(pl, f, items[i].paragraph, &entry);
        const size_t rank =
            s == LITRYN_OK && entry ? litryn_semantic_place(pl->ranked, entry) - pl->first : 0;
        if (s != LITRYN_OK || !entry || seen[rank])
        {
            continue;
        }
        seen[rank] = true;
        const litryn_native_heading placed = {
            .rank = rank, .line = litryn_native_paragraph_line(pl->display, items[i].paragraph)};
        s = litryn_vector_append(out[f], &placed, 1);
    }
    litryn_deallocate(a, seen, pl->entries * sizeof(*seen), _Alignof(bool));
    return s;
}

/* The oracle of where paragraphs stand: every display line read in turn gives each paragraph the
 * first line the composition does, and each margin figure the same line. */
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
        if (items[i].kind != PLACED_MARGIN)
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

litryn_result litryn_native_places(
    litryn_allocator a, litryn_native_presentation *p, const litryn_text_itemization_view *items,
    const litryn_text_display_view *display, const litryn_authored_result *authored,
    const litryn_live_native_policy *policy, const litryn_native_presentation *was,
    const litryn_vector *remade, bool verify, litryn_stage_count *counted)
{
    places pl = {.p = p,
                 .items = items,
                 .display = display,
                 .authored = authored,
                 .policy = policy,
                 .margins = litryn_publishing_semantics(policy->publishing),
                 .counted = counted};
    pl.ranked =
        policy->semantics ? policy->semantics : litryn_publishing_semantics(policy->publishing);
    (void)litryn_semantic_story_entries(pl.ranked, policy->story, &pl.first, &pl.entries);
    /* A story's entries are one stretch: a form with none there is placed nowhere. */
    for (unsigned f = 0; pl.entries && f < PLACED_FORMS; ++f)
    {
        litryn_semantic_cursor at =
            litryn_semantic_from(pl.ranked, pl.first, 1u << placed_kinds[f]);
        pl.forms |= litryn_semantic_next(&at) && at.place - pl.first < pl.entries ? 1u << f : 0u;
    }
    p->placed_forms = pl.forms | (pl.margins ? 1u << PLACED_FORMS : 0u);
    size_t end = 0;
    TRY(was && remade && was->placed_forms == p->placed_forms
            ? take_items(&pl, was, remade)
            : read_items(&pl, 0, items->paragraph_count, &end));
    if (policy->work)
    {
        policy->work->label_seeks = litryn_stage_sum(policy->work->label_seeks, pl.labels_at.seeks);
    }
    TRY(join_labels(&pl, a));
    TRY(join_forms(&pl, a));
    return verify ? lines_checked(&pl, a) : LITRYN_OK;
}

/* The view supplies the editor's sorted list of paragraphs to check.
 * Test each target once, even when many paragraphs were replaced. */
bool litryn_native_hold_paragraphs(const litryn_native_presentation *was,
                                   const litryn_evaluated_taken *taken, size_t paragraphs,
                                   const litryn_evaluated_run *runs, size_t run_count,
                                   size_t *count)
{
    *count = 0;
    /* The driver may also have made the unit past the last paragraph. */
    const size_t made = taken->made_count;
    const size_t n = made - (made && taken->made[made - 1] == paragraphs);
    if (!was || !was->frame || (n && taken->made[n - 1] >= paragraphs) ||
        (!run_count && (n || taken->run_count)))
    {
        return false;
    }
    for (size_t r = 0; r < run_count; ++r)
    {
        if (runs[r].first != runs[r].was_first || runs[r].count != runs[r].was_count)
        {
            return false;
        }
    }
    litryn_evaluated_cursor retained = {.taken = taken};
    const placed_item *at = was->placed_items.data;
    for (size_t i = 0; i < was->placed_items.length; ++i)
    {
        const size_t p = at[i].paragraph;
        if (at[i].kind < PLACED_FORM &&
            (p >= paragraphs || litryn_evaluated_kept(&retained, p) != p))
        {
            return false;
        }
    }
    *count = n;
    return true;
}
