#include "evaluated_view.h"
#include "held_text.h"
#include "litryn/vector.h"
#include "utf8.h"
#include <stddef.h>
#include <string.h>

/* A view's occurrences, held by every view that took them unchanged (litryn_evaluated_request.last)
 * and freed with the last of them. Made with the itemization's chunk allocator, which outlives
 * every view holding its chunks, they can be held as the chunks are; made with the view's own,
 * they are its alone. */
typedef struct occurrence_block
{
    litryn_allocator allocator;
    size_t references, size;
    bool shared;
    litryn_evaluated_occurrence records[];
} occurrence_block;

struct litryn_evaluated_view
{
    litryn_allocator allocator;
    litryn_evaluated_identity identity;
    const litryn_source *story_source;
    const litryn_authored_result *story_authored;
    const litryn_text_itemization *input; /* Live construction association only. */
    litryn_evaluated_limits limits;
    litryn_evaluated_work work;
    litryn_vector bytes, text, paragraphs, boundaries;
    /* Its inline objects and their notations, each artwork name held in `names`: the view
     * outlives its realization. */
    litryn_vector objects, math_bytes;
    litryn_held_names names;
    /* The typography's contexts, held, not copied (litryn_typography_store). */
    const litryn_typography_store *store;
    occurrence_block *occurrences;
    size_t occurrence_count, depth; /* Its occurrences, and the deepest one's depth. */
    size_t context_bytes;           /* What its contexts' text values were charged. */
    /* With `taken`, the view it took its records from but for the chunks its realization made
     * again (`made`, their indices), by that view's identity and story
     * (litryn_evaluated_taken_from). */
    litryn_evaluated_identity taken_from;
    /* With `taken`: the runs of the last view's paragraphs it made again in place of others
     * (litryn_evaluated_run), ascending, every paragraph between them moved. */
    litryn_vector taken_runs;
    litryn_vector components, calls, fields, definitions, forwards, made;
    /* The itemization's chunks (the first `held` held), its suppliers, and each chunk's bases. */
    litryn_vector places, suppliers, bases;
    size_t held, item_count, mapping_count;
    /* Its realization's chunks as the driver walks them (litryn_content_realization_chunks),
     * held. */
    const litryn_driver_sequence *chunks;
    litryn_authored_handle story_content, taken_story;
    bool limited, failed, taken;
    bool taken_moved; /* Its store, chunks, occurrences or boundaries other than last's. */
    bool collected;   /* litryn_content_realization_collected. */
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
                               /* In a file the document includes (LANGUAGE §7), in its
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
                                     .first_field = v->fields.length,
                                     .problem = stand_in && in->problem};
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

/* A block for `count` occurrences, charged to the view's storage as its own allocations are. */
static litryn_result occurrence_block_create(litryn_evaluated_view *v, litryn_allocator shared,
                                             size_t count)
{
    if (count > (SIZE_MAX - sizeof(occurrence_block)) / sizeof(litryn_evaluated_occurrence) ||
        sizeof(occurrence_block) + count * sizeof(litryn_evaluated_occurrence) >
            v->limits.storage_bytes - v->work.live_bytes)
    {
        v->limited = true;
        return LITRYN_ERROR_LIMIT;
    }
    const size_t size = sizeof(occurrence_block) + count * sizeof(litryn_evaluated_occurrence);
    const bool held = litryn_allocator_is_valid(shared);
    const litryn_allocator allocator = held ? shared : v->allocator;
    occurrence_block *b = NULL;
    const litryn_result status =
        litryn_allocate(allocator, size, _Alignof(occurrence_block), (void **)&b);
    if (status != LITRYN_OK)
    {
        v->failed = true;
        return status;
    }
    *b = (occurrence_block){.allocator = allocator, .references = 1, .size = size, .shared = held};
    v->occurrences = b;
    v->work.live_bytes += size;
    ++v->work.allocations;
    if (v->work.live_bytes > v->work.peak_bytes)
    {
        v->work.peak_bytes = v->work.live_bytes;
    }
    return LITRYN_OK;
}

static void occurrence_block_drop(occurrence_block *b)
{
    if (b && --b->references == 0)
    {
        litryn_deallocate(b->allocator, b, b->size, _Alignof(occurrence_block));
    }
}

static litryn_result occurrences(litryn_evaluated_view *v, const litryn_content_realization *r,
                                 litryn_allocator shared)
{
    const size_t count = litryn_content_realization_occurrence_count(r);
    TRY(occurrence_block_create(v, shared, count));
    litryn_evaluated_occurrence *all = v->occurrences->records;
    for (size_t i = 0; i < count; ++i)
    {
        TRY(visit(v, 1));
        litryn_content_occurrence o;
        TRY(litryn_content_realization_occurrence(r, i, &o));
        if (o.parent != SIZE_MAX && o.parent >= i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t contexts = 0;
        (void)litryn_typography_store_contexts(v->store, &contexts);
        if (o.context >= contexts || (o.call != SIZE_MAX && o.call >= v->calls.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t parent = o.parent == SIZE_MAX ? SIZE_MAX : all[o.parent].component;
        const size_t depth = o.parent == SIZE_MAX ? 1 : all[o.parent].depth + 1;
        if (depth > v->limits.depth)
        {
            return LITRYN_ERROR_LIMIT;
        }
        v->depth = depth > v->depth ? depth : v->depth;
        litryn_evaluated_occurrence copy = {
            .source = o,
            .component = parent,
            .depth = depth,
            .forward = o.parent == SIZE_MAX ? SIZE_MAX : all[o.parent].forward};
        if (o.note_mark)
        {
            /* A generated note's body, entered again after its text or under an \\endnotes
             * (doc.footnote, doc.endnote): its mark's, of the same call, met before it. */
            if (o.note_mark - 1 >= i || o.owner.domain != LITRYN_FLOW_GENERATED || o.invocation ||
                all[o.note_mark - 1].source.call != o.call ||
                all[o.note_mark - 1].source.owner.domain != LITRYN_FLOW_GENERATED)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            copy.component = all[o.note_mark - 1].component;
        }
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
        TRY(charge(&v->work.records, v->limits.records, 1));
        all[v->occurrence_count++] = copy;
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

/* A chunk's bases and checks from its suppliers' reaches, as its mappings and items one by one
 * would make them (chunk): every mapping is into the document itself, so a supplier's least
 * start and greatest end decide whether all of its origins lie in the source. Undecided (an
 * origin before the document's start, or offsets past a signed one's half), chunk reads them
 * one by one. */
static litryn_result chunk_reaches(litryn_evaluated_view *v, const litryn_text_chunk *k,
                                   const litryn_text_supplier *suppliers, size_t contexts,
                                   size_t occurrence_count, litryn_evaluated_chunk_bases *b,
                                   bool *decided)
{
    *decided = false;
    const litryn_evaluated_chunk_bases from = *b;
    const int64_t length = v->identity.source_length <= (size_t)INT64_MAX / 2
                               ? (int64_t)v->identity.source_length
                               : INT64_MAX / 2;
    for (size_t s = 0; s < k->supplier_count; ++s)
    {
        const litryn_text_chunk_reach *r = &k->reaches[s];
        if (!r->mapped)
        {
            continue;
        }
        const litryn_text_supplier *t = &suppliers[s];
        if (t->context >= contexts || t->owner.occurrence >= occurrence_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const int64_t base =
            (int64_t)(t->origin_base <= (size_t)INT64_MAX / 2 ? t->origin_base : 0);
        const int64_t lowest = r->start < r->empty_start ? r->start : r->empty_start;
        if (t->origin_base > (size_t)INT64_MAX / 2 || base + lowest < 0)
        {
            *b = from;
            return LITRYN_OK;
        }
        if ((t->owner.domain == LITRYN_FLOW_AUTHORED ||
             t->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA) &&
            base + r->end > length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The wrapping sum records makes of an origin's start: a source position's only. A
         * generated origin is none (semantic_flow.h): taken as a base, it would make every origin
         * of the chunk absolute, an edit before it changing its bytes. */
        const bool positioned =
            t->owner.domain == LITRYN_FLOW_AUTHORED || t->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA;
        if (positioned && r->start != INT64_MAX)
        {
            const litryn_u64 start = (litryn_u64)(t->origin_base + (size_t)r->start);
            b->source = start < b->source ? start : b->source;
        }
        if (positioned && r->empty_start != INT64_MAX)
        {
            const litryn_u64 start = (litryn_u64)(t->origin_base + (size_t)r->empty_start);
            b->empty_source = start < b->empty_source ? start : b->empty_source;
        }
        least(&b->occurrence, t->owner.occurrence);
        least(&b->construction, t->owner.construction);
        least(&b->context, t->context);
    }
    if (k->unmapped_item)
    {
        least(&b->context, 0);
    }
    TRY(visit(v, k->mapping_count));
    TRY(visit(v, k->item_count));
    *decided = true;
    return LITRYN_OK;
}

/* Chunk c of the itemization checked as it is laid out (its records within it, its suppliers within
 * the itemization's), each record as the view reads it, and its bases found. */
static litryn_result chunk(litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                           size_t c, size_t contexts, size_t occurrence_count,
                           litryn_evaluated_chunk_bases *out)
{
    const litryn_text_chunk_place place = text->chunks[c];
    const litryn_text_chunk *k = place.chunk;
    if (!k || !range(place.supplier, k->supplier_count, text->supplier_count) ||
        !range(place.logical, k->byte_count, text->utf8_length) ||
        !range(place.item, k->item_count, text->item_count) ||
        !range(place.mapping, k->mapping_count, text->mapping_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_supplier *suppliers = text->suppliers + place.supplier;
    litryn_evaluated_chunk_bases b = {UINT64_MAX, UINT64_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    bool decided = false;
    if (k->reaches)
    {
        TRY(chunk_reaches(v, k, suppliers, contexts, occurrence_count, &b, &decided));
    }
    for (size_t j = 0; !decided && j < k->mapping_count; ++j)
    {
        TRY(visit(v, 1));
        const litryn_text_mapping_record record = litryn_text_chunk_mapping(k, j);
        const litryn_text_mapping_record *m = &record;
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
        /* An included file's offsets are not this one's, nor is a generated origin a position. */
        if (origin_of.source_entry == 0 && (t->owner.domain == LITRYN_FLOW_AUTHORED ||
                                            t->owner.domain == LITRYN_FLOW_SOURCE_TRIVIA))
        {
            *source = (litryn_u64)origin_of.start < *source ? (litryn_u64)origin_of.start : *source;
        }
        least(&b.occurrence, t->owner.occurrence);
        least(&b.construction, t->owner.construction);
        least(&b.context, t->context);
    }
    for (size_t j = 0; !decided && j < k->item_count; ++j)
    {
        TRY(visit(v, 1));
        const litryn_text_item_record record = litryn_text_chunk_item(k, j);
        const litryn_text_item_record *item = &record;
        const size_t context =
            item->mapping_count
                ? suppliers[litryn_text_chunk_supplier(k, item->first_mapping)].context
                : 0;
        if (!range(item->logical_start, item->logical_length, k->byte_count) ||
            !range(item->first_mapping, item->mapping_count, k->mapping_count) ||
            context >= contexts)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        least(&b.context, context);
    }
    *out = b;
    return LITRYN_OK;
}

/* The itemization's items and mappings, held: each chunk checked and its bases found (chunk), laid
 * out end to end. Charged as the records a copy would hold. */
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
    size_t logical = 0;
    size_t items = 0;
    size_t mappings = 0;
    for (size_t c = 0; c < text->chunk_count; ++c)
    {
        const litryn_text_chunk_place place = text->chunks[c];
        if (place.logical != logical || place.item != items || place.mapping != mappings)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_evaluated_chunk_bases b;
        TRY(chunk(v, text, c, contexts, v->occurrence_count, &b));
        TRY(litryn_vector_append(&v->places, &place, 1));
        litryn_text_chunk_hold(place.chunk);
        ++v->held;
        TRY(litryn_vector_append(&v->bases, &b, 1));
        logical += place.chunk->byte_count;
        items += place.chunk->item_count;
        mappings += place.chunk->mapping_count;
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

/* Whether bytes are whole UTF-8 scalars. */
static bool utf8(const unsigned char *bytes, size_t length)
{
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        /* Eight ASCII bytes between sequences at a time: each is a scalar of its own. */
        while (decoder.have == 0 && length - i >= 8)
        {
            litryn_u64 word;
            memcpy(&word, bytes + i, sizeof(word));
            if (word & UINT64_C(0x8080808080808080))
            {
                break;
            }
            i += 8;
        }
        if (i == length)
        {
            break;
        }
        (void)litryn_utf8_decode_byte(&decoder, bytes[i]);
        if (!decoder.valid)
        {
            return false;
        }
    }
    return decoder.have == 0;
}

/* Whether paragraph p, beginning where the one before it ended, is one the view holds: its records
 * within the itemization's, and a persistent empty one's owner the occurrence it names. */
static bool paragraph(const litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                      const litryn_text_paragraph *p, size_t contexts)
{
    if (!range(p->logical_start, p->logical_length, text->utf8_length) ||
        !range(p->first_item, p->item_count, text->item_count) ||
        !range(p->first_mapping, p->mapping_count, text->mapping_count) || p->context >= contexts ||
        !p->paragraph_defaults)
    {
        return false;
    }
    if (p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && p->object &&
        p->identity.domain == LITRYN_FLOW_GENERATED)
    {
        /* A generated figure: no source of its own, and so no target of any kind. */
        return !p->logical_length && !p->item_count && !p->mapping_count &&
               p->identity.occurrence < v->occurrence_count &&
               !litryn_authored_handle_is_valid(p->owner) && !p->marker_origin.length;
    }
    if (p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->transient)
    {
        const bool label = p->kind == LITRYN_TEXT_PARAGRAPH_TEXT; /* The caret stands after it. */
        if (label != (p->logical_length != 0) || label != (p->item_count != 0) ||
            label != (p->mapping_count != 0) || p->identity.domain != LITRYN_FLOW_AUTHORED ||
            p->identity.occurrence >= v->occurrence_count ||
            !litryn_authored_handle_is_valid(p->owner) ||
            (!label && !p->marker_origin.length != p->transient) ||
            p->marker_origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !origin(v, p->marker_origin))
        {
            return false;
        }
        const litryn_evaluated_occurrence *o = &v->occurrences->records[p->identity.occurrence];
        return litryn_authored_handle_equal(o->source.authored, p->owner) &&
               o->source.owner.domain == LITRYN_FLOW_AUTHORED;
    }
    return p->kind == LITRYN_TEXT_PARAGRAPH_TEXT && p->logical_length;
}

static bool same_source(const litryn_text_itemization_view *text, const litryn_evaluated_request *r)
{
    return !text->has_source || (text->source.id.value == r->identity.source_id.value &&
                                 text->source.revision == r->identity.revision &&
                                 text->source.length == r->identity.source_length);
}

/* The itemization's inline objects and maths notations, each artwork name copied: charged as
 * records and bytes. */
static litryn_result objects_of(litryn_evaluated_view *v, const litryn_text_itemization_view *text)
{
    TRY(charge(&v->work.records, v->limits.records, text->object_count));
    TRY(charge(&v->work.bytes, v->limits.bytes, text->math_bytes_length));
    TRY(litryn_vector_reserve_exact(&v->objects, text->object_count));
    for (size_t i = 0; i < text->object_count; ++i)
    {
        litryn_text_object x = text->objects[i];
        TRY(litryn_held_names_copy(&v->names, x.artwork ? x.resource : NULL, &x.resource));
        TRY(litryn_vector_append(&v->objects, &x, 1));
    }
    TRY(litryn_vector_reserve_exact(&v->math_bytes, text->math_bytes_length));
    return litryn_vector_append(&v->math_bytes, text->math_bytes, text->math_bytes_length);
}

static litryn_result build(litryn_evaluated_view *v, const litryn_evaluated_request *r)
{
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(litryn_content_realization_items(r->realization), &text));
    if (!same_source(&text, r))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(charge(&v->work.bytes, v->limits.bytes, text.utf8_length));
    TRY(litryn_vector_append(&v->text, text.utf8, text.utf8_length));
    TRY(objects_of(v, &text));
    if (!utf8(text.utf8, text.utf8_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Exact counts: room at once spares growth copying every record again. */
    TRY(litryn_vector_reserve_exact(&v->places, text.chunk_count));
    TRY(litryn_vector_reserve_exact(&v->bases, text.chunk_count));
    /* The contexts are the typography's, held rather than copied: one store whatever the views
     * (DEVELOPMENT "No artificial limits"). Each is checked, and charged as the records and bytes a
     * copy would hold. */
    const litryn_typography_store *store = litryn_typography_store_of(text.typography);
    size_t contexts = 0;
    size_t pool = 0;
    const litryn_typography_context *held = litryn_typography_store_contexts(store, &contexts);
    (void)litryn_typography_store_text(store, &pool);
    for (size_t i = 0; i < contexts; ++i)
    {
        TRY(visit(v, 1));
        const litryn_typography_context *c = &held[i];
        if (c->parent != SIZE_MAX && c->parent >= i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_typography_text strings[] = {c->values->font_family, c->values->language,
                                                  c->values->math_font};
        for (size_t k = 0; k < sizeof(strings) / sizeof(*strings); ++k)
        {
            if (!range(strings[k].offset, strings[k].length, pool))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(charge(&v->work.bytes, v->limits.bytes, strings[k].length));
            v->context_bytes += strings[k].length;
        }
        TRY(charge(&v->work.records, v->limits.records, 1));
    }
    litryn_typography_store_hold(store);
    v->store = store;
    v->chunks = litryn_content_realization_chunks(r->realization);
    v->collected = litryn_content_realization_collected(r->realization);
    litryn_driver_sequence_hold(v->chunks);
    TRY(calls(v, r));
    TRY(occurrences(v, r->realization, text.chunk_allocator));
    TRY(records(v, &text, contexts));
    TRY(litryn_vector_reserve_exact(&v->paragraphs, text.paragraph_count));
    size_t end = 0;
    for (size_t i = 0; i < text.paragraph_count; ++i)
    {
        TRY(visit(v, 1));
        const litryn_text_paragraph *p = &text.paragraphs[i];
        if (p->logical_start != end || !paragraph(v, &text, p, contexts))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        end = p->logical_start + p->logical_length;
        TRY(append(v, &v->paragraphs, p, 1));
    }
    if (end != text.utf8_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve_exact(&v->boundaries, text.boundary_count));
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

/* Charged together, as build charges them one by one. */
static litryn_result charge_all(size_t *used, size_t limit, const size_t *amounts, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        TRY(charge(used, limit, amounts[i]));
    }
    return LITRYN_OK;
}

/* Where a last chunk's suppliers stand against the edit (litryn_edit_map), of those its bases read:
 * BEFORE or AFTER when every one stands there, so its records relative to its bases are the same;
 * INSIDE when the edit made one again or they stand on both sides; UNKNOWN for none. */
static litryn_edit_side chunk_side(const litryn_evaluated_view *l,
                                   const litryn_text_chunk_place *was, const litryn_edit_map *map)
{
    const litryn_text_supplier *then = l->suppliers.data;
    litryn_edit_side side = LITRYN_EDIT_UNKNOWN;
    for (size_t j = 0; j < was->chunk->supplier_count; ++j)
    {
        /* Those its bases read (chunk): a generated one's origin is no position. */
        const litryn_text_supplier *t = &then[was->supplier + j];
        if (t->owner.domain != LITRYN_FLOW_AUTHORED && t->owner.domain != LITRYN_FLOW_SOURCE_TRIVIA)
        {
            continue;
        }
        size_t now;
        const litryn_edit_side s =
            litryn_edit_map_side(map, LITRYN_EDIT_SOURCE, t->origin_base, &now);
        if (s == LITRYN_EDIT_INSIDE || s == LITRYN_EDIT_UNKNOWN ||
            (side != LITRYN_EDIT_UNKNOWN && s != side))
        {
            return LITRYN_EDIT_INSIDE;
        }
        side = s;
    }
    return side;
}

/* A base (UINT64_MAX: none) through the map. */
static litryn_u64 base_moved(const litryn_edit_map *map, litryn_u64 base)
{
    size_t now = 0;
    return base == UINT64_MAX || litryn_edit_map_side(map, LITRYN_EDIT_SOURCE, (size_t)base,
                                                      &now) != LITRYN_EDIT_AFTER
               ? base
               : (litryn_u64)now;
}

/* What a context's text values were charged (build). */
static size_t context_bytes(const litryn_typography_context *c)
{
    return c->values->font_family.length + c->values->language.length + c->values->math_font.length;
}

/* A view taking the last one's records but for the chunks its realization made again
 * (litryn_content_realization_driven): the realization's chunks [first, first + count) in place of
 * the last view's [first, first + was) (none with as many chunks, occurrences and the same store),
 * and any other made one in place of the one at its index. Each made chunk, its paragraph's record
 * and bytes are checked as build checks them, and the contexts the realization made. Every other
 * chunk must be the one the last view held at its index, moved past the range: its records,
 * suppliers and bases are then the last view's at the bases the realization derived, its source
 * bases moved past the edit, its occurrence and context bases past the range's. The occurrences
 * are the last view's, held, where the store and their count are; else made from the
 * realization's. Charged as build charges. *taken false, the view unchanged, when the realization
 * or the last view is not one it takes, and build decides. */
/* Whether space `s`'s runs fit `was` last numbers and make `count` of them now. */
static bool runs_fit(const litryn_edit_map *map, litryn_edit_space s, size_t was, size_t count)
{
    size_t runs = 0;
    const litryn_edit_range *run = litryn_edit_map_runs(map, s, &runs);
    return (!runs || run[runs - 1].end <= was) &&
           count == was + litryn_edit_map_growth(map, s); /* Modular. */
}

/* A last number of space `s` a kept record names, moved by the runs that end at or before it. */
static size_t moved_past(const litryn_edit_map *map, litryn_edit_space s, size_t at)
{
    return at == SIZE_MAX ? at : litryn_edit_map_past(map, s, at);
}

/* A context the realization made, checked as build checks it. */
static bool context_made(const litryn_typography_context *c, size_t i, size_t pool)
{
    const litryn_typography_text strings[] = {c->values->font_family, c->values->language,
                                              c->values->math_font};
    if (c->parent != SIZE_MAX && c->parent >= i)
    {
        return false;
    }
    for (size_t k = 0; k < sizeof(strings) / sizeof(*strings); ++k)
    {
        if (!range(strings[k].offset, strings[k].length, pool))
        {
            return false;
        }
    }
    return true;
}

static litryn_result driven(litryn_evaluated_view *v, const litryn_evaluated_request *r,
                            bool *taken)
{
    *taken = false;
    const litryn_evaluated_view *l = r->last;
    const size_t *made = NULL;
    size_t m = 0;
    const litryn_edit_map *map = NULL;
    const litryn_driver_sequence *sequence = litryn_content_realization_chunks(r->realization);
    if (!l || !sequence || !l->chunks ||
        !litryn_content_realization_driven(r->realization, &made, &m, &map) || r->call_count ||
        l->calls.length || l->components.length || l->forwards.length || l->bytes.length ||
        !l->occurrences || !l->occurrences->shared || l->depth > v->limits.depth)
    {
        return LITRYN_OK;
    }
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(litryn_content_realization_items(r->realization), &text));
    const litryn_typography_store *store = litryn_typography_store_of(text.typography);
    const size_t n = text.chunk_count;
    const size_t ln = l->places.length;
    const size_t occurrence_count = litryn_content_realization_occurrence_count(r->realization);
    /* The range of chunks made in place of others, and how the occurrences and contexts past it
     * moved: none where the store and every count are the last ones'. */
    const bool same = store == l->store && n == ln && occurrence_count == l->occurrence_count &&
                      text.boundary_count == l->boundaries.length;
    const unsigned stated =
        1u << LITRYN_EDIT_CHUNKS | 1u << LITRYN_EDIT_OCCURRENCES | 1u << LITRYN_EDIT_CONTEXTS;
    if (!same && (map->known & stated) != stated)
    {
        return LITRYN_OK;
    }
    /* The runs of chunks, occurrences and contexts made in place of others: none where the store
     * and every count are the last ones'. */
    const litryn_edit_map unchanged = {.known = stated};
    const litryn_edit_map *runs = same ? &unchanged : map;
    size_t contexts = 0;
    size_t last_contexts = 0;
    size_t pool = 0;
    const litryn_typography_context *now = litryn_typography_store_contexts(store, &contexts);
    const litryn_typography_context *then =
        litryn_typography_store_contexts(l->store, &last_contexts);
    (void)litryn_typography_store_text(store, &pool);
    /* Each run of chunks with the run of occurrences it made. */
    size_t chunk_runs = 0;
    size_t occurrence_runs = 0;
    (void)litryn_edit_map_runs(runs, LITRYN_EDIT_CHUNKS, &chunk_runs);
    (void)litryn_edit_map_runs(runs, LITRYN_EDIT_OCCURRENCES, &occurrence_runs);
    if (!same_source(&text, r) || l->paragraphs.length + 1 != ln || text.paragraph_count + 1 != n ||
        chunk_runs != occurrence_runs || !runs_fit(runs, LITRYN_EDIT_CHUNKS, ln, n) ||
        !runs_fit(runs, LITRYN_EDIT_CONTEXTS, last_contexts, contexts) || m > text.paragraph_count)
    {
        return LITRYN_OK;
    }
    const litryn_text_chunk_place *was = l->places.data;
    /* Every chunk the last view's at its index but those the realization made again and those
     * whose sources stand on both sides of the edit (a paragraph around a note's body), which it
     * makes again; none of a taken one's origins the edit's. */
    size_t made_mappings = 0;
    size_t made_items = 0;
    for (size_t i = 0, k = 0; i < n; ++i)
    {
        const bool realized = k < m && made[k] == i;
        if (realized && k && made[k - 1] >= i)
        {
            return LITRYN_OK;
        }
        k += realized;
        const size_t j = litryn_edit_map_last(runs, LITRYN_EDIT_CHUNKS, i);
        if (!realized && (j == SIZE_MAX || text.chunks[i].chunk != was[j].chunk))
        {
            return LITRYN_OK;
        }
        if (!realized && chunk_side(l, &was[j], map) != LITRYN_EDIT_INSIDE)
        {
            continue;
        }
        made_mappings += text.chunks[i].chunk ? text.chunks[i].chunk->mapping_count : 0;
        made_items += text.chunks[i].chunk ? text.chunks[i].chunk->item_count : 0;
        TRY(litryn_vector_append(&v->made, &i, 1));
    }
    /* The contexts the realization made, checked as build checks them; every other one is the
     * last store's at its place, moved past them. */
    size_t context_charge = l->context_bytes;
    size_t remade_count = 0;
    const litryn_edit_range *remade =
        litryn_edit_map_runs(runs, LITRYN_EDIT_CONTEXTS, &remade_count);
    size_t context_moved = 0; /* Modular. */
    for (size_t k = 0; k < remade_count; ++k)
    {
        for (size_t i = remade[k].start; i < remade[k].end; ++i)
        {
            context_charge -= context_bytes(&then[i]);
        }
        for (size_t i = remade[k].start + context_moved;
             i < remade[k].start + context_moved + remade[k].length; ++i)
        {
            if (!context_made(&now[i], i, pool))
            {
                v->made.length = 0;
                return LITRYN_OK;
            }
            context_charge += context_bytes(&now[i]);
        }
        context_moved += remade[k].length - (remade[k].end - remade[k].start);
    }
    const litryn_evaluated_work work = v->work; /* As it was, should build decide. */
    litryn_typography_store_hold(store);
    v->store = store;
    if (same)
    {
        ++l->occurrences->references;
        v->occurrences = l->occurrences;
        v->occurrence_count = l->occurrence_count;
        v->depth = l->depth;
    }
    else
    {
        /* Made as build makes them, which charges them. */
        TRY(occurrences(v, r->realization, text.chunk_allocator));
    }
    const size_t *again = v->made.data;
    for (size_t k = 0; k < v->made.length; ++k)
    {
        const size_t i = again[k];
        if (i == text.paragraph_count)
        {
            continue; /* The records past the last paragraph: its chunk checked below. */
        }
        if (i > text.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph *p = &text.paragraphs[i];
        const size_t start = p->logical_start;
        const size_t end = start + p->logical_length;
        /* An empty paragraph has no bytes. Its proof is the same occurrence,
         * owner and origin check that build makes in paragraph(). */
        if (!text.chunks[i].chunk || !paragraph(v, &text, p, contexts) ||
            /* Its bytes whole scalars, the bytes around it beginning theirs. */
            (start < text.utf8_length && (text.utf8[start] & 0xC0) == 0x80) ||
            (end < text.utf8_length && (text.utf8[end] & 0xC0) == 0x80) ||
            (p->logical_length && !utf8(text.utf8 + start, p->logical_length)))
        {
            /* Build decides, from nothing. */
            litryn_typography_store_drop(v->store);
            occurrence_block_drop(v->occurrences);
            v->store = NULL;
            v->occurrences = NULL;
            v->occurrence_count = v->depth = 0;
            v->made.length = 0;
            v->work = work;
            return LITRYN_OK;
        }
    }
    /* Charged as build charges: the text and contexts' bytes; contexts, occurrences, items,
     * mappings, paragraphs and boundaries as records; each as a visit, the made chunks' records by
     * their checks. */
    const size_t charged_occurrences = same ? l->occurrence_count : 0;
    const size_t bytes_charged[] = {text.utf8_length, context_charge};
    const size_t records_charged[] = {contexts,        charged_occurrences,  text.mapping_count,
                                      text.item_count, text.paragraph_count, text.boundary_count};
    const size_t visits_charged[] = {contexts,
                                     charged_occurrences,
                                     text.mapping_count - made_mappings,
                                     text.item_count - made_items,
                                     text.paragraph_count,
                                     text.boundary_count};
    TRY(charge_all(&v->work.bytes, v->limits.bytes, bytes_charged, 2));
    TRY(charge_all(&v->work.records, v->limits.records, records_charged, 6));
    TRY(charge_all(&v->work.visits, v->limits.visits, visits_charged, 6));
    TRY(litryn_vector_reserve_exact(&v->text, text.utf8_length));
    TRY(litryn_vector_append(&v->text, text.utf8, text.utf8_length));
    TRY(objects_of(v, &text));
    TRY(litryn_vector_reserve_exact(&v->paragraphs, text.paragraph_count));
    TRY(litryn_vector_append(&v->paragraphs, text.paragraphs, text.paragraph_count));
    TRY(litryn_vector_reserve_exact(&v->boundaries, text.boundary_count));
    TRY(litryn_vector_append(&v->boundaries, text.boundaries, text.boundary_count));
    TRY(litryn_vector_reserve_exact(&v->suppliers, text.supplier_count));
    TRY(litryn_vector_append(&v->suppliers, text.suppliers, text.supplier_count));
    TRY(litryn_vector_reserve_exact(&v->bases, n));
    const litryn_evaluated_chunk_bases *last_bases = l->bases.data;
    for (size_t i = 0, k = 0; i < n; ++i)
    {
        litryn_evaluated_chunk_bases b;
        if (k < v->made.length && again[k] == i)
        {
            TRY(chunk(v, &text, i, contexts, v->occurrence_count, &b));
            ++k;
        }
        else
        {
            const size_t j = litryn_edit_map_last(runs, LITRYN_EDIT_CHUNKS, i);
            b = last_bases[j];
            if (chunk_side(l, &was[j], map) == LITRYN_EDIT_AFTER)
            {
                /* Through the map, as the realization moved its suppliers: a footnote's body
                 * collected after the edit in the flow may stand before it in the source. */
                b.source = base_moved(map, b.source);
                b.empty_source = base_moved(map, b.empty_source);
            }
            b.occurrence = moved_past(runs, LITRYN_EDIT_OCCURRENCES, b.occurrence);
            b.context = moved_past(runs, LITRYN_EDIT_CONTEXTS, b.context);
        }
        TRY(litryn_vector_append(&v->bases, &b, 1));
    }
    TRY(litryn_vector_reserve_exact(&v->places, n));
    TRY(litryn_vector_append(&v->places, text.chunks, n));
    for (size_t i = 0; i < n; ++i)
    {
        litryn_text_chunk_hold(text.chunks[i].chunk);
    }
    v->held = n;
    v->context_bytes = context_charge;
    litryn_driver_sequence_hold(sequence);
    v->chunks = sequence;
    v->collected = litryn_content_realization_collected(r->realization);
    v->item_count = text.item_count;
    v->mapping_count = text.mapping_count;
    v->taken = true;
    v->taken_from = l->identity;
    v->taken_story = l->story_content;
    /* Each run of chunks in paragraphs: a run reaching the chunk past the last paragraph, made
     * with it, holds one paragraph fewer than chunks, then and now. */
    const litryn_edit_range *chunks = litryn_edit_map_runs(runs, LITRYN_EDIT_CHUNKS, &chunk_runs);
    TRY(litryn_vector_reserve_exact(&v->taken_runs, chunk_runs));
    for (size_t k = 0; k < chunk_runs; ++k)
    {
        const litryn_edit_range *c = &chunks[k];
        const size_t first = c->start + litryn_edit_map_moved(runs, LITRYN_EDIT_CHUNKS, k);
        const size_t replaced = c->end - c->start;
        const bool last_chunk = c->length && replaced && first + c->length == n;
        const litryn_evaluated_run run = {
            .first = first,
            .was_first = c->start,
            .was_count = replaced - last_chunk,
            .count = c->length - last_chunk,
            .occurrences = litryn_edit_map_moved(runs, LITRYN_EDIT_OCCURRENCES, k + 1)};
        (void)litryn_vector_append(&v->taken_runs, &run, 1); /* Reserved. */
    }
    v->taken_moved = !same;
    *taken = true;
    return LITRYN_OK;
}

#define ARRAYS(X) \
    X(bytes, unsigned char) \
    X(text, unsigned char) \
    X(paragraphs, litryn_text_paragraph) \
    X(boundaries, litryn_text_boundary) \
    X(forwards, litryn_evaluated_forward) \
    X(components, litryn_evaluated_component) \
    X(calls, litryn_evaluated_call) \
    X(fields, litryn_evaluated_field) \
    X(definitions, litryn_evaluated_definition) \
    X(made, size_t) \
    X(taken_runs, litryn_evaluated_run) \
    X(places, litryn_text_chunk_place) \
    X(suppliers, litryn_text_supplier) \
    X(bases, litryn_evaluated_chunk_bases) \
    X(objects, litryn_text_object) X(math_bytes, unsigned char)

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
        r->limits.storage_bytes == 0)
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
    litryn_held_names_init(&v->names, bounded);
    bool taken = false;
    if (status == LITRYN_OK && r->last)
    {
        status = driven(v, r, &taken);
    }
    if (status == LITRYN_OK && !taken)
    {
        status = build(v, r);
    }
    const size_t chunks = v->places.length;
    const size_t again = taken ? v->made.length : chunks;
    litryn_evaluated_report report = {
        .outcome = LITRYN_EVALUATED_PROJECTED,
        .view = v,
        .work = v->work,
        .taken = taken,
        .stage = {.made = again, .copied = chunks - again, .compared = chunks - again}};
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
        report.taken = false;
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
    litryn_typography_store_drop(v->store);
    litryn_driver_sequence_drop(v->chunks);
    occurrence_block_drop(v->occurrences);
#define DESTROY(name, type) litryn_vector_destroy(&v->name);
    ARRAYS(DESTROY)
#undef DESTROY
    litryn_held_names_destroy(&v->names);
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
                                          .supplier_count = v->suppliers.length,
                                          .objects = v->objects.data,
                                          .object_count = v->objects.length,
                                          .math_bytes = v->math_bytes.data,
                                          .math_bytes_length = v->math_bytes.length};
}

size_t litryn_evaluated_next_marker(const litryn_evaluated_view *v, size_t first, size_t end)
{
    if (!v || !v->chunks || first > end || end > v->paragraphs.length ||
        end > litryn_driver_sequence_count(v->chunks))
    {
        return SIZE_MAX;
    }
    const size_t found =
        litryn_driver_sequence_find_flagged(v->chunks, first, LITRYN_CONTENT_CHUNK_MARKER);
    return found < end ? found : end;
}

litryn_result litryn_evaluated_get(const litryn_evaluated_view *v, litryn_evaluated_snapshot *out)
{
    if (v == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t context_count = 0;
    size_t context_text_length = 0;
    const litryn_typography_context *contexts =
        litryn_typography_store_contexts(v->store, &context_count);
    const unsigned char *context_text =
        litryn_typography_store_text(v->store, &context_text_length);
    *out =
        (litryn_evaluated_snapshot){.identity = v->identity,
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
                                    .contexts = contexts,
                                    .context_count = context_count,
                                    .context_text = context_text,
                                    .context_text_length = context_text_length,
                                    .occurrences = v->occurrences ? v->occurrences->records : NULL,
                                    .occurrence_count = v->occurrence_count,
                                    VIEW(forwards, forward),
                                    VIEW(components, component),
                                    VIEW(calls, call),
                                    VIEW(fields, field),
                                    VIEW(definitions, definition)
#undef VIEW
    };
    return LITRYN_OK;
}

litryn_result litryn_evaluated_realized(const litryn_evaluated_view *v,
                                        litryn_content_realized *out)
{
    if (v == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_content_realized){
        .records = records_of(v),
        .store = v->store,
        .occurrences = v->occurrences ? (const unsigned char *)v->occurrences->records +
                                            offsetof(litryn_evaluated_occurrence, source)
                                      : NULL,
        .occurrence_count = v->occurrence_count,
        .stride = sizeof(litryn_evaluated_occurrence),
        .chunks = v->chunks,
        .collected = v->collected};
    return LITRYN_OK;
}

litryn_result litryn_evaluated_validate_input(const litryn_evaluated_view *v,
                                              const litryn_text_itemization *input)
{
    return v && input && v->input == input ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool same_bytes(const litryn_vector *a, const litryn_vector *b)
{
    return a->length == b->length &&
           (a->length == 0 || memcmp(a->data, b->data, a->length * a->element_size) == 0);
}

/* Paragraphs, boundaries and suppliers compare field by field: their padding is never written, so
 * their bytes may differ where every field is equal. */
static bool same_paragraph(const litryn_text_paragraph *a, const litryn_text_paragraph *b)
{
    return litryn_flow_owner_same(a->identity, b->identity) &&
           litryn_authored_handle_equal(a->owner, b->owner) && a->context == b->context &&
           a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->first_item == b->first_item && a->item_count == b->item_count &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           a->kind == b->kind && a->paragraph_defaults == b->paragraph_defaults &&
           a->written_break == b->written_break &&
           litryn_composition_spec_same(&a->paragraph_composition, &b->paragraph_composition) &&
           a->lone_placement == b->lone_placement && a->heading_level == b->heading_level &&
           litryn_authored_origin_same(a->marker_origin, b->marker_origin) &&
           a->list_marker == b->list_marker && a->object == b->object &&
           a->malformed == b->malformed && a->continues == b->continues &&
           a->continues_lead == b->continues_lead && a->separated_before == b->separated_before &&
           a->unindented == b->unindented && a->transient == b->transient &&
           litryn_quantity_length_same(a->object_width, b->object_width) &&
           litryn_quantity_length_same(a->object_height, b->object_height) &&
           a->object_resource == b->object_resource &&
           !memcmp(a->object_digest, b->object_digest, sizeof(a->object_digest)) &&
           a->object_artwork == b->object_artwork && a->object_sized == b->object_sized &&
           a->object_fit == b->object_fit && a->object_align == b->object_align &&
           a->object_clip == b->object_clip && a->object_place == b->object_place &&
           a->edge == b->edge && a->object_span == b->object_span &&
           a->object_nudged == b->object_nudged &&
           litryn_quantity_length_same(a->object_nudge[0], b->object_nudge[0]) &&
           litryn_quantity_length_same(a->object_nudge[1], b->object_nudge[1]) &&
           litryn_publishing_wrap_same(&a->object_wrap, &b->object_wrap);
}

static bool same_boundary(const litryn_text_boundary *a, const litryn_text_boundary *b)
{
    return litryn_flow_owner_same(a->owner, b->owner) &&
           litryn_authored_origin_same(a->origin, b->origin) &&
           a->generated_start == b->generated_start && a->generated_length == b->generated_length &&
           a->logical_offset == b->logical_offset;
}

static bool same_supplier(const litryn_text_supplier *a, const litryn_text_supplier *b)
{
    return litryn_flow_owner_same(a->owner, b->owner) &&
           litryn_authored_handle_equal(a->text, b->text) && a->context == b->context &&
           a->origin_base == b->origin_base;
}

/* Whether two views' paragraphs, boundaries and suppliers are the same. */
static bool same_text_records(const litryn_evaluated_view *a, const litryn_evaluated_view *b)
{
    const litryn_text_paragraph *pa = a->paragraphs.data;
    const litryn_text_paragraph *pb = b->paragraphs.data;
    const litryn_text_boundary *ba = a->boundaries.data;
    const litryn_text_boundary *bb = b->boundaries.data;
    const litryn_text_supplier *sa = a->suppliers.data;
    const litryn_text_supplier *sb = b->suppliers.data;
    bool equal = a->paragraphs.length == b->paragraphs.length &&
                 a->boundaries.length == b->boundaries.length &&
                 a->suppliers.length == b->suppliers.length;
    for (size_t i = 0; equal && i < a->paragraphs.length; ++i)
    {
        equal = same_paragraph(&pa[i], &pb[i]);
    }
    for (size_t i = 0; equal && i < a->boundaries.length; ++i)
    {
        equal = same_boundary(&ba[i], &bb[i]);
    }
    for (size_t i = 0; equal && i < a->suppliers.length; ++i)
    {
        equal = same_supplier(&sa[i], &sb[i]);
    }
    return equal;
}

static bool same_occurrence(const litryn_evaluated_occurrence *a,
                            const litryn_evaluated_occurrence *b)
{
    const litryn_content_occurrence *x = &a->source;
    const litryn_content_occurrence *y = &b->source;
    return a->component == b->component && a->depth == b->depth && a->forward == b->forward &&
           x->owner.domain == y->owner.domain && x->owner.occurrence == y->owner.occurrence &&
           x->owner.construction == y->owner.construction && x->parent == y->parent &&
           x->edge == y->edge && x->invocation == y->invocation && x->forward == y->forward &&
           x->call == y->call && x->value_identity == y->value_identity &&
           x->generator.command == y->generator.command && x->generator.lua == y->generator.lua &&
           x->has_reference == y->has_reference && x->reference_call == y->reference_call &&
           (!x->has_reference ||
            (x->reference.identity == y->reference.identity &&
             x->reference.version == y->reference.version &&
             litryn_authored_handle_equal(x->reference.content, y->reference.content))) &&
           litryn_authored_handle_equal(x->authored, y->authored) && x->context == y->context &&
           x->note_mark == y->note_mark;
}

bool litryn_evaluated_equal(const litryn_evaluated_view *a, const litryn_evaluated_view *b)
{
    if (!a || !b || a->store != b->store || !litryn_driver_sequence_equal(a->chunks, b->chunks) ||
        a->occurrence_count != b->occurrence_count || a->item_count != b->item_count ||
        a->mapping_count != b->mapping_count || a->work.bytes != b->work.bytes ||
        a->work.records != b->work.records || a->work.visits != b->work.visits ||
        !same_bytes(&a->text, &b->text) || !same_text_records(a, b) ||
        !same_bytes(&a->places, &b->places) || !same_bytes(&a->bytes, &b->bytes) ||
        a->calls.length != b->calls.length || a->components.length != b->components.length ||
        a->forwards.length != b->forwards.length || a->bases.length != b->bases.length)
    {
        return false;
    }
    const litryn_text_itemization_view ra = records_of(a);
    const litryn_text_itemization_view rb = records_of(b);
    if (!litryn_text_objects_equal(&ra, &rb))
    {
        return false;
    }
    for (size_t i = 0; i < a->occurrence_count; ++i)
    {
        if (!same_occurrence(&a->occurrences->records[i], &b->occurrences->records[i]))
        {
            return false;
        }
    }
    const litryn_evaluated_chunk_bases *x = a->bases.data;
    const litryn_evaluated_chunk_bases *y = b->bases.data;
    for (size_t i = 0; i < a->bases.length; ++i)
    {
        if (x[i].source != y[i].source || x[i].empty_source != y[i].empty_source ||
            x[i].occurrence != y[i].occurrence || x[i].construction != y[i].construction ||
            x[i].context != y[i].context)
        {
            return false;
        }
    }
    return true;
}

/* A run of paragraphs appended to `runs` (litryn_evaluated_run), joined with the run before it
 * where they touch or overlap. */
static litryn_result run_push(litryn_vector *runs, litryn_evaluated_run r)
{
    litryn_evaluated_run *last =
        runs->length ? (litryn_evaluated_run *)runs->data + runs->length - 1 : NULL;
    if (last && r.first <= last->first + last->count)
    {
        const size_t end = r.first + r.count;
        const size_t was_end = r.was_first + r.was_count;
        last->count = end > last->first + last->count ? end - last->first : last->count;
        last->was_count = was_end > last->was_first + last->was_count ? was_end - last->was_first
                                                                      : last->was_count;
        last->occurrences = r.occurrences;
        return LITRYN_OK;
    }
    return litryn_vector_append(runs, &r, 1);
}

litryn_result litryn_evaluated_paragraph_runs(const litryn_evaluated_taken *taken,
                                              size_t paragraphs, litryn_vector *runs, bool *ranged)
{
    *ranged = false;
    runs->length = 0;
    size_t was_paragraphs = paragraphs; /* Modular: exact. */
    for (size_t r = 0; r < taken->run_count; ++r)
    {
        was_paragraphs -= taken->runs[r].count - taken->runs[r].was_count;
    }
    size_t k = 0;      /* The next made chunk. */
    size_t growth = 0; /* Of the view's runs pushed, modular. */
    size_t moved = 0;  /* Their occurrences', modular. */
    for (size_t r = 0; r <= taken->run_count; ++r)
    {
        const litryn_evaluated_run *run = r < taken->run_count ? &taken->runs[r] : NULL;
        const size_t until = run ? run->first : paragraphs;
        /* The chunks made alone before it, each a run of one. */
        for (; k < taken->made_count && taken->made[k] < until; ++k)
        {
            const size_t i = taken->made[k];
            TRY(run_push(runs, (litryn_evaluated_run){i, 1, i - growth, 1, moved}));
        }
        if (!run)
        {
            break;
        }
        if (run->first + run->count > paragraphs ||
            run->was_first + run->was_count > was_paragraphs ||
            run->first != run->was_first + growth)
        {
            return LITRYN_OK;
        }
        litryn_evaluated_run joined = *run;
        /* Those made inside it, and one right after it, joined. */
        for (; k < taken->made_count && taken->made[k] <= joined.first + joined.count &&
               taken->made[k] < paragraphs;
             ++k)
        {
            if (taken->made[k] == joined.first + joined.count)
            {
                ++joined.count;
                ++joined.was_count;
            }
        }
        if (!joined.was_count && joined.first)
        {
            --joined.first;
            --joined.was_first;
            ++joined.count;
            ++joined.was_count;
        }
        else if (!joined.was_count && joined.first + joined.count < paragraphs &&
                 joined.was_first < was_paragraphs)
        {
            ++joined.count;
            ++joined.was_count;
        }
        growth += run->count - run->was_count;
        moved = run->occurrences;
        TRY(run_push(runs, joined));
    }
    const litryn_evaluated_run *joined = runs->data;
    *ranged = runs->length != 0;
    for (size_t i = 0; *ranged && i < runs->length; ++i)
    {
        *ranged = joined[i].was_count != 0;
    }
    return LITRYN_OK;
}

bool litryn_evaluated_taken_from(const litryn_evaluated_view *v, const litryn_evaluated_view *last,
                                 litryn_evaluated_taken *out)
{
    if (!v || !last || !v->taken)
    {
        return false;
    }
    const litryn_evaluated_identity *a = &v->taken_from;
    const litryn_evaluated_identity *b = &last->identity;
    if (a->publication != b->publication || a->evaluation != b->evaluation ||
        a->revision != b->revision || a->source_id.value != b->source_id.value ||
        a->source_length != b->source_length ||
        !litryn_authored_handle_equal(v->taken_story, last->story_content))
    {
        return false;
    }
    *out = (litryn_evaluated_taken){.made = v->made.data,
                                    .made_count = v->made.length,
                                    .runs = v->taken_runs.data,
                                    .run_count = v->taken_runs.length,
                                    .moved = v->taken_moved,
                                    .before = last->chunks,
                                    .after = v->chunks};
    return true;
}

size_t litryn_evaluated_previous_paragraph(const void *taken, size_t now)
{
    const litryn_evaluated_taken *t = taken;
    litryn_driver_chunk chunk;
    if (litryn_driver_sequence_chunk(t->after, now, &chunk) != LITRYN_OK || !chunk.identity)
    {
        return SIZE_MAX;
    }
    const size_t first = litryn_driver_sequence_named(t->after, chunk.identity);
    const size_t prior = litryn_driver_sequence_named(t->before, chunk.identity);
    if (first > now || prior == SIZE_MAX || now - first > SIZE_MAX - prior)
    {
        return SIZE_MAX;
    }
    const size_t at = prior + (now - first);
    litryn_driver_chunk old;
    return litryn_driver_sequence_chunk(t->before, at, &old) == LITRYN_OK &&
                   old.identity == chunk.identity
               ? at
               : SIZE_MAX;
}
