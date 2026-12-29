#include "edit_general.h"
#include "forward_target_internal.h"

#define TRY(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* The body Content of the collected note whose text an occurrence is in, else null. A mark has
 * no descendants, so a note among the ancestors is a collected one. */
litryn_result litryn_forward_note_scope(const litryn_evaluated_snapshot *v,
                                        litryn_text_cursor *made,
                                        const litryn_authored_result *authored, size_t occurrence,
                                        size_t *visits, size_t cap, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_content_occurrence_node o;
    for (size_t at = occurrence; at < v->occurrence_count; at = o.parent)
    {
        TRY(litryn_forward_charge(visits, 1, cap));
        o = litryn_content_occurrence_node_at(v->records.chunks, made, at);
        if (o.parent != SIZE_MAX && o.parent >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Parents precede their children. */
        }
        if (o.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(o.authored))
        {
            continue;
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(authored, o.authored, &info));
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            continue;
        }
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(authored, o.authored, &construct));
        if (!litryn_authored_core_note(construct.core_form))
        {
            continue;
        }
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(authored, o.authored, i, &entry));
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                *out = entry.target;
                return LITRYN_OK;
            }
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result litryn_forward_charge_query(const litryn_forward_answering *c,
                                          litryn_forward_targets *t,
                                          const litryn_authored_edit_measurement *work)
{
    TRY(litryn_forward_charge(&t->visits, work->authored_records_inspected, c->limits.visits));
    TRY(litryn_forward_charge(&t->visits, work->syntax_records_inspected, c->limits.visits));
    TRY(litryn_forward_charge(&t->planner_records, work->authored_records_inspected, SIZE_MAX));
    TRY(litryn_forward_charge(&t->planner_records, work->syntax_records_inspected, SIZE_MAX));
    return litryn_forward_charge(&t->planner_bytes, work->context_bytes_inspected, SIZE_MAX);
}

size_t litryn_forward_authority_of(const litryn_forward_answering *c, litryn_content_cursor *made,
                                   litryn_content_placement placed)
{
    if (placed.forward == SIZE_MAX)
    {
        return c->direct && placed.component == SIZE_MAX ? c->v->forward_count : SIZE_MAX;
    }
    return litryn_content_forward_at(c->v->records.chunks, made, placed.forward).repeated
               ? SIZE_MAX
               : placed.forward;
}

/* Prove the current authored owner and the exact spelling of the marker before asking
 * where the general edit can write. A retained marker needs the same owner and spelling. */
litryn_result litryn_forward_empty_place(const litryn_forward_answering *c,
                                         litryn_forward_targets *t, litryn_authored_handle content,
                                         litryn_forward_target *target, bool *found)
{
    *found = false;
    const bool marker = target->kind == LITRYN_FORWARD_TARGET_BLANKLINE;
    const litryn_authored_text_edit_request r =
        litryn_forward_edit_request(c->v, c->source, c->syntax, c->authored, target->owner);
    litryn_authored_edit_measurement work = {0};
    litryn_authored_content_scope scope = {.content = marker ? content : target->owner,
                                           .bytes = c->limits.planner_bytes};
    TRY(litryn_forward_query_records(c, t, &scope.records));
    litryn_authored_edit_capability cap = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t start = 0;
    size_t end = 0;
    TRY(litryn_edit_content_interior(&r, scope, marker, &start, &end, &work, &cap));
    bool held = false;
    if (cap == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* An empty block owns its insertion point. Its containing story or forwarded
         * argument must still own that block. */
        scope.content = content;
        TRY(litryn_edit_scoped_owner(&r, scope, &work, &held));
    }
    if (held && marker)
    {
        TRY(litryn_forward_charge(&work.authored_records_inspected, 3, scope.records));
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(c->authored, target->owner, &info));
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_authored_origin whole;
        TRY(litryn_edit_node_whole(c->authored, target->owner, &whole));
        if (!litryn_authored_origin_same(whole, target->marker_origin))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(c->authored, target->owner, &construct));
        /* A break takes its options with it. A blank marker takes none. */
        held = construct.complete && !info.flags && !info.issue_count && !info.child_count &&
               ((construct.core_form == LITRYN_AUTHORED_CORE_BLANKLINE && !info.entry_count) ||
                construct.core_form == LITRYN_AUTHORED_CORE_BREAK) &&
               !whole.source_entry && whole.length && whole.start >= start && whole.start <= end &&
               whole.length <= end - whole.start;
        start = whole.start;
        end = start + whole.length;
    }
    if (held)
    {
        litryn_general_reads reads = {
            .records = scope.records, .bytes = scope.bytes, .work = &work};
        size_t line = 0;
        TRY(litryn_general_edit_empty_stop(c->source, r.expected_revision, c->syntax, start,
                                           marker ? end : start, &line, found, &reads));
        if (*found && !marker)
        {
            *found = line >= start && line <= end;
            target->gap_position = line;
            if (target->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY)
            {
                target->marker_origin =
                    (litryn_authored_origin){.start = line, .role = LITRYN_AUTHORED_ORIGIN_WHOLE};
            }
        }
    }
    return litryn_forward_charge_query(c, t, &work);
}

litryn_result litryn_forward_capture_paragraph(litryn_forward_answering *c,
                                               litryn_forward_targets *t,
                                               const litryn_text_paragraph *p,
                                               litryn_content_cursor *made, litryn_vector *out)
{
    const litryn_evaluated_snapshot *v = c->v;
    const size_t occurrence = p->identity.occurrence;
    if (occurrence >= v->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t authority =
        litryn_forward_authority_of(c, made, litryn_evaluated_placement_at(v, made, occurrence));
    if (authority == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const bool empty = p->record->transient && !p->marker_origin.length;
    litryn_forward_target target = {.authority = authority,
                                    .forwarded = authority < v->forward_count,
                                    .logical_start = p->logical_start + p->logical_length,
                                    .owner = p->owner,
                                    .kind = empty ? LITRYN_FORWARD_TARGET_EMPTY_STORY
                                                  : LITRYN_FORWARD_TARGET_BLANKLINE,
                                    .gap_position = SIZE_MAX,
                                    .marker_origin = p->marker_origin};
    litryn_authored_handle content;
    TRY(litryn_forward_capture_content(c, t, authority, &content));
    TRY(litryn_forward_note_scope(v, &made->chunk, c->authored, occurrence, &t->visits,
                                  c->limits.visits, &target.scope));
    target.scoped = litryn_authored_handle_is_valid(target.scope);
    bool found;
    TRY(litryn_forward_empty_place(c, t, target.scoped ? target.scope : content, &target, &found));
    return found ? litryn_vector_append(out, &target, 1) : LITRYN_OK;
}
