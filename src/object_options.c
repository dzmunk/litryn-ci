/* The options of an object written in text, changed as source edits (object_options.h). */
#include "object_options.h"
#include "source_length.h"

#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result try_result = (expression); \
        if (try_result != LITRYN_OK) \
        { \
            return try_result; \
        } \
    } while (0)

enum
{
    ADDED = 12, /* The most options the ones given take out or bring with them. */
    GIVEN = 24  /* The most given at once. */
};

/* One call and what changes on it. */
typedef struct changed_call
{
    litryn_authored_handle call;
    litryn_option_change changes[GIVEN + ADDED];
    size_t count;
} changed_call;

typedef struct object_reading
{
    const litryn_source *source;
    litryn_source_id id;
    litryn_u64 revision;
    const litryn_authored_result *authored;
} object_reading;

static bool is(const litryn_option_change *change, const char *value)
{
    return change->length == strlen(value) && !memcmp(change->spelling, value, change->length);
}

static const litryn_option_change *change_of(const changed_call *c, const char *name)
{
    for (size_t k = 0; k < c->count; ++k)
    {
        if (!c->changes[k].part && !strcmp(c->changes[k].name, name))
        {
            return &c->changes[k];
        }
    }
    return NULL;
}

/* Whether the spelling is one value: nothing in it ends the list it goes in, starts another
 * option or comments out what follows. */
static bool one_value(const unsigned char *s, size_t length)
{
    size_t depth = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = s[i];
        if (c == '"')
        {
            for (++i; i < length && s[i] != '"'; ++i)
            {
                i += s[i] == '\\';
            }
            if (i >= length)
            {
                return false;
            }
        }
        else if (c == '(' || c == '[' || c == '{')
        {
            ++depth;
        }
        else if (c == ')' || c == ']' || c == '}')
        {
            if (!depth--)
            {
                return false;
            }
        }
        else if (c < 0x20 || (c == ',' && !depth) ||
                 (c == '-' && i + 1 < length && s[i + 1] == '-'))
        {
            return false;
        }
    }
    return !depth;
}

static litryn_result written(const object_reading *r, litryn_authored_handle call, const char *name,
                             bool *out)
{
    litryn_authored_handle value;
    TRY(litryn_semantic_option_value(r->source, r->id, r->authored, call, name, &value));
    *out = litryn_authored_handle_is_valid(value);
    return LITRYN_OK;
}

/* `name` taken out of `c` where it is written and the changes do not name it. */
static litryn_result take_out(const object_reading *r, changed_call *c, const char *name)
{
    bool there = false;
    TRY(change_of(c, name) ? LITRYN_OK : written(r, c->call, name, &there));
    if (there)
    {
        c->changes[c->count++] = (litryn_option_change){.name = name};
    }
    return LITRYN_OK;
}

/* What a new anchor does not read goes, and an anchor or alignment that is the object's without
 * one goes too. */
static litryn_result anchored(const object_reading *r, changed_call *c, bool figure,
                              const litryn_object_shown *shown)
{
    const bool free = shown->free;
    const char *const align = shown->align ? shown->align : "center";
    const char *const own = figure ? "above" : "inline";
    const litryn_option_change *const anchor = change_of(c, "anchor");
    if (anchor)
    {
        const bool in_line = !figure && (!anchor->length || is(anchor, own));
        const bool apart = (figure && !anchor->length) || is(anchor, "above") ||
                           is(anchor, "top") || is(anchor, "bottom");
        const bool stays_free = is(anchor, "free");
        TRY(apart ? LITRYN_OK : take_out(r, c, "align"));
        TRY(apart ? LITRYN_OK : take_out(r, c, "span"));
        TRY(!free || stays_free ? LITRYN_OK : take_out(r, c, "x"));
        TRY(!free || stays_free ? LITRYN_OK : take_out(r, c, "y"));
        TRY(in_line ? take_out(r, c, "wrap") : LITRYN_OK);
    }
    for (size_t k = 0; k < c->count; ++k)
    {
        litryn_option_change *const change = &c->changes[k];
        if ((!strcmp(change->name, "anchor") && is(change, own)) ||
            (!strcmp(change->name, "align") && is(change, align)))
        {
            change->spelling = NULL;
            change->length = 0;
        }
    }
    return LITRYN_OK;
}

/* A line starts at an object or at a place, and one given stands where the other stood. */
static litryn_result started(const object_reading *r, changed_call *c)
{
    const litryn_option_change *const from = change_of(c, "from");
    const litryn_option_change *const x = change_of(c, "x");
    const litryn_option_change *const y = change_of(c, "y");
    if (from && from->length)
    {
        bool placed = false;
        TRY(x ? LITRYN_OK : written(r, c->call, "x", &placed));
        c->changes[from - c->changes].instead = placed ? "x" : NULL;
        TRY(placed || y ? LITRYN_OK : written(r, c->call, "y", &placed));
        c->changes[from - c->changes].instead = placed && !from->instead ? "y" : from->instead;
        return from->instead && !strcmp(from->instead, "x") ? take_out(r, c, "y") : LITRYN_OK;
    }
    bool tied = false;
    TRY(!from && ((x && x->length) || (y && y->length)) ? written(r, c->call, "from", &tied)
                                                        : LITRYN_OK);
    for (size_t k = 0; tied && k < c->count; ++k)
    {
        const bool place = !strcmp(c->changes[k].name, "x") || !strcmp(c->changes[k].name, "y");
        c->changes[k].instead = place ? "from" : c->changes[k].instead;
    }
    return LITRYN_OK;
}

/* `change` as what its option is without being written: taken out, or, where a style gives the
 * object another, as it is spelled, and `written` where it is empty. */
static void unwritten(litryn_option_change *change, bool styled, const char *written)
{
    if (!styled)
    {
        change->spelling = NULL;
        change->length = 0;
    }
    else if (!change->length)
    {
        change->spelling = (const unsigned char *)written;
        change->length = strlen(written);
    }
}

/* A straight line has no turns. */
static litryn_result routed(const object_reading *r, changed_call *c, bool styled)
{
    const litryn_option_change *const route = change_of(c, "route");
    if (!route || (route->length && !is(route, "straight")))
    {
        return LITRYN_OK;
    }
    unwritten(&c->changes[route - c->changes], styled, "straight");
    TRY(take_out(r, c, "turn-at"));
    return take_out(r, c, "corner");
}

/* A label written, empty, after the call's options, or taken out with what says where it stands. */
static litryn_result labelled(const object_reading *r, changed_call *c, litryn_source_edit *out)
{
    const litryn_option_change *const label = change_of(c, "label");
    if (!label)
    {
        return LITRYN_OK;
    }
    const bool wanted = label->length != 0;
    litryn_authored_node_info info;
    litryn_authored_origin options = {0};
    litryn_authored_origin body = {0};
    memmove(&c->changes[label - c->changes], label + 1,
            (size_t)(c->changes + c->count - (label + 1)) * sizeof(*label));
    --c->count;
    TRY(litryn_authored_result_node(r->authored, c->call, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(r->authored, c->call, i, &at));
        options = at.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ? at : options;
        body = at.role == LITRYN_AUTHORED_ORIGIN_CONTENT_ARGUMENT ? at : body;
    }
    if (wanted != !body.length || !options.length)
    {
        return LITRYN_OK;
    }
    if (wanted)
    {
        *out = (litryn_source_edit){
            .start = options.start + options.length, .insert = "{}", .insert_length = 2};
        return LITRYN_OK;
    }
    *out = (litryn_source_edit){.start = body.start, .delete_length = body.length};
    TRY(take_out(r, c, "label-at"));
    TRY(take_out(r, c, "label-side"));
    return take_out(r, c, "label-style");
}

/* Whether a gap is none: empty, or a zero in some unit. */
static bool no_gap(const litryn_option_change *change)
{
    size_t digits = 0;
    while (digits < change->length &&
           (change->spelling[digits] == '0' || change->spelling[digits] == '.'))
    {
        ++digits;
    }
    size_t end = digits;
    while (end < change->length && change->spelling[end] >= 'a' && change->spelling[end] <= 'z')
    {
        ++end;
    }
    return end == change->length && (digits || !end);
}

/* Whether the call writes edge `name` of its gap, by itself or in one length for all. */
static litryn_result gap_written(const object_reading *r, litryn_authored_handle call,
                                 litryn_allocator allocator, const char *name, bool *out)
{
    litryn_authored_handle value;
    *out = false;
    TRY(litryn_semantic_option_value(r->source, r->id, r->authored, call, "wrap-gap", &value));
    litryn_authored_node_info info;
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_node(r->authored, value, &info));
    *out = info.kind != LITRYN_AUTHORED_RECORD;
    litryn_vector parts = {0};
    TRY(litryn_vector_init(&parts, allocator, sizeof(litryn_option_written),
                           _Alignof(litryn_option_written)));
    const litryn_result status =
        *out ? LITRYN_OK : litryn_options_read(r->source, r->id, r->authored, value, &parts);
    const litryn_option_written *const read = parts.data;
    for (size_t k = 0; status == LITRYN_OK && k < parts.length; ++k)
    {
        *out = *out || !strcmp(read[k].name, name);
    }
    litryn_vector_destroy(&parts);
    return status;
}

/* The gap at the edge `change` names, as its option is then written; into `record`. None is taken
 * out, or written where a style gives another. */
static litryn_result gap_edge(const object_reading *r, changed_call *c, size_t at, bool styled,
                              litryn_vector *record, bool compact)
{
    litryn_option_change *const change = &c->changes[at];
    const unsigned side = litryn_publishing_edge_named(change->part);
    if (no_gap(change))
    {
        bool there = false;
        unwritten(change, styled, "0pt");
        TRY(styled ? LITRYN_OK : gap_written(r, c->call, record->allocator, change->part, &there));
        if (!styled && !there)
        {
            *change = c->changes[--c->count];
            return LITRYN_OK;
        }
    }
    litryn_option_change written;
    TRY(litryn_options_edge_side(r->source, r->id, r->revision, r->authored, c->call, "wrap-gap",
                                 side, change->spelling, change->length, compact, record,
                                 &written));
    *change = written.name ? written : c->changes[--c->count];
    return LITRYN_OK;
}

/* A text wrap with what it reads. */
static litryn_result wrapped(const object_reading *r, changed_call *c, unsigned styled,
                             litryn_vector *record, bool compact)
{
    const litryn_option_change *const kind = change_of(c, "wrap");
    if (kind)
    {
        litryn_option_change *const wrap = &c->changes[kind - c->changes];
        const bool none = !wrap->length || is(wrap, "none");
        const bool beside = is(wrap, "bounds") || is(wrap, "outline");
        TRY(none ? take_out(r, c, "wrap-gap") : LITRYN_OK);
        TRY(beside ? LITRYN_OK : take_out(r, c, "wrap-side"));
        if (none)
        {
            unwritten(wrap, styled & LITRYN_PUBLISHING_STYLED_WRAP, "none");
        }
        if (none || !beside)
        {
            return LITRYN_OK; /* What it no longer reads is gone, whatever a style gives. */
        }
    }
    const litryn_option_change *const side = change_of(c, "wrap-side");
    if (side && (!side->length || is(side, "both")))
    {
        unwritten(&c->changes[side - c->changes], styled & LITRYN_PUBLISHING_STYLED_WRAP_SIDE,
                  "both");
    }
    const bool gapped = styled & LITRYN_PUBLISHING_STYLED_WRAP_GAP;
    size_t gap = SIZE_MAX;
    for (size_t k = 0; k < c->count; ++k)
    {
        if (strcmp(c->changes[k].name, "wrap-gap") != 0)
        {
            continue;
        }
        if (gap != SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* One edge at a time, or all round. */
        }
        gap = k;
    }
    if (gap != SIZE_MAX && c->changes[gap].part)
    {
        return gap_edge(r, c, gap, gapped, record, compact);
    }
    if (gap != SIZE_MAX && no_gap(&c->changes[gap]))
    {
        unwritten(&c->changes[gap], gapped, "0pt");
    }
    return LITRYN_OK;
}

/* The command's own name, `\image`'s "image", into `out`; empty for one longer. */
static litryn_result command_name(const object_reading *r, litryn_authored_handle call,
                                  const litryn_authored_node_info *info, char out[8])
{
    memset(out, 0, 8);
    for (size_t i = 0; i < info->origin_count; ++i)
    {
        litryn_authored_origin name;
        TRY(litryn_authored_result_origin(r->authored, call, i, &name));
        if (name.role == LITRYN_AUTHORED_ORIGIN_NAME && name.length < 8)
        {
            TRY(litryn_authored_result_copy_origin(r->authored, &name, r->id, r->source, out));
        }
    }
    return LITRYN_OK;
}

/* The other side of a box whose shown size is `size`, in proportion to side `given` as spelled,
 * in its unit: into `out`. Nothing for a spelling that is no plain length. */
static litryn_result in_proportion(const litryn_option_change *change,
                                   const litryn_quantity_length size[2], size_t given, char *out,
                                   size_t room)
{
    static const char *const units[] = {"", "in", "mm", "cm", "pt", "pc"};
    unsigned unit = LITRYN_PUBLISHING_UNIT_DERIVED;
    for (unsigned k = LITRYN_PUBLISHING_UNIT_IN; k < LITRYN_PUBLISHING_UNIT_COUNT; ++k)
    {
        unit = change->length > 2 && !memcmp(change->spelling + change->length - 2, units[k], 2)
                   ? k
                   : unit;
    }
    out[0] = 0;
    if (unit == LITRYN_PUBLISHING_UNIT_DERIVED || !size[given].absolute.numerator)
    {
        return LITRYN_OK;
    }
    litryn_quantity_outcome outcome;
    litryn_quantity length;
    litryn_quantity share;
    TRY(litryn_quantity_decimal(change->spelling, change->length - 2,
                                (const unsigned char *)units[unit], 2, &outcome, &length));
    const litryn_quantity shown[2] = {
        {.kind = LITRYN_QUANTITY_LENGTH, .as.length = size[given]},
        {.kind = LITRYN_QUANTITY_LENGTH, .as.length = size[1 - given]}};
    if (outcome == LITRYN_QUANTITY_EVALUATED)
    {
        TRY(litryn_quantity_binary(length, shown[0], LITRYN_AUTHORED_OPERATOR_DIVIDE, &outcome,
                                   &share));
    }
    if (outcome == LITRYN_QUANTITY_EVALUATED)
    {
        TRY(litryn_quantity_binary(shown[1], share, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome,
                                   &length));
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_form_cover(unit, &length.as.length));
    return litryn_form_length(out, room, length.as.length, LITRYN_PUBLISHING_UNIT_DERIVED, unit);
}

/* A width or height given to `c`, with what the language reads with it. `spelled` holds a side
 * brought along. */
static litryn_result sized(const object_reading *r, changed_call *c,
                           const litryn_object_shown *shown, char *spelled, size_t room)
{
    static const char *const sides[] = {"width", "height"};
    const litryn_option_change *const width = change_of(c, sides[0]);
    const litryn_option_change *const height = change_of(c, sides[1]);
    if (!shown->sized || !((width && width->length) || (height && height->length)))
    {
        return LITRYN_OK;
    }
    const size_t side = width && width->length ? 0 : 1;
    litryn_option_change *const given = &c->changes[(side ? height : width) - c->changes];
    const bool other = !(side ? width : height); /* The other side is not named. */
    litryn_authored_node_info info;
    litryn_authored_construct_info construct;
    char name[8];
    TRY(litryn_authored_result_node(r->authored, c->call, &info));
    TRY(litryn_authored_result_construct(r->authored, c->call, &construct));
    TRY(command_name(r, c->call, &info, name));
    if (construct.core_form == LITRYN_AUTHORED_CORE_NONE || !strcmp(name, "image"))
    {
        given->instead = other ? sides[1 - side] : NULL;
        return LITRYN_OK;
    }
    bool boxed = false;
    bool fitted = false;
    TRY(written(r, c->call, sides[1 - side], &boxed));
    TRY(boxed ? LITRYN_OK : written(r, c->call, sides[side], &boxed));
    if (strcmp(name, "group") || boxed)
    {
        return LITRYN_OK;
    }
    TRY(other && shown->size ? in_proportion(given, shown->size, side, spelled, room) : LITRYN_OK);
    if (other && shown->size && *spelled)
    {
        /* Beside it, the width first. */
        litryn_option_change *const at = given + 1 - side;
        memmove(at + 1, at, (size_t)(&c->changes[c->count++] - at) * sizeof(*at));
        *at = (litryn_option_change){.name = sides[1 - side],
                                     .spelling = (const unsigned char *)spelled,
                                     .length = strlen(spelled)};
    }
    TRY(written(r, c->call, "fit", &fitted));
    if (!fitted && !change_of(c, "fit"))
    {
        c->changes[c->count++] = (litryn_option_change){
            .name = "fit", .spelling = (const unsigned char *)"stretch", .length = 7};
    }
    return LITRYN_OK;
}

/* Whether a \\figure's option `name` is its picture's: what it draws, and how large. */
static bool of_picture(const char *name)
{
    static const char *const names[] = {"width",    "height",     "alt",         "fill",
                                        "stroke",   "route",      "turn-at",     "corner",
                                        "label-at", "label-side", "label-style", "label"};
    size_t k = 0;
    while (k < sizeof(names) / sizeof(*names) && strcmp(names[k], name) != 0)
    {
        ++k;
    }
    return k < sizeof(names) / sizeof(*names);
}

litryn_result litryn_object_options_plan(litryn_allocator allocator, const litryn_source *source,
                                         litryn_source_id id, litryn_u64 revision,
                                         const litryn_authored_result *authored,
                                         litryn_authored_handle call, const char *subject,
                                         const litryn_option_change *changes, size_t count,
                                         const litryn_object_shown *shown, litryn_object_edits *out,
                                         bool compact)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_object_edits){0};
    if (!source || !authored || !shown || (count && !changes) || count > GIVEN)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const object_reading r = {source, id, revision, authored};
    litryn_vector edges = {0}; /* A gap's record, until it is written. */
    litryn_authored_construct_info construct;
    /* The object, its picture where it is a figure, and the image in a group that holds its text.
     */
    changed_call own[3] = {{.call = call},
                           {.call = litryn_authored_handle_null()},
                           {.call = litryn_authored_handle_null()}};
    TRY(litryn_authored_result_construct(authored, call, &construct));
    const bool figure = construct.core_form == LITRYN_AUTHORED_CORE_FIGURE;
    TRY(figure ? litryn_semantic_figure_visual(authored, call, &own[1].call) : LITRYN_OK);
    for (size_t k = 0; k < count; ++k)
    {
        const bool pictured = figure && of_picture(changes[k].name);
        if ((pictured && !litryn_authored_handle_is_valid(own[1].call)) ||
            !one_value(changes[k].spelling, changes[k].length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t at = pictured ? 1 : 0;
        if (!strcmp(changes[k].name, "alt"))
        {
            litryn_authored_handle described;
            TRY(litryn_semantic_described(source, id, authored, own[at].call, &described));
            if (!litryn_authored_handle_equal(described, own[at].call))
            {
                at = 2;
                own[at].call = described;
            }
        }
        own[at].changes[own[at].count++] = changes[k];
    }
    char spelled[128];
    TRY(anchored(&r, &own[0], figure, shown));
    TRY(started(&r, &own[0]));
    litryn_source_edit label = {0};
    TRY(routed(&r, &own[figure], shown->routed));
    TRY(labelled(&r, &own[figure], &label));
    TRY(sized(&r, &own[figure], shown, spelled, sizeof(spelled)));
    TRY(litryn_vector_init(&edges, allocator, 1, 1));
    litryn_result status = wrapped(&r, &own[0], shown->styled, &edges, compact);
    /* A picture is written inside its figure, after the figure's own options, and an image inside
     * its group. */
    for (size_t k = 0; status == LITRYN_OK && k < 3; ++k)
    {
        litryn_source_edit edit = {0};
        status = litryn_vector_init(&out->bytes[k], allocator, 1, 1);
        status = status == LITRYN_OK && (own[k].count || (!k && subject))
                     ? litryn_options_plan(allocator, source, id, revision, authored, own[k].call,
                                           k ? NULL : subject, own[k].changes, own[k].count,
                                           &out->bytes[k], &edit, compact)
                     : status;
        if (status == LITRYN_OK && (edit.delete_length || edit.insert_length))
        {
            out->edits[out->count++] = edit;
        }
    }
    if (status == LITRYN_OK && (label.delete_length || label.insert_length))
    {
        out->edits[out->count++] = label;
    }
    litryn_vector_destroy(&edges);
    return status;
}

void litryn_object_edits_destroy(litryn_object_edits *edits)
{
    if (edits)
    {
        litryn_vector_destroy(&edits->bytes[0]);
        litryn_vector_destroy(&edits->bytes[1]);
        litryn_vector_destroy(&edits->bytes[2]);
        *edits = (litryn_object_edits){0};
    }
}
