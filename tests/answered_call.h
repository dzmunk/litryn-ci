#ifndef LITRYN_ANSWERED_CALL_H
#define LITRYN_ANSWERED_CALL_H
#include "content_assembly.h"
#include "test.h"

/* What the value answering call `number` of an assembly says of it: `invocation`, a call of the
 * command x, both the document's. */
typedef struct answered_call
{
    litryn_content_definition definition;
    litryn_content_command command;
    litryn_content_generator generator;
} answered_call;

static inline bool answer_begin(const litryn_content_document_context *d, size_t number,
                                litryn_authored_handle invocation, answered_call *out)
{
    litryn_authored_origin at;
    CHECK(litryn_authored_result_origin(d->authored, invocation, 0, &at) == LITRYN_OK &&
          at.role == LITRYN_AUTHORED_ORIGIN_WHOLE);
    *out = (answered_call){.definition = {.name = (const unsigned char *)"x", .name_length = 1},
                           .command = {.identity = number + 1,
                                       .invocation = invocation,
                                       .whole = at,
                                       .name = at,
                                       .header = at,
                                       .definition_count = 1},
                           .generator = {.identity = number + 1,
                                         .source_id = d->source_id,
                                         .revision = litryn_source_revision(d->source),
                                         .source_length = litryn_source_length(d->source)}};
    return true;
}

/* A builder of that value, given what `x` says now. */
static inline bool answer_builder(const answered_call *x, litryn_content_limits limits,
                                  litryn_content_builder **out)
{
    litryn_content_command command = x->command;
    command.definitions = &x->definition;
    CHECK(litryn_content_builder_create(litryn_allocator_system(), limits, x->generator, out) ==
              LITRYN_OK &&
          litryn_content_builder_command(*out, &command) == LITRYN_OK);
    return true;
}

/* A stand-in's answer: a value that read nothing but what stands in it where it is written. */
static inline litryn_assembly_answer answer_of(const litryn_content_value *value,
                                               const litryn_content_binding *bindings, size_t count)
{
    return (litryn_assembly_answer){.value = value, .bindings = bindings, .binding_count = count};
}
#endif
