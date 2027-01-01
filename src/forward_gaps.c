#include "forward_target_internal.h"
#include <stdlib.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* A place of the displayed text and the chunk that shows it; at SIZE_MAX: none. */
typedef struct spot
{
    size_t at, chunk;
} spot;

static const spot nowhere = {SIZE_MAX, SIZE_MAX};

/* What tells where the words of an occurrence would be seen: from where to where it and what
 * stands in it are shown, where the last thing shown before it in what it stands in ends and the
 * next after it starts, and from these the place. */
typedef struct evidence
{
    spot first, end, before, after, place;
    spot passed; /* What the last one passed of what stands in it gives the next. */
    size_t component;
} evidence;

/* An input shown once with nothing written in it. */
typedef struct vacant
{
    size_t input, occurrence;
    litryn_authored_handle content;
} vacant;

typedef struct placed
{
    size_t chunk;
    litryn_forward_target target;
} placed;

litryn_result litryn_forward_gaps_init(litryn_forward_gaps *g, litryn_allocator a)
{
    *g = (litryn_forward_gaps){.group = SIZE_MAX};
    TRY(litryn_vector_init(&g->vacant, a, sizeof(vacant), _Alignof(vacant)));
    TRY(litryn_vector_init(&g->evidence, a, sizeof(evidence), _Alignof(evidence)));
    return litryn_vector_init(&g->placed, a, sizeof(placed), _Alignof(placed));
}

void litryn_forward_gaps_destroy(litryn_forward_gaps *g)
{
    litryn_vector_destroy(&g->placed);
    litryn_vector_destroy(&g->evidence);
    litryn_vector_destroy(&g->vacant);
}

/* Which occurrence paragraph `p` alone shows the place of, as a part numbers it: one with nothing
 * in it; SIZE_MAX for none. */
static size_t caret_of(const litryn_text_paragraph *p)
{
    return p->record && (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
                         p->record->transient)
               ? p->identity.occurrence
               : SIZE_MAX;
}

/* Whether a part shows something made since its base's cut, and in *open whether it shows a text
 * that was open there. */
static bool shows_made(const litryn_text_part *part, bool *open)
{
    size_t number = caret_of(&part->paragraph);
    bool made = number < LITRYN_TEXT_NUMBER_SCOPE;
    *open = !made && number != SIZE_MAX;
    for (size_t k = 0; k < part->supplier_count; ++k)
    {
        number = part->suppliers[k].owner.occurrence;
        made = made || number < LITRYN_TEXT_NUMBER_SCOPE;
        *open = *open || (number >= LITRYN_TEXT_NUMBER_SCOPE && number != SIZE_MAX);
    }
    return made;
}

/* The empty inputs of the calls met since the cut at occurrence `group`. */
static litryn_result vacant_find(const litryn_forward_answering *c, litryn_forward_targets *t,
                                 litryn_forward_gaps *g, size_t group)
{
    const litryn_text_sequence *chunks = c->v->records.chunks;
    const litryn_text_place *at = NULL;
    const litryn_text_nodes *n = litryn_text_sequence_nodes(chunks, &g->made.chunk, group, &at);
    const size_t count = n ? n->called[LITRYN_TEXT_FORWARDS] : 0;
    size_t before[LITRYN_TEXT_CALLED] = {0};
    if (count)
    {
        litryn_text_sequence_called_before(chunks, at->base.called, before);
    }
    g->group = group;
    g->nodes = n;
    g->vacant.length = g->placed.length = 0;
    g->first = g->end = 0;
    TRY(litryn_forward_charge(&t->visits, count, c->limits.visits));
    for (size_t k = 0; k < count; ++k)
    {
        const size_t input = before[LITRYN_TEXT_FORWARDS] + k;
        const litryn_content_forwarded f = litryn_content_forward_at(chunks, &g->made, input);
        if (f.occurrence < group || f.occurrence - group >= n->count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_authored_node_info info = {0};
        TRY(f.repeated ? LITRYN_OK : litryn_authored_result_node(c->authored, f.content, &info));
        if (f.repeated || info.kind != LITRYN_AUTHORED_CONTENT || info.child_count || info.flags ||
            info.issue_count)
        {
            continue;
        }
        const vacant x = {input, f.occurrence - group, f.content};
        TRY(litryn_vector_append(&g->vacant, &x, 1));
    }
    return LITRYN_OK;
}

static void include(evidence *x, spot first, spot end)
{
    if (x->first.at == SIZE_MAX || first.at < x->first.at)
    {
        x->first = first;
    }
    if (x->end.at == SIZE_MAX || end.at > x->end.at)
    {
        x->end = end;
    }
}

/* What the chunk at `place` shows of the occurrences: of a mapping its bytes, none where it is
 * suppressed, and of a paragraph with nothing in it the caret's place. */
static litryn_result chunk_covers(const litryn_forward_answering *c, litryn_forward_targets *t,
                                  litryn_forward_gaps *g, const litryn_text_place *place)
{
    evidence *const x = g->evidence.data;
    const size_t mappings = place->chunk->mapping_count;
    TRY(litryn_forward_charge(&t->visits, mappings, c->limits.visits));
    for (size_t k = 0; k < mappings; ++k)
    {
        const litryn_text_mapping_record m = litryn_text_chunk_mapping(place->chunk, k);
        const size_t made = place->part->suppliers[m.supplier].owner.occurrence;
        if (made < g->nodes->count)
        {
            const size_t start = place->logical + m.logical_start;
            include(&x[made], (spot){start, place->index},
                    (spot){start + m.logical_length, place->index});
        }
    }
    const litryn_text_paragraph *p = &place->part->paragraph;
    const size_t made = caret_of(p);
    if (made < g->nodes->count)
    {
        const spot at = {place->logical + p->logical_start + p->logical_length, place->index};
        include(&x[made], at, at);
    }
    return LITRYN_OK;
}

/* Chunk `index`, beside those read, where it was made with the same calls: *joins. */
static litryn_result chunk_joins(const litryn_forward_answering *c, litryn_forward_targets *t,
                                 litryn_forward_gaps *g, size_t index, bool *joins)
{
    const litryn_text_place *place = litryn_text_place_at(&g->near, c->v->records.chunks, index);
    bool open;
    *joins = place->base.occurrence == g->group && (shows_made(place->part, &open) || !open);
    return *joins ? chunk_covers(c, t, g, place) : LITRYN_OK;
}

/* The chunks round the one at `place` that show what was made with its calls. */
static litryn_result chunks_cover(const litryn_forward_answering *c, litryn_forward_targets *t,
                                  litryn_forward_gaps *g, const litryn_text_place *place)
{
    bool joins = true;
    TRY(chunk_covers(c, t, g, place));
    g->first = place->index;
    g->end = g->first + 1;
    while (joins && g->first > 0)
    {
        TRY(chunk_joins(c, t, g, g->first - 1, &joins));
        g->first = joins ? g->first - 1 : g->first;
    }
    joins = true;
    while (joins && g->end < c->v->records.chunk_count)
    {
        TRY(chunk_joins(c, t, g, g->end, &joins));
        g->end = joins ? g->end + 1 : g->end;
    }
    return LITRYN_OK;
}

/* Where each occurrence's words would be seen, of those that stand in a call: where what is shown
 * before it and after it in what it stands in meet, or at the one of the two there is, or else
 * where that would be. Parents come before their children: from the last back what each shows is
 * found, with what comes after it, and then from the first on the places. */
static void evidence_place(const litryn_forward_answering *c, litryn_forward_gaps *g)
{
    const litryn_text_node *const nodes = g->nodes->nodes;
    const size_t count = g->nodes->count;
    evidence *const x = g->evidence.data;
    for (size_t k = count; k-- > 0;)
    {
        x[k].component =
            litryn_content_placement_at(c->v->records.chunks, &g->made, g->group + k).component;
        evidence *const in = nodes[k].parent < k ? &x[nodes[k].parent] : NULL;
        x[k].after = in ? in->passed : nowhere;
        if (in && x[k].first.at != SIZE_MAX)
        {
            include(in, x[k].first, x[k].end);
            in->passed = x[k].first;
        }
    }
    for (size_t k = 0; k < count; ++k)
    {
        const bool shown = x[k].first.at != SIZE_MAX;
        evidence *const in = nodes[k].parent < k ? &x[nodes[k].parent] : NULL;
        const spot before = in ? in->passed : nowhere;
        const spot after = x[k].after;
        x[k].passed = nowhere;
        if (in && shown)
        {
            in->passed = x[k].end;
        }
        if (!in || x[k].component != in->component) /* What was open at the cut is in no call. */
        {
            continue;
        }
        if (shown)
        {
            x[k].place = x[k].first.at == x[k].end.at ? x[k].first : nowhere;
        }
        else if (before.at != SIZE_MAX && after.at != SIZE_MAX)
        {
            x[k].place = before.at == after.at ? before : nowhere;
        }
        else
        {
            x[k].place = before.at != SIZE_MAX ? before : after.at != SIZE_MAX ? after : in->place;
        }
    }
}

static int by_place(const void *a, const void *b)
{
    const placed *x = a;
    const placed *y = b;
    const litryn_forward_target *s = &x->target;
    const litryn_forward_target *t = &y->target;
    const int chunk = (x->chunk > y->chunk) - (x->chunk < y->chunk);
    const int at = (s->logical_start > t->logical_start) - (s->logical_start < t->logical_start);
    const int input = (s->authority > t->authority) - (s->authority < t->authority);
    return chunk ? chunk : at ? at : input;
}

/* The gaps of the inputs whose words would be seen somewhere, each in the chunk that tells it. */
static litryn_result gaps_place(const litryn_forward_answering *c, litryn_forward_targets *t,
                                litryn_forward_gaps *g)
{
    const evidence *const x = g->evidence.data;
    const vacant *const input = g->vacant.data;
    for (size_t i = 0; i < g->vacant.length; ++i)
    {
        const spot place = x[input[i].occurrence].place;
        placed gap = {.chunk = place.chunk,
                      .target = {.authority = input[i].input,
                                 .owner = input[i].content,
                                 .logical_start = place.at,
                                 .kind = LITRYN_FORWARD_TARGET_GAP,
                                 .forwarded = true}};
        bool found = false;
        TRY(place.at == SIZE_MAX
                ? LITRYN_OK
                : litryn_forward_empty_place(c, t, gap.target.owner, &gap.target, &found));
        TRY(found ? litryn_vector_append(&g->placed, &gap, 1) : LITRYN_OK);
    }
    if (g->placed.length > 1)
    {
        qsort(g->placed.data, g->placed.length, sizeof(placed), by_place);
    }
    return LITRYN_OK;
}

/* The gaps of the chunks round the one at `place` that show what was made with its calls. */
static litryn_result gaps_find(const litryn_forward_answering *c, litryn_forward_targets *t,
                               litryn_forward_gaps *g, const litryn_text_place *place)
{
    const size_t count = g->nodes->count;
    const evidence none = {nowhere, nowhere, nowhere, nowhere, nowhere, nowhere, SIZE_MAX};
    if (count > c->limits.storage_bytes / sizeof(evidence))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_forward_charge(&t->visits, 2 * count, c->limits.visits));
    g->placed.length = g->evidence.length = 0;
    TRY(litryn_vector_reserve(&g->evidence, count));
    for (size_t k = 0; k < count; ++k)
    {
        TRY(litryn_vector_append(&g->evidence, &none, 1));
    }
    TRY(chunks_cover(c, t, g, place));
    evidence_place(c, g);
    return gaps_place(c, t, g);
}

litryn_result litryn_forward_gaps_seek(const litryn_forward_answering *c, litryn_forward_targets *t,
                                       litryn_forward_gaps *g, const litryn_text_place *place)
{
    bool open;
    if (c->v->forward_count && g->group != place->base.occurrence)
    {
        TRY(vacant_find(c, t, g, place->base.occurrence));
    }
    if (g->vacant.length && (place->index < g->first || place->index >= g->end) &&
        shows_made(place->part, &open))
    {
        TRY(gaps_find(c, t, g, place));
    }
    const placed *const gap = g->placed.data;
    size_t low = 0;
    size_t high = g->placed.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (gap[mid].chunk < place->index)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    g->next = low;
    g->chunk = place->index;
    return LITRYN_OK;
}

const litryn_forward_target *litryn_forward_gaps_next(litryn_forward_gaps *g, size_t until)
{
    const placed *const gap = g->placed.data;
    if (g->next == g->placed.length || gap[g->next].chunk != g->chunk ||
        gap[g->next].target.logical_start > until)
    {
        return NULL;
    }
    return &gap[g->next++].target;
}
