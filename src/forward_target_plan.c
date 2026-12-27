#include "forward_target_internal.h"

/* The displayed Text of an authority ending at source byte `at` (`before`) or starting there,
 * SIZE_MAX for none: one showing nothing (an edge space layout suppresses) is no text to type
 * in. */
static size_t text_beside(const litryn_forward_targets *t, const litryn_authored_result *authored,
                          size_t authority, size_t at, bool before)
{
    const size_t count = litryn_forward_target_count(t);
    size_t hint = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_forward_target target = litryn_forward_target_at(t, &hint, i);
        litryn_authored_origin whole;
        if (target.kind == LITRYN_FORWARD_TARGET_TEXT && target.authority == authority &&
            !target.scoped && target.logical_length &&
            litryn_edit_node_whole(authored, target.owner, &whole) == LITRYN_OK &&
            !whole.source_entry && (before ? whole.start + whole.length : whole.start) == at)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* What is typed at a target's caret, as litryn_forward_target_plan plans it but for the comments
 * beside it. */
static litryn_result
target_plan(litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
            const litryn_source *source, const litryn_syntax_tree *syntax,
            const litryn_authored_result *authored, size_t id,
            litryn_authored_edit_selection selection, litryn_authored_edit_line_ending ending,
            const void *bytes, size_t length, litryn_forward_limits limits,
            litryn_authored_text_edit_plan **plan, litryn_authored_edit_disposition *disposition,
            litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *work)
{
    if (!t || t->view != view || !plan || !disposition || !capability ||
        id >= litryn_forward_target_count(t) || selection.length || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    litryn_result s = litryn_evaluated_get(view, &v);
    s = s == LITRYN_OK ? litryn_forward_association(&v, source, authored) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_forward_target target = litryn_forward_target_at(t, NULL, id);
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT && !target.logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle content;
    s = litryn_visual_authority_content(t, &v, authored, target.authority, &content);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_authored_content_scope scope = {.records = limits.planner_records,
                                           .bytes = limits.planner_bytes};
    if (target.kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        /* An inline object's stops (LANGUAGE §5) are its construct's ends: typed text is its
         * neighbouring Text's, at the same byte, and with none displayed beside that end (an object
         * last or first in its paragraph, or beside another object or a scope) a Text of its own
         * there. */
        const size_t start = target.marker_origin.start;
        const bool after = selection.start == start + target.marker_origin.length;
        if (selection.start != start && !after)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t text = text_beside(t, authored, target.authority, selection.start, !after);
        if (text == SIZE_MAX)
        {
            litryn_authored_text_edit_request r =
                litryn_forward_edit_request(&v, source, syntax, authored, target.owner);
            r.replacement = bytes;
            r.replacement_length = length;
            r.selection = selection;
            r.line_ending = ending;
            scope.content = target.scoped ? target.scope : content;
            return litryn_authored_anchored_type_plan(a, &r, scope, plan, disposition, capability,
                                                      work);
        }
        selection.start_affinity = selection.end_affinity =
            after ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        target = litryn_forward_target_at(t, NULL, text);
    }
    scope.content = target.scoped ? target.scope /* A collected note's body, planned on its own. */
                                  : content;
    if (target.kind == LITRYN_FORWARD_TARGET_BLANKLINE)
    {
        /* Planned in the Content its target was proved in: the \block's body that holds it. */
        litryn_authored_edit_measurement lookup = {0};
        s = litryn_forward_block_content(source, authored, scope.content, target.marker_origin,
                                         &scope.content, &scope.bare, &lookup);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    else if (target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        /* The empty Content itself: the story's own, the empty body of its \block wrapper, or of a
         * table's written \cell (LANGUAGE §8), whose gap the target was proved with. */
        scope.content = target.owner;
    }
    litryn_authored_text_edit_request r =
        litryn_forward_edit_request(&v, source, syntax, authored, target.owner);
    r.replacement = bytes;
    r.replacement_length = length;
    r.selection = selection;
    r.line_ending = ending;
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT)
    {
        return litryn_authored_content_text_plan_create(a, &r, scope, plan, disposition, capability,
                                                        work);
    }
    r.target_kind = target.kind == LITRYN_FORWARD_TARGET_BLANKLINE
                        ? LITRYN_AUTHORED_EDIT_BLANKLINE
                        : LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    /* The objects its publication realized near the caret (an artwork's use among them). */
    const litryn_forward_nearby near = {.targets = t, .at = id};
    scope.realized = r.realized = litryn_forward_realized(&near);
    return litryn_authored_content_place_plan_create(a, &r, scope, plan, disposition, capability,
                                                     work);
}

litryn_result litryn_forward_target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work)
{
    litryn_result s = target_plan(a, t, view, source, syntax, authored, id, selection, ending,
                                  bytes, length, limits, plan, disposition, capability, work);
    if (s != LITRYN_OK || !*plan || *disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        return s;
    }
    bool kept = true;
    s = litryn_authored_plan_keeps_comments(*plan, source, syntax, selection, &kept);
    if (s == LITRYN_OK && !kept)
    {
        litryn_authored_text_edit_plan_destroy(*plan);
        *plan = NULL;
        *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
    }
    return s;
}

litryn_result litryn_forward_range_authority_get(const litryn_forward_targets *targets,
                                                 const litryn_evaluated_view *view,
                                                 const litryn_source *source,
                                                 const litryn_authored_result *authored,
                                                 size_t first, size_t last,
                                                 litryn_forward_range_authority *out)
{
    if (!targets || targets->view != view || !out ||
        first >= litryn_forward_target_count(targets) ||
        last >= litryn_forward_target_count(targets))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot snapshot;
    litryn_result status = litryn_evaluated_get(view, &snapshot);
    if (status == LITRYN_OK)
    {
        status = litryn_forward_association(&snapshot, source, authored);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_forward_target ends[2] = {litryn_forward_target_at(targets, NULL, first),
                                           litryn_forward_target_at(targets, NULL, last)};
    const litryn_forward_target *t = ends;
    first = 0;
    last = 1;
    /* An inline object's ends (LANGUAGE §5) are a range's too. */
    const bool first_kind = t[first].kind == LITRYN_FORWARD_TARGET_TEXT ||
                            t[first].kind == LITRYN_FORWARD_TARGET_OBJECT;
    const bool last_kind =
        t[last].kind == LITRYN_FORWARD_TARGET_TEXT || t[last].kind == LITRYN_FORWARD_TARGET_OBJECT;
    if (!first_kind || !last_kind || !t[first].logical_length || !t[last].logical_length ||
        t[first].authority != t[last].authority || t[first].scoped != t[last].scoped ||
        (t[first].scoped && !litryn_authored_handle_equal(t[first].scope, t[last].scope)))
    {
        /* Ends in two endnotes, or one in a note and one in the text, are no one range: the note
         * bodies are set where \\endnotes stands, apart from the paragraphs between in source. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle content;
    status =
        litryn_visual_authority_content(targets, &snapshot, authored, t[first].authority, &content);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (t[first].scoped)
    {
        content = t[first].scope;
    }
    *out = (litryn_forward_range_authority){
        t[first].authority, content, {t[first].owner, t[last].owner}};
    return LITRYN_OK;
}

litryn_result litryn_forward_text_piece(const litryn_evaluated_snapshot *s,
                                        const litryn_forward_targets *t, size_t at, size_t end,
                                        size_t *visits, size_t limit, size_t *target,
                                        size_t *piece_end)
{
    *target = SIZE_MAX;
    *piece_end = at;
    if (!s || !t || at >= end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t hint = 0;
    litryn_text_cursor item_at = {0};
    size_t probes = 0;
    litryn_text_cursor mapped = {0};
    size_t covered = at;
    size_t held = SIZE_MAX;
    const size_t first = litryn_text_item_search(&s->records, &item_at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                                 at, SIZE_MAX, &probes);
    if (probes > limit - *visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *visits += probes;
    bool done = false;
    for (size_t i = first; !done && i < s->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &item_at, i);
        if (item.logical_start >= end)
        {
            break;
        }
        for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
        {
            if (*visits == limit)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++*visits;
            const litryn_text_mapping m = litryn_text_mapping_at(&s->records, &mapped, j);
            if (!m.logical_length || m.logical_start >= end ||
                m.logical_start + m.logical_length <= covered)
            {
                continue;
            }
            const size_t owner = litryn_forward_mapping_target(t, &hint, j);
            if (m.logical_start > covered || owner == SIZE_MAX ||
                owner >= litryn_forward_target_count(t) ||
                litryn_forward_target_at(t, &hint, owner).kind != LITRYN_FORWARD_TARGET_TEXT ||
                (held != SIZE_MAX && owner != held))
            {
                done = true;
                break;
            }
            held = owner;
            covered =
                m.logical_start + m.logical_length < end ? m.logical_start + m.logical_length : end;
            if (covered == end)
            {
                done = true;
                break;
            }
        }
    }
    if (held != SIZE_MAX && covered > at)
    {
        *target = held;
        *piece_end = covered;
    }
    return LITRYN_OK;
}
