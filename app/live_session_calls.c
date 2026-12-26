/* What a \\command declaration of the document or of a library it uses says of a call written in
 * the document's text. */
#include "command_manifest.h"
#include "library.h"
#include "live_session_internal.h"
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
        *out = (call_facts){.declared = true, .takes = entry.takes};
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

litryn_result litryn_live_inline_body(litryn_live_session *s, size_t at, bool *inline_body)
{
    litryn_authored_handle root;
    litryn_authored_handle call = litryn_authored_handle_null();
    call_facts facts = {0};
    litryn_vector held = {0};
    *inline_body = false;
    litryn_result r = litryn_authored_result_root_content(document_authored(s), &root);
    r = r == LITRYN_OK ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    r = r == LITRYN_OK ? litryn_authored_command_body(document_authored(s), root, at, &held, &call)
                       : r;
    litryn_vector_destroy(&held);
    r = r == LITRYN_OK && litryn_authored_handle_is_valid(call) ? call_declared(s, call, &facts)
                                                                : r;
    *inline_body = facts.declared && facts.takes == LITRYN_COMMAND_TAKES_INLINE;
    return r;
}
