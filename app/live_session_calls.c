/* What a \\command declaration of the document or of a library it uses says of a call written in
 * the document's text. */
#include "command_manifest.h"
#include "edit_general.h"
#include "library.h"
#include "live_session_internal.h"
#include "live_session_text_formats.h"
#include <string.h>

litryn_command_manifest_limits litryn_live_command_limits(void)
{
    return (litryn_command_manifest_limits){.commands = SIZE_MAX,
                                            .schema = {.fields = 1024,
                                                       .bytes = 1048576,
                                                       .visits = 1048576,
                                                       .depth = 1024,
                                                       .storage_bytes = 4194304}};
}

/* What the \\command declaring a call says of it: nothing (`declared` false) for a built-in's or
 * an undeclared one's. */
typedef struct call_facts
{
    bool declared;
    litryn_command_takes takes;
    litryn_command_returns returns;
} call_facts;

/* The declaration named by segment `segment` of a call's name, in `manifest`. */
static litryn_result declared_in(const litryn_live_session *s, litryn_source_id id,
                                 const litryn_command_manifest *manifest, litryn_authored_name name,
                                 size_t segment, call_facts *out)
{
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, s->allocator);
    litryn_authored_origin origin;
    char *bytes = NULL;
    litryn_result r =
        litryn_authored_result_name_segment(document_authored(s), name, segment, &origin);
    r = r == LITRYN_OK ? litryn_spelling_extend(&spelled, origin.length, &bytes) : r;
    r = r == LITRYN_OK ? litryn_authored_result_copy_origin(document_authored(s), &origin, id,
                                                            s->source, bytes)
                       : r;
    const size_t at =
        r == LITRYN_OK && manifest
            ? litryn_command_manifest_find(
                  manifest,
                  (litryn_command_bytes){(const unsigned char *)spelled.bytes, spelled.length})
            : SIZE_MAX;
    litryn_command_manifest_entry entry;
    if (at != SIZE_MAX && litryn_command_manifest_entry_at(manifest, at, &entry) == LITRYN_OK)
    {
        *out = (call_facts){.declared = true, .takes = entry.takes, .returns = entry.returns};
    }
    litryn_spelling_destroy(&spelled);
    return r;
}

/* `house.note`: the declaration in the library the document uses as `house`. */
static litryn_result declared_in_library(litryn_live_session *s, litryn_source_id id,
                                         litryn_authored_name name, call_facts *out)
{
    litryn_vector uses = {0};
    litryn_held_text names;
    litryn_held_text_init(&names, s->allocator);
    litryn_spelling qualifier;
    litryn_spelling_init(&qualifier, s->allocator);
    litryn_authored_origin origin;
    char *bytes = NULL;
    litryn_result r = litryn_authored_result_name_segment(document_authored(s), name, 0, &origin);
    r = r == LITRYN_OK ? litryn_spelling_extend(&qualifier, origin.length, &bytes) : r;
    r = r == LITRYN_OK ? litryn_authored_result_copy_origin(document_authored(s), &origin, id,
                                                            s->source, bytes)
                       : r;
    r = r == LITRYN_OK
            ? litryn_library_declared_uses(s->allocator, s->source, id, document_authored(s),
                                           s->libraries, &uses, &names)
            : r;
    const litryn_library_use *use = uses.data;
    for (size_t i = 0; r == LITRYN_OK && !out->declared && i < uses.length; ++i)
    {
        if (use[i].status == LITRYN_LIBRARY_USE_READY &&
            strlen(use[i].library) == qualifier.length &&
            !memcmp(use[i].library, qualifier.bytes, qualifier.length))
        {
            r = declared_in(s, id, litryn_library_module_view(use[i].module).manifest, name, 1,
                            out);
        }
    }
    litryn_spelling_destroy(&qualifier);
    litryn_vector_destroy(&uses);
    litryn_held_text_destroy(&names);
    return r;
}

static litryn_result call_declared(litryn_live_session *s, litryn_authored_handle call,
                                   call_facts *out)
{
    *out = (call_facts){0};
    litryn_authored_construct_info construct;
    litryn_authored_source_entry entry;
    size_t segments = 0;
    litryn_result r = litryn_authored_result_construct(document_authored(s), call, &construct);
    if (r != LITRYN_OK || !construct.has_name)
    {
        return r;
    }
    r = litryn_authored_result_name_segment_count(document_authored(s), construct.name, &segments);
    r = r == LITRYN_OK ? litryn_authored_result_source(document_authored(s), 0, &entry) : r;
    if (r != LITRYN_OK || !segments || segments > 2)
    {
        return r;
    }
    if (segments == 2)
    {
        return declared_in_library(s, entry.id, construct.name, out);
    }
    litryn_command_manifest_report report = {0};
    r = litryn_command_manifest_collect(s->allocator, s->source, entry.id, document_authored(s),
                                        litryn_live_command_limits(), &report);
    r = r == LITRYN_OK ? declared_in(s, entry.id, report.result, construct.name, 0, out) : r;
    litryn_command_manifest_destroy(report.result);
    return r;
}

litryn_result litryn_live_inline_call(litryn_live_session *s, size_t at, size_t *out)
{
    litryn_authored_handle root;
    litryn_vector held = {0};
    *out = 0;
    litryn_result r = litryn_authored_result_root_content(document_authored(s), &root);
    r = r == LITRYN_OK ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    for (bool found = true; r == LITRYN_OK && found;)
    {
        litryn_authored_handle call = litryn_authored_handle_null();
        litryn_authored_origin whole;
        call_facts facts = {0};
        litryn_vector_clear(&held);
        r = litryn_authored_command_body(document_authored(s), root, at, &held, &call);
        r = r == LITRYN_OK && litryn_authored_handle_is_valid(call) ? call_declared(s, call, &facts)
                                                                    : r;
        found = r == LITRYN_OK && facts.declared && facts.takes == LITRYN_COMMAND_TAKES_INLINE &&
                litryn_edit_node_whole(document_authored(s), call, &whole) == LITRYN_OK &&
                !whole.source_entry;
        *out = at = found ? whole.start : *out;
    }
    litryn_vector_destroy(&held);
    return r;
}

/* Whether what shows `after` or before the place `logical` of the text is of the call that starts
 * at the source byte `start`. */
static bool call_beside(const litryn_evaluated_snapshot *view, size_t logical, bool after,
                        size_t start)
{
    litryn_live_text_walk walk =
        litryn_live_text_walk_start(view, after ? logical : 0, after ? SIZE_MAX : logical, !after);
    litryn_text_mapping m;
    litryn_content_cursor calls = {0};
    bool any;
    do
    {
        any = litryn_live_text_walk_any(&walk, &m);
    } while (any && m.owner.domain == LITRYN_FLOW_SOURCE_TRIVIA);
    size_t placed =
        any ? litryn_evaluated_placement_at(view, &calls, m.owner.occurrence).component : SIZE_MAX;
    bool within = false;
    while (!within && placed != SIZE_MAX)
    {
        const litryn_content_component held =
            litryn_content_component_at(view->records.chunks, &calls, placed);
        const litryn_authored_origin whole =
            litryn_content_call_at(view->records.chunks, &calls, held.call).whole;
        within = whole.start == start && !whole.source_entry;
        placed = held.parent;
    }
    return within;
}

/* Whether a built-in form is a part of its text, or a block that goes where it shows nothing. */
static bool flows(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_STYLE || core == LITRYN_AUTHORED_CORE_LINK ||
           core == LITRYN_AUTHORED_CORE_BLOCK || core == LITRYN_AUTHORED_CORE_HEADING ||
           core == LITRYN_AUTHORED_CORE_LIST || core == LITRYN_AUTHORED_CORE_ITEM;
}

litryn_result litryn_live_empty_call(litryn_live_session *s, const litryn_evaluated_snapshot *view,
                                     size_t logical, size_t at, size_t *out, bool *bare)
{
    const litryn_authored_result *const authored = document_authored(s);
    litryn_authored_handle root;
    litryn_vector held = {0};
    *out = SIZE_MAX;
    *bare = false;
    litryn_result r = litryn_authored_result_root_content(authored, &root);
    r = r == LITRYN_OK ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    r = r == LITRYN_OK ? litryn_authored_held_bodies(authored, root, at, &held) : r;
    const litryn_authored_held_body *const round = held.data;
    bool alone = true;
    for (size_t i = held.length; r == LITRYN_OK && alone && i-- > 0;)
    {
        litryn_authored_construct_info construct;
        litryn_authored_origin whole;
        call_facts facts = {0};
        r = litryn_authored_result_construct(authored, round[i].call, &construct);
        r = r == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_NONE
                ? call_declared(s, round[i].call, &facts)
                : r;
        alone = r == LITRYN_OK && (facts.declared || flows(construct.core_form));
        if (alone && facts.declared)
        {
            r = litryn_edit_node_whole(authored, round[i].call, &whole);
            alone = r == LITRYN_OK && !whole.source_entry &&
                    !call_beside(view, logical, false, whole.start) &&
                    !call_beside(view, logical, true, whole.start);
            *bare = !alone && *out == SIZE_MAX && facts.takes == LITRYN_COMMAND_TAKES_INLINE;
            *out = alone ? whole.start : *out;
        }
    }
    litryn_vector_destroy(&held);
    return r;
}

litryn_result litryn_live_line_past(litryn_live_session *s, size_t *at)
{
    const litryn_authored_result *const authored = document_authored(s);
    litryn_authored_handle root;
    litryn_vector held = {0};
    litryn_result r = litryn_authored_result_root_content(authored, &root);
    r = r == LITRYN_OK ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    r = r == LITRYN_OK ? litryn_authored_held_bodies(authored, root, *at, &held) : r;
    const litryn_authored_held_body *const bodies = held.data;
    bool in_line = false;
    for (size_t i = 0; r == LITRYN_OK && !in_line && i < held.length; ++i)
    {
        call_facts facts;
        litryn_authored_origin whole;
        r = call_declared(s, bodies[i].call, &facts);
        in_line = facts.declared && (facts.takes == LITRYN_COMMAND_TAKES_INLINE ||
                                     facts.returns == LITRYN_COMMAND_RETURNS_INLINE);
        r = r == LITRYN_OK && in_line ? litryn_edit_node_whole(authored, bodies[i].call, &whole)
                                      : r;
        *at = r == LITRYN_OK && in_line ? whole.start + whole.length : *at;
    }
    litryn_vector_destroy(&held);
    return r;
}

litryn_result litryn_live_call_in_line(litryn_live_session *s, litryn_authored_handle call,
                                       bool *in_line)
{
    call_facts facts;
    const litryn_result r = call_declared(s, call, &facts);
    *in_line = r == LITRYN_OK && facts.declared && facts.returns != LITRYN_COMMAND_RETURNS_BLOCKS;
    return r;
}

litryn_result litryn_live_call_lined(litryn_live_session *s, const litryn_evaluated_snapshot *view,
                                     size_t logical, bool after, size_t from, size_t to, bool *out)
{
    litryn_live_text_walk walk =
        litryn_live_text_walk_start(view, after ? logical : 0, after ? SIZE_MAX : logical, !after);
    litryn_text_mapping m;
    litryn_content_cursor calls = {0};
    *out = false;
    size_t placed = litryn_live_text_walk_any(&walk, &m)
                        ? litryn_evaluated_placement_at(view, &calls, m.owner.occurrence).component
                        : SIZE_MAX;
    litryn_result r = LITRYN_OK;
    while (r == LITRYN_OK && !*out && placed != SIZE_MAX)
    {
        const litryn_content_component held =
            litryn_content_component_at(view->records.chunks, &calls, placed);
        const litryn_content_call call =
            litryn_content_call_at(view->records.chunks, &calls, held.call);
        const size_t edge = call.whole.start + (after ? 0 : call.whole.length);
        bool in_line = true;
        r = edge >= from && edge <= to && !call.whole.source_entry && !call.problem
                ? litryn_live_call_in_line(s, call.invocation, &in_line)
                : r;
        *out = r == LITRYN_OK && !in_line;
        placed = held.parent;
    }
    return r;
}

/* The Content the text at the source byte `at` of `story` is changed in, *content: what a command
 * is given, a note's, or the story's own. *call is the command whose words the paragraph there is
 * of, through the inline forms round it, null where it is other text. `held` gets the bodies round
 * `at`. */
static litryn_result words_of(const litryn_live_session *s, size_t at, litryn_authored_handle story,
                              litryn_vector *held, litryn_authored_handle *content,
                              litryn_authored_handle *call)
{
    const litryn_authored_result *const authored = document_authored(s);
    litryn_authored_handle root;
    *content = story;
    held->length = 0;
    litryn_result r = litryn_authored_result_root_content(authored, &root);
    r = r == LITRYN_OK ? litryn_authored_command_body(authored, root, at, held, call) : r;
    const litryn_authored_held_body *const b = held->data;
    bool given = false;
    for (size_t i = held->length; r == LITRYN_OK && !given && i-- > 0;)
    {
        litryn_authored_construct_info construct;
        if (litryn_authored_handle_equal(b[i].body, story))
        {
            break;
        }
        r = litryn_authored_result_construct(authored, b[i].call, &construct);
        given = r == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_NONE;
        if (given || (r == LITRYN_OK && litryn_authored_core_note(construct.core_form) &&
                      litryn_authored_handle_equal(*content, story)))
        {
            *content = b[i].body;
        }
    }
    return r;
}

litryn_result litryn_live_words_round(litryn_live_session *s, litryn_source_id id,
                                      litryn_authored_handle story, bool after, size_t *at,
                                      litryn_authored_handle *content)
{
    bool within = !litryn_authored_handle_equal(*content, story);
    litryn_vector held = {0};
    litryn_result r =
        within ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                    _Alignof(litryn_authored_held_body))
               : LITRYN_OK;
    while (r == LITRYN_OK && within)
    {
        litryn_authored_handle call;
        call_facts facts = {0};
        size_t whole[2];
        size_t body[2];
        r = words_of(s, *at, story, &held, content, &call);
        within = r == LITRYN_OK && litryn_authored_handle_is_valid(call) &&
                 !litryn_authored_handle_equal(*content, story);
        r = within ? call_declared(s, call, &facts) : r;
        within = r == LITRYN_OK && facts.declared && facts.returns == LITRYN_COMMAND_RETURNS_INLINE;
        r = within ? litryn_live_call_extent(s, id, call, whole, body, &within) : r;
        if (r == LITRYN_OK && within && facts.takes == LITRYN_COMMAND_TAKES_BLOCKS)
        {
            r = litryn_general_edit_single(s->source, s->state.revision, s->syntax, body[0],
                                           &within);
        }
        *at = r == LITRYN_OK && within ? whole[after] : *at;
    }
    litryn_vector_destroy(&held);
    return r;
}
