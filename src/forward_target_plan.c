#include "edit_general.h"
#include "forward_target_internal.h"

static litryn_result current_view(const litryn_forward_targets *targets,
                                  const litryn_evaluated_view *view, const litryn_source *source,
                                  const litryn_authored_result *authored, size_t first, size_t last,
                                  litryn_evaluated_snapshot *snapshot)
{
    if (!targets || targets->view != view || !snapshot ||
        first >= litryn_forward_target_count(targets) ||
        last >= litryn_forward_target_count(targets))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_evaluated_get(view, snapshot);
    if (status == LITRYN_OK)
    {
        status = litryn_forward_association(snapshot, source, authored);
    }
    return status;
}

litryn_result litryn_forward_typed_interior(const litryn_forward_targets *targets,
                                            const litryn_evaluated_view *view,
                                            const litryn_source *source,
                                            const litryn_syntax_tree *syntax,
                                            const litryn_authored_result *authored, size_t id,
                                            litryn_forward_limits limits, size_t *out_start,
                                            size_t *out_end)
{
    if (!syntax || !out_start || !out_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot snapshot;
    litryn_result status = current_view(targets, view, source, authored, id, id, &snapshot);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_forward_target target = litryn_forward_target_at(targets, NULL, id);
    if (target.kind != LITRYN_FORWARD_TARGET_OBJECT &&
        (target.kind != LITRYN_FORWARD_TARGET_TEXT || !target.logical_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle content;
    status =
        litryn_visual_authority_content(targets, &snapshot, authored, target.authority, &content);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* An object in a collected note has the same note owner as the text
     * beside it. Its stops do not need a prose query during capture. */
    if (target.kind == LITRYN_FORWARD_TARGET_OBJECT && !target.scoped &&
        target.authority == snapshot.forward_count && litryn_forward_target_note(targets, id))
    {
        litryn_text_cursor made = {0};
        size_t visits = 0;
        const size_t mapping = litryn_forward_target_mapping(targets, id);
        if (mapping >= snapshot.mapping_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t occurrence =
            litryn_text_mapping_at(&snapshot.records, &made, mapping).owner.occurrence;
        status = litryn_forward_note_scope(&snapshot, &made, authored, occurrence, &visits,
                                           limits.visits, &content);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(content))
        {
            return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_authored_content_scope scope = {.content = target.scoped ? target.scope : content,
                                                 .records = limits.planner_records,
                                                 .bytes = limits.planner_bytes};
    const litryn_authored_text_edit_request request =
        litryn_forward_edit_request(&snapshot, source, syntax, authored, target.owner);
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability cap = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t start;
    size_t end;
    bool held = false;
    status = litryn_edit_content_interior(&request, scope, true, &start, &end, &work, &cap);
    if (status == LITRYN_OK && cap == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_scoped_owner(&request, scope, &work, &held);
    }
    if (status != LITRYN_OK || !held)
    {
        return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_start = start;
    *out_end = end;
    return LITRYN_OK;
}

/* Whether the edits write the body of `group` in braces: the first takes its whole opener and
 * begins with a brace, the last takes its whole closer and ends with one. */
static bool opens_group(const litryn_prose_group *group, const litryn_source_edit *edits,
                        size_t count, size_t body, size_t body_end)
{
    const litryn_source_edit *const first = &edits[0];
    const litryn_source_edit *const last = &edits[count - 1];
    const size_t until = group->end - body_end;
    return group->start < body && body_end < group->end && first->start == group->start &&
           first->delete_length >= body - group->start && first->insert && first->insert_length &&
           *(const unsigned char *)first->insert == '{' && last->start <= body_end &&
           last->delete_length >= until && last->start == group->end - last->delete_length &&
           last->insert && last->insert_length >= (count == 1 ? 2 : 1) &&
           ((const unsigned char *)last->insert)[last->insert_length - 1] == '}';
}

litryn_result litryn_forward_typed_edits(const litryn_forward_targets *targets,
                                         const litryn_evaluated_view *view,
                                         const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const litryn_authored_result *authored, size_t id,
                                         litryn_forward_limits limits,
                                         const litryn_source_edit *edits, size_t count)
{
    if (!edits || !count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX / sizeof(*edits))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t start;
    size_t end;
    const litryn_result status = litryn_forward_typed_interior(targets, view, source, syntax,
                                                               authored, id, limits, &start, &end);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (edits->start < start)
    {
        /* A body written as a literal group takes no markup: typing there writes it in braces. */
        litryn_prose_group group;
        bool literal;
        const litryn_result found = litryn_general_edit_prose_group(
            source, litryn_source_revision(source), syntax, start, &group, &literal);
        if (found != LITRYN_OK || !literal || !opens_group(&group, edits, count, start, end))
        {
            return found != LITRYN_OK ? found : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        start = group.start;
        end = group.end;
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit e = edits[i];
        if (e.start < start || e.start > end || e.delete_length > end - e.start ||
            (i && e.start == edits[i - 1].start) || (!e.insert && e.insert_length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        start = e.start + e.delete_length;
    }
    return LITRYN_OK;
}

litryn_result litryn_forward_range_authority_get(const litryn_forward_targets *targets,
                                                 const litryn_evaluated_view *view,
                                                 const litryn_source *source,
                                                 const litryn_authored_result *authored,
                                                 size_t first, size_t last,
                                                 litryn_forward_range_authority *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot snapshot;
    litryn_result status = current_view(targets, view, source, authored, first, last, &snapshot);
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
    litryn_forward_cursor hint = {0};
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
