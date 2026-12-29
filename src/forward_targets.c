#include "forward_rows.h"
#include "forward_target_internal.h"
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

void litryn_forward_targets_destroy(litryn_forward_targets *t)
{
    if (t)
    {
        litryn_driver_sequence_drop(t->rows.sequence);
        litryn_text_sequence_drop(t->text);
        litryn_vector_destroy(&t->gaps);
        litryn_vector_destroy(&t->authorities);
        *t = (litryn_forward_targets){0};
    }
}

static bool is_object(const litryn_forward_target *target, litryn_authored_handle construct)
{
    return target->kind == LITRYN_FORWARD_TARGET_OBJECT &&
           litryn_authored_handle_equal(target->owner, construct);
}

static bool realized_near(const void *context, litryn_authored_handle construct)
{
    const litryn_forward_nearby *near = context;
    const litryn_forward_targets *t = near->targets;
    const size_t count = litryn_forward_target_count(t);
    litryn_forward_cursor below = {0};
    litryn_forward_cursor above = {0};
    for (size_t d = 0; near->at < count && (d <= near->at || d < count - near->at); ++d)
    {
        if (d <= near->at)
        {
            const litryn_forward_target x = litryn_forward_target_at(t, &below, near->at - d);
            if (is_object(&x, construct))
            {
                return true;
            }
        }
        if (d && d < count - near->at)
        {
            const litryn_forward_target x = litryn_forward_target_at(t, &above, near->at + d);
            if (is_object(&x, construct))
            {
                return true;
            }
        }
    }
    return false;
}

static bool problem_call(const void *context, litryn_authored_handle construct)
{
    const litryn_evaluated_snapshot *view = ((const litryn_forward_nearby *)context)->view;
    litryn_content_cursor at = {0};
    for (size_t i = 0; i < view->call_count; ++i)
    {
        const litryn_content_call call = litryn_content_call_at(view->records.chunks, &at, i);
        if (call.problem && litryn_authored_handle_equal(call.invocation, construct))
        {
            return true;
        }
    }
    return false;
}

litryn_authored_realized litryn_forward_realized(const litryn_forward_nearby *near)
{
    return (litryn_authored_realized){
        .object = realized_near, .context = near, .problem = near->view ? problem_call : NULL};
}

/* Completed-flow coverage, then sibling boundary propagation. One record per
 * occurrence; O(occurrences + mappings + Paragraphs), never one scan per lens.
 * Zero-length suppressed mappings are real final-position evidence. */
typedef struct placement
{
    size_t first, end, previous, next, scan_previous, scan_next, position;
} placement;

static void include(placement *p, size_t first, size_t end)
{
    if (p->first == SIZE_MAX || first < p->first)
    {
        p->first = first;
    }
    if (end > p->end)
    {
        p->end = end;
    }
}

static litryn_result logical_positions(const litryn_evaluated_snapshot *v, placement *p,
                                       size_t *visits, size_t cap)
{
    litryn_result s = litryn_forward_charge(visits, v->mapping_count, cap);
    if (s == LITRYN_OK)
    {
        s = litryn_forward_charge(visits, v->paragraph_count, cap);
    }
    for (size_t pass = 0; s == LITRYN_OK && pass < 5; ++pass)
    {
        s = litryn_forward_charge(visits, v->occurrence_count, cap);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        p[i] = (placement){SIZE_MAX, 0, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    }
    litryn_text_cursor at = {0};
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&v->records, &at, i);
        const litryn_text_mapping *m = &mapping;
        if (m->owner.occurrence >= v->occurrence_count ||
            m->logical_start > SIZE_MAX - m->logical_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        include(&p[m->owner.occurrence], m->logical_start, m->logical_start + m->logical_length);
    }
    litryn_text_cursor placed = {0};
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph paragraph_at =
            litryn_text_paragraph_at(&v->records, &placed, i);
        const litryn_text_paragraph *paragraph = &paragraph_at;
        if (paragraph->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
            paragraph->record->transient)
        {
            if (paragraph->identity.occurrence >= v->occurrence_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t caret = paragraph->logical_start + paragraph->logical_length;
            include(&p[paragraph->identity.occurrence], caret, caret);
        }
    }
    const litryn_text_sequence *chunks = v->records.chunks;
    litryn_text_cursor made = {0};
    for (size_t i = v->occurrence_count; i-- > 0;)
    {
        size_t parent = litryn_content_occurrence_parent(chunks, &made, i);
        if (parent != SIZE_MAX)
        {
            if (parent >= i)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (p[i].first != SIZE_MAX)
            {
                include(&p[parent], p[i].first, p[i].end);
            }
        }
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        size_t parent = litryn_content_occurrence_parent(chunks, &made, i);
        if (parent != SIZE_MAX)
        {
            p[i].previous = p[parent].scan_previous;
            if (p[i].first != SIZE_MAX)
            {
                p[parent].scan_previous = p[i].end;
            }
        }
    }
    for (size_t i = v->occurrence_count; i-- > 0;)
    {
        size_t parent = litryn_content_occurrence_parent(chunks, &made, i);
        if (parent != SIZE_MAX)
        {
            p[i].next = p[parent].scan_next;
            if (p[i].first != SIZE_MAX)
            {
                p[parent].scan_next = p[i].first;
            }
        }
    }
    litryn_content_cursor here = {0};
    litryn_content_cursor round = {0};
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        size_t parent = litryn_content_occurrence_parent(chunks, &made, i);
        if (parent == SIZE_MAX || litryn_evaluated_placement_at(v, &here, i).component !=
                                      litryn_evaluated_placement_at(v, &round, parent).component)
        {
            continue;
        }
        if (p[i].first != SIZE_MAX)
        {
            /* A suppressed mapping is explicit zero-output position evidence,
             * not a nonempty interval and not absence of evidence. */
            if (p[i].first == p[i].end)
            {
                p[i].position = p[i].first;
            }
            continue;
        }
        if (p[i].previous != SIZE_MAX && p[i].next != SIZE_MAX)
        {
            if (p[i].previous == p[i].next)
            {
                p[i].position = p[i].previous;
            }
        }
        else if (p[i].previous != SIZE_MAX || p[i].next != SIZE_MAX)
        {
            p[i].position = p[i].previous != SIZE_MAX ? p[i].previous : p[i].next;
        }
        else
        {
            p[i].position = p[parent].position;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_forward_association(const litryn_evaluated_snapshot *v,
                                         const litryn_source *source,
                                         const litryn_authored_result *authored)
{
    if (!source || !authored)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((v->story_source && v->story_source != source) ||
        (v->story_authored && v->story_authored != authored) ||
        litryn_source_revision(source) != v->identity.revision ||
        litryn_source_length(source) != v->identity.source_length)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_source_entry entry;
    litryn_result s = litryn_authored_result_source(authored, 0, &entry);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (entry.id.value != v->identity.source_id.value || entry.revision != v->identity.revision ||
        entry.length != v->identity.source_length)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return LITRYN_OK;
}

/* A note's mark, a \\ref, a \\page-number or a \\page-count written in this text: its generated
 * label (a mapping of its occurrence) is one inline object of its paragraph for editing
 * (LANGUAGE §5), owned by its construct, whose two ends are its stops; nothing inside the label
 * is one, and its bytes are never the label's. A note's label where the note is collected (the
 * marker its body hangs from, `marker`) stays read-only. *construct is null otherwise. `at` is a
 * cursor to occurrences. */
static litryn_result field_object(const litryn_evaluated_snapshot *v, litryn_content_cursor *at,
                                  const litryn_authored_result *authored,
                                  const litryn_text_mapping *m, bool marker,
                                  litryn_authored_handle *construct, litryn_authored_origin *whole)
{
    *construct = litryn_authored_handle_null();
    if (m->owner.domain != LITRYN_FLOW_GENERATED || !m->logical_length ||
        m->owner.occurrence >= v->occurrence_count)
    {
        return LITRYN_OK;
    }
    const litryn_content_occurrence o = litryn_evaluated_occurrence_at(v, at, m->owner.occurrence);
    if (o.owner.domain != LITRYN_FLOW_AUTHORED || o.invocation ||
        !litryn_authored_handle_is_valid(o.authored))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, o.authored, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info call;
    TRY(litryn_authored_result_construct(authored, o.authored, &call));
    const litryn_authored_core_form core = call.core_form;
    if (!call.complete ||
        (!litryn_authored_core_note(core) && core != LITRYN_AUTHORED_CORE_REF &&
         core != LITRYN_AUTHORED_CORE_PAGE_NUMBER && core != LITRYN_AUTHORED_CORE_PAGE_COUNT &&
         core != LITRYN_AUTHORED_CORE_TODAY) ||
        (litryn_authored_core_note(core) && marker))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_whole(authored, o.authored, whole));
    if (whole->length && !whole->source_entry) /* Another file of a book: not this Source. */
    {
        *construct = o.authored;
    }
    return LITRYN_OK;
}

litryn_authored_text_edit_request
litryn_forward_edit_request(const litryn_evaluated_snapshot *v, const litryn_source *source,
                            const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_authored_handle text)
{
    return (litryn_authored_text_edit_request){.source = source,
                                               .syntax = syntax,
                                               .result = authored,
                                               .source_id = v->identity.source_id,
                                               .expected_revision = v->identity.revision,
                                               .expected_length = v->identity.source_length,
                                               .target = text};
}

/* What makes a view's rows of targets, and room for the one being made. */
typedef struct row_maker
{
    litryn_forward_answering c;
    litryn_forward_targets *t;
    litryn_allocator store;
    litryn_evaluated_mapping_cursor at; /* Its text cursor at the chunk being read. */
    litryn_content_cursor occurrence;
    litryn_text_cursor before; /* At the chunk before it. */
    litryn_typography_cursor contexts;
    litryn_vector targets; /* litryn_forward_target, their numbers the text's; */
    litryn_vector mapped;  /* litryn_u32, as litryn_forward_row.mappings; */
    litryn_vector texts;   /* and the Texts asked for (asked_text), by occurrence. */
    size_t label;          /* The occurrence whose generated label its last target is, if one's. */
} row_maker;

/* A Text's occurrence and its target in the row, LITRYN_FORWARD_ROW_NONE where it is no editing
 * target. */
typedef struct asked_text
{
    size_t occurrence;
    litryn_u32 target;
} asked_text;

static litryn_result maker_init(row_maker *w)
{
    TRY(litryn_vector_init(&w->targets, w->c.a, sizeof(litryn_forward_target),
                           _Alignof(litryn_forward_target)));
    TRY(litryn_vector_init(&w->mapped, w->c.a, sizeof(litryn_u32), _Alignof(litryn_u32)));
    return litryn_vector_init(&w->texts, w->c.a, sizeof(asked_text), _Alignof(asked_text));
}

static void maker_destroy(row_maker *w)
{
    litryn_vector_destroy(&w->texts);
    litryn_vector_destroy(&w->mapped);
    litryn_vector_destroy(&w->targets);
}

/* Whether the Text `text` of the words of `content` is an editing target. */
static litryn_result text_capable(row_maker *w, litryn_authored_handle text,
                                  litryn_authored_handle content, bool *capable)
{
    const litryn_forward_answering *c = &w->c;
    size_t records;
    TRY(litryn_forward_query_records(c, w->t, &records));
    /* A literal payload is its own bytes: a target with no structure to prove. The planner for it
     * (literal_edit in the session) needs none of the prose planner's evidence. */
    litryn_authored_text_fragment first;
    if (litryn_authored_result_text_fragment(c->authored, text, 0, &first) == LITRYN_OK &&
        first.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
    {
        *capable = true;
        return LITRYN_OK;
    }
    litryn_authored_text_edit_request r =
        litryn_forward_edit_request(c->v, c->source, c->syntax, c->authored, text);
    litryn_authored_edit_selection selection;
    litryn_authored_edit_capability cap;
    litryn_authored_edit_measurement work;
    TRY(litryn_authored_content_text_query(
        &r,
        (litryn_authored_content_scope){
            .content = content, .records = records, .bytes = c->limits.planner_bytes},
        &selection, &cap, &work));
    *capable = cap == LITRYN_AUTHORED_EDIT_CAPABLE;
    return litryn_forward_charge_query(c, w->t, &work);
}

/* A target added to the row being made, which mapping *held is the first to hold. */
static litryn_result target_added(row_maker *w, const litryn_forward_target *x, litryn_u32 *held)
{
    if (w->targets.length >= LITRYN_FORWARD_ROW_NONE)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *held = (litryn_u32)w->targets.length;
    return litryn_vector_append(&w->targets, x, 1);
}

/* The target of the Text mapping `m` shows, `x` but for what the Text says: one for each
 * occurrence of it. */
static litryn_result text_target(row_maker *w, const litryn_evaluated_mapping *m,
                                 litryn_forward_target x, litryn_u32 *held)
{
    const size_t occurrence = m->source.owner.occurrence;
    const asked_text *asked = w->texts.data;
    size_t k = w->texts.length;
    while (k && asked[k - 1].occurrence > occurrence)
    {
        --k; /* Of a Text shown before the last one, which is rare. */
    }
    if (k && asked[k - 1].occurrence == occurrence)
    {
        *held = asked[k - 1].target;
        return LITRYN_OK;
    }
    litryn_authored_handle content;
    TRY(litryn_forward_capture_content(&w->c, w->t, x.authority, &content));
    if (!x.forwarded)
    {
        TRY(litryn_forward_note_scope(w->c.v, &w->occurrence.chunk, w->c.authored, occurrence,
                                      &w->t->visits, w->c.limits.visits, &x.scope));
        x.scoped = litryn_authored_handle_is_valid(x.scope);
    }
    bool capable = false;
    TRY(text_capable(w, m->source.text, x.scoped ? x.scope : content, &capable));
    if (capable)
    {
        x.owner = m->source.text;
        x.logical_length = 0;
        TRY(target_added(w, &x, held));
    }
    const asked_text now = {.occurrence = occurrence, .target = *held};
    TRY(litryn_vector_append(&w->texts, &now, 1));
    asked_text *at = (asked_text *)w->texts.data + k;
    memmove(at + 1, at, (w->texts.length - 1 - k) * sizeof(*at));
    *at = now;
    return LITRYN_OK;
}

/* The target mapping `i` of the chunk at `place` holds, made or lengthened: *held is
 * LITRYN_FORWARD_ROW_NONE when it holds none. */
static litryn_result mapping_target(row_maker *w, const litryn_text_place *place, size_t i,
                                    litryn_u32 *held)
{
    *held = LITRYN_FORWARD_ROW_NONE;
    const litryn_evaluated_snapshot *v = w->c.v;
    const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(v, &w->at, i);
    const litryn_evaluated_mapping *m = &mapping;
    TRY(litryn_forward_charge(&w->t->visits, 1, w->c.limits.visits));
    /* A field's label in its paragraph's list marker is a collected note's. */
    const litryn_text_paragraph *p = &place->part->paragraph;
    const bool marker = p->record && p->record->list_marker &&
                        i - place->mapping - p->first_mapping < p->mapping_count;
    litryn_authored_handle field = litryn_authored_handle_null();
    litryn_authored_origin whole = {0};
    TRY(field_object(v, &w->occurrence, w->c.authored, &m->source, marker, &field, &whole));
    const bool is_field = litryn_authored_handle_is_valid(field);
    if (!is_field && (m->source.owner.domain != LITRYN_FLOW_AUTHORED ||
                      !litryn_authored_handle_is_valid(m->source.text) ||
                      m->source.origin.source_entry != 0)) /* Another file of a book. */
    {
        return LITRYN_OK;
    }
    const size_t authority = litryn_forward_authority_of(&w->c, &w->occurrence, m->placed);
    if (authority == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const size_t occurrence = m->source.owner.occurrence;
    if (occurrence >= v->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t start = m->source.logical_start;
    const size_t end = start + m->source.logical_length;
    litryn_forward_target x = {.authority = authority,
                               .forwarded = authority < v->forward_count,
                               .logical_start = start,
                               .logical_length = end - start};
    if (!is_field && m->source.role != LITRYN_TEXT_ITEM_OBJECT)
    {
        TRY(text_target(w, m, x, held));
        litryn_forward_target *made = w->targets.data;
        if (*held != LITRYN_FORWARD_ROW_NONE)
        {
            made += *held;
            if (made->authority != authority ||
                !litryn_authored_handle_equal(made->owner, m->source.text))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            made->logical_length = end > made->logical_start + made->logical_length
                                       ? end - made->logical_start
                                       : made->logical_length;
        }
        return LITRYN_OK;
    }
    /* An inline object (LANGUAGE §5): a target of its own, owned by its construct; its two ends
     * are its stops, and its planner proves what an edit there may do. A label of several mappings
     * (several scalars, or two sharing one displayed unit, as spaces a copied title collapses) is
     * one. */
    x.kind = LITRYN_FORWARD_TARGET_OBJECT;
    x.owner = is_field ? field : m->source.text;
    x.marker_origin = is_field ? whole : m->source.origin;
    litryn_forward_target *last = w->targets.data;
    last = is_field && w->targets.length ? last + w->targets.length - 1 : NULL;
    if (last && last->kind == LITRYN_FORWARD_TARGET_OBJECT &&
        litryn_authored_handle_equal(last->owner, field) && w->label == occurrence &&
        start >= last->logical_start && start <= last->logical_start + last->logical_length)
    {
        const size_t last_end = last->logical_start + last->logical_length;
        last->logical_length = (end > last_end ? end : last_end) - last->logical_start;
        *held = (litryn_u32)w->targets.length - 1;
        return LITRYN_OK;
    }
    w->label = is_field ? occurrence : SIZE_MAX;
    return target_added(w, &x, held);
}

/* A figure's object paragraph shares the record but is never a caret target. */
static bool caret_paragraph(const litryn_text_paragraph_record *p)
{
    return !p->object && (p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->transient);
}

/* The context of the note's body the chunk at `place` stands in, LITRYN_TYPOGRAPHY_NONE for none:
 * its paragraph's, or past the last paragraph that one's. */
static size_t note_body(row_maker *w, const litryn_text_place *place)
{
    if (!place->part->paragraph.record && place->index)
    {
        place = litryn_text_place_at(&w->before, w->c.v->records.chunks, place->index - 1);
    }
    return place->part->paragraph.record
               ? litryn_typography_note_round(w->c.v->contexts, &w->contexts,
                                              litryn_text_place_paragraph(place).context, false)
               : LITRYN_TYPOGRAPHY_NONE;
}

/* Whether the words of the note whose body's context is `note` begin in the chunk at `place`: the
 * body was entered after the last cut before the chunk (litryn_text_build_cut), and the chunk
 * before it, made with it if there is one since that cut, is in another. */
static bool note_begins(row_maker *w, const litryn_text_place *place, size_t note)
{
    return note != LITRYN_TYPOGRAPHY_NONE && note >= place->base.context &&
           (!place->index || note_body(w, litryn_text_place_at(&w->before, w->c.v->records.chunks,
                                                               place->index - 1)) != note);
}

/* Which of the row's targets stand in a note, the one whose body's context is `note`, that was
 * written among the words of their authority: of the text's own each, of an input's those of a
 * note inside it, not of one it stands in itself. */
static void targets_noted(row_maker *w, size_t note)
{
    const litryn_evaluated_snapshot *v = w->c.v;
    litryn_forward_target *x = w->targets.data;
    for (size_t k = 0; note != LITRYN_TYPOGRAPHY_NONE && k < w->targets.length; ++k)
    {
        x[k].noted =
            !x[k].forwarded ||
            litryn_typography_owner_of(v->contexts, &w->contexts, note).occurrence >
                litryn_content_forward_at(v->records.chunks, &w->occurrence, x[k].authority)
                    .occurrence;
    }
}

/* The row of chunk `i`, a hold of it the caller's, and what it counts. */
static litryn_result row_make(row_maker *w, size_t i, const litryn_forward_row **out,
                              size_t count[LITRYN_DRIVER_SPACES])
{
    const litryn_text_sequence *chunks = w->c.v->records.chunks;
    const litryn_text_place *place = litryn_text_place_at(&w->at.chunk, chunks, i);
    w->targets.length = w->mapped.length = w->texts.length = 0;
    w->label = SIZE_MAX;
    for (size_t m = 0; m < place->chunk->mapping_count; ++m)
    {
        litryn_u32 held;
        TRY(mapping_target(w, place, place->mapping + m, &held));
        TRY(litryn_vector_append(&w->mapped, &held, 1));
    }
    /* Empty or suppressed-only Text leaves cannot become visual targets. */
    const litryn_forward_target *made = w->targets.data;
    litryn_u32 *held = w->mapped.data;
    for (size_t m = 0; m < w->mapped.length; ++m)
    {
        held[m] = held[m] != LITRYN_FORWARD_ROW_NONE && !made[held[m]].logical_length
                      ? LITRYN_FORWARD_ROW_NONE
                      : held[m];
    }
    const size_t mapped = w->targets.length;
    const litryn_text_paragraph p = litryn_text_place_paragraph(place);
    if (p.record && caret_paragraph(p.record))
    {
        TRY(litryn_forward_capture_paragraph(&w->c, w->t, &p, &w->occurrence, &w->targets));
    }
    const size_t note = note_body(w, place);
    targets_noted(w, note);
    size_t before[LITRYN_TEXT_CALLED] = {0};
    const litryn_text_nodes *nodes = w->at.chunk.run[i - w->at.chunk.first].nodes;
    if (w->c.v->forward_count)
    {
        litryn_text_sequence_called_before(chunks, place->base.called, before);
    }
    count[LITRYN_FORWARD_ROW_TARGETS] = w->targets.length;
    count[LITRYN_FORWARD_ROW_NOTES] = note_begins(w, place, note);
    count[LITRYN_FORWARD_ROW_INPUTS] = nodes ? nodes->called[LITRYN_TEXT_FORWARDS] : 0;
    count[LITRYN_FORWARD_ROW_OWN] = w->targets.length - mapped;
    return litryn_forward_row_make(w->store, place, before[LITRYN_TEXT_FORWARDS],
                                   note != LITRYN_TYPOGRAPHY_NONE, w->targets.data,
                                   w->targets.length, w->mapped.data, out);
}

static litryn_result rows_make(void *user, litryn_row_writer *writer, size_t first, size_t length,
                               const void *prefix)
{
    (void)prefix;
    for (size_t i = first; i < first + length; ++i)
    {
        const litryn_forward_row *row = NULL;
        size_t count[LITRYN_DRIVER_SPACES] = {1};
        TRY(row_make(user, i, &row, count));
        const litryn_result s = litryn_row_emit(writer, row, count, row->held, NULL);
        litryn_forward_row_drop(row);
        TRY(s);
    }
    return LITRYN_OK;
}

/* Whether the text's own words, whose authority follows those of its forwarded inputs, `forwards`
 * and `was_forwards` of them (authorities_collect), are edited as they were in the last capture:
 * directly in neither, or by one kind of authority. */
static bool own_words_alike(const litryn_forward_targets *t, size_t forwards,
                            const litryn_forward_targets *was, size_t was_forwards)
{
    const bool own = t->authorities.length > forwards;
    return own == (was->authorities.length > was_forwards) &&
           (!own ||
            ((const litryn_visual_authority *)t->authorities.data)[forwards].kind ==
                ((const litryn_visual_authority *)was->authorities.data)[was_forwards].kind);
}

/* The last capture's rows that an edit's may be taken from, NULL for none: of a capture that
 * edits the same words, made to last as this one's are, and of the view this one's took its
 * chunks from. The rows made again are `changes` (litryn_edit_range). */
static litryn_result rows_last(const row_maker *w, const litryn_visual_admission *admission,
                               litryn_vector *changes, const litryn_rows **out)
{
    *out = NULL;
    const litryn_visual_local *local = admission->local;
    const litryn_evaluated_snapshot *v = w->c.v;
    const litryn_forward_targets *was = local ? local->previous : NULL;
    if (!was || !was->rows.sequence || !local->view || !local->taken ||
        was->text != local->view->records.chunks || !admission->records.allocate ||
        was->records.allocate != admission->records.allocate ||
        was->records.user != admission->records.user ||
        !own_words_alike(w->t, v->forward_count, was, local->view->forward_count) ||
        !litryn_evaluated_ranges_fit(local->taken, local->view->records.chunk_count,
                                     v->records.chunk_count))
    {
        return LITRYN_OK;
    }
    bool ranged = !local->taken->run_count && !local->taken->made_count;
    litryn_vector runs;
    TRY(litryn_vector_init(&runs, w->c.a, sizeof(litryn_evaluated_run),
                           _Alignof(litryn_evaluated_run)));
    litryn_result s = ranged ? LITRYN_OK
                             : litryn_evaluated_paragraph_runs(local->taken, v->records.chunk_count,
                                                               &runs, &ranged);
    const litryn_evaluated_run *run = runs.data;
    for (size_t k = 0; s == LITRYN_OK && ranged && k < runs.length; ++k)
    {
        const litryn_edit_range r = {run[k].was_first, run[k].was_first + run[k].was_count,
                                     run[k].count};
        s = litryn_vector_append(changes, &r, 1);
    }
    litryn_vector_destroy(&runs);
    *out = s == LITRYN_OK && ranged ? &was->rows : NULL;
    return s;
}

/* The targets of the rows taken from the last capture, a run where nothing was made again between
 * them, `remade` what was. */
static litryn_result runs_taken(const litryn_forward_targets *t, const litryn_forward_targets *was,
                                const litryn_vector *remade, litryn_vector *runs)
{
    const litryn_edit_range *r = remade->data;
    size_t at = 0;
    size_t from = 0;
    for (size_t k = 0; k <= remade->length; ++k)
    {
        const size_t end =
            k < remade->length ? r[k].start : litryn_driver_sequence_count(was->rows.sequence);
        const size_t first = litryn_forward_chunk_first(t, at);
        at += end - from;
        const litryn_forward_run run = {.first = first,
                                        .previous = litryn_forward_chunk_first(was, from),
                                        .count = litryn_forward_chunk_first(t, at) - first};
        if (run.count)
        {
            TRY(litryn_vector_append(runs, &run, 1));
        }
        at += k < remade->length ? r[k].length : 0;
        from = k < remade->length ? r[k].end : end;
    }
    return LITRYN_OK;
}

/* The capture's rows: made, but for those of the chunks its view took from the last one's. */
static litryn_result rows_collect(row_maker *w, const litryn_visual_admission *admission)
{
    litryn_forward_targets *t = w->t;
    const litryn_visual_local *local = admission->local;
    litryn_row_stage stage =
        litryn_forward_row_stage(w->c.a, w->store, w->c.v->records.chunk_count, admission->verify);
    stage.make = rows_make;
    stage.stage.user = w;
    litryn_vector changes;
    litryn_vector remade;
    TRY(litryn_vector_init(&changes, w->c.a, sizeof(litryn_edit_range),
                           _Alignof(litryn_edit_range)));
    TRY(litryn_vector_init(&remade, w->c.a, sizeof(litryn_edit_range),
                           _Alignof(litryn_edit_range)));
    const litryn_rows *last;
    litryn_result s = rows_last(w, admission, &changes, &last);
    s = s == LITRYN_OK ? litryn_rows_build(&stage, last, changes.data, changes.length, &remade,
                                           &t->work, &t->rows)
                       : s;
    if (s == LITRYN_OK)
    {
        size_t totals[LITRYN_DRIVER_SPACES];
        const size_t bytes = litryn_driver_sequence_bases(t->rows.sequence, stage.count, totals);
        t->row_targets = totals[LITRYN_FORWARD_ROW_TARGETS];
        t->notes = totals[LITRYN_FORWARD_ROW_NOTES];
        t->blank_targets = totals[LITRYN_FORWARD_ROW_OWN];
        t->taken = last ? stage.count : 0;
        const litryn_edit_range *r = remade.data;
        for (size_t k = 0; last && k < remade.length; ++k)
        {
            t->taken -= r[k].length;
        }
        s = bytes > w->c.limits.storage_bytes || t->blank_targets > w->c.limits.blank_targets
                ? LITRYN_ERROR_LIMIT
                : LITRYN_OK;
    }
    if (s == LITRYN_OK && last && local->runs)
    {
        s = litryn_vector_init(local->runs, w->c.a, sizeof(litryn_forward_run),
                               _Alignof(litryn_forward_run));
        s = s == LITRYN_OK ? runs_taken(t, local->previous, &remade, local->runs) : s;
    }
    litryn_vector_destroy(&remade);
    litryn_vector_destroy(&changes);
    return s;
}

/* The gap of each forwarded input that is shown once and holds nothing, where its words would be
 * seen (logical_positions). */
static litryn_result gaps_collect(row_maker *w, const placement *positions)
{
    const litryn_forward_answering *c = &w->c;
    const litryn_evaluated_snapshot *v = c->v;
    litryn_forward_targets *t = w->t;
    for (size_t i = 0; i < v->forward_count; ++i)
    {
        const litryn_content_forwarded f =
            litryn_content_forward_at(v->records.chunks, &w->occurrence, i);
        if (f.occurrence >= v->occurrence_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_forward_charge(&t->visits, 1, c->limits.visits));
        if (f.repeated || positions[f.occurrence].position == SIZE_MAX)
        {
            continue;
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(c->authored, f.content, &info));
        if (info.kind != LITRYN_AUTHORED_CONTENT || info.child_count || info.flags ||
            info.issue_count)
        {
            continue;
        }
        litryn_forward_target target = {.authority = i,
                                        .owner = f.content,
                                        .logical_start = positions[f.occurrence].position,
                                        .kind = LITRYN_FORWARD_TARGET_GAP,
                                        .forwarded = true};
        bool found;
        TRY(litryn_forward_empty_place(c, t, f.content, &target, &found));
        if (!found)
        {
            continue;
        }
        if (t->gaps.length == c->limits.gap_targets)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_vector_append(&t->gaps, &target, 1));
    }
    return LITRYN_OK;
}

/* The story admitted: its body's Content, and what its words are given by. */
static litryn_result story_admitted(const litryn_visual_admission *admission,
                                    const litryn_evaluated_snapshot *v, const litryn_source *source,
                                    const litryn_authored_result *authored,
                                    litryn_visual_authority *out)
{
    litryn_publishing_view model;
    const litryn_result s = litryn_publishing_get(admission->publishing, &model);
    const litryn_publishing_story_view story =
        litryn_publishing_story_at(admission->publishing, admission->story);
    /* Repeated text is admitted only as the header or footer its page shows written there. */
    if (s != LITRYN_OK || !story.definition ||
        (story.copy.text && !litryn_publishing_margin_text_written(&model, admission->story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->kind = story.copy.text ? LITRYN_VISUAL_MARGIN_TEXT : LITRYN_VISUAL_DIRECT_STORY;
    out->footer =
        story.copy.text && story.copy.text->resolved.margin_text == LITRYN_PUBLISHING_FOOTER_TEXT;
    TRY(litryn_publishing_bind(admission->publishing, source, v->identity.source_id, authored,
                               admission->story, &out->scope.content));
    litryn_authored_origin whole = {0};
    TRY(litryn_edit_node_whole(authored, out->scope.content, &whole));
    if (whole.source_entry != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: shown read-only. */
    }
    return v->story_source == source && v->story_authored == authored &&
                   litryn_authored_handle_equal(v->story_content, out->scope.content)
               ? LITRYN_OK
               : LITRYN_ERROR_REVISION_MISMATCH;
}

/* The capture's authorities, each forwarded input and then the text's own words, `own`, where they
 * are edited directly (NULL: not). */
static litryn_result authorities_collect(litryn_forward_targets *t, size_t forwards,
                                         const litryn_visual_authority *own)
{
    TRY(litryn_vector_reserve_exact(&t->authorities, forwards + (own ? 1u : 0u)));
    for (size_t i = 0; i < forwards; ++i)
    {
        const litryn_visual_authority input = {.kind = LITRYN_VISUAL_FORWARD_INPUT,
                                               .scope.forward = i};
        TRY(litryn_vector_append(&t->authorities, &input, 1));
    }
    return own ? litryn_vector_append(&t->authorities, own, 1) : LITRYN_OK;
}

static litryn_result capture(row_maker *w, const litryn_visual_admission *admission)
{
    const litryn_forward_answering *c = &w->c;
    const litryn_evaluated_snapshot *v = c->v;
    litryn_forward_targets *t = w->t;
    TRY(maker_init(w));
    TRY(rows_collect(w, admission));
    if (v->forward_count)
    {
        placement *positions = NULL;
        t->placement_bytes = v->occurrence_count * sizeof(placement);
        TRY(litryn_allocate(c->a, t->placement_bytes, _Alignof(placement), (void **)&positions));
        litryn_result s =
            logical_positions(v, positions, &t->placement_visits, c->limits.visits - t->visits);
        s = s == LITRYN_OK
                ? litryn_forward_charge(&t->visits, t->placement_visits, c->limits.visits)
                : s;
        s = s == LITRYN_OK ? gaps_collect(w, positions) : s;
        litryn_deallocate(c->a, positions, t->placement_bytes, _Alignof(placement));
        TRY(s);
    }
    return litryn_forward_target_count(t) > c->limits.targets ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

litryn_result
litryn_visual_targets_create(litryn_allocator a, const litryn_evaluated_view *view,
                             const litryn_source *source, const litryn_syntax_tree *syntax,
                             const litryn_authored_result *authored, litryn_forward_limits limits,
                             litryn_visual_admission admission, litryn_forward_targets *out)
{
    if (!out || !syntax || !limits.targets || !limits.mappings || !limits.visits ||
        !limits.blank_targets || !limits.gap_targets || !limits.storage_bytes ||
        !limits.planner_records || !limits.planner_bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    TRY(litryn_evaluated_get(view, &v));
    TRY(litryn_forward_association(&v, source, authored));
    if (admission.kind < LITRYN_VISUAL_ADMIT_FORWARDED ||
        admission.kind > LITRYN_VISUAL_ADMIT_READ_ONLY ||
        (admission.kind != LITRYN_VISUAL_ADMIT_STORY && (admission.publishing || admission.story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool direct = admission.kind == LITRYN_VISUAL_ADMIT_STORY;
    litryn_visual_authority own = {0};
    if (direct)
    {
        TRY(story_admitted(&admission, &v, source, authored, &own));
    }
    /* What every capture of the text keeps beside its rows. */
    const bool read_only = admission.kind == LITRYN_VISUAL_ADMIT_READ_ONLY;
    const size_t authorities = read_only ? 0 : v.forward_count + (direct ? 1u : 0u);
    const size_t positions = !read_only && v.forward_count ? v.occurrence_count : 0;
    if (v.mapping_count > limits.mappings || v.forward_count == SIZE_MAX ||
        authorities > limits.targets ||
        authorities > limits.storage_bytes / sizeof(litryn_visual_authority) ||
        positions > (limits.storage_bytes - authorities * sizeof(litryn_visual_authority)) /
                        sizeof(placement))
    {
        return LITRYN_ERROR_LIMIT;
    }
    limits.storage_bytes -=
        authorities * sizeof(litryn_visual_authority) + positions * sizeof(placement);
    /* Scoped acquisition owns at most one fragment array and one source copy, each separately
     * bounded by planner_bytes; they overlap the retained index. An allowance beyond what remains
     * is only what remains (DEVELOPMENT "No artificial limits"). */
    limits.planner_bytes = limits.planner_bytes < limits.storage_bytes / 2
                               ? limits.planner_bytes
                               : limits.storage_bytes / 2;
    if (!limits.planner_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_forward_targets t = {.identity = v.identity,
                                .view = view,
                                .mapping_count = v.mapping_count,
                                .records = admission.records,
                                .story_source = v.story_source,
                                .story_authored = v.story_authored,
                                .story_content = v.story_content};
    TRY(litryn_vector_init(&t.gaps, a, sizeof(litryn_forward_target),
                           _Alignof(litryn_forward_target)));
    TRY(litryn_vector_init(&t.authorities, a, sizeof(litryn_visual_authority),
                           _Alignof(litryn_visual_authority)));
    litryn_result s = LITRYN_OK;
    if (!read_only)
    {
        row_maker w = {.c = {.a = a,
                             .v = &v,
                             .source = source,
                             .syntax = syntax,
                             .authored = authored,
                             .limits = limits,
                             .direct = direct,
                             .content_of = SIZE_MAX},
                       .t = &t,
                       .store = admission.records.allocate ? admission.records : a};
        litryn_text_sequence_hold(v.records.chunks);
        t.text = v.records.chunks;
        s = authorities_collect(&t, v.forward_count, direct ? &own : NULL);
        s = s == LITRYN_OK ? capture(&w, &admission) : s;
        maker_destroy(&w);
    }
    if (s != LITRYN_OK)
    {
        litryn_forward_targets_destroy(&t);
        return s;
    }
    *out = t;
    return LITRYN_OK;
}
