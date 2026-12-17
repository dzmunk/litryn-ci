#include "forward_targets.h"
#include "authored_profile.h"
#include "hash_slot.h"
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
        litryn_vector_destroy(&t->chunk_targets);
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
    size_t k = litryn_hash_slot(token, a->slots - 1);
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

/* A table of answers, copied. */
static litryn_result answers_copy(litryn_allocator allocator, const litryn_visual_answers *from,
                                  litryn_visual_answers *out)
{
    litryn_visual_answers a = {.allocator = allocator,
                               .lineage = from->lineage,
                               .domain = from->domain,
                               .slots = from->slots,
                               .count = from->count};
    if (!from->slots)
    {
        *out = a;
        return LITRYN_OK;
    }
    TRY(litryn_allocate(allocator, a.slots * sizeof(*a.tokens), _Alignof(litryn_u64),
                        (void **)&a.tokens));
    litryn_result s = litryn_allocate(allocator, a.slots, 1, (void **)&a.capable);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(allocator, a.tokens, a.slots * sizeof(*a.tokens), _Alignof(litryn_u64));
        return s;
    }
    memcpy(a.tokens, from->tokens, a.slots * sizeof(*a.tokens));
    memcpy(a.capable, from->capable, a.slots);
    *out = a;
    return LITRYN_OK;
}

/* An empty table with room for n tokens. */
static litryn_result answers_sized(litryn_allocator allocator, litryn_u64 lineage,
                                   const void *domain, size_t n, litryn_visual_answers *out)
{
    litryn_visual_answers a = {.allocator = allocator, .lineage = lineage, .domain = domain};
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
    *out = a;
    return LITRYN_OK;
}

/* The tokens of `count` targets, each a capable answer, as a table. */
static litryn_result answers_of(litryn_allocator allocator, const litryn_visual_answers *like,
                                const litryn_forward_target *targets, size_t count,
                                litryn_visual_answers *out)
{
    TRY(answers_sized(allocator, like->lineage, like->domain, count, out));
    for (size_t k = 0; k < count; ++k)
    {
        if (targets[k].token)
        {
            const size_t slot = answer_slot(out, targets[k].token);
            out->count += !out->tokens[slot];
            out->tokens[slot] = targets[k].token;
            out->capable[slot] = 1;
        }
    }
    return LITRYN_OK;
}

/* The table `from` would be with the same answers under other tokens: every one of its entries a
 * capable answer for one of `was`'s tokens, and nothing else, held now for `now`'s tokens. False
 * when `from` holds anything else. */
static litryn_result answers_moved(litryn_allocator allocator, const litryn_visual_answers *from,
                                   const litryn_forward_target *was, size_t was_count,
                                   const litryn_forward_target *now, size_t count,
                                   litryn_visual_answers *out, bool *moved)
{
    *moved = false;
    for (size_t k = 0; k < was_count; ++k)
    {
        if (was[k].token && answer_of(from, was[k].token) != 1)
        {
            return LITRYN_OK;
        }
    }
    if (!from->slots)
    {
        TRY(answers_copy(allocator, from, out));
        *moved = true; /* No Text keyed before, none now (translated). */
        return LITRYN_OK;
    }
    /* As many Texts as entries: the last table held these targets' answers and nothing else. */
    litryn_visual_answers held = {0};
    TRY(answers_of(allocator, from, was, was_count, &held));
    const bool all = held.count == from->count;
    litryn_visual_answers_destroy(&held);
    if (all)
    {
        TRY(answers_of(allocator, from, now, count, out));
        *moved = true;
    }
    return LITRYN_OK;
}

/* The answers given, as a table of their own (each pair a token and its answer). */
static litryn_result answers_build(litryn_allocator allocator, litryn_u64 lineage,
                                   const void *domain, const litryn_vector *given,
                                   litryn_visual_answers *out)
{
    const litryn_u64 *pairs = given->data;
    const size_t n = given->length / 2;
    litryn_visual_answers a;
    TRY(answers_sized(allocator, lineage, domain, n, &a));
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
        if (paragraph->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || paragraph->transient)
        {
            if (paragraph->identity.occurrence >= v->occurrence_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t caret = paragraph->logical_start + paragraph->logical_length;
            include(&p[paragraph->identity.occurrence], caret, caret);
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

/* A scope whose body holds paragraphs of its text owner's flow: a \block, a \quote, a \title, an
 * \author, an \item, a \cell or a \row of bare cells; and a \list or a \table, whose body holds
 * those alone (*holder false). An inline body holds no blank line (LANGUAGE §12). */
static bool flow_scope_name(const char *name, size_t length, bool *holder)
{
    static const char *const names[] = {"list",  "table",  "row",  "block", "quote",
                                        "title", "author", "item", "cell"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
    {
        if (strlen(names[i]) == length && !memcmp(name, names[i], length))
        {
            *holder = i > 1;
            return true;
        }
    }
    return false;
}

/* The body of `call`, a flow scope, when it holds `marker`: *found, and whether it is a `holder` of
 * paragraphs. */
static litryn_result scope_body(const litryn_source *source, const litryn_authored_result *a,
                                litryn_authored_handle call, litryn_authored_origin marker,
                                litryn_authored_handle *body, bool *holder, bool *found)
{
    *found = false;
    litryn_authored_node_info cn;
    litryn_authored_origin whole;
    TRY(litryn_authored_result_node(a, call, &cn));
    if (cn.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    TRY(node_whole(a, call, &whole));
    if (!holds(whole, marker))
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info info;
    size_t segments = 0;
    litryn_authored_origin name;
    char spelled[6];
    TRY(litryn_authored_result_construct(a, call, &info));
    if (!info.has_name ||
        litryn_authored_result_name_segment_count(a, info.name, &segments) != LITRYN_OK ||
        segments != 1 || litryn_authored_result_name_segment(a, info.name, 0, &name) != LITRYN_OK ||
        name.length < 3 || name.length > 6 || name.source_entry != 0 ||
        litryn_source_copy(source, litryn_source_revision(source), name.start, name.length,
                           spelled) != LITRYN_OK ||
        !flow_scope_name(spelled, name.length, holder))
    {
        return LITRYN_OK;
    }
    for (size_t e = 0; !*found && e < cn.entry_count; ++e)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(a, call, e, &entry));
        litryn_authored_node_info en;
        TRY(litryn_authored_result_node(a, entry.target, &en));
        TRY(node_whole(a, entry.target, &whole));
        if (en.kind == LITRYN_AUTHORED_CONTENT && holds(whole, marker))
        {
            *body = entry.target;
            *found = true;
        }
    }
    return LITRYN_OK;
}

/* The Content that owns `marker` among `content` and the bodies of the flow scopes
 * standing in its paragraphs (LANGUAGE §6: a text owner's text may be wrapped in blocks);
 * `content` itself when the marker is not inside one. */
static litryn_result block_content(const litryn_source *source, const litryn_authored_result *a,
                                   litryn_authored_handle content, litryn_authored_origin marker,
                                   litryn_authored_handle *out)
{
    *out = content;
    litryn_authored_handle at = content;
    for (unsigned depth = 0; depth < 32; ++depth)
    {
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(a, at, &n));
        bool deeper = false, holder = false;
        litryn_authored_handle body = litryn_authored_handle_null();
        for (size_t i = 0; !deeper && i < n.child_count; ++i)
        {
            litryn_authored_handle child;
            litryn_authored_origin whole;
            TRY(litryn_authored_result_child(a, at, i, &child));
            TRY(node_whole(a, child, &whole));
            if (!holds(whole, marker))
            {
                continue;
            }
            litryn_authored_node_info cn;
            TRY(litryn_authored_result_node(a, child, &cn));
            if (cn.kind != LITRYN_AUTHORED_PARAGRAPH)
            {
                TRY(scope_body(source, a, child, marker, &body, &holder, &deeper));
                continue;
            }
            for (size_t j = 0; !deeper && j < cn.child_count; ++j)
            {
                litryn_authored_handle call;
                TRY(litryn_authored_result_child(a, child, j, &call));
                TRY(scope_body(source, a, call, marker, &body, &holder, &deeper));
            }
        }
        if (!deeper)
        {
            return LITRYN_OK;
        }
        at = body;
        *out = holder ? body : *out;
    }
    return LITRYN_OK;
}

/* The body Content of the collected note whose text an occurrence is in, else null. A mark has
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

/* A note's mark, a \\ref, a \\page-number or a \\page-count written in this text: its generated
 * label (a mapping of its occurrence) is one inline object of its paragraph for editing
 * (LANGUAGE §5), owned by its construct, whose two ends are its stops; nothing inside the label
 * is one, and its bytes are never the label's. A note's label where the note is collected (the
 * marker its body hangs from, `marker`) stays read-only. *construct is null otherwise. */
static litryn_result field_object(const litryn_evaluated_snapshot *v,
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
    const litryn_content_occurrence *o = &v->occurrences[m->owner.occurrence].source;
    if (o->owner.domain != LITRYN_FLOW_AUTHORED || o->invocation ||
        !litryn_authored_handle_is_valid(o->authored))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, o->authored, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info call;
    TRY(litryn_authored_result_construct(authored, o->authored, &call));
    const litryn_authored_core_form core = call.core_form;
    if (!call.complete ||
        (core != LITRYN_AUTHORED_CORE_NOTE && core != LITRYN_AUTHORED_CORE_REF &&
         core != LITRYN_AUTHORED_CORE_PAGE_NUMBER && core != LITRYN_AUTHORED_CORE_PAGE_COUNT &&
         core != LITRYN_AUTHORED_CORE_TODAY) ||
        (core == LITRYN_AUTHORED_CORE_NOTE && marker))
    {
        return LITRYN_OK;
    }
    TRY(node_whole(authored, o->authored, whole));
    if (whole->length && !whole->source_entry) /* Another file of a book: not this Source. */
    {
        *construct = o->authored;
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

/* What answering a Text's admission reads and charges: one per capture, shared by its Texts. */
typedef struct text_answering
{
    litryn_allocator a;
    const litryn_evaluated_snapshot *v;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
    litryn_forward_limits limits;
    const litryn_visual_admission *admission;
    size_t planner_bytes;
    const void **answers_domain;
    litryn_vector *given; /* Token and answer pairs, for the next capture. */
} text_answering;

/* Whether the Text a mapping holds is an editing target (*capable), with the note body it is
 * planned in when it stands in one (*noted) and its locator token when its answer is kept under
 * one (*token, zero for none). A direct Text's answer is taken from the story's last answers when
 * they are of this domain and lineage (verify queries and compares), and given to the next. */
static litryn_result text_answer(const text_answering *c, litryn_forward_targets *t,
                                 const litryn_evaluated_mapping *m, size_t occurrence, bool root,
                                 litryn_authored_handle scope, bool *capable,
                                 litryn_authored_handle *noted, litryn_u64 *token)
{
    const litryn_visual_admission *admission = c->admission;
    litryn_authored_text_edit_request r =
        request(c->v, c->source, c->syntax, c->authored, m->source.text);
    *noted = litryn_authored_handle_null();
    *token = 0;
    *capable = false;
    if (root)
    {
        TRY(note_scope(c->v, c->authored, occurrence, &t->visits, c->limits.visits, noted));
    }
    const litryn_authored_handle planned = litryn_authored_handle_is_valid(*noted) ? *noted : scope;
    litryn_authored_edit_capability cap;
    litryn_authored_edit_measurement work;
    /* Reserve both independently bounded planner traversal counters before querying, then charge
     * their actual visits. No query can overrun the remaining aggregate projection allowance. */
    size_t records = (c->limits.visits - t->visits) / 2;
    if (records > c->limits.planner_records)
    {
        records = c->limits.planner_records;
    }
    if (!records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result s = LITRYN_OK;
    /* A literal payload is its own bytes: a target with no structure to prove. The planner for it
     * (literal_edit in the session) needs none of the prose planner's evidence. */
    litryn_authored_text_fragment first;
    if (litryn_authored_result_text_fragment(c->authored, m->source.text, 0, &first) == LITRYN_OK &&
        first.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
    {
        cap = LITRYN_AUTHORED_EDIT_CAPABLE;
        work = (litryn_authored_edit_measurement){0};
    }
    else
    {
        struct
        {
            const void *domain;
            litryn_u64 token;
        } locator = {0};

        const bool keyed = admission->answers && root && admission->lineage && admission->locate &&
                           admission->locate(admission->locate_user, m->source.text,
                                             &locator.domain, &locator.token) &&
                           locator.token &&
                           (!*c->answers_domain || *c->answers_domain == locator.domain);
        const int kept = keyed && admission->previous &&
                                 admission->previous->lineage == admission->lineage &&
                                 admission->previous->domain == locator.domain
                             ? answer_of(admission->previous, locator.token)
                             : -1;
        if (kept >= 0 && !admission->verify_answers)
        {
            cap = kept ? LITRYN_AUTHORED_EDIT_CAPABLE : LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            work = (litryn_authored_edit_measurement){0};
            ++t->answers_kept;
        }
        else
        {
            litryn_authored_edit_selection selection;
            s = litryn_authored_content_text_query(
                c->a, &r,
                (litryn_authored_content_scope){
                    .content = planned, .records = records, .bytes = c->planner_bytes},
                &selection, &cap, &work);
            if (s == LITRYN_OK && kept >= 0 && (kept == 1) != (cap == LITRYN_AUTHORED_EDIT_CAPABLE))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* A kept answer the query refutes. */
            }
        }
        if (s == LITRYN_OK && keyed)
        {
            *c->answers_domain = locator.domain;
            *token = locator.token;
            const litryn_u64 pair[2] = {locator.token,
                                        cap == LITRYN_AUTHORED_EDIT_CAPABLE ? 1u : 0u};
            s = litryn_vector_append(c->given, pair, 2);
        }
    }
    s = s == LITRYN_OK ? charge(&t->visits, work.authored_records_inspected, c->limits.visits) : s;
    s = s == LITRYN_OK ? charge(&t->visits, work.syntax_records_inspected, c->limits.visits) : s;
    s = s == LITRYN_OK ? charge(&t->planner_records, work.authored_records_inspected, SIZE_MAX) : s;
    s = s == LITRYN_OK ? charge(&t->planner_records, work.syntax_records_inspected, SIZE_MAX) : s;
    s = s == LITRYN_OK ? charge(&t->planner_bytes, work.context_bytes_inspected, SIZE_MAX) : s;
    *capable = s == LITRYN_OK && cap == LITRYN_AUTHORED_EDIT_CAPABLE;
    return s;
}

/* Whether two captures' targets are equal, field by field. */
static bool targets_equal(const litryn_forward_targets *x, const litryn_forward_targets *y)
{
    if (x->targets.length != y->targets.length || x->mappings.length != y->mappings.length ||
        x->paragraphs.length != y->paragraphs.length ||
        x->authorities.length != y->authorities.length ||
        x->chunk_targets.length != y->chunk_targets.length ||
        memcmp(x->mappings.data, y->mappings.data, x->mappings.length * sizeof(size_t)) ||
        memcmp(x->paragraphs.data, y->paragraphs.data, x->paragraphs.length * sizeof(size_t)) ||
        memcmp(x->chunk_targets.data, y->chunk_targets.data,
               x->chunk_targets.length * sizeof(size_t)))
    {
        return false;
    }
    const litryn_forward_target *a = x->targets.data;
    const litryn_forward_target *b = y->targets.data;
    for (size_t i = 0; i < x->targets.length; ++i)
    {
        if (a[i].authority != b[i].authority || a[i].occurrence != b[i].occurrence ||
            a[i].logical_start != b[i].logical_start ||
            a[i].logical_length != b[i].logical_length ||
            !litryn_authored_handle_equal(a[i].owner, b[i].owner) || a[i].kind != b[i].kind ||
            a[i].paragraph != b[i].paragraph || a[i].gap_position != b[i].gap_position ||
            a[i].marker_origin.source_entry != b[i].marker_origin.source_entry ||
            a[i].marker_origin.start != b[i].marker_origin.start ||
            a[i].marker_origin.length != b[i].marker_origin.length ||
            a[i].marker_origin.role != b[i].marker_origin.role ||
            a[i].marker_origin.occurrence != b[i].marker_origin.occurrence ||
            !litryn_authored_handle_equal(a[i].scope, b[i].scope) || a[i].scoped != b[i].scoped ||
            a[i].token != b[i].token)
        {
            return false;
        }
    }
    const litryn_visual_authority *p = x->authorities.data;
    const litryn_visual_authority *q = y->authorities.data;
    for (size_t i = 0; i < x->authorities.length; ++i)
    {
        if (p[i].kind != q[i].kind ||
            (p[i].kind == LITRYN_VISUAL_FORWARD_INPUT
                 ? p[i].scope.forward != q[i].scope.forward
                 : !litryn_authored_handle_equal(p[i].scope.content, q[i].scope.content)))
        {
            return false;
        }
    }
    return true;
}

/* The Text an occurrence realizes in a view, when the target `x` held it in the view `was`: a kept
 * paragraph's Text is the node the same occurrence realizes now (its handle is this result's). */
static bool translated(const litryn_evaluated_snapshot *now, const litryn_evaluated_snapshot *was,
                       const litryn_forward_target *x, size_t shift, const litryn_edit_map *map,
                       const litryn_visual_admission *admission, const void *domain,
                       litryn_forward_target *out)
{
    /* Its occurrence now: moved by `shift` (modular), as its parent is. */
    const size_t o = x->occurrence + shift;
    if (x->occurrence >= was->occurrence_count || o >= now->occurrence_count)
    {
        return false;
    }
    if (x->kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        /* An object (a footnote's mark, a field, an inline object): its construct the same
         * node, its origin through the edit's map wherever it stands in the flow (NULL: not
         * known). */
        const litryn_content_occurrence *a = &was->occurrences[x->occurrence].source;
        const litryn_content_occurrence *b = &now->occurrences[o].source;
        size_t start = 0;
        const litryn_edit_side side =
            litryn_edit_map_side(map, LITRYN_EDIT_SOURCE, x->marker_origin.start, &start);
        if (x->scoped || x->token || x->marker_origin.source_entry ||
            (side != LITRYN_EDIT_BEFORE && side != LITRYN_EDIT_AFTER) ||
            !litryn_authored_handle_equal(x->owner, a->authored) ||
            a->owner.domain != b->owner.domain || a->parent == SIZE_MAX ||
            a->parent + shift != b->parent || a->call != b->call ||
            !litryn_authored_handle_equal(a->authored, b->authored))
        {
            return false;
        }
        *out = *x;
        out->occurrence = o;
        out->marker_origin.start = start;
        return true;
    }
    if (x->kind != LITRYN_FORWARD_TARGET_TEXT ||
        !litryn_authored_handle_equal(was->occurrences[x->occurrence].source.authored, x->owner))
    {
        return false;
    }
    const litryn_content_occurrence *a = &was->occurrences[x->occurrence].source;
    const litryn_content_occurrence *b = &now->occurrences[o].source;
    if (a->owner.domain != b->owner.domain || a->parent == SIZE_MAX ||
        a->parent + shift != b->parent || a->call != b->call)
    {
        return false; /* Not the same place in the realized tree. */
    }
    *out = *x;
    out->occurrence = o;
    out->owner = now->occurrences[o].source.authored;
    if (!litryn_authored_handle_is_valid(out->owner))
    {
        return false;
    }
    /* A kept answer's token is its Text's now: a Text lowered again holds a new one. */
    const void *at = NULL;
    litryn_u64 token = 0;
    const bool keyed = admission->answers && admission->locate &&
                       admission->locate(admission->locate_user, out->owner, &at, &token) &&
                       token && at == domain;
    out->token = keyed ? token : 0;
    return keyed == !!x->token;
}

/* The walk over a view's mappings that makes its targets (litryn_visual_targets_create), as one
 * mapping reads what those before it made: each occurrence's target (SIZE_MAX none yet, SIZE_MAX
 * - 1 a Text checked and not a target), the paragraph holding the mapping and the Content of the
 * authority last read. */
typedef struct mapping_walk
{
    const text_answering *c;
    bool read_only, direct_source;
    size_t capacity;
    size_t *index;
    size_t at, paragraph_at, content_of;
    litryn_authored_handle scope;
} mapping_walk;

/* Mapping i's target, made or lengthened, in t's mappings: SIZE_MAX when it is none. */
static litryn_result mapping_target(mapping_walk *w, litryn_forward_targets *t, size_t i)
{
    const litryn_evaluated_snapshot *v = w->c->v;
    const litryn_authored_result *authored = w->c->authored;
    size_t *mapped = t->mappings.data;
    mapped[i] = SIZE_MAX;
    const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(v, &w->at, i);
    const litryn_evaluated_mapping *m = &mapping;
    TRY(charge(&t->visits, 1, w->c->limits.visits));
    /* The paragraph holding this mapping, if any: a field's label in a list marker's is a
     * collected note's. */
    while (w->paragraph_at < v->paragraph_count &&
           v->paragraphs[w->paragraph_at].first_mapping +
                   v->paragraphs[w->paragraph_at].mapping_count <=
               i)
    {
        ++w->paragraph_at;
    }
    litryn_authored_handle field = litryn_authored_handle_null();
    litryn_authored_origin field_whole = {0};
    if (!w->read_only)
    {
        TRY(field_object(v, authored, &m->source,
                         w->paragraph_at < v->paragraph_count &&
                             v->paragraphs[w->paragraph_at].first_mapping <= i &&
                             v->paragraphs[w->paragraph_at].list_marker,
                         &field, &field_whole));
    }
    const bool is_field = litryn_authored_handle_is_valid(field);
    if (w->read_only ||
        (!is_field && (m->source.owner.domain != LITRYN_FLOW_AUTHORED ||
                       !litryn_authored_handle_is_valid(m->source.text) ||
                       m->source.origin.source_entry != 0))) /* Another file of a book. */
    {
        return LITRYN_OK;
    }
    const bool root = w->direct_source && m->forward == SIZE_MAX && m->component == SIZE_MAX;
    if (!root && (m->forward == SIZE_MAX ||
                  v->forwards[m->forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE))
    {
        return LITRYN_OK;
    }
    const size_t authority = root ? v->forward_count : m->forward;
    /* An authority's content depends on the authority alone: found once for a run of mappings
     * under it (almost every mapping of a story is under one). */
    if (authority != w->content_of)
    {
        TRY(litryn_visual_authority_content(t, v, authored, authority, &w->scope));
        w->content_of = authority;
    }
    const size_t occurrence = m->source.owner.occurrence;
    if (occurrence >= v->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (is_field)
    {
        /* A label of several mappings (several scalars, or two sharing one displayed unit, as
         * spaces a copied title collapses) is one object. */
        litryn_forward_target *last =
            t->targets.length ? &((litryn_forward_target *)t->targets.data)[t->targets.length - 1]
                              : NULL;
        const size_t last_end = last ? last->logical_start + last->logical_length : 0;
        if (last && last->kind == LITRYN_FORWARD_TARGET_OBJECT && last->occurrence == occurrence &&
            litryn_authored_handle_equal(last->owner, field) &&
            m->source.logical_start >= last->logical_start && m->source.logical_start <= last_end)
        {
            const size_t end = m->source.logical_start + m->source.logical_length;
            last->logical_length = (end > last_end ? end : last_end) - last->logical_start;
            mapped[i] = t->targets.length - 1;
            return LITRYN_OK;
        }
        if (t->targets.length == w->capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = occurrence,
                                              .logical_start = m->source.logical_start,
                                              .logical_length = m->source.logical_length,
                                              .owner = field,
                                              .kind = LITRYN_FORWARD_TARGET_OBJECT,
                                              .marker_origin = field_whole};
        mapped[i] = t->targets.length;
        return litryn_vector_append(&t->targets, &target, 1);
    }
    if (m->source.role == LITRYN_TEXT_ITEM_OBJECT)
    {
        /* An inline object (LANGUAGE §5): a target of its own, owned by its construct; its two
         * ends are its stops, and its planner proves what an edit there may do. */
        if (t->targets.length == w->capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = occurrence,
                                              .logical_start = m->source.logical_start,
                                              .logical_length = m->source.logical_length,
                                              .owner = m->source.text,
                                              .kind = LITRYN_FORWARD_TARGET_OBJECT,
                                              .marker_origin = m->source.origin};
        mapped[i] = t->targets.length;
        return litryn_vector_append(&t->targets, &target, 1);
    }
    size_t *index = w->index;
    if (index[occurrence] == SIZE_MAX)
    {
        index[occurrence] = SIZE_MAX - 1;
        bool capable = false;
        litryn_authored_handle noted = litryn_authored_handle_null();
        litryn_u64 token = 0;
        TRY(text_answer(w->c, t, m, occurrence, root, w->scope, &capable, &noted, &token));
        if (!capable)
        {
            return LITRYN_OK;
        }
        if (t->targets.length == w->capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        index[occurrence] = t->targets.length;
        const litryn_forward_target target = {.authority = authority,
                                              .occurrence = occurrence,
                                              .logical_start = m->source.logical_start,
                                              .owner = m->source.text,
                                              .scope = noted,
                                              .scoped = litryn_authored_handle_is_valid(noted),
                                              .token = token};
        TRY(litryn_vector_append(&t->targets, &target, 1));
    }
    if (index[occurrence] == SIZE_MAX - 1)
    {
        return LITRYN_OK;
    }
    litryn_forward_target *target = &((litryn_forward_target *)t->targets.data)[index[occurrence]];
    if (target->authority != authority ||
        !litryn_authored_handle_equal(target->owner, m->source.text))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t end = m->source.logical_start + m->source.logical_length;
    if (end > target->logical_start + target->logical_length)
    {
        target->logical_length = end - target->logical_start;
    }
    mapped[i] = index[occurrence];
    return LITRYN_OK;
}

/* The chunk the targets of the story's last capture were made from that this capture's chunk i
 * replaces (litryn_visual_local): *j that chunk and *moved how far its occurrences moved, or false
 * when chunk i is made again. */
static bool chunk_kept(const litryn_visual_local *local, const litryn_evaluated_snapshot *v,
                       const litryn_evaluated_snapshot *x, size_t i, size_t *j, size_t *moved)
{
    *moved = 0;
    if (local->by_chunk)
    {
        for (size_t k = 0; k < local->made_count; ++k)
        {
            if (local->made[k] == i)
            {
                return false;
            }
        }
        *j = i;
        return true;
    }
    const size_t P = local->paragraph, N = local->count, M = local->was_count;
    if (i >= P && i < P + N)
    {
        return false;
    }
    *j = i < P ? i : i - N + M;
    *moved = i < P ? 0 : v->occurrence_count - x->occurrence_count; /* Modular. */
    return true;
}

/* A run of kept chunks whose mappings are yet to be moved: the last ones' [from, end), those of
 * its first chunk [from, head), at `to`; its last targets from `first`, now at `at`; `next` the
 * last chunk after it, SIZE_MAX for no run. */
typedef struct mapping_run
{
    size_t from, head, end, to, first, at, next;
} mapping_run;

/* A run's mappings, each naming its target moved with the run: false when one names a target
 * before the run's. A mapping names a target its own chunk or an earlier one made (a Text over
 * several paragraphs, in order), so only the run's first chunk can name one before it. */
static bool mappings_moved(const size_t *restrict was_mapped, size_t *restrict mapped,
                           const mapping_run *r)
{
    for (size_t k = r->from; k < r->head; ++k)
    {
        if (was_mapped[k] != SIZE_MAX && was_mapped[k] < r->first)
        {
            return false;
        }
    }
    if (r->from == r->end)
    {
        return true; /* No mapping: the arrays may be none either. */
    }
    const size_t shift = r->at - r->first; /* Modular: exact either way. */
    const size_t *in = was_mapped + r->from;
    size_t *out = mapped + r->to;
    if (!shift)
    {
        memcpy(out, in, (r->end - r->from) * sizeof(*in));
        return true;
    }
    for (const size_t *stop = was_mapped + r->end; in != stop; ++in, ++out)
    {
        *out = *in == SIZE_MAX ? SIZE_MAX : *in + shift;
    }
    return true;
}

/* An edit's targets (litryn_visual_local): the story's last ones, moved, for every chunk the edit
 * kept, and each chunk it made again made as a full capture makes it (mapping_target). Every last
 * target must be one of a chunk's mappings, its Text no other chunk's, and every Text made
 * answered as capable. *taken is false, and *t, the given answers and every counter as they were,
 * when the last ones cannot be taken. */
static litryn_result chunks_taken(const text_answering *c, litryn_forward_targets *t,
                                  mapping_walk *w, bool *taken)
{
    *taken = false;
    const litryn_visual_admission *admission = c->admission;
    const litryn_visual_local *local = admission->local;
    const litryn_forward_targets *prev = local->previous;
    const litryn_evaluated_snapshot *v = c->v;
    const litryn_evaluated_snapshot *x = local->view;
    const size_t chunks = v->paragraph_count + 1;
    const size_t was_chunks = x ? x->paragraph_count + 1 : 0;
    const size_t *ct = prev && prev->chunk_targets.length ? prev->chunk_targets.data : NULL;
    if (!prev || !x || !ct || prev->chunk_targets.length != was_chunks + 1 ||
        ct[was_chunks] != prev->targets.length || v->records.chunk_count != chunks ||
        x->records.chunk_count != was_chunks || v->forward_count || x->forward_count ||
        prev->mappings.length != x->mapping_count || prev->authorities.length != 1 ||
        t->authorities.length != 1 || t->chunk_targets.capacity < chunks + 1 ||
        (local->by_chunk
             ? x->paragraph_count != v->paragraph_count ||
                   x->occurrence_count != v->occurrence_count
             : local->paragraph > v->paragraph_count ||
                   local->count > v->paragraph_count - local->paragraph ||
                   local->paragraph > x->paragraph_count ||
                   local->was_count > x->paragraph_count - local->paragraph ||
                   x->paragraph_count - local->was_count != v->paragraph_count - local->count))
    {
        return LITRYN_OK;
    }
    /* Answers are taken whole: the table the last capture gave, of this lineage. */
    const litryn_visual_answers *was_answers = admission->previous;
    if (admission->answers &&
        (!was_answers || !admission->lineage || was_answers->lineage != admission->lineage))
    {
        return LITRYN_OK;
    }
    const void *domain_of = was_answers ? was_answers->domain : NULL;
    const litryn_forward_target *was = prev->targets.data;
    const size_t *was_mapped = prev->mappings.data;
    const size_t visits = t->visits, kept = t->answers_kept, records = t->planner_records,
                 bytes = t->planner_bytes, given = c->given->length;
    const void *domain = *c->answers_domain;
    size_t *index = w->index;
    for (size_t k = 0; k < v->occurrence_count; ++k)
    {
        index[k] = SIZE_MAX;
    }
    t->mappings.length = v->mapping_count;
    size_t *mapped = t->mappings.data;
    size_t *starts = t->chunk_targets.data;
    litryn_result s = LITRYN_OK;
    bool fits = true;
    size_t moved_targets = 0;
    mapping_run run = {.next = SIZE_MAX};
    for (size_t i = 0; fits && s == LITRYN_OK && i < chunks; ++i)
    {
        starts[i] = t->targets.length;
        const size_t m0 = v->records.chunks[i].mapping;
        const size_t m1 = i + 1 < chunks ? v->records.chunks[i + 1].mapping : v->mapping_count;
        size_t j = 0;
        size_t moved = 0;
        const bool kept_chunk = chunk_kept(local, v, x, i, &j, &moved);
        if (run.next != SIZE_MAX && (!kept_chunk || j != run.next))
        {
            fits = mappings_moved(was_mapped, mapped, &run);
            run.next = SIZE_MAX;
        }
        if (!fits)
        {
            break;
        }
        if (!kept_chunk)
        {
            /* Made as a full capture makes it, its Texts no kept chunk's. */
            w->at = i;
            w->paragraph_at = i < v->paragraph_count ? i : v->paragraph_count;
            for (size_t k = m0; s == LITRYN_OK && k < m1; ++k)
            {
                s = mapping_target(w, t, k);
                fits = fits && (mapped[k] == SIZE_MAX || mapped[k] >= starts[i]);
            }
            if (s != LITRYN_OK)
            {
                break;
            }
            /* Its Texts, against the last target before it and the next kept chunk's first. */
            const litryn_forward_target *made = t->targets.data;
            size_t next = 0;
            size_t next_moved = 0;
            const bool kept_next = i + 1 < chunks &&
                                   chunk_kept(local, v, x, i + 1, &next, &next_moved) &&
                                   ct[next] < ct[next + 1];
            for (size_t k = starts[i]; fits && s == LITRYN_OK && k < t->targets.length; ++k)
            {
                fits =
                    made[k].kind != LITRYN_FORWARD_TARGET_TEXT ||
                    ((!starts[i] || made[starts[i] - 1].occurrence != made[k].occurrence) &&
                     (!kept_next || was[ct[next]].occurrence + next_moved != made[k].occurrence));
            }
            for (size_t k = m0; fits && k < m1; ++k)
            {
                if (mapped[k] != SIZE_MAX && !made[mapped[k]].logical_length)
                {
                    mapped[k] = SIZE_MAX; /* Empty or suppressed: no target. */
                }
            }
            continue;
        }
        /* Kept: its last targets and mappings, moved. */
        const size_t first = ct[j], end = ct[j + 1];
        const size_t w0 = x->records.chunks[j].mapping;
        const size_t w1 = j + 1 < was_chunks ? x->records.chunks[j + 1].mapping : x->mapping_count;
        if (first > end || end - first > w->capacity - t->targets.length || w1 - w0 != m1 - m0 ||
            (i >= v->paragraph_count && first != end))
        {
            fits = false;
            break;
        }
        const size_t logical =
            i < v->paragraph_count
                ? v->paragraphs[i].logical_start - x->paragraphs[j].logical_start /* Modular. */
                : 0;
        litryn_forward_target *now =
            end > first ? (litryn_forward_target *)t->targets.data + t->targets.length : NULL;
        for (size_t k = first; fits && s == LITRYN_OK && k < end; ++k, ++now)
        {
            fits = translated(v, x, &was[k], moved, local->map, admission, domain_of, now);
            now->logical_start += logical;
            if (fits && now->scoped)
            {
                s = note_scope(v, c->authored, now->occurrence, &t->visits, c->limits.visits,
                               &now->scope);
                fits = litryn_authored_handle_is_valid(now->scope);
            }
        }
        if (run.next == SIZE_MAX)
        {
            run = (mapping_run){
                .from = w0, .head = w1, .to = m0, .first = first, .at = t->targets.length};
        }
        run.end = w1;
        run.next = j + 1;
        t->targets.length += fits ? end - first : 0;
        moved_targets += end - first;
    }
    if (fits && s == LITRYN_OK && run.next != SIZE_MAX)
    {
        fits = mappings_moved(was_mapped, mapped, &run);
    }
    /* The Texts made, each answered as capable: the table holds every answer the full capture's
     * would. */
    const litryn_u64 *pairs = c->given->data;
    for (size_t k = given; fits && k < c->given->length; k += 2)
    {
        fits = pairs[k + 1] == 1;
    }
    fits = fits && (!admission->answers || c->given->length == given ||
                    (was_answers && was_answers->domain == *c->answers_domain));
    litryn_visual_answers answers = {0};
    if (s == LITRYN_OK && fits && admission->answers)
    {
        s = answers_moved(c->a, was_answers, was, prev->targets.length, t->targets.data,
                          t->targets.length, &answers, &fits);
    }
    if (s == LITRYN_OK && fits)
    {
        starts[chunks] = t->targets.length;
        t->chunk_targets.length = chunks + 1;
        size_t *paragraphs = t->paragraphs.data;
        for (size_t i = 0; i < v->paragraph_count; ++i)
        {
            paragraphs[i] = SIZE_MAX;
        }
        t->paragraphs.length = v->paragraph_count;
        /* What the full capture charges for its passes, with every other Text's answer kept. */
        const size_t passes[] = {1, v->mapping_count, v->paragraph_count, v->mapping_count};
        for (size_t k = 0; s == LITRYN_OK && k < sizeof(passes) / sizeof(*passes); ++k)
        {
            s = charge(&t->visits, passes[k], c->limits.visits);
        }
        if (admission->answers)
        {
            *admission->answers = answers;
            answers = (litryn_visual_answers){0};
        }
        if (s == LITRYN_OK)
        {
            t->answers_kept += moved_targets;
            t->taken = moved_targets;
            *taken = true;
        }
        return s;
    }
    litryn_visual_answers_destroy(&answers);
    /* Not taken: as it was. */
    t->targets.length = 0;
    t->mappings.length = 0;
    t->paragraphs.length = 0;
    t->chunk_targets.length = 0;
    t->visits = visits;
    t->answers_kept = kept;
    t->planner_records = records;
    t->planner_bytes = bytes;
    c->given->length = given;
    *c->answers_domain = domain;
    return s;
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
    bool margin_text = false, footer = false;
    if (admission.kind == LITRYN_VISUAL_ADMIT_STORY)
    {
        litryn_publishing_view model;
        s = litryn_publishing_get(admission.publishing, &model);
        /* Repeated text is admitted only as the header or footer its page shows written there. */
        if (s != LITRYN_OK || admission.story >= model.story_count ||
            (model.stories[admission.story].instance &&
             !litryn_publishing_margin_text_written(&model, admission.story)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        margin_text = model.stories[admission.story].instance != 0;
        footer = model.stories[admission.story].margin_text == LITRYN_PUBLISHING_FOOTER_TEXT;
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
    /* An allowance beyond what remains is only what remains (DEVELOPMENT "No artificial limits").
     */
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
            authority.kind = margin_text ? LITRYN_VISUAL_MARGIN_TEXT : LITRYN_VISUAL_DIRECT_STORY;
            authority.footer = footer;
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
    const bool chunked = v.paragraph_count && v.records.chunk_count == v.paragraph_count + 1;
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&t.chunk_targets, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK && chunked)
    {
        s = reserve(&t.chunk_targets, v.records.chunk_count + 1);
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
    const text_answering answering = {.a = a,
                                      .v = &v,
                                      .source = source,
                                      .syntax = syntax,
                                      .authored = authored,
                                      .limits = limits,
                                      .admission = &admission,
                                      .planner_bytes = planner_bytes,
                                      .answers_domain = &answers_domain,
                                      .given = &given};
    occurrences.length = v.occurrence_count;
    mapping_walk walk = {.c = &answering,
                         .read_only = read_only,
                         .direct_source = direct_source,
                         .capacity = capacity,
                         .index = occurrences.data,
                         .content_of = SIZE_MAX};
    if (admission.local && !read_only && direct_source && chunked)
    {
        bool taken = false;
        s = chunks_taken(&answering, &t, &walk, &taken);
        if (s == LITRYN_OK && taken && admission.verify_answers)
        {
            /* The independent check: the same capture made in full. */
            litryn_visual_answers answers = {0};
            litryn_forward_targets full = {0};
            litryn_visual_admission whole = admission;
            whole.local = NULL;
            whole.answers = admission.answers ? &answers : NULL;
            s = litryn_visual_targets_create(a, view, source, syntax, authored, limits, whole,
                                             &full);
            if (s == LITRYN_OK && !targets_equal(&t, &full))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_forward_targets_destroy(&full);
            litryn_visual_answers_destroy(&answers);
        }
        if (s != LITRYN_OK || taken)
        {
            goto done;
        }
    }
    t.mappings.length = v.mapping_count;
    walk.at = walk.paragraph_at = 0;
    size_t *index = occurrences.data;
    for (size_t i = 0; i < v.occurrence_count; ++i)
    {
        index[i] = SIZE_MAX;
    }
    size_t *mapped = t.mappings.data;
    size_t chunk = 0; /* The next chunk whose first target is to be recorded. */
    size_t *chunk_targets = t.chunk_targets.data;
    for (size_t i = 0; i < v.mapping_count; ++i)
    {
        while (chunked && chunk < v.records.chunk_count && v.records.chunks[chunk].mapping <= i)
        {
            chunk_targets[chunk++] = t.targets.length;
        }
        s = mapping_target(&walk, &t, i);
        if (s != LITRYN_OK)
        {
            goto done;
        }
    }
    while (chunked && chunk <= v.records.chunk_count)
    {
        chunk_targets[chunk++] = t.targets.length;
    }
    t.chunk_targets.length = chunked ? v.records.chunk_count + 1 : 0;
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
        if (read_only || p->object ||
            (p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && !p->transient))
        {
            continue;
        }
        if (p->identity.occurrence >= v.occurrence_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        const size_t forward = v.occurrences[p->identity.occurrence].forward;
        const bool root = direct_source && forward == SIZE_MAX &&
                          v.occurrences[p->identity.occurrence].component == SIZE_MAX;
        if (!root &&
            (forward == SIZE_MAX || v.forwards[forward].state != LITRYN_EVALUATED_FORWARD_UNIQUE))
        {
            continue;
        }
        const size_t authority = root ? v.forward_count : forward;
        if (p->transient && !p->marker_origin.length)
        {
            /* The empty body itself is the target: a gap, not a source marker. */
            if (t.targets.length == capacity || blanks == limits.blank_targets)
            {
                s = LITRYN_ERROR_LIMIT;
                goto done;
            }
            const litryn_authored_handle story = p->owner;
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
                .authority = authority,
                .occurrence = p->identity.occurrence,
                .logical_start = p->logical_start + p->logical_length,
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
        litryn_authored_handle content;
        s = litryn_visual_authority_content(&t, &v, authored, authority, &content);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        /* A blank line in a note's text is its note's, planned on its own, and one inside the
         * \\block wrapping a story's text is its block's. */
        litryn_authored_handle noted;
        s = note_scope(&v, authored, p->identity.occurrence, &t.visits, limits.visits, &noted);
        if (s != LITRYN_OK)
        {
            goto done;
        }
        const bool scoped = litryn_authored_handle_is_valid(noted);
        content = scoped ? noted : content;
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
                                              .logical_start = p->logical_start + p->logical_length,
                                              .owner = p->owner,
                                              .kind = LITRYN_FORWARD_TARGET_BLANKLINE,
                                              .scope = noted,
                                              .scoped = scoped,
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
    if (authority->kind != LITRYN_VISUAL_DIRECT_STORY &&
        authority->kind != LITRYN_VISUAL_MARGIN_TEXT)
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

/* The target beside source byte `at` of an authority: an inline object's (LANGUAGE §5) ending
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
        (action == 2 || action == 3) && id < t->targets.length &&
        ((const litryn_forward_target *)t->targets.data)[id].kind ==
            LITRYN_FORWARD_TARGET_BLANKLINE)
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
        content = target.scope; /* A collected note's body, planned on its own. */
    }
    if (target.kind == LITRYN_FORWARD_TARGET_BLANKLINE && (action <= 1 || block_scope))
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
            edge.realized = (litryn_authored_realized){realized_self, &target};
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
            const litryn_forward_nearby near = {t, id};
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
         * its \block wrapper, or of a table's written \cell (LANGUAGE §8), whose gap the target
         * was proved with. */
        const litryn_authored_handle scope =
            target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY ? target.owner : content;
        /* The objects its publication realized near the caret (an artwork's use among them). */
        const litryn_forward_nearby near = {t, id};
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
    const size_t *owners = t->mappings.data;
    const litryn_forward_target *all = t->targets.data;
    size_t item_at = 0;
    size_t probes = 0;
    size_t mapped = 0;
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
            const size_t owner = owners[j];
            if (m.logical_start > covered || owner == SIZE_MAX || owner >= t->targets.length ||
                all[owner].kind != LITRYN_FORWARD_TARGET_TEXT ||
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
        size_t target, piece_end;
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
