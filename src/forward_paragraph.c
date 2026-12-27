#include "authored_reuse.h"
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

/* Keep a marker's admission only for the same direct child in a retained
 * paragraph. A locator identifies the immutable authored node. Independently
 * check its current parent and the whole spelling through the edit. The
 * command planner still queries the current publication at dispatch. */
static litryn_result marker_identity(litryn_forward_answering *c, litryn_forward_targets *t,
                                     const litryn_text_paragraph *p, size_t authority,
                                     litryn_authored_handle content, litryn_u64 *token)
{
    const litryn_visual_admission *a = c->admission;
    litryn_content_cursor made = {0};
    const litryn_content_occurrence item =
        litryn_evaluated_occurrence_at(c->v, &made, p->identity.occurrence);
    const litryn_visual_authority *origins = t->authorities.data;
    const void *domain = NULL;
    if (!a->answers || !a->locate || !a->lineage || item.parent != 0 ||
        origins[authority].kind != LITRYN_VISUAL_DIRECT_STORY || p->record->transient ||
        item.owner.domain != LITRYN_FLOW_AUTHORED || item.call != SIZE_MAX ||
        !litryn_authored_handle_equal(item.authored, p->owner) ||
        !a->locate(a->locate_user, p->owner, &domain, token) || !*token || !domain ||
        (*c->answers_domain && *c->answers_domain != domain))
    {
        *token = 0;
        return LITRYN_OK;
    }
    /* The text's child it is, found by where it begins. */
    size_t at = 0;
    litryn_authored_handle child;
    TRY(litryn_forward_charge(&t->visits, 1, c->limits.visits));
    ++t->work.walked;
    TRY(litryn_authored_reuse_child_at(c->authored, content, p->marker_origin.start, &at, &child));
    if (!litryn_authored_handle_equal(child, p->owner))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *c->answers_domain = domain;
    return LITRYN_OK;
}

static bool marker_held(const litryn_forward_answering *c, const litryn_forward_target *old,
                        const litryn_text_paragraph *p, litryn_u64 token)
{
    const litryn_visual_admission *a = c->admission;
    const litryn_edit_map *map = a->local ? a->local->map : NULL;
    if (!token || !old || !a->previous || a->previous->lineage != a->lineage ||
        a->previous->domain != *c->answers_domain || old->token != token ||
        old->kind != LITRYN_FORWARD_TARGET_BLANKLINE || old->scoped ||
        !litryn_authored_handle_equal(old->owner, p->owner) || !map ||
        old->marker_origin.source_entry || !old->marker_origin.length)
    {
        return false;
    }
    litryn_authored_origin origin = old->marker_origin;
    if (!(map->known & (1u << LITRYN_EDIT_SOURCE)))
    {
        return false;
    }
    const litryn_edit_index index = litryn_edit_map_index(map, LITRYN_EDIT_SOURCE);
    return litryn_edit_index_interval(&index, origin.start, origin.length, &origin.start) !=
               LITRYN_EDIT_INSIDE &&
           litryn_authored_origin_same(origin, p->marker_origin);
}

litryn_result litryn_forward_capture_paragraph(litryn_forward_answering *c,
                                               litryn_forward_targets *t, size_t i, size_t held,
                                               size_t capacity, bool direct_source,
                                               const litryn_forward_target *previous,
                                               litryn_forward_markers *markers)
{
    const litryn_evaluated_snapshot *v = c->v;
    const litryn_text_paragraph p_at = litryn_text_paragraph_get(&v->records, i);
    const litryn_text_paragraph *p = &p_at;
    const litryn_source *source = c->source;
    const litryn_syntax_tree *syntax = c->syntax;
    const litryn_authored_result *authored = c->authored;
    const litryn_forward_limits limits = c->limits;
    litryn_allocator a = c->a;
    litryn_result s;
    if (p->identity.occurrence >= v->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_content_cursor called = {0};
    const litryn_content_placement placed =
        litryn_evaluated_placement_at(v, &called, p->identity.occurrence);
    const size_t forward = placed.forward;
    const bool root = direct_source && forward == SIZE_MAX && placed.component == SIZE_MAX;
    if (!root && (forward == SIZE_MAX ||
                  litryn_content_forward_at(v->records.chunks, &called, forward).repeated))
    {
        return LITRYN_OK;
    }
    const size_t authority = root ? v->forward_count : forward;
    if (p->record->transient && !p->marker_origin.length)
    {
        /* The empty body itself is the target: a gap, not a source marker. */
        if (held >= capacity || t->extras.length >= capacity - held ||
            t->blank_targets == limits.blank_targets)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_authored_handle story = p->owner;
        litryn_authored_text_edit_request r =
            litryn_forward_edit_request(v, source, syntax, authored, story);
        r.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
        litryn_authored_paragraph_gap gap;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        s = litryn_authored_content_gap_query(
            &r,
            (litryn_authored_content_scope){
                .content = story, .records = limits.planner_records, .bytes = limits.planner_bytes},
            0, &gap, &cap, &work);
        if (s != LITRYN_OK)
        {
            return s;
        }
        /* Comments or other trivia the gap planner cannot own keep source editing only. */
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE || gap.slot_count != 1 || gap.slot)
        {
            return LITRYN_OK;
        }
        const litryn_forward_target target = {
            .authority = authority,
            .occurrence = p->identity.occurrence,
            .logical_start = p->logical_start + p->logical_length,
            .owner = story,
            .kind = LITRYN_FORWARD_TARGET_EMPTY_STORY,
            .paragraph = i,
            .gap_position = gap.position,
            .marker_origin = {.start = gap.position, .role = LITRYN_AUTHORED_ORIGIN_WHOLE}};
        s = litryn_vector_append(&t->extras, &target, 1);
        if (s != LITRYN_OK)
        {
            return s;
        }
        ++t->blank_targets;
        return LITRYN_OK;
    }
    litryn_authored_handle content;
    TRY(litryn_forward_capture_content(c, t, authority, &content));
    litryn_u64 token = 0;
    TRY(marker_identity(c, t, p, authority, content, &token));
    litryn_authored_handle noted = litryn_authored_handle_null();
    litryn_authored_origin origin = p->marker_origin;
    litryn_authored_text_edit_request r =
        litryn_forward_edit_request(v, source, syntax, authored, p->owner);
    r.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
    size_t records = (limits.visits - t->visits) / 2;
    if (records > limits.planner_records)
    {
        records = limits.planner_records;
    }
    if (!records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (markers && marker_held(c, previous, p, token) &&
        (!markers->checked || litryn_authored_handle_equal(markers->content, content)))
    {
        if (!markers->checked)
        {
            litryn_authored_edit_capability cap = LITRYN_AUTHORED_EDIT_CAPABLE;
            litryn_authored_edit_measurement work = {0};
            const litryn_authored_content_scope scope = {
                .content = content, .records = records, .bytes = limits.planner_bytes};
            TRY(litryn_edit_marker_scope(&r, scope, &markers->start, &markers->end, &cap, &work));
            TRY(litryn_forward_charge(&t->visits, work.authored_records_inspected, limits.visits));
            TRY(litryn_forward_charge(&t->planner_records, work.authored_records_inspected,
                                      SIZE_MAX));
            markers->content = content;
            markers->checked = true;
            markers->capable = cap == LITRYN_AUTHORED_EDIT_CAPABLE;
        }
        if (!markers->capable || origin.start < markers->start || origin.start > markers->end ||
            origin.length > markers->end - origin.start)
        {
            return LITRYN_OK;
        }
        ++markers->taken;
    }
    else
    {
        /* A blank line in a note's text is its note's, planned on its own, and one inside the
         * \\block wrapping a story's text is its block's. */
        litryn_text_cursor made = {0};
        TRY(litryn_forward_note_scope(v, &made, authored, p->identity.occurrence, &t->visits,
                                      limits.visits, &noted));
        const bool scoped = litryn_authored_handle_is_valid(noted);
        content = scoped ? noted : content;
        litryn_authored_edit_measurement lookup = {0};
        bool row;
        TRY(litryn_forward_block_content(source, authored, content, p->marker_origin, &content,
                                         &row, &lookup));
        TRY(litryn_forward_charge(&t->visits, lookup.authored_records_inspected, limits.visits));
        t->work.walked += lookup.authored_records_inspected;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        records = (limits.visits - t->visits) / 2;
        if (records > limits.planner_records)
        {
            records = limits.planner_records;
        }
        if (!records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_authored_content_blankline_query(
            a, &r,
            (litryn_authored_content_scope){
                .content = content, .records = records, .bytes = limits.planner_bytes},
            &origin, &cap, &work));
        s = litryn_forward_charge(&t->visits, work.authored_records_inspected, limits.visits);
        if (s == LITRYN_OK)
        {
            s = litryn_forward_charge(&t->visits, work.syntax_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_forward_charge(&t->planner_records, work.authored_records_inspected,
                                      SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_forward_charge(&t->planner_records, work.syntax_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_forward_charge(&t->planner_bytes, work.context_bytes_inspected, SIZE_MAX);
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return LITRYN_OK;
        }
        if (origin.start != p->marker_origin.start || origin.length != p->marker_origin.length ||
            origin.source_entry != p->marker_origin.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (held >= capacity || t->extras.length >= capacity - held ||
        t->blank_targets == limits.blank_targets)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_forward_target target = {.authority = authority,
                                          .occurrence = p->identity.occurrence,
                                          .logical_start = p->logical_start + p->logical_length,
                                          .owner = p->owner,
                                          .kind = LITRYN_FORWARD_TARGET_BLANKLINE,
                                          .scope = noted,
                                          .scoped = litryn_authored_handle_is_valid(noted),
                                          .token = token,
                                          .paragraph = i,
                                          .gap_position = SIZE_MAX,
                                          .marker_origin = origin};
    TRY(litryn_vector_append(&t->extras, &target, 1));
    ++t->blank_targets;
    return LITRYN_OK;
}
