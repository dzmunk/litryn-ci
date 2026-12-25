#include "forward_target_internal.h"

/* The target beside source byte `at` of an authority: an inline object's (LANGUAGE §5) ending
 * there (`before`) or starting there, or a displayed Text's. SIZE_MAX for none. */
static size_t target_beside(const litryn_forward_targets *t, const litryn_authored_result *authored,
                            size_t authority, size_t at, bool before,
                            litryn_forward_target_kind kind)
{
    const size_t count = litryn_forward_target_count(t);
    size_t hint = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_forward_target target = litryn_forward_target_at(t, &hint, i);
        /* A Text showing nothing (an edge space layout suppresses) is no neighbour to type in. */
        if (target.kind != kind || target.authority != authority || target.scoped ||
            (kind == LITRYN_FORWARD_TARGET_TEXT && !target.logical_length))
        {
            continue;
        }
        litryn_authored_origin whole = target.marker_origin;
        if (kind == LITRYN_FORWARD_TARGET_TEXT &&
            litryn_edit_node_whole(authored, target.owner, &whole) != LITRYN_OK)
        {
            continue;
        }
        if (!whole.source_entry && (before ? whole.start + whole.length : whole.start) == at)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* An inline object's deletion (LANGUAGE §5): the anchored planner over its whole construct. */
static litryn_result
object_delete(litryn_allocator a, litryn_authored_text_edit_request r,
              litryn_authored_handle content, const litryn_forward_target *object,
              litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
              litryn_authored_edit_disposition *disposition,
              litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *work)
{
    r.target = object->owner;
    /* Its realized item is one object of its line. */
    r.realized =
        (litryn_authored_realized){.object = litryn_forward_realized_object, .context = object};
    r.replacement = NULL;
    r.replacement_length = 0;
    r.selection = (litryn_authored_edit_selection){.start = object->marker_origin.start,
                                                   .length = object->marker_origin.length};
    bool applies = false;
    litryn_authored_edit_measurement measured = {0};
    litryn_result s = litryn_authored_anchored_delete_plan(
        a, &r,
        (litryn_authored_content_scope){
            .content = content, .records = limits.planner_records, .bytes = limits.planner_bytes},
        &applies, plan, disposition, capability, &measured);
    if (s == LITRYN_OK && !applies)
    {
        *plan = NULL;
        *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    }
    if (s == LITRYN_OK && work)
    {
        *work = measured;
    }
    return s;
}

static litryn_result target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work, bool block_scope);

litryn_result litryn_forward_comments_kept(const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_authored_text_edit_plan **plan,
                                           litryn_authored_edit_disposition *disposition,
                                           litryn_authored_edit_capability *capability)
{
    if (!*plan || *disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        return LITRYN_OK;
    }
    bool kept = true;
    const litryn_result s = litryn_authored_plan_keeps_comments(*plan, source, syntax, &kept);
    if (s == LITRYN_OK && !kept)
    {
        litryn_authored_text_edit_plan_destroy(*plan);
        *plan = NULL;
        *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
    }
    return s;
}

litryn_result litryn_forward_target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work)
{
    litryn_result s =
        target_plan(a, t, view, source, syntax, authored, id, selection, action, ending, bytes,
                    length, limits, plan, disposition, capability, work, false);
    /* Backspace or Delete on an empty paragraph's marker in a \\block's body that the story's
     * Content refuses (its neighbour another marker, or none): planned in the block's body, as
     * typing there is. */
    if (s == LITRYN_OK && *disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
        (action == 2 || action == 3) && id < litryn_forward_target_count(t) &&
        litryn_forward_target_at(t, NULL, id).kind == LITRYN_FORWARD_TARGET_BLANKLINE)
    {
        litryn_authored_text_edit_plan_destroy(*plan);
        *plan = NULL;
        s = target_plan(a, t, view, source, syntax, authored, id, selection, action, ending, bytes,
                        length, limits, plan, disposition, capability, work, true);
    }
    return s == LITRYN_OK
               ? litryn_forward_comments_kept(source, syntax, plan, disposition, capability)
               : s;
}

static litryn_result target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work, bool block_scope)
{
    if (!t || t->view != view || !plan || !disposition || !capability ||
        id >= litryn_forward_target_count(t) || action > 3 ||
        (action && (length || (action != 1 && selection.length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    litryn_result s = litryn_evaluated_get(view, &v);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_forward_association(&v, source, authored);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_forward_target target = litryn_forward_target_at(t, NULL, id);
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
    if (target.scoped)
    {
        content = target.scope; /* A collected note's body, planned on its own. */
    }
    if (target.kind == LITRYN_FORWARD_TARGET_BLANKLINE && (action <= 1 || block_scope))
    {
        /* Typing is planned in the Content its target was proved in: the \block's body that holds
         * it. Backspace and Delete stay in the story's Content, whose join planner reaches into
         * the \block itself (paragraph_join_in_block). */
        litryn_authored_edit_measurement lookup = {0};
        s = litryn_forward_block_content(source, authored, content, target.marker_origin, &content,
                                         &lookup);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    litryn_authored_text_edit_request r =
        litryn_forward_edit_request(&v, source, syntax, authored, target.owner);
    r.replacement = bytes;
    r.replacement_length = length;
    r.selection = selection;
    r.line_ending = ending;
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT && selection.length && action <= 1 &&
        (action || length))
    {
        /* Typing or Enter over only the space a comment line's line endings read as
         * (EDITING "Comment lines in text"): typed text joins the words as typed between
         * them, the comment lines moved aside as its deletion moves them; Enter is Enter at the
         * space's start, the space read as nothing at its paragraph's end. */
        litryn_edit_comment_cover cover;
        litryn_authored_edit_measurement measured = {0};
        s = litryn_edit_comment_cover_of(source, v.identity.revision, syntax, selection.start,
                                         selection.start + selection.length, true, &cover,
                                         &measured);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (cover == LITRYN_EDIT_COMMENTS_SPACE && action)
        {
            selection.length = 0;
            selection.start_affinity = selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
            return target_plan(a, t, view, source, syntax, authored, id, selection, action, ending,
                               bytes, length, limits, plan, disposition, capability, work,
                               block_scope);
        }
        if (cover == LITRYN_EDIT_COMMENTS_SPACE)
        {
            s = litryn_authored_comment_space_plan(
                a, &r,
                &(litryn_authored_content_scope){.content = content,
                                                 .records = limits.planner_records,
                                                 .bytes = limits.planner_bytes},
                plan, disposition, capability, work);
            if (s == LITRYN_OK && work)
            {
                s = litryn_edit_include_edit_measurement(work, measured);
            }
            return s;
        }
    }
    if (target.kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        /* An inline object's stops (LANGUAGE §5) are its construct's ends. Backspace after it
         * or Delete before it removes it; any other edit there is its neighbouring Text's, at
         * the same byte. With no displayed Text beside that end (an object last or first in its
         * paragraph, or beside another object or a scope), typed text is written there, a Text of
         * its own, Enter where that end is its paragraph's writes a paragraph after or before it,
         * and Backspace before an object starting its paragraph or Delete after one ending it (a
         * join from an object's edge) joins that paragraph to its neighbour. */
        const size_t start = target.marker_origin.start;
        const size_t end = start + target.marker_origin.length;
        if (selection.length || (selection.start != start && selection.start != end))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool after = selection.start == end;
        if ((action == 2 && after) || (action == 3 && !after))
        {
            return object_delete(a, r, content, &target, limits, plan, disposition, capability,
                                 work);
        }
        const size_t text = target_beside(t, authored, target.authority, selection.start, !after,
                                          LITRYN_FORWARD_TARGET_TEXT);
        if (text == SIZE_MAX && !action && length)
        {
            return litryn_authored_anchored_type_plan(
                a, &r,
                (litryn_authored_content_scope){.content = content,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                plan, disposition, capability, work);
        }
        if (text == SIZE_MAX && action == 1)
        {
            /* Enter where the object ends or starts its paragraph: a paragraph after or before. */
            bool applies = false;
            litryn_authored_text_edit_request edge = r;
            edge.realized = (litryn_authored_realized){.object = litryn_forward_realized_object,
                                                       .context = &target};
            const litryn_result entered = litryn_authored_anchored_enter_plan(
                a, &edge,
                (litryn_authored_content_scope){.content = content,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                &applies, plan, disposition, capability, work);
            if (entered != LITRYN_OK || applies)
            {
                return entered;
            }
        }
        if (text == SIZE_MAX && action >= 2)
        {
            /* Backspace before the object starting its paragraph, or Delete after one ending
             * it: the paragraph joins its neighbour there. */
            bool applies = false;
            const litryn_forward_nearby near = {.targets = t, .at = id};
            litryn_authored_text_edit_request edge = r;
            edge.realized = litryn_forward_realized(&near);
            const litryn_authored_content_scope edge_scope = {.content = content,
                                                              .records = limits.planner_records,
                                                              .bytes = limits.planner_bytes,
                                                              .realized = edge.realized};
            litryn_result joined = litryn_authored_anchored_join_plan(
                a, &edge, edge_scope, &applies, plan, disposition, capability, work);
            if (joined != LITRYN_OK || applies)
            {
                return joined;
            }
            /* In a \block's body: the flow's join, the object at its seam. */
            joined = litryn_authored_flow_join_plan(a, &edge, edge_scope, action == 2, &applies,
                                                    plan, disposition, capability, work);
            if (joined != LITRYN_OK || applies)
            {
                return joined;
            }
        }
        if (text == SIZE_MAX)
        {
            *plan = NULL;
            *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            if (work)
            {
                *work = (litryn_authored_edit_measurement){0};
            }
            return LITRYN_OK;
        }
        selection.start_affinity = selection.end_affinity =
            after ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        return litryn_forward_target_plan(a, t, view, source, syntax, authored, text, selection,
                                          action, ending, bytes, length, limits, plan, disposition,
                                          capability, work);
    }
    if (target.kind == LITRYN_FORWARD_TARGET_TEXT && (action == 2 || action == 3) &&
        !selection.length)
    {
        /* Backspace at a Text's start after an inline object, or Delete at its end before one. */
        const size_t object = target_beside(t, authored, target.authority, selection.start,
                                            action == 2, LITRYN_FORWARD_TARGET_OBJECT);
        if (object != SIZE_MAX)
        {
            const litryn_forward_target beside = litryn_forward_target_at(t, NULL, object);
            return object_delete(a, r, content, &beside, limits, plan, disposition, capability,
                                 work);
        }
    }
    if (target.kind != LITRYN_FORWARD_TARGET_TEXT)
    {
        r.target_kind = target.kind == LITRYN_FORWARD_TARGET_GAP ||
                                target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY
                            ? LITRYN_AUTHORED_EDIT_PARAGRAPH_START
                            : LITRYN_AUTHORED_EDIT_BLANKLINE;
        if (selection.length || (!action && !length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (action || target.kind != LITRYN_FORWARD_TARGET_TEXT)
    {
        litryn_authored_text_edit_plan *prepared = NULL;
        litryn_authored_edit_disposition outcome;
        litryn_authored_edit_capability admitted;
        litryn_authored_edit_measurement measured;
        /* An empty Content's caret line plans in that Content: the story's own, the empty body of
         * its \block wrapper, or of a table's written \cell (LANGUAGE §8), whose gap the target
         * was proved with. */
        const litryn_authored_handle scope =
            target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY ? target.owner : content;
        /* The objects its publication realized near the caret (an artwork's use among them). */
        const litryn_forward_nearby near = {.targets = t, .at = id};
        r.realized = litryn_forward_realized(&near);
        if (action == 1 && !target.scoped)
        {
            /* Enter in a heading's or an item's own text, or on an empty item's caret line. */
            bool applies = false;
            s = litryn_authored_container_break_plan(
                a, &r,
                (litryn_authored_content_scope){.content = scope,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                ending, &applies, &prepared, &outcome, &admitted, &measured);
            if (s != LITRYN_OK || applies)
            {
                if (s != LITRYN_OK)
                {
                    litryn_authored_text_edit_plan_destroy(prepared);
                    return s;
                }
                *plan = prepared;
                *disposition = outcome;
                *capability = admitted;
                if (work)
                {
                    *work = measured;
                }
                return LITRYN_OK;
            }
        }
        if ((action == 2 || action == 3) && !target.scoped)
        {
            /* Backspace or Delete where Enter split a heading or an item, or on an empty item's
             * caret line. */
            bool applies = false;
            s = litryn_authored_container_join_plan(
                a, &r,
                (litryn_authored_content_scope){.content = scope,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                ending, action == 3, &applies, &prepared, &outcome, &admitted, &measured);
            if (s != LITRYN_OK || applies)
            {
                if (s != LITRYN_OK)
                {
                    litryn_authored_text_edit_plan_destroy(prepared);
                    return s;
                }
                *plan = prepared;
                *disposition = outcome;
                *capability = admitted;
                if (work)
                {
                    *work = measured;
                }
                return LITRYN_OK;
            }
        }
        s = litryn_authored_content_structure_plan_create(
            a, &r,
            (litryn_authored_content_scope){.content = scope,
                                            .records = limits.planner_records,
                                            .bytes = limits.planner_bytes,
                                            .realized = r.realized},
            action ? (litryn_authored_content_action)(action - 1) : LITRYN_AUTHORED_CONTENT_REPLACE,
            &prepared, &outcome, &admitted, &measured);
        if (s != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(prepared);
            return s;
        }
        if (outcome == LITRYN_AUTHORED_EDIT_UNSUPPORTED && (action == 2 || action == 3) &&
            target.kind == LITRYN_FORWARD_TARGET_TEXT && !target.scoped)
        {
            /* Backspace or Delete across a \\block's or \\quote's edge. */
            bool applies = false;
            litryn_authored_text_edit_plan *joined = NULL;
            litryn_authored_edit_disposition joined_outcome;
            litryn_authored_edit_capability joined_admitted;
            litryn_authored_edit_measurement joined_measured;
            s = litryn_authored_block_join_plan(
                a, &r,
                (litryn_authored_content_scope){.content = scope,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                ending, action == 3, &applies, &joined, &joined_outcome, &joined_admitted,
                &joined_measured);
            if (s != LITRYN_OK)
            {
                litryn_authored_text_edit_plan_destroy(prepared);
                return s;
            }
            if (applies)
            {
                litryn_authored_text_edit_plan_destroy(prepared);
                prepared = joined;
                outcome = joined_outcome;
                admitted = joined_admitted;
                measured = joined_measured;
            }
        }
        *plan = prepared;
        *disposition = outcome;
        *capability = admitted;
        if (work)
        {
            *work = measured;
        }
        return LITRYN_OK;
    }
    return litryn_authored_content_text_plan_create(
        a, &r,
        (litryn_authored_content_scope){
            .content = content, .records = limits.planner_records, .bytes = limits.planner_bytes},
        plan, disposition, capability, work);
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
    /* An inline object's ends (LANGUAGE §5) are a range's too: the anchored planner's. */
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

litryn_result litryn_forward_text_pieces(const litryn_evaluated_snapshot *s,
                                         const litryn_forward_targets *t, size_t start, size_t end,
                                         size_t *visits, size_t limit, size_t *count)
{
    *count = 0;
    size_t n = 0;
    size_t last = SIZE_MAX;
    for (size_t at = start; at < end;)
    {
        size_t target;
        size_t piece_end;
        const litryn_result r =
            litryn_forward_text_piece(s, t, at, end, visits, limit, &target, &piece_end);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (target == SIZE_MAX || (last != SIZE_MAX && target <= last))
        {
            return LITRYN_OK;
        }
        last = target;
        at = piece_end;
        ++n;
    }
    *count = n >= 2 ? n : 0;
    return LITRYN_OK;
}
