#include "command_value.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

typedef struct inputs
{
    const litryn_command_value_request *request;
    const litryn_command_binding *binding;
} inputs;

/* A name in the value is one of the inputs, by the declaration's own validation. */
static litryn_result input_name(void *user, litryn_authored_handle symbol,
                                litryn_quantity_outcome *outcome, litryn_quantity *value,
                                bool *contextual)
{
    const inputs *in = user;
    const litryn_command_value_request *r = in->request;
    litryn_authored_name name;
    size_t segments;
    TRY(litryn_authored_result_name(r->declaring_authored, symbol, &name));
    TRY(litryn_authored_result_name_segment_count(r->declaring_authored, name, &segments));
    *outcome = LITRYN_QUANTITY_UNKNOWN_NAME;
    litryn_authored_origin o;
    unsigned char spelled[128];
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(r->declaring_authored, name, 0, &o));
    if (o.length > sizeof(spelled))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(r->declaring_authored, &o, r->declaring_id,
                                           r->declaring_source, spelled));
    for (size_t i = 0; i < litryn_command_binding_count(in->binding); ++i)
    {
        litryn_command_field field;
        litryn_command_input input;
        TRY(litryn_command_binding_input(in->binding, i, &field, &input));
        if (field.name.length == o.length && memcmp(field.name.data, spelled, o.length) == 0 &&
            input.presence != LITRYN_COMMAND_ABSENT && field.type >= LITRYN_COMMAND_SCALAR &&
            field.type <= LITRYN_COMMAND_RATIO)
        {
            *value = input.value.as.quantity;
            /* em and percent wait for the use's basis, as a written value would. */
            *contextual =
                value->kind == LITRYN_QUANTITY_RATIO ||
                (value->kind == LITRYN_QUANTITY_LENGTH && value->as.length.em.numerator != 0);
            *outcome = LITRYN_QUANTITY_EVALUATED;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_command_value_evaluate(litryn_allocator allocator,
                                            const litryn_command_value_request *r,
                                            litryn_flow_budget *budget,
                                            litryn_command_value_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || out == NULL || r->source == NULL ||
        r->authored == NULL || r->manifest == NULL || r->declaring_source == NULL ||
        r->declaring_authored == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_command_value_report report = {.outcome = LITRYN_COMMAND_VALUE_UNKNOWN,
                                          .declaration = SIZE_MAX,
                                          .binding = LITRYN_COMMAND_BOUND,
                                          .subject = litryn_authored_handle_null(),
                                          .quantity = LITRYN_QUANTITY_EVALUATED};
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(r->authored, r->invocation, &construct));
    size_t segments = 0;
    if (construct.has_name)
    {
        TRY(litryn_authored_result_name_segment_count(r->authored, construct.name, &segments));
    }
    if (segments != (r->qualified ? 2u : 1u))
    {
        *out = report;
        return LITRYN_OK;
    }
    litryn_authored_origin last;
    TRY(litryn_authored_result_name_segment(r->authored, construct.name, segments - 1, &last));
    unsigned char spelled[128];
    if (last.length > sizeof(spelled))
    {
        *out = report;
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(r->authored, &last, r->source_id, r->source, spelled));
    const litryn_command_bytes name = {spelled, last.length};
    report.declaration = litryn_command_manifest_find(r->manifest, name);
    if (report.declaration == SIZE_MAX)
    {
        *out = report;
        return LITRYN_OK;
    }
    litryn_command_manifest_entry entry;
    TRY(litryn_command_manifest_entry_at(r->manifest, report.declaration, &entry));
    const bool visual =
        r->visual && entry.has_body && entry.returns == LITRYN_COMMAND_RETURNS_VISUAL;
    const bool lua = visual || (entry.has_body && entry.returns == LITRYN_COMMAND_RETURNS_VALUE);
    if (!lua && (entry.has_body || !litryn_authored_handle_is_valid(entry.value)))
    {
        report.outcome = LITRYN_COMMAND_VALUE_KIND;
        *out = report;
        return LITRYN_OK;
    }
    for (size_t i = 0; lua && i < litryn_command_signature_count(entry.signature); ++i)
    {
        litryn_command_field field;
        TRY(litryn_command_signature_field(entry.signature, i, &field));
        if (field.type >= LITRYN_COMMAND_CONTENT && field.type != LITRYN_COMMAND_SYMBOL)
        {
            report.outcome = LITRYN_COMMAND_VALUE_LUA_INPUT;
            *out = report;
            return LITRYN_OK;
        }
    }
    const litryn_command_bind_request bind = {.source = r->source,
                                              .authored = r->authored,
                                              .source_id = r->source_id,
                                              .revision = litryn_source_revision(r->source),
                                              .source_length = litryn_source_length(r->source),
                                              .invocation = r->invocation,
                                              .name = name,
                                              .qualified = r->qualified,
                                              .signature = entry.signature,
                                              .version = report.declaration,
                                              .limits = r->limits,
                                              .names = r->names};
    litryn_command_report bound;
    TRY(litryn_command_bind(allocator, &bind, &bound));
    if (budget != NULL)
    {
        const litryn_result charged =
            litryn_flow_charge(budget, LITRYN_FLOW_LIMIT_VISITS, bound.work.flow.visits);
        if (charged != LITRYN_OK)
        {
            litryn_command_binding_destroy(bound.result);
            return charged;
        }
    }
    if (bound.outcome != LITRYN_COMMAND_BOUND)
    {
        report.outcome = LITRYN_COMMAND_VALUE_BINDING;
        report.binding = bound.outcome;
        report.subject = bound.subject;
        *out = report;
        return LITRYN_OK;
    }
    if (lua)
    {
        report.outcome = LITRYN_COMMAND_VALUE_LUA;
        report.bound = bound.result;
        report.result = entry.result;
        report.result_integer = entry.result_integer;
        report.visual = visual;
        *out = report;
        return LITRYN_OK;
    }
    const inputs in = {.request = r, .binding = bound.result};
    const litryn_quantity_names names = {(void *)&in, input_name, NULL};
    litryn_quantity_evaluation q;
    const litryn_result s =
        litryn_quantity_evaluate_named(allocator, r->declaring_source, r->declaring_id,
                                       r->declaring_authored, entry.value, &names, budget, &q);
    litryn_command_binding_destroy(bound.result);
    TRY(s);
    report.quantity = q.outcome;
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        report.outcome = LITRYN_COMMAND_VALUE_QUANTITY;
        *out = report;
        return LITRYN_OK;
    }
    report.outcome = LITRYN_COMMAND_VALUE_EVALUATED;
    report.value = q.value;
    report.contextual = q.contextual_units;
    *out = report;
    return LITRYN_OK;
}
