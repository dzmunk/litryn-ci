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
    const litryn_text_itemization *input; /* Live construction association only. */
    litryn_evaluated_limits limits;
    litryn_evaluated_work work;
    litryn_vector bytes;
    litryn_sealed_text *held;
    litryn_text_itemization_view records;
    /* The typography's contexts, held, not copied (litryn_typography_store). */
    const litryn_typography_store *store;
    size_t occurrence_count, depth; /* Its occurrences, and no less than the deepest's depth. */
    size_t context_bytes;           /* What its contexts' text values were charged. */
    /* With `taken`, the view it took its records from but for the chunks its realization made
     * again (`made`, their indices), by that view's identity and story
     * (litryn_evaluated_taken_from). */
    litryn_evaluated_identity taken_from;
    /* With `taken`: the runs of the last view's paragraphs it made again in place of others
     * (litryn_evaluated_run), ascending, every paragraph between them moved. */
    litryn_vector taken_runs;
    /* Each occurrence's litryn_evaluated_placement; none for a story of no calls. */
    litryn_vector placements;
    litryn_vector components, calls, fields, definitions, forwards, made;
    /* Its realization's chunks as the driver walks them (litryn_content_realization_chunks),
     * held. */
    const litryn_driver_sequence *chunks;
    litryn_authored_handle story_content, taken_story;
    bool limited, failed, taken;
    bool taken_moved; /* Its store, chunks, or occurrences other than last's. */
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

/* The depth of an occurrence under `parent` in *depth, which holds that of `last`, the one before
 * it (0 with none, SIZE_MAX): its parent encloses the one before it or is it, each occurrence's
 * following it before anything after it. */
static litryn_result depth_under(const litryn_text_sequence *chunks, litryn_text_cursor *at,
                                 size_t last, size_t parent, size_t *depth)
{
    for (; last != parent; --*depth)
    {
        if (last == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last = litryn_content_occurrence_parent(chunks, at, last);
    }
    ++*depth;
    return LITRYN_OK;
}

static litryn_evaluated_placement placement_of(const litryn_evaluated_view *v, size_t occurrence)
{
    return occurrence < v->placements.length
               ? ((const litryn_evaluated_placement *)v->placements.data)[occurrence]
               : (litryn_evaluated_placement){SIZE_MAX, SIZE_MAX, SIZE_MAX};
}

/* The realization's occurrences [first, end) checked, `contexts` in all, those before them
 * already; each one's placement and what it is of its call recorded. */
static litryn_result occurrences(litryn_evaluated_view *v, const litryn_content_realization *r,
                                 size_t first, size_t end, size_t contexts)
{
    const litryn_text_sequence *chunks = v->records.chunks;
    litryn_text_cursor at = {0};
    litryn_text_cursor above = {0}; /* Of the occurrences enclosing them. */
    size_t depth = 0;
    size_t last = SIZE_MAX;
    if (first < end && first)
    {
        /* As if its parent, checked already, came just before it. */
        litryn_content_occurrence o;
        TRY(litryn_content_realization_occurrence(r, &at, first, &o));
        last = o.parent;
        for (size_t p = last; p != SIZE_MAX;
             p = litryn_content_occurrence_parent(chunks, &above, p))
        {
            ++depth;
        }
    }
    for (size_t i = first; i < end; ++i)
    {
        TRY(visit(v, 1));
        litryn_content_occurrence o;
        TRY(litryn_content_realization_occurrence(r, &at, i, &o));
        if (o.parent != SIZE_MAX && o.parent >= i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (o.context >= contexts || (o.call != SIZE_MAX && o.call >= v->calls.length) ||
            (o.reference_call != SIZE_MAX && o.reference_call >= v->calls.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_evaluated_placement enclosing = placement_of(v, o.parent);
        const size_t parent = enclosing.component;
        TRY(depth_under(chunks, &above, last, o.parent, &depth));
        last = i;
        if (depth > v->limits.depth)
        {
            return LITRYN_ERROR_LIMIT;
        }
        v->depth = depth > v->depth ? depth : v->depth;
        litryn_evaluated_placement placed = enclosing;
        placed.reference_call = o.reference_call;
        if (o.note_mark)
        {
            /* A generated note's body, entered again after its text or under an \\endnotes
             * (doc.footnote, doc.endnote): its mark's, of the same call, met before it. */
            litryn_content_occurrence mark;
            if (o.note_mark - 1 >= i || o.owner.domain != LITRYN_FLOW_GENERATED || o.invocation ||
                litryn_content_realization_occurrence(r, &above, o.note_mark - 1, &mark) !=
                    LITRYN_OK ||
                mark.call != o.call || mark.owner.domain != LITRYN_FLOW_GENERATED)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            placed.component = placement_of(v, o.note_mark - 1).component;
        }
        if (o.invocation)
        {
            placed.forward = SIZE_MAX; /* A nested callback needs its own declaration. */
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
            placed.component = v->components.length;
            const litryn_evaluated_component *components = v->components.data;
            litryn_evaluated_component component = {
                .call = o.call,
                .occurrence = i,
                .parent = parent,
                .outermost = parent == SIZE_MAX ? placed.component : components[parent].outermost,
                .end = placed.component + 1};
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
                o.owner.domain != LITRYN_FLOW_GENERATED || placed.component == SIZE_MAX ||
                o.reference_call != o.call || o.generator.command == NULL ||
                o.generator.setup_fragment)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_evaluated_call *call =
                &((const litryn_evaluated_call *)v->calls.data)[o.reference_call];
            const litryn_evaluated_forward forward = {.occurrence = i,
                                                      .component = placed.component,
                                                      .call = o.reference_call,
                                                      .field = call->first_field +
                                                               o.reference.input_ordinal,
                                                      .reference = o.reference};
            placed.forward = v->forwards.length;
            TRY(append(v, &v->forwards, &forward, 1));
        }
        TRY(charge(&v->work.records, v->limits.records, 1));
        if (v->calls.length)
        {
            TRY(litryn_vector_append(&v->placements, &placed, 1));
        }
    }
    return LITRYN_OK;
}

/* What the occurrences placed of the calls: each call somewhere, each declaration's state and each
 * component's end. */
static litryn_result placements(litryn_evaluated_view *v)
{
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

/* Checks a chunk by its suppliers' reaches, as its mappings and items one by one would be (chunk):
 * every mapping is into the document itself, so a supplier's least start and greatest end decide
 * whether all of its origins lie in the source. Undecided (an origin before the document's start,
 * or offsets past a signed one's half), chunk reads them one by one. */
static litryn_result chunk_reaches(litryn_evaluated_view *v, const litryn_text_place *c,
                                   size_t contexts, bool *decided)
{
    *decided = false;
    const litryn_text_chunk *k = c->chunk;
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
        const litryn_text_supplier t = litryn_text_place_supplier(c, s);
        if (t.context >= contexts || t.owner.occurrence >= v->occurrence_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const int64_t base = (int64_t)(t.origin_base <= (size_t)INT64_MAX / 2 ? t.origin_base : 0);
        const int64_t lowest = r->start < r->empty_start ? r->start : r->empty_start;
        if (t.origin_base > (size_t)INT64_MAX / 2 || base + lowest < 0)
        {
            return LITRYN_OK;
        }
        if (litryn_text_supplier_positioned(&t) && base + r->end > length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(visit(v, k->mapping_count));
    TRY(visit(v, k->item_count));
    *decided = true;
    return LITRYN_OK;
}

/* A chunk of the itemization checked as it is laid out (its records within it and the
 * itemization's), each record as the view reads it. */
static litryn_result chunk(litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                           const litryn_text_place *c, size_t contexts)
{
    const litryn_text_chunk *k = c->chunk;
    if (!range(c->logical, k->byte_count, text->utf8_length) ||
        !range(c->item, k->item_count, text->item_count) ||
        !range(c->mapping, k->mapping_count, text->mapping_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool decided = false;
    if (k->reaches)
    {
        TRY(chunk_reaches(v, c, contexts, &decided));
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
        const litryn_text_supplier t = litryn_text_place_supplier(c, m->supplier);
        const litryn_authored_origin origin_of = {.source_entry = m->source_entry,
                                                  .start = t.origin_base + m->origin_start,
                                                  .length = m->origin_length};
        if (t.context >= contexts || t.owner.occurrence >= v->occurrence_count ||
            (litryn_text_supplier_positioned(&t) && !origin(v, origin_of)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    for (size_t j = 0; !decided && j < k->item_count; ++j)
    {
        TRY(visit(v, 1));
        const litryn_text_item_record record = litryn_text_chunk_item(k, j);
        const litryn_text_item_record *item = &record;
        if (!range(item->logical_start, item->logical_length, k->byte_count) ||
            !range(item->first_mapping, item->mapping_count, k->mapping_count) ||
            (item->mapping_count &&
             litryn_text_place_context(c, litryn_text_chunk_supplier(k, item->first_mapping)) >=
                 contexts) ||
            !contexts)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* The itemization's items and mappings, held: each chunk checked (chunk), laid out end to end.
 * Charged as the records a copy would hold. */
static litryn_result records(litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                             size_t contexts)
{
    if (text->chunk_count != text->paragraph_count + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(charge(&v->work.records, v->limits.records, text->mapping_count));
    TRY(charge(&v->work.records, v->limits.records, text->item_count));
    size_t logical = 0;
    size_t items = 0;
    size_t mappings = 0;
    litryn_text_cursor cursor = {0};
    for (size_t c = 0; c < text->chunk_count; ++c)
    {
        const litryn_text_place place = *litryn_text_place_at(&cursor, text->chunks, c);
        if (place.logical != logical || place.item != items || place.mapping != mappings)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(chunk(v, text, &place, contexts));
        logical += place.chunk->byte_count;
        items += place.chunk->item_count;
        mappings += place.chunk->mapping_count;
    }
    if (logical != text->utf8_length || items != text->item_count ||
        mappings != text->mapping_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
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
 * within the itemization's, its bytes whole scalars, and a persistent empty one's owner the
 * occurrence it names. */
static bool paragraph(const litryn_evaluated_view *v, const litryn_text_itemization_view *text,
                      const litryn_text_paragraph *p, size_t contexts)
{
    if (!range(p->logical_start, p->logical_length, text->utf8_length) ||
        !range(p->first_item, p->item_count, text->item_count) ||
        !range(p->first_mapping, p->mapping_count, text->mapping_count) || p->context >= contexts ||
        !p->record->paragraph_defaults)
    {
        return false;
    }
    if (p->logical_length)
    {
        litryn_text_cursor at = {0};
        const unsigned char *bytes = litryn_text_bytes_at(text, litryn_text_view_cursor(text, &at),
                                                          p->logical_start, p->logical_length);
        if (!bytes || !utf8(bytes, p->logical_length))
        {
            return false;
        }
    }
    if (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && p->record->object &&
        p->identity.domain == LITRYN_FLOW_GENERATED)
    {
        /* A generated figure: no source of its own, and so no target of any kind. */
        return !p->logical_length && !p->item_count && !p->mapping_count &&
               p->identity.occurrence < v->occurrence_count &&
               !litryn_authored_handle_is_valid(p->owner) && !p->marker_origin.length;
    }
    if (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->record->transient)
    {
        const bool label =
            p->record->kind == LITRYN_TEXT_PARAGRAPH_TEXT; /* The caret stands after it. */
        if (label != (p->logical_length != 0) || label != (p->item_count != 0) ||
            label != (p->mapping_count != 0) || p->identity.domain != LITRYN_FLOW_AUTHORED ||
            p->identity.occurrence >= v->occurrence_count ||
            !litryn_authored_handle_is_valid(p->owner) ||
            (!label && !p->marker_origin.length != p->record->transient) ||
            p->marker_origin.role != LITRYN_AUTHORED_ORIGIN_WHOLE || !origin(v, p->marker_origin))
        {
            return false;
        }
        litryn_text_cursor at = {0};
        const litryn_content_occurrence_node o =
            litryn_content_occurrence_node_at(v->records.chunks, &at, p->identity.occurrence);
        return litryn_authored_handle_equal(o.authored, p->owner) &&
               o.domain == LITRYN_FLOW_AUTHORED;
    }
    return p->record->kind == LITRYN_TEXT_PARAGRAPH_TEXT && p->logical_length;
}

static bool same_source(const litryn_text_itemization_view *text, const litryn_evaluated_request *r)
{
    return !text->has_source || (text->source.id.value == r->identity.source_id.value &&
                                 text->source.revision == r->identity.revision &&
                                 text->source.length == r->identity.source_length);
}

/* Export only sealed records. Neither the source descriptor, allocator nor
 * the typography result belongs to this snapshot. */
static void retain_records(litryn_evaluated_view *v, const litryn_text_itemization_view *text)
{
    v->records = (litryn_text_itemization_view){.utf8_length = text->utf8_length,
                                                .paragraph_count = text->paragraph_count,
                                                .item_count = text->item_count,
                                                .mapping_count = text->mapping_count,
                                                .chunks = text->chunks,
                                                .chunk_count = text->chunk_count};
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
    retain_records(v, &text);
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
    v->occurrence_count = litryn_content_realization_occurrence_count(r->realization);
    TRY(litryn_vector_reserve_exact(&v->placements, v->calls.length ? v->occurrence_count : 0));
    TRY(occurrences(v, r->realization, 0, v->occurrence_count, contexts));
    TRY(placements(v));
    TRY(records(v, &text, contexts));
    TRY(charge(&v->work.records, v->limits.records, text.paragraph_count));
    size_t end = 0;
    for (size_t i = 0; i < text.paragraph_count; ++i)
    {
        TRY(visit(v, 1));
        const litryn_text_paragraph p_at = litryn_text_paragraph_get(&text, i);
        const litryn_text_paragraph *p = &p_at;
        if (p->logical_start != end || !paragraph(v, &text, p, contexts))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        end = p->logical_start + p->logical_length;
    }
    if (end != text.utf8_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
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

/* What a context's text values were charged (build). */
static size_t context_bytes(const litryn_typography_context *c)
{
    return c->values->font_family.length + c->values->language.length + c->values->math_font.length;
}

/* Whether space `s`'s runs fit `was` last numbers and make `count` of them now. */
static bool runs_fit(const litryn_edit_map *map, litryn_edit_space s, size_t was, size_t count)
{
    size_t runs = 0;
    const litryn_edit_range *run = litryn_edit_map_runs(map, s, &runs);
    return (!runs || run[runs - 1].end <= was) &&
           count == was + litryn_edit_map_growth(map, s); /* Modular. */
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

/* A view taking the last one's records but for the chunks its realization made again
 * (litryn_content_realization_driven): the realization's chunks [first, first + count) in place of
 * the last view's [first, first + was) (none with as many chunks, occurrences and the same store),
 * and any other made one in place of the one at its index. Each made chunk, its paragraph's record
 * and bytes are checked as build checks them, and the contexts the realization made. Every other
 * chunk is the last view's, by reference where the realization moved it, which it states it made
 * from that view's, and so are the occurrences but those of the runs, checked as build checks
 * them. Charged as build charges. *taken false, the view unchanged, when the realization
 * or the last view is not one it takes, and build decides. */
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
        !litryn_content_realization_driven(r->realization, l->records.chunks, &made, &m, &map) ||
        r->call_count || l->calls.length || l->components.length || l->forwards.length ||
        l->bytes.length || l->depth > v->limits.depth)
    {
        return LITRYN_OK;
    }
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(litryn_content_realization_items(r->realization), &text));
    const litryn_typography_store *store = litryn_typography_store_of(text.typography);
    const size_t n = text.chunk_count;
    const size_t ln = l->records.chunk_count;
    const size_t occurrence_count = litryn_content_realization_occurrence_count(r->realization);
    /* The range of chunks made in place of others, and how the occurrences and contexts past it
     * moved: none where the store and every count are the last ones'. */
    const bool same = store == l->store && n == ln && occurrence_count == l->occurrence_count;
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
    if (!same_source(&text, r) || l->records.paragraph_count + 1 != ln ||
        text.paragraph_count + 1 != n || chunk_runs != occurrence_runs ||
        !runs_fit(runs, LITRYN_EDIT_CHUNKS, ln, n) ||
        !runs_fit(runs, LITRYN_EDIT_OCCURRENCES, l->occurrence_count, occurrence_count) ||
        !runs_fit(runs, LITRYN_EDIT_CONTEXTS, last_contexts, contexts) || m > text.paragraph_count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve_exact(&v->made, m));
    TRY(litryn_vector_append(&v->made, made, m));
    litryn_text_cursor cursor = {0};
    size_t made_mappings = 0;
    size_t made_items = 0;
    const size_t *again = v->made.data;
    for (size_t k = 0; k < v->made.length; ++k)
    {
        const litryn_text_chunk *block =
            litryn_text_place_at(&cursor, text.chunks, again[k])->chunk;
        made_mappings += block->mapping_count;
        made_items += block->item_count;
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
    retain_records(v, &text);
    v->occurrence_count = occurrence_count;
    v->depth = l->depth;
    /* The occurrences made, which their check charges. */
    size_t kept_occurrences = occurrence_count;
    const litryn_edit_range *met =
        litryn_edit_map_runs(runs, LITRYN_EDIT_OCCURRENCES, &occurrence_runs);
    for (size_t k = 0; k < occurrence_runs; ++k)
    {
        const size_t first = met[k].start + litryn_edit_map_moved(runs, LITRYN_EDIT_OCCURRENCES, k);
        TRY(occurrences(v, r->realization, first, first + met[k].length, contexts));
        kept_occurrences -= met[k].length;
    }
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
        const litryn_text_paragraph p_at = litryn_text_paragraph_get(&text, i);
        const litryn_text_paragraph *p = &p_at;
        /* An empty paragraph has no bytes. Its proof is the same occurrence,
         * owner and origin check that build makes in paragraph(). */
        if (!paragraph(v, &text, p, contexts))
        {
            /* Build decides, from nothing. */
            litryn_typography_store_drop(v->store);
            v->store = NULL;
            v->occurrence_count = v->depth = 0;
            v->made.length = 0;
            v->work = work;
            return LITRYN_OK;
        }
    }
    /* Charged as build charges: the text and contexts' bytes; contexts, occurrences, items,
     * mappings and paragraphs as records; each as a visit, the made chunks' records by
     * their checks. */
    const size_t bytes_charged[] = {text.utf8_length, context_charge};
    const size_t records_charged[] = {contexts, kept_occurrences, text.mapping_count,
                                      text.item_count, text.paragraph_count};
    const size_t visits_charged[] = {contexts, kept_occurrences, text.mapping_count - made_mappings,
                                     text.item_count - made_items, text.paragraph_count};
    TRY(charge_all(&v->work.bytes, v->limits.bytes, bytes_charged, 2));
    TRY(charge_all(&v->work.records, v->limits.records, records_charged, 5));
    TRY(charge_all(&v->work.visits, v->limits.visits, visits_charged, 5));
    for (size_t k = 0; k < v->made.length; ++k)
    {
        TRY(chunk(v, &text, litryn_text_place_at(&cursor, text.chunks, again[k]), contexts));
    }
    v->context_bytes = context_charge;
    litryn_driver_sequence_hold(sequence);
    v->chunks = sequence;
    v->collected = litryn_content_realization_collected(r->realization);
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
    X(placements, litryn_evaluated_placement) \
    X(forwards, litryn_evaluated_forward) \
    X(components, litryn_evaluated_component) \
    X(calls, litryn_evaluated_call) \
    X(fields, litryn_evaluated_field) \
    X(definitions, litryn_evaluated_definition) \
    X(made, size_t) \
    X(taken_runs, litryn_evaluated_run)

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
    size_t held = 0;
    v->held = litryn_content_realization_hold_text(r->realization, &held);
    if (!v->held)
    {
        litryn_deallocate(allocator, v, sizeof(*v), _Alignof(litryn_evaluated_view));
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Charge retained storage once as well as the logical records and visits. */
    if (charge(&v->work.live_bytes, v->limits.storage_bytes, held) != LITRYN_OK)
    {
        litryn_evaluated_destroy(v);
        *out = (litryn_evaluated_report){.outcome = LITRYN_EVALUATED_LIMIT};
        return LITRYN_OK;
    }
    v->work.peak_bytes = v->work.live_bytes;
    const litryn_allocator bounded = {.user = v, .allocate = allocate, .deallocate = release};
    litryn_result status = LITRYN_OK;
#define INIT(name, type) \
    if (status == LITRYN_OK) \
        status = litryn_vector_init(&v->name, bounded, sizeof(type), _Alignof(type));
    ARRAYS(INIT)
#undef INIT
    bool taken = false;
    if (status == LITRYN_OK && r->last)
    {
        status = driven(v, r, &taken);
        if (!taken)
        {
            litryn_vector_clear(&v->made);
        }
    }
    if (status == LITRYN_OK && !taken)
    {
        status = build(v, r);
    }
    litryn_evaluated_report report = {
        .outcome = LITRYN_EVALUATED_PROJECTED,
        .view = v,
        .work = v->work,
        .taken = taken,
        .stage = {.made = taken ? v->made.length : v->records.chunk_count}};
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
    litryn_sealed_text_drop(v->held);
    litryn_typography_store_drop(v->store);
    litryn_driver_sequence_drop(v->chunks);
#define DESTROY(name, type) litryn_vector_destroy(&v->name);
    ARRAYS(DESTROY)
#undef DESTROY
    litryn_deallocate(v->allocator, v, sizeof(*v), _Alignof(litryn_evaluated_view));
}

size_t litryn_evaluated_next_marker(const litryn_evaluated_view *v, size_t first, size_t end)
{
    if (!v || !v->chunks || first > end || end > v->records.paragraph_count ||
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
    *out = (litryn_evaluated_snapshot){.identity = v->identity,
                                       .story_source = v->story_source,
                                       .story_authored = v->story_authored,
                                       .story_content = v->story_content,
                                       .work = v->work,
                                       .bytes = v->bytes.data,
                                       .byte_count = v->bytes.length,
                                       .text_length = v->records.utf8_length,
#define VIEW(name, singular) .name = v->name.data, .singular##_count = v->name.length
                                       .paragraph_count = v->records.paragraph_count,
                                       .records = v->records,
                                       .item_count = v->records.item_count,
                                       .mapping_count = v->records.mapping_count,
                                       .contexts = contexts,
                                       .context_count = context_count,
                                       .context_text = context_text,
                                       .context_text_length = context_text_length,
                                       .placements = v->placements.data,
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
        .records = v->records, .store = v->store, .chunks = v->chunks, .collected = v->collected};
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

bool litryn_evaluated_equal(const litryn_evaluated_view *a, const litryn_evaluated_view *b)
{
    if (!a || !b || a->store != b->store || !litryn_driver_sequence_equal(a->chunks, b->chunks) ||
        a->occurrence_count != b->occurrence_count ||
        a->records.item_count != b->records.item_count ||
        a->records.mapping_count != b->records.mapping_count || a->work.bytes != b->work.bytes ||
        a->work.records != b->work.records || a->work.visits != b->work.visits ||
        a->records.utf8_length != b->records.utf8_length ||
        !litryn_text_sequence_equal(a->records.chunks, b->records.chunks) ||
        !same_bytes(&a->bytes, &b->bytes) || !same_bytes(&a->placements, &b->placements) ||
        a->calls.length != b->calls.length || a->components.length != b->components.length ||
        a->forwards.length != b->forwards.length)
    {
        return false;
    }
    const litryn_text_itemization_view ra = a->records;
    const litryn_text_itemization_view rb = b->records;
    if (!litryn_text_objects_equal(&ra, &rb))
    {
        return false;
    }
    litryn_text_cursor at = {0};
    litryn_text_cursor bt = {0};
    for (size_t i = 0; i < a->occurrence_count; ++i)
    {
        const litryn_content_occurrence x = litryn_content_occurrence_at(a->records.chunks, &at, i);
        const litryn_content_occurrence y = litryn_content_occurrence_at(b->records.chunks, &bt, i);
        if (!litryn_content_occurrence_same(&x, &y))
        {
            return false;
        }
    }
    return true;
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
