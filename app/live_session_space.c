#include "deleted_space.h"
#include "edit_general.h"
#include "live_session_internal.h"
#include "live_session_text_formats.h"
#include "text_object_place.h"
#include "utf8.h"

/* The spaces beside what is deleted (EDITING "The space beside a deletion"). A selection takes
 * along the one that no longer parts anything: it is widened over it before any planner sees it, as
 * if that had been selected too. A key takes none: one that would no longer show is written
 * `\space` in the edits it planned. */

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* One side of a deletion, and what stands beside it there. */
typedef struct deleted_side
{
    /* What its paragraph shows there, in the evaluated text, that is not read yet. */
    size_t from, until;
    const litryn_source_edit *edits; /* What they delete is passed over: a planned deletion's, */
    size_t edit_count;               /* or none. */
    size_t item;                     /* The item read last, SIZE_MAX for none, */
    litryn_text_cursor items;        /* the cursor that read it, */
    size_t mapping, mappings;        /* its mappings, */
    litryn_deleted_beside beside;    /* and what it is there: */
    bool plain;                      /* an ordinary space, which may no longer show. */
    bool hidden; /* A space of the source that does not show stands before what is read first. */
    bool after;  /* The side past its end, else before its start. */
} deleted_side;

/* The end of a deleted selection on a side, and the space beside it where a selection reaching past
 * that takes it and nothing more (`source.alone`): the stop past it and that stop's place. */
typedef struct selected_end
{
    size_t at;
    litryn_native_edit_stop stop;
    litryn_general_edit_space source;
    litryn_native_edit_stop past;
    size_t past_at;
} selected_end;

/* What stands beside ----------------------------------------------------------------------- */

/* The first character of the mapping `m` in what `side` has not read, or its last one before the
 * deletion: read, and what it is. */
static litryn_deleted_beside character_read(const native_selection *p, const litryn_text_mapping *m,
                                            deleted_side *side)
{
    const litryn_text_itemization_view *const text = &p->view.records;
    const size_t last = m->logical_start + m->logical_length;
    const size_t start = m->logical_start > side->from ? m->logical_start : side->from;
    const size_t end = last < side->until ? last : side->until;
    litryn_text_cursor cursor = {0};
    size_t at = side->after ? start : end - 1;
    while (!side->after && at > start && (litryn_text_byte_at(text, &cursor, at) & 0xc0u) == 0x80u)
    {
        --at;
    }
    side->until = side->after ? side->until : at;
    litryn_utf8_decoder decoder = {.valid = true};
    do
    {
        (void)litryn_utf8_decode_byte(&decoder, litryn_text_byte_at(text, &cursor, at++));
    } while (decoder.have && at < end);
    side->from = side->after ? at : side->from;
    return litryn_deleted_beside_of(litryn_utf8_decoded_scalar(&decoder));
}

/* The command that made the generated text of mapping `m`, the target a note's mark or a field has
 * or SIZE_MAX, and its source. */
static litryn_result maker_read(const litryn_live_session *s, const native_selection *p,
                                size_t mapping, const litryn_text_mapping *m, size_t *target,
                                litryn_authored_handle *maker, litryn_authored_origin *whole)
{
    size_t hint = 0;
    litryn_content_cursor cursor = {0};
    *whole = (litryn_authored_origin){0};
    *target = litryn_forward_mapping_target(&p->owner->edits, &hint, mapping);
    *maker = *target != SIZE_MAX
                 ? litryn_forward_target_at(&p->owner->edits, NULL, *target).owner
                 : litryn_evaluated_occurrence_at(&p->view, &cursor, m->owner.occurrence).authored;
    return litryn_authored_handle_is_valid(*maker)
               ? litryn_edit_node_whole(document_authored(s), *maker, whole)
               : LITRYN_OK;
}

/* What the text a command made is on a side of the source place `at`: a note's mark closes; a label
 * of the command that starts or stands at `at` (a caption's or a heading's number, the indent of an
 * equation) is the edge of its text; any other stands as a word. */
static litryn_result generated_read(const litryn_live_session *s, const native_selection *p,
                                    size_t mapping, const litryn_text_mapping *m, bool after,
                                    size_t at, litryn_deleted_beside *out)
{
    size_t target;
    litryn_authored_handle maker;
    litryn_authored_origin whole;
    litryn_authored_construct_info call;
    TRY(maker_read(s, p, mapping, m, &target, &maker, &whole));
    *out = LITRYN_DELETED_BESIDE_WORD;
    if (target != SIZE_MAX)
    {
        if (litryn_forward_target_at(&p->owner->edits, NULL, target).kind ==
            LITRYN_FORWARD_TARGET_OBJECT)
        {
            TRY(litryn_authored_result_construct(document_authored(s), maker, &call));
            *out = litryn_authored_core_note(call.core_form) ? LITRYN_DELETED_BESIDE_CLOSING : *out;
        }
    }
    else if (whole.length && !whole.source_entry && whole.start < at + !after &&
             at < whole.start + whole.length + after)
    {
        *out = LITRYN_DELETED_BESIDE_EDGE;
    }
    return LITRYN_OK;
}

/* Whether the edits planned delete all of `part`. */
static bool deleted(const deleted_side *side, litryn_authored_origin part)
{
    bool all = false;
    for (size_t i = 0; !all && i < side->edit_count && side->edits[i].start <= part.start; ++i)
    {
        all = part.length && !part.source_entry &&
              part.start + part.length <= side->edits[i].start + side->edits[i].delete_length;
    }
    return all;
}

/* Whether mapping `m` takes no room in its line, an object standing free, or goes with the planned
 * deletion: a space that goes past a range the key deletes is one it takes no more than another. */
static litryn_result passed_over(const litryn_live_session *s, const native_selection *p,
                                 const deleted_side *side, size_t mapping,
                                 const litryn_text_mapping *m, bool *out)
{
    litryn_text_object_stand stand;
    const litryn_text_object *const object =
        m->role == LITRYN_TEXT_ITEM_OBJECT
            ? litryn_text_object_at(&p->view.records, m->logical_start)
            : NULL;
    *out = object && litryn_text_object_in_line(object, &stand);
    if (*out || !side->edit_count ||
        (p->logical_length && m->role == LITRYN_TEXT_ITEM_ORDINARY_SPACE))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin whole = m->origin;
    if (m->owner.domain == LITRYN_FLOW_GENERATED)
    {
        size_t target;
        litryn_authored_handle maker;
        TRY(maker_read(s, p, mapping, m, &target, &maker, &whole));
    }
    *out = deleted(side, whole);
    return LITRYN_OK;
}

/* Whether the edits planned write something in the place of the space of `side`, or past it. */
static bool space_written(const native_selection *p, const deleted_side *side)
{
    litryn_text_cursor mappings = {0};
    const litryn_authored_origin first =
        litryn_text_mapping_at(&p->view.records, &mappings, side->mapping).origin;
    const litryn_authored_origin last =
        litryn_text_mapping_at(&p->view.records, &mappings, side->mapping + side->mappings - 1)
            .origin;
    const size_t end = last.start + last.length;
    bool written = false;
    for (size_t i = 0; !written && i < side->edit_count; ++i)
    {
        const litryn_source_edit *const e = &side->edits[i];
        const size_t past = e->start + e->delete_length;
        written = e->insert_length && (side->after ? e->start <= end && past > first.start
                                                   : e->start < end && past >= first.start);
    }
    return written;
}

/* What stands next on `side`, past what is read of it, for a deletion that ends at the source place
 * `at` there. */
static litryn_result beside_next(const litryn_live_session *s, const native_selection *p, size_t at,
                                 deleted_side *side, litryn_deleted_beside *out)
{
    litryn_live_text_walk walk =
        litryn_live_text_walk_start(&p->view, side->from, side->until, !side->after);
    litryn_text_mapping m;
    bool over = true;
    while (over)
    {
        if (!litryn_live_text_walk_any(&walk, &m))
        {
            *out = LITRYN_DELETED_BESIDE_EDGE;
            return LITRYN_OK;
        }
        TRY(passed_over(s, p, side, walk.mapping, &m, &over));
    }
    side->item = side->after ? walk.item - 1 : walk.item;
    const litryn_text_item item = litryn_evaluated_item_at(&p->view, &walk.items, side->item);
    side->items = walk.items;
    side->mapping = item.first_mapping;
    side->mappings = item.mapping_count;
    *out = LITRYN_DELETED_BESIDE_WORD;
    if (litryn_evaluated_context(&p->view, m.context)->literal != LITRYN_TYPOGRAPHY_LITERAL_NONE)
    {
        return LITRYN_OK; /* Code shows just the characters it holds. */
    }
    if (m.owner.domain == LITRYN_FLOW_GENERATED)
    {
        return generated_read(s, p, walk.mapping, &m, side->after, at, out);
    }
    if (m.role == LITRYN_TEXT_ITEM_HARD_BREAK)
    {
        *out = LITRYN_DELETED_BESIDE_EDGE;
        return LITRYN_OK;
    }
    if (m.role != LITRYN_TEXT_ITEM_TEXT && m.role != LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
        m.role != LITRYN_TEXT_ITEM_EXPLICIT_SPACE)
    {
        return LITRYN_OK;
    }
    if (m.owner.domain == LITRYN_FLOW_SOURCE_TRIVIA)
    {
        *out = LITRYN_DELETED_BESIDE_SPACE; /* The line ending beside a command on its own line. */
        return LITRYN_OK;
    }
    litryn_authored_text_fragment f;
    TRY(litryn_authored_result_text_fragment(document_authored(s), m.text, m.fragment_index, &f));
    if (m.role != LITRYN_TEXT_ITEM_TEXT)
    {
        /* Not one the plan writes otherwise, nor one in a literal group, which holds no command. */
        side->plain = m.role == LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
                      f.kind != LITRYN_AUTHORED_TEXT_VERBATIM && !space_written(p, side);
        *out = LITRYN_DELETED_BESIDE_SPACE;
    }
    else
    {
        *out = f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE
                   ? LITRYN_DELETED_BESIDE_EDGE /* A `\tab`, or a `\space` of a fixed width. */
                   : character_read(p, &m, side);
    }
    return LITRYN_OK;
}

/* The side of a deletion that takes the evaluated text up to (from) `logical` in the text of
 * `target`, whose paragraph is read no further than to its edge. */
static deleted_side side_of(const native_selection *p, size_t target, size_t logical, bool after)
{
    deleted_side side = {.after = after, .from = logical, .until = logical, .item = SIZE_MAX};
    const size_t paragraph = litryn_live_selection_paragraph(p, target);
    if (paragraph < p->view.paragraph_count)
    {
        const litryn_text_paragraph q = litryn_text_paragraph_get(&p->view.records, paragraph);
        side.from = after ? logical : q.logical_start;
        side.until = after ? q.logical_start + q.logical_length : logical;
    }
    return side;
}

/* Whether the texts at the ends come together where the selection was: not from one cell to
 * another, nor out of a note or into one, whose ends each keep their own text. */
static litryn_result ends_join(const litryn_live_session *s, const native_selection *p, bool *out)
{
    const litryn_forward_targets *const targets = &p->owner->edits;
    *out = true;
    if (p->first_target == p->last_target)
    {
        return LITRYN_OK;
    }
    const litryn_forward_target a = litryn_forward_target_at(targets, NULL, p->first_target);
    const litryn_forward_target b = litryn_forward_target_at(targets, NULL, p->last_target);
    litryn_authored_handle root;
    bool crosses = false;
    TRY(litryn_authored_result_root_content(document_authored(s), &root));
    TRY(litryn_authored_cell_boundary(document_authored(s), root, p->source.start,
                                      p->source.start + p->source.length, &crosses));
    *out = !crosses && a.scoped == b.scoped &&
           (!a.scoped || litryn_authored_handle_equal(a.scope, b.scope));
    return LITRYN_OK;
}

/* A selection's ---------------------------------------------------------------------------- */

/* The space beside `e`: the stop past it, and how the source writes what stands between. One that
 * does not show has its stops at the end's own place in the text. */
static litryn_result space_read(litryn_live_session *s, litryn_live_edit_target id,
                                const native_selection *p, const litryn_live_stops *stops,
                                deleted_side *side, selected_end *e)
{
    const size_t start = p->source.start;
    const size_t end = start + p->source.length;
    const bool anchor = id.anchor == e->stop.id;
    e->past = e->stop;
    for (bool past = false; !past;)
    {
        const litryn_native_edit_stop from = e->past;
        bool found = false;
        TRY(litryn_live_stop_beside(stops, &from, side->after ? 1 : -1, &e->past, &found));
        const size_t shown = !found        ? SIZE_MAX
                             : side->after ? e->past.logical - e->stop.logical
                                           : e->stop.logical - e->past.logical;
        if (shown > (side->hidden ? 0u : 1u))
        {
            return LITRYN_OK; /* Not laid out yet, or an object standing free before it. */
        }
        if (!shown && !side->hidden)
        {
            continue;
        }
        native_selection with;
        id.target = anchor ? e->past.target : id.target;
        *(anchor ? &id.anchor : &id.focus) = e->past.id;
        const litryn_result r = litryn_live_selection_get(s, id, &with);
        if (r != LITRYN_OK)
        {
            return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
        }
        const size_t other = with.source.start + with.source.length;
        past = side->after ? with.source.start == start && other > end
                           : other == end && with.source.start < start;
        if (!past && !side->hidden)
        {
            return LITRYN_OK;
        }
        e->past_at = side->after ? other : with.source.start;
    }
    TRY(litryn_general_edit_space_of(s->source, s->state.revision, s->syntax,
                                     side->after ? end : e->past_at,
                                     side->after ? e->past_at : start, &e->source));
    side->beside = side->beside == LITRYN_DELETED_BESIDE_SPACE && e->source.line
                       ? LITRYN_DELETED_BESIDE_LINE
                       : side->beside;
    return LITRYN_OK;
}

/* Whether a space that does not show, beside a break, a tab or a space of a fixed width, stands
 * between the deletion's end at `at` and what is read beside it. */
static bool space_hidden(const native_selection *p, const deleted_side *side, size_t at)
{
    litryn_text_cursor items = side->items;
    litryn_text_cursor mappings = {0};
    size_t i = side->item;
    while (side->after ? i-- > 0 : ++i < p->view.item_count)
    {
        const litryn_text_item item = litryn_evaluated_item_at(&p->view, &items, i);
        if (item.logical_length)
        {
            break;
        }
        for (size_t k = 0; k < item.mapping_count; ++k)
        {
            const litryn_text_mapping m =
                litryn_text_mapping_at(&p->view.records, &mappings, item.first_mapping + k);
            if (m.owner.domain == LITRYN_FLOW_AUTHORED && m.origin.length &&
                !m.origin.source_entry &&
                (side->after ? m.origin.start >= at : m.origin.start + m.origin.length <= at))
            {
                return true;
            }
        }
    }
    return false;
}

/* What stands beside the end `e` of the selection, and a space's stop past it. A space that does
 * not show does once what hides it is deleted, and stays hidden where that is kept. */
static litryn_result end_read(litryn_live_session *s, litryn_live_edit_target id,
                              const native_selection *p, const litryn_live_stops *stops,
                              deleted_side *side, selected_end *e)
{
    *side = side_of(p, e->stop.target - p->index_target,
                    p->logical + (side->after ? p->logical_length : 0), side->after);
    TRY(beside_next(s, p, e->at, side, &side->beside));
    side->hidden = side->beside != LITRYN_DELETED_BESIDE_SPACE && side->item != SIZE_MAX &&
                   space_hidden(p, side, e->at);
    if (side->hidden && side->beside != LITRYN_DELETED_BESIDE_EDGE)
    {
        side->beside = LITRYN_DELETED_BESIDE_SPACE;
    }
    if (side->beside == LITRYN_DELETED_BESIDE_QUOTE)
    {
        litryn_deleted_beside beyond;
        do
        {
            TRY(beside_next(s, p, e->at, side, &beyond));
        } while (beyond == LITRYN_DELETED_BESIDE_QUOTE);
        side->beside = litryn_deleted_quote(beyond, side->after);
    }
    return side->beside == LITRYN_DELETED_BESIDE_SPACE || side->hidden
               ? space_read(s, id, p, stops, side, e)
               : LITRYN_OK;
}

/* Whether the selection shows no more than blanks: spaces, tabs, line and paragraph breaks. */
static bool blank_selection(const litryn_live_session *s, const native_selection *p)
{
    litryn_live_text_walk walk =
        litryn_live_text_walk_start(&p->view, p->logical, p->logical + p->logical_length, false);
    for (litryn_text_mapping m; litryn_live_text_walk_any(&walk, &m);)
    {
        litryn_authored_text_fragment f;
        if (m.role != LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
            m.role != LITRYN_TEXT_ITEM_EXPLICIT_SPACE && m.role != LITRYN_TEXT_ITEM_HARD_BREAK &&
            (m.role != LITRYN_TEXT_ITEM_TEXT || m.owner.domain != LITRYN_FLOW_AUTHORED ||
             litryn_authored_result_text_fragment(document_authored(s), m.text, m.fragment_index,
                                                  &f) != LITRYN_OK ||
             f.kind != LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE))
        {
            return false;
        }
    }
    return true;
}

/* Whether the source range [start, end) is all a body holds: one of a format goes with it, and a
 * space beside it can then be taken; another is left empty, with its own caret. */
static litryn_result body_emptied(const litryn_live_session *s, size_t start, size_t end, bool *out)
{
    unsigned char open = 0;
    unsigned char close = 0;
    *out = false;
    if (start && end < s->state.source_length)
    {
        TRY(litryn_source_copy(s->source, s->state.revision, start - 1, 1, &open));
        TRY(litryn_source_copy(s->source, s->state.revision, end, 1, &close));
        *out = (open == '{' && close == '}') || (open == '[' && close == ']');
    }
    return LITRYN_OK;
}

static bool blank_beside(const deleted_side *side)
{
    return side->beside == LITRYN_DELETED_BESIDE_SPACE ||
           side->beside == LITRYN_DELETED_BESIDE_LINE;
}

litryn_result litryn_live_space_along(litryn_live_session *s, litryn_live_edit_target *id)
{
    native_selection p;
    litryn_live_stops stops;
    litryn_native_edit_stop focus;
    TRY(litryn_live_selection_get(s, *id, &p));
    s->along = (litryn_live_space_taken){
        .start = p.source.start, .end = p.source.start + p.source.length, .own = {0, SIZE_MAX}};
    if (!p.source.length || blank_selection(s, &p))
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_stops_of(&p, &stops));
    TRY(litryn_native_edit_stop_get(stops.index, stops.view.identity, id->anchor, &stops.caret));
    TRY(litryn_native_edit_stop_get(stops.index, stops.view.identity, id->focus, &focus));
    const bool forward = litryn_native_edit_stop_order(&stops.caret, &focus) < 0;
    deleted_side sides[2] = {{.after = false}, {.after = true}};
    selected_end ends[2] = {
        {.at = p.source.start, .stop = forward ? stops.caret : focus},
        {.at = p.source.start + p.source.length, .stop = forward ? focus : stops.caret}};
    bool joins = false;
    TRY(end_read(s, *id, &p, &stops, &sides[0], &ends[0]));
    TRY(end_read(s, *id, &p, &stops, &sides[1], &ends[1]));
    TRY(ends_join(s, &p, &joins));
    bool taken[2] = {ends[0].source.alone, ends[1].source.alone};
    const bool blank[2] = {blank_beside(&sides[0]), blank_beside(&sides[1])};
    if (joins)
    {
        litryn_deleted_space space = litryn_deleted_space_of(sides[0].beside, sides[1].beside);
        /* Of two spaces the one that would end an inline command's text goes; and one alone, where
         * the other cannot. */
        s->along.held = space != LITRYN_DELETED_SPACE_NONE;
        if (sides[0].hidden && sides[1].hidden && !blank[0] && !blank[1])
        {
            space = LITRYN_DELETED_SPACE_AFTER; /* Of two that stay hidden one is enough. */
        }
        if (blank[0] && blank[1])
        {
            space = !taken[1] || ends[0].source.end < ends[1].past_at ? LITRYN_DELETED_SPACE_BEFORE
                                                                      : space;
            space = taken[0] ? space : LITRYN_DELETED_SPACE_AFTER;
        }
        taken[0] = taken[0] && space == LITRYN_DELETED_SPACE_BEFORE;
        taken[1] = taken[1] && space == LITRYN_DELETED_SPACE_AFTER;
        s->along.held = s->along.held && !taken[0] && !taken[1];
        if (s->along.held)
        {
            bool emptied = false;
            TRY(body_emptied(s, s->along.start, s->along.end, &emptied));
            s->along.held = !emptied;
        }
    }
    else
    {
        s->along.held = (blank[0] && !taken[0]) || (blank[1] && !taken[1]);
        taken[0] = taken[0] && blank[0];
        taken[1] = taken[1] && blank[1];
    }
    for (size_t i = 0; i < 2; ++i)
    {
        s->along.own[i] = !taken[i] ? s->along.own[i] : i ? ends[1].source.from : ends[0].source.to;
        if (taken[i] && (i == 0) == forward)
        {
            id->target = ends[i].past.target;
            id->anchor = ends[i].past.id;
        }
        else if (taken[i])
        {
            id->focus = ends[i].past.id;
        }
    }
    return LITRYN_OK;
}

/* A key's ---------------------------------------------------------------------------------- */

/* The edits of a key's deletion as they become, and where they write a space. */
typedef struct kept_space
{
    litryn_vector edits; /* litryn_source_edit */
    size_t at, length;   /* The last space written, in the source they make; no length: none. */
    bool beyond;         /* It stands past a comment's line. */
} kept_space;

/* The first two bytes after those of the edit `i` once `edits` are made. */
static litryn_result bytes_next(const litryn_live_session *s, const litryn_vector *edits, size_t i,
                                int next[2])
{
    const litryn_source_edit *const all = edits->data;
    size_t at = all[i].start + all[i].delete_length;
    size_t n = 0;
    next[0] = next[1] = -1;
    ++i;
    while (n < 2)
    {
        if (i < edits->length && all[i].start == at)
        {
            const unsigned char *const insert = all[i].insert;
            for (size_t k = 0; n < 2 && k < all[i].insert_length; ++k)
            {
                next[n++] = insert[k];
            }
            at += all[i++].delete_length;
            continue;
        }
        unsigned char byte = 0;
        if (at == s->state.source_length)
        {
            break;
        }
        TRY(litryn_source_copy(s->source, s->state.revision, at++, 1, &byte));
        next[n++] = byte;
    }
    return LITRYN_OK;
}

/* Deletes the source `part`, or no bytes at a place, among `edits`: with the one it meets, else on
 * its own. *by is which one does, SIZE_MAX where that one writes something. */
static litryn_result part_delete(litryn_vector *edits, litryn_authored_origin part, size_t *by)
{
    litryn_source_edit *all = edits->data;
    const size_t end = part.start + part.length;
    size_t i = 0;
    while (i < edits->length && all[i].start + all[i].delete_length <= part.start)
    {
        ++i;
    }
    if (i == edits->length || end <= all[i].start)
    {
        const litryn_source_edit own = {.start = part.start, .delete_length = part.length};
        TRY(litryn_vector_append(edits, &own, 1));
        all = edits->data;
        memmove(all + i + 1, all + i, (edits->length - 1 - i) * sizeof(*all));
        all[i] = own;
        *by = i;
        return LITRYN_OK;
    }
    const size_t last = all[i].start + all[i].delete_length;
    const size_t to = end > last ? end : last;
    *by = SIZE_MAX;
    if (!all[i].insert_length && (i + 1 == edits->length || to <= all[i + 1].start))
    {
        all[i].start = part.start < all[i].start ? part.start : all[i].start;
        all[i].delete_length = to - all[i].start;
        *by = i;
    }
    return LITRYN_OK;
}

/* The ordinary space on `side` as `\\space` in k->edits: the source of it that stands beside the
 * deletion is that then, and what of it stands in other commands goes. Nothing where that cannot
 * be; but, `anyhow`, past the comment lines in it one more is written, whose line endings show
 * nothing or as one space with the other side's, and text that would be the command's body starts
 * escaped after it. */
static litryn_result space_kept(litryn_live_session *s, const native_selection *p,
                                const deleted_side *side, bool anyhow, kept_space *k)
{
    static const char atom[] = "\\space" LITRYN_EDIT_NAME_END;
    static const char escaping[] = "\\space\\";
    litryn_text_cursor mappings = {0};
    litryn_authored_origin whole = {0};
    for (size_t i = 0; i < side->mappings; ++i)
    {
        const litryn_authored_origin part =
            litryn_text_mapping_at(&p->view.records, &mappings, side->mapping + i).origin;
        if (part.source_entry || !part.length)
        {
            return LITRYN_OK;
        }
        whole.start = i ? whole.start : part.start;
        whole.length = part.start + part.length - whole.start;
    }
    litryn_general_edit_space source;
    TRY(litryn_general_edit_space_of(s->source, s->state.revision, s->syntax, whole.start,
                                     whole.start + whole.length, &source));
    if (!source.alone && !anyhow)
    {
        return LITRYN_OK;
    }
    litryn_vector edits;
    TRY(litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_append(&edits, k->edits.data, k->edits.length);
    const litryn_authored_origin past = {.start = whole.start + (side->after ? whole.length : 0)};
    size_t by = 0;
    const size_t parts = source.alone ? side->mappings : 1;
    for (size_t i = 0; r == LITRYN_OK && by != SIZE_MAX && i < parts; ++i)
    {
        size_t one = SIZE_MAX;
        r = part_delete(
            &edits,
            source.alone
                ? litryn_text_mapping_at(&p->view.records, &mappings, side->mapping + i).origin
                : past,
            &one);
        by = i && side->after && one != SIZE_MAX ? by : one;
    }
    int next[2] = {-1, -1};
    r = r == LITRYN_OK && by != SIZE_MAX ? bytes_next(s, &edits, by, next) : r;
    const bool body = next[0] == '[' && (next[1] == '[' || next[1] == '=');
    if (r == LITRYN_OK && by != SIZE_MAX && next[0] != '{' && (!body || anyhow))
    {
        litryn_source_edit *const all = edits.data;
        const bool ends = !body && litryn_edit_name_needs_end(next[0], next[1]);
        all[by].insert = body ? escaping : atom;
        all[by].insert_length = ends ? sizeof(atom) - 1 : sizeof("\\space") - 1 + body;
        k->beyond = !source.alone;
        k->at = all[by].start;
        k->length = all[by].insert_length - body;
        for (size_t i = 0; i < by; ++i)
        {
            k->at += all[i].insert_length - all[i].delete_length;
        }
        litryn_vector_clear(&k->edits);
        r = litryn_vector_append(&k->edits, edits.data, edits.length);
    }
    litryn_vector_destroy(&edits);
    return r;
}

/* The caret after a key's deletion whose space on `side` was written so. */
static void caret_kept(const native_selection *p, const deleted_side sides[2], size_t side,
                       const kept_space *k, litryn_authored_edit_post_selection *post)
{
    if (!side)
    {
        post->start = k->at + k->length;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    else if (k->beyond)
    {
        post->start = k->at;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    else if (sides[0].plain)
    {
        /* After the space before it, also where the planner took that for one that ends its line
         * and shows nothing. */
        litryn_text_cursor mappings = {0};
        const litryn_authored_origin last =
            litryn_text_mapping_at(&p->view.records, &mappings,
                                   sides[0].mapping + sides[0].mappings - 1)
                .origin;
        if (post->start == last.start)
        {
            post->start += last.length;
            post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        }
    }
}

/* Each space beside a key's deletion that would no longer show is written `\\space`. */
static litryn_result spaces_kept(litryn_live_session *s, const native_selection *p,
                                 litryn_vector *edits, litryn_authored_edit_post_selection *post)
{
    deleted_side sides[2] = {side_of(p, p->first_target, p->logical, false),
                             side_of(p, p->last_target, p->logical + p->logical_length, true)};
    if (post->kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE)
    {
        return LITRYN_OK; /* An empty line stands between them. */
    }
    for (size_t i = 0; i < 2; ++i)
    {
        sides[i].edits = edits->data;
        sides[i].edit_count = edits->length;
        TRY(beside_next(s, p, p->source.start + (i ? p->source.length : 0), &sides[i],
                        &sides[i].beside));
    }
    if (!sides[0].plain && !sides[1].plain)
    {
        return LITRYN_OK;
    }
    bool joins = true;
    TRY(ends_join(s, p, &joins));
    kept_space k = {.length = 0};
    TRY(litryn_vector_init(&k.edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_append(&k.edits, edits->data, edits->length);
    /* Of two that would show as one the later is written so, else the one before it; past a comment
     * or before an escape only where neither can be otherwise. */
    bool kept[2] = {false, false};
    for (size_t turn = 0; r == LITRYN_OK && turn < 4; ++turn)
    {
        const size_t i = turn % 2 ? 0 : 1;
        const bool hidden = sides[i].plain && (!joins || sides[!i].plain ||
                                               sides[!i].beside == LITRYN_DELETED_BESIDE_EDGE);
        if (!hidden || kept[i] || (joins && kept[!i]))
        {
            continue;
        }
        k.length = 0;
        r = space_kept(s, p, &sides[i], turn > 1, &k);
        kept[i] = r == LITRYN_OK && k.length;
        if (kept[i] && !post->length)
        {
            caret_kept(p, sides, i, &k, post);
            s->kept_at = s->kept_revision == UINT64_MAX ? post->start : s->kept_at;
        }
    }
    if (r == LITRYN_OK && (kept[0] || kept[1]))
    {
        litryn_vector_clear(edits);
        r = litryn_vector_append(edits, k.edits.data, k.edits.length);
    }
    litryn_vector_destroy(&k.edits);
    return r;
}

litryn_result litryn_live_beside_kept(litryn_live_session *s, const native_selection *p, bool key,
                                      litryn_vector *edits,
                                      litryn_authored_edit_post_selection *post)
{
    if (key)
    {
        TRY(spaces_kept(s, p, edits, post));
    }
    const size_t start = post->start;
    TRY(litryn_general_edit_hyphens(s->source, s->state.revision, s->syntax, edits, &post->start));
    s->kept_at = post->start != start && s->kept_revision == UINT64_MAX ? post->start : s->kept_at;
    return LITRYN_OK;
}
