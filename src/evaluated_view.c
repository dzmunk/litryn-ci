#include "evaluated_view.h"
#include "litryn/vector.h"
#include "utf8.h"
#include <string.h>

struct litryn_evaluated_view
{
    litryn_allocator allocator;
    litryn_evaluated_identity identity;
    const litryn_source *story_source;
    const litryn_authored_result *story_authored;
    litryn_authored_handle story_content;
    const litryn_text_itemization *input; /* Live construction association only. */
    litryn_evaluated_limits limits;
    litryn_evaluated_work work;
    bool limited, failed;
    litryn_vector bytes, text, paragraphs, boundaries, contexts;
    litryn_vector occurrences, components, calls, fields, definitions, forwards;
    /* The itemization's chunks (the first `held` held), its suppliers, and each chunk's bases. */
    litryn_vector places, suppliers, bases;
    size_t held, item_count, mapping_count;
};

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_evaluated_view *v = user;
    if (v->limited || v->failed)
    {
        return NULL;
    }
    if (size > v->limits.storage_bytes - v->work.live_bytes)
    {
        v->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(v->allocator, size, alignment, &p) != LITRYN_OK)
    {
        v->failed = true;
        return NULL;
    }
    v->work.live_bytes += size;
    ++v->work.allocations;
    if (v->work.live_bytes > v->work.peak_bytes)
    {
        v->work.peak_bytes = v->work.live_bytes;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    litryn_evaluated_view *v = user;
    if (p != NULL)
    {
        v->work.live_bytes -= size;
        litryn_deallocate(v->allocator, p, size, alignment);
    }
}

static litryn_result charge(size_t *used, size_t limit, size_t amount)
{
    if (amount > limit - *used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *used += amount;
    return LITRYN_OK;
}

static litryn_result visit(litryn_evaluated_view *v, size_t count)
{
    return charge(&v->work.visits, v->limits.visits, count);
}

static litryn_result append(litryn_evaluated_view *v, litryn_vector *array, const void *data,
                            size_t count)
{
    TRY(charge(&v->work.records, v->limits.records, count));
    return litryn_vector_append(array, data, count);
}

static litryn_result copy_bytes(litryn_evaluated_view *v, const void *data, size_t length,
                                litryn_evaluated_bytes *out)
{
    if (length != 0 && data == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(charge(&v->work.bytes, v->limits.bytes, length));
    *out = (litryn_evaluated_bytes){.offset = v->bytes.length, .length = length};
    return litryn_vector_append(&v->bytes, data, length);
}

static bool range(size_t start, size_t length, size_t total)
{
    return start <= total && length <= total - start;
}

static bool origin(const litryn_evaluated_view *v, litryn_authored_origin o)
{
    return o.source_entry == 0 ? range(o.start, o.length, v->identity.source_length)
                               /* In a file the document includes (LANGUAGE_12 §7), in its
                                  own length. Inspection only, never a caret. */
                               : litryn_authored_result_origin_fits(v->story_authored, &o);
}

static litryn_result copy_value(litryn_evaluated_view *v, litryn_command_value *value,
                                litryn_evaluated_bytes *slice)
{
    if (litryn_command_type_bytes(value->type))
    {
        TRY(copy_bytes(v, value->as.string.data, value->as.string.length, slice));
        value->as.string.data = NULL;
    }
    return LITRYN_OK;
}

static litryn_result calls(litryn_evaluated_view *v, const litryn_evaluated_request *r)
{
    for (size_t i = 0; i < r->call_count; ++i)
    {
        TRY(visit(v, 1));
        const litryn_evaluated_call_input *in = &r->calls[i];
        const litryn_content_command *c = in->command;
        /* A needs-trust stand-in (litryn_document_stand_in) has no Lua generator and no
         * binding: it read no input, so it has no fields. */
        const bool stand_in = in->binding == NULL && !in->setup.lua;
        if (c == NULL || (in->binding == NULL && !stand_in) || c->definitions == NULL ||
            c->selected >= c->definition_count || !origin(v, c->whole) || !origin(v, c->name) ||
            !origin(v, c->header) ||
            (!in->setup.library_call &&
             (!origin(v, in->setup.whole) || !origin(v, in->setup.payload) ||
              in->setup.source_id.value != v->identity.source_id.value ||
              in->setup.revision != v->identity.revision ||
              in->setup.source_length != v->identity.source_length)) ||
            (in->setup.library_call &&
             (in->setup.call_source_id.value != v->identity.source_id.value ||
              in->setup.call_revision != v->identity.revision ||
              in->setup.call_source_length != v->identity.source_length)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_command_association association = {.source_id = v->identity.source_id,
                                                  .revision = v->identity.revision,
                                                  .source_length = v->identity.source_length,
                                                  .identity = c->identity,
                                                  .invocation = c->invocation};
        if (!stand_in)
        {
            TRY(litryn_command_binding_association(in->binding, &association));
        }
        if (association.source_id.value != v->identity.source_id.value ||
            association.revision != v->identity.revision ||
            association.source_length != v->identity.source_length ||
            association.identity != c->identity ||
            !litryn_authored_handle_equal(association.invocation, c->invocation))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_evaluated_call out = {.identity = c->identity,
                                     .invocation = c->invocation,
                                     .whole = c->whole,
                                     .name = c->name,
                                     .header = c->header,
                                     .setup = in->setup,
                                     .first_definition = v->definitions.length,
                                     .first_field = v->fields.length};
        out.setup.command = NULL;
        {
            TRY(visit(v, 1));
            const litryn_content_definition d = c->definitions[c->selected];
            litryn_evaluated_definition copy = {.ordinal = d.ordinal};
            TRY(copy_bytes(v, d.name, d.name_length, &copy.name));
            TRY(append(v, &v->definitions, &copy, 1));
            out.definition_count = 1;
        }
        out.field_count = stand_in ? 0 : litryn_command_binding_count(in->binding);
        for (size_t j = 0; j < out.field_count; ++j)
        {
            TRY(visit(v, 1));
            litryn_command_field field;
            litryn_command_input input;
            TRY(litryn_command_binding_input(in->binding, j, &field, &input));
            if (input.has_supplier && (!origin(v, input.origin) || !origin(v, input.value_origin)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_evaluated_field f = {.type = field.type,
                                        .ordered = field.ordered,
                                        .has_default = field.has_default,
                                        .input = input,
                                        .default_value = field.default_value};
            TRY(copy_bytes(v, field.name.data, field.name.length, &f.name));
            if (input.presence != LITRYN_COMMAND_ABSENT)
            {
                TRY(copy_value(v, &f.input.value, &f.string));
            }
            else
            {
                f.input.value = (litryn_command_value){.type = field.type};
            }
            if (field.has_default)
            {
                TRY(copy_value(v, &f.default_value, &f.default_string));
            }
            else
            {
                f.default_value = (litryn_command_value){0};
            }
            TRY(append(v, &v->fields, &f, 1));
        }
        TRY(append(v, &v->calls, &out, 1));
    }
    return LITRYN_OK;
}

static bool same_origin(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry == b.source_entry && a.start == b.start && a.length == b.length &&
           a.role == b.role;
}

static litryn_result check_command(litryn_evaluated_view *v, const litryn_evaluated_call *call,
                                   const litryn_content_command *command)
{
    if (call->identity != command->identity ||
        !litryn_authored_handle_equal(call->invocation, command->invocation) ||
        !same_origin(call->whole, command->whole) || !same_origin(call->name, command->name) ||
        !same_origin(call->header, command->header))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_evaluated_definition *definitions = v->definitions.data;
    TRY(visit(v, 1));
    if (call->definition_count != 1 || command->selected >= command->definition_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_definition d = command->definitions[command->selected];
    const litryn_evaluated_definition copy = definitions[call->first_definition];
    TRY(charge(&v->work.bytes, v->limits.bytes, d.name_length));
    if (d.name_length != copy.name.length || d.ordinal != copy.ordinal ||
        (d.name_length != 0 && memcmp((const unsigned char *)v->bytes.data + copy.name.offset,
                                      d.name, d.name_length) != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result occurrences(litryn_evaluated_view *v, const litryn_content_realization *r)
{
    const size_t count = litryn_content_realization_occurrence_count(r);
    for (size_t i = 0; i < count; ++i)
    {
        TRY(visit(v, 1));
        litryn_content_occurrence o;
        TRY(litryn_content_realization_occurrence(r, i, &o));
        if (o.parent != SIZE_MAX && o.parent >= i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (o.context >= v->contexts.length || (o.call != SIZE_MAX && o.call >= v->calls.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_evaluated_occurrence *all = v->occurrences.data;
        const size_t parent = o.parent == SIZE_MAX ? SIZE_MAX : all[o.parent].component;
        const size_t depth = o.parent == SIZE_MAX ? 1 : all[o.parent].depth + 1;
        if (depth > v->limits.depth)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_evaluated_occurrence copy = {
            .source = o,
            .component = parent,
            .depth = depth,
            .forward = o.parent == SIZE_MAX ? SIZE_MAX : all[o.parent].forward};
        if (o.invocation)
        {
            copy.forward = SIZE_MAX; /* A nested callback needs its own declaration. */
            if (o.owner.domain != LITRYN_FLOW_AUTHORED || o.call == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_call *call =
                &((const litryn_evaluated_call *)v->calls.data)[o.call];
            if (!litryn_authored_handle_equal(call->invocation, o.authored))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            ++((litryn_evaluated_call *)v->calls.data)[o.call].occurrence_count;
            copy.component = v->components.length;
            const litryn_evaluated_component *components = v->components.data;
            litryn_evaluated_component component = {
                .call = o.call,
                .occurrence = i,
                .parent = parent,
                .outermost = parent == SIZE_MAX ? copy.component : components[parent].outermost,
                .end = copy.component + 1};
            TRY(append(v, &v->components, &component, 1));
        }
        if (o.generator.command != NULL)
        {
            if (o.call == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_call *call =
                &((const litryn_evaluated_call *)v->calls.data)[o.call];
            if (call->setup.lua != o.generator.lua ||
                call->setup.source_id.value != o.generator.source_id.value ||
                call->setup.revision != o.generator.revision ||
                call->setup.source_length != o.generator.source_length ||
                !same_origin(call->setup.whole, o.generator.whole) ||
                !same_origin(call->setup.payload, o.generator.payload) ||
                !litryn_authored_handle_equal(call->setup.site, o.generator.site))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(check_command(v, call, o.generator.command));
        }
        if (o.has_reference && o.reference_call != SIZE_MAX)
        {
            if (o.reference_call >= v->calls.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_call *call =
                &((const litryn_evaluated_call *)v->calls.data)[o.reference_call];
            if (o.reference.input_ordinal >= call->field_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_field *field =
                &((const litryn_evaluated_field *)
                      v->fields.data)[call->first_field + o.reference.input_ordinal];
            const litryn_content_reference ref = field->input.value.as.content;
            if (field->type != LITRYN_COMMAND_CONTENT ||
                field->input.presence != LITRYN_COMMAND_SUPPLIED ||
                ref.identity != o.reference.identity || ref.version != o.reference.version ||
                ref.source_id.value != o.reference.source_id.value ||
                ref.revision != o.reference.revision ||
                ref.source_length != o.reference.source_length ||
                !litryn_authored_handle_equal(ref.content, o.reference.content))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (o.owner.domain == LITRYN_FLOW_AUTHORED &&
                litryn_authored_handle_equal(o.authored, ref.content))
            {
                ++((litryn_evaluated_field *)
                       v->fields.data)[call->first_field + o.reference.input_ordinal]
                      .content_occurrences;
            }
        }
        if (o.forward)
        {
            if (!o.has_reference || o.reference_call == SIZE_MAX ||
                o.owner.domain != LITRYN_FLOW_GENERATED || copy.component == SIZE_MAX ||
                o.reference_call != o.call || o.generator.command == NULL ||
                o.generator.setup_fragment)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_call *call =
                &((const litryn_evaluated_call *)v->calls.data)[o.reference_call];
            const litryn_evaluated_forward forward = {.occurrence = i,
                                                      .component = copy.component,
                                                      .call = o.reference_call,
                                                      .field = call->first_field +
                                                               o.reference.input_ordinal,
                                                      .reference = o.reference};
            copy.forward = v->forwards.length;
            TRY(append(v, &v->forwards, &forward, 1));
        }
        copy.source.generator.command = NULL;
        TRY(append(v, &v->occurrences, &copy, 1));
    }
    for (size_t i = 0; i < v->calls.length; ++i)
    {
        TRY(visit(v, 1));
        if (((const litryn_evaluated_call *)v->calls.data)[i].occurrence_count == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_evaluated_component *c = v->components.data;
    for (size_t i = 0; i < v->forwards.length; ++i)
    {
        TRY(visit(v, 1));
        litryn_evaluated_forward *f = &((litryn_evaluated_forward *)v->forwards.data)[i];
        if (((const litryn_evaluated_field *)v->fields.data)[f->field].content_occurrences != 1)
        {
            f->state = LITRYN_EVALUATED_FORWARD_REPEATED;
        }
    }
    for (size_t i = v->components.length; i > 0; --i)
    {
        TRY(visit(v, 1));
        if (c[i - 1].parent != SIZE_MAX)
        {
            c[c[i - 1].parent].end =
                c[i - 1].end > c[c[i - 1].parent].end ? c[i - 1].end : c[c[i - 1].parent].end;
        }
    }
    return LITRYN_OK;
}

static void least(size_t *base, size_t value)
{
    *base = value < *base ? value : *base;
}

/* The itemization's items and mappings, held: each chunk checked as it is laid out (its
 * records within it, its suppliers within the itemization's), each record as the view reads it,
 * and each chunk's bases found. Charged as the records a copy would hold. */
static litryn_result records(litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                             size_t contexts)
{
    if (text->chunk_count != text->paragraph_count + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(charge(&v->work.records, v->limits.records, text->mapping_count));
    TRY(charge(&v->work.records, v->limits.records, text->item_count));
    TRY(litryn_vector_append(&v->suppliers, text->suppliers, text->supplier_count));
    const size_t occurrence_count = v->occurrences.length;
    size_t logical = 0;
    size_t items = 0;
    size_t mappings = 0;
    for (size_t c = 0; c < text->chunk_count; ++c)
    {
        const litryn_text_chunk_place place = text->chunks[c];
        const litryn_text_chunk *k = place.chunk;
        if (!k || place.logical != logical || place.item != items || place.mapping != mappings ||
            !range(place.supplier, k->supplier_count, text->supplier_count) ||
            !range(logical, k->byte_count, text->utf8_length) ||
            !range(items, k->item_count, text->item_count) ||
            !range(mappings, k->mapping_count, text->mapping_count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(&v->places, &place, 1));
        litryn_text_chunk_hold(k);
        ++v->held;
        const litryn_text_supplier *suppliers = text->suppliers + place.supplier;
        litryn_evaluated_chunk_bases b = {UINT64_MAX, UINT64_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
        for (size_t j = 0; j < k->mapping_count; ++j)
        {
            TRY(visit(v, 1));
            const litryn_text_mapping_record *m = &k->mappings[j];
            if (m->supplier >= k->supplier_count ||
                !range(m->logical_start, m->logical_length, k->byte_count))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_text_supplier *t = &suppliers[m->supplier];
            if (t->context >= contexts || t->owner.occurrence >= occurrence_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_authored_origin origin_of = {.source_entry = m->source_entry,
                                                      .start = t->origin_base + m->origin_start,
                                                      .length = m->origin_length};
            if ((t->owner.domain == LITRYN_FLOW_AUTHORED ||
                 t->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA) &&
                !origin(v, origin_of))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_u64 *source = origin_of.length ? &b.source : &b.empty_source;
            if (origin_of.source_entry == 0) /* An included file's offsets are not this one's. */
            {
                *source =
                    (litryn_u64)origin_of.start < *source ? (litryn_u64)origin_of.start : *source;
            }
            least(&b.occurrence, t->owner.occurrence);
            least(&b.construction, t->owner.construction);
            least(&b.context, t->context);
        }
        for (size_t j = 0; j < k->item_count; ++j)
        {
            TRY(visit(v, 1));
            const litryn_text_item_record *item = &k->items[j];
            const size_t context =
                item->mapping_count ? suppliers[k->mappings[item->first_mapping].supplier].context
                                    : 0;
            if (!range(item->logical_start, item->logical_length, k->byte_count) ||
                !range(item->first_mapping, item->mapping_count, k->mapping_count) ||
                context >= contexts)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            least(&b.context, context);
        }
        TRY(litryn_vector_append(&v->bases, &b, 1));
        logical += k->byte_count;
        items += k->item_count;
        mappings += k->mapping_count;
    }
    if (logical != text->utf8_length || items != text->item_count ||
        mappings != text->mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    v->item_count = items;
    v->mapping_count = mappings;
    return LITRYN_OK;
}

static litryn_result build(litryn_evaluated_view *v, const litryn_evaluated_request *r)
{
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(litryn_content_realization_items(r->realization), &text));
    if (text.has_source && (text.source.id.value != r->identity.source_id.value ||
                            text.source.revision != r->identity.revision ||
                            text.source.length != r->identity.source_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(charge(&v->work.bytes, v->limits.bytes, text.utf8_length));
    TRY(litryn_vector_append(&v->text, text.utf8, text.utf8_length));
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < text.utf8_length; ++i)
    {
        (void)litryn_utf8_decode_byte(&decoder, text.utf8[i]);
        if (!decoder.valid)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (decoder.have != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t contexts = litryn_typography_context_count(text.typography);
    /* Exact counts: room at once spares growth copying every record again (about 140 MB per
     * snapshot at 440 pages). */
    TRY(litryn_vector_reserve_exact(&v->contexts, contexts));
    TRY(litryn_vector_reserve_exact(&v->places, text.chunk_count));
    TRY(litryn_vector_reserve_exact(&v->bases, text.chunk_count));
    for (size_t i = 0; i < contexts; ++i)
    {
        TRY(visit(v, 1));
        litryn_typography_context context;
        TRY(litryn_typography_get_context(text.typography, i, &context));
        if (context.parent != SIZE_MAX && context.parent >= i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const char *family = NULL;
        const char *language = NULL;
        const char *math = NULL;
        TRY(litryn_typography_get_text(text.typography, context.values.font_family, &family));
        TRY(litryn_typography_get_text(text.typography, context.values.language, &language));
        TRY(litryn_typography_get_text(text.typography, context.values.math_font, &math));
        litryn_evaluated_bytes f;
        litryn_evaluated_bytes l;
        litryn_evaluated_bytes m;
        TRY(copy_bytes(v, family, context.values.font_family.length, &f));
        TRY(copy_bytes(v, language, context.values.language.length, &l));
        TRY(copy_bytes(v, math, context.values.math_font.length, &m));
        context.values.font_family.offset = f.offset;
        context.values.language.offset = l.offset;
        context.values.math_font.offset = m.offset;
        TRY(append(v, &v->contexts, &context, 1));
    }
    TRY(calls(v, r));
    TRY(occurrences(v, r->realization));
    TRY(records(v, &text, contexts));
    size_t end = 0;
    for (size_t i = 0; i < text.paragraph_count; ++i)
    {
        TRY(visit(v, 1));
        const litryn_text_paragraph p = text.paragraphs[i];
        if (p.logical_start != end || !range(p.logical_start, p.logical_length, text.utf8_length) ||
            !range(p.first_item, p.item_count, text.item_count) ||
            !range(p.first_mapping, p.mapping_count, text.mapping_count) || p.context >= contexts)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (p.kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && p.object &&
            p.identity.domain == LITRYN_FLOW_GENERATED)
        {
            /* A generated figure: no source of its own, and so no target of any kind. */
            if (p.logical_length || p.item_count || p.mapping_count ||
                p.identity.occurrence >= v->occurrences.length ||
                litryn_authored_handle_is_valid(p.owner) || p.marker_origin.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (p.kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY)
        {
            if (p.logical_length || p.item_count || p.mapping_count ||
                p.identity.domain != LITRYN_FLOW_AUTHORED ||
                p.identity.occurrence >= v->occurrences.length ||
                !litryn_authored_handle_is_valid(p.owner) ||
                !p.marker_origin.length != p.transient ||
                p.marker_origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !origin(v, p.marker_origin))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_occurrence *o = v->occurrences.data;
            if (!litryn_authored_handle_equal(o[p.identity.occurrence].source.authored, p.owner) ||
                o[p.identity.occurrence].source.owner.domain != LITRYN_FLOW_AUTHORED)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (p.kind != LITRYN_TEXT_PARAGRAPH_TEXT || !p.logical_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        end = p.logical_start + p.logical_length;
        TRY(append(v, &v->paragraphs, &p, 1));
    }
    if (end != text.utf8_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < text.boundary_count; ++i)
    {
        TRY(visit(v, 1));
        if (text.boundaries[i].logical_offset > text.utf8_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(append(v, &v->boundaries, &text.boundaries[i], 1));
    }
    return LITRYN_OK;
}

#define ARRAYS(X) \
    X(bytes, unsigned char) \
    X(text, unsigned char) \
    X(paragraphs, litryn_text_paragraph) \
    X(boundaries, litryn_text_boundary) \
    X(contexts, litryn_typography_context) \
    X(occurrences, litryn_evaluated_occurrence) \
    X(forwards, litryn_evaluated_forward) \
    X(components, litryn_evaluated_component) \
    X(calls, litryn_evaluated_call) \
    X(fields, litryn_evaluated_field) \
    X(definitions, litryn_evaluated_definition) \
    X(places, litryn_text_chunk_place) \
    X(suppliers, litryn_text_supplier) X(bases, litryn_evaluated_chunk_bases)

litryn_result litryn_evaluated_create(litryn_allocator allocator, const litryn_evaluated_request *r,
                                      litryn_evaluated_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || out == NULL ||
        r->realization == NULL || r->identity.publication == 0 ||
        (r->story_content ? !r->story_source || !r->story_authored ||
                                !litryn_authored_handle_is_valid(*r->story_content)
                          : r->story_source != NULL || r->story_authored != NULL) ||
        (r->call_count != 0 && r->calls == NULL) || r->limits.bytes == 0 ||
        r->limits.records == 0 || r->limits.visits == 0 || r->limits.depth == 0 ||
        r->limits.storage_bytes == 0 || r->limits.query_visits == 0 || r->limits.candidates == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r->call_count > r->limits.records || r->call_count > r->limits.visits ||
        r->call_count > SIZE_MAX / sizeof(litryn_evaluated_call_input))
    {
        *out = (litryn_evaluated_report){.outcome = LITRYN_EVALUATED_LIMIT};
        return LITRYN_OK;
    }
    if (r->limits.storage_bytes < sizeof(litryn_evaluated_view))
    {
        *out = (litryn_evaluated_report){.outcome = LITRYN_EVALUATED_LIMIT};
        return LITRYN_OK;
    }
    litryn_evaluated_view *v = NULL;
    TRY(litryn_allocate(allocator, sizeof(*v), _Alignof(litryn_evaluated_view), (void **)&v));
    *v = (litryn_evaluated_view){
        .allocator = allocator,
        .identity = r->identity,
        .story_source = r->story_source,
        .story_authored = r->story_authored,
        .story_content = r->story_content ? *r->story_content : litryn_authored_handle_null(),
        .input = litryn_content_realization_items(r->realization),
        .limits = r->limits,
        .work = {.allocations = 1, .live_bytes = sizeof(*v), .peak_bytes = sizeof(*v)}};
    const litryn_allocator bounded = {.user = v, .allocate = allocate, .deallocate = release};
    litryn_result status = LITRYN_OK;
#define INIT(name, type) \
    if (status == LITRYN_OK) \
        status = litryn_vector_init(&v->name, bounded, sizeof(type), _Alignof(type));
    ARRAYS(INIT)
#undef INIT
    if (status == LITRYN_OK)
    {
        status = build(v, r);
    }
    litryn_evaluated_report report = {
        .outcome = LITRYN_EVALUATED_PROJECTED, .view = v, .work = v->work};
    if (status != LITRYN_OK)
    {
        if (v->limited && !v->failed)
        {
            status = LITRYN_ERROR_LIMIT;
        }
        litryn_evaluated_destroy(v);
        if (status != LITRYN_ERROR_LIMIT)
        {
            return status;
        }
        report.outcome = LITRYN_EVALUATED_LIMIT;
        report.view = NULL;
    }
    *out = report;
    return LITRYN_OK;
}

void litryn_evaluated_destroy(litryn_evaluated_view *v)
{
    if (v == NULL)
    {
        return;
    }
    const litryn_text_chunk_place *places = v->places.data;
    for (size_t i = 0; i < v->held; ++i)
    {
        litryn_text_chunk_drop(places[i].chunk);
    }
#define DESTROY(name, type) litryn_vector_destroy(&v->name);
    ARRAYS(DESTROY)
#undef DESTROY
    litryn_deallocate(v->allocator, v, sizeof(*v), _Alignof(litryn_evaluated_view));
}

static litryn_text_itemization_view records_of(const litryn_evaluated_view *v)
{
    return (litryn_text_itemization_view){.utf8 = v->text.data,
                                          .utf8_length = v->text.length,
                                          .paragraphs = v->paragraphs.data,
                                          .paragraph_count = v->paragraphs.length,
                                          .item_count = v->item_count,
                                          .mapping_count = v->mapping_count,
                                          .boundaries = v->boundaries.data,
                                          .boundary_count = v->boundaries.length,
                                          .chunks = v->places.data,
                                          .chunk_count = v->places.length,
                                          .suppliers = v->suppliers.data,
                                          .supplier_count = v->suppliers.length};
}

litryn_result litryn_evaluated_get(const litryn_evaluated_view *v, litryn_evaluated_snapshot *out)
{
    if (v == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_evaluated_snapshot){.identity = v->identity,
                                       .story_source = v->story_source,
                                       .story_authored = v->story_authored,
                                       .story_content = v->story_content,
                                       .work = v->work,
                                       .bytes = v->bytes.data,
                                       .byte_count = v->bytes.length,
                                       .text = v->text.data,
                                       .text_length = v->text.length,
#define VIEW(name, singular) .name = v->name.data, .singular##_count = v->name.length
                                       VIEW(paragraphs, paragraph),
                                       .records = records_of(v),
                                       .item_count = v->item_count,
                                       .mapping_count = v->mapping_count,
                                       .bases = v->bases.data,
                                       VIEW(boundaries, boundary),
                                       VIEW(contexts, context),
                                       VIEW(occurrences, occurrence),
                                       VIEW(forwards, forward),
                                       VIEW(components, component),
                                       VIEW(calls, call),
                                       VIEW(fields, field),
                                       VIEW(definitions, definition)
#undef VIEW
    };
    return LITRYN_OK;
}

litryn_result litryn_evaluated_select(const litryn_evaluated_view *v, litryn_evaluated_target t,
                                      litryn_evaluated_component *out)
{
    if (v == NULL || out == NULL || t.publication != v->identity.publication ||
        t.component >= v->components.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_evaluated_component *)v->components.data)[t.component];
    return LITRYN_OK;
}

static bool boundary(const litryn_evaluated_view *v, size_t offset)
{
    return offset == v->text.length ||
           (((const unsigned char *)v->text.data)[offset] & 0xc0u) != 0x80u;
}

static size_t candidate(const litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                        size_t *at, size_t mapping, size_t start, size_t end)
{
    const litryn_text_mapping m = litryn_text_mapping_at(text, at, mapping);
    const size_t component =
        ((const litryn_evaluated_occurrence *)v->occurrences.data)[m.owner.occurrence].component;
    if (component == SIZE_MAX || m.logical_start >= end || m.logical_length == 0 ||
        m.logical_start + m.logical_length <= start)
    {
        return SIZE_MAX;
    }
    return ((const litryn_evaluated_component *)v->components.data)[component].outermost;
}

litryn_result litryn_evaluated_hit(const litryn_evaluated_view *v, litryn_u64 publication,
                                   size_t paragraph, size_t start, size_t length,
                                   litryn_evaluated_target *targets, size_t capacity, size_t *count)
{
    if (v == NULL || count == NULL || (capacity != 0 && targets == NULL) ||
        publication != v->identity.publication || paragraph >= v->paragraphs.length || length == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_paragraph p = ((const litryn_text_paragraph *)v->paragraphs.data)[paragraph];
    if (!range(start, length, p.logical_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    start += p.logical_start;
    const size_t end = start + length;
    if (!boundary(v, start) || !boundary(v, end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t found = 0;
    size_t visits = 0;
    const litryn_text_itemization_view text = records_of(v);
    size_t at = 0;
    size_t before = 0;
    /* Two identical passes: validate capacity/budget before touching caller output.
     * Candidate de-duplication is explicitly visit-bounded, not a hidden sort. */
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        found = 0;
        for (size_t i = p.first_mapping; i < p.first_mapping + p.mapping_count; ++i)
        {
            TRY(charge(&visits, v->limits.query_visits, 1));
            const size_t id = candidate(v, &text, &at, i, start, end);
            if (id == SIZE_MAX)
            {
                continue;
            }
            bool duplicate = false;
            for (size_t j = p.first_mapping; j < i; ++j)
            {
                TRY(charge(&visits, v->limits.query_visits, 1));
                if (candidate(v, &text, &before, j, start, end) == id)
                {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
            {
                if (found >= capacity || found >= v->limits.candidates)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                if (pass == 1)
                {
                    targets[found] =
                        (litryn_evaluated_target){.publication = publication, .component = id};
                }
                ++found;
            }
        }
        /* Reserve the second identical pass before publishing any candidate. */
        if (pass == 0 && visits > v->limits.query_visits - visits)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    *count = found;
    return LITRYN_OK;
}

litryn_result litryn_evaluated_validate_input(const litryn_evaluated_view *v,
                                              const litryn_text_itemization *input)
{
    return v && input && v->input == input ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}
