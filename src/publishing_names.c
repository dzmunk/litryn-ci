/* Named values and resources: written values and records, names arguments, located files, image,
 * PDF, SVG and font resources, figure pictures, the root's configuration, semantics, spreads and
 * CMYK profile. */
#include "authored_value.h"
#include "color_value.h"
#include "command_value.h"
#include "date_names.h"
#include "jpeg.h"
#include "library.h"
#include "litryn/vector.h"
#include "pdf.h"
#include "png_header.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include "svg.h"
#include "value_matrix.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static litryn_result resolve_located(collector *c, const char *path, bool pinned,
                                     const unsigned char pin[32], unsigned char digest[32],
                                     litryn_authored_origin origin);

/* The option a word of which the value `at`, resolved, is named like, where it reads a value of its
 * kind (LANGUAGE §12 "Names"): read there, the name would be the word. NULL for none. A library's
 * values and records' fields are named where they are declared. */
const litryn_value_row *litryn_publish_value_word(const collector *c, size_t at)
{
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (at >= c->model->values.length - c->model->field_count || v->id[0] == '#' ||
        strchr(v->id, '.'))
    {
        return NULL;
    }
    litryn_value_kind kinds[2] = {LITRYN_VALUE_RECORD, LITRYN_VALUE_RECORD};
    switch (v->kind)
    {
        case LITRYN_PUBLISHING_VALUE_QUANTITY:
            kinds[0] = kinds[1] = v->value.kind == LITRYN_QUANTITY_ANGLE   ? LITRYN_VALUE_ANGLE
                                  : v->value.kind == LITRYN_QUANTITY_RATIO ? LITRYN_VALUE_RATIO
                                                                           : LITRYN_VALUE_INTEGER;
            if (v->value.kind == LITRYN_QUANTITY_LENGTH)
            {
                kinds[0] = LITRYN_VALUE_LENGTH;
                kinds[1] = LITRYN_VALUE_EM;
            }
            else if (v->value.kind == LITRYN_QUANTITY_SCALAR)
            {
                kinds[1] = LITRYN_VALUE_FRACTION;
            }
            break;
        case LITRYN_PUBLISHING_VALUE_OUTLINE:
            kinds[0] = kinds[1] = LITRYN_VALUE_GEOMETRY;
            break;
        case LITRYN_PUBLISHING_VALUE_STRING:
            kinds[0] = kinds[1] = LITRYN_VALUE_STRING;
            break;
        case LITRYN_PUBLISHING_VALUE_LIST:
            return NULL;
        default: /* A colour, a gradient, a line or a record. */
            break;
    }
    const litryn_value_row *option = litryn_value_word_of_kind(kinds[0], v->id);
    return option ? option : litryn_value_word_of_kind(kinds[1], v->id);
}

/* A command's `\\choice` lists words, or names its document declares, not both (LANGUAGE §12
 * "Names"): a mix is refused at the `\\choice` (3365). */
litryn_result litryn_publish_command_choices(collector *c)
{
    const litryn_command_manifest *manifest = c->model->commands;
    const size_t count = manifest ? litryn_command_manifest_count(manifest) : 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_command_manifest_entry entry;
        TRY(litryn_command_manifest_entry_at(manifest, i, &entry));
        for (size_t k = 0; k < litryn_command_signature_count(entry.signature); ++k)
        {
            litryn_command_field f;
            TRY(litryn_command_signature_field(entry.signature, k, &f));
            size_t named = 0;
            for (size_t e = 0; e < f.choice_count; ++e)
            {
                const char *spelled;
                size_t at;
                TRY(held_name(c->model, f.choices[e].data, f.choices[e].length, &spelled));
                TRY(litryn_publish_value_named(c, spelled, &at));
                named += at != SIZE_MAX;
            }
            if (named && named < f.choice_count)
            {
                return hinted(c, f.written, LITRYN_PUBLISHING_HINT_CHOICE_MIX);
            }
        }
    }
    return LITRYN_OK;
}

/* `\let(ink: (c: 0%, ...), gutter: 4.5mm)`: each binding names one value. A value is located
 * at its own binding; `whole` stays the argument list that field planners edit. */
litryn_result litryn_publish_value_declaration(collector *c, litryn_authored_handle h)
{
    litryn_authored_origin located;
    TRY(litryn_publish_whole(c, h, &located));
    c->report.origin = located;
    litryn_authored_node_info n;
    TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_CONSTRUCT_INVOCATION, &n));
    litryn_authored_origin list;
    litryn_authored_origin declaration;
    TRY(litryn_publish_declaration_origins(c, h, &list, &declaration));
    if (n.entry_count == 0)
    {
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
        }
        litryn_publishing_value value = {.id = "", .whole = list};
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &value.expression));
        TRY(litryn_publish_name(c, e.target, &value.id));
        TRY(litryn_publish_whole(c, e.target, &value.declaration));
        if (litryn_publish_value_called(c, value.id, strlen(value.id)) != SIZE_MAX)
        {
            c->report.origin = value.declaration;
            return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_DECLARATION_NAME);
        }
        TRY(litryn_publish_whole(c, value.expression, &value.spelled));
        if (value.spelled.length < sizeof(value.text))
        {
            TRY(litryn_authored_result_copy_origin(c->authored, &value.spelled, c->model->id,
                                                   c->model->source, value.text));
        }
        TRY(litryn_vector_append(&c->model->values, &value, 1));
    }
    return LITRYN_OK;
}

/* Whether `h` is a record with a part no line has: a record value, never a line's. */
static litryn_result other_record(collector *c, litryn_authored_handle h, bool *other)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    *other = false;
    for (size_t i = 0; n.kind == LITRYN_AUTHORED_RECORD && i < n.entry_count && !*other; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        litryn_authored_node_info b;
        TRY(node(c, e.target, &b));
        if (e.kind != LITRYN_AUTHORED_ENTRY_FIELD || b.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        const char *key = "";
        TRY(litryn_publish_name(c, e.target, &key));
        size_t part = 0;
        while (part < LITRYN_LINE_PARTS && strcmp(key, litryn_line_part_name(part)))
        {
            ++part;
        }
        *other = part == LITRYN_LINE_PARTS;
    }
    return LITRYN_OK;
}

/* Once each, in source order or from a use: a value recurses only through unvisited values, so
 * the count of values bounds the depth, and meeting a visiting value is a cycle. */
static litryn_result value_resolve_once(collector *c, size_t at);
static litryn_result value_written(collector *c, size_t at, litryn_authored_handle expression,
                                   size_t names_read, size_t first_name,
                                   litryn_authored_origin used_at);

/* A value written as a call whose Lua returns a value of another kind than a number's (LANGUAGE §9
 * "Results"), `\\let(tone: \\shade(2))`: what its answer spells, read as source where the call
 * stands, as the value written there would be. A list or a record written out is refused at the
 * call, since what is written in a spelling is read nowhere else: Lua gives one by name, to an
 * artwork's input. */
static litryn_result value_answered(collector *c, size_t at, size_t fragment,
                                    litryn_authored_handle answer, size_t names_read,
                                    size_t first_name, litryn_authored_origin used_at)
{
    const litryn_authored_origin call =
        ((const litryn_publishing_value *)c->model->values.data)[at].spelled;
    spelled_frame held;
    litryn_publish_spelled_enter(c, fragment, &held);
    const litryn_result read = value_written(c, at, answer, names_read, first_name, used_at);
    TRY(litryn_publish_spelled_leave(c, &held, read, call));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind == LITRYN_PUBLISHING_VALUE_LIST || v->kind == LITRYN_PUBLISHING_VALUE_RECORD)
    {
        return hinted(c, call, LITRYN_PUBLISHING_HINT_LUA_WRITTEN);
    }
    return LITRYN_OK;
}

/* A value that read a Lua-valued call, directly or through another, is one again wherever it is
 * read, so a call's argument naming it is refused (LANGUAGE §9). */
litryn_result litryn_publish_value_resolve(collector *c, size_t at)
{
    const size_t before = c->lua_reads;
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->state == VALUE_RESOLVED)
    {
        c->lua_reads += v->lua;
        return LITRYN_OK;
    }
    TRY(value_resolve_once(c, at));
    ((litryn_publishing_value *)c->model->values.data + at)->lua |= c->lua_reads != before;
    return LITRYN_OK;
}

static litryn_result value_resolve_once(collector *c, size_t at)
{
    litryn_publishing_value *v = (litryn_publishing_value *)c->model->values.data + at;
    /* Reading a record's field may grow the values (litryn_publish_record_fields): `v` is fetched
     * again after each call that reads names, and its expression is held here. */
    const litryn_authored_handle expression = v->expression;
    if (v->state == VALUE_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (v->state == VALUE_VISITING)
    {
        c->report.origin = v->declaration;
        return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_VALUE_CYCLE);
    }
    if (c->spelling)
    {
        spelled_frame inner;
        litryn_publish_spelled_home(c, &inner);
        const litryn_result read = value_resolve_once(c, at);
        litryn_publish_spelled_inner(c, &inner);
        return read;
    }
    const value_read begun = {.at = at};
    TRY(litryn_vector_append(&c->value_reads, &begun, 1));
    v->state = VALUE_VISITING;
    const size_t names_read = c->names_read;
    const size_t first_name = c->first_name;
    const litryn_authored_origin used_at = c->report.origin;
    size_t fragment;
    litryn_authored_handle answer;
    bool stand_in;
    TRY(litryn_publish_lua_spelled(c, expression, &fragment, &answer, &stand_in));
    if (litryn_authored_handle_is_valid(answer))
    {
        return value_answered(c, at, fragment, answer, names_read, first_name, used_at);
    }
    return value_written(c, at, expression, names_read, first_name, used_at);
}

/* Value `at` from what `expression` writes, in the authored result being read. */
static litryn_result value_written(collector *c, size_t at, litryn_authored_handle expression,
                                   size_t names_read, size_t first_name,
                                   litryn_authored_origin used_at)
{
    litryn_publishing_value *v = (litryn_publishing_value *)c->model->values.data + at;
    /* An outline: a geometry call (LANGUAGE §5), drawn by writing its name as a command. */
    litryn_authored_node_info called;
    TRY(node(c, expression, &called));
    const char *command = "";
    bool simple = false;
    if (called.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, expression, &command, &simple));
    }
    if (simple && litryn_publish_geometry_name(command))
    {
        const char *id = v->id; /* Held: it stays while the values grow. */
        const litryn_authored_origin declared = v->declaration;
        if (built_in_command(id))
        {
            return hinted(c, declared, LITRYN_PUBLISHING_HINT_ARTWORK_NAME);
        }
        size_t row;
        TRY(litryn_publish_outline_row(c, expression, SIZE_MAX, id, &row));
        /* Its name's bytes: the binding starts with its one-segment name, spelled as `id`. */
        ((litryn_publishing_shape *)c->model->shapes.data)[row].id_origin =
            (litryn_authored_origin){.source_entry = declared.source_entry,
                                     .start = declared.start,
                                     .length = strlen(id),
                                     .role = declared.role};
        v = (litryn_publishing_value *)c->model->values.data + at;
        v->kind = LITRYN_PUBLISHING_VALUE_OUTLINE;
        v->shape = row;
        v->state = VALUE_RESOLVED;
        c->names_read = names_read;
        c->first_name = first_name;
        c->report.origin = used_at;
        return LITRYN_OK;
    }
    /* A line (LANGUAGE §5): a record whose first part is a line's, or another line's name,
     * its paint read here; every part is taken, and where it is used decides which may be. */
    litryn_line_value line;
    litryn_line_evaluation drawn = {.outcome = LITRYN_LINE_NOT_LINE};
    bool other_parts = false;
    TRY(other_record(c, expression, &other_parts));
    if (!other_parts)
    {
        TRY(litryn_publish_line_field(c, expression, (1u << LITRYN_LINE_PARTS) - 1u, &line,
                                      &drawn));
    }
    if (drawn.outcome == LITRYN_LINE_EVALUATED)
    {
        if (litryn_authored_handle_is_valid(drawn.values[0]))
        {
            /* Any paint, a gradient among them (LANGUAGE §5): where it is used decides. */
            unsigned rgb[3] = {0};
            TRY(litryn_publish_paint_value(c, drawn.values[0], &line.painted, rgb, &line.ink,
                                           &line.gradient, NULL));
            line.rgb = (litryn_u32)(rgb[0] << 16 | rgb[1] << 8 | rgb[2]);
        }
        v = (litryn_publishing_value *)c->model->values.data + at;
        v->kind = LITRYN_PUBLISHING_VALUE_LINE;
        v->line = line;
        v->state = VALUE_RESOLVED;
        c->names_read = names_read;
        c->first_name = first_name;
        c->report.origin = used_at;
        return LITRYN_OK;
    }
    /* A gradient, a colour, else a quantity (LANGUAGE §7: \\let names them alike). */
    litryn_gradient gradient;
    litryn_color_evaluation shade;
    TRY(litryn_publish_gradient_field(c, expression, &gradient, &shade));
    v = (litryn_publishing_value *)c->model->values.data + at;
    if (shade.outcome != LITRYN_COLOR_NOT_COLOR)
    {
        if (shade.outcome == LITRYN_COLOR_INVALID)
        {
            TRY(litryn_publish_whole(c, shade.at, &c->report.origin));
            return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_GRADIENT);
        }
        v->kind = LITRYN_PUBLISHING_VALUE_GRADIENT;
        v->gradient = gradient;
        v->state = VALUE_RESOLVED;
        c->names_read = names_read;
        c->first_name = first_name;
        c->report.origin = used_at;
        return LITRYN_OK;
    }
    litryn_color_evaluation col;
    TRY(litryn_publish_color_field(c, expression, &col));
    v = (litryn_publishing_value *)c->model->values.data + at;
    if (col.outcome == LITRYN_COLOR_INVALID)
    {
        TRY(litryn_publish_whole(c, col.at, &c->report.origin));
        return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR);
    }
    if (col.outcome == LITRYN_COLOR_EVALUATED)
    {
        v->kind = LITRYN_PUBLISHING_VALUE_COLOR;
        v->rgb = col.rgb;
        v->ink = col.ink;
        const litryn_spot_ink *spot = litryn_publish_spot_of(c->model, col.ink.spot);
        if (spot)
        {
            memcpy(v->spot_name, spot->name, LITRYN_INK_NAME_BYTES);
        }
        v->state = VALUE_RESOLVED;
        c->names_read = names_read;
        c->first_name = first_name;
        c->report.origin = used_at;
        return LITRYN_OK;
    }
    /* A string, any other record or a list (LANGUAGE §3 `\\let`): kept as written; a string
     * is shown as text where its name is written as a command, a record's fields are read as
     * `name.field`. */
    litryn_authored_node_info held;
    TRY(node(c, expression, &held));
    if (held.kind == LITRYN_AUTHORED_STRING_LITERAL || held.kind == LITRYN_AUTHORED_RECORD ||
        held.kind == LITRYN_AUTHORED_SEQUENCE)
    {
        size_t held_string = 0;
        if (held.kind == LITRYN_AUTHORED_STRING_LITERAL)
        {
            litryn_vector bytes;
            TRY(litryn_vector_init(&bytes, c->model->allocator, 1, 1));
            size_t read = 0;
            bool valid = false;
            litryn_result s =
                litryn_authored_decode_string(c->model->source, c->model->id, c->authored,
                                              expression, &c->budget, &bytes, &read, &valid);
            /* A string is text: a NUL in it is no character it shows. An empty string decodes to
             * no storage, which memchr may not be given. */
            const bool text = valid && (!bytes.length || !memchr(bytes.data, 0, bytes.length));
            if (s == LITRYN_OK && text)
            {
                s = litryn_publish_string_hold(c->model, bytes.data, bytes.length, &held_string);
            }
            litryn_vector_destroy(&bytes);
            TRY(s);
            if (!valid)
            {
                TRY(malformed_value(c, expression));
            }
            if (!text)
            {
                return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_FORM);
            }
        }
        v = (litryn_publishing_value *)c->model->values.data + at;
        v->kind = held.kind == LITRYN_AUTHORED_STRING_LITERAL ? LITRYN_PUBLISHING_VALUE_STRING
                  : held.kind == LITRYN_AUTHORED_RECORD       ? LITRYN_PUBLISHING_VALUE_RECORD
                                                              : LITRYN_PUBLISHING_VALUE_LIST;
        v->string = held_string;
        v->state = VALUE_RESOLVED;
        c->names_read = names_read;
        c->first_name = first_name;
        c->report.origin = used_at;
        return LITRYN_OK;
    }
    litryn_quantity_evaluation q;
    TRY(litryn_publish_evaluate_field(c, expression, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        c->report.hint =
            q.outcome == LITRYN_QUANTITY_OVERFLOW        ? LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW
            : q.outcome == LITRYN_QUANTITY_INVALID_VALUE ? LITRYN_PUBLISHING_HINT_VALUE_FORM
                                                         : LITRYN_PUBLISHING_HINT_VALUE_TYPE;
        return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, c->report.hint);
    }
    v = (litryn_publishing_value *)c->model->values.data + at;
    v->value = q.value;
    v->contextual = q.contextual_units;
    v->state = VALUE_RESOLVED;
    c->names_read = names_read;
    c->first_name = first_name;
    c->report.origin = used_at;
    return LITRYN_OK;
}

/* A record's fields (LANGUAGE §12 "Names"), each resolved as a value of its own, `card.width`,
 * appended to the values as one of the view's fields, so every reader finds it by its name; in a
 * library, in the library's own names, so a document using it reads `house.card.width` with no
 * handle into the library's bytes (merge_library). A field holding a record is resolved so in
 * turn, as the loop reaching the appended value does. A field no value reads as (a symbol of an
 * option, say) is not appended, and a reader of it reads it where it is written. */
litryn_result litryn_publish_record_fields(collector *c, size_t at)
{
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind != LITRYN_PUBLISHING_VALUE_RECORD ||
        !litryn_authored_handle_is_valid(v->expression))
    {
        return LITRYN_OK;
    }
    if (v->fielded)
    {
        return LITRYN_OK;
    }
    const value_read fields = {.at = at, .fields = true};
    TRY(litryn_vector_append(&c->value_reads, &fields, 1));
    ((litryn_publishing_value *)c->model->values.data)[at].fielded = true;
    const size_t owner = litryn_publish_value_read(c, at);
    const litryn_authored_handle record = v->expression;
    litryn_authored_node_info n;
    TRY(node(c, record, &n));
    /* A read that needs a record's fields resolves them now (litryn_publish_value_named): what it
     * has read so far stays its own. */
    const size_t names_read = c->names_read;
    const size_t first_name = c->first_name;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, record, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_handle part;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &part));
        const char *key = "";
        TRY(litryn_publish_name(c, e.target, &key));
        v = (const litryn_publishing_value *)c->model->values.data + at;
        litryn_publishing_value field = {.id = "",
                                         .expression = part,
                                         .record = owner,
                                         .whole = v->whole,
                                         .declaration = v->declaration,
                                         .state = VALUE_UNVISITED};
        const char *parts[] = {v->id, ".", key};
        TRY(litryn_publish_held_join(c->model, parts, 3, &field.id));
        litryn_authored_node_info written;
        TRY(node(c, part, &written));
        const char *command = "";
        bool simple = false;
        if (written.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_publish_simple_name(c, part, &command, &simple));
        }
        if (simple && litryn_publish_geometry_name(command))
        {
            continue; /* An outline is drawn by a value's name, never a field's. */
        }
        TRY(litryn_vector_append(&c->model->values, &field, 1));
        ++c->model->field_count;
        const litryn_publishing_report held = c->report;
        c->names_read = 0;
        const size_t appended = c->model->values.length - 1;
        const litryn_result resolved = litryn_publish_value_resolve(c, appended);
        if (resolved == LITRYN_ERROR_INVALID_ARGUMENT && c->report.outcome != held.outcome)
        {
            /* No value: it stays among the fields unnamed, so no reader finds it, and fields of
             * other records it reached stay as they resolved. */
            c->report = held;
            litryn_publishing_value *inert =
                (litryn_publishing_value *)c->model->values.data + appended;
            inert->id = "";
            inert->kind = LITRYN_PUBLISHING_VALUE_RECORD;
            inert->expression = litryn_authored_handle_null();
            inert->state = VALUE_RESOLVED;
            continue;
        }
        TRY(resolved);
    }
    c->names_read = names_read;
    c->first_name = first_name;
    return LITRYN_OK;
}

/* The value a name reads (LANGUAGE §12 "Names"): a `\\let`'s, or a record's field, `card.ink`,
 * its record's fields resolved now where a value read before them needs one. SIZE_MAX for none. */
litryn_result litryn_publish_value_named(collector *c, const char *spelled, size_t *out)
{
    if (c->spelling)
    {
        spelled_frame inner;
        litryn_publish_spelled_home(c, &inner);
        const litryn_result read = litryn_publish_value_named(c, spelled, out);
        litryn_publish_spelled_inner(c, &inner);
        return read;
    }
    *out = litryn_publish_value_called(c, spelled, strlen(spelled));
    const size_t base = *out == SIZE_MAX ? litryn_publish_record_prefix(c, spelled) : 0;
    if (!base)
    {
        return LITRYN_OK;
    }
    const size_t record = litryn_publish_value_called(c, spelled, base);
    if (record == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const size_t names_read = c->names_read;
    const size_t first_name = c->first_name;
    TRY(litryn_publish_value_resolve(c, record));
    c->names_read = names_read;
    c->first_name = first_name;
    TRY(litryn_publish_record_fields(c, record));
    *out = litryn_publish_value_called(c, spelled, strlen(spelled));
    return LITRYN_OK;
}

/* A spot record's ink (LANGUAGE §5): the first well-formed record of a name names the ink; a
 * record written wrongly, or giving it another fallback, refuses where it is read as a colour. */
static litryn_result collect_spot(collector *c, litryn_authored_handle h, size_t site)
{
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    litryn_spot_ink ink;
    litryn_color_evaluation e;
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    const litryn_quantity_names numbers = {c, litryn_publish_collector_name,
                                           litryn_publish_collector_call};
    const litryn_color_names colors = {c, litryn_publish_collector_color,
                                       litryn_publish_collector_spot};
    c->names_read = 0;
    TRY(litryn_spot_evaluate(c->model->allocator, c->model->source, c->model->id, c->authored, h,
                             &colors, &numbers, &c->budget, &ink, &e));
    if (e.outcome != LITRYN_COLOR_EVALUATED)
    {
        return LITRYN_OK;
    }
    bool disputed = false;
    TRY(litryn_publish_spot_add(c->model, &ink, &disputed));
    c->model->spots_disputed = c->model->spots_disputed || disputed;
    ((spot_site *)c->spot_sites.data)[site].ink = disputed ? 0 : ink.digest;
    return LITRYN_OK;
}

static int spot_site_order(const void *a, const void *b)
{
    const spot_site *x = a;
    const spot_site *y = b;
    if (x->root != y->root)
    {
        return x->root < y->root ? -1 : 1;
    }
    if (x->entry != y->entry)
    {
        return x->entry < y->entry ? -1 : 1;
    }
    return (x->start > y->start) - (x->start < y->start);
}

/* The sites in the order the document is read, whatever numbers their nodes have, so its first
 * record of a name, its list of inks and what refuses are the same opened or edited: by their place
 * in its file, and in a book, whose files have their own bytes, by the root's child they stand in,
 * which are in that order (litryn_authored_lower_composed). */
static litryn_result sort_spots(collector *c)
{
    spot_site *sites = c->spot_sites.data;
    const size_t count = c->spot_sites.length;
    if (count < 2)
    {
        return LITRYN_OK;
    }
    qsort(sites, count, sizeof(*sites), spot_site_order);
    if (sites[0].entry == sites[count - 1].entry)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle content;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_root_content(c->authored, &content));
    TRY(node(c, content, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        TRY(litryn_authored_result_child(c->authored, content, i, &child));
        TRY(litryn_publish_whole(c, child, &whole));
        size_t at = 0;
        for (size_t high = count; at < high;)
        {
            const size_t middle = at + (high - at) / 2;
            if (sites[middle].entry < whole.source_entry ||
                (sites[middle].entry == whole.source_entry && sites[middle].start < whole.start))
            {
                at = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        for (; at < count && sites[at].entry == whole.source_entry &&
               sites[at].start - whole.start < whole.length;
             ++at)
        {
            sites[at].root = i;
        }
    }
    qsort(sites, count, sizeof(*sites), spot_site_order);
    return LITRYN_OK;
}

/* The ink of `digest` added to `listed` from the graph's, once. */
static litryn_result list_spot(const collector *c, litryn_u64 digest, litryn_vector *listed)
{
    if (!digest || litryn_spot_find(listed->data, listed->length, digest) != SIZE_MAX)
    {
        return LITRYN_OK;
    }
    return litryn_vector_append(listed, litryn_publish_spot_of(c->model, digest), 1);
}

/* The graph's inks in the order the document reads them, a library's all at its \use, so that the
 * library's declarations written there in the document give the same list. Which record of a name
 * is its ink is decided before this: a library's, then the document's first (merge_library). */
static litryn_result list_spots(collector *c)
{
    const spot_site *sites = c->spot_sites.data;
    const litryn_publishing_use *uses = c->model->uses.data;
    litryn_vector listed;
    TRY(litryn_vector_init(&listed, c->model->allocator, sizeof(litryn_spot_ink),
                           _Alignof(litryn_spot_ink)));
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < c->spot_sites.length; ++i)
    {
        if (litryn_authored_handle_is_valid(sites[i].node))
        {
            status = list_spot(c, sites[i].ink, &listed);
            continue;
        }
        litryn_publishing_view library;
        status = litryn_publishing_get(litryn_library_module_view(uses[sites[i].use].module).graph,
                                       &library);
        for (size_t k = 0; status == LITRYN_OK && k < library.spot_count; ++k)
        {
            status = list_spot(c, library.spots[k].digest, &listed);
        }
    }
    if (status == LITRYN_OK)
    {
        const litryn_vector unordered = c->model->spots;
        c->model->spots = listed;
        listed = unordered;
    }
    litryn_vector_destroy(&listed);
    return status;
}

/* The graph build's one walk of every authored node, before any value resolves: the document's spot
 * inks, so every colour reader sees every ink; every figure's picture, located once the
 * declarations are read; and every name in the document that a value owns, wherever it is read (a
 * field here, a style or a story's Content evaluated later): the graph explanations and
 * invalidation read. */
litryn_result litryn_publish_figure_site(collector *c, litryn_authored_handle h);

/* Whether `key` among an element's own options is a paragraph property: a cell's `span` is the
 * columns it spans (LANGUAGE §8), never its paragraphs' `span`. */
static bool element_paragraph_key(litryn_authored_core_form core, const char *key)
{
    if (!strcmp(key, "indent-next"))
    {
        return litryn_publishing_indent_next_element(core);
    }
    if (core == LITRYN_AUTHORED_CORE_TABLE)
    {
        return !strcmp(key, "space-before") || !strcmp(key, "space-after") ||
               !strcmp(key, "keep-together");
    }
    return litryn_property_class_of((const unsigned char *)key, strlen(key)) ==
               LITRYN_PROPERTY_PARAGRAPH &&
           core != LITRYN_AUTHORED_CORE_FIGURE && core != LITRYN_AUTHORED_CORE_EQUATION &&
           core != LITRYN_AUTHORED_CORE_LISTING && core != LITRYN_AUTHORED_CORE_CONTENTS &&
           !(core == LITRYN_AUTHORED_CORE_CELL && !strcmp(key, "span"));
}

/* Which of the paragraph box's fill, stroke and corner `key` names (LITRYN_PUBLISHING_BOX_FILL to
 * _CORNER), on an element whose box is its paragraph's: a cell's paint is the cell's own. */
static size_t element_box_key(litryn_authored_core_form core, const char *key)
{
    if (core == LITRYN_AUTHORED_CORE_CELL ||
        litryn_property_class_of((const unsigned char *)key, strlen(key)) != LITRYN_PROPERTY_BOX)
    {
        return SIZE_MAX;
    }
    for (size_t k = LITRYN_PUBLISHING_BOX_FILL; k <= LITRYN_PUBLISHING_BOX_CORNER; ++k)
    {
        if (!strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
        {
            return k;
        }
    }
    return SIZE_MAX;
}

/* The text elements whose own options may hold paragraph properties (LANGUAGE §6 step 1), and
 * the blocks whose only one is `indent-next` (LANGUAGE §4), a table's its spaces and
 * `keep-together` too. */
static bool element_takes_paragraph(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_LIST ||
           core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_CAPTION ||
           core == LITRYN_AUTHORED_CORE_CELL || core == LITRYN_AUTHORED_CORE_BLOCK ||
           litryn_publishing_indent_next_element(core);
}

litryn_result litryn_publish_element_option(collector *c, litryn_authored_core_form core,
                                            litryn_authored_handle argument, bool *out)
{
    *out = false;
    if (!element_takes_paragraph(core))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(node(c, argument, &n));
    if (n.kind == LITRYN_AUTHORED_BINDING)
    {
        char key[LITRYN_PROPERTY_NAME_ROOM];
        TRY(litryn_publish_property_named(c, argument, key));
        *out = element_paragraph_key(core, key) || element_box_key(core, key) != SIZE_MAX;
    }
    return LITRYN_OK;
}

/* The elements with such an option of their own. */
static litryn_result element_site_collect(collector *c, litryn_authored_handle h)
{
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(c->authored, h, &construct));
    if (construct.core_form == LITRYN_AUTHORED_CORE_BREAK)
    {
        return litryn_vector_append(&c->element_sites, &h,
                                    1); /* Its side (litryn_publish_element_paragraphs). */
    }
    if (!element_takes_paragraph(construct.core_form))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info call;
    TRY(node(c, h, &call));
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        bool own = false;
        TRY(litryn_authored_result_entry(c->authored, h, i, &entry));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || omitted(c, entry.target))
        {
            continue; /* A body, or left out: as if not written. */
        }
        TRY(litryn_publish_element_option(c, construct.core_form, entry.target, &own));
        if (own)
        {
            return litryn_vector_append(&c->element_sites, &h, 1);
        }
    }
    return LITRYN_OK;
}

/* A `\\break(left)` or `\\break(right)` needs pages with sides, as a side `break-before` does
 * (LANGUAGE "\\break"); any other kind, or a malformed call, is typography's to read. */
static litryn_result break_side(collector *c, litryn_authored_handle h,
                                litryn_authored_node_info call)
{
    for (size_t i = 0; i < call.entry_count && !c->model->binding; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_entry value;
        litryn_authored_node_info target;
        litryn_authored_node_info kind;
        TRY(litryn_authored_result_entry(c->authored, h, i, &entry));
        if (omitted(c, entry.target) || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        TRY(node(c, entry.target, &target));
        if (target.entry_count != 1 || target.issue_count)
        {
            continue;
        }
        TRY(litryn_authored_result_entry(c->authored, entry.target, 0, &value));
        TRY(node(c, value.target, &kind));
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || kind.kind != LITRYN_AUTHORED_SYMBOL ||
            kind.flags || kind.issue_count)
        {
            continue;
        }
        const char *spelled = "";
        TRY(litryn_publish_name(c, value.target, &spelled));
        if (!strcmp(spelled, "left") || !strcmp(spelled, "right"))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, value.target, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_BREAK_SIDE);
        }
    }
    return LITRYN_OK;
}

/* A collected element's paragraph properties, read as a style's
 * (litryn_publish_paragraph_style), each value refused where it is written; a malformed binding is
 * left to typography, which locates it. */
static litryn_result element_paragraphs(collector *c, litryn_authored_handle h, size_t site)
{
    (void)site;
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    litryn_authored_node_info call;
    litryn_authored_construct_info construct;
    TRY(node(c, h, &call));
    TRY(litryn_authored_result_construct(c->authored, h, &construct));
    if (construct.core_form == LITRYN_AUTHORED_CORE_BREAK)
    {
        return break_side(c, h, call);
    }
    litryn_authored_handle paragraph[LITRYN_PUBLISHING_PARAGRAPH_FIELDS];
    for (size_t i = 0; i < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++i)
    {
        paragraph[i] = litryn_authored_handle_null();
    }
    litryn_publishing_style read = {.id = "",
                                    .base_id = "",
                                    .for_kind = "",
                                    .mark_style = "",
                                    .label_style = "",
                                    .base = SIZE_MAX};
    litryn_authored_handle box[3] = {litryn_authored_handle_null(), litryn_authored_handle_null(),
                                     litryn_authored_handle_null()};
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        TRY(litryn_authored_result_entry(c->authored, h, i, &entry));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || omitted(c, entry.target))
        {
            continue; /* A body, or left out: as if not written. */
        }
        TRY(node(c, entry.target, &target));
        if (target.kind != LITRYN_AUTHORED_BINDING || target.flags || target.issue_count ||
            target.entry_count != 1)
        {
            continue;
        }
        const char *key = "";
        TRY(litryn_publish_option_key(c, entry.target, &key));
        const size_t boxed = element_box_key(construct.core_form, key);
        if (!element_paragraph_key(construct.core_form, key) && boxed == SIZE_MAX)
        {
            continue;
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(c->authored, entry.target, 0, &value));
        if (value.kind != LITRYN_AUTHORED_ENTRY_VALUE)
        {
            continue;
        }
        if (boxed != SIZE_MAX)
        {
            /* A second is typography's to locate, as the style's own options are. */
            if (!litryn_authored_handle_is_valid(box[boxed]))
            {
                box[boxed] = value.target;
            }
            continue;
        }
        size_t field = 0;
        while (strcmp(style_paragraph_names[field], key))
        {
            ++field;
        }
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, entry.target, &spelled));
        if (litryn_authored_handle_is_valid(paragraph[field]))
        {
            c->report.origin = spelled;
            return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
        }
        paragraph[field] = value.target;
        TRY(litryn_publish_whole(c, value.target, &read.paragraph_values[field]));
        read.paragraph_bindings[field] = spelled;
    }
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    TRY(litryn_publish_paragraph_style(c, paragraph, &read));
    if (read.paragraph.break_before >= 4 && !c->model->binding)
    {
        return hinted(c, read.paragraph_values[LITRYN_PUBLISHING_BREAK_BEFORE],
                      LITRYN_PUBLISHING_HINT_SIDE_BREAK);
    }
    element_paragraph record = {.node = h, .paragraph = read.paragraph};
    /* Its box's paint as a style's is read (style_box), what the editor's box controls
     * rewrite on the paragraph. */
    TRY(litryn_publish_frame_paint(c, h, box, NULL, NULL, SIZE_MAX, SIZE_MAX, &record.paint_box,
                                   NULL));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&c->model->element_paragraphs, &record, 1);
}

litryn_result litryn_publish_element_paragraphs(collector *c)
{
    const litryn_authored_handle *sites = c->element_sites.data;
    for (size_t s = 0; s < c->element_sites.length; ++s)
    {
        TRY(litryn_publish_node_unit(c, element_paragraphs, sites[s], s));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_collect_names(collector *c)
{
    litryn_publishing *m = c->model;
    size_t walk = 0;
    TRY(litryn_publish_giving_nodes(c));
    for (litryn_authored_handle h; giving_nodes_next(c, &walk, &h);)
    {
        litryn_authored_node_info n;
        TRY(itself(c, h, &n));
        if (omitted(c, h))
        {
            continue; /* Left out: as if not written. */
        }
        if (n.kind == LITRYN_AUTHORED_RECORD)
        {
            bool spot = false;
            TRY(litryn_spot_written(m->source, m->id, c->authored, h, &spot));
            if (spot)
            {
                litryn_authored_origin at;
                TRY(litryn_publish_whole(c, h, &at));
                const spot_site site = {.start = at.start, .entry = at.source_entry, .node = h};
                TRY(litryn_vector_append(&c->spot_sites, &site, 1));
            }
            continue;
        }
        if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !c->module)
        {
            /* A library holds declarations only, and no picture or text. A picture is looked at
             * again without what its refusal left out: it adds nothing before. */
            for (size_t noted = SIZE_MAX; noted != c->builds->noted;)
            {
                noted = c->builds->noted;
                TRY(litryn_publish_past(c, litryn_publish_figure_site(c, h)));
            }
            TRY(element_site_collect(c, h));
            continue;
        }
        if (!m->values.length || n.kind != LITRYN_AUTHORED_SYMBOL || n.flags)
        {
            continue;
        }
        const char *spelled = "";
        const litryn_publishing_outcome before = c->report.outcome;
        const litryn_result read = litryn_publish_qualified_symbol(c, h, &spelled);
        if (read == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            c->report.outcome = before; /* Not a name a value could have. */
            continue;
        }
        TRY(read);
        size_t at = litryn_publish_value_called(c, spelled, strlen(spelled));
        const size_t base = at == SIZE_MAX ? litryn_publish_record_prefix(c, spelled) : 0;
        if (base)
        {
            /* `card.width` reads the value `card`, `house.card.width` `house.card` (LANGUAGE
             * §12, "Names"). */
            at = litryn_publish_value_called(c, spelled, base);
        }
        if (at == SIZE_MAX)
        {
            continue;
        }
        litryn_publishing_value_use use = {.value = at};
        TRY(litryn_publish_whole(c, h, &use.origin));
        /* A value's own `id:` declares it; it does not read it. */
        const litryn_publishing_value *own = (const litryn_publishing_value *)m->values.data + at;
        if (own->spelled.length && use.origin.source_entry == own->whole.source_entry &&
            use.origin.start >= own->whole.start && use.origin.start < own->spelled.start)
        {
            continue;
        }
        TRY(litryn_vector_append(&m->value_uses, &use, 1));
    }
    const litryn_publishing_use *uses = m->uses.data;
    for (size_t i = 0; i < m->uses.length; ++i)
    {
        const spot_site site = {.start = uses[i].whole.start,
                                .entry = uses[i].whole.source_entry,
                                .node = litryn_authored_handle_null(),
                                .use = i};
        TRY(litryn_vector_append(&c->spot_sites, &site, 1));
    }
    TRY(sort_spots(c));
    const spot_site *sites = c->spot_sites.data;
    for (size_t i = 0; i < c->spot_sites.length; ++i)
    {
        if (litryn_authored_handle_is_valid(sites[i].node))
        {
            TRY(litryn_publish_node_unit(c, collect_spot, sites[i].node, i));
        }
    }
    return list_spots(c);
}

/* Once values resolve: an outline's name, `clip: lens`, references it as a declared shape, which no
 * field reads, so it is no edge. */
void litryn_publish_drop_outline_uses(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_value_use *uses = m->value_uses.data;
    const litryn_publishing_value *values = m->values.data;
    size_t kept = 0;
    for (size_t i = 0; i < m->value_uses.length; ++i)
    {
        if (values[uses[i].value].kind != LITRYN_PUBLISHING_VALUE_OUTLINE)
        {
            uses[kept++] = uses[i];
        }
    }
    m->value_uses.length = kept;
}

static litryn_result post_call(void *user, litryn_authored_handle invocation,
                               litryn_quantity_outcome *outcome, litryn_quantity *value,
                               bool *contextual)
{
    litryn_publishing_names *scope = user;
    litryn_command_value_report report = {.outcome = LITRYN_COMMAND_VALUE_KIND};
    if (scope->depth >= LITRYN_PUBLISHING_EVALUATION_DEPTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++scope->depth;
    const litryn_result evaluated =
        litryn_publish_call_value(scope->graph, scope->source, scope->id, scope->authored,
                                  invocation, &scope->names, NULL, false, &report);
    --scope->depth;
    litryn_command_binding_destroy(report.bound);
    TRY(evaluated);
    if (report.outcome == LITRYN_COMMAND_VALUE_LUA)
    {
        /* A Lua-valued call's value is the one the graph ran it for
         * (litryn_publish_lua_text_calls). */
        litryn_authored_origin at;
        TRY(litryn_authored_result_whole(scope->authored, invocation, &at));
        const litryn_publishing_lua_reading *answers = scope->graph->lua_readings.data;
        for (size_t i = 0; at.length && i < scope->graph->lua_readings.length; ++i)
        {
            if (answers[i].call.source_entry == at.source_entry &&
                answers[i].call.start == at.start && answers[i].call.length == at.length)
            {
                *outcome = LITRYN_QUANTITY_EVALUATED;
                *value = answers[i].value;
                *contextual = answers[i].contextual;
                return LITRYN_OK;
            }
        }
    }
    *outcome = report.outcome == LITRYN_COMMAND_VALUE_EVALUATED  ? LITRYN_QUANTITY_EVALUATED
               : report.outcome == LITRYN_COMMAND_VALUE_QUANTITY ? report.quantity
                                                                 : LITRYN_QUANTITY_INVALID_VALUE;
    *value = report.value;
    *contextual = report.contextual;
    return LITRYN_OK;
}

/* The graph's value a name reads, by its (possibly qualified) spelling, or SIZE_MAX. */
/* A name's spelling, its segments joined by dots, whole, in `spelled` (empty); left empty when it
 * has none. */
static litryn_result post_spelling(const litryn_publishing_names *scope,
                                   litryn_authored_handle symbol_node, litryn_spelling *spelled)
{
    litryn_authored_name n;
    size_t segments;
    TRY(litryn_authored_result_name(scope->authored, symbol_node, &n));
    TRY(litryn_authored_result_name_segment_count(scope->authored, n, &segments));
    for (size_t i = 0; i < segments; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_name_segment(scope->authored, n, i, &o));
        if (!o.length)
        {
            litryn_spelling_cut(spelled, 0);
            return LITRYN_OK;
        }
        char *at = NULL;
        TRY(i ? litryn_spelling_add(spelled, ".") : LITRYN_OK);
        TRY(litryn_spelling_extend(spelled, o.length, &at));
        TRY(litryn_authored_result_copy_origin(scope->authored, &o, scope->id, scope->source, at));
    }
    /* In a library's artwork a declared name is the library's, `rust` there `house.rust`. */
    litryn_authored_origin first;
    bool declared = !litryn_value_word(spelled->bytes, spelled->length);
    if (segments == 1 && !declared)
    {
        TRY(litryn_authored_result_name_segment(scope->authored, n, 0, &first));
        TRY(litryn_publish_library_declares(scope->graph, first, spelled->bytes, &declared));
    }
    if (segments == 1 && declared)
    {
        TRY(litryn_authored_result_name_segment(scope->authored, n, 0, &first));
        TRY(litryn_publishing_library_name(scope->graph, first, spelled));
    }
    return LITRYN_OK;
}

static litryn_result post_value(const litryn_publishing_names *scope,
                                litryn_authored_handle symbol_node, size_t *out)
{
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, scope->graph->allocator);
    const litryn_result r = post_spelling(scope, symbol_node, &spelled);
    *out = r == LITRYN_OK && spelled.length ? find(&scope->graph->values, spelled.bytes) : SIZE_MAX;
    litryn_spelling_destroy(&spelled);
    return r;
}

static litryn_result post_name(void *user, litryn_authored_handle symbol_node,
                               litryn_quantity_outcome *outcome, litryn_quantity *value,
                               bool *contextual)
{
    const litryn_publishing_names *scope = user;
    size_t at;
    TRY(post_value(scope, symbol_node, &at));
    *outcome = LITRYN_QUANTITY_UNKNOWN_NAME;
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_value *v =
        (const litryn_publishing_value *)scope->graph->values.data + at;
    if (v->kind == LITRYN_PUBLISHING_VALUE_COLOR || v->kind == LITRYN_PUBLISHING_VALUE_OUTLINE ||
        v->kind == LITRYN_PUBLISHING_VALUE_LINE)
    {
        *outcome = LITRYN_QUANTITY_TYPE_ERROR; /* A colour, an outline or a line is no number. */
        return LITRYN_OK;
    }
    *value = v->value;
    *contextual = v->contextual;
    *outcome = LITRYN_QUANTITY_EVALUATED;
    return LITRYN_OK;
}

static litryn_result post_color(void *user, litryn_authored_handle symbol_node, litryn_u32 *rgb,
                                litryn_ink *ink, bool *found)
{
    const litryn_publishing_names *scope = user;
    size_t at;
    TRY(post_value(scope, symbol_node, &at));
    const litryn_publishing_value *v =
        at == SIZE_MAX ? NULL : (const litryn_publishing_value *)scope->graph->values.data + at;
    *found = v && v->kind == LITRYN_PUBLISHING_VALUE_COLOR;
    *rgb = *found ? v->rgb : 0;
    *ink = *found ? v->ink : (litryn_ink){0};
    if (!v)
    {
        litryn_authored_name n;
        size_t segments;
        litryn_authored_origin o;
        TRY(litryn_authored_result_name(scope->authored, symbol_node, &n));
        TRY(litryn_authored_result_name_segment_count(scope->authored, n, &segments));
        if (segments == 1)
        {
            TRY(litryn_authored_result_name_segment(scope->authored, n, 0, &o));
            char spelled[16] = {0};
            if (o.length < sizeof(spelled))
            {
                TRY(litryn_authored_result_copy_origin(scope->authored, &o, scope->id,
                                                       scope->source, spelled));
            }
            TRY(litryn_publish_paper_paint(scope->graph->paper_set, scope->graph->paper_rgb,
                                           spelled, rgb, ink, found));
            *found = *found || litryn_color_release(spelled, rgb, ink);
        }
    }
    return LITRYN_OK;
}

static const litryn_spot_ink *post_spot(void *user, litryn_u64 digest)
{
    const litryn_publishing_names *scope = user;
    return litryn_publish_spot_of(scope->graph, digest);
}

static litryn_result post_line(void *user, litryn_authored_handle symbol_node,
                               litryn_stop_table *stops, litryn_line_value *out, bool *found)
{
    const litryn_publishing_names *scope = user;
    size_t at;
    TRY(post_value(scope, symbol_node, &at));
    const litryn_publishing_value *v =
        at == SIZE_MAX ? NULL : (const litryn_publishing_value *)scope->graph->values.data + at;
    *found = v && v->kind == LITRYN_PUBLISHING_VALUE_LINE;
    if (*found)
    {
        *out = v->line;
        return litryn_publish_held_line(stops, &scope->graph->stop_lists, out);
    }
    return LITRYN_OK;
}

/* A `\\let` list a line's `dash` names after the graph, as collector_list finds one in it. */
static litryn_result post_list(void *user, litryn_authored_handle symbol_node,
                               litryn_authored_handle *out, bool *found)
{
    const litryn_publishing_names *scope = user;
    size_t at;
    TRY(post_value(scope, symbol_node, &at));
    const litryn_publishing_value *v =
        at == SIZE_MAX ? NULL : (const litryn_publishing_value *)scope->graph->values.data + at;
    *found = v && v->kind == LITRYN_PUBLISHING_VALUE_LIST &&
             litryn_authored_handle_is_valid(v->expression);
    if (*found)
    {
        *out = v->expression;
    }
    return LITRYN_OK;
}

static litryn_result post_gradient(void *user, litryn_authored_handle symbol_node,
                                   litryn_stop_table *stops, litryn_gradient *out, bool *found);

/* A library's list a line's `dash` names after the graph, as collector_library_dash reads it. */
static litryn_result post_library_dash(void *user, litryn_authored_handle symbol_node,
                                       litryn_stop_table *stops, litryn_line_value *line,
                                       bool *valid)
{
    const litryn_publishing_names *scope = user;
    *valid = false;
    size_t at;
    TRY(post_value(scope, symbol_node, &at));
    if (at == SIZE_MAX)
    {
        litryn_spelling spelled;
        litryn_spelling_init(&spelled, scope->graph->allocator);
        litryn_result r = post_spelling(scope, symbol_node, &spelled);
        size_t owner;
        r = r == LITRYN_OK && spelled.length
                ? litryn_publish_library_field_dash(scope->graph, spelled.bytes, NULL, stops, line,
                                                    valid, &owner)
                : r;
        litryn_spelling_destroy(&spelled);
        return r;
    }
    const litryn_publishing_value *v =
        (const litryn_publishing_value *)scope->graph->values.data + at;
    if (v->kind != LITRYN_PUBLISHING_VALUE_LIST || litryn_authored_handle_is_valid(v->expression))
    {
        return LITRYN_OK;
    }
    return litryn_publish_dash_of_library(scope->graph, v->id, NULL, NULL, stops, line, valid);
}

/* A library's list, `house.marks` or a field's `house.card.rules`: its expression in the library's
 * own graph, which `\\use` merged without one (LANGUAGE §12 "Names"). */
litryn_result litryn_publish_library_list(const litryn_publishing *graph, const char *id,
                                          litryn_publishing_argument *out)
{
    const char *dot = strchr(id, '.');
    const litryn_publishing_use *uses = graph->uses.data;
    for (size_t i = 0; dot && i < graph->uses.length; ++i)
    {
        if (strlen(uses[i].library) != (size_t)(dot - id) ||
            memcmp(uses[i].library, id, (size_t)(dot - id)))
        {
            continue;
        }
        const litryn_library_view library = litryn_library_module_view(uses[i].module);
        const size_t at = library.graph ? find(&library.graph->values, dot + 1) : SIZE_MAX;
        const litryn_publishing_value *v =
            at == SIZE_MAX ? NULL
                           : (const litryn_publishing_value *)library.graph->values.data + at;
        if (v && v->kind == LITRYN_PUBLISHING_VALUE_LIST &&
            litryn_authored_handle_is_valid(v->expression))
        {
            out->list = v->expression;
            out->list_graph = library.graph;
            out->list_source = library.source;
            out->list_id = library.source_id;
            out->list_authored = library.authored;
        }
    }
    return LITRYN_OK;
}

/* A one-segment name written in a library's source, spelled whole in `out` (empty); left empty
 * when it is none. */
static litryn_result library_name(const litryn_library_view *library, litryn_authored_handle h,
                                  litryn_spelling *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(library->authored, h, &info));
    if (info.kind != LITRYN_AUTHORED_SYMBOL && info.kind != LITRYN_AUTHORED_BINDING)
    {
        return LITRYN_OK;
    }
    litryn_authored_name n;
    size_t count;
    TRY(litryn_authored_result_name(library->authored, h, &n));
    TRY(litryn_authored_result_name_segment_count(library->authored, n, &count));
    litryn_authored_origin o = {0};
    if (count == 1)
    {
        TRY(litryn_authored_result_name_segment(library->authored, n, 0, &o));
    }
    if (count != 1 || !o.length)
    {
        return LITRYN_OK;
    }
    char *at = NULL;
    TRY(litryn_spelling_extend(out, o.length, &at));
    return litryn_authored_result_copy_origin(library->authored, &o, library->source_id,
                                              library->source, at);
}

/* A library's record's or line's field holding a list (litryn_publish_library_field_dash): the
 * library's value `id` names, its field `field` a list written there or the name of the library's
 * list, read in the library's own source. */
litryn_result litryn_publish_library_field_list(const litryn_publishing *graph, const char *id,
                                                const char *field, litryn_publishing_argument *out)
{
    const char *dot = strchr(id, '.');
    const litryn_publishing_use *uses = graph->uses.data;
    for (size_t i = 0; dot && i < graph->uses.length; ++i)
    {
        if (strlen(uses[i].library) != (size_t)(dot - id) ||
            memcmp(uses[i].library, id, (size_t)(dot - id)))
        {
            continue;
        }
        const litryn_library_view library = litryn_library_module_view(uses[i].module);
        const size_t at = library.graph ? find(&library.graph->values, dot + 1) : SIZE_MAX;
        const litryn_publishing_value *v =
            at == SIZE_MAX ? NULL
                           : (const litryn_publishing_value *)library.graph->values.data + at;
        if (!v || !litryn_authored_handle_is_valid(v->expression) ||
            (v->kind != LITRYN_PUBLISHING_VALUE_RECORD && v->kind != LITRYN_PUBLISHING_VALUE_LINE))
        {
            continue;
        }
        litryn_authored_node_info record;
        TRY(litryn_authored_result_node(library.authored, v->expression, &record));
        litryn_authored_handle part = litryn_authored_handle_null();
        for (size_t k = 0; k < record.entry_count && !litryn_authored_handle_is_valid(part); ++k)
        {
            litryn_authored_entry e;
            TRY(litryn_authored_result_entry(library.authored, v->expression, k, &e));
            litryn_authored_node_info binding;
            TRY(litryn_authored_result_node(library.authored, e.target, &binding));
            if (e.kind != LITRYN_AUTHORED_ENTRY_FIELD || binding.kind != LITRYN_AUTHORED_BINDING ||
                binding.entry_count != 1)
            {
                continue;
            }
            litryn_spelling key;
            litryn_spelling_init(&key, graph->allocator);
            litryn_result r = library_name(&library, e.target, &key);
            const bool same = r == LITRYN_OK && !strcmp(key.bytes, field);
            litryn_spelling_destroy(&key);
            TRY(r);
            litryn_authored_entry value;
            TRY(litryn_authored_result_entry(library.authored, e.target, 0, &value));
            part = same && value.kind == LITRYN_AUTHORED_ENTRY_VALUE ? value.target : part;
        }
        if (!litryn_authored_handle_is_valid(part))
        {
            continue;
        }
        litryn_authored_node_info held;
        TRY(litryn_authored_result_node(library.authored, part, &held));
        if (held.kind == LITRYN_AUTHORED_SYMBOL)
        {
            /* A field naming the library's list, `pen: (dash: beat)`. */
            litryn_spelling named;
            litryn_spelling_init(&named, graph->allocator);
            const litryn_result r = library_name(&library, part, &named);
            const size_t list = r == LITRYN_OK && named.length
                                    ? find(&library.graph->values, named.bytes)
                                    : SIZE_MAX;
            litryn_spelling_destroy(&named);
            TRY(r);
            const litryn_publishing_value *l =
                list == SIZE_MAX
                    ? NULL
                    : (const litryn_publishing_value *)library.graph->values.data + list;
            part = l && l->kind == LITRYN_PUBLISHING_VALUE_LIST ? l->expression
                                                                : litryn_authored_handle_null();
        }
        else if (held.kind != LITRYN_AUTHORED_SEQUENCE)
        {
            part = litryn_authored_handle_null();
        }
        if (litryn_authored_handle_is_valid(part))
        {
            out->list = part;
            out->list_graph = library.graph;
            out->list_source = library.source;
            out->list_id = library.source_id;
            out->list_authored = library.authored;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_names_argument(litryn_publishing_names *scope,
                                               litryn_authored_handle value,
                                               litryn_publishing_argument_kind kind,
                                               litryn_publishing_argument *out)
{
    if (!scope || !scope->graph || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_publishing_argument){.list = litryn_authored_handle_null()};
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(scope->authored, value, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        size_t at;
        TRY(post_value(scope, value, &at));
        const litryn_publishing_value *v =
            at == SIZE_MAX ? NULL : (const litryn_publishing_value *)scope->graph->values.data + at;
        const litryn_publishing_value_kind k = v ? v->kind : LITRYN_PUBLISHING_VALUE_QUANTITY;
        switch (kind)
        {
            case LITRYN_PUBLISHING_ARGUMENT_GEOMETRY:
                out->admitted = v && k == LITRYN_PUBLISHING_VALUE_OUTLINE;
                return LITRYN_OK;
            case LITRYN_PUBLISHING_ARGUMENT_LIST:
                out->admitted = v && k == LITRYN_PUBLISHING_VALUE_LIST;
                out->list = out->admitted ? v->expression : out->list;
                if (out->admitted && !litryn_authored_handle_is_valid(out->list))
                {
                    return litryn_publish_library_list(scope->graph, v->id, out);
                }
                return LITRYN_OK;
            case LITRYN_PUBLISHING_ARGUMENT_PAINT:
                if (v && k == LITRYN_PUBLISHING_VALUE_GRADIENT)
                {
                    out->admitted = true;
                    return LITRYN_OK;
                }
                break;
            case LITRYN_PUBLISHING_ARGUMENT_COLOR:
                break;
        }
        if (v)
        {
            out->admitted = k == LITRYN_PUBLISHING_VALUE_COLOR;
            return LITRYN_OK;
        }
        /* A built-in colour, `black` or `paper`, by its one name. */
    }
    if (kind == LITRYN_PUBLISHING_ARGUMENT_GEOMETRY || kind == LITRYN_PUBLISHING_ARGUMENT_LIST)
    {
        return LITRYN_OK;
    }
    litryn_color_evaluation colour;
    TRY(litryn_color_evaluate(scope->graph->allocator, scope->source, scope->id, scope->authored,
                              value, &scope->colors, &scope->names, NULL, &colour));
    if (colour.outcome == LITRYN_COLOR_EVALUATED)
    {
        out->admitted = true;
        out->rgb_colour = colour.literal;
        out->rgb = colour.rgb;
        return LITRYN_OK;
    }
    if (kind == LITRYN_PUBLISHING_ARGUMENT_PAINT && n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        /* Read to be admitted, its stops held apart from the graph's, which stays as it is. */
        litryn_gradient gradient;
        litryn_stop_table held;
        TRY(litryn_stop_table_init(&held, scope->graph->allocator));
        const litryn_result read = litryn_gradient_evaluate(
            scope->graph->allocator, scope->source, scope->id, scope->authored, value,
            &scope->gradients, &scope->colors, &scope->names, NULL, &held, &gradient, &colour);
        litryn_stop_table_destroy(&held);
        TRY(read);
        out->admitted = colour.outcome == LITRYN_COLOR_EVALUATED;
    }
    return LITRYN_OK;
}

static litryn_result post_gradient(void *user, litryn_authored_handle symbol_node,
                                   litryn_stop_table *stops, litryn_gradient *out, bool *found)
{
    const litryn_publishing_names *scope = user;
    size_t at;
    TRY(post_value(scope, symbol_node, &at));
    const litryn_publishing_value *v =
        at == SIZE_MAX ? NULL : (const litryn_publishing_value *)scope->graph->values.data + at;
    *found = v && v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT;
    if (*found)
    {
        *out = v->gradient;
        return litryn_publish_held_gradient(stops, &scope->graph->stop_lists, out);
    }
    return LITRYN_OK;
}

const litryn_quantity_names *litryn_publishing_names_init(litryn_publishing_names *scope,
                                                          const litryn_publishing *graph,
                                                          const litryn_source *source,
                                                          litryn_source_id id,
                                                          const litryn_authored_result *authored)
{
    if (!graph)
    {
        return NULL;
    }
    *scope =
        (litryn_publishing_names){.graph = graph, .source = source, .id = id, .authored = authored};
    scope->names = (litryn_quantity_names){scope, post_name, post_call};
    scope->colors = (litryn_color_names){scope, post_color, post_spot};
    scope->lines = (litryn_line_names){scope, post_line, post_list, post_library_dash, NULL};
    scope->gradients = (litryn_gradient_names){scope, post_gradient};
    return &scope->names;
}

/* A file a declaration locates: its digest from the bank, and any pin held against those bytes.
 * The refusal is at `origin`, the document's own bytes even for a library's declaration. */
static litryn_result resolve_located(collector *c, const char *path, bool pinned,
                                     const unsigned char pin[32], unsigned char digest[32],
                                     litryn_authored_origin origin)
{
    litryn_library_asset asset;
    if (!litryn_library_bank_asset(c->model->libraries, path, &asset))
    {
        c->report.origin = origin;
        c->report.hint = LITRYN_PUBLISHING_HINT_FILE_MISSING;
        c->report.dependency.kind = LITRYN_PUBLISHING_DEPENDENCY_MISSING;
        c->report.dependency.asset = true;
        TRY(held_copy(c->model, path, &c->report.dependency.path));
        return refuse(c, LITRYN_PUBLISHING_DEPENDENCY, c->report.hint);
    }
    if (pinned && memcmp(pin, asset.digest, 32))
    {
        c->report.origin = origin;
        c->report.hint = LITRYN_PUBLISHING_HINT_FILE_PIN;
        c->report.dependency.kind = LITRYN_PUBLISHING_DEPENDENCY_PIN;
        c->report.dependency.asset = true;
        TRY(held_copy(c->model, path, &c->report.dependency.path));
        return refuse(c, LITRYN_PUBLISHING_DEPENDENCY, c->report.hint);
    }
    memcpy(digest, asset.digest, 32);
    return LITRYN_OK;
}

/* A String field holding a project path this declaration admits, located at the declaration. */
static litryn_result located_path(collector *c, litryn_authored_handle h,
                                  bool (*valid)(const unsigned char *, size_t),
                                  litryn_authored_origin origin, litryn_publishing_hint refused,
                                  const char **out)
{
    litryn_authored_node_info info;
    TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_STRING_LITERAL, &info));
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, c->model->allocator, 1, 1));
    bool ok = false;
    size_t copied = 0;
    litryn_result status = litryn_authored_decode_string(
        c->model->source, c->model->id, c->authored, h, &c->budget, &decoded, &copied, &ok);
    if (status == LITRYN_OK && ok && valid(decoded.data, decoded.length))
    {
        status = held_name(c->model, decoded.data, decoded.length, out);
    }
    else if (status == LITRYN_OK && !ok)
    {
        status = malformed_value(c, h);
    }
    if (status == LITRYN_OK && !(ok && valid(decoded.data, decoded.length)))
    {
        c->report.hint = refused;
        status = hinted(c, origin, refused);
    }
    litryn_vector_destroy(&decoded);
    return status;
}

/* A located file's bytes differ from a pin: at `origin`, as resolve_located refuses. */
static litryn_result pin_refusal(collector *c, const char *path, litryn_authored_origin origin)
{
    c->report.origin = origin;
    c->report.hint = LITRYN_PUBLISHING_HINT_FILE_PIN;
    c->report.dependency.kind = LITRYN_PUBLISHING_DEPENDENCY_PIN;
    c->report.dependency.asset = true;
    TRY(held_copy(c->model, path, &c->report.dependency.path));
    return refuse(c, LITRYN_PUBLISHING_DEPENDENCY, c->report.hint);
}

litryn_publishing_hint litryn_publishing_jpeg_hint(litryn_jpeg_refusal why, bool header)
{
    switch (why)
    {
        case LITRYN_JPEG_CODING:
            return LITRYN_PUBLISHING_HINT_IMAGE_CODING;
        case LITRYN_JPEG_PROFILE:
            return LITRYN_PUBLISHING_HINT_IMAGE_PROFILE;
        case LITRYN_JPEG_TRUNCATED:
            return LITRYN_PUBLISHING_HINT_IMAGE_TRUNCATED;
        case LITRYN_JPEG_LIMIT:
            return LITRYN_PUBLISHING_HINT_IMAGE_MEMORY;
        case LITRYN_JPEG_MALFORMED:
            return header ? LITRYN_PUBLISHING_HINT_IMAGE_HEADER
                          : LITRYN_PUBLISHING_HINT_IMAGE_DAMAGED;
        case LITRYN_JPEG_ADMITTED:
            break;
    }
    return LITRYN_PUBLISHING_HINT_NONE;
}

litryn_publishing_hint litryn_publishing_png_hint(litryn_png_refusal why)
{
    switch (why)
    {
        case LITRYN_PNG_MALFORMED:
            return LITRYN_PUBLISHING_HINT_IMAGE_HEADER;
        case LITRYN_PNG_TRUNCATED:
            return LITRYN_PUBLISHING_HINT_IMAGE_TRUNCATED;
        case LITRYN_PNG_DAMAGED:
            return LITRYN_PUBLISHING_HINT_IMAGE_DAMAGED;
        case LITRYN_PNG_ANIMATION:
            return LITRYN_PUBLISHING_HINT_PNG_ANIMATION;
        case LITRYN_PNG_HDR:
            return LITRYN_PUBLISHING_HINT_PNG_HDR;
        case LITRYN_PNG_ADMITTED:
            break;
    }
    return LITRYN_PUBLISHING_HINT_NONE;
}

litryn_publishing_hint litryn_publishing_tiff_hint(litryn_tiff_refusal why)
{
    switch (why)
    {
        case LITRYN_TIFF_MALFORMED:
            return LITRYN_PUBLISHING_HINT_IMAGE_HEADER;
        case LITRYN_TIFF_TRUNCATED:
            return LITRYN_PUBLISHING_HINT_IMAGE_TRUNCATED;
        case LITRYN_TIFF_DAMAGED:
            return LITRYN_PUBLISHING_HINT_IMAGE_DAMAGED;
        case LITRYN_TIFF_JPEG:
            return LITRYN_PUBLISHING_HINT_TIFF_JPEG;
        case LITRYN_TIFF_COMPRESSION:
            return LITRYN_PUBLISHING_HINT_TIFF_COMPRESSION;
        case LITRYN_TIFF_FORM:
            return LITRYN_PUBLISHING_HINT_TIFF_FORM;
        case LITRYN_TIFF_LIMIT:
            return LITRYN_PUBLISHING_HINT_IMAGE_MEMORY;
        case LITRYN_TIFF_ADMITTED:
            break;
    }
    return LITRYN_PUBLISHING_HINT_NONE;
}

litryn_publishing_hint litryn_publishing_colour_hint(litryn_image_colour_refusal why)
{
    switch (why)
    {
        case LITRYN_IMAGE_COLOUR_PROFILE:
            return LITRYN_PUBLISHING_HINT_IMAGE_PROFILE;
        case LITRYN_IMAGE_COLOUR_COLORIMETRY:
            return LITRYN_PUBLISHING_HINT_PNG_COLORIMETRY;
        case LITRYN_IMAGE_COLOUR_ADMITTED:
            break;
    }
    return LITRYN_PUBLISHING_HINT_NONE;
}

/* An image file's header: its pixels as shown, and per axis its pixels per inch as a fraction
 * (a PNG's pHYs per metre times 127/5000; a JPEG's or TIFF's stated resolution per inch, or per
 * centimetre times 127/50), 72 per inch without one, both axes swapped by an orientation of 5 to 8.
 * Its colours are read as the image owner reads them (image_colour.h), so it refuses what output
 * could not write. Refused bytes give their hint. */
static litryn_result image_header(litryn_allocator allocator, const unsigned char *bytes,
                                  size_t length, uint32_t pixels[2], litryn_u64 ppi[2][2],
                                  bool *transparent, litryn_publishing_hint *hint)
{
    *hint = LITRYN_PUBLISHING_HINT_IMAGE_HEADER;
    *transparent = false;
    if (litryn_jpeg_signature(bytes, length))
    {
        litryn_jpeg_header jpeg;
        if (litryn_jpeg_header_read(bytes, length, &jpeg) != LITRYN_OK)
        {
            *hint = litryn_publishing_jpeg_hint(jpeg.refusal, true);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        pixels[0] = jpeg.width;
        pixels[1] = jpeg.height;
        const litryn_image_resolution *r = &jpeg.resolution;
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const uint32_t *f = axis ? r->y : r->x;
            ppi[axis][0] = !r->unit ? 72u : r->unit == 2 ? (litryn_u64)f[0] * 127u : f[0];
            ppi[axis][1] = !r->unit ? 1u : r->unit == 2 ? (litryn_u64)f[1] * 50u : f[1];
        }
    }
    else if (litryn_tiff_signature(bytes, length))
    {
        /* Every strip's and tile's place read, so a cut file refuses here, as it would decoding. */
        litryn_tiff_header tiff;
        if (litryn_tiff_header_read(bytes, length, &tiff) != LITRYN_OK)
        {
            *hint = litryn_publishing_tiff_hint(tiff.refusal);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        pixels[0] = tiff.width;
        pixels[1] = tiff.height;
        *transparent = tiff.alpha;
        const litryn_image_resolution *r = &tiff.resolution;
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const uint32_t *f = axis ? r->y : r->x;
            ppi[axis][0] = !r->unit ? 72u : r->unit == 2 ? (litryn_u64)f[0] * 127u : f[0];
            ppi[axis][1] = !r->unit ? 1u : r->unit == 2 ? (litryn_u64)f[1] * 50u : f[1];
        }
    }
    else
    {
        /* The image route's profile first, so each refusal is its own problem, as a JPEG's is. */
        litryn_png_refusal refusal = LITRYN_PNG_ADMITTED;
        if (litryn_png_profile_read(bytes, length, &refusal) != LITRYN_OK)
        {
            *hint = litryn_publishing_png_hint(refusal);
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_png_header header;
        if (litryn_png_header_read(bytes, length, &header) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        pixels[0] = header.width;
        pixels[1] = header.height;
        *transparent = header.transparent;
        for (size_t axis = 0; axis < 2; ++axis)
        {
            /* Pixels per metre times 0.0254 m per inch, 127/5000; 72 without a stated metre. */
            ppi[axis][0] = header.metre ? (litryn_u64)header.per_unit[axis] * 127u : 72u;
            ppi[axis][1] = header.metre ? 5000u : 1u;
        }
    }
    litryn_image_colour colour;
    litryn_image_colour_refusal why = LITRYN_IMAGE_COLOUR_ADMITTED;
    const litryn_result read = litryn_image_colour_read(allocator, bytes, length, &colour, &why);
    if (read == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        *hint = litryn_publishing_colour_hint(why);
        *hint = *hint == LITRYN_PUBLISHING_HINT_NONE ? LITRYN_PUBLISHING_HINT_IMAGE_HEADER : *hint;
        return read;
    }
    TRY(read);
    if (colour.orientation >= 5)
    {
        /* Shown turned a quarter: its width is the stored height, at the stored height's
         * resolution. */
        const uint32_t across = pixels[0];
        pixels[0] = pixels[1];
        pixels[1] = across;
        for (size_t k = 0; k < 2; ++k)
        {
            const litryn_u64 kept = ppi[0][k];
            ppi[0][k] = ppi[1][k];
            ppi[1][k] = kept;
        }
    }
    return LITRYN_OK;
}

static litryn_result resource_size(litryn_allocator allocator, const unsigned char *bytes,
                                   size_t length, litryn_publishing_resource *out,
                                   litryn_publishing_hint *hint)
{
    uint32_t pixels[2];
    litryn_u64 per_inch[2][2];
    bool transparent = false;
    TRY(image_header(allocator, bytes, length, pixels, per_inch, &transparent, hint));
    litryn_quantity_rational ppi[2];
    litryn_quantity_length natural[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity resolution;
        litryn_quantity_outcome outcome;
        litryn_quantity size;
        TRY(litryn_quantity_scalar(per_inch[axis][0], per_inch[axis][1], false, &outcome,
                                   &resolution));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_quantity count = {.kind = LITRYN_QUANTITY_SCALAR,
                                       .as.scalar = {pixels[axis], 1, false}};
        TRY(litryn_publish_exact_step(count, resolution, LITRYN_AUTHORED_OPERATOR_DIVIDE, &size));
        TRY(litryn_publish_exact_step(
            size, as_length((litryn_quantity_length){{1, 1, false}, {0, 1, false}}),
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
        ppi[axis] = resolution.as.scalar;
        natural[axis] = size.as.length;
    }
    memcpy(out->pixels, pixels, sizeof(pixels));
    memcpy(out->ppi, ppi, sizeof(ppi));
    memcpy(out->natural, natural, sizeof(natural));
    out->transparent = transparent;
    return LITRYN_OK;
}

/* A placed PDF page's or SVG's reading has no fixed ceiling (DEVELOPMENT "No artificial limits"):
 * the readers' own bounds stop hostile input from allocating without end, and an allocation failing
 * refuses. */
#define PDF_MEMORY SIZE_MAX

/* A PDF's page `row->pdf_page` and box: its natural size, its box as shown in points over 72, and
 * no pixels (72 per inch). Refused bytes give their hint. */
static litryn_result pdf_size(litryn_allocator allocator, const unsigned char *bytes, size_t length,
                              litryn_publishing_resource *row, litryn_publishing_hint *hint)
{
    static const litryn_publishing_hint hints[] = {
        LITRYN_PUBLISHING_HINT_PDF_STRUCTURE,   LITRYN_PUBLISHING_HINT_PDF_STRUCTURE,
        LITRYN_PUBLISHING_HINT_PDF_ENCRYPTED,   LITRYN_PUBLISHING_HINT_PDF_FILTER,
        LITRYN_PUBLISHING_HINT_PDF_ANNOTATIONS, LITRYN_PUBLISHING_HINT_PDF_OPTIONAL_CONTENT,
        LITRYN_PUBLISHING_HINT_PDF_FONT,        LITRYN_PUBLISHING_HINT_PDF_PAGE,
        LITRYN_PUBLISHING_HINT_PDF_BOUND,       LITRYN_PUBLISHING_HINT_PDF_UNSUPPORTED};
    _Static_assert(sizeof(hints) / sizeof(hints[0]) == LITRYN_PDF_UNSUPPORTED + 1,
                   "one hint for each refusal");
    if (row->pdf_box > LITRYN_PDF_MEDIA)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_pdf_page page;
    litryn_pdf_refusal why = LITRYN_PDF_ADMITTED;
    const litryn_result read =
        litryn_pdf_page_read(allocator, bytes, length, row->pdf_page ? row->pdf_page : 1,
                             (litryn_pdf_box)row->pdf_box, PDF_MEMORY, false, &page, &why);
    if (read == LITRYN_ERROR_INVALID_ARGUMENT || read == LITRYN_ERROR_LIMIT)
    {
        *hint = hints[why];
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(read);
    for (size_t axis = 0; axis < 2; ++axis)
    {
        /* Billionths of a point, over 72 points an inch. */
        litryn_quantity size;
        litryn_quantity_outcome outcome;
        TRY(litryn_quantity_scalar((litryn_u64)page.size[axis], (litryn_u64)LITRYN_PDF_UNIT * 72u,
                                   false, &outcome, &size));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_publish_exact_step(
            size, as_length((litryn_quantity_length){{1, 1, false}, {0, 1, false}}),
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
        row->pixels[axis] = 0;
        row->ppi[axis] = (litryn_quantity_rational){72, 1, false};
        row->natural[axis] = size.as.length;
    }
    row->pdf_page = (unsigned)page.page;
    return LITRYN_OK;
}

static char ascii_lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool family_named(const char *a, size_t n, const char *b, size_t m)
{
    if (n != m)
    {
        return false;
    }
    for (size_t i = 0; i < n; ++i)
    {
        if (ascii_lower(a[i]) != ascii_lower(b[i]))
        {
            return false;
        }
    }
    return true;
}

static bool css_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* Whether CSS's family name `families[from, to)` names `b`, ASCII case aside: a quoted name as
 * written, an unquoted one its words joined by one space. */
static bool css_family_named(const char *families, size_t from, size_t to, bool quoted,
                             const char *b, size_t m)
{
    if (quoted)
    {
        return family_named(families + from, to - from, b, m);
    }
    size_t k = 0;
    bool space = false;
    for (size_t at = from; at < to; ++at)
    {
        if (css_space(families[at]))
        {
            space = true;
            continue;
        }
        if (space && (k == m || b[k++] != ' '))
        {
            return false;
        }
        space = false;
        if (k == m || ascii_lower(families[at]) != ascii_lower(b[k++]))
        {
            return false;
        }
    }
    return k == m;
}

void litryn_publishing_svg_face(const litryn_publishing_font *fonts, size_t count,
                                const char *families, size_t length, unsigned weight, bool italic,
                                size_t *out)
{
    static const char *const generic[] = {
        "serif",         "sans-serif",   "cursive",    "fantasy",  "monospace",
        "system-ui",     "emoji",        "math",       "fangsong", "ui-serif",
        "ui-sans-serif", "ui-monospace", "ui-rounded", "inherit",  "initial"};
    *out = SIZE_MAX;
    size_t at = 0;
    while (families && at < length)
    {
        while (at < length && css_space(families[at]))
        {
            ++at;
        }
        /* The name is families[from, to), read in place. */
        size_t from = at;
        size_t to;
        bool named = true;
        bool quoted = false;
        if (at < length && (families[at] == '"' || families[at] == '\''))
        {
            const char quote = families[at++];
            quoted = true;
            from = at;
            while (at < length && families[at] != quote)
            {
                ++at;
            }
            to = at;
            at += at < length;
            while (at < length && families[at] != ',')
            {
                named = named && css_space(families[at]); /* Nothing but space after a name. */
                ++at;
            }
        }
        else
        {
            while (at < length && families[at] != ',')
            {
                ++at;
            }
            to = at;
            while (to > from && css_space(families[to - 1]))
            {
                --to;
            }
        }
        at += at < length; /* The comma. */
        for (size_t g = 0; named && !quoted && g < sizeof(generic) / sizeof(generic[0]); ++g)
        {
            named = !css_family_named(families, from, to, false, generic[g], strlen(generic[g]));
        }
        bool declared = false;
        for (size_t i = 0; named && to > from && i < count; ++i)
        {
            if (css_family_named(families, from, to, quoted, fonts[i].family,
                                 fonts[i].family_length))
            {
                declared = true;
                if ((weight == 400 || weight == 700) &&
                    (fonts[i].weight ? fonts[i].weight : 400u) == weight &&
                    (fonts[i].italic != 0) == italic)
                {
                    *out = i;
                }
            }
        }
        if (declared)
        {
            return; /* The family the run asks first: its face, or none. */
        }
    }
}

bool litryn_publishing_svg_text_set(const litryn_publishing_font *fonts, size_t count,
                                    const litryn_svg_drawing *drawing)
{
    for (size_t k = 0; drawing && k < drawing->item_count; ++k)
    {
        const litryn_svg_item *it = &drawing->items[k];
        size_t face = 0;
        if (it->kind == LITRYN_SVG_TEXT_RUN)
        {
            litryn_publishing_svg_face(fonts, count, drawing->text + it->family_first,
                                       it->family_length, it->weight, it->italic, &face);
        }
        if (face == SIZE_MAX)
        {
            return false;
        }
    }
    return true;
}

/* Whether a document sets every run of text a placed SVG holds. */
static litryn_result svg_faces(collector *c, const unsigned char *bytes, size_t length, bool *set)
{
    litryn_svg_drawing drawing;
    litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
    TRY(litryn_svg_read(c->model->allocator, bytes, length, PDF_MEMORY, LITRYN_SVG_ITEMS, true,
                        &drawing, &why));
    *set = litryn_publishing_svg_text_set(c->model->fonts.data, c->model->fonts.length, &drawing);
    litryn_svg_release(c->model->allocator, &drawing);
    return LITRYN_OK;
}

/* An SVG's drawing: its natural size, exactly, and no pixels (96 per inch, as CSS has them).
 * Refused bytes give their hint. */
static litryn_result svg_size(litryn_allocator allocator, const unsigned char *bytes, size_t length,
                              litryn_publishing_resource *row, litryn_publishing_hint *hint,
                              size_t *runs)
{
    static const litryn_publishing_hint hints[] = {
        LITRYN_PUBLISHING_HINT_SVG_STRUCTURE, LITRYN_PUBLISHING_HINT_SVG_STRUCTURE,
        LITRYN_PUBLISHING_HINT_SVG_SCRIPT,    LITRYN_PUBLISHING_HINT_SVG_REFERENCE,
        LITRYN_PUBLISHING_HINT_SVG_EMBED,     LITRYN_PUBLISHING_HINT_SVG_EFFECT,
        LITRYN_PUBLISHING_HINT_SVG_STYLE,     LITRYN_PUBLISHING_HINT_SVG_ANIMATION,
        LITRYN_PUBLISHING_HINT_SVG_TEXT,      LITRYN_PUBLISHING_HINT_SVG_UNSUPPORTED,
        LITRYN_PUBLISHING_HINT_SVG_SIZE,      LITRYN_PUBLISHING_HINT_SVG_BOUND};
    _Static_assert(sizeof(hints) / sizeof(hints[0]) == LITRYN_SVG_BOUND + 1,
                   "one hint for each refusal");
    litryn_svg_drawing drawing;
    litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
    const litryn_result read = litryn_svg_read(allocator, bytes, length, PDF_MEMORY,
                                               LITRYN_SVG_ITEMS, false, &drawing, &why);
    if (read == LITRYN_ERROR_INVALID_ARGUMENT || read == LITRYN_ERROR_LIMIT)
    {
        *hint = hints[why];
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(read);
    /* Its runs of text are the document's to set: the graph finds their faces (svg_faces). */
    *runs = drawing.text_runs;
    const litryn_u64 numerator[2] = {drawing.width_numerator, drawing.height_numerator};
    const litryn_u64 denominator[2] = {drawing.width_denominator, drawing.height_denominator};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity size;
        litryn_quantity_outcome outcome;
        TRY(litryn_quantity_scalar(numerator[axis], denominator[axis], false, &outcome, &size));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_publish_exact_step(
            size, as_length((litryn_quantity_length){{1, 1, false}, {0, 1, false}}),
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &size));
        row->pixels[axis] = 0;
        row->ppi[axis] = (litryn_quantity_rational){96, 1, false};
        row->natural[axis] = size.as.length;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_resource_read(litryn_allocator allocator,
                                              const unsigned char *bytes, size_t length,
                                              litryn_publishing_resource *out)
{
    litryn_publishing_hint hint;
    if (!out || !bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_pdf_signature(bytes, length))
    {
        litryn_publishing_resource row = *out;
        TRY(pdf_size(allocator, bytes, length, &row, &hint));
        *out = row;
        return LITRYN_OK;
    }
    if (litryn_svg_signature(bytes, length))
    {
        litryn_publishing_resource row = *out;
        size_t runs = 0;
        TRY(svg_size(allocator, bytes, length, &row, &hint, &runs));
        *out = row;
        return LITRYN_OK;
    }
    return resource_size(allocator, bytes, length, out, &hint);
}

/* A located file's header: its pixels, resolution and natural size. Bytes whose header does not
 * read, that the JPEG profile refuses (with its hint), or whose size no quantity holds, refuse at
 * `origin`. */
static litryn_result resource_header(collector *c, litryn_publishing_resource *row,
                                     litryn_authored_origin origin)
{
    litryn_library_asset asset;
    litryn_publishing_hint hint = LITRYN_PUBLISHING_HINT_IMAGE_HEADER;
    const size_t n = strlen(row->path);
    const bool named_jpeg = (n > 4 && !strcmp(row->path + n - 4, ".jpg")) ||
                            (n > 5 && !strcmp(row->path + n - 5, ".jpeg"));
    const bool named_pdf = n > 4 && !strcmp(row->path + n - 4, ".pdf");
    const bool named_svg = n > 4 && !strcmp(row->path + n - 4, ".svg");
    const bool named_tiff = (n > 4 && !strcmp(row->path + n - 4, ".tif")) ||
                            (n > 5 && !strcmp(row->path + n - 5, ".tiff"));
    /* Its bytes are what its name says: a JPEG named .png, or the other way, does not read. */
    const bool found = litryn_library_bank_asset(c->model->libraries, row->path, &asset);
    size_t runs = 0;
    litryn_result r =
        !found || litryn_jpeg_signature(asset.bytes, asset.length) != named_jpeg ||
                litryn_pdf_signature(asset.bytes, asset.length) != named_pdf ||
                litryn_svg_signature(asset.bytes, asset.length) != named_svg ||
                litryn_tiff_signature(asset.bytes, asset.length) != named_tiff
            ? LITRYN_ERROR_INVALID_ARGUMENT
        : named_pdf ? pdf_size(c->model->allocator, asset.bytes, asset.length, row, &hint)
        : named_svg ? svg_size(c->model->allocator, asset.bytes, asset.length, row, &hint, &runs)
                    : resource_size(c->model->allocator, asset.bytes, asset.length, row, &hint);
    if (!named_pdf)
    {
        row->pdf_page = 0;
        row->pdf_box = LITRYN_PDF_CROP;
    }
    /* A transparent PNG's alpha outline, as its host traced it from these bytes. */
    row->outline_first = SIZE_MAX;
    if (r == LITRYN_OK && row->transparent && asset.outline && asset.outline_rows == row->pixels[1])
    {
        row->outline_first = c->model->outline_spans.length;
        TRY(litryn_vector_append(&c->model->outline_spans, asset.outline, asset.outline_rows * 2));
    }
    if (r == LITRYN_ERROR_INVALID_ARGUMENT || r == LITRYN_ERROR_LIMIT)
    {
        return hinted(c, origin,
                      r == LITRYN_ERROR_LIMIT ? LITRYN_PUBLISHING_HINT_IMAGE_HEADER : hint);
    }
    /* Bytes whose header reads but whose decoder refused them, held so the document opens. */
    if (r == LITRYN_OK && asset.refusal != LITRYN_PUBLISHING_HINT_NONE)
    {
        return hinted(c, origin, asset.refusal);
    }
    /* A placed SVG's text is set in the document's declared faces (LANGUAGE §12 "Fonts"): a run no
     * declared family and face sets refuses at the image placing the file. */
    bool set = true;
    if (r == LITRYN_OK && runs)
    {
        TRY(svg_faces(c, asset.bytes, asset.length, &set));
    }
    return set ? r : hinted(c, origin, LITRYN_PUBLISHING_HINT_SVG_TEXT);
}

/* The row of the file `named` locates, refused at `origin`: one row per path, its digest the bytes
 * the bank holds there and its size their header's (a PDF's page and box: one row each). A pin
 * naming other bytes, or other than another image's pin on the same path, refuses here. A library
 * holds no image, so it never locates one. */
static litryn_result resource_row(collector *c, const litryn_publishing_resource *named,
                                  litryn_authored_origin origin, unsigned char digest[32],
                                  size_t *index)
{
    size_t at = SIZE_MAX;
    const litryn_publishing_resource *rows = c->model->resources.data;
    for (size_t k = 0; k < c->model->resources.length && at == SIZE_MAX; ++k)
    {
        /* One row for each path, and for a PDF each page and box. */
        const unsigned page = rows[k].pdf_page ? rows[k].pdf_page : 1;
        if (!strcmp(rows[k].path, named->path) &&
            (!rows[k].pdf_page || (page == (named->pdf_page ? named->pdf_page : 1) &&
                                   rows[k].pdf_box == named->pdf_box)))
        {
            at = k;
        }
    }
    if (at != SIZE_MAX)
    {
        litryn_publishing_resource *row =
            (litryn_publishing_resource *)c->model->resources.data + at;
        if (named->pinned && memcmp(named->digest, row->digest, sizeof(row->digest)))
        {
            return pin_refusal(c, named->path, origin);
        }
        row->pinned = row->pinned || named->pinned;
        memcpy(digest, row->digest, sizeof(row->digest));
        *index = at;
        return LITRYN_OK;
    }
    litryn_publishing_resource row = *named;
    TRY(resolve_located(c, row.path, row.pinned, named->digest, row.digest, origin));
    TRY(resource_header(c, &row, origin));
    memcpy(digest, row.digest, sizeof(row.digest));
    *index = c->model->resources.length;
    return litryn_vector_append(&c->model->resources, &row, 1);
}

/* An image's file: its subject String, a project path ending in .png, .jpg, .jpeg, .tif, .tiff,
 * .pdf or .svg, its
 * optional `sha256:` pin, and for a PDF its page and box, located at `located`. */
litryn_result litryn_publish_image_file(collector *c, litryn_authored_handle file,
                                        litryn_authored_handle pin, litryn_authored_origin located,
                                        unsigned page, unsigned box, unsigned char digest[32],
                                        size_t *row)
{
    litryn_publishing_resource named = {.path = "",
                                        .pinned = litryn_authored_handle_is_valid(pin),
                                        .pdf_page = page,
                                        .pdf_box = box};
    c->report.origin = located;
    TRY(located_path(c, file, litryn_resource_path_valid, located,
                     LITRYN_PUBLISHING_HINT_IMAGE_PATH, &named.path));
    if (named.pinned)
    {
        TRY(litryn_publish_resource_identity(c, pin, named.digest));
    }
    return resource_row(c, &named, located, digest, row);
}

/* A figure's picture that is an \\image: its file is a row too, so it resolves, and is listed and
 * refused, like any other image's. Its subject, written first, and its pin; the rest is the
 * figure's, read in its story. */
static litryn_result figure_image(collector *c, litryn_authored_handle h,
                                  const litryn_authored_origin *at)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    litryn_authored_handle file = litryn_authored_handle_null();
    litryn_authored_handle pin = litryn_authored_handle_null();
    for (size_t k = 0; k < n.entry_count; ++k)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, k, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        if (target.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
        {
            if (k == 0 && target.entry_count == 1)
            {
                litryn_authored_entry inner;
                TRY(litryn_authored_result_entry(c->authored, e.target, 0, &inner));
                file = inner.target;
            }
            continue;
        }
        if (target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        const char *spelling = "";
        TRY(litryn_publish_name(c, e.target, &spelling));
        if (!strcmp(spelling, "sha256"))
        {
            TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &pin));
        }
    }
    if (!litryn_authored_handle_is_valid(file))
    {
        return LITRYN_OK; /* Refused with the figure. */
    }
    litryn_authored_origin located;
    unsigned char digest[32];
    size_t row;
    if (at)
    {
        located = *at;
    }
    else
    {
        TRY(litryn_publish_whole(c, h, &located));
    }
    return litryn_publish_image_file(c, file, pin, located, 0, LITRYN_PDF_CROP, digest, &row);
}

static int figure_site_order(const void *a, const void *b)
{
    const size_t x = ((const figure_site *)a)->start;
    const size_t y = ((const figure_site *)b)->start;
    return (x > y) - (x < y);
}

/* The first `\\image` a figure's group holds, through its paragraphs; null when none. */
litryn_result litryn_publish_figure_group_image(collector *c, litryn_authored_handle content,
                                                unsigned depth, litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(node(c, content, &n));
    for (size_t i = 0; i < n.child_count && !litryn_authored_handle_is_valid(*out); ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(c->authored, content, i, &child));
        if (omitted(c, child))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, child, &info));
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH && depth == 0)
        {
            TRY(litryn_publish_figure_group_image(c, child, depth + 1, out));
        }
        else if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            const char *command = "";
            bool simple = false;
            TRY(litryn_publish_simple_name(c, child, &command, &simple));
            if (simple && !strcmp(command, "image"))
            {
                *out = child;
            }
        }
    }
    return LITRYN_OK;
}

/* The drawn shape a picture's \\group holds, its first, if any: typography refuses any other
 * child beside it. */
static litryn_result figure_group_drawn(collector *c, litryn_authored_handle content, size_t depth,
                                        litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(node(c, content, &n));
    for (size_t i = 0; i < n.child_count && !litryn_authored_handle_is_valid(*out); ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(c->authored, content, i, &child));
        if (omitted(c, child))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, child, &info));
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH && depth == 0)
        {
            TRY(figure_group_drawn(c, child, depth + 1, out));
        }
        else if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            const char *command = "";
            bool simple = false;
            TRY(litryn_publish_simple_name(c, child, &command, &simple));
            if (simple && litryn_publish_drawn_name(command))
            {
                *out = child;
            }
        }
    }
    return LITRYN_OK;
}

/* The use giving inputs a picture's \\group holds (litryn_publish_input_use), if any, as
 * figure_group_drawn finds a shape. */
static litryn_result group_used(collector *c, litryn_authored_handle content, size_t depth,
                                litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    TRY(node(c, content, &n));
    for (size_t i = 0; i < n.child_count && !litryn_authored_handle_is_valid(*out); ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(c->authored, content, i, &child));
        if (omitted(c, child))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, child, &info));
        bool used = false;
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH && depth == 0)
        {
            TRY(group_used(c, child, depth + 1, out));
        }
        else if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_publish_input_use(c, child, &used));
        }
        *out = used ? child : *out;
    }
    return LITRYN_OK;
}

/* A figure's picture or an anchored object, when node `h` is one (LANGUAGE §5, §8): its
 * `\\group`'s image, or a bare `\\image`, whose file is located and listed. */
litryn_result litryn_publish_figure_site(collector *c, litryn_authored_handle h)
{
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(c->authored, h, &construct));
    const char *command = "";
    bool simple = false;
    if (construct.core_form == LITRYN_AUTHORED_CORE_NONE && construct.has_name)
    {
        /* A visual command's call (LANGUAGE §9): drawn as an unnamed artwork holding its
         * visual, in text or as a figure's picture, unless a tree reads it
         * (litryn_publish_drawn_pictures). */
        TRY(litryn_publish_simple_name(c, h, &command, &simple));
        bool qualified = false;
        if (!simple)
        {
            TRY(litryn_publish_qualified_call(c, h, &command, &qualified));
        }
        bool visual = false;
        litryn_command_manifest_entry entry;
        if (simple || qualified)
        {
            TRY(litryn_publish_visual_entry(c, command, &entry, &visual));
        }
        /* Else perhaps a use of an artwork in text giving it inputs (litryn_publish_text_uses). */
        return visual                ? litryn_vector_append(&c->drawn_sites, &h, 1)
               : simple || qualified ? litryn_vector_append(&c->use_sites, &h, 1)
                                     : LITRYN_OK;
    }
    if (construct.core_form != LITRYN_AUTHORED_CORE_FIGURE_VISUAL &&
        construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_simple_name(c, h, &command, &simple));
    litryn_authored_handle picture = litryn_authored_handle_null();
    if (simple && litryn_publish_drawn_name(command))
    {
        /* A shape is drawn as an unnamed artwork holding it (litryn_publish_drawn_pictures). */
        return litryn_vector_append(&c->drawn_sites, &h, 1);
    }
    bool composed = false;
    if (simple && (!strcmp(command, "group") || !strcmp(command, "image")))
    {
        TRY(litryn_publish_composed_picture(c, h, !strcmp(command, "group"), &composed));
    }
    if (composed)
    {
        /* A group or image a page's options compose is drawn as an unnamed artwork holding it, as
         * a shape is, its picture with it. */
        return litryn_vector_append(&c->drawn_sites, &h, 1);
    }
    if (simple && !strcmp(command, "group"))
    {
        /* `\\group(width:, height:, …){\\litryn_publish_image("file")}`: the image its body holds,
         * or a shape, drawn as an unnamed artwork. */
        litryn_authored_handle body;
        TRY(litryn_publish_declaration_body(c, h, &body));
        if (litryn_authored_handle_is_valid(body))
        {
            TRY(litryn_publish_figure_group_image(c, body, 0, &picture));
            litryn_authored_handle drawn = litryn_authored_handle_null();
            TRY(figure_group_drawn(c, body, 0, &drawn));
            if (litryn_authored_handle_is_valid(drawn))
            {
                /* It stands in the group's line or figure, drawn as an artwork only by
                 * construction: its own wrap wraps nothing (3120), as the group's would not
                 * (3308, 3351). */
                litryn_authored_origin wrap;
                litryn_authored_origin binding;
                TRY(litryn_publish_field_binding(c, drawn, "wrap", &wrap, &binding));
                if (binding.length)
                {
                    return hinted(c, wrap, LITRYN_PUBLISHING_HINT_WRAP_OBJECT);
                }
                TRY(litryn_vector_append(&c->drawn_sites, &drawn, 1));
            }
        }
    }
    else if (simple && !strcmp(command, "image"))
    {
        picture = h;
    }
    if (!litryn_authored_handle_is_valid(picture))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, picture, &at));
    const figure_site site = {.start = at.start, .node = picture};
    return litryn_vector_append(&c->figure_sites, &site, 1);
}

/* The visual a picture's spelling holds: its first construct, through the paragraphs a fragment
 * reads it in. */
litryn_result litryn_publish_picture_construct(const litryn_authored_result *authored,
                                               litryn_authored_handle *out)
{
    litryn_authored_handle at;
    TRY(litryn_authored_result_root_content(authored, &at));
    for (size_t depth = 0; depth < 4; ++depth)
    {
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(authored, at, &info));
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            *out = at;
            return LITRYN_OK;
        }
        if (!info.child_count)
        {
            break;
        }
        TRY(litryn_authored_result_child(authored, at, 0, &at));
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* What Lua in text made (LANGUAGE §5, §9: a visual stands in any text, and doc builds any
 * Content): each picture's spelling read as source is, under its own Source, by the readers a
 * shape, a group's shape or image, or a bare image written there takes, so a generated picture
 * and its source twin are one drawing by construction. A shape is drawn as an unnamed artwork
 * (litryn_publish_draw_site), after every shape source writes, so a twin spelled alike in source
 * keeps its owner; an image's file is a resource row (`images`, after every figure's file source
 * names). `which` is twice the picture's number, one more for `images`. What it adds is `made`'s,
 * the call's, located there and read-only (litryn_publish_generated_rows); a refusal of the readers
 * stands at the call. A use names a declared artwork, which source draws.
 */
static litryn_result generated_picture(collector *c, litryn_authored_handle made, size_t which)
{
    (void)made;
    litryn_publishing *m = c->model;
    const litryn_publishing_picture *picture = &c->pictures->items[which / 2];
    const bool images = which % 2;
    const litryn_authored_origin call = picture->call;
    litryn_library_fragment fragment;
    TRY(litryn_library_fragment_parse(m->allocator, picture->spelling, picture->length,
                                      (litryn_source_id){0x70696374u}, &fragment));
    litryn_authored_handle h = litryn_authored_handle_null();
    litryn_result read = fragment.valid ? litryn_publish_picture_construct(fragment.authored, &h)
                                        : LITRYN_ERROR_INVALID_ARGUMENT;
    const litryn_authored_result *authored = c->authored;
    const litryn_source *source = m->source;
    const litryn_authored_result *association = m->authored;
    const litryn_source_id id = m->id;
    const litryn_u64 revision = m->revision;
    if (read == LITRYN_OK)
    {
        c->authored = m->authored = fragment.authored;
        m->source = fragment.source;
        m->id = (litryn_source_id){0x70696374u};
        m->revision = litryn_source_revision(fragment.source);
        c->generating = true;
        const generated_marks from = litryn_publish_generated_mark(m);
        const size_t owners = m->owners.length;
        const char *command = "";
        bool simple = false;
        read = litryn_publish_simple_name(c, h, &command, &simple);
        litryn_authored_handle drawn = litryn_authored_handle_null();
        litryn_authored_handle image = litryn_authored_handle_null();
        /* A use giving its artwork inputs (`doc.place{'dot', tone = 'rust'}`), drawn as one
         * written in text is (litryn_publish_text_uses). */
        bool used = false;
        bool text = false;
        bool composed = false;
        if (read == LITRYN_OK && simple && (!strcmp(command, "group") || !strcmp(command, "image")))
        {
            read = litryn_publish_composed_picture(c, h, !strcmp(command, "group"), &composed);
        }
        const bool whole =
            read == LITRYN_OK && simple && (litryn_publish_drawn_name(command) || composed);
        if (read == LITRYN_OK && simple && !images && !whole)
        {
            read = litryn_publish_text_input_use(c, h, &used, &text);
        }
        if (whole)
        {
            /* Drawn whole, as source's twin is (litryn_publish_figure_site); its images with it. */
            drawn = images ? litryn_authored_handle_null() : h;
        }
        else if (read == LITRYN_OK && used)
        {
            drawn = h;
            /* Its text would repeat inside repeated text (litryn_publish_text_uses). */
            read = text && litryn_publish_in_repeated(c, call)
                       ? hinted(c, call, LITRYN_PUBLISHING_HINT_NESTED_TEXT)
                       : LITRYN_OK;
        }
        else if (read == LITRYN_OK && simple && !strcmp(command, "image"))
        {
            image = h;
        }
        else if (read == LITRYN_OK && simple && !strcmp(command, "group"))
        {
            litryn_authored_handle body;
            read = litryn_publish_declaration_body(c, h, &body);
            if (read == LITRYN_OK && litryn_authored_handle_is_valid(body))
            {
                read = images ? litryn_publish_figure_group_image(c, body, 0, &image)
                              : figure_group_drawn(c, body, 0, &drawn);
                if (read == LITRYN_OK && !images && !litryn_authored_handle_is_valid(drawn))
                {
                    read = group_used(c, body, 0, &drawn);
                    used = litryn_authored_handle_is_valid(drawn);
                }
            }
        }
        size_t at = SIZE_MAX;
        const size_t placements = m->placements.length;
        if (read == LITRYN_OK && !images && litryn_authored_handle_is_valid(drawn))
        {
            /* In text where it stands itself; in a group or a figure that places it. */
            const bool in_text = picture->in_text && drawn.index == h.index;
            read = used ? litryn_publish_draw_use(c, drawn, in_text)
                        : litryn_publish_draw_site(c, drawn, false, in_text, &at);
        }
        if (read == LITRYN_OK && placements < m->placements.length)
        {
            /* Its use's inputs are read once every artwork is known, in this spelling. */
            read = litryn_vector_reserve(&c->generated_uses, c->generated_uses.length +
                                                                 m->placements.length - placements);
            read = read == LITRYN_OK ? litryn_vector_append(&c->fragments, &fragment, 1) : read;
            if (read == LITRYN_OK)
            {
                const litryn_publishing_placement *rows = m->placements.data;
                for (size_t p = placements; p < m->placements.length; ++p)
                {
                    const generated_use use = {p, c->fragments.length - 1, rows[p].call,
                                               (litryn_source_id){0x70696374u}};
                    (void)litryn_vector_append(&c->generated_uses, &use, 1); /* Reserved. */
                }
                fragment = (litryn_library_fragment){0};
            }
        }
        if (read == LITRYN_OK && images && litryn_authored_handle_is_valid(image))
        {
            read = figure_image(c, image, &call);
        }
        c->generating = false;
        if (read == LITRYN_OK)
        {
            read = litryn_publish_generated_rows(c, from, call);
        }
        if (read == LITRYN_OK)
        {
            litryn_publishing_owner *rows = m->owners.data;
            for (size_t k = owners; k < m->owners.length; ++k)
            {
                rows[k].whole = rows[k].declaration = call;
            }
        }
        (void)at;
        c->authored = authored;
        m->authored = association;
        m->source = source;
        m->id = id;
        m->revision = revision;
    }
    litryn_library_fragment_destroy(&fragment);
    if (read == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* Refused where the picture is made: at the call, with the reader's reason. */
        c->report.origin = call;
        if (c->report.outcome == LITRYN_PUBLISHING_READY)
        {
            return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LUA_FAILED);
        }
        return read;
    }
    return read;
}

/* Each spelling once, for the first of its calls that is not left out: where it is refused, none of
 * them is left. */
litryn_result litryn_publish_generated_pictures(collector *c, bool images)
{
    const size_t count = c->pictures ? c->pictures->count : 0;
    bool drawn = false;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_publishing_picture *p = c->pictures->items + i;
        drawn = drawn && p->spelling == p[-1].spelling;
        litryn_authored_handle call = litryn_authored_handle_null();
        if (!drawn)
        {
            TRY(litryn_publishing_call_in_text(c->authored, p->call, &call));
        }
        if (!drawn && !omitted(c, call))
        {
            TRY(litryn_publish_unit(c, p->call, generated_picture, call, 2 * i + images));
            drawn = true;
        }
    }
    return LITRYN_OK;
}

static litryn_result figure_image_read(collector *c, litryn_authored_handle h, size_t site)
{
    (void)site;
    return omitted(c, h) ? LITRYN_OK : figure_image(c, h, NULL);
}

/* Every figure's picture file, in source order, so the first refusal is the first written. */
litryn_result litryn_publish_figure_images(collector *c)
{
    figure_site *items = c->figure_sites.data;
    if (c->figure_sites.length > 1)
    {
        qsort(items, c->figure_sites.length, sizeof(*items), figure_site_order);
    }
    for (size_t i = 0; i < c->figure_sites.length; ++i)
    {
        TRY(litryn_publish_node_unit(c, figure_image_read, items[i].node, i));
    }
    return LITRYN_OK;
}

/* A declared face's file, located at `origin`: its digest, or, where the file is missing,
 * differs from its pin or is held as no usable font, the face standing in (LANGUAGE "Problems and
 * their stand-ins"): the row keeps its declaration with its file's problem, which is listed at
 * `origin`, and a file to supply is named for its host. */
litryn_result litryn_publish_font_file(collector *c, litryn_publishing_font *row,
                                       const unsigned char pin[32], litryn_authored_origin origin)
{
    litryn_library_asset asset;
    litryn_publishing_dependency missing = {.asset = true};
    if (!litryn_library_bank_asset(c->model->libraries, row->path, &asset))
    {
        row->stand_in = LITRYN_PUBLISHING_HINT_FILE_MISSING;
        missing.kind = LITRYN_PUBLISHING_DEPENDENCY_MISSING;
    }
    else if (row->pinned && memcmp(pin, asset.digest, 32))
    {
        row->stand_in = LITRYN_PUBLISHING_HINT_FILE_PIN;
        missing.kind = LITRYN_PUBLISHING_DEPENDENCY_PIN;
    }
    else if (asset.refusal != LITRYN_PUBLISHING_HINT_NONE)
    {
        row->stand_in = asset.refusal;
    }
    else
    {
        memcpy(row->digest, asset.digest, 32);
        return LITRYN_OK;
    }
    memset(row->digest, 0, sizeof(row->digest));
    const litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_DEPENDENCY,
                                               .hint = row->stand_in,
                                               .origin = origin,
                                               .left_out = origin};
    bool listed = false;
    const litryn_publishing_problem *found = c->standing.data;
    for (size_t k = 0; k < c->standing.length && !listed; ++k)
    {
        listed = found[k].hint == problem.hint && found[k].origin.start == origin.start &&
                 found[k].origin.source_entry == origin.source_entry;
    }
    if (!listed)
    {
        TRY(litryn_vector_append(&c->standing, &problem, 1));
    }
    if (row->stand_in == LITRYN_PUBLISHING_HINT_FILE_MISSING ||
        row->stand_in == LITRYN_PUBLISHING_HINT_FILE_PIN)
    {
        missing.path = row->path; /* Held in the graph's names. */
        TRY(litryn_publish_missing_add(&c->missing, &c->model->names.text, &missing));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_font_row_add(collector *c, const litryn_publishing_font *row)
{
    const litryn_publishing_font *rows = c->model->fonts.data;
    for (size_t i = 0; i < c->model->fonts.length; ++i)
    {
        if (rows[i].family_length == row->family_length &&
            !memcmp(rows[i].family, row->family, row->family_length) &&
            rows[i].weight == row->weight && rows[i].width == row->width &&
            rows[i].italic == row->italic)
        {
            return hinted(c, row->declaration, LITRYN_PUBLISHING_HINT_FONT_FORM);
        }
    }
    /* What its file's licence lets output carry, once the file is located. */
    litryn_publishing_font added = *row;
    litryn_library_asset file;
    if (!c->module && row->stand_in == LITRYN_PUBLISHING_HINT_NONE &&
        litryn_library_bank_asset(c->model->libraries, row->path, &file))
    {
        added.embedding = litryn_font_file_embedding(file.bytes, file.length, row->index);
    }
    return litryn_vector_append(&c->model->fonts, &added, 1);
}

litryn_result litryn_publish_font_declaration(collector *c, litryn_authored_handle h)
{
    const char *const names[] = {"*family", "file",       "font-weight", "italic",
                                 "sha256",  "font-width", "index"};
    litryn_authored_handle v[7];
    litryn_authored_origin located;
    TRY(litryn_publish_whole(c, h, &located));
    c->report.origin = located;
    TRY(litryn_publish_fields(c, h, names, 7, 2, v));
    litryn_publishing_font row = {.family = "", .path = ""};
    litryn_authored_node_info info;
    TRY(litryn_publish_kind(c, v[0], LITRYN_AUTHORED_STRING_LITERAL, &info));
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, c->model->allocator, 1, 1));
    bool valid = false;
    size_t copied = 0;
    litryn_result status = litryn_authored_decode_string(
        c->model->source, c->model->id, c->authored, v[0], &c->budget, &decoded, &copied, &valid);
    if (status == LITRYN_OK && valid && decoded.length && !memchr(decoded.data, 0, decoded.length))
    {
        status = held_name(c->model, decoded.data, decoded.length, &row.family);
        row.family_length = decoded.length;
    }
    else if (status == LITRYN_OK)
    {
        status = valid ? LITRYN_OK : malformed_value(c, v[0]);
        status =
            status == LITRYN_OK ? hinted(c, located, LITRYN_PUBLISHING_HINT_FONT_FORM) : status;
    }
    litryn_vector_destroy(&decoded);
    TRY(status);
    if (litryn_authored_handle_is_valid(v[2]))
    {
        /* A whole number from 100 to 900 (LANGUAGE "Fonts"), refused at the value; text's
         * `font-weight` (1 to 1000) reaches others only on a variable face's axis. */
        litryn_quantity_evaluation q;
        TRY(litryn_publish_evaluate_field(c, v[2], &q));
        const litryn_quantity_rational *w = &q.value.as.scalar;
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            w->negative || w->denominator != 1 || w->numerator < 100 || w->numerator > 900)
        {
            litryn_authored_origin value;
            TRY(litryn_publish_whole(c, v[2], &value));
            return hinted(c, value, LITRYN_PUBLISHING_HINT_FONT_WEIGHT);
        }
        row.weight = (unsigned)w->numerator;
    }
    if (litryn_authored_handle_is_valid(v[5]))
    {
        /* A Ratio, as `font-width` (LANGUAGE §6). */
        litryn_quantity_evaluation q;
        TRY(litryn_publish_evaluate_field(c, v[5], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED ||
            !litryn_content_font_width(q.value, &row.width))
        {
            return hinted(c, located, LITRYN_PUBLISHING_HINT_FONT_FORM);
        }
    }
    if (litryn_authored_handle_is_valid(v[3]))
    {
        char italic[16] = {0};
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, v[3], &spelled));
        if (spelled.length < sizeof(italic))
        {
            TRY(litryn_authored_result_copy_origin(c->authored, &spelled, c->model->id,
                                                   c->model->source, italic));
        }
        row.italic = !strcmp(italic, "true");
        if (!row.italic && strcmp(italic, "false"))
        {
            return hinted(c, located, LITRYN_PUBLISHING_HINT_FONT_FORM);
        }
    }
    litryn_authored_origin index = located;
    if (litryn_authored_handle_is_valid(v[6]))
    {
        /* Which face of a collection: a whole number from 0 (LANGUAGE "Fonts"), at the value. */
        litryn_quantity_evaluation q;
        TRY(litryn_publish_evaluate_field(c, v[6], &q));
        TRY(litryn_publish_whole(c, v[6], &index));
        const litryn_quantity_rational *n = &q.value.as.scalar;
        if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_SCALAR ||
            n->negative || n->denominator != 1 || n->numerator > 65535)
        {
            return hinted(c, index, LITRYN_PUBLISHING_HINT_FONT_INDEX);
        }
        row.index = (litryn_u32)n->numerator;
    }
    row.pinned = litryn_authored_handle_is_valid(v[4]);
    if (row.pinned)
    {
        TRY(litryn_publish_resource_identity(c, v[4], row.digest));
    }
    TRY(located_path(c, v[1], litryn_font_path_valid, located, LITRYN_PUBLISHING_HINT_FONT_PATH,
                     &row.path));
    if (!c->module)
    {
        unsigned char pin[32];
        memcpy(pin, row.digest, sizeof(pin));
        TRY(litryn_publish_font_file(c, &row, pin, located));
        /* The file holds the face it names: a collection's index below its count, a single face's
         * file only 0. A file that is no font at all is held refused by its host (3028). */
        litryn_library_asset file;
        if (row.stand_in == LITRYN_PUBLISHING_HINT_NONE &&
            litryn_library_bank_asset(c->model->libraries, row.path, &file))
        {
            const size_t faces = litryn_font_file_face_count(file.bytes, file.length);
            if (faces && row.index >= faces)
            {
                return hinted(c, index, LITRYN_PUBLISHING_HINT_FONT_INDEX);
            }
        }
    }
    TRY(litryn_publish_declaration_origins(c, h, &row.whole, &row.declaration));
    return litryn_publish_font_row_add(c, &row);
}

/* A single-segment command name, or false for anything prose may still call. */
litryn_result litryn_publish_simple_name(collector *c, litryn_authored_handle h, const char **out,
                                         bool *simple)
{
    litryn_authored_name n;
    size_t count;
    litryn_authored_origin o;
    *simple = false;
    TRY(litryn_authored_result_name(c->authored, h, &n));
    TRY(litryn_authored_result_name_segment_count(c->authored, n, &count));
    if (count != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(c->authored, n, 0, &o));
    if (!o.length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_held_segments(c, n, 1, out));
    *simple = true;
    return LITRYN_OK;
}

/* Refuses what stands at the root and declares nothing, from the node and its bytes alone. A
 * paragraph is judged by its first child: a command or group opening it speaks for the line, a
 * built-in one by its place (litryn_command_root). */
litryn_result litryn_publish_root_content(collector *c, litryn_authored_handle h,
                                          const litryn_authored_node_info *n)
{
    litryn_authored_handle opens = h;
    litryn_authored_node_info shown = *n;
    if (n->kind == LITRYN_AUTHORED_PARAGRAPH && n->child_count)
    {
        TRY(litryn_authored_result_child(c->authored, h, 0, &opens));
        TRY(node(c, opens, &shown));
    }
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, opens, &at));
    unsigned char bytes[LITRYN_COMMAND_CALL_BYTES];
    litryn_authored_origin called = at;
    called.length = at.length < sizeof(bytes) ? at.length : sizeof(bytes);
    TRY(litryn_authored_result_copy_origin(c->authored, &called, c->model->id, c->model->source,
                                           bytes));
    const litryn_built_in_command *command = litryn_command_called(bytes, called.length);
    if (command && !((unsigned)command->stands & litryn_command_root().stands))
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_COMMAND_PLACE);
    }
    TRY(litryn_publish_whole(c, h, &at));
    return hinted(c, at,
                  shown.kind == LITRYN_AUTHORED_TEXT      ? LITRYN_PUBLISHING_HINT_ROOT_TEXT
                  : shown.kind == LITRYN_AUTHORED_CONTENT ? LITRYN_PUBLISHING_HINT_ROOT_CONTENT
                  : shown.kind == LITRYN_AUTHORED_LUA     ? LITRYN_PUBLISHING_HINT_ROOT_SETUP
                                                          : LITRYN_PUBLISHING_HINT_ROOT_CALL);
}

/* One string of the document's identity, decoded and appended to the model's identity bytes. */
static litryn_result identity_string(collector *c, litryn_authored_handle h)
{
    litryn_authored_node_info info;
    TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_STRING_LITERAL, &info));
    bool valid = false;
    size_t copied = 0;
    TRY(litryn_authored_decode_string(c->model->source, c->model->id, c->authored, h, &c->budget,
                                      &c->model->identity, &copied, &valid));
    TRY(valid ? LITRYN_OK : malformed_value(c, h));
    return valid ? LITRYN_OK
                 : litryn_publish_refuse_at(c, LITRYN_PUBLISHING_UNSUPPORTED, h,
                                            LITRYN_PUBLISHING_HINT_VALUE_FORM);
}

/* \\document(title:, author:, description:) take a string, `keywords:` a list of them, joined with
 * ", " (LANGUAGE §7: the document's identity is part of its output). */
static litryn_result identity_field(collector *c, const char *field, litryn_authored_handle value)
{
    static const char *const names[4] = {"title", "author", "description", "keywords"};
    size_t k = 0;
    while (k < 4 && strcmp(names[k], field))
    {
        ++k;
    }
    litryn_publishing *m = c->model;
    if (m->identity_length[k])
    {
        return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
    }
    m->identity_at[k] = m->identity.length;
    TRY(litryn_publish_whole(c, value, &m->identity_origin[k]));
    if (k < 3)
    {
        TRY(identity_string(c, value));
    }
    else
    {
        litryn_authored_list list;
        TRY(litryn_publish_list(c, value, &list));
        bool any = false;
        for (size_t i = 0; i < list.count; ++i)
        {
            litryn_authored_entry item = {0};
            TRY(litryn_authored_list_item(c->authored, &list, i, &item.target));
            if (omitted(c, item.target))
            {
                continue; /* Left out: as if not written. */
            }
            if (any)
            {
                TRY(litryn_vector_append(&m->identity, ", ", 2));
            }
            any = true;
            TRY(identity_string(c, item.target));
        }
    }
    m->identity_length[k] = m->identity.length - m->identity_at[k];
    return LITRYN_OK;
}

/* \\document(date: "2026-12-14") (LANGUAGE "\\today"): what \\today prints. */
static litryn_result document_date(collector *c, litryn_authored_handle value)
{
    litryn_publishing *m = c->model;
    if (m->date)
    {
        return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
    }
    litryn_authored_node_info info;
    TRY(litryn_publish_kind(c, value, LITRYN_AUTHORED_STRING_LITERAL, &info));
    litryn_vector spelled;
    TRY(litryn_vector_init(&spelled, m->allocator, 1, 1));
    bool valid = false;
    size_t copied = 0;
    const litryn_result decoded = litryn_authored_decode_string(
        m->source, m->id, c->authored, value, &c->budget, &spelled, &copied, &valid);
    m->date = decoded == LITRYN_OK && valid ? litryn_date_read(spelled.data, spelled.length) : 0;
    litryn_vector_destroy(&spelled);
    TRY(decoded);
    return m->date ? LITRYN_OK
                   : litryn_publish_refuse_at(c, LITRYN_PUBLISHING_UNSUPPORTED, value,
                                              LITRYN_PUBLISHING_HINT_DATE_FORM);
}

static litryn_result cmyk_profile(collector *c, litryn_authored_handle value);

/* `\\document(hyphenate-exceptions: (en-gb: ["tide-way", "harbour-master"]))` (LANGUAGE §6):
 * each language's words, a hyphen wherever each may break and nowhere else. Kept canonical for
 * the layout: each language that lists words, then its words, each NUL-terminated, the list
 * ended by an empty one. A word is letters (any scalar but a space, a hyphen, punctuation of the
 * ASCII range or a control) with single hyphens between them, listed once in its language
 * (3260). */
static litryn_result hyphenate_exceptions(collector *c, litryn_authored_handle value)
{
    litryn_publishing *m = c->model;
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, value, &at));
    if (m->hyphenate_exceptions_origin.length)
    {
        c->report.origin = at;
        return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
    }
    m->hyphenate_exceptions_origin = at;
    litryn_authored_node_info record;
    TRY(node(c, value, &record));
    if (record.kind != LITRYN_AUTHORED_RECORD || record.issue_count)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_EXCEPTIONS);
    }
    litryn_vector *out = &m->hyphenate_exceptions;
    for (size_t i = 0; i < record.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, value, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_handle list;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &list));
        const char *language = "";
        TRY(litryn_publish_name(c, e.target, &language));
        litryn_authored_node_info written;
        TRY(node(c, list, &written));
        TRY(litryn_publish_whole(c, list, &at));
        litryn_authored_list words;
        TRY(litryn_authored_list_read(c->authored, list, &words));
        if (!language[0] || (!words.bare && written.issue_count))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_EXCEPTIONS);
        }
        /* A language written twice is one record field written twice: the record refuses it. */
        TRY(litryn_vector_append(out, language, strlen(language) + 1));
        const size_t first = out->length;
        for (size_t k = 0; k < words.count; ++k)
        {
            litryn_authored_entry item = {0};
            TRY(litryn_authored_list_item(c->authored, &words, k, &item.target));
            if (omitted(c, item.target))
            {
                continue; /* Left out: as if not written. */
            }
            TRY(litryn_publish_whole(c, item.target, &at));
            litryn_authored_node_info n;
            TRY(node(c, item.target, &n));
            if (n.kind != LITRYN_AUTHORED_STRING_LITERAL || n.issue_count)
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_EXCEPTIONS);
            }
            const size_t start = out->length;
            size_t copied = 0;
            bool valid = false;
            TRY(litryn_authored_decode_string(m->source, m->id, c->authored, item.target,
                                              &c->budget, out, &copied, &valid));
            if (!valid)
            {
                TRY(malformed_value(c, item.target));
            }
            const unsigned char *word = (const unsigned char *)out->data + start;
            const size_t length = out->length - start;
            for (size_t b = 0; valid && b < length; ++b)
            {
                const unsigned char x = word[b];
                const bool hyphen = x == '-';
                valid = x > 0x20 && x != 0x7f &&
                        (x >= 0x80 || hyphen || x == '\'' ||
                         ((x | 0x20) >= 'a' && (x | 0x20) <= 'z')) &&
                        (!hyphen || (b && b + 1 < length && word[b - 1] != '-'));
            }
            valid = valid && length;
            /* Listed once in its language. */
            for (size_t w = first; valid && w < start;)
            {
                const size_t was = strlen((const char *)out->data + w);
                valid = was != length || memcmp((const char *)out->data + w, word, length);
                w += was + 1;
            }
            if (!valid)
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_HYPHENATE_EXCEPTIONS);
            }
            TRY(litryn_vector_append(out, "", 1));
        }
        TRY(litryn_vector_append(out, "", 1));
    }
    return LITRYN_OK;
}

/* The baseline grid (LANGUAGE §4): its increment a positive absolute length, its start a
 * nonnegative one, either a shared value's name, read once the shared values are known. */
litryn_result litryn_publish_baseline_grid(collector *c, bool start, litryn_authored_handle value)
{
    litryn_publishing *m = c->model;
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, value, &at));
    litryn_quantity q = {0};
    TRY(litryn_publish_quantity(c, value, &q));
    if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
        q.as.length.em.numerator || (!start && !q.as.length.absolute.numerator))
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_BASELINE_GRID);
    }
    m->baseline_grid_origin[start] = at;
    *(start ? &m->baseline_grid_start : &m->baseline_grid) = q.as.length;
    return LITRYN_OK;
}

/* \\document(layers: [...]): the `count` entries of `list`, bottom first, each a name written
 * once (LANGUAGE §7), with each layer's flag of whether it is non-printing, unset. A name written
 * again is the problem at its second place. */
static litryn_result document_layers(collector *c, const litryn_authored_list *list)
{
    litryn_publishing *m = c->model;
    const size_t count = list->count;
    /* A node records its layer in an `unsigned`, the default's marker apart. */
    if (count >= LITRYN_PUBLISHING_LAYER_DEFAULT)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_reserve_exact(&m->document_layers, count));
    TRY(litryn_vector_reserve_exact(&m->layer_names, count));
    TRY(litryn_vector_reserve_exact(&m->non_printing, count));
    for (size_t k = 0; k < count; ++k)
    {
        litryn_authored_entry item = {0};
        TRY(litryn_authored_list_item(c->authored, list, k, &item.target));
        if (omitted(c, item.target))
        {
            continue; /* Left out: as if not written. */
        }
        const char *named = "";
        TRY(litryn_publish_symbol(c, item.target, &named));
        const layer_name row = {.name = named, .index = m->document_layers.length};
        const bool printing = false;
        TRY(litryn_vector_append(&m->document_layers, &named, 1));
        TRY(litryn_vector_append(&m->layer_names, &row, 1));
        TRY(litryn_vector_append(&m->non_printing, &printing, 1));
    }
    layer_name *sorted = m->layer_names.data;
    if (m->layer_names.length > 1)
    {
        qsort(sorted, m->layer_names.length, sizeof(*sorted), litryn_publish_layer_name_order);
    }
    /* The first layer, in written order, whose name an earlier one has. */
    size_t again = SIZE_MAX;
    for (size_t k = 1; k < m->layer_names.length; ++k)
    {
        if (!strcmp(sorted[k - 1].name, sorted[k].name) && sorted[k].index < again)
        {
            again = sorted[k].index;
        }
    }
    if (again == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0, layer = 0; k < count; ++k)
    {
        litryn_authored_entry item = {0};
        TRY(litryn_authored_list_item(c->authored, list, k, &item.target));
        if (!omitted(c, item.target) && layer++ == again)
        {
            TRY(litryn_publish_whole(c, item.target, &c->report.origin));
            break;
        }
    }
    return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_LAYERS);
}

/* What the `\\document` call `document` says. */
static litryn_result document_configuration(collector *c, litryn_authored_handle document,
                                            size_t once)
{
    (void)once;
    litryn_publishing *m = c->model;
    if (omitted(c, document))
    {
        return LITRYN_OK; /* Left out: the document's defaults hold. */
    }
    /* No option is written yet, whatever a reading before found that left some of it out. */
    memset(m->identity_length, 0, sizeof(m->identity_length));
    m->date = 0;
    m->reading_order = litryn_authored_handle_null();
    m->document_numbering = (litryn_publishing_numbering){0};
    m->cmyk_profile_origin = m->hyphenate_exceptions_origin = (litryn_authored_origin){0};
    c->document_note_rule = c->document_note_space = litryn_authored_handle_null();
    c->document_grid[0] = c->document_grid[1] = litryn_authored_handle_null();
    litryn_authored_configuration_info info;
    TRY(litryn_authored_result_configuration(c->authored, litryn_authored_result_root(c->authored),
                                             &info));
    if (!info.structurally_valid)
    {
        /* Its arguments' problems lowering found, on the call or inside them: each the problem of
         * its option, which is left out; one left out already reads as not written. */
        bool standing = true;
        litryn_authored_node_info call;
        TRY(node(c, document, &call));
        for (size_t i = 0; standing && i < call.issue_count; ++i)
        {
            litryn_authored_issue issue;
            TRY(litryn_authored_result_issue(c->authored, document, i, &issue));
            bool held = false;
            for (size_t k = 0; issue.has_origin && !held && k < call.entry_count; ++k)
            {
                litryn_authored_entry e;
                litryn_authored_origin argument;
                TRY(litryn_authored_result_entry(c->authored, document, k, &e));
                TRY(litryn_publish_whole(c, e.target, &argument));
                held = omitted(c, e.target) && litryn_authored_origin_holds(argument, issue.origin);
            }
            if (!held)
            {
                standing = false;
                if (issue.has_origin)
                {
                    /* Lowering's problem, or syntax's, which names it already at its bytes. */
                    c->report.origin = issue.origin;
                    return refuse(c, LITRYN_PUBLISHING_STRUCTURE,
                                  issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING
                                      ? litryn_publishing_lowering_hint(issue.code)
                                      : LITRYN_PUBLISHING_HINT_NONE);
                }
            }
        }
        for (size_t i = 0; standing && i < call.entry_count; ++i)
        {
            litryn_authored_entry e;
            litryn_authored_node_info argument;
            TRY(litryn_authored_result_entry(c->authored, document, i, &e));
            TRY(node(c, e.target, &argument));
            if (!omitted(c, e.target) &&
                (argument.flags &
                 (LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)))
            {
                TRY(litryn_publish_whole(c, e.target, &c->report.origin));
                c->report.hint = LITRYN_PUBLISHING_HINT_NONE;
                TRY(litryn_publish_lowering_issue_at(c, e.target));
                return refuse(c, LITRYN_PUBLISHING_STRUCTURE, c->report.hint);
            }
        }
        if (!standing)
        {
            return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
        }
    }
    m->configuration = document;
    litryn_authored_handle handles[10];
    for (size_t i = 0; i < 10; ++i)
    {
        handles[i] = litryn_authored_handle_null();
    }
    litryn_authored_handle default_layer = litryn_authored_handle_null();
    litryn_authored_handle document_base = litryn_authored_handle_null();
    litryn_authored_handle non_printing = litryn_authored_handle_null();
    litryn_authored_handle slug = litryn_authored_handle_null();
    litryn_authored_handle paper_color = litryn_authored_handle_null();
    litryn_authored_origin layers_option = {0};
    {
        TRY(litryn_publish_declaration_origins(c, document, &m->document_record,
                                               &m->document_whole));
    }
    litryn_authored_node_info n;
    TRY(node(c, document, &n));
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, document, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_handle value;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &value));
        const char *field_name = "";
        TRY(litryn_publish_name(c, e.target, &field_name));
        TRY(litryn_publish_whole(c, e.target, &c->report.origin));
        if (!strcmp(field_name, "reading-order"))
        {
            if (litryn_authored_handle_is_valid(m->reading_order))
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
            m->reading_order = value;
        }
        else if (!strcmp(field_name, "layers"))
        {
            /* Their order, bottom first (LANGUAGE §7), as many as it lists. */
            layers_option = c->report.origin;
            litryn_authored_node_info written;
            TRY(node(c, value, &written));
            litryn_authored_list list;
            TRY(litryn_authored_list_read(c->authored, value, &list));
            if ((!list.bare && written.issue_count) || !list.count || m->document_layers.length)
            {
                return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_LAYERS);
            }
            TRY(document_layers(c, &list));
        }
        else if (!strcmp(field_name, "default-layer"))
        {
            default_layer = value;
        }
        else if (!strcmp(field_name, "slug") || !strcmp(field_name, "paper-color"))
        {
            litryn_authored_handle *held = field_name[0] == 's' ? &slug : &paper_color;
            if (litryn_authored_handle_is_valid(*held))
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
            *held = value;
        }
        else if (!strcmp(field_name, "non-printing"))
        {
            if (litryn_authored_handle_is_valid(non_printing))
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
            non_printing = value;
        }
        else if (!strcmp(field_name, "title") || !strcmp(field_name, "author") ||
                 !strcmp(field_name, "description") || !strcmp(field_name, "keywords"))
        {
            TRY(identity_field(c, field_name, value));
        }
        else if (!strcmp(field_name, "cmyk-profile"))
        {
            TRY(cmyk_profile(c, value));
        }
        else if (!strcmp(field_name, "date"))
        {
            TRY(document_date(c, value));
        }
        else if (!strcmp(field_name, "hyphenate-exceptions"))
        {
            TRY(hyphenate_exceptions(c, value));
        }
        else if (!strcmp(field_name, "footnote-rule") || !strcmp(field_name, "footnote-space"))
        {
            litryn_authored_handle *held =
                field_name[9] == 'r' ? &c->document_note_rule : &c->document_note_space;
            if (litryn_authored_handle_is_valid(*held))
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
            *held = value; /* Read once the shared values are known. */
        }
        else if (!strcmp(field_name, "baseline-grid") || !strcmp(field_name, "baseline-grid-start"))
        {
            litryn_authored_handle *held =
                &c->document_grid[!strcmp(field_name, "baseline-grid-start")];
            if (litryn_authored_handle_is_valid(*held))
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
            *held = value; /* Read once the shared values are known. */
        }
        else if (!strcmp(field_name, "numbering"))
        {
            if (m->document_numbering.origin.length)
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
            TRY(litryn_publish_numbering_value(c, value, &m->document_numbering));
        }
        else if (!strcmp(field_name, "binding") || !strcmp(field_name, "first-page"))
        {
            /* With a binding pages have sides: page 1 on `first-page`, right by default. */
            const char *named = "";
            litryn_authored_node_info v;
            TRY(node(c, value, &v));
            if (v.kind == LITRYN_AUTHORED_SYMBOL)
            {
                TRY(litryn_publish_name(c, value, &named));
            }
            bool none = false;
            TRY(litryn_publish_none_value(c, value, &none));
            named = none ? "none" : named;
            const bool binding = !strcmp(field_name, "binding");
            if (binding &&
                (!strcmp(named, "none") || !strcmp(named, "left") || !strcmp(named, "right")))
            {
                m->binding = !strcmp(named, "left") ? 1u : !strcmp(named, "right") ? 2u : 0u;
            }
            else if (!binding && (!strcmp(named, "left") || !strcmp(named, "right")))
            {
                m->first_page_left = !strcmp(named, "left");
            }
            else
            {
                litryn_authored_origin spelled;
                TRY(litryn_publish_whole(c, value, &spelled));
                return hinted(c, spelled, LITRYN_PUBLISHING_HINT_VALUE_KIND);
            }
        }
        else if (!strcmp(field_name, "style"))
        {
            /* The declared style the document's builds on, resolved once the styles are known. */
            TRY(litryn_publish_whole(c, value, &m->document_style_origin));
            document_base = value;
        }
        else
        {
            if (litryn_publishing_property_inherits(field_name))
            {
                continue; /* The document style's (litryn_publish_style_row). */
            }
            static const char *const producer[] = {"size",   "width",   "height", "margin",
                                                   "bleed",  "columns", "gutter", "decorations",
                                                   "header", "footer"};
            size_t k = 0;
            while (k < 10 && strcmp(field_name, producer[k]))
            {
                ++k;
            }
            if (k == 10)
            {
                return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION);
            }
            if (!litryn_authored_handle_is_valid(handles[k]))
            {
                handles[k] = value;
            }
            else
            {
                return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
            }
        }
    }
    c->document_base = document_base; /* Its style is the last one (litryn_publish_finish_graph). */
    /* With layers, the default is required and is one of them; without, there is none. */
    if (m->document_layers.length || litryn_authored_handle_is_valid(default_layer))
    {
        if (!litryn_authored_handle_is_valid(default_layer))
        {
            /* Layers without their default are left out, as an option in error. */
            return hinted(c, layers_option, LITRYN_PUBLISHING_HINT_LAYERS);
        }
        TRY(litryn_publish_whole(c, default_layer, &c->report.origin));
        const char *named = "";
        TRY(litryn_publish_symbol(c, default_layer, &named));
        m->default_layer = litryn_publish_document_layer(m, named);
        if (m->default_layer == m->document_layers.length)
        {
            return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_LAYERS);
        }
    }
    /* Non-printing layers are declared ones, each once (LANGUAGE §7, §12). */
    if (litryn_authored_handle_is_valid(non_printing))
    {
        TRY(litryn_publish_field_binding(c, document, "non-printing", &m->non_printing_origin,
                                         &m->non_printing_binding));
        c->report.origin = m->non_printing_origin;
        litryn_authored_list list;
        TRY(litryn_authored_list_read(c->authored, non_printing, &list));
        if (!m->document_layers.length)
        {
            return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_LAYERS);
        }
        bool *flags = m->non_printing.data;
        for (size_t k = 0; k < list.count; ++k)
        {
            litryn_authored_entry item = {0};
            TRY(litryn_authored_list_item(c->authored, &list, k, &item.target));
            if (omitted(c, item.target))
            {
                continue; /* Left out: as if not written. */
            }
            TRY(litryn_publish_whole(c, item.target, &c->report.origin));
            const char *named = "";
            TRY(litryn_publish_symbol(c, item.target, &named));
            const size_t layer = litryn_publish_document_layer(m, named);
            if (layer == m->document_layers.length || flags[layer])
            {
                return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_LAYERS);
            }
            flags[layer] = true;
        }
    }
    /* Defaults for every page producer: what a paginate or page does not say, it takes here. */
    litryn_publishing_sequence *d = &c->producer_defaults;
    litryn_authored_origin size_spelled = {0};
    TRY(litryn_publish_paper(c, handles[0], handles[1], handles[2],
                             &d->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                             &d->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT], &size_spelled));
    m->document_width = d->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
    m->document_height = d->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
    if (litryn_authored_handle_is_valid(handles[3]))
    {
        litryn_authored_origin edges[4] = {{0}};
        bool record = false;
        TRY(litryn_publish_insets(c, handles[3], &m->document_margin, edges, &record));
    }
    if (litryn_authored_handle_is_valid(handles[4]))
    {
        litryn_authored_origin edges[4] = {{0}};
        bool record = false;
        TRY(litryn_publish_insets(c, handles[4], &m->document_bleed, edges, &record));
    }
    if (litryn_authored_handle_is_valid(slug))
    {
        litryn_authored_origin edges[4] = {{0}};
        bool record = false;
        TRY(litryn_publish_whole(c, slug, &m->slug_origin));
        TRY(litryn_publish_field_binding(c, document, "slug", &m->slug_origin, &m->slug_binding));
        TRY(litryn_publish_insets(c, slug, &m->document_slug, edges, &record));
    }
    c->paper_value = paper_color; /* Read once the shared values are known. */
    if (litryn_authored_handle_is_valid(paper_color))
    {
        TRY(litryn_publish_field_binding(c, document, "paper-color", &m->paper_origin,
                                         &m->paper_binding));
    }
    if (litryn_authored_handle_is_valid(handles[5]))
    {
        TRY(litryn_publish_integer(c, handles[5], LITRYN_PUBLISHING_COLUMNS_MAX, &d->columns));
        if (!d->columns)
        {
            /* At the document's value, not at each paginate taking it. */
            TRY(litryn_publish_whole(c, handles[5], &c->report.origin));
            return inadmissible(c);
        }
    }
    if (litryn_authored_handle_is_valid(handles[6]))
    {
        TRY(litryn_publish_length(c, handles[6], &d->lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER]));
    }
    c->document_decorations = handles[7];
    c->document_margin_texts[0] = handles[8];
    c->document_margin_texts[1] = handles[9];
    TRY(litryn_publish_margin_written(c, handles[8], false, &c->model->document_margins[0]));
    TRY(litryn_publish_margin_written(c, handles[9], true, &c->model->document_margins[1]));
    return LITRYN_OK;
}

litryn_result litryn_publish_root_configuration(collector *c)
{
    const litryn_authored_handle root = litryn_authored_result_root(c->authored);
    litryn_authored_configuration_info info;
    TRY(litryn_authored_result_configuration(c->authored, root, &info));
    if (!info.declaration_count)
    {
        return LITRYN_OK;
    }
    litryn_authored_reference ref;
    TRY(litryn_authored_result_reference(c->authored, root, 1, &ref));
    return litryn_publish_node_unit(c, document_configuration, ref.target, 0);
}

/* Where a text owner reads in page order (LANGUAGE §12): a paginate at its first page, a story
 * at its first frame (frames on one page in source order), an unplaced story after all pages and
 * unread. */
typedef struct reading_rank
{
    size_t page, frame, story;
} reading_rank;

static int reading_before(const void *a, const void *b)
{
    const reading_rank *x = a;
    const reading_rank *y = b;
    if (x->page != y->page)
    {
        return x->page < y->page ? -1 : 1;
    }
    if (x->frame != y->frame)
    {
        return x->frame < y->frame ? -1 : 1;
    }
    return x->story < y->story ? -1 : x->story > y->story;
}

static bool layer_non_printing(const litryn_publishing *m, unsigned layer)
{
    return m->document_layers.length && ((const bool *)m->non_printing.data)[layer_of(m, layer)];
}

/* Whether a story is set on a non-printing layer (LANGUAGE §12): a paginate's text by its
 * layer, a story's by its frames, which are all on printing layers or all on non-printing ones.
 * A frame of the other kind is a problem standing in, once per build (LANGUAGE "Problems and their
 * stand-ins"): the story is read as its first frame's (one story read partly in output is
 * pending). */
static litryn_result story_non_printing(collector *c, size_t at, bool *out)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_story *story = (const litryn_publishing_story *)m->stories.data + at;
    *out = false;
    if (story->sequence != SIZE_MAX)
    {
        const litryn_publishing_sequence *t =
            (const litryn_publishing_sequence *)m->sequences.data + story->sequence;
        *out = layer_non_printing(m, t->text_layer);
        return LITRYN_OK;
    }
    const litryn_publishing_node *nodes = m->nodes.data;
    bool first = true;
    for (size_t f = story->first_frame; f < litryn_publish_frame_count(m);)
    {
        const litryn_publishing_frame_view position = litryn_publishing_frame_at(m, f);
        const litryn_publishing_frame *frame = position.definition;
        f = position.next;
        if (frame->node >= m->nodes.length)
        {
            continue;
        }
        const bool here = layer_non_printing(m, nodes[frame->node].layer);
        if (!first && here != *out)
        {
            const litryn_publishing_problem problem = {
                .outcome = LITRYN_PUBLISHING_UNSUPPORTED,
                .hint = LITRYN_PUBLISHING_HINT_NON_PRINTING_THREAD,
                .origin = frame->own_origin,
                .left_out = frame->own_origin};
            bool listed = false;
            const litryn_publishing_problem *found = c->standing.data;
            for (size_t k = 0; k < c->standing.length && !listed; ++k)
            {
                listed = found[k].hint == problem.hint &&
                         litryn_authored_origin_same(found[k].origin, problem.origin);
            }
            return listed ? LITRYN_OK : litryn_vector_append(&c->standing, &problem, 1);
        }
        *out = here;
        first = false;
    }
    return LITRYN_OK;
}

/* The stories an index is built from, for its parts. */
typedef struct index_stories
{
    const collector *c;
    const litryn_semantic_story *order;
} index_stories;

/* The facts a text's chunks hold (litryn_semantic_request.parts), or for one without chunks the
 * last graph's index where no edit met it; the index reads any other. */
static litryn_result story_parts(void *user, size_t story, litryn_vector *parts, bool *held)
{
    const index_stories *x = user;
    const litryn_authored_handle body = x->order[story].body;
    const litryn_publishing_text_chunks *t = litryn_publish_text_chunks_of(x->c, body);
    size_t from = SIZE_MAX;
    if (!t)
    {
        TRY(litryn_publish_text_stands(x->c, body, story, &from));
    }
    *held = t || from != SIZE_MAX;
    if (from != SIZE_MAX)
    {
        return litryn_semantic_numbers_parts(x->c->derive->semantics, from, 0, SIZE_MAX, parts);
    }
    const size_t had = parts->length;
    const litryn_result r = t ? litryn_publish_read_parts(t, 0, SIZE_MAX, parts) : LITRYN_OK;
    for (size_t i = had; i < parts->length; ++i)
    {
        litryn_semantic_facts_hold(((const litryn_semantic_facts *const *)parts->data)[i]);
    }
    return r;
}

/* The chunks the stated edits made, over every text. */
static size_t chunks_made(const graph_builds *b)
{
    size_t made = 0;
    const text_change *changes = b->text_changes.data;
    for (size_t k = 0; k < b->text_changes.length; ++k)
    {
        made = litryn_stage_sum(made, changes[k].made);
    }
    return made;
}

/* The index of the stories in `order`, from the last graph's where the edits since are stated. */
static litryn_result build_index(collector *c, const litryn_semantic_story *order, size_t count)
{
    litryn_publishing *m = c->model;
    const graph_basis *d = c->derive;
    index_stories stories = {.c = c, .order = order};
    litryn_vector parts;
    litryn_vector splices;
    TRY(litryn_vector_init(&parts, m->allocator, sizeof(const litryn_semantic_facts *),
                           _Alignof(const litryn_semantic_facts *)));
    TRY(litryn_vector_init(&splices, m->allocator, sizeof(litryn_semantic_splice),
                           _Alignof(litryn_semantic_splice)));
    const bool spliced = d && d->semantics;
    litryn_result r = spliced ? litryn_vector_reserve(&parts, chunks_made(c->builds)) : LITRYN_OK;
    for (size_t s = 0; spliced && r == LITRYN_OK && s < count; ++s)
    {
        r = litryn_publish_part_splices(c, order[s].body, s, &parts, &splices);
    }
    const litryn_semantic_request q = {
        .from = {.source = m->source, .id = m->id, .authored = c->authored},
        .stories = order,
        .count = count,
        .names = {litryn_publishing_name_read, litryn_publishing_names_all, m},
        .elements = {litryn_publishing_element_declared, litryn_publishing_element_names, m},
        .parts = story_parts,
        .user = &stories,
        .last = spliced ? d->semantics : NULL,
        .spliced = spliced,
        .splices = splices.data,
        .splice_count = splices.length,
        .verify = d && d->verify};
    /* Nor is what the index reads noted: it is built again after every edit. */
    const bool noting = litryn_authored_reads_pause(c->authored);
    r = r == LITRYN_OK ? litryn_semantic_index_build(&m->semantics, &q) : r;
    litryn_authored_reads_resume(c->authored, noting, litryn_authored_handle_null(), 0);
    litryn_vector_destroy(&splices);
    litryn_vector_destroy(&parts);
    return r;
}

/* Stage 2: logical order is page order, with the stories `\\document(reading-order:)` lists
 * moved to the front in its order. */
static litryn_result order_semantics(collector *c, litryn_semantic_story *order, bool *ordered,
                                     reading_rank *ranks)
{
    litryn_publishing *m = c->model;
    litryn_publishing_story *stories = m->stories.data;
    const size_t count = m->stories.length;
    size_t used = 0;
    if (litryn_authored_handle_is_valid(m->reading_order))
    {
        litryn_authored_list listed;
        TRY(litryn_publish_list(c, m->reading_order, &listed));
        TRY(litryn_publish_whole(c, m->reading_order, &c->report.origin));
        for (size_t i = 0; i < listed.count; ++i)
        {
            litryn_authored_entry e = {0};
            const char *id = "";
            TRY(litryn_authored_list_item(c->authored, &listed, i, &e.target));
            if (omitted(c, e.target))
            {
                continue; /* Left out: as if not written. */
            }
            TRY(litryn_publish_symbol(c, e.target, &id));
            size_t at = 0;
            while (at < count && (stories[at].repeated || strcmp(stories[at].id, id)))
            {
                ++at;
            }
            if (at == count || ordered[at])
            {
                TRY(litryn_publish_past(
                    c, at == count
                           ? litryn_publish_refuse_at(c, LITRYN_PUBLISHING_REFERENCE, e.target,
                                                      LITRYN_PUBLISHING_HINT_STORY_UNKNOWN)
                           : litryn_publish_refuse_at(c, LITRYN_PUBLISHING_DUPLICATE, e.target,
                                                      LITRYN_PUBLISHING_HINT_ORDER_TWICE)));
                continue;
            }
            ordered[at] = true;
            order[used++].story = at;
        }
    }
    TRY(litryn_publish_stage(c, LITRYN_OK));
    const litryn_publishing_sequence *flows = m->sequences.data;
    size_t ranked = 0;
    for (size_t at = 0; at < count; ++at)
    {
        if (ordered[at])
        {
            continue;
        }
        reading_rank r = {.page = SIZE_MAX, .frame = 0, .story = at};
        if (stories[at].sequence != SIZE_MAX)
        {
            r.page = flows[stories[at].sequence].first_page;
        }
        else if (stories[at].first_frame != SIZE_MAX)
        {
            r.page = litryn_publishing_frame_at(m, stories[at].first_frame).page;
            r.frame = stories[at].first_frame + 1;
        }
        ranks[ranked++] = r;
    }
    if (ranked > 1)
    {
        qsort(ranks, ranked, sizeof(*ranks), reading_before);
    }
    for (size_t i = 0; i < ranked; ++i)
    {
        order[used++].story = ranks[i].story;
    }
    /* Every written text participates once. Placement decides reading
     * order. Repetition alone gives a text its own counters. */
    for (size_t i = 0; i < used; ++i)
    {
        const size_t at = order[i].story;
        litryn_publishing_story *text = stories + at;
        bool hidden = false;
        TRY(story_non_printing(c, at, &hidden));
        /* Explicit ordering changes rank only. An unplaced story still
         * contributes no headings, numbers or running heads. */
        text->outside_reading_order =
            hidden || (text->sequence == SIZE_MAX && text->first_frame == SIZE_MAX);
        order[i] = (litryn_semantic_story){.body = text->body,
                                           .story = at,
                                           .reading = !text->outside_reading_order,
                                           .repeated = text->repeated,
                                           .non_printing = hidden};
    }
    /* Styles' counter options, for the numbering of the elements they apply to. */
    m->semantics.styles.length = 0;
    const litryn_publishing_style *declared = m->styles.data;
    for (size_t i = 0; i < m->styles.length; ++i)
    {
        const litryn_publishing_style *t = declared + i;
        litryn_semantic_style counter = {.base = t->base,
                                         .command = !strcmp(t->for_command, "heading")    ? 1
                                                    : !strcmp(t->for_command, "figure")   ? 2
                                                    : !strcmp(t->for_command, "list")     ? 3
                                                    : !strcmp(t->for_command, "table")    ? 4
                                                    : !strcmp(t->for_command, "footnote") ? 5
                                                    : !strcmp(t->for_command, "endnote")  ? 6
                                                    : !strcmp(t->for_command, "equation") ? 7
                                                                                          : 0,
                                         .level = t->for_level,
                                         .numbered = !strcmp(t->for_kind, "numbered"),
                                         .numbering = t->numbering};
        TRY(litryn_semantic_index_hold(&m->semantics, t->id, strlen(t->id), &counter.id));
        TRY(litryn_semantic_index_hold(&m->semantics, t->numbering.format, t->numbering.length,
                                       &counter.numbering.format));
        TRY(litryn_semantic_index_hold(&m->semantics, t->for_kind,
                                       counter.command == 2 ? strlen(t->for_kind) : 0,
                                       &counter.kind));
        TRY(litryn_vector_append(&m->semantics.styles, &counter, 1));
    }
    return build_index(c, order, used);
}

/* The reading order of every source story, in storage sized to them (DEVELOPMENT "No artificial
 * limits"). */
litryn_result litryn_publish_build_semantics(collector *c)
{
    const size_t count = c->model->stories.length;
    const size_t each = sizeof(litryn_semantic_story) + sizeof(reading_rank) + sizeof(bool);
    if (count > SIZE_MAX / each)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t bytes = count * each;
    void *memory = NULL;
    if (bytes)
    {
        TRY(litryn_allocate(c->model->allocator, bytes, _Alignof(litryn_semantic_story), &memory));
        memset(memory, 0, bytes);
    }
    litryn_semantic_story *order = memory;
    reading_rank *ranks = memory ? (reading_rank *)(order + count) : NULL;
    bool *ordered = memory ? (bool *)(ranks + count) : NULL;
    const litryn_result r = order_semantics(c, order, ordered, ranks);
    if (memory)
    {
        litryn_deallocate(c->model->allocator, memory, bytes, _Alignof(litryn_semantic_story));
    }
    return r;
}

const litryn_semantic_index *litryn_publishing_semantics(const litryn_publishing *p)
{
    return p ? &p->semantics : NULL;
}

const litryn_tab_table *litryn_publishing_tab_lists(const litryn_publishing *p)
{
    return p ? &p->tab_lists : NULL;
}

const litryn_stop_table *litryn_publishing_stop_lists(const litryn_publishing *p)
{
    return p ? &p->stop_lists : NULL;
}

litryn_stop_table *litryn_publishing_stop_lists_grown(litryn_publishing *p)
{
    return p ? &p->stop_lists : NULL;
}

/* A page of a spread before it is read: its call, where it stands from the spread's origin and its
 * paper, so that each page knows the edges it shares with another (LANGUAGE §7). */
typedef struct spread_slot
{
    litryn_authored_handle page;
    litryn_quantity_length at[2], size[2];
    unsigned char spine;
} spread_slot;

/* Whether a and b, starts and extents on one axis, overlap by more than a point. */
static bool spans_overlap(litryn_quantity_length a, litryn_quantity_length a_size,
                          litryn_quantity_length b, litryn_quantity_length b_size)
{
    bool ok = true;
    const litryn_quantity_length a_end = litryn_publish_length_sum(a, a_size, false, &ok);
    const litryn_quantity_length b_end = litryn_publish_length_sum(b, b_size, false, &ok);
    return ok && litryn_publish_length_before(a, b_end) && litryn_publish_length_before(b, a_end);
}

/* The edges of `a` that meet `b` along a stretch, as spine bits (top 1, right 2, bottom 4,
 * left 8): in a free spread the pages that touch one another. */
static unsigned char spread_contact(const spread_slot *a, const spread_slot *b)
{
    bool ok = true;
    const litryn_quantity_length right =
        litryn_publish_length_sum(a->at[0], a->size[0], false, &ok);
    const litryn_quantity_length bottom =
        litryn_publish_length_sum(a->at[1], a->size[1], false, &ok);
    const litryn_quantity_length b_right =
        litryn_publish_length_sum(b->at[0], b->size[0], false, &ok);
    const litryn_quantity_length b_bottom =
        litryn_publish_length_sum(b->at[1], b->size[1], false, &ok);
    if (!ok)
    {
        return 0;
    }
    unsigned char bits = 0;
    if (spans_overlap(a->at[1], a->size[1], b->at[1], b->size[1]))
    {
        bits |= same_length(right, b->at[0]) ? 2u : 0u;
        bits |= same_length(a->at[0], b_right) ? 8u : 0u;
    }
    if (spans_overlap(a->at[0], a->size[0], b->at[0], b->size[0]))
    {
        bits |= same_length(bottom, b->at[1]) ? 4u : 0u;
        bits |= same_length(a->at[1], b_bottom) ? 1u : 0u;
    }
    return bits;
}

/* No bleed on the edges a page of a spread shares with another (LANGUAGE §7, §12). */
void litryn_publish_spine_bleed(unsigned char spine, litryn_quantity_length bleed[4])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    for (size_t k = 0; k < 4; ++k)
    {
        if (spine & (1u << k))
        {
            bleed[k] = zero;
        }
    }
}

/* One child of a spread's body: a page takes the next slot, beside or under the one before or at
 * its own `x` and `y` (`loose`); anything else is the spread's own art. */
static litryn_result spread_slot_of(collector *c, litryn_authored_handle child, bool loose,
                                    size_t axis, const litryn_publishing_sequence *flow,
                                    litryn_quantity_length *offset, litryn_vector *slots)
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_authored_node_info info;
    TRY(node(c, child, &info));
    const char *command = "";
    bool simple = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, child, &command, &simple));
    }
    if (!simple || strcmp(command, "page"))
    {
        return LITRYN_OK;
    }
    spread_slot slot = {.page = child, .at = {zero, zero}};
    const litryn_publishing_sequence *paper_from = flow ? flow : &c->producer_defaults;
    slot.size[0] = paper_from->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
    slot.size[1] = paper_from->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
    litryn_authored_handle sized[3];
    const char *const fields_named[] = {"size", "width", "height"};
    for (size_t k = 0; k < 3; ++k)
    {
        TRY(litryn_publish_field_value(c, child, fields_named[k], &sized[k]));
    }
    litryn_authored_origin spelled = {0};
    TRY(litryn_publish_paper(c, sized[0], sized[1], sized[2], &slot.size[0], &slot.size[1],
                             &spelled));
    if (loose)
    {
        const char *const axes[] = {"x", "y"};
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_authored_handle value;
            TRY(litryn_publish_field_value(c, child, axes[k], &value));
            if (litryn_authored_handle_is_valid(value))
            {
                TRY(litryn_publish_length(c, value, &slot.at[k]));
            }
        }
    }
    else
    {
        bool ok = true;
        slot.at[axis] = *offset;
        *offset = litryn_publish_length_sum(*offset, slot.size[axis], false, &ok);
        if (!ok)
        {
            return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
        }
    }
    return litryn_vector_append(slots, &slot, 1);
}

/* Each page of a spread with its place and paper, read before the pages are: in a row each beside
 * the one before, in a column under it, free at its own `x` and `y`; then the edges each shares.
 * In a paginate's text the body's lines are paragraphs of its children (tree_children). */
static litryn_result spread_slots(collector *c, litryn_authored_handle body, const char *arrange,
                                  const litryn_publishing_sequence *flow, litryn_vector *slots)
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const bool loose = !strcmp(arrange, "free");
    const size_t axis = !strcmp(arrange, "column") ? 1 : 0;
    litryn_quantity_length offset = zero;
    litryn_authored_node_info n;
    TRY(node(c, body, &n));
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(c->authored, body, i, &child));
        if (omitted(c, child))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, child, &info));
        for (size_t j = 0; info.kind == LITRYN_AUTHORED_PARAGRAPH && j < info.child_count; ++j)
        {
            litryn_authored_handle item;
            TRY(litryn_authored_result_child(c->authored, child, j, &item));
            TRY(spread_slot_of(c, item, loose, axis, flow, &offset, slots));
        }
        if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(spread_slot_of(c, child, loose, axis, flow, &offset, slots));
        }
    }
    spread_slot *rows = slots->data;
    const size_t count = slots->length;
    for (size_t i = 0; i < count; ++i)
    {
        if (!loose)
        {
            /* Beside or under its neighbours, which it meets whole. */
            rows[i].spine = (unsigned char)((i ? (axis ? 1u : 8u) : 0u) |
                                            (i + 1 < count ? (axis ? 4u : 2u) : 0u));
            continue;
        }
        for (size_t j = 0; j < count; ++j)
        {
            TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
            rows[i].spine |= j != i ? spread_contact(rows + i, rows + j) : 0u;
        }
    }
    return LITRYN_OK;
}

/* \\spread(arrange: row | column | free){pages and visuals} (LANGUAGE §7): two or more pages
 * shown together, each a page of its own in page order, and the spread's other children in spread
 * coordinates, painted over every page they reach: an artwork each page uses at minus its place.
 * In a paginate's text (`flow`, its index `index`) its pages are pages written there. */
litryn_result litryn_publish_spread_in(collector *c, litryn_authored_handle h,
                                       const litryn_publishing_sequence *flow, size_t index)
{
    litryn_publishing *m = c->model;
    const char *const names[] = {"arrange"};
    litryn_authored_handle v[1];
    const litryn_result read = litryn_publish_fields(c, h, names, 1, 0, v);
    TRY(read);
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    const char *arrange = "row";
    if (litryn_authored_handle_is_valid(v[0]))
    {
        TRY(litryn_publish_symbol(c, v[0], &arrange));
        if (strcmp(arrange, "row") && strcmp(arrange, "column") && strcmp(arrange, "free"))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, v[0], &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_SPREAD);
        }
    }
    litryn_authored_handle body;
    TRY(litryn_publish_declaration_body(c, h, &body));
    if (!litryn_authored_handle_is_valid(body))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SPREAD);
    }
    /* Its own children first, as an artwork; then its pages, each using it. */
    const char *id = NULL;
    TRY(litryn_publish_held_numbered(m, "@spread", ++c->spreads, &id));
    litryn_publishing_owner owner = {
        .id = "", .drawn = "", .kind = LITRYN_PUBLISHING_OWNER_ARTWORK, .sequence = SIZE_MAX};
    const litryn_result origins =
        litryn_publish_declaration_origins(c, h, &owner.whole, &owner.declaration);
    TRY(origins);
    TRY(litryn_publish_whole(c, body, &owner.body));
    const size_t art = m->owners.length;
    c->skip_pages = true;
    const litryn_result children = litryn_publish_tree_owner(c, owner, id, 0, body);
    c->skip_pages = false;
    TRY(children);
    const litryn_publishing_owner *made = (const litryn_publishing_owner *)m->owners.data + art;
    const bool painted = made->end > made->first;
    litryn_vector slots;
    TRY(litryn_vector_init(&slots, m->allocator, sizeof(spread_slot), _Alignof(spread_slot)));
    litryn_result r = spread_slots(c, body, arrange, flow, &slots);
    const spread_slot *rows = slots.data;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    for (size_t i = 0; r == LITRYN_OK && i < slots.length; ++i)
    {
        c->spread_use.active = painted;
        c->spread_use.artwork = id;
        c->spread_use.call = h;
        if (!litryn_publish_difference(zero, rows[i].at[0], &c->spread_use.at[0]) ||
            !litryn_publish_difference(zero, rows[i].at[1], &c->spread_use.at[1]))
        {
            r = refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            break;
        }
        c->spread_free = !strcmp(arrange, "free");
        c->spread_page.active = true;
        c->spread_page.spine = rows[i].spine;
        /* Written in a paginate's text, the text skips the whole spread. */
        c->spread_page.call = flow ? h : litryn_authored_handle_null();
        const size_t row = m->pages.length;
        r = litryn_publish_page_record(c, rows[i].page, flow, index);
        c->spread_use.active = false;
        c->spread_free = false;
        c->spread_page.active = false;
        if (r != LITRYN_OK)
        {
            break;
        }
        litryn_publishing_page *p = (litryn_publishing_page *)m->pages.data + row;
        p->in_spread = true;
        p->spread_at[0] = rows[i].at[0];
        p->spread_at[1] = rows[i].at[1];
        if (!i)
        {
            /* The page that starts it, on a left page with a binding (LANGUAGE §4 rule 3). */
            p->spread = spelled;
        }
    }
    const size_t pages = slots.length;
    litryn_vector_destroy(&slots);
    TRY(r);
    return pages >= 2 ? LITRYN_OK : hinted(c, spelled, LITRYN_PUBLISHING_HINT_SPREAD);
}

litryn_result litryn_publish_spread_declaration(collector *c, litryn_authored_handle h)
{
    return litryn_publish_spread_in(c, h, NULL, 0);
}

/* Whether bytes are a CMYK ICC profile: a header of 128 bytes whose size field is the file's, the
 * signature `acsp` and the data colour space `CMYK` (ICC.1:2010 7.2). Its tags are the reader's. */
static bool cmyk_profile_bytes(const unsigned char *bytes, size_t length)
{
    if (!bytes || length < 128)
    {
        return false;
    }
    const litryn_u64 size = (litryn_u64)bytes[0] << 24 | (litryn_u64)bytes[1] << 16 |
                            (litryn_u64)bytes[2] << 8 | bytes[3];
    return size == length && !memcmp(bytes + 36, "acsp", 4) && !memcmp(bytes + 16, "CMYK", 4);
}

/* `\\document(cmyk-profile: "file.icc")` (LANGUAGE §5): the CMYK colours' profile, a project
 * file located as a font is, whose bytes must be a CMYK ICC profile. */
static litryn_result cmyk_profile(collector *c, litryn_authored_handle value)
{
    litryn_publishing *m = c->model;
    if (m->cmyk_profile_origin.length)
    {
        return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_OPTION_TWICE);
    }
    TRY(litryn_publish_whole(c, value, &m->cmyk_profile_origin));
    const litryn_authored_origin at = m->cmyk_profile_origin;
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    if (n.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_PROFILE_PATH);
    }
    TRY(located_path(c, value, litryn_profile_path_valid, at, LITRYN_PUBLISHING_HINT_PROFILE_PATH,
                     &m->cmyk_profile));
    if (c->module)
    {
        return LITRYN_OK;
    }
    const unsigned char unpinned[32] = {0};
    TRY(resolve_located(c, m->cmyk_profile, false, unpinned, m->cmyk_profile_digest, at));
    litryn_library_asset asset;
    if (!litryn_library_bank_asset(m->libraries, m->cmyk_profile, &asset) ||
        !cmyk_profile_bytes(asset.bytes, asset.length))
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_PROFILE_FORM);
    }
    return LITRYN_OK;
}

/* What an included file may not hold, located in its own bytes. */
litryn_result litryn_publish_included_refusal(collector *c, litryn_authored_handle h,
                                              litryn_publishing_hint hint)
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    return hinted(c, spelled, hint);
}

bool litryn_publish_lua_declared(const litryn_publishing *m, bool numbers)
{
    for (size_t k = 0; k <= m->uses.length; ++k)
    {
        const litryn_command_manifest *manifest = litryn_publishing_commands(m, k);
        const size_t count = manifest ? litryn_command_manifest_count(manifest) : 0;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_command_manifest_entry entry;
            if (litryn_command_manifest_entry_at(manifest, i, &entry) == LITRYN_OK &&
                entry.has_body &&
                (!numbers ||
                 (entry.returns == LITRYN_COMMAND_RETURNS_VALUE &&
                  entry.result >= LITRYN_COMMAND_SCALAR && entry.result <= LITRYN_COMMAND_ANGLE)))
            {
                return true;
            }
        }
    }
    return false;
}

/* Whether `h` calls a command whose Lua returns a number, length, percentage or angle, the
 * document's or a library's by its qualified name; `*declaration` true for `\\command` and
 * `\\lua`, whose bodies hold Lua, and `\\artwork`, whose body the graph reads with its inputs. */
static litryn_result lua_number_call(collector *c, litryn_authored_handle h, bool *call,
                                     bool *declaration)
{
    *call = *declaration = false;
    const char *command = "";
    bool simple = false, qualified = false;
    TRY(litryn_publish_simple_name(c, h, &command, &simple));
    if (!simple)
    {
        TRY(litryn_publish_qualified_call(c, h, &command, &qualified));
    }
    *declaration = simple && (!strcmp(command, "command") || !strcmp(command, "lua") ||
                              !strcmp(command, "artwork"));
    if (*declaration || (!simple && !qualified))
    {
        return LITRYN_OK;
    }
    litryn_command_manifest_entry entry = {0};
    bool visual = false;
    TRY(litryn_publish_visual_entry(c, command, &entry, &visual));
    *call = entry.has_body && entry.returns == LITRYN_COMMAND_RETURNS_VALUE &&
            entry.result >= LITRYN_COMMAND_SCALAR && entry.result <= LITRYN_COMMAND_ANGLE;
    return LITRYN_OK;
}

/* Lua-valued calls read after the graph (LANGUAGE §9 "Results"): every call of a command whose Lua
 * returns a number, length, percentage or angle written in Content or a style, `\\format(size:
 * \\inset(1))`, a Lua command's argument, runs with the graph's (a miss as any is) and keeps its
 * value for the names typography and evaluation read (post_call). Its arguments are data no Lua
 * computes, as a field's call's are. Only where Lua may run, and only for a document or library
 * declaring such a command; a walk of every node, uncharged, since the graph's own readers have
 * charged what they read. */
litryn_result litryn_publish_lua_text_calls(collector *c)
{
    litryn_publishing *m = c->model;
    if (!c->lua || !litryn_publish_lua_declared(m, true))
    {
        return LITRYN_OK;
    }
    litryn_vector stack;
    TRY(litryn_vector_init(&stack, m->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_authored_handle root;
    litryn_result status = litryn_authored_result_root_content(c->authored, &root);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&stack, &root, 1);
    }
    while (status == LITRYN_OK && stack.length)
    {
        const litryn_authored_handle h =
            ((const litryn_authored_handle *)stack.data)[--stack.length];
        if (omitted(c, h))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info n;
        status = node(c, h, &n);
        if (status != LITRYN_OK)
        {
            break;
        }
        if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !n.issue_count)
        {
            bool call = false, declaration = false;
            status = lua_number_call(c, h, &call, &declaration);
            if (status != LITRYN_OK || declaration)
            {
                continue;
            }
            if (call)
            {
                litryn_publishing_lua_reading answer = {0};
                litryn_quantity_outcome outcome = LITRYN_QUANTITY_INVALID_VALUE;
                status = litryn_publish_whole(c, h, &answer.call);
                if (status == LITRYN_OK)
                {
                    status = litryn_publish_past(
                        c, litryn_publish_collector_call(c, h, &outcome, &answer.value,
                                                         &answer.contextual));
                }
                if (status == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED)
                {
                    status = litryn_vector_append(&m->lua_readings, &answer, 1);
                }
                continue; /* Its arguments are data, no call's. */
            }
        }
        /* Last first, so the walk meets them in source order: options, then the body. */
        for (size_t i = n.child_count; status == LITRYN_OK && i-- > 0;)
        {
            litryn_authored_handle child;
            status = litryn_authored_result_child(c->authored, h, i, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&stack, &child, 1);
            }
        }
        for (size_t i = n.entry_count; status == LITRYN_OK && i-- > 0;)
        {
            litryn_authored_entry e;
            status = litryn_authored_result_entry(c->authored, h, i, &e);
            if (status == LITRYN_OK && litryn_authored_handle_is_valid(e.target))
            {
                status = litryn_vector_append(&stack, &e.target, 1);
            }
        }
    }
    litryn_vector_destroy(&stack);
    return status;
}
