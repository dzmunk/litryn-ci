#include "forward_targets.h"
#include "authored_profile.h"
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
        litryn_vector_destroy(&t->targets);
        litryn_vector_destroy(&t->mappings);
        litryn_vector_destroy(&t->paragraphs);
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
    const litryn_forward_target *all = near->targets->targets.data;
    const size_t count = near->targets->targets.length;
    for (size_t d = 0; near->at < count && (d <= near->at || d < count - near->at); ++d)
    {
        if ((d <= near->at && is_object(&all[near->at - d], construct)) ||
            (d && d < count - near->at && is_object(&all[near->at + d], construct)))
        {
            return true;
        }
    }
    return false;
}

litryn_authored_realized litryn_forward_realized(const litryn_forward_nearby *near)
{
    return (litryn_authored_realized){realized_near, near};
}

/* An object target's own construct. */
static bool realized_self(const void *object, litryn_authored_handle construct)
{
    return is_object(object, construct);
}

void litryn_visual_answers_destroy(litryn_visual_answers *a)
{
    if (a && a->slots)
    {
        litryn_deallocate(a->allocator, a->tokens, a->slots * sizeof(*a->tokens),
                          _Alignof(litryn_u64));
        litryn_deallocate(a->allocator, a->capable, a->slots, 1);
    }
    if (a)
    {
        *a = (litryn_visual_answers){0};
    }
}

static size_t answer_slot(const litryn_visual_answers *a, litryn_u64 token)
{
    size_t k = (size_t)(token * UINT64_C(0x9e3779b97f4a7c15)) & (a->slots - 1);
    while (a->tokens[k] && a->tokens[k] != token)
    {
        k = (k + 1) & (a->slots - 1);
    }
    return k;
}

/* The answer kept for a token: 1 capable, 0 not, -1 none. */
static int answer_of(const litryn_visual_answers *a, litryn_u64 token)
{
    if (!a || !a->slots)
    {
        return -1;
    }
    const size_t k = answer_slot(a, token);
    return a->tokens[k] ? (int)a->capable[k] : -1;
}

/* The answers given, as a table of their own (each pair a token and its answer). */
static litryn_result answers_build(litryn_allocator allocator, litryn_u64 lineage,
                                   const void *domain, const litryn_vector *given,
                                   litryn_visual_answers *out)
{
    litryn_visual_answers a = {.allocator = allocator, .lineage = lineage, .domain = domain};
    const litryn_u64 *pairs = given->data;
    const size_t n = given->length / 2;
    size_t slots = 4;
    while (slots < 2 * n)
    {
        if (slots > SIZE_MAX / 4 || slots > SIZE_MAX / sizeof(*a.tokens) / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    litryn_result s = litryn_allocate(allocator, slots * sizeof(*a.tokens), _Alignof(litryn_u64),
                                      (void **)&a.tokens);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_allocate(allocator, slots, 1, (void **)&a.capable);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(allocator, a.tokens, slots * sizeof(*a.tokens), _Alignof(litryn_u64));
        return s;
    }
    a.slots = slots;
    for (size_t i = 0; i < slots; ++i)
    {
        a.tokens[i] = 0;
        a.capable[i] = 0;
    }
    for (size_t i = 0; i < n; ++i)
    {
        const size_t k = answer_slot(&a, pairs[2 * i]);
        a.count += !a.tokens[k];
        a.tokens[k] = pairs[2 * i];
        a.capable[k] = (unsigned char)pairs[2 * i + 1];
    }
    *out = a;
    return LITRYN_OK;
}

static litryn_result charge(size_t *value, size_t n, size_t cap)
{
    if (*value > cap || n > cap - *value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *value += n;
    return LITRYN_OK;
}

static litryn_result reserve(litryn_vector *v, size_t n)
{
    if (!n)
    {
        return LITRYN_OK;
    }
    litryn_result s = litryn_allocate(v->allocator, n * v->element_size, v->alignment, &v->data);
    if (s == LITRYN_OK)
    {
        v->capacity = n;
    }
    return s;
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
    litryn_result s = charge(visits, v->mapping_count, cap);
    if (s == LITRYN_OK)
    {
        s = charge(visits, v->paragraph_count, cap);
    }
    for (size_t pass = 0; s == LITRYN_OK && pass < 5; ++pass)
    {
        s = charge(visits, v->occurrence_count, cap);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        p[i] = (placement){SIZE_MAX, 0, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    }
    size_t at = 0;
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
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph *paragraph = &v->paragraphs[i];
        if (paragraph->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
        {
            if (paragraph->identity.occurrence >= v->occurrence_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            include(&p[paragraph->identity.occurrence], paragraph->logical_start,
                    paragraph->logical_start);
        }
    }
    for (size_t i = v->occurrence_count; i-- > 0;)
    {
        size_t parent = v->occurrences[i].source.parent;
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
        size_t parent = v->occurrences[i].source.parent;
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
        size_t parent = v->occurrences[i].source.parent;
        if (parent != SIZE_MAX)
        {
            p[i].next = p[parent].scan_next;
            if (p[i].first != SIZE_MAX)
            {
                p[parent].scan_next = p[i].first;
            }
        }
    }
    for (size_t i = 0; i < v->occurrence_count; ++i)
    {
        size_t parent = v->occurrences[i].source.parent;
        if (parent == SIZE_MAX || v->occurrences[i].component != v->occurrences[parent].component)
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

static litryn_result association(const litryn_evaluated_snapshot *v, const litryn_source *source,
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

/* The whole origin of an authored node, or zero length without one. */
static litryn_result node_whole(const litryn_authored_result *a, litryn_authored_handle h,
                                litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(a, h, &n));
    *out = (litryn_authored_origin){0};
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(a, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            break;
        }
    }
    return LITRYN_OK;
}

static bool holds(litryn_authored_origin outer, litryn_authored_origin inner)
{
    return outer.length && inner.start >= outer.start &&
           inner.start - outer.start + inner.length <= outer.length;
}

/* A transparent scope whose body holds paragraphs of its text owner's flow: a \block, and the
 * inline scopes that may hold a blank line (\strong, \emph, \strike, \format). */
static bool flow_scope_name(const char *name, size_t length)
{
    static const char *const names[] = {"block", "strong", "emph", "strike", "format"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
    {
        if (strlen(names[i]) == length && !memcmp(name, names[i], length))
        {
            return true;
        }
    }
    return false;
}

/* The Content that owns `marker` among `content` and the bodies of \block calls standing in its
 * paragraphs (LANGUAGE_12 §6: a text owner's text may be wrapped in blocks); `content` itself
 * when the marker is not inside one. */
static litryn_result block_content(const litryn_source *source, const litryn_authored_result *a,
                                   litryn_authored_handle content, litryn_authored_origin marker,
                                   litryn_authored_handle *out)
{
    *out = content;
    for (unsigned depth = 0; depth < 16; ++depth)
    {
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(a, *out, &n));
        bool deeper = false;
        for (size_t i = 0; !deeper && i < n.child_count; ++i)
        {
            litryn_authored_handle paragraph;
            litryn_authored_origin whole;
            TRY(litryn_authored_result_child(a, *out, i, &paragraph));
            TRY(node_whole(a, paragraph, &whole));
            litryn_authored_node_info pn;
            TRY(litryn_authored_result_node(a, paragraph, &pn));
            if (pn.kind != LITRYN_AUTHORED_PARAGRAPH || !holds(whole, marker))
            {
                continue;
            }
            for (size_t j = 0; !deeper && j < pn.child_count; ++j)
            {
                litryn_authored_handle call;
                TRY(litryn_authored_result_child(a, paragraph, j, &call));
                litryn_authored_node_info cn;
                TRY(litryn_authored_result_node(a, call, &cn));
                TRY(node_whole(a, call, &whole));
                if (cn.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || !holds(whole, marker))
                {
                    continue;
                }
                litryn_authored_construct_info info;
                size_t segments = 0;
                litryn_authored_origin name;
                char spelled[6];
                TRY(litryn_authored_result_construct(a, call, &info));
                if (!info.has_name ||
                    litryn_authored_result_name_segment_count(a, info.name, &segments) !=
                        LITRYN_OK ||
                    segments != 1 ||
                    litryn_authored_result_name_segment(a, info.name, 0, &name) != LITRYN_OK ||
                    name.length < 4 || name.length > 6 || name.source_entry != 0 ||
                    litryn_source_copy(source, litryn_source_revision(source), name.start,
                                       name.length, spelled) != LITRYN_OK ||
                    !flow_scope_name(spelled, name.length))
                {
                    continue;
                }
                for (size_t e = 0; e < cn.entry_count; ++e)
                {
                    litryn_authored_entry entry;
                    TRY(litryn_authored_result_entry(a, call, e, &entry));
                    litryn_authored_node_info en;
                    TRY(litryn_authored_result_node(a, entry.target, &en));
                    TRY(node_whole(a, entry.target, &whole));
                    if (en.kind == LITRYN_AUTHORED_CONTENT && holds(whole, marker))
                    {
                        *out = entry.target;
                        deeper = true;
                        break;
                    }
                }
            }
        }
        if (!deeper)
        {
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The body Content of the collected \\endnote whose text an occurrence is in, else null. A mark has
 * no descendants, so a note among the ancestors is a collected one. */
static litryn_result note_scope(const litryn_evaluated_snapshot *v,
                                const litryn_authored_result *authored, size_t occurrence,
                                size_t *visits, size_t cap, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    for (size_t at = occurrence; at < v->occurrence_count; at = v->occurrences[at].source.parent)
    {
        TRY(charge(visits, 1, cap));
        const litryn_content_occurrence *o = &v->occurrences[at].source;
        if (o->parent != SIZE_MAX && o->parent >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Parents precede their children. */
        }
        if (o->owner.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_is_valid(o->authored))
        {
            continue;
        }
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(authored, o->authored, &info));
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            continue;
        }
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(authored, o->authored, &construct));
        if (construct.core_form != LITRYN_AUTHORED_CORE_NOTE)
        {
            continue;
        }
        for (size_t i = 0; i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(authored, o->authored, i, &entry));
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

static litryn_authored_text_edit_request request(const litryn_evaluated_snapshot *v,
                                                 const litryn_source *source,
                                                 const litryn_syntax_tree *syntax,
                                                 const litryn_authored_result *authored,
                                                 litryn_authored_handle text)
{
    return (litryn_authored_text_edit_request){.source = source,
                                               .syntax = syntax,
                                               .result = authored,
                                               .source_id = v->identity.source_id,
                                               .expected_revision = v->identity.revision,
                                               .expected_length = v->identity.source_length,
                                               .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                               .target = text};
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
    litryn_vector given = {0}; /* Token and answer pairs, for the next capture. */
    const void *answers_domain = NULL;
    litryn_result s = litryn_evaluated_get(view, &v);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&given, a, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = association(&v, source, authored);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (admission.kind < LITRYN_VISUAL_ADMIT_FORWARDED ||
        admission.kind > LITRYN_VISUAL_ADMIT_READ_ONLY ||
        (admission.kind != LITRYN_VISUAL_ADMIT_STORY && (admission.publishing || admission.story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle admitted_content = litryn_authored_handle_null();
    if (admission.kind == LITRYN_VISUAL_ADMIT_STORY)
    {
        litryn_publishing_view model;
        s = litryn_publishing_get(admission.publishing, &model);
        if (s != LITRYN_OK || admission.story >= model.story_count ||
            model.stories[admission.story].instance)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        s = litryn_publishing_bind(admission.publishing, source, v.identity.source_id, authored,
                                   admission.story, &admitted_content);
        litryn_authored_origin story_whole = {0};
        if (s == LITRYN_OK)
        {
            s = litryn_edit_node_whole(authored, admitted_content, &story_whole);
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (story_whole.source_entry != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: shown read-only. */
        }
    }
    if ((admission.kind == LITRYN_VISUAL_ADMIT_STORY &&
         (v.story_source != source || v.story_authored != authored ||
          !litryn_authored_handle_equal(v.story_content, admitted_content))))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const bool read_only = admission.kind == LITRYN_VISUAL_ADMIT_READ_ONLY;
    const bool direct_source = !read_only && admission.kind != LITRYN_VISUAL_ADMIT_FORWARDED;
    if (v.mapping_count > limits.mappings || v.occurrence_count > limits.visits ||
        v.mapping_count > limits.visits - v.occurrence_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t capacity = v.occurrence_count < limits.targets ? v.occurrence_count : limits.targets;
    if (capacity > limits.storage_bytes / sizeof(litryn_forward_target))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t remaining = limits.storage_bytes - capacity * sizeof(litryn_forward_target);
    if (v.forward_count == SIZE_MAX || v.forward_count + (direct_source ? 1u : 0u) > limits.targets)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t authority_count = read_only ? 0 : v.forward_count + (direct_source ? 1u : 0u);
    if (authority_count > remaining / sizeof(litryn_visual_authority))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= authority_count * sizeof(litryn_visual_authority);
    if (v.mapping_count > remaining / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= v.mapping_count * sizeof(size_t);
    if (v.paragraph_count > remaining / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= v.paragraph_count * sizeof(size_t);
    if (v.occurrence_count > remaining / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    remaining -= v.occurrence_count * sizeof(size_t);
    if (v.forward_count && v.occurrence_count > remaining / sizeof(placement))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t placement_bytes = v.forward_count ? v.occurrence_count * sizeof(placement) : 0;
    remaining -= placement_bytes;
    /* Scoped acquisition owns at most one fragment array and one source copy,
     * each separately bounded by planner_bytes; they overlap the retained index. */
    /* An allowance beyond what remains is only what remains (ROADMAP D11). */
    const size_t planner_bytes =
        limits.planner_bytes < remaining / 2 ? limits.planner_bytes : remaining / 2;
    if (!planner_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_forward_targets t = {.identity = v.identity,
                                .view = view,
                                .visits = v.occurrence_count,
                                .story_source = v.story_source,
                                .story_authored = v.story_authored,
                                .story_content = v.story_content};
    litryn_vector occurrences = {0};
    placement *positions = NULL;
    s = litryn_vector_init(&t.targets, a, sizeof(litryn_forward_target),
                           _Alignof(litryn_forward_target));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&t.authorities, a, sizeof(litryn_visual_authority),
                               _Alignof(litryn_visual_authority));
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&t.authorities, authority_count);
    }
    for (size_t i = 0; s == LITRYN_OK && i < authority_count; ++i)
    {
        s = charge(&t.visits, 1, limits.visits);
        litryn_visual_authority authority = {.kind = LITRYN_VISUAL_FORWARD_INPUT,
                                             .scope.forward = i};
        if (s == LITRYN_OK && i == v.forward_count)
        {
            authority.kind = LITRYN_VISUAL_DIRECT_STORY;
            authority.scope.content = admitted_content;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&t.authorities, &authority, 1);
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&t.mappings, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&t.paragraphs, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&occurrences, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&t.targets, capacity);
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&t.mappings, v.mapping_count);
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&t.paragraphs, v.paragraph_count);
    }
    if (s == LITRYN_OK)
    {
        s = reserve(&occurrences, v.occurrence_count);
    }
    if (s == LITRYN_OK && placement_bytes)
    {
        s = litryn_allocate(a, placement_bytes, _Alignof(placement), (void **)&positions);
    }
    if (s == LITRYN_OK && positions)
    {
        s = logical_positions(&v, positions, &t.placement_visits, limits.visits - t.visits);
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, t.placement_visits, limits.visits);
        }
        t.placement_bytes = placement_bytes;
    }
    if (s != LITRYN_OK)
    {
        goto done;
    }
    t.mappings.length = v.mapping_count;
    occurrences.length = v.occurrence_count;
    size_t *index = occurrences.data;
    size_t *mapped = t.mappings.data;
    for (size_t i = 0; i < v.occurrence_count; ++i)
    {
        index[i] = SIZE_MAX;
    }
    size_t at = 0;
    size_t content_of = SIZE_MAX;
    litryn_authored_handle scope = litryn_authored_handle_null();
    for (size_t i = 0; i < v.mapping_count; ++i)
    {
        mapped[i] = SIZE_MAX;
        const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(&v, &at, i);
        const litryn_evaluated_mapping *m = &mapping;
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (read_only || m->source.owner.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_is_valid(m->source.text) ||
            m->source.origin.source_entry != 0) /* Another file of a book: not this Source. */
        {
            continue;
        }
        const bool root = direct_source && m->forward == SIZE_MAX && m->component == SIZE_MAX;
        if (!root && (m->forward == SIZE_MAX ||
                      v.forwards[m->forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE))
        {
            continue;
        }
        const size_t authority = root ? v.forward_count : m->forward;
        /* An authority's content depends on the authority alone: found once for a run of
         * mappings under it (almost every mapping of a story is under one). */
        if (authority != content_of)
        {
            s = litryn_visual_authority_content(&t, &v, authored, authority, &scope);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            content_of = authority;
        }
        size_t occurrence = m->source.owner.occurrence;
        if (occurrence >= occurrences.length)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        if (m->source.role == LITRYN_TEXT_ITEM_OBJECT)
        {
            /* An inline object (LANGUAGE_12 §5): a target of its own, owned by its construct;
             * its two ends are its stops, and its planner proves what an edit there may do. */
            if (t.targets.length == capacity)
            {
                s = LITRYN_ERROR_LIMIT;
                goto done;
            }
            const litryn_forward_target target = {.authority = authority,
                                                  .occurrence = occurrence,
                                                  .logical_start = m->source.logical_start,
                                                  .logical_length = m->source.logical_length,
                                                  .owner = m->source.text,
                                                  .kind = LITRYN_FORWARD_TARGET_OBJECT,
                                                  .marker_origin = m->source.origin};
            mapped[i] = t.targets.length;
            s = litryn_vector_append(&t.targets, &target, 1);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            continue;
        }
        if (index[occurrence] == SIZE_MAX)
        {
            /* SIZE_MAX-1 is a checked, unavailable Text occurrence. */
            index[occurrence] = SIZE_MAX - 1;
            litryn_authored_text_edit_request r =
                request(&v, source, syntax, authored, m->source.text);
            litryn_authored_handle noted = litryn_authored_handle_null();
            if (root)
            {
                s = note_scope(&v, authored, occurrence, &t.visits, limits.visits, &noted);
                if (s != LITRYN_OK)
                {
                    goto done;
                }
            }
            const litryn_authored_handle planned =
                litryn_authored_handle_is_valid(noted) ? noted : scope;
            litryn_authored_edit_selection selection;
            litryn_authored_edit_capability cap;
            litryn_authored_edit_measurement work;
            /* Reserve both independently bounded planner traversal counters before
             * querying, then charge their actual visits. No query can overrun the
             * remaining aggregate projection allowance. */
            size_t records = (limits.visits - t.visits) / 2;
            if (records > limits.planner_records)
            {
                records = limits.planner_records;
            }
            if (!records)
            {
                s = LITRYN_ERROR_LIMIT;
                goto done;
            }
            /* A literal payload is its own bytes: a target with no structure to prove. The planner
             * for it (literal_edit in the session) needs none of the prose planner's evidence. */
            litryn_authored_text_fragment first;
            if (litryn_authored_result_text_fragment(authored, m->source.text, 0, &first) ==
                    LITRYN_OK &&
                first.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
            {
                selection = (litryn_authored_edit_selection){.start = first.origin.start,
                                                             .length = first.origin.length};
                cap = LITRYN_AUTHORED_EDIT_CAPABLE;
                work = (litryn_authored_edit_measurement){0};
            }
            else
            {
                /* A direct Text's answer is kept under its locator: taken from the story's
                 * last answers when they are of this domain and lineage (verify queries and
                 * compares), and given to the next. */
                struct
                {
                    const void *domain;
                    litryn_u64 token;
                } locator = {0};

                const bool keyed =
                    admission.answers && root && admission.lineage && admission.locate &&
                    admission.locate(admission.locate_user, m->source.text, &locator.domain,
                                     &locator.token) &&
                    locator.token && (!answers_domain || answers_domain == locator.domain);
                const int kept = keyed && admission.previous &&
                                         admission.previous->lineage == admission.lineage &&
                                         admission.previous->domain == locator.domain
                                     ? answer_of(admission.previous, locator.token)
                                     : -1;
                if (kept >= 0 && !admission.verify_answers)
                {
                    cap = kept ? LITRYN_AUTHORED_EDIT_CAPABLE
                               : LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                    work = (litryn_authored_edit_measurement){0};
                    ++t.answers_kept;
                }
                else
                {
                    s = litryn_authored_content_text_query(
                        a, &r,
                        (litryn_authored_content_scope){
                            .content = planned, .records = records, .bytes = planner_bytes},
                        &selection, &cap, &work);
                    if (s == LITRYN_OK && kept >= 0 &&
                        (kept == 1) != (cap == LITRYN_AUTHORED_EDIT_CAPABLE))
                    {
                        s = LITRYN_ERROR_INVALID_ARGUMENT; /* A kept answer the query refutes. */
                    }
                }
                if (s == LITRYN_OK && keyed)
                {
                    answers_domain = locator.domain;
                    const litryn_u64 pair[2] = {locator.token,
                                                cap == LITRYN_AUTHORED_EDIT_CAPABLE ? 1u : 0u};
                    s = litryn_vector_append(&given, pair, 2);
                }
            }
            if (s != LITRYN_OK)
            {
                goto done;
            }
            s = charge(&t.visits, work.authored_records_inspected, limits.visits);
            if (s == LITRYN_OK)
            {
                s = charge(&t.visits, work.syntax_records_inspected, limits.visits);
            }
            if (s == LITRYN_OK)
            {
                s = charge(&t.planner_records, work.authored_records_inspected, SIZE_MAX);
            }
            if (s == LITRYN_OK)
            {
                s = charge(&t.planner_records, work.syntax_records_inspected, SIZE_MAX);
            }
            if (s == LITRYN_OK)
            {
                s = charge(&t.planner_bytes, work.context_bytes_inspected, SIZE_MAX);
            }
            if (s != LITRYN_OK)
            {
                goto done;
            }
            if (cap != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                continue;
            }
            if (t.targets.length == capacity)
            {
                s = LITRYN_ERROR_LIMIT;
                goto done;
            }
            index[occurrence] = t.targets.length;
            litryn_forward_target target = {.authority = authority,
                                            .occurrence = occurrence,
                                            .logical_start = m->source.logical_start,
                                            .owner = m->source.text,
                                            .scope = noted,
                                            .scoped = litryn_authored_handle_is_valid(noted)};
            s = litryn_vector_append(&t.targets, &target, 1);
            if (s != LITRYN_OK)
            {
                goto done;
            }
        }
        if (index[occurrence] == SIZE_MAX - 1)
        {
            continue;
        }
        litryn_forward_target *target =
            &((litryn_forward_target *)t.targets.data)[index[occurrence]];
        if (target->authority != authority ||
            !litryn_authored_handle_equal(target->owner, m->source.text))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        size_t end = m->source.logical_start + m->source.logical_length;
        if (end > target->logical_start + target->logical_length)
        {
            target->logical_length = end - target->logical_start;
        }
        mapped[i] = index[occurrence];
    }
    t.paragraphs.length = v.paragraph_count;
    size_t blanks = 0;
    for (size_t i = 0; i < v.paragraph_count; ++i)
    {
        ((size_t *)t.paragraphs.data)[i] = SIZE_MAX;
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        const litryn_text_paragraph *p = &v.paragraphs[i];
        /* A figure's object paragraph shares the record but is never a caret target. */
        if (read_only || p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->object)
        {
            continue;
        }
        if (p->identity.occurrence >= v.occurrence_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        if (p->transient)
        {
            /* The story's own Content is the target: a gap, not a source marker. */
            if (!direct_source || t.targets.length == capacity || blanks == limits.blank_targets)
            {
                if (!direct_source)
                {
                    continue;
                }
                s = LITRYN_ERROR_LIMIT;
                goto done;
            }
            litryn_authored_handle story;
            s = litryn_visual_authority_content(&t, &v, authored, v.forward_count, &story);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            /* The story's Content, or the empty body of the \\block wrapping all of it. */
            if (litryn_authored_handle_is_valid(p->owner))
            {
                story = p->owner;
            }
            litryn_authored_text_edit_request r = request(&v, source, syntax, authored, story);
            r.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
            litryn_authored_paragraph_gap gap;
            litryn_authored_edit_capability cap;
            litryn_authored_edit_measurement work;
            s = litryn_authored_content_gap_query(
                &r,
                (litryn_authored_content_scope){.content = story,
                                                .records = limits.planner_records,
                                                .bytes = limits.planner_bytes},
                0, &gap, &cap, &work);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            /* Comments or other trivia the gap planner cannot own keep source editing only. */
            if (cap != LITRYN_AUTHORED_EDIT_CAPABLE || gap.slot_count != 1 || gap.slot)
            {
                continue;
            }
            const litryn_forward_target target = {
                .authority = v.forward_count,
                .occurrence = p->identity.occurrence,
                .logical_start = p->logical_start,
                .owner = story,
                .kind = LITRYN_FORWARD_TARGET_EMPTY_STORY,
                .paragraph = i,
                .gap_position = gap.position,
                .marker_origin = {.start = gap.position, .role = LITRYN_AUTHORED_ORIGIN_WHOLE}};
            ((size_t *)t.paragraphs.data)[i] = t.targets.length;
            s = litryn_vector_append(&t.targets, &target, 1);
            if (s != LITRYN_OK)
            {
                goto done;
            }
            ++blanks;
            continue;
        }
        const size_t forward = v.occurrences[p->identity.occurrence].forward;
        const bool root = direct_source && forward == SIZE_MAX &&
                          v.occurrences[p->identity.occurrence].component == SIZE_MAX;
        if (!root && forward == SIZE_MAX)
        {
            continue;
        }
        if (!root && v.forwards[forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE)
        {
            continue;
        }
        const size_t authority = root ? v.forward_count : forward;
        litryn_authored_handle content;
        s = litryn_visual_authority_content(&t, &v, authored, authority, &content);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        /* A blank line inside the \\block wrapping a story's text is its block's. */
        s = block_content(source, authored, content, p->marker_origin, &content);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        litryn_authored_text_edit_request r = request(&v, source, syntax, authored, p->owner);
        r.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
        litryn_authored_origin origin;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        size_t records = (limits.visits - t.visits) / 2;
        if (records > limits.planner_records)
        {
            records = limits.planner_records;
        }
        if (!records)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        s = litryn_authored_content_blankline_query(
            a, &r,
            (litryn_authored_content_scope){
                .content = content, .records = records, .bytes = limits.planner_bytes},
            &origin, &cap, &work);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        s = charge(&t.visits, work.authored_records_inspected, limits.visits);
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, work.syntax_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.authored_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.syntax_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_bytes, work.context_bytes_inspected, SIZE_MAX);
        }
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            continue;
        }
        if (origin.start != p->marker_origin.start || origin.length != p->marker_origin.length ||
            origin.source_entry != p->marker_origin.source_entry)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        if (t.targets.length == capacity || blanks == limits.blank_targets)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = p->identity.occurrence,
                                              .logical_start = p->logical_start,
                                              .owner = p->owner,
                                              .kind = LITRYN_FORWARD_TARGET_BLANKLINE,
                                              .paragraph = i,
                                              .marker_origin = origin};
        ((size_t *)t.paragraphs.data)[i] = t.targets.length;
        s = litryn_vector_append(&t.targets, &target, 1);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        ++blanks;
    }
    for (size_t i = 0; !read_only && i < v.forward_count; ++i)
    {
        const litryn_evaluated_forward *f = &v.forwards[i];
        if (!positions || f->occurrence >= v.occurrence_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (f->state != LITRYN_EVALUATED_FORWARD_UNIQUE ||
            positions[f->occurrence].position == SIZE_MAX)
        {
            continue;
        }
        litryn_authored_node_info info;
        s = litryn_authored_result_node(authored, f->reference.content, &info);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (info.kind != LITRYN_AUTHORED_CONTENT || info.child_count || info.flags ||
            info.issue_count)
        {
            continue;
        }
        litryn_authored_text_edit_request r =
            request(&v, source, syntax, authored, f->reference.content);
        r.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
        litryn_authored_paragraph_gap gap;
        litryn_authored_edit_capability cap;
        litryn_authored_edit_measurement work;
        size_t records = (limits.visits - t.visits) / 2;
        if (records > limits.planner_records)
        {
            records = limits.planner_records;
        }
        if (!records)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        s = litryn_authored_content_gap_query(
            &r,
            (litryn_authored_content_scope){
                .content = f->reference.content, .records = records, .bytes = limits.planner_bytes},
            0, &gap, &cap, &work);
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, work.authored_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.visits, work.syntax_records_inspected, limits.visits);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.authored_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_records, work.syntax_records_inspected, SIZE_MAX);
        }
        if (s == LITRYN_OK)
        {
            s = charge(&t.planner_bytes, work.context_bytes_inspected, SIZE_MAX);
        }
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (cap != LITRYN_AUTHORED_EDIT_CAPABLE || gap.slot_count != 1 || gap.slot)
        {
            continue;
        }
        if (t.targets.length == capacity || t.gap_targets == limits.gap_targets)
        {
            s = LITRYN_ERROR_LIMIT;
            goto done;
        }
        const litryn_forward_target target = {.authority = i,
                                              .occurrence = f->occurrence,
                                              .owner = f->reference.content,
                                              .logical_start = positions[f->occurrence].position,
                                              .kind = LITRYN_FORWARD_TARGET_GAP,
                                              .paragraph = SIZE_MAX,
                                              .gap_position = gap.position};
        s = litryn_vector_append(&t.targets, &target, 1);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        ++t.gap_targets;
    }
    /* Empty/suppressed-only Text leaves cannot become visual targets. */
    for (size_t i = 0; i < t.mappings.length; ++i)
    {
        s = charge(&t.visits, 1, limits.visits);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        if (mapped[i] != SIZE_MAX &&
            !((litryn_forward_target *)t.targets.data)[mapped[i]].logical_length)
        {
            mapped[i] = SIZE_MAX;
        }
    }
    if (s == LITRYN_OK && admission.answers)
    {
        s = answers_build(a, admission.lineage, answers_domain, &given, admission.answers);
    }
done:
    litryn_vector_destroy(&given);
    litryn_deallocate(a, positions, placement_bytes, _Alignof(placement));
    litryn_vector_destroy(&occurrences);
    if (s != LITRYN_OK)
    {
        litryn_forward_targets_destroy(&t);
    }
    else
    {
        *out = t;
    }
    return s;
}

litryn_result litryn_forward_targets_create(litryn_allocator a, const litryn_evaluated_view *view,
                                            const litryn_source *source,
                                            const litryn_syntax_tree *syntax,
                                            const litryn_authored_result *authored,
                                            litryn_forward_limits limits,
                                            litryn_forward_targets *out)
{
    return litryn_visual_targets_create(a, view, source, syntax, authored, limits,
                                        (litryn_visual_admission){0}, out);
}

litryn_result litryn_visual_authority_content(const litryn_forward_targets *targets,
                                              const litryn_evaluated_snapshot *view,
                                              const litryn_authored_result *authored, size_t index,
                                              litryn_authored_handle *out)
{
    if (!targets || !view || !authored || !out || index >= targets->authorities.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_visual_authority *authority =
        &((const litryn_visual_authority *)targets->authorities.data)[index];
    if (targets->story_authored)
    {
        if (targets->story_source != view->story_source || targets->story_authored != authored ||
            !litryn_authored_handle_equal(view->story_content, targets->story_content) ||
            view->story_authored != authored ||
            targets->identity.publication != view->identity.publication ||
            targets->identity.evaluation != view->identity.evaluation ||
            targets->identity.revision != view->identity.revision ||
            targets->identity.source_id.value != view->identity.source_id.value ||
            targets->identity.source_length != view->identity.source_length)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
    }
    if (authority->kind == LITRYN_VISUAL_FORWARD_INPUT)
    {
        if (authority->scope.forward >= view->forward_count ||
            view->forwards[authority->scope.forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = view->forwards[authority->scope.forward].reference.content;
        return LITRYN_OK;
    }
    if (authority->kind != LITRYN_VISUAL_DIRECT_STORY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!targets->story_authored ||
        !litryn_authored_handle_equal(authority->scope.content, targets->story_content))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_node_info node;
    litryn_result s = litryn_authored_result_node(authored, targets->story_content, &node);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (node.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = targets->story_content;
    return LITRYN_OK;
}

/* The target beside source byte `at` of an authority: an inline object's (LANGUAGE_12 §5) ending
 * there (`before`) or starting there, or a displayed Text's. SIZE_MAX for none. */
static size_t target_beside(const litryn_forward_targets *t, const litryn_authored_result *authored,
                            size_t authority, size_t at, bool before,
                            litryn_forward_target_kind kind)
{
    const litryn_forward_target *all = t->targets.data;
    for (size_t i = 0; i < t->targets.length; ++i)
    {
        /* A Text showing nothing (an edge space layout suppresses) is no neighbour to type in. */
        if (all[i].kind != kind || all[i].authority != authority || all[i].scoped ||
            (kind == LITRYN_FORWARD_TARGET_TEXT && !all[i].logical_length))
        {
            continue;
        }
        litryn_authored_origin whole = all[i].marker_origin;
        if (kind == LITRYN_FORWARD_TARGET_TEXT &&
            litryn_edit_node_whole(authored, all[i].owner, &whole) != LITRYN_OK)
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

/* An inline object's deletion (LANGUAGE_12 §5): the anchored planner over its whole construct. */
static litryn_result
object_delete(litryn_allocator a, litryn_authored_text_edit_request r,
              litryn_authored_handle content, const litryn_forward_target *object,
              litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
              litryn_authored_edit_disposition *disposition,
              litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *work)
{
    r.target = object->owner;
    /* Its realized item is one object of its line. */
    r.realized = (litryn_authored_realized){realized_self, object};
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

litryn_result litryn_forward_target_plan(
    litryn_allocator a, const litryn_forward_targets *t, const litryn_evaluated_view *view,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *authored, size_t id, litryn_authored_edit_selection selection,
    unsigned action, litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **plan,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work)
{
    if (!t || t->view != view || !plan || !disposition || !capability || id >= t->targets.length ||
        action > 3 || (action && (length || (action != 1 && selection.length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v;
    litryn_result s = litryn_evaluated_get(view, &v);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = association(&v, source, authored);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_forward_target target = ((const litryn_forward_target *)t->targets.data)[id];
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
        content = target.scope; /* A collected endnote's body, planned on its own. */
    }
    else if (target.kind == LITRYN_FORWARD_TARGET_BLANKLINE && action <= 1)
    {
        /* Typing is planned in the Content its target was proved in: the \block's body that holds
         * it. Backspace and Delete stay in the story's Content, whose join planner reaches into
         * the \block itself (paragraph_join_in_block). */
        s = block_content(source, authored, content, target.marker_origin, &content);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    litryn_authored_text_edit_request r = request(&v, source, syntax, authored, target.owner);
    r.replacement = bytes;
    r.replacement_length = length;
    r.selection = selection;
    r.line_ending = ending;
    if (target.kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        /* An inline object's stops (LANGUAGE_12 §5) are its construct's ends. Backspace after it
         * or Delete before it removes it; any other edit there is its neighbouring Text's, at
         * the same byte. With no displayed Text beside that end (an object last or first in its
         * paragraph, or beside another object or a scope), typed text is written there, a Text of
         * its own; other edits there refuse. */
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
            return object_delete(a, r, content,
                                 &((const litryn_forward_target *)t->targets.data)[object], limits,
                                 plan, disposition, capability, work);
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
         * its \block wrapper, or of a table's written \cell (LANGUAGE_12 §8), whose gap the target
         * was proved with. */
        const litryn_authored_handle scope =
            target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY ? target.owner : content;
        s = litryn_authored_content_structure_plan_create(
            a, &r,
            (litryn_authored_content_scope){
                .content = scope, .records = limits.planner_records, .bytes = limits.planner_bytes},
            action ? (litryn_authored_content_action)(action - 1) : LITRYN_AUTHORED_CONTENT_REPLACE,
            &prepared, &outcome, &admitted, &measured);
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
    if (!targets || targets->view != view || !out || first >= targets->targets.length ||
        last >= targets->targets.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot snapshot;
    litryn_result status = litryn_evaluated_get(view, &snapshot);
    if (status == LITRYN_OK)
    {
        status = association(&snapshot, source, authored);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_forward_target *t = targets->targets.data;
    /* An inline object's ends (LANGUAGE_12 §5) are a range's too: the anchored planner's. */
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
