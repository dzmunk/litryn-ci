#include "deleted_space.h"
#include "edit_general.h"
#include "live_session_internal.h"
#include "live_session_text_formats.h"
#include "source_edits.h"
#include "text_object_place.h"
#include "utf8.h"

/* The spaces beside what is deleted (EDITING "The space beside a deletion"). A selection takes
 * along the one that no longer parts anything: it is widened over it before it is planned, as if
 * that had been selected too. A key takes none but one that the tab or the break it deletes hid:
 * one that would no longer show is written `\space` in the edits it planned. */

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
    size_t mapping, mappings;        /* those of its mappings the edits leave, */
    litryn_deleted_beside beside;    /* and what it is there: */
    bool plain;                      /* an ordinary space, which may no longer show. */
    bool within;                     /* An edge that a break or a tab makes, in its paragraph. */
    bool object;                     /* What takes no room in its line stands before it. */
    bool gone;                       /* The edits delete all that space is written in. */
    /* What opens the literal groups of prose that space stands in (src/prose_group.h): those the
     * edits planned open, and those they leave. */
    litryn_vector opened, closed;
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
    litryn_content_cursor cursor = {0};
    *whole = (litryn_authored_origin){0};
    *target = litryn_forward_mapping_target(&p->owner->edits, NULL, mapping);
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
        litryn_content_cursor cursor = {0};
        TRY(maker_read(s, p, mapping, m, &target, &maker, &whole));
        const size_t call =
            litryn_evaluated_placement_at(&p->view, &cursor, m->owner.occurrence).component;
        if (!litryn_authored_handle_is_valid(maker) && call != SIZE_MAX)
        {
            whole = litryn_evaluated_component_origin(&p->view, call); /* A call's own words. */
        }
    }
    *out = deleted(side, whole);
    return LITRYN_OK;
}

/* Of a space written in several places, those of which the edits delete some, what they leave. */
static void parts_left(const native_selection *p, deleted_side *side)
{
    litryn_text_cursor mappings = {0};
    size_t first = side->mapping;
    size_t last = first + side->mappings;
    while (first < last &&
           deleted(side, litryn_text_mapping_at(&p->view.records, &mappings, first).origin))
    {
        ++first;
    }
    while (first < last &&
           deleted(side, litryn_text_mapping_at(&p->view.records, &mappings, last - 1).origin))
    {
        --last;
    }
    side->gone = first == last;
    if (first < last)
    {
        side->mapping = first;
        side->mappings = last - first;
    }
}

/* What opens the literal groups of prose the space of `side` stands in. */
static litryn_result groups_read(const litryn_live_session *s, const native_selection *p,
                                 deleted_side *side)
{
    litryn_text_cursor mappings = {0};
    size_t end = 0; /* Where the last of them ends. */
    TRY(litryn_vector_init(&side->opened, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_vector_init(&side->closed, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    for (size_t k = 0; k < side->mappings; ++k)
    {
        const litryn_authored_origin part =
            litryn_text_mapping_at(&p->view.records, &mappings, side->mapping + k).origin;
        litryn_prose_group group;
        bool found = false;
        TRY(part.source_entry
                ? LITRYN_OK
                : litryn_general_edit_prose_group(s->source, s->state.revision, s->syntax,
                                                  part.start, &group, &found));
        if (!found || group.start < end)
        {
            continue;
        }
        end = group.end;
        bool opened = false;
        for (size_t i = 0; !opened && i < side->edit_count; ++i)
        {
            const litryn_source_edit *const e = &side->edits[i];
            opened = e->start <= group.start && group.start < e->start + e->delete_length;
        }
        TRY(litryn_prose_group_open(s->source, s->state.revision, &group,
                                    opened ? &side->opened : &side->closed));
    }
    return LITRYN_OK;
}

/* Whether `e` is one of those that open the groups the space of `side` stands in. */
static bool opens_group(const deleted_side *side, const litryn_source_edit *e)
{
    const litryn_source_edit *const opens = side->opened.data;
    bool one = false;
    for (size_t i = 0; !one && i < side->opened.length; ++i)
    {
        one = opens[i].start == e->start && opens[i].delete_length == e->delete_length &&
              opens[i].insert_length == e->insert_length &&
              (!e->insert_length || !memcmp(opens[i].insert, e->insert, e->insert_length));
    }
    return one;
}

/* The source from the first of `count` mappings to the end of the last: no length where some of
 * them have none of this file's. */
static litryn_authored_origin mappings_whole(const native_selection *p, size_t first, size_t count)
{
    litryn_text_cursor mappings = {0};
    litryn_authored_origin whole = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_origin part =
            litryn_text_mapping_at(&p->view.records, &mappings, first + i).origin;
        if (part.source_entry || !part.length)
        {
            return (litryn_authored_origin){0};
        }
        whole.start = i ? whole.start : part.start;
        whole.length = part.start + part.length - whole.start;
    }
    return whole;
}

/* That of all the space of `side` is written in, with what the edits delete of it and any comment
 * between. */
static litryn_authored_origin space_whole(const native_selection *p, const deleted_side *side)
{
    litryn_text_cursor items = side->items;
    const litryn_text_item item = litryn_evaluated_item_at(&p->view, &items, side->item);
    return mappings_whole(p, item.first_mapping, item.mapping_count);
}

/* Whether `e` changes something of `whole`, or at its edge towards the deletion. */
static bool edit_meets(const litryn_source_edit *e, litryn_authored_origin whole, bool after)
{
    const size_t end = whole.start + whole.length;
    const size_t past = e->start + e->delete_length;
    return after ? e->start <= end && past > whole.start : e->start < end && past >= whole.start;
}

/* How long the `\\space` is that what `e` writes starts with, or with `last` ends with: 0 for
 * none. */
static size_t space_atom(const litryn_source_edit *e, bool last)
{
    static const char atom[] = "\\space" LITRYN_EDIT_NAME_END;
    const unsigned char *const insert = e->insert;
    size_t length = sizeof(atom) - 1;
    for (; length >= sizeof("\\space") - 1; length -= sizeof(LITRYN_EDIT_NAME_END) - 1)
    {
        if (e->insert_length >= length &&
            !memcmp(last ? insert + e->insert_length - length : insert, atom, length))
        {
            return length;
        }
    }
    return 0;
}

/* Whether `e` writes the backslash that keeps two hyphens text where they come first on their
 * line. */
static litryn_result shields(const litryn_live_session *s, const litryn_source_edit *e, bool *out)
{
    unsigned char text[2] = {0};
    if (e->insert_length == 1 && !e->delete_length && *(const unsigned char *)e->insert == '\\' &&
        s->state.source_length - e->start >= sizeof(text))
    {
        TRY(litryn_source_copy(s->source, s->state.revision, e->start, sizeof(text), text));
    }
    *out = text[0] == '-' && text[1] == '-';
    return LITRYN_OK;
}

static bool is_blank(int byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

/* Whether what `e` writes begins with the line of a comment, which shows no more than the space
 * beside it does. */
static bool notes_written(const litryn_source_edit *e)
{
    const unsigned char *const text = e->insert;
    size_t at = 0;
    while (at < e->insert_length && is_blank(text[at]))
    {
        ++at;
    }
    return at && (text[0] == '\n' || text[0] == '\r') && e->insert_length - at > 1 &&
           text[at] == '-' && text[at + 1] == '-';
}

/* Whether the edits planned write something in the place of the space of `side`, or past it, or a
 * space for what they delete of it. */
static litryn_result space_written(const litryn_live_session *s, const native_selection *p,
                                   const deleted_side *side, bool *out)
{
    const litryn_authored_origin left = mappings_whole(p, side->mapping, side->mappings);
    const litryn_authored_origin whole = space_whole(p, side);
    *out = false;
    for (size_t i = 0; !*out && i < side->edit_count; ++i)
    {
        const litryn_source_edit *const e = &side->edits[i];
        bool shield = false;
        TRY(shields(s, e, &shield));
        *out = e->insert_length && !opens_group(side, e) && !shield &&
               (side->after || !notes_written(e)) &&
               (edit_meets(e, left, side->after) ||
                (edit_meets(e, whole, side->after) && space_atom(e, side->after)));
    }
    return LITRYN_OK;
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
        if (over && m.role == LITRYN_TEXT_ITEM_OBJECT)
        {
            size_t target;
            litryn_authored_handle maker;
            litryn_authored_origin whole;
            TRY(maker_read(s, p, walk.mapping, &m, &target, &maker, &whole));
            side->object = side->object || !deleted(side, whole);
        }
    }
    side->item = side->after ? walk.item - 1 : walk.item;
    const litryn_text_item item = litryn_evaluated_item_at(&p->view, &walk.items, side->item);
    side->items = walk.items;
    side->mapping = item.first_mapping;
    side->mappings = item.mapping_count;
    parts_left(p, side);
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
        side->within = true;
        return LITRYN_OK;
    }
    if (m.role != LITRYN_TEXT_ITEM_TEXT && m.role != LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
        m.role != LITRYN_TEXT_ITEM_EXPLICIT_SPACE)
    {
        return LITRYN_OK;
    }
    if (m.owner.domain == LITRYN_FLOW_SOURCE_TRIVIA)
    {
        /* The line ending beside a command on its own line, which it keeps after Enter. */
        *out = LITRYN_DELETED_BESIDE_SPACE;
        side->plain = !s->breaking;
        return LITRYN_OK;
    }
    litryn_authored_text_fragment f;
    TRY(litryn_authored_result_text_fragment(document_authored(s), m.text, m.fragment_index, &f));
    if (m.role != LITRYN_TEXT_ITEM_TEXT)
    {
        side->plain = m.role == LITRYN_TEXT_ITEM_ORDINARY_SPACE;
        *out = LITRYN_DELETED_BESIDE_SPACE;
    }
    else
    {
        /* A `\tab`, or a `\space` of a fixed width. */
        side->within = f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE;
        *out = side->within ? LITRYN_DELETED_BESIDE_EDGE : character_read(p, &m, side);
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
 * another, whose ends each keep their own text. */
static litryn_result ends_join(const litryn_live_session *s, const native_selection *p, bool *out)
{
    *out = true;
    if (p->first_target == p->last_target)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle root;
    bool crosses = false;
    TRY(litryn_authored_result_root_content(document_authored(s), &root));
    TRY(litryn_authored_cell_boundary(document_authored(s), root, p->source.start,
                                      p->source.start + p->source.length, &crosses));
    *out = !crosses;
    return LITRYN_OK;
}

/* A selection's ---------------------------------------------------------------------------- */

/* The stop of the text beside displayed maths, or another block among the lines of that text's
 * paragraph, that the selection's end `at` stands at, on its `last` side or its first: *found. */
static litryn_result text_beside(litryn_live_session *s, litryn_live_edit_target id,
                                 const native_selection *p, const litryn_live_stops *stops,
                                 const litryn_native_edit_stop *at, bool last,
                                 litryn_native_edit_stop *text, bool *found)
{
    const litryn_forward_targets *const targets = &p->owner->edits;
    const litryn_forward_target end =
        litryn_forward_target_at(targets, NULL, at->target - p->index_target);
    litryn_authored_origin block;
    *found = false;
    if (end.kind != LITRYN_FORWARD_TARGET_OBJECT ||
        litryn_edit_node_whole(document_authored(s), end.owner, &block) != LITRYN_OK ||
        block.source_entry)
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_stop_beside(stops, at, last ? -1 : 1, text, found));
    /* An object in the text's own line is part of it. */
    if (!*found ||
        litryn_forward_target_at(targets, NULL, text->target - p->index_target).kind !=
            LITRYN_FORWARD_TARGET_TEXT ||
        litryn_live_selection_paragraph(p, text->target - p->index_target) ==
            litryn_live_selection_paragraph(p, at->target - p->index_target))
    {
        *found = false;
        return LITRYN_OK;
    }
    native_selection there;
    id.target = text->target;
    id.anchor = id.focus = text->id;
    TRY(litryn_live_selection_get(s, id, &there));
    return litryn_general_edit_same_paragraph(s->source, s->state.revision, s->syntax, block.start,
                                              there.source.start, found);
}

/* Whether the text the selection's end stands in, on its `last` side or its first, goes on past it
 * in its paragraph. */
static bool text_stays(const native_selection *p, bool last)
{
    const size_t target = last ? p->last_target : p->first_target;
    const size_t paragraph = litryn_live_selection_paragraph(p, target);
    if (litryn_forward_target_at(&p->owner->edits, NULL, target).kind !=
            LITRYN_FORWARD_TARGET_TEXT ||
        paragraph >= p->view.paragraph_count)
    {
        return false;
    }
    const litryn_text_paragraph q = litryn_text_paragraph_get(&p->view.records, paragraph);
    return last ? p->logical + p->logical_length < q.logical_start + q.logical_length
                : q.logical_start < p->logical;
}

litryn_result litryn_live_ends_in_text(litryn_live_session *s, bool typed,
                                       litryn_live_edit_target *id)
{
    native_selection p;
    litryn_live_stops stops;
    litryn_native_edit_stop ends[2];
    TRY(litryn_live_selection_get(s, *id, &p));
    if (!p.source.length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_stops_of(&p, &stops));
    TRY(litryn_native_edit_stop_get(stops.index, stops.view.identity, id->anchor, &ends[0]));
    TRY(litryn_native_edit_stop_get(stops.index, stops.view.identity, id->focus, &ends[1]));
    const bool forward = litryn_native_edit_stop_order(&ends[0], &ends[1]) < 0;
    for (size_t side = 0; side < 2; ++side)
    {
        const size_t at = forward ? side : 1 - side;
        litryn_native_edit_stop text;
        bool found = false;
        if (typed || text_stays(&p, side == 0))
        {
            TRY(text_beside(s, *id, &p, &stops, &ends[at], side == 1, &text, &found));
        }
        if (found && at == 0)
        {
            id->target = text.target;
            id->anchor = text.id;
        }
        else if (found)
        {
            id->focus = text.id;
        }
    }
    return LITRYN_OK;
}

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

/* What stands beside the end `e` of the selection. A space that does not show does once what hides
 * it is deleted, and stays hidden where that is kept. */
static litryn_result end_read(const litryn_live_session *s, const native_selection *p,
                              deleted_side *side, const selected_end *e)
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
    return LITRYN_OK;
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
    TRY(litryn_live_ends_in_text(s, false, id));
    TRY(litryn_live_selection_get(s, *id, &p));
    s->along =
        (litryn_live_space_taken){.start = p.source.start, .end = p.source.start + p.source.length};
    if (!p.source.length)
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
    TRY(end_read(s, &p, &sides[0], &ends[0]));
    TRY(end_read(s, &p, &sides[1], &ends[1]));
    /* A key, or blanks selected alone, take none that shows beside them. */
    const bool shown = !s->keying && !blank_selection(s, &p);
    if (!shown && !sides[0].hidden && !sides[1].hidden)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < 2; ++i)
    {
        if (sides[i].beside == LITRYN_DELETED_BESIDE_SPACE || sides[i].hidden)
        {
            TRY(space_read(s, *id, &p, &stops, &sides[i], &ends[i]));
        }
    }
    TRY(ends_join(s, &p, &joins));
    bool taken[2] = {ends[0].source.alone, ends[1].source.alone};
    if (taken[1] && ends[1].source.line && sides[0].beside == LITRYN_DELETED_BESIDE_EDGE &&
        !sides[0].within)
    {
        /* Where no text stays the line ending does, before the line of what takes no room. */
        deleted_side rest =
            side_of(&p, ends[1].past.target - p.index_target, ends[1].past.logical, true);
        TRY(beside_next(s, &p, ends[1].past_at, &rest, &rest.beside));
        taken[1] = rest.beside != LITRYN_DELETED_BESIDE_EDGE;
    }
    const bool blank[2] = {blank_beside(&sides[0]), blank_beside(&sides[1])};
    if (joins)
    {
        litryn_deleted_space space = litryn_deleted_space_of(sides[0].beside, sides[1].beside);
        /* Of two spaces the one that would end an inline command's text goes; and one alone, where
         * the other cannot. */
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
    }
    else
    {
        taken[0] = taken[0] && blank[0];
        taken[1] = taken[1] && blank[1];
    }
    for (size_t i = 0; i < 2; ++i)
    {
        taken[i] = taken[i] && (shown || sides[i].hidden ||
                                (joins && blank[0] && blank[1] && sides[1 - i].hidden));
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

/* A format's ------------------------------------------------------------------------------- */

/* Whether the blank bytes a deletion of `p` leaves in the text of `round` show on a side of it:
 * the space next to it there is of them alone. They show nothing by one that stands outside too,
 * nor beside a break or a paragraph's edge, where the text has none. */
static bool blank_shows(const native_selection *p, const litryn_general_edit_round *round,
                        bool after)
{
    const size_t end = p->logical + p->logical_length;
    litryn_live_text_walk walk = litryn_live_text_walk_start(&p->view, after ? end : 0,
                                                             after ? SIZE_MAX : p->logical, !after);
    litryn_text_mapping m;
    if (!litryn_live_text_walk_any(&walk, &m))
    {
        return false;
    }
    const litryn_text_item item =
        litryn_evaluated_item_at(&p->view, &walk.items, after ? walk.item - 1 : walk.item);
    /* A space is one, whatever it is written in; other text is that of each. */
    const bool one = m.role == LITRYN_TEXT_ITEM_ORDINARY_SPACE;
    const size_t first = one ? item.first_mapping : walk.mapping;
    const size_t count = one ? item.mapping_count : 1;
    litryn_text_cursor mappings = {0};
    bool within = true;
    for (size_t k = 0; within && k < count; ++k)
    {
        const litryn_authored_origin part =
            litryn_text_mapping_at(&p->view.records, &mappings, first + k).origin;
        within = !part.source_entry && part.start >= round->open_end &&
                 part.start + part.length <= round->close_start;
    }
    return within;
}

litryn_result litryn_live_blank_along(litryn_live_session *s, bool parts, native_selection *p)
{
    if (litryn_live_line_alone(p))
    {
        return LITRYN_OK;
    }
    const size_t start = p->source.start;
    const size_t end = start + p->source.length;
    size_t from = start;
    size_t to = end;
    bool widened = false;
    litryn_vector rounds;
    TRY(litryn_vector_init(&rounds, s->allocator, sizeof(litryn_general_edit_round),
                           _Alignof(litryn_general_edit_round)));
    litryn_result r = LITRYN_OK;
    for (size_t side = 0; r == LITRYN_OK && side < 2; ++side)
    {
        litryn_vector_clear(&rounds);
        const bool before = !parts || !side;
        const bool after = !parts || side;
        r = litryn_general_edit_left_blank(s->source, s->state.revision, s->syntax,
                                           before ? start : 0, after ? end : s->state.source_length,
                                           side ? end : start, 0, &rounds);
        const litryn_general_edit_round *const round = rounds.data;
        for (size_t k = 0;
             r == LITRYN_OK && k < rounds.length && !(before && blank_shows(p, &round[k], false)) &&
             !(after && blank_shows(p, &round[k], true));
             ++k)
        {
            from = before && round[k].open_end < from ? round[k].open_end : from;
            to = after && round[k].close_start > to ? round[k].close_start : to;
            widened = widened || round[k].blank;
        }
    }
    litryn_vector_destroy(&rounds);
    if (r == LITRYN_OK && widened)
    {
        s->along.start = s->along.end ? s->along.start : start;
        s->along.end = s->along.end ? s->along.end : end;
        p->source.start = from;
        p->source.length = to - from;
    }
    return r;
}

litryn_result litryn_live_call_blank(const litryn_live_session *s, const native_selection *p,
                                     size_t call, bool *out)
{
    const size_t start = p->source.start;
    litryn_vector rounds;
    TRY(litryn_vector_init(&rounds, s->allocator, sizeof(litryn_general_edit_round),
                           _Alignof(litryn_general_edit_round)));
    const litryn_result r =
        litryn_general_edit_left_blank(s->source, s->state.revision, s->syntax, start,
                                       start + p->source.length, start, call, &rounds);
    /* The outermost holds all of them. */
    const litryn_general_edit_round *const round =
        rounds.length ? (const litryn_general_edit_round *)rounds.data + rounds.length - 1 : NULL;
    *out = r == LITRYN_OK && round && (blank_shows(p, round, false) || blank_shows(p, round, true));
    litryn_vector_destroy(&rounds);
    return r;
}

litryn_result litryn_live_space_passed(const litryn_live_session *s, const native_selection *p,
                                       const litryn_source_edit *edits, size_t count,
                                       litryn_authored_edit_post_selection *post)
{
    deleted_side side = side_of(p, p->first_target, p->logical, false);
    side.edits = edits;
    side.edit_count = count;
    TRY(beside_next(s, p, p->source.start, &side, &side.beside));
    if (side.plain &&
        side.mappings < litryn_evaluated_item_at(&p->view, &side.items, side.item).mapping_count)
    {
        litryn_text_cursor mappings = {0};
        const litryn_authored_origin last =
            litryn_text_mapping_at(&p->view.records, &mappings, side.mapping + side.mappings - 1)
                .origin;
        post->start = litryn_edits_place(edits, count, last.start) + last.length;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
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

/* The byte at the place `at` of the source `edits` make, -1 at its end. */
static litryn_result made_byte(const litryn_live_session *s, const litryn_vector *edits, size_t at,
                               int *out)
{
    const litryn_source_edit *const all = edits->data;
    size_t from = 0; /* Where `at` counts from, in the source as it stands. */
    *out = -1;
    for (size_t i = 0; i < edits->length && all[i].start - from <= at; ++i)
    {
        at -= all[i].start - from;
        if (at < all[i].insert_length)
        {
            *out = ((const unsigned char *)all[i].insert)[at];
            return LITRYN_OK;
        }
        at -= all[i].insert_length;
        from = all[i].start + all[i].delete_length;
    }
    unsigned char byte = 0;
    if (at < s->state.source_length - from)
    {
        TRY(litryn_source_copy(s->source, s->state.revision, from + at, 1, &byte));
        *out = byte;
    }
    return LITRYN_OK;
}

/* Whether the lines of a comment follow the place `at` of the source `edits` make, past blanks. */
static litryn_result note_follows(const litryn_live_session *s, const litryn_vector *edits,
                                  size_t at, bool *out)
{
    int bytes[2] = {' ', ' '};
    size_t next = at;
    while (is_blank(bytes[0]))
    {
        TRY(made_byte(s, edits, next++, &bytes[0]));
    }
    TRY(made_byte(s, edits, next--, &bytes[1]));
    *out = bytes[0] == '-' && bytes[1] == '-';
    /* Two hyphens that are not the first of their line are text. */
    for (int byte = ' '; *out && next && byte != '\n' && byte != '\r';)
    {
        TRY(made_byte(s, edits, --next, &byte));
        *out = is_blank(byte);
    }
    return LITRYN_OK;
}

/* The first two bytes after those of the edit `i` once `edits` are made, `past` the spaces and tabs
 * there or not. */
static litryn_result bytes_next(const litryn_live_session *s, const litryn_vector *edits, size_t i,
                                bool past, int next[2])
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
                next[n] = insert[k];
                n += n || !past || (insert[k] != ' ' && insert[k] != '\t');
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
        next[n] = byte;
        n += n || !past || (byte != ' ' && byte != '\t');
    }
    return LITRYN_OK;
}

/* Puts `more` among `edits`, which keep off its places. */
static litryn_result edits_put(litryn_vector *edits, const litryn_vector *more)
{
    size_t i = edits->length;
    size_t j = more->length;
    TRY(litryn_vector_append(edits, more->data, more->length));
    litryn_source_edit *const all = edits->data;
    const litryn_source_edit *const own = more->data;
    while (j)
    {
        const bool later = i && all[i - 1].start > own[j - 1].start;
        all[i + j - 1] = later ? all[i - 1] : own[j - 1];
        i -= later;
        j -= !later;
    }
    return LITRYN_OK;
}

/* Deletes the source `part`, or no bytes at a place, among `edits`: with those it meets, else on
 * its own. *by is which one does, SIZE_MAX where one of those writes something but the lines of
 * comments, which it writes past the part then. */
static litryn_result part_delete(litryn_vector *edits, litryn_authored_origin part, size_t *by)
{
    litryn_source_edit *all = edits->data;
    size_t start = part.start;
    size_t end = part.start + part.length;
    size_t i = 0;
    while (i < edits->length && all[i].start + all[i].delete_length <= start)
    {
        ++i;
    }
    size_t next = i;
    bool writes = false;
    for (; next < edits->length && (all[next].start < end || all[next].start == start); ++next)
    {
        const size_t last = all[next].start + all[next].delete_length;
        writes = writes || all[next].insert_length;
        start = all[next].start < start ? all[next].start : start;
        end = last > end ? last : end;
    }
    if (next == i + 1 && notes_written(&all[i]))
    {
        const size_t past = part.start + part.length;
        all[i].start = past;
        all[i].delete_length = end - past;
        end = past;
        next = i;
        writes = false;
    }
    *by = writes ? SIZE_MAX : i;
    if (writes)
    {
        return LITRYN_OK;
    }
    const size_t count = edits->length;
    const litryn_source_edit whole = {.start = start, .delete_length = end - start};
    TRY(next == i ? litryn_vector_append(edits, &whole, 1) : LITRYN_OK);
    all = edits->data;
    memmove(all + i + 1, all + next, (count - next) * sizeof(*all));
    all[i] = whole;
    edits->length = count + 1 - (next - i);
    return LITRYN_OK;
}

/* What the edit *by is to write comes before a comment: the line ending before that stays, with
 * the indentation of its line. Two hyphens that are text begin no line. */
static litryn_result note_stays(const litryn_live_session *s, litryn_vector *edits, size_t *by)
{
    litryn_source_edit *const all = edits->data;
    int next[2];
    TRY(bytes_next(s, edits, *by, true, next));
    if (next[0] != '-' || next[1] != '-')
    {
        return LITRYN_OK;
    }
    size_t first = *by;
    while (first && !all[first - 1].insert_length &&
           all[first - 1].start + all[first - 1].delete_length == all[first].start)
    {
        --first;
    }
    unsigned char byte = ' ';
    size_t at = all[*by].start + all[*by].delete_length;
    while (at > all[first].start && (byte == ' ' || byte == '\t'))
    {
        TRY(litryn_source_copy(s->source, s->state.revision, --at, 1, &byte));
    }
    if (byte != '\n' && byte != '\r')
    {
        return LITRYN_OK;
    }
    if (byte == '\n' && at > all[first].start)
    {
        TRY(litryn_source_copy(s->source, s->state.revision, at - 1, 1, &byte));
        at -= byte == '\r';
    }
    all[first].delete_length = at - all[first].start;
    memmove(all + first + 1, all + *by + 1, (edits->length - *by - 1) * sizeof(*all));
    edits->length -= *by - first;
    *by = first;
    return LITRYN_OK;
}

/* What the edit `by` is to write comes after a comment: the line ending of that stays. */
static litryn_result note_kept(const litryn_live_session *s, litryn_vector *edits, size_t by)
{
    litryn_source_edit *const all = edits->data;
    while (by && all[by - 1].start + all[by - 1].delete_length == all[by].start &&
           !all[by - 1].insert_length)
    {
        --by;
    }
    const bool next = by && all[by - 1].start + all[by - 1].delete_length == all[by].start;
    size_t ending;
    TRY(litryn_general_edit_note_ending(s->source, s->state.revision, s->syntax,
                                        next ? &all[by - 1] : NULL, all[by].start, &ending));
    if (ending <= all[by].delete_length)
    {
        all[by].start += ending;
        all[by].delete_length -= ending;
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
    const litryn_authored_origin whole = space_whole(p, side);
    litryn_general_edit_space source;
    if (!whole.length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_general_edit_space_of(s->source, s->state.revision, s->syntax, whole.start,
                                     whole.start + whole.length, &source));
    const litryn_authored_origin left = mappings_whole(p, side->mapping, side->mappings);
    if (!source.alone && left.length && left.length < whole.length)
    {
        /* What the deletion leaves of it is a space by itself: before the line of an object that
         * goes, or behind the braces of a declared command whose blanks go. */
        size_t ending = 0;
        TRY(side->after ? litryn_general_edit_note_ending(s->source, s->state.revision, s->syntax,
                                                          NULL, left.start, &ending)
                        : LITRYN_OK);
        TRY(ending ? LITRYN_OK
                   : litryn_general_edit_space_of(s->source, s->state.revision, s->syntax,
                                                  left.start, left.start + left.length, &source));
    }
    if (!source.alone && !anyhow)
    {
        return LITRYN_OK;
    }
    litryn_vector edits;
    TRY(litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_append(&edits, k->edits.data, k->edits.length);
    r = r == LITRYN_OK && side->closed.length ? edits_put(&edits, &side->closed) : r;
    /* Past a comment, or in the place of the blanks its line before that ends in. */
    litryn_authored_origin past = {.start = whole.start + (side->after ? whole.length : 0)};
    for (unsigned char blank = ' '; r == LITRYN_OK && !side->after; past.length += blank == ' ')
    {
        r = litryn_source_copy(s->source, s->state.revision, past.start + past.length, 1, &blank);
        blank = blank == '\t' ? ' ' : blank;
        if (blank != ' ')
        {
            break;
        }
    }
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
    /* Two hyphens after it come first on their line no more. */
    size_t last = by;
    for (const litryn_source_edit *all = edits.data; r == LITRYN_OK && by != SIZE_MAX; ++last)
    {
        const bool next = last + 1 < edits.length &&
                          all[last + 1].start == all[last].start + all[last].delete_length;
        bool shield = false;
        r = next && side->after ? shields(s, &all[last + 1], &shield) : r;
        if (shield)
        {
            memmove(&((litryn_source_edit *)edits.data)[last + 1], &all[last + 2],
                    (edits.length - last - 2) * sizeof(*all));
            --edits.length;
        }
        else if (!next || all[last + 1].insert_length)
        {
            break;
        }
    }
    int next[2] = {-1, -1};
    r = r == LITRYN_OK && by != SIZE_MAX ? note_kept(s, &edits, by) : r;
    r = r == LITRYN_OK && by != SIZE_MAX ? note_stays(s, &edits, &by) : r;
    r = r == LITRYN_OK && by != SIZE_MAX ? bytes_next(s, &edits, by, false, next) : r;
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
static litryn_result caret_kept(const litryn_live_session *s, const native_selection *p,
                                const deleted_side sides[2], size_t side, const kept_space *k,
                                litryn_authored_edit_post_selection *post)
{
    post->kind = LITRYN_AUTHORED_EDIT_POST_TEXT; /* A space is text. */
    if (!side)
    {
        post->start = k->at + k->length;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        return LITRYN_OK;
    }
    size_t at = post->start;
    if (sides[0].plain && !k->beyond)
    {
        /* After the space before it, also where the planner took that for one that ends its line
         * and shows nothing. */
        litryn_text_cursor mappings = {0};
        const litryn_authored_origin last =
            litryn_text_mapping_at(&p->view.records, &mappings,
                                   sides[0].mapping + sides[0].mappings - 1)
                .origin;
        const size_t start = litryn_edits_place(k->edits.data, k->edits.length, last.start);
        at += at == start ? last.length : 0;
    }
    bool noted = false;
    TRY(note_follows(s, &k->edits, at, &noted));
    /* A comment's lines before it are white space, which ends with them. */
    if (k->beyond || noted || at > k->at)
    {
        post->start = k->at;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    else if (at != post->start)
    {
        post->start = at;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    return LITRYN_OK;
}

/* What stands on `side` of a key's deletion of the edits planned. */
static litryn_result side_read(const litryn_live_session *s, const native_selection *p,
                               const litryn_vector *edits, deleted_side *side)
{
    side->edits = edits->data;
    side->edit_count = edits->length;
    TRY(beside_next(s, p, p->source.start + (side->after ? p->source.length : 0), side,
                    &side->beside));
    if (side->plain)
    {
        TRY(groups_read(s, p, side));
        bool written = false;
        TRY(space_written(s, p, side, &written));
        side->plain = !written; /* Not one the plan writes otherwise. */
    }
    return LITRYN_OK;
}

/* Whether the space on `side` of a deletion shows whatever the other side holds: an object that
 * takes no room stands between them, but not at their paragraph's start. */
static bool stands_free(const deleted_side sides[2], size_t side)
{
    return (sides[0].object || sides[1].object) &&
           !(side && sides[0].beside == LITRYN_DELETED_BESIDE_EDGE && !sides[0].within);
}

/* Each space beside a key's deletion that would no longer show is written `\\space`: that of the
 * two sides as they are read. */
static litryn_result sides_kept(litryn_live_session *s, const native_selection *p,
                                const deleted_side sides[2], litryn_vector *edits,
                                litryn_authored_edit_post_selection *post)
{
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
    /* Of two that would show as one the later is written so, else the one before it; past a
     * comment or before an escape only where neither can be otherwise. Any the plan deletes with
     * its line is, and the other then only where that cannot be. */
    bool kept[2] = {false, false};
    const size_t first = !sides[0].gone || sides[1].gone;
    const bool goes = sides[0].gone != sides[1].gone;
    for (size_t turn = 0; r == LITRYN_OK && turn < 4; ++turn)
    {
        const size_t i = (goes ? turn > 1 : turn % 2 != 0) ? !first : first;
        const bool hidden =
            sides[i].plain &&
            (!joins || (!stands_free(sides, i) &&
                        (sides[!i].plain || sides[!i].beside == LITRYN_DELETED_BESIDE_EDGE)));
        if (!hidden || kept[i] || (joins && kept[!i] && !sides[i].gone))
        {
            continue;
        }
        k.length = 0;
        r = space_kept(s, p, &sides[i], goes ? turn % 2 != 0 : turn > 1, &k);
        kept[i] = r == LITRYN_OK && k.length;
        if (kept[i] && !post->length)
        {
            r = caret_kept(s, p, sides, i, &k, post);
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

static litryn_result spaces_kept(litryn_live_session *s, const native_selection *p,
                                 litryn_vector *edits, litryn_authored_edit_post_selection *post)
{
    deleted_side sides[2] = {side_of(p, p->first_target, p->logical, false),
                             side_of(p, p->last_target, p->logical + p->logical_length, true)};
    if (post->kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE)
    {
        return LITRYN_OK; /* An empty line stands between them. */
    }
    litryn_result r = side_read(s, p, edits, &sides[0]);
    r = r == LITRYN_OK ? side_read(s, p, edits, &sides[1]) : r;
    r = r == LITRYN_OK ? sides_kept(s, p, sides, edits, post) : r;
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&sides[i].opened);
        litryn_vector_destroy(&sides[i].closed);
    }
    return r;
}

/* An edit's --------------------------------------------------------------------------------- */

/* At the start of a word, type again the run of plain \space commands right before it. The
 * encoder can write the first as an ordinary space when there is a word before it too. Read only
 * displayed spaces of this very Text, each the whole command in the current source, backwards
 * to the first in the run or to the edge of this paragraph. */
static litryn_result word_start(const litryn_live_session *s, const native_selection *p,
                                const unsigned char *text, size_t length, size_t *from,
                                deleted_side side, litryn_vector *word)
{
    static const char atom[] = "\\space" LITRYN_EDIT_NAME_END;
    const litryn_forward_target target =
        litryn_forward_target_at(&p->owner->edits, NULL, p->first_target);
    if (target.kind != LITRYN_FORWARD_TARGET_TEXT)
    {
        return LITRYN_OK;
    }
    litryn_live_text_walk walk = litryn_live_text_walk_start(&p->view, side.from, side.until, true);
    size_t start = *from;
    size_t spaces = 0;
    for (litryn_text_mapping m; litryn_live_text_walk_any(&walk, &m);)
    {
        const litryn_authored_origin o = m.origin;
        if (m.role != LITRYN_TEXT_ITEM_EXPLICIT_SPACE || m.owner.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_equal(m.text, target.owner) || o.source_entry ||
            (o.length != sizeof("\\space") - 1 && o.length != sizeof(atom) - 1) ||
            o.start + o.length != start)
        {
            break;
        }
        unsigned char bytes[sizeof(atom) - 1];
        TRY(litryn_source_copy(s->source, s->state.revision, o.start, o.length, bytes));
        if (memcmp(bytes, atom, o.length))
        {
            break;
        }
        side.until = m.logical_start;
        start = o.start;
        ++spaces;
    }
    if (!spaces)
    {
        return LITRYN_OK;
    }
    TRY(beside_next(s, p, start, &side, &side.beside));
    if (blank_beside(&side) || side.beside == LITRYN_DELETED_BESIDE_EDGE)
    {
        return LITRYN_OK;
    }
    if (spaces > SIZE_MAX - length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_init(word, s->allocator, 1, 1));
    TRY(litryn_vector_reserve_exact(word, spaces + length));
    memset(word->data, ' ', spaces);
    word->length = spaces;
    TRY(litryn_vector_append(word, text, length));
    *from = start;
    return LITRYN_OK;
}

litryn_result litryn_live_spaces_typed(const litryn_live_session *s, const native_selection *p,
                                       const unsigned char *text, size_t length, size_t *from,
                                       bool hides[2], litryn_vector *word)
{
    for (size_t i = 0; i < 2; ++i)
    {
        hides[i] = false;
        const unsigned char edge = text[i ? length - 1 : 0];
        const bool space = edge == ' ' || edge == '\t';
        if (!space)
        {
            /* Only a space already visible before the word can be written again. */
            litryn_text_cursor cursor = {0};
            if (i || is_blank(edge) || p->source.length || p->logical_length || !p->logical ||
                p->first_target != p->last_target || *from != p->source.start ||
                litryn_text_byte_at(&p->view.records, &cursor, p->logical - 1) != ' ')
            {
                continue;
            }
        }
        deleted_side side = side_of(p, i ? p->last_target : p->first_target,
                                    p->logical + (i ? p->logical_length : 0), i != 0);
        TRY(beside_next(s, p, p->source.start + (i ? p->source.length : 0), &side, &side.beside));
        if (!space && side.beside == LITRYN_DELETED_BESIDE_SPACE && !side.plain)
        {
            TRY(word_start(s, p, text, length, from, side, word));
        }
        hides[i] = space && (blank_beside(&side) || side.beside == LITRYN_DELETED_BESIDE_EDGE);
    }
    return LITRYN_OK;
}

/* By how much `edits` lengthen the source, modulo. */
static size_t longer(const litryn_vector *edits)
{
    const litryn_source_edit *const all = edits->data;
    size_t length = 0;
    for (size_t i = 0; i < edits->length; ++i)
    {
        length += all[i].insert_length - all[i].delete_length;
    }
    return length;
}

/* A space beside `side` that is written in several places, of which the edits write `\\space` for
 * some and leave the others, would show as two: they write none, and the caret `post` stays in the
 * text. */
static litryn_result one_space(const litryn_live_session *s, const native_selection *p,
                               deleted_side *side, litryn_vector *edits,
                               litryn_authored_edit_post_selection *post)
{
    litryn_source_edit *const all = edits->data;
    litryn_text_cursor items = side->items;
    if (side->beside != LITRYN_DELETED_BESIDE_SPACE || side->plain ||
        side->mappings == litryn_evaluated_item_at(&p->view, &items, side->item).mapping_count)
    {
        return LITRYN_OK;
    }
    const litryn_authored_origin whole = space_whole(p, side);
    size_t place = 0; /* By how much the edits before one move it. */
    size_t left = 0;
    for (size_t i = 0; i < edits->length; ++i)
    {
        const size_t atom =
            edit_meets(&all[i], whole, side->after) ? space_atom(&all[i], side->after) : 0;
        if (atom)
        {
            const size_t at =
                all[i].start + place + (side->after ? all[i].insert_length - atom : 0);
            all[i].insert = (const unsigned char *)all[i].insert + (side->after ? 0 : atom);
            all[i].insert_length -= atom;
            post->start -= post->start >= at + atom ? atom
                           : post->start > at       ? post->start - at
                                                    : 0;
        }
        place += all[i].insert_length - all[i].delete_length;
        all[left] = all[i];
        left += all[i].insert_length || all[i].delete_length;
    }
    edits->length = side->edit_count = left;
    bool written = false;
    TRY(space_written(s, p, side, &written));
    side->plain = !written;
    return LITRYN_OK;
}

/* Whether the caret `at` of an Enter over `p` stands at the later paragraph's start, where the last
 * of its edits is made, and not in a table's cell the selection starts in. */
static bool breaks_there(const native_selection *p, const litryn_vector *edits, size_t at)
{
    const litryn_source_edit *const all = edits->data;
    size_t from = 0;
    for (size_t i = 0; i < edits->length && all[i].start <= p->source.start + p->source.length; ++i)
    {
        from = litryn_edits_place(all, i, all[i].start);
    }
    return at >= from;
}

/* Whether the edits of an Enter break the paragraph past the space of `side`, not at the selection:
 * the space stays where it stands. */
static bool breaks_past(const native_selection *p, const deleted_side *side,
                        const litryn_vector *edits)
{
    const litryn_authored_origin whole = space_whole(p, side);
    const litryn_source_edit *const all = edits->data;
    bool past = false;
    for (size_t i = 0; side->plain && i < edits->length; ++i)
    {
        const bool breaks =
            all[i].insert_length && (memchr(all[i].insert, '\n', all[i].insert_length) ||
                                     memchr(all[i].insert, '\r', all[i].insert_length));
        if (breaks && all[i].start <= p->source.start + p->source.length)
        {
            return false;
        }
        past = past || (breaks && all[i].start >= whole.start + whole.length);
    }
    return past;
}

/* A separator standing for the line ends of a comment is on the other side of that
 * comment, next to the word. Keep the line break typed at its edge beside it on that line.
 * These insertions are joined with their intervening source before they are committed. */
static litryn_result break_on_line(const litryn_live_session *s, const native_selection *p,
                                   kept_space *k, size_t side,
                                   litryn_authored_edit_post_selection *post)
{
    if (!k->beyond || p->source.length || k->edits.length != 2)
    {
        return LITRYN_OK;
    }
    litryn_source_edit *const all = k->edits.data;
    const size_t from = all[0].start + all[0].delete_length;
    const size_t to = all[1].start;
    litryn_source_edit *const typed = &all[!side];
    if (typed->delete_length || typed->start != p->source.start || from >= to)
    {
        return LITRYN_OK;
    }
    bool notes = false;
    TRY(litryn_general_edit_comments_only(s->source, s->state.revision, s->syntax, from, to,
                                          &notes));
    if (notes)
    {
        typed->start = side ? to : from;
        post->start -= side ? 0 : to - from;
    }
    return LITRYN_OK;
}

/* What a line break at `p` may change: the body its text is supplied by, a command's own where the
 * command shows it again. A selection that no one body supplies has no such bound, nor has text in
 * a body that is not whole, its closing brace missing. */
static litryn_result typed_interior(const litryn_live_session *s, const native_selection *p,
                                    size_t inside[2])
{
    inside[0] = 0;
    inside[1] = SIZE_MAX;
    if (litryn_live_line_alone(p))
    {
        return LITRYN_OK;
    }
    const litryn_forward_targets *const targets = &p->owner->edits;
    const litryn_evaluated_view *const view = litryn_render_frame_semantics(p->owner->frame);
    const bool range = p->source.length;
    litryn_forward_range_authority supplied;
    litryn_result r =
        range ? litryn_forward_range_authority_get(targets, view, s->source, document_authored(s),
                                                   p->first_target, p->last_target, &supplied)
              : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_forward_typed_interior(
                             targets, view, s->source, s->syntax, document_authored(s),
                             range ? p->first_target : p->target,
                             litryn_native_capture_default_limits().targets, &inside[0], &inside[1])
                       : r;
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* Whether `space` is one that a break at `p` leaves as it is, outside the body `inside`: always at
 * a caret, and for a selection where text of the body stands between, which the edits may write
 * again. */
static litryn_result space_apart(litryn_live_session *s, const native_selection *p, bool after,
                                 litryn_authored_origin space, const size_t inside[2], bool *out)
{
    *out = space.start < inside[0] || space.start + space.length > inside[1];
    if (!*out || !p->source.length)
    {
        return LITRYN_OK;
    }
    deleted_side side = side_of(p, after ? p->last_target : p->first_target,
                                p->logical + (after ? p->logical_length : 0), after);
    TRY(beside_next(s, p, p->source.start + (after ? p->source.length : 0), &side, &side.beside));
    const litryn_authored_origin beside =
        side.item != SIZE_MAX ? space_whole(p, &side) : (litryn_authored_origin){0};
    *out = beside.length && beside.start >= inside[0] && beside.start + beside.length <= inside[1];
    return LITRYN_OK;
}

/* Each space displayed beside a break stays visible at the edge of its line, where what is typed
 * may change it. */
litryn_result litryn_live_break_spaces(litryn_live_session *s, const native_selection *p,
                                       bool before, bool after, litryn_vector *edits,
                                       litryn_authored_edit_post_selection *post)
{
    deleted_side sides[2] = {side_of(p, p->first_target, p->logical, false),
                             side_of(p, p->last_target, p->logical + p->logical_length, true)};
    size_t inside[2];
    litryn_result r = typed_interior(s, p, inside);
    r = r == LITRYN_OK && before ? side_read(s, p, edits, &sides[0]) : r;
    r = r == LITRYN_OK && after ? side_read(s, p, edits, &sides[1]) : r;
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        if (sides[i].plain)
        {
            bool apart = false;
            r = space_apart(s, p, i != 0, space_whole(p, &sides[i]), inside, &apart);
            sides[i].plain = !apart;
        }
    }
    sides[1].plain = sides[1].plain && !breaks_past(p, &sides[1], edits);
    for (size_t i = 2; r == LITRYN_OK && i-- > 0;)
    {
        if (sides[i].item == SIZE_MAX)
        {
            continue;
        }
        kept_space k = {.length = 0};
        r = one_space(s, p, &sides[i], edits, post);
        r = r == LITRYN_OK ? litryn_vector_init(&k.edits, s->allocator, sizeof(litryn_source_edit),
                                                _Alignof(litryn_source_edit))
                           : r;
        r = r == LITRYN_OK ? litryn_vector_append(&k.edits, edits->data, edits->length) : r;
        for (size_t turn = 0; r == LITRYN_OK && sides[i].plain && !k.length && turn < 2; ++turn)
        {
            r = space_kept(s, p, &sides[i], turn != 0, &k);
        }
        r = r == LITRYN_OK && k.length && !s->breaking ? break_on_line(s, p, &k, i, post) : r;
        if (r == LITRYN_OK && k.length)
        {
            /* The caret is at the later paragraph's start, before a space there, or on a line of
             * its own before that. */
            const bool there = breaks_there(p, edits, post->start);
            post->start += i ? 0 : longer(&k.edits) - longer(edits);
            if (i && there && post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT)
            {
                post->start = k.at;
                post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            }
            litryn_vector_clear(edits);
            r = litryn_vector_append(edits, k.edits.data, k.edits.length);
        }
        litryn_vector_destroy(&k.edits);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&sides[i].opened);
        litryn_vector_destroy(&sides[i].closed);
    }
    return r;
}

litryn_result litryn_live_beside_kept(litryn_live_session *s, const native_selection *p,
                                      litryn_vector *edits,
                                      litryn_authored_edit_post_selection *post)
{
    if (s->keying)
    {
        TRY(spaces_kept(s, p, edits, post));
    }
    else if (s->breaking && p->source.length)
    {
        TRY(litryn_live_break_spaces(s, p, true, true, edits, post));
    }
    return litryn_general_edit_hyphens(s->source, s->state.revision, s->syntax, edits, &post->start,
                                       1);
}
